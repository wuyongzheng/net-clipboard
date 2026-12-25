#pragma once
#include "config.h"
#include "files.h"
#include "info.h"

// The UI fills in the request before starting the worker. It reads results
// only after the worker posts WM_APP_DONE.
enum class Action { Send, Fetch, Info };

struct Job {
    Action action;
    Keys keys;
    std::wstring url;
    ProxyOptions proxy;
    // Fetch options
    bool paste = false;
    HWND target = nullptr;

    // Results
    ClipInfo info;
    std::string description;
    bool ok = false;
    bool intercepted = false;  // a proxy or the network answered instead of the server
    std::string fail_title;    // notification title on failure; default "Send/Fetch failed"
    std::string err;
    Payload payload;
    std::vector<std::wstring> files;  // fetch: staged top-level files for the clipboard
    DWORD ms = 0;
};

void run_job(Job* job, const StatusFn& set_status);
