#include "output.h"

#include <cstdio>

namespace {
std::string quote(const std::string& s) {
    std::string out = "\"";
    for (unsigned char ch : s) {
        if (ch < 32) {
            char buf[7];
            snprintf(buf, sizeof buf, "\\u%04x", unsigned(ch));
            out += buf;
        } else {
            if (ch == '"' || ch == '\\') out += '\\';
            out += static_cast<char>(ch);
        }
    }
    return out + '"';
}

struct Field {
    std::string key, text, json;
};

Field number(const char* key, uint64_t n) {
    auto value = std::to_string(n);
    return {key, value, value};
}

Field boolean(const char* key, bool value) {
    auto s = value ? "true" : "false";
    return {key, s, s};
}

Field list(const char* key, const std::vector<std::string>& items) {
    Field f{key, "", "["};
    for (const auto& item : items) {
        if (!f.text.empty()) {
            f.text += '\n';
            f.json += ',';
        }
        f.text += item;
        f.json += quote(item);
    }
    f.json += ']';
    return f;
}

std::vector<Field> fields(const ClipInfo& m) {
    std::vector<std::string> names, labels;
    for (const auto& item : m.names) names.push_back(item.name);
    for (const auto& f : m.formats) labels.push_back(f.label());
    Field lengths{"format_sizes", "", "["};
    for (const auto& f : m.formats) {
        if (!lengths.text.empty()) {
            lengths.text += '\n';
            lengths.json += ',';
        }
        lengths.text += std::to_string(f.size);
        lengths.json += std::to_string(f.size);
    }
    lengths.json += ']';
    return {
        {"revision", m.revision, quote(m.revision)},
        number("created_ms", m.created_ms), number("age", age_seconds(m.created_ms)), number("expires", m.expires),
        {"host", m.host, quote(m.host)},
        number("original_size", m.original_size), number("packed_size", m.packed_size),
        number("files", m.files), number("directories", m.directories), list("names", names),
        boolean("names_truncated", m.names_truncated), list("formats", labels), lengths,
        boolean("has_string", m.has_string()), boolean("has_files", m.has_files())
    };
}
}  // namespace

bool valid_field(const std::string& name) {
    for (const auto& f : fields(ClipInfo{}))
        if (f.key == name) return true;
    return false;
}

std::string format_info(const ClipInfo& m, bool json, const std::string& field) {
    if (!json && field.empty()) return describe_info(m);
    std::string out = "{";
    for (const auto& f : fields(m)) {
        if (field == f.key) return f.text.empty() && f.json == "[]" ? "" : f.text + "\n";
        if (out.size() > 1) out += ',';
        out += quote(f.key) + ":" + f.json;
    }
    return out + "}\n";
}
