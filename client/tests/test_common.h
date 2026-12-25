#pragma once
#include "text.h"
#include "payload.h"
#include <cassert>
#include "info.h"
#include "crypto.h"
#include <algorithm>

// Same protocol assertions under native Linux, MinGW and MSVC.
inline void test_common() {
    std::string name = "资料/中文演示📊.pptx";
    assert(valid_relative_path(name, nullptr));
    assert(valid_relative_path(std::string(253, 'x') + "📊", nullptr));
    assert(!valid_relative_path(std::string(254, 'x') + "📊", nullptr));
    for (const auto* bad : {"\xc0\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xff", "\xe4\xb8",
                            "a//b", "../x", "a/CON.txt", "lpt²", "a\\b", "a:stream"})
        assert(!valid_relative_path(bad, nullptr));
    assert(!valid_relative_path(std::string("a\0b", 3), nullptr));
    std::string long_path;
    for (int i = 0; i < 110; ++i) {
        for (int j = 0; j < 200; ++j) long_path += "文";
        long_path += "/";
    }
    assert(!valid_relative_path(long_path + "x", nullptr));

    Payload p, q;
    p.entries.push_back({EntryKind::File, name, Bytes(4096, 1)});
    Bytes raw = serialize_payload(p, false);
    assert(raw.size() == 9 + 14 + 19 + name.size() + 4096);
    assert(raw[24] == name.size() && raw[25] == 0);
    assert(parse_payload(raw, q) && q.entries[0].name == name);
    raw[26] = 0xff;
    assert(!parse_payload(raw, q));
    Bytes packed = serialize_payload(p);
    assert(packed[4] == 1 && parse_payload(packed, q) && q.entries[0].name == name);
    packed.push_back(0);
    assert(!parse_payload(packed, q));
    p.entries[0].name = long_path + "x";
    assert(serialize_payload(p).empty());

    Payload preview;
    preview.host = std::string(63, 'a') + "中";
    preview.entries.push_back({EntryKind::Directory, "资料", {}});
    preview.entries.push_back({EntryKind::File, name, Bytes(3)});
    preview.entries.push_back({EntryKind::File, std::string(191, 'x'), {}});
    preview.entries.push_back({EntryKind::File, std::string(190, 'x'), {}});
    preview.entries.push_back({EntryKind::ClipboardFormat, kTextFormat, {0, 0}});
    auto meta = serialize_info(preview, 150);
    ClipInfo info;
    assert(meta.size() <= kMaxInfo && parse_info(meta, info));
    assert(info.has_files() && info.has_string() && info.names_truncated);
    assert(info.files == 3 && info.directories == 1 && info.names.size() == 2);
    assert(info.names[0].directory && info.names[0].name == "资料" && info.names[1].name.size() == 190);
    assert(info.host.size() == 63 && info.original_size == 5 && info.packed_size == 150);
    assert(info.revision.size() == 32 && meta != serialize_info(preview, 150));
    for (size_t i = 0; i < meta.size(); ++i)
        assert(!parse_info(Bytes(meta.begin(), meta.begin() + i), info));
    assert(!parse_info(Bytes(kMaxInfo + 1), info));
    preview.host = "host\n\x1b";
    assert(parse_info(serialize_info(preview, 150), info) && info.host == "host??");

    Payload stream;
    stream.entries.push_back({EntryKind::ByteString, "", {0, 255, 13, 10}});
    auto wire = serialize_payload(stream);
    assert(parse_payload(wire, q) && q.entries.size() == 1 && !q.has_files());
    assert(q.entries[0].data == stream.entries[0].data);
    auto m = serialize_info(stream, wire.size());
    Keys keys{Bytes(32, 1), Bytes(32, 2)};
    Bytes blob, other, opened;
    std::string err;
    assert(encrypt_blob(keys, m, wire, blob, &err));
    assert(decrypt_blob(keys, blob, opened, &err) && opened == wire);
    assert(!decrypt_blob(keys, {}, opened, &err) && opened.empty());
    size_t end = 8 + m.size() + kSectionOverhead;
    assert(decrypt_info(keys, Bytes(blob.begin() + 8, blob.begin() + end), info, &err));
    assert(info.has_string() && !info.has_files() && info.formats[0].size == 4);
    assert(encrypt_blob(keys, serialize_info(stream, wire.size()), wire, other, &err));
    std::copy(other.begin(), other.begin() + end, blob.begin());
    assert(!decrypt_blob(keys, blob, opened, &err));  // sections from different uploads
    stream.entries.push_back({EntryKind::File, "a", {}});
    assert(serialize_payload(stream).empty());

    Bytes data;
    std::string s;
    assert(encode_text("中\n📊", data));
    assert(data == Bytes({0x2d, 0x4e, 10, 0, 0x3d, 0xd8, 0xca, 0xdc, 0, 0}));
    assert(decode_text(data, s) && s == "中\n📊");
    assert(encode_text("a\rb\r\nc\n", data) && decode_text(data, s) && s == "a\rb\r\nc\n");
    assert(encode_text("", data) && decode_text(data, s) && s.empty());
    assert(!encode_text(std::string("a\0b", 3), data));
    assert(!decode_text({0, 0xd8, 0, 0}, s));
    assert(!decode_text({0, 0, 1, 0}, s));
    assert(!decode_text({1, 0}, s));
}
