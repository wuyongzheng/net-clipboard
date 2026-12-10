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
// Upload guard: the process mode is locked once with net_lock_mode(). Every
// request other than GET is refused unless the locked mode is Copier, so a
// paster can never send clipboard data out, whatever the UI does.
#pragma once

#include <string>

#include "config.h"
#include "util.h"

// Locks the process mode. Only the first call has an effect; later calls
// with a different mode are logged and ignored.
void net_lock_mode(Mode m);
Mode net_locked_mode();

// <server>/v1/clip/<id hex>
std::wstring clip_url(const std::wstring& server, const Bytes& id);

// PUT the blob. Refused unless the locked mode is Copier.
bool net_put_clip(const ProxyOptions& proxy, const std::wstring& url, const Bytes& blob, std::string* err);

// GET the blob. *not_found is set when the server has no clip for the ID.
bool net_get_clip(const ProxyOptions& proxy, const std::wstring& url, Bytes& blob, bool* not_found,
                  std::string* err);

// Writes the proxy configuration in effect to the log.
void net_log_proxy_settings(const ProxyOptions& proxy);

// Exposed for tests: shortens clip IDs (64 hex chars) and redacts
// authentication tokens in raw HTTP headers.
std::string redact_headers(const std::string& raw);
