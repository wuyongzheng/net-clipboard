#include "crypto.h"
#include <cstring>

static const char kBlobMagic[4] = {'N', 'C', 'B', '1'};
static const char kSaltPrefix[] = "net-clipboard/v1/";

bool derive_keys(const std::string& u, const std::string& p, Keys& out, std::string* err) {
    Bytes pw(p.begin(), p.end());
    Bytes salt(kSaltPrefix, kSaltPrefix + strlen(kSaltPrefix));
    salt.insert(salt.end(), u.begin(), u.end());
    Bytes master;
    bool ok = pbkdf2_sha256(pw, salt, kKdfIterations, 32, master);
    wipe(pw);
    if (ok) ok = hmac_sha256(master, Bytes{'i', 'd'}, out.id) && hmac_sha256(master, Bytes{'e', 'n', 'c'}, out.key);
    wipe(master);
    if (!ok && err) *err = "key derivation failed";
    return ok;
}

static Bytes blob_aad(const Keys& k) {
    Bytes aad(kBlobMagic, kBlobMagic + 4);
    aad.insert(aad.end(), k.id.begin(), k.id.end());
    return aad;
}

bool encrypt_blob(const Keys& k, const Bytes& plaintext, Bytes& blob, std::string* err) {
    blob.assign(4 + kNonceLen + plaintext.size() + kTagLen, 0);
    memcpy(blob.data(), kBlobMagic, 4);
    uint8_t* nonce = blob.data() + 4;
    if (!random_bytes(nonce, kNonceLen)) {
        if (err) *err = "random generator failed";
        return false;
    }
    uint8_t* ct = nonce + kNonceLen;
    return aes_gcm(true, k, blob_aad(k), nonce, plaintext.data(), plaintext.size(), ct, ct + plaintext.size(), err);
}

bool decrypt_blob(const Keys& k, const Bytes& blob, Bytes& plaintext, std::string* err) {
    if (blob.size() < 4 + kNonceLen + kTagLen || memcmp(blob.data(), kBlobMagic, 4) != 0) {
        if (err) *err = "server returned data that is not a net-clipboard clip (wrong format version?)";
        return false;
    }
    size_t len = blob.size() - 4 - kNonceLen - kTagLen;
    const uint8_t* nonce = blob.data() + 4;
    const uint8_t* ct = nonce + kNonceLen;
    Bytes tag(ct + len, ct + len + kTagLen);
    plaintext.assign(len, 0);
    if (!aes_gcm(false, k, blob_aad(k), nonce, ct, len, plaintext.data(), tag.data(), err)) {
        wipe(plaintext);
        return false;
    }
    return true;
}
