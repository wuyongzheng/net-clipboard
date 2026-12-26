#include "jobs.h"

#include <ole2.h>

#include "clipboard.h"
#include "log.h"
#include "net.h"
#include "transfer.h"

namespace {
std::string host_name() {
    wchar_t buf[256];
    DWORD n = 256;
    return GetComputerNameW(buf, &n) ? to_utf8(std::wstring(buf, n)) : std::string("?");
}

void run_send(Job* j, const StatusFn& set_status) {
    // Paster: there is no upload path. net_put_clip() also refuses.
    if (!can_send(net_locked_mode())) {
        j->err = "refused: upload is disabled in this mode";
        return;
    }
    set_status("Reading clipboard");
    Payload p;
    std::string seen;
    if (!read_clipboard(nullptr, p, &seen, &j->err)) return;
    log_info("clipboard formats: %s", seen.empty() ? "(empty)" : seen.c_str());
    if (!read_clipboard_files(p, set_status, &j->err)) return;
    if (p.entries.empty()) {
        j->fail_title = "Nothing to send";
        j->err = "The clipboard has no supported content.";
        return;
    }
    p.created_unix_ms = now_unix_ms();
    p.host = host_name();
    set_status("Compressing " + format_size(p.data_size()));
    std::vector<std::string> dropped;
    Bytes blob;
    bool encoded = encode_clip(j->keys, p, blob, &j->err, &dropped);
    for (const auto& d : dropped)
        log_info("dropped \"%s\" to stay within %s", d.c_str(), format_size(kMaxPayload).c_str());
    if (!encoded) return;
    j->description = describe(p);
    p.entries.clear();
    log_info("sending %s, %s encrypted", j->description.c_str(), format_size(blob.size()).c_str());
    set_status("Uploading " + format_size(blob.size()));
    j->ok = net_put_clip(j->proxy, clip_url(j->server, j->keys.id), blob, &j->err, &j->intercepted) == NetStatus::Ok;
}

void run_fetch(Job* j, const StatusFn& set_status) {
    set_status("Downloading");
    Bytes blob;
    DWORD last = 0;
    auto progress = [&last, &set_status](uint64_t done, uint64_t total) {
        DWORD now = GetTickCount();
        if (done && now - last < 200) return;
        last = now;
        std::string status = "Downloading " + format_size(done);
        if (total) status += " of " + format_size(total) + " (" + std::to_string(done * 100 / total) + "%)";
        set_status(status);
    };
    NetStatus st = net_get_clip(j->proxy, clip_url(j->server, j->keys.id), blob, &j->err, progress, &j->intercepted);
    if (st != NetStatus::Ok) return;
    set_status("Decrypting");
    if (!decode_clip(j->keys, blob, j->payload, &j->err)) return;
    if (!prepare_clipboard(j->payload, &j->err)) return;
    j->description = describe(j->payload);
    if (j->payload.has_files()) set_status("Writing files");
    j->ok = stage_files(j->payload, staging_root(), &j->files, set_status, &j->err);
    // The clipboard needs only the formats now.
    auto& es = j->payload.entries;
    for (auto& e : es)
        if (e.kind != EntryKind::ClipboardFormat) Bytes().swap(e.data);
}

}  // namespace

void run_job(Job* j, const StatusFn& set_status) {
    // OLE: virtual files on the clipboard; COM: image conversion.
    HRESULT hr = OleInitialize(nullptr);
    DWORD start = GetTickCount();
    switch (j->action) {
        case Action::Send: run_send(j, set_status); break;
        case Action::Fetch: run_fetch(j, set_status); break;
        case Action::Info: {
            set_status("Checking clipboard info");
            NetStatus st = net_get_info(j->proxy, clip_url(j->server, j->keys.id), j->keys, j->info,
                                        &j->err, &j->intercepted);
            j->ok = st == NetStatus::Ok;
            break;
        }
    }
    wipe(j->keys.key);
    j->ms = GetTickCount() - start;
    if (SUCCEEDED(hr)) OleUninitialize();
}
