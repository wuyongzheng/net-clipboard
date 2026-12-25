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
    "Usage: net-clipboard [-v|-q] COMMAND [arguments]\n"
    "  init                           configure this user once\n"
    "  info, i [--json|-f FIELD]      inspect metadata in either role\n"
    "  copy, cf, copy-file PATH...    send files and directories\n"
    "  paste, pf, paste-file [-f|--force] [DIR]  extract here or in DIR\n"
    "  cs, copy-string [STRING]       send bytes (default: stdin)\n"
    "  ps, paste-string               write bytes or Windows plain text to stdout\n"
    "Info fields (--field or -f): revision created_ms age expires host original_size\n"
    "  packed_size files directories names names_truncated formats format_sizes has_string has_files\n"
    "Use -- before arguments beginning with a dash. -v reports HTTP status and sizes.\n"
    "-q suppresses terminal progress and transfer summaries.\n";

void read_stdin(Bytes& data) {
    char buf[16384];
    while (std::cin.read(buf, sizeof buf) || std::cin.gcount()) {
        data.insert(data.end(), buf, buf + std::cin.gcount());
        if (data.size() > kMaxPayloadRaw) throw runtime_error("input too large");
    }
    if (!std::cin.eof()) throw runtime_error("cannot read stdin");
}

void send(const Config& cfg, bool bytes, const std::vector<std::string>& args, Feedback feedback) {
    if (cfg.mode != Mode::Copier) throw runtime_error("paster cannot upload");
    Payload p;
    using namespace std::chrono;
    p.created_unix_ms = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    char host[256]{};
    if (!gethostname(host, sizeof host) && valid_utf8(host)) p.host = host;
    if (bytes) {
        Entry e{EntryKind::ByteString, "", {}};
        if (args.empty()) read_stdin(e.data);
        else e.data.assign(args.front().begin(), args.front().end());
        p.entries.push_back(std::move(e));
    } else {
        add_paths(args, p);
    }
    Bytes plain = serialize_payload(p);
    if (plain.empty()) throw runtime_error("invalid clip or uncompressed body exceeds 256 MB");
    if (plain.size() > kMaxPayload) throw runtime_error("packed clip exceeds 32 MB");
    Bytes metadata = serialize_info(p, plain.size());
    p.entries.clear();
    std::string err;
    Bytes blob;
    if (!encrypt_blob(cfg.keys, metadata, plain, blob, &err)) throw runtime_error(err);
    wipe(plain);
    net_put_clip(cfg, blob, feedback);
}

void write_output(const char* data, size_t size) {
    if (size && !std::cout.write(data, size).flush()) throw runtime_error("write to stdout failed");
}

void fetch(const Config& cfg, bool bytes, const std::string& dir, bool force, Feedback feedback) {
    Bytes plain;
    std::string err;
    if (!decrypt_blob(cfg.keys, net_get_clip(cfg, feedback), plain, &err)) throw runtime_error(err);
    Payload p;
    if (!parse_payload(plain, p)) throw runtime_error("invalid or incompatible clip (expected NCP5)");
    wipe(plain);
    if (!bytes) {
        if (!p.has_files()) throw CliError(4, "clip contains no files or directories");
        extract_files(p, dir, force);
        if (feedback.interactive) {
            size_t files = 0, dirs = 0;
            for (const auto& e : p.entries) {
                files += e.kind == EntryKind::File;
                dirs += e.kind == EntryKind::Directory;
            }
            std::cerr << "Extracted " << files << " file(s), " << dirs << " directory entries ("
                      << format_size(p.file_size()) << ")\n";
        }
        return;
    }
    for (const auto& e : p.entries) {
        if (e.kind == EntryKind::ByteString)
            return write_output(reinterpret_cast<const char*>(e.data.data()), e.data.size());
        if (e.kind != EntryKind::ClipboardFormat || e.name != kTextFormat) continue;
        std::string output;
        if (!decode_text(e.data, output)) throw runtime_error("invalid CF_UNICODETEXT");
        return write_output(output.data(), output.size());
    }
    throw CliError(4, "clip contains no plain text or byte string");
}
}  // namespace

int main(int argc, char** argv) try {
    umask(0077);
    bool verbose = false, quiet = false, force = false, options = true, json = false;
    std::string cmd, field;
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (options && arg == "--") options = false;
        else if (options && (arg == "-v" || arg == "--verbose")) verbose = true;
        else if (options && (arg == "-q" || arg == "--quiet")) quiet = true;
        else if (options && arg == "--json") json = true;
        else if (options && (arg == "--field" || (arg == "-f" && (cmd == "info" || cmd == "i")))) {
            if (++i == argc || !field.empty() || !valid_field(argv[i])) throw CliError(2, "expected one valid field (see --help)");
            field = argv[i];
        } else if (options && (arg == "-f" || arg == "--force")) force = true;
        else if (options && (arg == "-h" || arg == "--help")) { std::cout << usage; return 0; }
        else if (options && arg == "--version") { std::cout << NC_VERSION << '\n'; return 0; }
        else if (options && arg.size() > 1 && arg[0] == '-') throw CliError(2, "unknown option (see --help)");
        else if (cmd.empty()) cmd = arg;
        else args.push_back(arg);
    }
    bool cf = cmd == "copy" || cmd == "cf" || cmd == "copy-file";
    bool pf = cmd == "paste" || cmd == "pf" || cmd == "paste-file";
    bool cs = cmd == "cs" || cmd == "copy-string";
    bool ps = cmd == "ps" || cmd == "paste-string";
    bool info = cmd == "info" || cmd == "i";
    if ((!pf && force) || (!info && (json || !field.empty())) || (json && !field.empty()) ||
        !(cf || pf || cs || ps || info || cmd == "init") ||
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
    Feedback feedback{verbose, !quiet && isatty(STDERR_FILENO)};
    if (info) {
        auto out = format_info(net_get_info(cfg, feedback), json, field);
        write_output(out.data(), out.size());
    } else if (cf || cs) {
        if (cfg.mode != Mode::Copier) throw runtime_error("paster cannot upload");
        send(cfg, cs, args, feedback);
    } else {
        if (cfg.mode != Mode::Paster) throw runtime_error("paste requires paster mode");
        fetch(cfg, ps, args.empty() ? "." : args.front(), force, feedback);
    }
    return 0;
} catch (const CliError& e) {
    std::cerr << "net-clipboard: " << e.what() << '\n';
    return e.status;
} catch (const std::exception& e) {
    std::cerr << "net-clipboard: " << e.what() << '\n';
    return 1;
}
