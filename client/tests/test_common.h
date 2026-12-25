#pragma once
#include <algorithm>
#include <cassert>

#include "clipboard_formats.h"
#include "info.h"
#include "text.h"
#include "transfer.h"

inline void test_paths_and_payload() {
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
    Bytes unknown = raw;
    unknown[23] = 255;  // Unknown kind. Skip its data, still validate the length.
    assert(parse_payload(unknown, q) && q.entries.empty());
    unknown.pop_back();
    assert(!parse_payload(unknown, q));
    raw[26] = 0xff;
    assert(!parse_payload(raw, q));
    Bytes packed = serialize_payload(p);
    assert(packed.size() > 9 && packed[4] == 1 && parse_payload(packed, q) && q.entries[0].name == name);
    packed.push_back(0);
    assert(!parse_payload(packed, q));
    p.entries[0].name = long_path + "x";
    assert(serialize_payload(p).empty());
}

inline void test_preview() {
    const std::string name = "资料/中文演示📊.pptx";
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
}

inline void test_byte_string() {
    Payload stream, q;
    ClipInfo info;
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
    assert(!encode_clip(keys, stream, blob, &err) && blob.empty());
}

inline void test_text_conversion() {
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

// Fixed recordings from the pre-refactor v0.4.0 Linux encoder, using test-only
// keys. Compare stored bytes exactly. Zstd output may vary by library version.
inline void test_wire_fixtures() {
    Bytes blob, stored, compressed;
    assert(hex_decode(
        "4e4342325a000000068f48dddccc05322ddeac3c7d113fe16a1c08e91557dc52"
        "39f0e1006513d94558a5379ba612ef9fbf17fdea1d2dfcbb0ed45ab18167cb85"
        "da9fc4771b37eaa9d124ba4855872def47ffb44511dadec3195c285a06332264"
        "c30f05009096b172356f0658313fcce956dc239ad841f1bea2967228212707ab"
        "5bc954afd91251b479c1354fb39213e35891315932dbe4adeda2ffad51a4098d"
        "d700e26ed7cf97a8050206608db12275d773386163c33839", blob));
    assert(hex_decode(
        "4e43503500310000007b68e5cf8b0100000200706301000000020a00e4b8ade6"
        "96872e7478747b00000000000000010000000400000000ff0d0a", stored));
    assert(hex_decode(
        "4e435035012308000028b52ffd602307fd0000b07b68e5cf8b01000002007063"
        "010000000400080000780200fc839f904118", compressed));

    Keys keys{Bytes(32, 1), Bytes(32, 2)};
    std::string err;
    ClipInfo info;
    const Bytes metadata(blob.begin() + 8, blob.begin() + 98);
    assert(decrypt_info(keys, metadata, info, &err));
    assert(info.revision == "9ecd1cd82436c165ea16155119473f66" && info.created_ms == 1700000000123);
    assert(info.host == "pc" && info.files == 1 && info.original_size == 4 && info.packed_size == stored.size());
    assert(info.names.size() == 1 && info.names.front().name == "中文.txt");

    Payload p;
    assert(decode_clip(keys, blob, p, &err));
    assert(serialize_payload(p, false) == stored);
    assert(p.entries.size() == 1 && p.entries[0].name == info.names.front().name);
    assert(p.entries[0].mtime == 123 && p.entries[0].attrs == 1);
    assert(p.entries[0].data == Bytes({0, 255, 13, 10}));
    assert(parse_payload(compressed, p) && p.entries.size() == 1);
    assert(p.entries[0].kind == EntryKind::ByteString && p.entries[0].data == Bytes(2048, 'x'));

    for (size_t n = 0; n < blob.size(); ++n)
        assert(!decode_clip(keys, Bytes(blob.begin(), blob.begin() + n), p, &err));
    assert(p.entries.size() == 1 && p.entries[0].data == Bytes(2048, 'x'));

    // An authenticated envelope can still carry an incomplete NCP5 entry.
    stored.pop_back();
    --stored[5];  // Update the raw body size, leaving the entry length unchanged.
    assert(encrypt_blob(keys, serialize_info(p, stored.size()), stored, blob, &err));
    assert(!decode_clip(keys, blob, p, &err));
    assert(p.entries.size() == 1 && p.entries[0].data == Bytes(2048, 'x'));
}

inline void test_format_metadata() {
    Payload p;
    for (uint8_t id = 1; id <= 9; ++id) {
        auto spec = find_format(id);
        assert(spec && find_format(spec->name) == spec);
        p.entries.push_back({EntryKind::ClipboardFormat, spec->name, Bytes(id, 1)});
    }
    assert(!find_format(kByteStringId) && !find_format("Embed Source"));
    ClipInfo info;
    assert(parse_info(serialize_info(p, 100), info) && info.formats.size() == 9);
    for (size_t i = 0; i < info.formats.size(); ++i) {
        const auto& format = info.formats[i];
        assert(format.id == i + 1 && format.size == i + 1);
        assert(std::string(format.label()) == find_format(format.id)->label);
    }

    // Equal priority drops the last format first. Files always survive.
    p.entries = {{EntryKind::ClipboardFormat, "HTML Format", {1}},
                 {EntryKind::ClipboardFormat, "Rich Text Format", {2}},
                 {EntryKind::File, "a", {3}}};
    Payload smaller = p;
    smaller.entries.erase(smaller.entries.begin() + 1);
    Bytes packed;
    std::vector<std::string> dropped;
    size_t limit = serialize_payload(smaller).size();
    assert(!fit_payload(p, limit, packed, nullptr) && p.entries.size() == 3);
    assert(fit_payload(p, limit, packed, &dropped));
    assert(dropped.size() == 1 && dropped[0] == "Rich Text Format");
    assert(parse_info(serialize_info(p, packed.size()), info));
    assert(info.files == 1 && info.formats.size() == 1 && info.formats[0].id == 6);
    assert(!fit_payload(p, 1, packed, &dropped));
    assert(p.entries.size() == 1 && p.entries[0].kind == EntryKind::File);
}

// Same protocol assertions under native Linux, MinGW and MSVC.
inline void test_common() {
    assert(can_send(Mode::Copier) && !can_fetch(Mode::Copier));
    assert(!can_send(Mode::Paster) && can_fetch(Mode::Paster));
    assert(can_send(Mode::Both) && can_fetch(Mode::Both));
    for (auto mode : {Mode::Unset, static_cast<Mode>(99)})
        assert(!can_send(mode) && !can_fetch(mode));
    for (auto mode : {Mode::Copier, Mode::Paster, Mode::Both})
        assert(parse_mode(mode_name(mode)) == mode);
    assert(parse_mode("") == Mode::Unset && parse_mode("invalid") == Mode::Unset);
    test_paths_and_payload();
    test_preview();
    test_byte_string();
    test_text_conversion();
    test_wire_fixtures();
    test_format_metadata();
}
