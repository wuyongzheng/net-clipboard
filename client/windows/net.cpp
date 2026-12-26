#include "net.h"
#include "nc_version.h"

#include <windows.h>
#include <wininet.h>

#include <cctype>
#include <cstring>

#include "log.h"
#include "info.h"
#include "payload.h"

static volatile LONG g_mode = (LONG)Mode::Unset;
// Any clip a client can produce, plus encryption overhead.
static const size_t kMaxResponse = kMaxPayloadRaw + 1024 * 1024;
static const size_t kMaxLoggedBody = 1024;
static const wchar_t kMarkerHeader[] = L"X-Net-Clipboard";

void net_lock_mode(Mode m) {
    LONG prev = InterlockedCompareExchange(&g_mode, (LONG)m, (LONG)Mode::Unset);
    if (prev != (LONG)Mode::Unset && prev != (LONG)m)
        log_error("ignoring attempt to change locked mode %s to %s", mode_name((Mode)prev), mode_name(m));
}

Mode net_locked_mode() { return (Mode)InterlockedCompareExchange(&g_mode, 0, 0); }

std::wstring clip_url(const std::wstring& server, const Bytes& id) {
    std::wstring base = server;
    while (!base.empty() && base.back() == L'/') base.pop_back();
    return base + L"/v1/clip/" + from_utf8(hex_encode(id));
}

// ---- log redaction -----------------------------------------------------------

static bool is_hex(char c) { return isxdigit((unsigned char)c) != 0; }

// Shortens every run of exactly 64 hex characters (a clip ID) to its first 8.
static std::string shorten_ids(const std::string& s) {
    std::string out;
    size_t i = 0;
    while (i < s.size()) {
        size_t j = i;
        while (j < s.size() && is_hex(s[j])) j++;
        if (j - i == 64) {
            out += s.substr(i, 8) + "...";
        } else {
            out += s.substr(i, j - i);
        }
        if (j < s.size()) out += s[j];
        i = j + 1;
    }
    return out;
}

static bool starts_with_nocase(const std::string& s, const char* prefix) {
    size_t n = strlen(prefix);
    return s.size() >= n && _strnicmp(s.c_str(), prefix, n) == 0;
}

std::string redact_headers(const std::string& raw) {
    static const char* auth_headers[] = {"authorization:", "proxy-authorization:", "www-authenticate:",
                                         "proxy-authenticate:"};
    std::string out;
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t eol = raw.find('\n', pos);
        std::string line = raw.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
        pos = eol == std::string::npos ? raw.size() : eol + 1;
        bool cr = !line.empty() && line.back() == '\r';
        if (cr) line.pop_back();
        for (const char* h : auth_headers) {
            if (!starts_with_nocase(line, h)) continue;
            // "Name: Scheme token" -> "Name: Scheme <redacted N chars>"
            size_t scheme = line.find_first_not_of(' ', strlen(h));
            size_t space = scheme == std::string::npos ? std::string::npos : line.find(' ', scheme);
            if (space != std::string::npos) {
                size_t token = line.size() - space - 1;
                line = line.substr(0, space) + " <redacted " + std::to_string(token) + " chars>";
            }
            break;
        }
        out += shorten_ids(line);
        if (cr) out += '\r';
        if (eol != std::string::npos) out += '\n';
    }
    return out;
}

namespace {

struct Handle {
    HINTERNET h = nullptr;
    ~Handle() {
        if (h) InternetCloseHandle(h);
    }
};

std::string last_error(const char* what) {
    DWORD code = GetLastError();
    std::string s = std::string(what) + ": " + win_error_message(code);
    if (code == ERROR_INTERNET_EXTENDED_ERROR) {
        DWORD ext = 0, len = 0;
        InternetGetLastResponseInfoW(&ext, nullptr, &len);
        std::wstring info(len + 1, L'\0');
        if (InternetGetLastResponseInfoW(&ext, info.data(), &len)) s += " (" + to_utf8(info.substr(0, len)) + ")";
    }
    return s;
}

std::string query_string(HINTERNET req, DWORD info) {
    DWORD len = 0;
    HttpQueryInfoW(req, info, nullptr, &len, nullptr);
    if (len == 0) return {};
    std::wstring buf(len / sizeof(wchar_t) + 1, L'\0');
    if (!HttpQueryInfoW(req, info, buf.data(), &len, nullptr)) return {};
    buf.resize(len / sizeof(wchar_t));
    return to_utf8(buf);
}

// True if the response carries the server's marker header.
bool has_marker(HINTERNET req) {
    wchar_t buf[64];
    lstrcpynW(buf, kMarkerHeader, 64);
    DWORD len = sizeof buf;
    return HttpQueryInfoW(req, HTTP_QUERY_CUSTOM, buf, &len, nullptr) != FALSE;
}

// Indents raw CRLF headers for the log, dropping the trailing blank line.
std::string indent(const std::string& raw) {
    std::string r = redact_headers(raw), out;
    size_t pos = 0;
    while (pos < r.size()) {
        size_t eol = r.find("\r\n", pos);
        std::string line = r.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
        pos = eol == std::string::npos ? r.size() : eol + 2;
        if (!line.empty()) out += "\r\n    " + line;
    }
    return out.empty() ? "\r\n    (not available)" : out;
}

std::string body_summary(const Bytes& b, bool clip) {
    if (b.empty()) return "(empty)";
    if (clip) return std::to_string(b.size()) + " bytes of encrypted clip data (not logged)";
    size_t text = 0;
    for (uint8_t c : b) text += (c >= 0x20 || c == '\r' || c == '\n' || c == '\t') && c != 0x7f;
    if (text < b.size() * 95 / 100)
        return std::to_string(b.size()) + " bytes of binary data (not logged)";
    std::string s(b.begin(), b.begin() + (b.size() > kMaxLoggedBody ? kMaxLoggedBody : b.size()));
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    std::string out = shorten_ids(s), indented;
    for (char c : out) {
        if (c == '\r') continue;
        indented += c == '\n' ? std::string("\r\n    ") : std::string(1, c);
    }
    if (b.size() > kMaxLoggedBody)
        indented += "\r\n    ... (" + std::to_string(b.size()) + " bytes total, rest not logged)";
    return std::to_string(b.size()) + " bytes:\r\n    " + indented;
}

bool read_all(HINTERNET req, Bytes& out, size_t limit, const NetProgress* progress, std::string* err) {
    out.clear();
    DWORD total = 0, len = sizeof total;
    if (!HttpQueryInfoW(req, HTTP_QUERY_CONTENT_LENGTH | HTTP_QUERY_FLAG_NUMBER, &total, &len, nullptr)) total = 0;
    if (total > limit) {
        if (err) *err = "response too large";
        return false;
    }
    if (total) out.reserve(total);
    uint8_t buf[65536];
    for (;;) {
        if (progress && *progress) (*progress)(out.size(), total);
        DWORD n = 0;
        if (!InternetReadFile(req, buf, sizeof buf, &n)) {
            if (err) *err = last_error("InternetReadFile");
            return false;
        }
        if (n == 0) return true;
        if (out.size() + n > limit) {
            if (err) *err = "response too large";
            return false;
        }
        out.insert(out.end(), buf, buf + n);
    }
}

HINTERNET open_session(const ProxyOptions& proxy, std::string* err) {
    HINTERNET s = nullptr;
    const wchar_t* ua = L"net-clipboard/" NC_VERSION;
    switch (proxy.mode) {
        case ProxyMode::System:
            s = InternetOpenW(ua, INTERNET_OPEN_TYPE_PRECONFIG, nullptr, nullptr, 0);
            break;
        case ProxyMode::Manual:
            // A bare host:port is used for all protocols (HTTPS via CONNECT).
            s = InternetOpenW(ua, INTERNET_OPEN_TYPE_PROXY, proxy.address.c_str(), L"", 0);
            break;
        case ProxyMode::None:
            s = InternetOpenW(ua, INTERNET_OPEN_TYPE_DIRECT, nullptr, nullptr, 0);
            break;
    }
    if (!s && err) *err = last_error("InternetOpen");
    return s;
}

struct Response {
    DWORD status = 0;
    uint64_t expires = 0;
    bool from_server = false;  // carries the marker header
    std::string location;      // Location header of a redirect, for the log
    Bytes body;
};

// Performs one request.
bool request(const ProxyOptions& proxy, const wchar_t* verb, const std::wstring& url, const Bytes* body,
             Response& resp, std::string* err, const NetProgress* progress = nullptr, bool info = false) {
    // Upload guard (see net.h).
    if ((body || wcscmp(verb, L"GET") != 0) && !can_send(net_locked_mode())) {
        log_error("REFUSED %ls request: this program is in %s mode and never uploads", verb,
                  mode_name(net_locked_mode()));
        if (err) *err = "refused: upload is disabled in this mode";
        return false;
    }

    std::string loggable_url = shorten_ids(to_utf8(url));
    wchar_t host[256] = {}, path[2048] = {};
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof uc;
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    if (!InternetCrackUrlW(url.c_str(), 0, 0, &uc)) {
        if (err) *err = "invalid server URL";
        return false;
    }
    bool https = uc.nScheme == INTERNET_SCHEME_HTTPS;
    if (!https && uc.nScheme != INTERNET_SCHEME_HTTP) {
        if (err) *err = "server URL must start with http:// or https://";
        return false;
    }

    Handle session, conn, req;
    session.h = open_session(proxy, err);
    if (!session.h) return false;
    DWORD connect_timeout = 30000, io_timeout = 300000;
    InternetSetOptionW(session.h, INTERNET_OPTION_CONNECT_TIMEOUT, &connect_timeout, sizeof connect_timeout);
    InternetSetOptionW(session.h, INTERNET_OPTION_SEND_TIMEOUT, &io_timeout, sizeof io_timeout);
    InternetSetOptionW(session.h, INTERNET_OPTION_RECEIVE_TIMEOUT, &io_timeout, sizeof io_timeout);

    conn.h = InternetConnectW(session.h, host, uc.nPort, nullptr, nullptr, INTERNET_SERVICE_HTTP, 0, 0);
    if (!conn.h) {
        if (err) *err = last_error("InternetConnect");
        return false;
    }
    // The server never redirects: a redirect is reported as interception
    // instead of being followed to, e.g., a proxy's confirmation page.
    DWORD flags = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_PRAGMA_NOCACHE |
                  INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI | INTERNET_FLAG_KEEP_CONNECTION |
                  INTERNET_FLAG_NO_AUTO_REDIRECT;
    if (https) flags |= INTERNET_FLAG_SECURE;
    // Without Windows login, do not answer any authentication challenge.
    if (!proxy.windows_auth || proxy.mode == ProxyMode::None) flags |= INTERNET_FLAG_NO_AUTH;
    static const wchar_t* accept[] = {L"*/*", nullptr};
    req.h = HttpOpenRequestW(conn.h, verb, path, nullptr, nullptr, accept, flags, 0);
    if (!req.h) {
        if (err) *err = last_error("HttpOpenRequest");
        return false;
    }

    const wchar_t* headers = body ? L"Content-Type: application/octet-stream\r\n" : nullptr;
    std::string req_body = body ? body_summary(*body, true) : "(none)";
    bool is_get = wcscmp(verb, L"GET") == 0;
    // WinINet normally completes NTLM/Negotiate proxy authentication by
    // itself; if a 401/407 still surfaces, resend a couple of times.
    for (int attempt = 1;; attempt++) {
        log_info("HTTP request %d: %ls %s (%s)", attempt, verb, loggable_url.c_str(), proxy.describe().c_str());
        DWORD start = GetTickCount();
        if (!HttpSendRequestW(req.h, headers, headers ? (DWORD)-1 : 0, body ? (LPVOID)body->data() : nullptr,
                              body ? (DWORD)body->size() : 0)) {
            if (err) *err = last_error("HttpSendRequest");
            log_error("HTTP request %d failed after %lu ms: %s\r\n  request headers:%s\r\n  request body: %s",
                      attempt, (unsigned long)(GetTickCount() - start), err ? err->c_str() : "",
                      indent(query_string(req.h, HTTP_QUERY_RAW_HEADERS_CRLF | HTTP_QUERY_FLAG_REQUEST_HEADERS))
                          .c_str(),
                      req_body.c_str());
            return false;
        }
        DWORD code = 0, len = sizeof code;
        if (!HttpQueryInfoW(req.h, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &code, &len, nullptr)) {
            if (err) *err = last_error("HttpQueryInfo(status)");
            return false;
        }
        resp.status = code;
        resp.from_server = has_marker(req.h);
        resp.location = code >= 300 && code < 400 ? query_string(req.h, HTTP_QUERY_LOCATION) : std::string();
        std::string read_err;
        bool clip = is_get && code == 200 && resp.from_server;
        if (info && clip) {
            wchar_t value[64] = L"X-Net-Clipboard-Expires";
            DWORD bytes = sizeof value;
            if (HttpQueryInfoW(req.h, HTTP_QUERY_CUSTOM, value, &bytes, nullptr)) {
                wchar_t* end = nullptr;
                uint64_t expires = wcstoull(value, &end, 10);
                if (value[0] >= L'0' && value[0] <= L'9' && !*end) resp.expires = expires;
            }
        }
        size_t limit = info && clip ? kMaxInfo + kSectionOverhead : kMaxResponse;
        bool read_ok = read_all(req.h, resp.body, limit, clip ? progress : nullptr, &read_err);
        log_info("HTTP exchange %d (%lu ms):\r\n  request headers:%s\r\n  request body: %s\r\n  response headers:%s"
                 "\r\n  response body: %s",
                 attempt, (unsigned long)(GetTickCount() - start),
                 indent(query_string(req.h, HTTP_QUERY_RAW_HEADERS_CRLF | HTTP_QUERY_FLAG_REQUEST_HEADERS)).c_str(),
                 req_body.c_str(), indent(query_string(req.h, HTTP_QUERY_RAW_HEADERS_CRLF)).c_str(),
                 read_ok ? body_summary(resp.body, clip).c_str() : ("read failed: " + read_err).c_str());
        if (!read_ok) {
            if (err) *err = read_err;
            return false;
        }
        if ((code == 407 || code == 401) && attempt < 3 && proxy.windows_auth && proxy.mode != ProxyMode::None) {
            log_info("authentication requested (HTTP %lu); retrying", (unsigned long)code);
            continue;
        }
        if (!resp.from_server && code != 407)
            log_error("response did not come from the net-clipboard server (HTTP %lu%s%s): proxy or network "
                      "interception",
                      (unsigned long)code, resp.location.empty() ? "" : ", Location: ",
                      shorten_ids(resp.location).c_str());
        return true;
    }
}

std::string http_error(DWORD status, const Bytes& resp, const ProxyOptions& proxy) {
    std::string body(resp.begin(), resp.begin() + (resp.size() > 200 ? 200 : resp.size()));
    while (!body.empty() && (body.back() == '\n' || body.back() == '\r')) body.pop_back();
    std::string s = "server returned HTTP " + std::to_string(status);
    if (status == 407)
        s += proxy.windows_auth ? " (proxy authentication failed)"
                                : " (proxy requires login; enable Windows login for the proxy in Settings)";
    if (status == 413) s += " (clip too large for the server)";
    if (!body.empty() && body.find('<') == std::string::npos) s += ": " + body;
    return s;
}


// Classifies a response that is not the expected success.
NetStatus failure(const Response& r, const ProxyOptions& proxy, std::string* err) {
    if (!r.from_server && r.status != 407) {
        if (err)
            *err = "the network or proxy answered instead of the net-clipboard server (HTTP " +
                   std::to_string(r.status) + ")";
        return NetStatus::Intercepted;
    }
    if (err) *err = http_error(r.status, r.body, proxy);
    return NetStatus::Failed;
}

}  // namespace

NetStatus net_put_clip(const ProxyOptions& proxy, const std::wstring& url, const Bytes& blob, std::string* err) {
    if (!can_send(net_locked_mode())) {
        log_error("REFUSED upload: this program is in %s mode", mode_name(net_locked_mode()));
        if (err) *err = "refused: upload is disabled in this mode";
        return NetStatus::Failed;
    }
    Response r;
    if (!request(proxy, L"PUT", url, &blob, r, err)) return NetStatus::Failed;
    if ((r.status == 204 || r.status == 200) && r.from_server) return NetStatus::Ok;
    if (r.status == 413 && r.from_server) {
        if (err)
            *err = "the server rejected the clip (" + format_size(blob.size()) +
                   ") as too large for its limit; the server's limit is set with -max-clip";
        return NetStatus::Failed;
    }
    return failure(r, proxy, err);
}

NetStatus net_get_clip(const ProxyOptions& proxy, const std::wstring& url, Bytes& blob, std::string* err,
                       const NetProgress& progress) {
    if (!can_fetch(net_locked_mode())) {
        if (err) *err = "refused: fetch is disabled in this mode";
        return NetStatus::Failed;
    }
    Response r;
    if (!request(proxy, L"GET", url, nullptr, r, err, &progress)) return NetStatus::Failed;
    if (r.from_server && r.status == 200) {
        blob = std::move(r.body);
        return NetStatus::Ok;
    }
    if (r.from_server && r.status == 404) {
        if (err) *err = "no clip found for this clipboard key";
        return NetStatus::NotFound;
    }
    return failure(r, proxy, err);
}

NetStatus net_get_info(const ProxyOptions& proxy, const std::wstring& url, const Keys& keys,
                       ClipInfo& info, std::string* err) {
    Response r;
    if (!request(proxy, L"GET", url + L"/info", nullptr, r, err, nullptr, true)) return NetStatus::Failed;
    if (r.from_server && r.status == 404) {
        if (err) *err = "No clip available. It may have expired.";
        return NetStatus::NotFound;
    }
    if (!r.from_server || r.status != 200) return failure(r, proxy, err);
    if (!decrypt_info(keys, r.body, info, err)) return NetStatus::Failed;
    info.expires = r.expires;
    return NetStatus::Ok;
}

void net_log_proxy_settings(const ProxyOptions& proxy) {
    log_info("connection: %s", proxy.describe().c_str());
    if (proxy.mode != ProxyMode::System) return;
    INTERNET_PER_CONN_OPTIONW opts[4] = {};
    opts[0].dwOption = INTERNET_PER_CONN_FLAGS;
    opts[1].dwOption = INTERNET_PER_CONN_PROXY_SERVER;
    opts[2].dwOption = INTERNET_PER_CONN_PROXY_BYPASS;
    opts[3].dwOption = INTERNET_PER_CONN_AUTOCONFIG_URL;
    INTERNET_PER_CONN_OPTION_LISTW list{};
    list.dwSize = sizeof list;
    list.dwOptionCount = 4;
    list.pOptions = opts;
    DWORD size = sizeof list;
    if (!InternetQueryOptionW(nullptr, INTERNET_OPTION_PER_CONNECTION_OPTION, &list, &size)) {
        log_error("cannot query Windows proxy settings: %s", win_error_message(GetLastError()).c_str());
        return;
    }
    DWORD f = opts[0].Value.dwValue;
    std::string flags;
    if (f & PROXY_TYPE_DIRECT) flags += " direct";
    if (f & PROXY_TYPE_PROXY) flags += " proxy";
    if (f & PROXY_TYPE_AUTO_PROXY_URL) flags += " pac";
    if (f & PROXY_TYPE_AUTO_DETECT) flags += " auto-detect";
    auto str = [](LPWSTR p) { return p ? to_utf8(p) : std::string("(none)"); };
    log_info("Windows proxy settings:%s; server=%s; bypass=%s; pac=%s", flags.c_str(),
             str(opts[1].Value.pszValue).c_str(), str(opts[2].Value.pszValue).c_str(),
             str(opts[3].Value.pszValue).c_str());
    for (int i = 1; i < 4; i++)
        if (opts[i].Value.pszValue) GlobalFree(opts[i].Value.pszValue);
}
