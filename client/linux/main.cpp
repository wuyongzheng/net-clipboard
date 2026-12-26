#include "config.h"
#include "files.h"
#include "net.h"
#include "nc_version.h"
#include "text.h"
#include "transfer.h"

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
    "  info, i [--json|-f FIELD]      inspect metadata in any mode\n"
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
    if (!can_send(cfg.mode)) throw runtime_error("paster cannot upload");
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
    std::string err;
    Bytes blob;
    if (!encode_clip(cfg.keys, p, blob, &err)) throw runtime_error(err);
    p.entries.clear();
    net_put_clip(cfg, blob, feedback);
}

void write_output(const char* data, size_t size) {
    if (size && !std::cout.write(data, size).flush()) throw runtime_error("write to stdout failed");
}

void fetch(const Config& cfg, bool bytes, const std::string& dir, bool force, Feedback feedback) {
    std::string err;
    Payload p;
    if (!decode_clip(cfg.keys, net_get_clip(cfg, feedback), p, &err)) throw runtime_error(err);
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

enum class Command { None, Help, Version, Init, Info, CopyFile, PasteFile, CopyString, PasteString };

struct Options {
    Command command = Command::None;
    bool verbose = false, quiet = false, force = false, json = false;
    std::string field;
    std::vector<std::string> args;
};

Command parse_command(const std::string& name) {
    if (name == "init") return Command::Init;
    if (name == "info" || name == "i") return Command::Info;
    if (name == "copy" || name == "cf" || name == "copy-file") return Command::CopyFile;
    if (name == "paste" || name == "pf" || name == "paste-file") return Command::PasteFile;
    if (name == "cs" || name == "copy-string") return Command::CopyString;
    if (name == "ps" || name == "paste-string") return Command::PasteString;
    throw CliError(2, usage);
}

Options parse_options(int argc, char** argv) {
    Options opts;
    bool parse_flags = true;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (!parse_flags || arg.size() < 2 || arg[0] != '-') {
            if (opts.command == Command::None) opts.command = parse_command(arg);
            else opts.args.push_back(arg);
            continue;
        }
        if (arg == "--") parse_flags = false;
        else if (arg == "-v" || arg == "--verbose") opts.verbose = true;
        else if (arg == "-q" || arg == "--quiet") opts.quiet = true;
        else if (arg == "--json") opts.json = true;
        else if (arg == "--field" || (arg == "-f" && opts.command == Command::Info)) {
            if (++i == argc || !opts.field.empty() || !valid_field(argv[i]))
                throw CliError(2, "expected one valid field (see --help)");
            opts.field = argv[i];
        } else if (arg == "-f" || arg == "--force") opts.force = true;
        else if (arg == "-h" || arg == "--help") { opts.command = Command::Help; return opts; }
        else if (arg == "--version") { opts.command = Command::Version; return opts; }
        else throw CliError(2, "unknown option (see --help)");
    }
    return opts;
}

bool valid_arguments(const Options& opts) {
    if (opts.force && opts.command != Command::PasteFile) return false;
    if ((opts.json || !opts.field.empty()) && opts.command != Command::Info) return false;

    switch (opts.command) {
        case Command::CopyFile: return !opts.args.empty();
        case Command::PasteFile:
        case Command::CopyString: return opts.args.size() <= 1;
        case Command::Info: return opts.args.empty() && (!opts.json || opts.field.empty());
        case Command::Init:
        case Command::PasteString: return opts.args.empty();
        default: return false;
    }
}
}  // namespace

int main(int argc, char** argv) try {
    umask(0077);
    const Options opts = parse_options(argc, argv);
    if (opts.command == Command::Help) { std::cout << usage; return 0; }
    if (opts.command == Command::Version) { std::cout << NC_VERSION << '\n'; return 0; }
    if (!valid_arguments(opts)) { std::cerr << usage; return 2; }
    if (opts.command == Command::Init) { init_config(); return 0; }

    const Config cfg = load_config();
    net_lock_mode(cfg.mode);
    Feedback feedback{opts.verbose, !opts.quiet && isatty(STDERR_FILENO)};
    if (opts.command == Command::Info) {
        auto out = format_info(net_get_info(cfg, feedback), opts.json, opts.field);
        write_output(out.data(), out.size());
    } else if (opts.command == Command::CopyFile || opts.command == Command::CopyString) {
        if (!can_send(cfg.mode)) throw runtime_error("paster cannot upload");
        send(cfg, opts.command == Command::CopyString, opts.args, feedback);
    } else {
        if (!can_fetch(cfg.mode)) throw runtime_error("paste requires paster or both mode");
        fetch(cfg, opts.command == Command::PasteString, opts.args.empty() ? "." : opts.args.front(), opts.force, feedback);
    }
    return 0;
} catch (const CliError& e) {
    std::cerr << "net-clipboard: " << e.what() << '\n';
    return e.status;
} catch (const std::exception& e) {
    std::cerr << "net-clipboard: " << e.what() << '\n';
    return 1;
}
