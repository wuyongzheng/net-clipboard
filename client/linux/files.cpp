#include "files.h"
#include "fd.h"
#include "text.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>

#include <filesystem>
#include <map>
#include <memory>
#include <set>

namespace {
using std::runtime_error;
constexpr int dir_flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
constexpr int64_t epoch = 11644473600LL;
constexpr int64_t ticks = 10000000;

uint64_t to_filetime(timespec t) {
    if (t.tv_sec < -epoch || t.tv_sec > int64_t(UINT64_MAX / ticks) - epoch - 1) return 0;
    return uint64_t(t.tv_sec + epoch) * ticks + t.tv_nsec / 100;
}

void check_name(const std::string& name) {
    std::string why;
    if (!valid_relative_path(name, &why)) throw runtime_error("invalid file path: " + why);
}

void collect(int parent, const std::string& local, const std::string& name, Payload& p, size_t& remaining) {
    struct stat st{};
    if (fstatat(parent, local.c_str(), &st, AT_SYMLINK_NOFOLLOW)) io_error("stat source");
    if (S_ISLNK(st.st_mode)) return;
    check_name(name);
    bool dir = S_ISDIR(st.st_mode);
    if (!dir && !S_ISREG(st.st_mode)) throw runtime_error("only regular files and directories are supported");
    Fd fd(openat(parent, local.c_str(), dir ? dir_flags : O_RDONLY | O_NOFOLLOW | O_NONBLOCK));
    if (fd.get() < 0 || fstat(fd.get(), &st)) io_error("open source");
    if (!dir && !S_ISREG(st.st_mode)) throw runtime_error("source file changed");
    size_t overhead = kEntryHeader + name.size();
    if (overhead > remaining || (!dir && uint64_t(st.st_size) > remaining - overhead))
        throw runtime_error("uncompressed clip exceeds 256 MB");
    remaining -= overhead;
    Entry e{dir ? EntryKind::Directory : EntryKind::File, name, {}, to_filetime(st.st_mtim),
            (st.st_mode & 0222) ? 0u : 1u};
    if (!dir) {
        remaining -= st.st_size;
        e.data.resize(st.st_size);
        size_t pos = 0;
        while (pos < e.data.size()) {
            ssize_t n = read(fd.get(), e.data.data() + pos, e.data.size() - pos);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) io_error("read source");
            if (!n) throw runtime_error("source file shrank during copy");
            pos += n;
        }
        char extra;
        if (read(fd.get(), &extra, 1) != 0) throw runtime_error("source file changed during copy");
    }
    p.entries.push_back(std::move(e));
    if (!dir) return;

    DIR* raw = fdopendir(fd.get());
    if (!raw) io_error("open source directory");
    fd.release();  // fdopendir took ownership
    auto cleanup = [](DIR* d) { closedir(d); };
    std::unique_ptr<DIR, decltype(cleanup)> stream(raw, cleanup);
    for (;;) {
        errno = 0;
        dirent* item = readdir(raw);
        if (!item) {
            if (errno) io_error("read source directory");
            break;
        }
        std::string child = item->d_name;
        if (child != "." && child != "..") collect(dirfd(raw), child, name + "/" + child, p, remaining);
    }
}

// Resolve every component separately. O_NOFOLLOW on the last component alone
// would still allow an existing intermediate symlink to redirect the write.
int walk(int root, const std::string& path, bool create, bool allow_missing) {
    Fd dir(dup(root));
    if (dir.get() < 0) io_error("duplicate directory descriptor");
    for (size_t pos = 0; pos < path.size();) {
        size_t end = path.find('/', pos);
        auto part = path.substr(pos, end - pos);
        if (!part.empty() && part != ".") {
            if (create && mkdirat(dir.get(), part.c_str(), 0700) && errno != EEXIST) io_error("mkdir");
            int next = openat(dir.get(), part.c_str(), dir_flags);
            if (next < 0) {
                if (allow_missing && errno == ENOENT) return -1;
                io_error("open destination directory (symlinks are refused)");
            }
            dir.reset(next);
        }
        if (end == path.npos) break;
        pos = end + 1;
    }
    return dir.release();
}

void put_file(int parent, const std::string& leaf, const Entry& e, bool force, bool dry_run) {
    struct stat st{};
    if (fstatat(parent, leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!S_ISREG(st.st_mode)) throw runtime_error("refusing to replace a symlink or non-regular file");
        if (!force) throw runtime_error("destination file exists (use --force to replace)");
        // Replace the directory entry so we never modify another hard link.
        if (!dry_run && unlinkat(parent, leaf.c_str(), 0)) io_error("replace destination file");
    } else if (errno != ENOENT) {
        io_error("check destination file");
    }
    if (dry_run) return;
    Fd fd(openat(parent, leaf.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, e.attrs & 1 ? 0400 : 0600));
    if (fd.get() < 0) io_error("create file");
    fd.write_all(e.data.data(), e.data.size());
    if (e.mtime) {
        timespec times[] = {{0, UTIME_OMIT}, {int64_t(e.mtime / ticks) - epoch, long(e.mtime % ticks) * 100}};
        if (futimens(fd.get(), times)) io_error("set modification time");
    }
    if (close(fd.release())) io_error("close file");
}
}  // namespace

void add_paths(const std::vector<std::string>& paths, Payload& p) {
    size_t remaining = kMaxPayloadRaw - kBodyHeader - p.host.size();
    std::set<std::string> names;
    for (const auto& path : paths) {
        std::filesystem::path local(path);
        while (!local.has_filename() && local.has_relative_path()) local = local.parent_path();
        if (local.filename() == "." || local.filename() == "..") local = std::filesystem::canonical(local);
        std::string name = local.filename().native();
        if (!names.insert(name).second) throw runtime_error("duplicate top-level name");
        collect(AT_FDCWD, local.native(), name, p, remaining);
    }
    if (p.entries.empty()) throw runtime_error("no files or directories to copy");
}

void extract_files(const Payload& p, const std::string& destination, bool force) {
    if (!p.has_files()) throw runtime_error("clip contains no files or directories");
    if (destination.empty()) throw runtime_error("empty destination");
    Fd base(open(destination.front() == '/' ? "/" : ".", dir_flags));
    if (base.get() < 0) io_error("open destination");
    Fd root(walk(base.get(), destination, false, false));

    // Check the entire tree before creating anything, including parents
    // implied by files from Windows virtual-file providers.
    long limit = fpathconf(root.get(), _PC_NAME_MAX);
    std::map<std::string, bool> types;
    for (const auto& e : p.entries) {
        if (e.kind == EntryKind::ClipboardFormat) continue;
        check_name(e.name);
        // A valid Windows component may exceed a Linux filesystem's byte limit.
        for (size_t start = 0; limit > 0;) {
            size_t end = e.name.find('/', start);
            size_t n = (end == e.name.npos ? e.name.size() : end) - start;
            if (n > size_t(limit)) throw runtime_error("filename too long for destination filesystem");
            if (end == e.name.npos) break;
            start = end + 1;
        }
        if (!types.emplace(e.name, e.kind == EntryKind::Directory).second)
            throw runtime_error("duplicate path in clip");
    }
    for (bool dry_run : {true, false}) {
        for (const auto& e : p.entries) {
            if (e.kind == EntryKind::ClipboardFormat) continue;
            if (dry_run) {
                for (size_t pos = e.name.find('/'); pos != e.name.npos; pos = e.name.find('/', pos + 1)) {
                    auto it = types.find(e.name.substr(0, pos));
                    if (it != types.end() && !it->second) throw runtime_error("file used as a directory in clip");
                }
            }
            if (e.kind == EntryKind::Directory) {
                Fd dir(walk(root.get(), e.name, !dry_run, dry_run));
            } else {
                size_t slash = e.name.rfind('/');
                Fd parent(walk(root.get(), slash == e.name.npos ? "" : e.name.substr(0, slash), !dry_run, dry_run));
                if (parent.get() >= 0) put_file(parent.get(), e.name.substr(slash + 1), e, force, dry_run);
            }
        }
    }
}
