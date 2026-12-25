#include "config.h"
#include "fd.h"
#include "text.h"

#include <fcntl.h>
#include <openssl/crypto.h>
#include <sys/stat.h>
#include <termios.h>

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <sstream>

namespace {
using std::runtime_error;

std::string config_dir() {
    const char* path = getenv("XDG_CONFIG_HOME");
    if (path && *path == '/') return std::string(path) + "/net-clipboard";
    const char* home = getenv("HOME");
    if (!home || *home != '/') throw runtime_error("set HOME or XDG_CONFIG_HOME to an absolute path");
    return std::string(home) + "/.config/net-clipboard";
}

void check_private(int fd, bool dir) {
    struct stat st{};
    if (fstat(fd, &st) < 0) io_error("stat config");
    if (st.st_uid != geteuid() || (st.st_mode & 0777) != (dir ? 0700 : 0600) ||
        (dir ? !S_ISDIR(st.st_mode) : !S_ISREG(st.st_mode)))
        throw runtime_error("config directory and file must be yours with modes 0700 and 0600");
}

int open_config_dir(bool create) {
    std::string dir = config_dir();
    if (create) std::filesystem::create_directories(dir);
    Fd fd(open(dir.c_str(), O_DIRECTORY | O_RDONLY | O_NOFOLLOW));
    if (fd.get() < 0) io_error("cannot open " + dir + " (run net-clipboard init first)");
    check_private(fd.get(), true);
    return fd.release();
}

std::string trim(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r\n");
    return start == s.npos ? "" : s.substr(start, s.find_last_not_of(" \t\r\n") - start + 1);
}

std::string prompt(const char* label, bool secret = false) {
    std::cerr << label;
    termios saved{};
    bool tty = secret && isatty(STDIN_FILENO);
    if (tty) {
        if (tcgetattr(STDIN_FILENO, &saved)) io_error("terminal");
        termios hidden = saved;
        hidden.c_lflag &= ~ECHO;
        if (tcsetattr(STDIN_FILENO, TCSANOW, &hidden)) io_error("terminal");
    }
    std::string line;
    std::getline(std::cin, line);
    if (tty) {
        if (tcsetattr(STDIN_FILENO, TCSANOW, &saved)) io_error("terminal");
        std::cerr << '\n';
    }
    if (!std::cin || !valid_utf8(line)) throw runtime_error("expected a UTF-8 input line");
    if (secret) return line;
    return trim(line);
}

std::string server_url(std::string url) {
    size_t scheme = url.rfind("https://", 0) == 0 ? 8 : url.rfind("http://", 0) == 0 ? 7 : 0;
    if (!scheme || url.size() <= scheme || url[scheme] == '/' ||
        url.find_first_of(" \t\r\n?#@\\") != url.npos || !valid_utf8(url))
        throw runtime_error("expected an http:// or https:// server URL without credentials, query or fragment");
    while (url.back() == '/') url.pop_back();
    return url;
}
}  // namespace

void init_config() {
    Fd dir(open_config_dir(true));
    struct stat st{};
    if (fstatat(dir.get(), "config.ini", &st, AT_SYMLINK_NOFOLLOW) == 0 || errno != ENOENT)
        throw runtime_error("configuration already exists or is inaccessible at " + config_dir());
    std::string mode = prompt("Mode (paster/copier) [paster]: ");
    if (mode.empty()) mode = "paster";
    if (mode != "paster" && mode != "copier") throw runtime_error("invalid mode");
    std::string server = server_url(prompt("Server URL: "));
    std::string user = prompt("Username: ");
    if (user.empty() || user.find('\r') != user.npos) throw runtime_error("invalid username");
    std::string password = prompt("Password: ", true);
    if (password.empty()) throw runtime_error("password required");
    Keys keys;
    std::string err;
    bool ok = derive_keys(user, password, keys, &err);
    OPENSSL_cleanse(password.data(), password.size());
    if (!ok) throw runtime_error(err);

    Fd fd(openat(dir.get(), "config.ini", O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600));
    if (fd.get() < 0) io_error("create config.ini");
    std::string data = "[net-clipboard]\nmode=" + mode + "\nserver=" + server + "\nusername=" + user +
                       "\nkey=" + hex_encode(keys.id) + hex_encode(keys.key) + "\n";
    fd.write_all(data.data(), data.size());
    if (close(fd.release())) io_error("close config.ini");
    std::cerr << "Saved " << config_dir() << "/config.ini\n";
}

Config load_config() {
    Fd dir(open_config_dir(false));
    Fd fd(openat(dir.get(), "config.ini", O_RDONLY | O_NOFOLLOW | O_NONBLOCK));
    if (fd.get() < 0) io_error("open config.ini (run net-clipboard init first)");
    check_private(fd.get(), false);
    std::string data;
    char buf[4096];
    for (;;) {
        ssize_t n = read(fd.get(), buf, sizeof buf);
        if (n < 0) io_error("read config.ini");
        if (!n) break;
        data.append(buf, n);
        if (data.size() > 65536) throw runtime_error("configuration too large");
    }
    Config conf;
    std::istringstream input(data);
    std::string line;
    while (std::getline(input, line)) {
        auto eq = line.find('=');
        if (eq == line.npos) continue;
        auto name = trim(line.substr(0, eq)), value = trim(line.substr(eq + 1));
        if (name == "mode") {
            if (conf.mode != Mode::Unset) throw runtime_error("duplicate mode in config.ini");
            if (value == "paster") conf.mode = Mode::Paster;
            else if (value == "copier") conf.mode = Mode::Copier;
            else throw runtime_error("invalid mode in config.ini");
        } else if (name == "server") {
            conf.server = server_url(value);
        } else if (name == "key") {
            if (value.size() != 128 || !hex_decode(value.substr(0, 64), conf.keys.id) ||
                !hex_decode(value.substr(64), conf.keys.key)) throw runtime_error("invalid key in config.ini");
        }
    }
    if (conf.mode == Mode::Unset || conf.server.empty() || conf.keys.key.empty())
        throw runtime_error("incomplete config.ini");
    return conf;
}
