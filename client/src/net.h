// HTTP access to the server via WinINet, which uses the system proxy
// settings (including PAC) and authenticates to NTLM/Negotiate proxies with
// the logged-on user's credentials.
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
bool net_put_clip(const std::wstring& url, const Bytes& blob, std::string* err);

// GET the blob. *not_found is set when the server has no clip for the ID.
bool net_get_clip(const std::wstring& url, Bytes& blob, bool* not_found, std::string* err);

// Writes the current user's proxy configuration to the log.
void net_log_proxy_settings();
