#include "net.h"
#include "nc_version.h"

#include <curl/curl.h>
#include <strings.h>

#include <charconv>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace {
using std::runtime_error;
Mode locked = Mode::Unset;
struct Response {
    bool marked = false;
    size_t limit = kMaxBlob;
    uint64_t expires = 0;
    Bytes body;
};

size_t header(char* data, size_t size, size_t count, void* opaque) {
    auto& r = *static_cast<Response*>(opaque);
    std::string_view line(data, size * count);
    constexpr char marker[] = "X-Net-Clipboard:";
    if (line.substr(0, 5) == "HTTP/") { // CONNECT or interim status
        r.marked = false;
        r.expires = 0;
    }
    constexpr char expires[] = "X-Net-Clipboard-Expires:";
    if (line.size() >= sizeof(expires) - 1 && !strncasecmp(data, expires, sizeof(expires) - 1)) {
        auto value = line.substr(sizeof(expires) - 1);
        r.expires = 0;
        size_t start = value.find_first_not_of(" \t\r\n");
        if (start != value.npos) {
            auto end = value.data() + (value.find_last_not_of(" \t\r\n") + 1);
            auto result = std::from_chars(value.data() + start, end, r.expires);
            if (result.ec != std::errc{} || result.ptr != end) r.expires = 0;
        }
    }
    if (line.size() >= sizeof(marker) - 1 && !strncasecmp(data, marker, sizeof(marker) - 1)) {
        auto value = line.substr(sizeof(marker) - 1);
        auto start = value.find_first_not_of(" \t");
        r.marked = start != value.npos && value[start] == '1' && value.find_last_not_of(" \t\r\n") == start;
    }
    return line.size();
}

size_t receive(char* data, size_t size, size_t count, void* opaque) {
    auto& r = *static_cast<Response*>(opaque);
    auto& body = r.body;
    size_t n = size * count;
    if (n > r.limit - body.size()) return 0;
    try {
        body.insert(body.end(), data, data + n);
    } catch (...) {
        return 0;
    }
    return n;
}

struct Progress {
    using Clock = std::chrono::steady_clock;
    bool upload;
    Clock::time_point start = Clock::now(), last = start;
    bool visible = false;

    static int update(void* ctx, curl_off_t dt, curl_off_t dn, curl_off_t ut, curl_off_t un) {
        auto& p = *static_cast<Progress*>(ctx);
        auto now = Clock::now();
        if (now - p.start < std::chrono::milliseconds(500) || now - p.last < std::chrono::milliseconds(200))
            return 0;
        p.last = now;
        p.visible = true;
        double done = static_cast<double>(p.upload ? un : dn);
        double total = static_cast<double>(p.upload ? ut : dt);
        std::fprintf(stderr, "\r%s %.1f MB", p.upload ? "Uploading" : "Downloading", done / 1048576);
        if (total > 0) std::fprintf(stderr, " / %.1f MB  %.0f%%", total / 1048576, done * 100 / total);
        std::fflush(stderr);
        return 0;
    }
};

// A null upload is the only way to issue GET. Never attach a body to it.
Response request(const Config& cfg, const Bytes* upload, Feedback feedback, bool info = false) {
    if (locked == Mode::Unset || (upload && !can_send(locked)))
        throw runtime_error("upload disabled");
    std::string url = cfg.server + "/v1/clip/" + hex_encode(cfg.keys.id);
    Response r;
    if (info) {
        url += "/info";
        r.limit = kMaxInfo + kSectionOverhead;
    }
    Progress progress{upload != nullptr};
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
    if (!curl) throw runtime_error("libcurl initialization failed");
    auto set = [&](CURLoption option, auto value) {
        if (curl_easy_setopt(curl.get(), option, value) != CURLE_OK) throw runtime_error("libcurl setup failed");
    };
    set(CURLOPT_URL, url.c_str());
    set(CURLOPT_USERAGENT, "net-clipboard/" NC_VERSION);
    set(CURLOPT_FOLLOWLOCATION, 0L);
    set(CURLOPT_CONNECTTIMEOUT, 20L);
    set(CURLOPT_TIMEOUT, 180L);
    set(CURLOPT_HEADERFUNCTION, header);
    set(CURLOPT_HEADERDATA, &r);
    set(CURLOPT_WRITEFUNCTION, receive);
    set(CURLOPT_WRITEDATA, &r);
    if (feedback.interactive && !info) {
        set(CURLOPT_NOPROGRESS, 0L);
        set(CURLOPT_XFERINFOFUNCTION, Progress::update);
        set(CURLOPT_XFERINFODATA, &progress);
    }
    if (upload) {
        set(CURLOPT_CUSTOMREQUEST, "PUT");
        set(CURLOPT_POSTFIELDSIZE, static_cast<long>(upload->size()));
        set(CURLOPT_POSTFIELDS, reinterpret_cast<const char*>(upload->data()));
    } else {
        set(CURLOPT_HTTPGET, 1L);
    }
    CURLcode rc = curl_easy_perform(curl.get());
    long code = 0, tunnel = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &code);
    curl_easy_getinfo(curl.get(), CURLINFO_HTTP_CONNECTCODE, &tunnel);
    if (progress.visible) std::cerr << "\r" << std::string(60, ' ') << "\r";
    if (feedback.verbose) std::cerr << (upload ? "PUT " : "GET ") << code << ", "
                           << (upload ? upload->size() : r.body.size()) << " bytes\n";
    if (code == 407 || tunnel == 407) throw runtime_error("proxy authentication required (HTTP 407)");
    if (rc != CURLE_OK && rc != CURLE_WRITE_ERROR) throw runtime_error(curl_easy_strerror(rc));
    if (!r.marked || (code >= 300 && code < 400))
        throw runtime_error("possible proxy interception (HTTP " + std::to_string(code) +
                            "). Check the configured server URL in a browser.");
    if (code == 404 && !upload) throw CliError(3, "no clip found for this clipboard key");
    if (code == 413) throw runtime_error("clip exceeds server -max-clip (HTTP 413)");
    if (rc == CURLE_WRITE_ERROR) throw runtime_error("response too large or out of memory");
    if (code != (upload ? 204 : 200)) throw runtime_error("unexpected HTTP " + std::to_string(code));
    if (feedback.interactive && !info) {
        std::chrono::duration<double> elapsed = Progress::Clock::now() - progress.start;
        std::fprintf(stderr, "%s %s in %.1fs\n", upload ? "Uploaded" : "Downloaded",
                     format_size(upload ? upload->size() : r.body.size()).c_str(), elapsed.count());
    }
    return r;
}
}  // namespace

void net_lock_mode(Mode mode) {
    if (locked != Mode::Unset || mode == Mode::Unset) throw std::runtime_error("invalid mode change");
    locked = mode;
}

Bytes net_get_clip(const Config& cfg, Feedback feedback) {
    if (!can_fetch(locked) || !can_fetch(cfg.mode)) throw std::runtime_error("fetch disabled");
    return request(cfg, nullptr, feedback).body;
}

ClipInfo net_get_info(const Config& cfg, Feedback feedback) {
    auto response = request(cfg, nullptr, feedback, true);
    ClipInfo info;
    std::string err;
    if (!decrypt_info(cfg.keys, response.body, info, &err)) throw runtime_error(err);
    info.expires = response.expires;
    return info;
}

void net_put_clip(const Config& cfg, const Bytes& blob, Feedback feedback) {
    if (!can_send(locked) || !can_send(cfg.mode)) throw std::runtime_error("upload disabled");
    request(cfg, &blob, feedback);
}
