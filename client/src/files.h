// Files on the clipboard.
//
// Copier: the files Explorer put on the clipboard (CF_HDROP), folders
// included recursively, or, if there are none, "virtual files" offered via
// FileGroupDescriptor/FileContents (Outlook attachments, files inside a ZIP
// folder, ...). They become File/Directory payload entries with '/'-separated
// relative paths.
//
// Paster: the entries are written to a new folder under
// %TEMP%\net-clipboard\, marked as downloaded from the Internet
// (Zone.Identifier, zone 3), and the top-level items are put on the clipboard
// as a normal file copy (see write_clipboard()).
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "payload.h"

// Receives short status texts such as "Reading files (3 of 10)".
using StatusFn = std::function<void(const std::string&)>;

// True if path is a '/'-separated relative path whose components are all
// valid Windows file names (no "..", drive letters, reserved names, ...).
bool valid_relative_path(const std::string& path, std::string* why);

// Copier: adds the files on the clipboard to p. Returns true (adding
// nothing) if there are none. Must run on a thread that called
// OleInitialize (for virtual files).
bool read_clipboard_files(Payload& p, const StatusFn& status, std::string* err);

// Adds the given absolute paths (files or folders, recursively) to p.
// Exposed for tests.
bool add_paths(const std::vector<std::wstring>& paths, Payload& p, const StatusFn& status, std::string* err);

// Paster: %TEMP%\net-clipboard\ (with trailing backslash).
std::wstring staging_root();

// Deletes everything below root (previous fetches). Failures are logged.
void clean_staging(const std::wstring& root);

// Deletes everything below root, then writes p's files and folders into a
// new folder below it. *top receives the full paths of the top-level items,
// for the clipboard; it stays empty if p has no files.
bool stage_files(const Payload& p, const std::wstring& root, std::vector<std::wstring>* top,
                 const StatusFn& status, std::string* err);
