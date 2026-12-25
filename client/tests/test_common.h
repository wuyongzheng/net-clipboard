#pragma once
#include "text.h"
#include "payload.h"
#include <cassert>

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

    Bytes data;
    std::string s;
    assert(encode_text("中\n📊", data));
    assert(data == Bytes({0x2d, 0x4e, 13, 0, 10, 0, 0x3d, 0xd8, 0xca, 0xdc, 0, 0}));
    assert(decode_text(data, s) && s == "中\n📊");
    assert(encode_text("a\rb\r\nc\n", data) && decode_text(data, s) && s == "a\rb\nc\n");
    assert(encode_text("", data) && decode_text(data, s) && s.empty());
    assert(!encode_text(std::string("a\0b", 3), data));
    assert(!decode_text({0, 0xd8, 0, 0}, s));
    assert(!decode_text({0, 0, 1, 0}, s));
    assert(!decode_text({1, 0}, s));
}
