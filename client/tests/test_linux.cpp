#include "test_common.h"
#include "net.h"
#include <iostream>
#include <stdexcept>

static void test_info_output() {
    ClipInfo m;
    m.host = "a\"b\\c";
    m.formats = {{1, 12}, {7, 0}};
    assert(format_info(m, false, "formats") == "Plain text\nPNG\n");
    assert(format_info(m, false, "format_sizes") == "12\n0\n");
    assert(format_info(m, false, "names").empty());
    assert(format_info(m, false, "expires") == "0\n");
    auto json = format_info(m, true, "");
    assert(json.find(R"("host":"a\"b\\c")") != std::string::npos);
    assert(json.find(R"("formats":["Plain text","PNG"])") != std::string::npos);
    assert(json.find(R"("format_sizes":[12,0])") != std::string::npos);
}

int main() {
    test_common();
    test_info_output();
    Keys k;
    std::string err;
    assert(!derive_keys("", k, &err));
    assert(derive_keys(" 测试 pässword ", k, &err));
    assert(hex_encode(k.id) == "11b2c9ca004ed6003bd2250e8687af74e71c788d353fef1e0e254badc078df2a");
    assert(hex_encode(k.key) == "7bba120bb5d8aa00f3639ca1c693a234e501ef895c5078a56fc008afe3cc5ce0");
    Bytes blob, plain;
    for (const auto& input : {Bytes{}, Bytes{1, 2, 3}}) {
        assert(encrypt_blob(k, serialize_info({}, input.size()), input, blob, &err));
        assert(decrypt_blob(k, blob, plain, &err) && plain == input);
        blob.back() ^= 1;
        assert(!decrypt_blob(k, blob, plain, &err) && plain.empty());
    }
    net_lock_mode(Mode::Paster);
    for (Mode mode : {Mode::Copier, Mode::Both}) {
        try {
            net_lock_mode(mode);
            assert(false);
        } catch (const std::runtime_error&) {}
        try {
            net_put_clip({mode, "", k}, blob, {});
            assert(false);
        } catch (const std::runtime_error& e) {
            assert(std::string(e.what()) == "upload disabled");
        }
    }
    std::cout << "Linux and common tests passed\n";
}
