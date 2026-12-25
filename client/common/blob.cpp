#include "crypto.h"
#include <algorithm>
#include "info.h"
#include "wire.h"

static const char kSaltPrefix[] = "net-clipboard/v1/";

bool derive_keys(const std::string& u, const std::string& p, Keys& out, std::string* err) {
    Bytes pw(p.begin(), p.end());
    constexpr size_t prefix_len = sizeof kSaltPrefix - 1;
    Bytes salt(prefix_len + u.size());
    auto username = std::copy_n(kSaltPrefix, prefix_len, salt.begin());
    std::copy(u.begin(), u.end(), username);
    Bytes master;
    bool ok = pbkdf2_sha256(pw, salt, kKdfIterations, 32, master);
    wipe(pw);
    if (ok) ok = hmac_sha256(master, Bytes{'i', 'd'}, out.id) && hmac_sha256(master, Bytes{'e', 'n', 'c'}, out.key);
    wipe(master);
    if (!ok && err) *err = "key derivation failed";
    return ok;
}

namespace {
Bytes section_aad(const Keys& k, char kind) {
    const uint8_t prefix[] = {'N', 'C', 'B', '2', static_cast<uint8_t>(kind)};
    Bytes aad(sizeof prefix + k.id.size());
    auto id = std::copy_n(prefix, sizeof prefix, aad.begin());
    std::copy(k.id.begin(), k.id.end(), id);
    return aad;
}

bool seal(const Keys& k, const Bytes& aad, const Bytes& plain, uint8_t* nonce, std::string* err) {
    if (!random_bytes(nonce, kNonceLen)) {
        if (err) *err = "random generator failed";
        return false;
    }
    auto ct = nonce + kNonceLen;
    return aes_gcm(true, k, aad, nonce, plain.data(), plain.size(), ct, ct + plain.size(), err);
}

bool unseal(const Keys& k, const Bytes& aad, const uint8_t* nonce, size_t size, Bytes& plain, std::string* err) {
    if (size < kSectionOverhead) return false;
    const auto ct = nonce + kNonceLen;
    const size_t len = size - kSectionOverhead;
    Bytes tag(ct + len, ct + len + kTagLen);
    plain.resize(len);
    if (!aes_gcm(false, k, aad, nonce, ct, len, plain.data(), tag.data(), err)) {
        wipe(plain);
        return false;
    }
    return true;
}
}  // namespace

bool encrypt_blob(const Keys& k, const Bytes& metadata, const Bytes& plaintext, Bytes& blob, std::string* err) {
    if (metadata.empty() || metadata.size() > kMaxInfo || plaintext.size() > kMaxPayload) {
        if (err) *err = "cannot encode clip metadata or payload";
        return false;
    }
    wire::Writer header;
    header.raw("NCB2", 4);
    size_t n = metadata.size() + kSectionOverhead;
    header.u32(static_cast<uint32_t>(n));
    blob = std::move(header.b);
    blob.resize(8 + n + plaintext.size() + kSectionOverhead);
    auto section = blob.data() + 8;
    if (!seal(k, section_aad(k, 'M'), metadata, section, err)) return false;
    auto aad = section_aad(k, 'P');
    aad.insert(aad.end(), section, section + n);
    return seal(k, aad, plaintext, section + n, err);
}

bool decrypt_info(const Keys& k, const Bytes& section, ClipInfo& info, std::string* err) {
    Bytes plain;
    if (section.size() > kSectionOverhead && section.size() <= kMaxInfo + kSectionOverhead) {
        if (!unseal(k, section_aad(k, 'M'), section.data(), section.size(), plain, err)) return false;
        if (parse_info(plain, info)) return true;
    }
    if (err) *err = "invalid or incompatible clipboard metadata";
    return false;
}

bool decrypt_blob(const Keys& k, const Bytes& blob, Bytes& plaintext, std::string* err) {
    wipe(plaintext);
    wire::Reader r(blob);
    if (r.string_bytes(4) == "NCB2") {
        uint32_t n = r.u32();
        if (n > kSectionOverhead && n <= kMaxInfo + kSectionOverhead && r.need(n + kSectionOverhead)) {
            Bytes section = r.bytes(n);
            ClipInfo info;
            if (!decrypt_info(k, section, info, err)) return false;
            auto aad = section_aad(k, 'P');
            aad.insert(aad.end(), section.begin(), section.end());
            if (blob.size() - r.pos == info.packed_size + kSectionOverhead)
                return unseal(k, aad, blob.data() + r.pos, blob.size() - r.pos, plaintext, err);
        }
    }
    if (err) *err = "invalid or incompatible clip (expected NCB2)";
    return false;
}
