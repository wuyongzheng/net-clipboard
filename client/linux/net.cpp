#include "net.h"

#include <curl/curl.h>
#include <strings.h>

#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace {
using std::runtime_error;
Mode locked = Mode::Unset;
struct Response {
    bool marked = false;
    Bytes body;
};

size_t header(char* data, size_t size, size_t count, void* opaque) {
    auto& r = *static_cast<Response*>(opaque);
    std::string_view line(data, size * count);
    constexpr char marker[] = "X-Net-Clipboard:";
    if (line.substr(0, 5) == "HTTP/") r.marked = false;  // CONNECT or interim status
    if (line.size() >= sizeof(marker) - 1 && !strncasecmp(data, marker, sizeof(marker) - 1)) {
        auto value = line.substr(sizeof(marker) - 1);
        auto start = value.find_first_not_of(" \t");
        r.marked = start != value.npos && value[start] == '1' && value.find_last_not_of(" \t\r\n") == start;
    }
    return line.size();
}

size_t receive(char* data, size_t size, size_t count, void* opaque) {
    auto& body = static_cast<Response*>(opaque)->body;
    size_t n = size * count;
    if (n > (32u << 20) - body.size()) return 0;
    try {
        body.insert(body.end(), data, data + n);
    } catch (...) {
        return 0;
    }
    return n;
}

// A null upload is the only way to issue GET. Never attach a body to it.
Bytes request(const Config& cfg, const Bytes* upload, bool verbose) {
    if (locked == Mode::Unset || (upload && locked != Mode::Copier))
        throw runtime_error("upload disabled");
    std::string url = cfg.server + "/v1/clip/" + hex_encode(cfg.keys.id);
    Response r;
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
    if (verbose) std::cerr << (upload ? "PUT " : "GET ") << code << ", "
                           << (upload ? upload->size() : r.body.size()) << " bytes\n";
    if (code == 407 || tunnel == 407) throw runtime_error("proxy authentication required (HTTP 407)");
    if (rc == CURLE_WRITE_ERROR) throw runtime_error("response too large or out of memory");
    if (rc != CURLE_OK) throw runtime_error(curl_easy_strerror(rc));
    if (!r.marked || (code >= 300 && code < 400))
        throw runtime_error("possible proxy interception (HTTP " + std::to_string(code) +
                            "). Check the configured server URL in a browser.");
    if (code == 404 && !upload) throw runtime_error("no clip available");
    if (code == 413) throw runtime_error("clip exceeds server -max-clip (HTTP 413)");
    if (code != (upload ? 204 : 200)) throw runtime_error("unexpected HTTP " + std::to_string(code));
    return std::move(r.body);
}
}  // namespace

void net_lock_mode(Mode mode) {
    if (locked != Mode::Unset || mode == Mode::Unset) throw std::runtime_error("invalid mode change");
    locked = mode;
}

Bytes net_get_clip(const Config& cfg, bool verbose) { return request(cfg, nullptr, verbose); }

void net_put_clip(const Config& cfg, const Bytes& blob, bool verbose) {
    if (locked != Mode::Copier || cfg.mode != Mode::Copier) throw std::runtime_error("upload disabled");
    request(cfg, &blob, verbose);
}
