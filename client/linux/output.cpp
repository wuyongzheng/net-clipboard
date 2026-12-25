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

Field scalar(const char* key, const std::string& value) {
    return {key, value + '\n', value};
}

Field number(const char* key, uint64_t n) {
    return scalar(key, std::to_string(n));
}

Field boolean(const char* key, bool value) {
    return scalar(key, value ? "true" : "false");
}

Field list(const char* key, const std::vector<std::string>& items, bool numeric = false) {
    Field f{key, "", "["};
    for (const auto& item : items) {
        if (!f.text.empty()) f.json += ',';
        f.text += item + '\n';
        f.json += numeric ? item : quote(item);
    }
    f.json += ']';
    return f;
}

std::vector<Field> fields(const ClipInfo& m) {
    std::vector<std::string> names, labels, lengths;
    for (const auto& item : m.names) names.push_back(item.name);
    for (const auto& f : m.formats) {
        labels.push_back(f.label());
        lengths.push_back(std::to_string(f.size));
    }
    return {
        {"revision", m.revision + '\n', quote(m.revision)},
        number("created_ms", m.created_ms), number("age", age_seconds(m.created_ms)), number("expires", m.expires),
        {"host", m.host + '\n', quote(m.host)},
        number("original_size", m.original_size), number("packed_size", m.packed_size),
        number("files", m.files), number("directories", m.directories), list("names", names),
        boolean("names_truncated", m.names_truncated), list("formats", labels),
        list("format_sizes", lengths, true),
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
        if (field == f.key) return f.text;
        if (out.size() > 1) out += ',';
        out += quote(f.key) + ":" + f.json;
    }
    return out + "}\n";
}
