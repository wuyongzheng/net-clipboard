#include "config.h"
#include "files.h"
#include "net.h"
#include "text.h"

#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <iostream>
#include <stdexcept>

namespace {
using std::runtime_error;
const char usage[] =
    "Usage: net-clipboard [-v] COMMAND [arguments]\n"
    "  init                           configure this user once\n"
    "  copy, cf, copy-file PATH...    send files and directories\n"
    "  paste, pf, paste-file [-f|--force] [DIR]  extract here or in DIR\n"
    "  cs, copy-string [TEXT]         send UTF-8 text (default: stdin)\n"
    "  ps, paste-string               write UTF-8 text to stdout\n"
    "Use -- before arguments beginning with a dash. -v reports HTTP status and sizes.\n";

std::string stdin_text() {
    char buf[16384];
    std::string data;
    while (std::cin.read(buf, sizeof buf) || std::cin.gcount()) {
        data.append(buf, std::cin.gcount());
        if (data.size() > kMaxPayloadRaw) throw runtime_error("input too large");
    }
    if (!std::cin.eof()) throw runtime_error("cannot read stdin");
    return data;
}

void send(const Config& cfg, bool text, const std::vector<std::string>& args, bool verbose) {
    if (cfg.mode != Mode::Copier) throw runtime_error("paster cannot upload");
    Payload p;
    using namespace std::chrono;
    p.created_unix_ms = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    char host[256]{};
    if (!gethostname(host, sizeof host) && valid_utf8(host)) p.host = host;
    if (text) {
        Entry e{EntryKind::ClipboardFormat, kTextFormat, {}};
        if (!encode_text(args.empty() ? stdin_text() : args.front(), e.data))
            throw runtime_error("expected UTF-8 text without NUL within the 256 MB limit");
        p.entries.push_back(std::move(e));
    } else {
        add_paths(args, p);
    }
    Bytes plain = serialize_payload(p);
    p.entries.clear();
    if (plain.empty()) throw runtime_error("invalid clip or uncompressed body exceeds 256 MB");
    if (plain.size() > kMaxPayload) throw runtime_error("packed clip exceeds 32 MB");
    std::string err;
    Bytes blob;
    if (!encrypt_blob(cfg.keys, plain, blob, &err)) throw runtime_error(err);
    wipe(plain);
    net_put_clip(cfg, blob, verbose);
}

void fetch(const Config& cfg, bool text, const std::string& dir, bool force, bool verbose) {
    Bytes plain;
    std::string err;
    if (!decrypt_blob(cfg.keys, net_get_clip(cfg, verbose), plain, &err)) throw runtime_error(err);
    Payload p;
    if (!parse_payload(plain, p)) throw runtime_error("invalid or incompatible clip (expected NCP4)");
    wipe(plain);
    if (!text) return extract_files(p, dir, force);
    for (const auto& e : p.entries) {
        if (e.kind != EntryKind::ClipboardFormat || e.name != kTextFormat) continue;
        std::string output;
        if (!decode_text(e.data, output)) throw runtime_error("invalid CF_UNICODETEXT");
        if (!std::cout.write(output.data(), output.size()).flush()) throw runtime_error("write to stdout failed");
        return;
    }
    throw runtime_error("clip contains no plain text");
}
}  // namespace

int main(int argc, char** argv) try {
    umask(0077);
    bool verbose = false, force = false, options = true;
    std::string cmd;
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (options && arg == "--") options = false;
        else if (options && (arg == "-v" || arg == "--verbose")) verbose = true;
        else if (options && (arg == "-f" || arg == "--force")) force = true;
        else if (options && (arg == "-h" || arg == "--help")) { std::cout << usage; return 0; }
        else if (options && arg == "--version") { std::cout << NC_VERSION << '\n'; return 0; }
        else if (options && arg.size() > 1 && arg[0] == '-') throw runtime_error("unknown option (see --help)");
        else if (cmd.empty()) cmd = arg;
        else args.push_back(arg);
    }
    bool cf = cmd == "copy" || cmd == "cf" || cmd == "copy-file";
    bool pf = cmd == "paste" || cmd == "pf" || cmd == "paste-file";
    bool cs = cmd == "cs" || cmd == "copy-string";
    bool ps = cmd == "ps" || cmd == "paste-string";
    if ((!pf && force) || !(cf || pf || cs || ps || cmd == "init") ||
        (cf ? args.empty() : args.size() > (pf || cs ? 1u : 0u))) {
        std::cerr << usage;
        return 2;
    }
    if (cmd == "init") {
        init_config();
        return 0;
    }
    const Config cfg = load_config();
    net_lock_mode(cfg.mode);
    if (cf || cs) {
        if (cfg.mode != Mode::Copier) throw runtime_error("paster cannot upload");
        send(cfg, cs, args, verbose);
    } else {
        if (cfg.mode != Mode::Paster) throw runtime_error("paste requires paster mode");
        fetch(cfg, ps, args.empty() ? "." : args.front(), force, verbose);
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << "net-clipboard: " << e.what() << '\n';
    return 1;
}
