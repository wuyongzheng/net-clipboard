// Reading and writing the Windows clipboard as payload entries. Only a fixed
// list of formats is transferred: CF_UNICODETEXT, "HTML Format",
// "Rich Text Format" and images (as "PNG"; CF_DIB is converted to PNG).
// Must be called on a thread with COM initialized (for image conversion).
#pragma once

#include <windows.h>

#include <string>

#include "payload.h"

// Reads supported formats into out.entries. *seen receives the names of all
// formats on the clipboard, for the log.
bool read_clipboard(HWND owner, Payload& out, std::string* seen, std::string* err);

// Replaces the clipboard content with the payload's entries.
bool write_clipboard(HWND owner, const Payload& p, std::string* err);
