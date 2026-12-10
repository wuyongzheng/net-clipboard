#include "net.h"

#include <windows.h>
#include <wininet.h>

#include "log.h"

static volatile LONG g_mode = (LONG)Mode::Unset;
static const size_t kMaxResponse = 64 * 1024 * 1024;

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

bool read_all(HINTERNET req, Bytes& out, size_t limit, std::string* err) {
    out.clear();
    uint8_t buf[65536];
    for (;;) {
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

// Performs one request. *status receives the final HTTP status.
bool request(const wchar_t* verb, const std::wstring& url, const Bytes* body, DWORD* status, Bytes& resp,
             std::string* err) {
    // Upload guard (see net.h).
    if (wcscmp(verb, L"GET") != 0 && net_locked_mode() != Mode::Copier) {
        log_error("REFUSED %ls request: this program is in %s mode and never uploads", verb,
                  mode_name(net_locked_mode()));
        if (err) *err = "refused: upload is disabled in this mode";
        return false;
    }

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
    session.h = InternetOpenW(L"net-clipboard/" NC_VERSION, INTERNET_OPEN_TYPE_PRECONFIG, nullptr, nullptr, 0);
    if (!session.h) {
        if (err) *err = last_error("InternetOpen");
        return false;
    }
    DWORD connect_timeout = 30000, io_timeout = 300000;
    InternetSetOptionW(session.h, INTERNET_OPTION_CONNECT_TIMEOUT, &connect_timeout, sizeof connect_timeout);
    InternetSetOptionW(session.h, INTERNET_OPTION_SEND_TIMEOUT, &io_timeout, sizeof io_timeout);
    InternetSetOptionW(session.h, INTERNET_OPTION_RECEIVE_TIMEOUT, &io_timeout, sizeof io_timeout);

    conn.h = InternetConnectW(session.h, host, uc.nPort, nullptr, nullptr, INTERNET_SERVICE_HTTP, 0, 0);
    if (!conn.h) {
        if (err) *err = last_error("InternetConnect");
        return false;
    }
    DWORD flags = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_PRAGMA_NOCACHE |
                  INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI | INTERNET_FLAG_KEEP_CONNECTION;
    if (https) flags |= INTERNET_FLAG_SECURE;
    static const wchar_t* accept[] = {L"*/*", nullptr};
    req.h = HttpOpenRequestW(conn.h, verb, path, nullptr, nullptr, accept, flags, 0);
    if (!req.h) {
        if (err) *err = last_error("HttpOpenRequest");
        return false;
    }

    const wchar_t* headers = body ? L"Content-Type: application/octet-stream\r\n" : nullptr;
    // WinINet normally completes NTLM/Negotiate proxy authentication by
    // itself; if a 401/407 still surfaces, resend a couple of times.
    for (int attempt = 1;; attempt++) {
        if (!HttpSendRequestW(req.h, headers, headers ? (DWORD)-1 : 0, body ? (LPVOID)body->data() : nullptr,
                              body ? (DWORD)body->size() : 0)) {
            if (err) *err = last_error("HttpSendRequest");
            return false;
        }
        DWORD code = 0, len = sizeof code;
        if (!HttpQueryInfoW(req.h, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &code, &len, nullptr)) {
            if (err) *err = last_error("HttpQueryInfo(status)");
            return false;
        }
        *status = code;
        if ((code == 407 || code == 401) && attempt < 3) {
            log_info("got HTTP %lu (attempt %d), %s: %s; retrying", (unsigned long)code, attempt,
                     code == 407 ? "Proxy-Authenticate" : "WWW-Authenticate",
                     query_string(req.h, code == 407 ? HTTP_QUERY_PROXY_AUTHENTICATE : HTTP_QUERY_WWW_AUTHENTICATE)
                         .c_str());
            Bytes drain;
            read_all(req.h, drain, kMaxResponse, nullptr);
            continue;
        }
        break;
    }
    if (*status != 200 && *status != 204 && *status != 404) {
        std::string hdrs = query_string(req.h, HTTP_QUERY_RAW_HEADERS_CRLF);
        log_error("%ls %s -> HTTP %lu; response headers:\r\n%s", verb, to_utf8(url.substr(0, url.size() - 56)).c_str(),
                  (unsigned long)*status, hdrs.c_str());
    }
    return read_all(req.h, resp, kMaxResponse, err);
}

std::string http_error(DWORD status, const Bytes& resp) {
    std::string body(resp.begin(), resp.begin() + (resp.size() > 200 ? 200 : resp.size()));
    while (!body.empty() && (body.back() == '\n' || body.back() == '\r')) body.pop_back();
    std::string s = "server returned HTTP " + std::to_string(status);
    if (status == 407) s += " (proxy authentication failed)";
    if (status == 413) s += " (clip too large for the server)";
    if (!body.empty() && body.find('<') == std::string::npos) s += ": " + body;
    return s;
}

}  // namespace

bool net_put_clip(const std::wstring& url, const Bytes& blob, std::string* err) {
    if (net_locked_mode() != Mode::Copier) {
        log_error("REFUSED upload: this program is in %s mode", mode_name(net_locked_mode()));
        if (err) *err = "refused: upload is disabled in this mode";
        return false;
    }
    DWORD status = 0;
    Bytes resp;
    if (!request(L"PUT", url, &blob, &status, resp, err)) return false;
    if (status != 204 && status != 200) {
        if (err) *err = http_error(status, resp);
        return false;
    }
    return true;
}

bool net_get_clip(const std::wstring& url, Bytes& blob, bool* not_found, std::string* err) {
    *not_found = false;
    DWORD status = 0;
    if (!request(L"GET", url, nullptr, &status, blob, err)) return false;
    if (status == 404) {
        *not_found = true;
        if (err) *err = "no clip on the server for this username/password";
        return false;
    }
    if (status != 200) {
        if (err) *err = http_error(status, blob);
        return false;
    }
    return true;
}

void net_log_proxy_settings() {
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
        log_error("cannot query proxy settings: %s", win_error_message(GetLastError()).c_str());
        return;
    }
    DWORD f = opts[0].Value.dwValue;
    std::string flags;
    if (f & PROXY_TYPE_DIRECT) flags += " direct";
    if (f & PROXY_TYPE_PROXY) flags += " proxy";
    if (f & PROXY_TYPE_AUTO_PROXY_URL) flags += " pac";
    if (f & PROXY_TYPE_AUTO_DETECT) flags += " auto-detect";
    auto str = [](LPWSTR p) { return p ? to_utf8(p) : std::string("(none)"); };
    log_info("proxy settings:%s; server=%s; bypass=%s; pac=%s", flags.c_str(), str(opts[1].Value.pszValue).c_str(),
             str(opts[2].Value.pszValue).c_str(), str(opts[3].Value.pszValue).c_str());
    for (int i = 1; i < 4; i++)
        if (opts[i].Value.pszValue) GlobalFree(opts[i].Value.pszValue);
}
