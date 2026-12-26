// HTTP access to the server via WinINet.
//
// Proxy: ProxyOptions selects the Windows proxy settings (as used by the
// browser, including PAC), a manual host:port, or a direct connection.
// windows_auth lets WinINet log in to the proxy with the logged-on user's
// credentials (NTLM/Negotiate); when off, no authentication is attempted.
//
// Every request and response (status line and headers) is written to the
// log, with clip IDs shortened and authentication tokens redacted. Bodies
// are summarized: encrypted clip data is never logged, short text bodies
// (e.g. proxy error pages) are logged in part.
//
// Interception: automatic redirects are off, and every response of the
// server carries the header X-Net-Clipboard. A response without it (other
// than a proxy's 407) came from something in between, e.g. a proxy's
// redirect to a page where the user must confirm access in a browser; it is
// reported as NetStatus::Intercepted.
//
// Upload guard: the process mode is locked once with net_lock_mode(). Every
// request other than GET is refused unless the locked mode is Copier or Both, so a
// paster can never send clipboard data out, whatever the UI does.
#pragma once

#include <functional>
#include <string>

#include "config.h"
#include "util.h"

// Locks the process mode. Only the first call has an effect; later calls
// with a different mode are logged and ignored.
void net_lock_mode(Mode m);
Mode net_locked_mode();

// <server>/v1/clip/<id hex>
std::wstring clip_url(const std::wstring& server, const Bytes& id);

enum class NetStatus {
    Ok,
    Failed,       // see *err
    NotFound,     // GET: the server has no clip for this ID
    Intercepted,  // the response did not come from the server; see *err
};

// Optional details for the Windows warning dialog, set on Intercepted.
struct Interception {
    unsigned status = 0;
    std::string location;  // for display only
};
std::wstring interception_message(const std::wstring& server, const Interception& response);

// PUT the blob. Refused unless the locked mode is Copier or Both.
NetStatus net_put_clip(const ProxyOptions& proxy, const std::wstring& url, const Bytes& blob, std::string* err,
                       Interception* intercepted = nullptr);

// Download progress: bytes received so far and the expected total (0 if
// unknown). Called on the calling thread.
using NetProgress = std::function<void(uint64_t done, uint64_t total)>;

// GET the blob in Paster or Both mode.
NetStatus net_get_clip(const ProxyOptions& proxy, const std::wstring& url, Bytes& blob, std::string* err,
                       const NetProgress& progress = nullptr, Interception* intercepted = nullptr);

// Writes the proxy configuration in effect to the log.
void net_log_proxy_settings(const ProxyOptions& proxy);

// Exposed for tests: shortens clip IDs (64 hex chars) and redacts
// authentication tokens in raw HTTP headers.
std::string redact_headers(const std::string& raw);

struct ClipInfo;
NetStatus net_get_info(const ProxyOptions& proxy, const std::wstring& url, const Keys& keys,
                       ClipInfo& info, std::string* err, Interception* intercepted = nullptr);
