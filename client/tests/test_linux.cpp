#include "test_common.h"
#include "net.h"
#include <iostream>
#include <stdexcept>

int main() {
    test_common();
    Keys k;
    std::string err;
    assert(derive_keys("alice", "pässword", k, &err));
    assert(hex_encode(k.id) == "60ad5b0e7894e89b66ae5b8973a312a3385230793baebc8a348c1f4bd8229d37");
    Bytes blob, plain;
    for (const auto& input : {Bytes{}, Bytes{1, 2, 3}}) {
        assert(encrypt_blob(k, serialize_info({}, input.size()), input, blob, &err));
        assert(decrypt_blob(k, blob, plain, &err) && plain == input);
        blob.back() ^= 1;
        assert(!decrypt_blob(k, blob, plain, &err) && plain.empty());
    }
    net_lock_mode(Mode::Paster);
    try {
        net_lock_mode(Mode::Copier);
        assert(false);
    } catch (const std::runtime_error&) {}
    try {
        net_put_clip({Mode::Copier, "", k}, blob, {});
        assert(false);
    } catch (const std::runtime_error& e) {
        assert(std::string(e.what()) == "upload disabled");
    }
    std::cout << "Linux and common tests passed\n";
}
