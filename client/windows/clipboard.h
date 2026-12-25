// Reading and writing the Windows clipboard as payload entries. Only the
// formats allow-listed in clipboard_formats.cpp are transferred (CF_DIB is converted
// to PNG). Files are handled by files.h. Must be called on a thread with COM
// initialized (for image conversion).
#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "payload.h"

// Reads supported formats into out.entries. *seen receives the names of all
// formats on the clipboard, for the log.
bool read_clipboard(HWND owner, Payload& out, std::string* seen, std::string* err);

// Replaces the clipboard content with the payload's clipboard formats and,
// if files is not empty, those files (full paths) as a file copy (CF_HDROP
// with "Preferred DropEffect" = copy), as Explorer does.
bool write_clipboard(HWND owner, const Payload& p, const std::vector<std::wstring>& files, std::string* err);

// Convert an unnamed byte string only when Windows can represent it as text.
bool prepare_clipboard(Payload& p, std::string* err);

// Short description for tray notifications.
std::string describe(const Payload& payload);
