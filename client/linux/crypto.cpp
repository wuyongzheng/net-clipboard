#include "crypto.h"

#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>

void wipe(Bytes& b) {
    if (!b.empty()) OPENSSL_cleanse(b.data(), b.size());
    b.clear();
}

bool pbkdf2_sha256(const Bytes& password, const Bytes& salt, int iterations, size_t len, Bytes& out) {
    out.resize(len);
    return PKCS5_PBKDF2_HMAC(reinterpret_cast<const char*>(password.data()), password.size(),
                             salt.data(), salt.size(), iterations, EVP_sha256(), len, out.data()) == 1;
}

bool hmac_sha256(const Bytes& key, const Bytes& data, Bytes& out) {
    out.resize(32);
    return HMAC(EVP_sha256(), key.data(), key.size(), data.data(), data.size(), out.data(), nullptr);
}

bool random_bytes(uint8_t* p, size_t n) { return RAND_bytes(p, n) == 1; }

bool aes_gcm(bool encrypt, const Keys& k, const Bytes& aad, const uint8_t* nonce,
             const uint8_t* in, size_t len, uint8_t* out, uint8_t* tag, std::string* err) {
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    int n = 0;
    uint8_t last[EVP_MAX_BLOCK_LENGTH];
    bool ok = ctx && k.key.size() == 32 &&
              EVP_CipherInit_ex(ctx, EVP_aes_256_gcm(), nullptr, k.key.data(), nonce, encrypt) == 1 &&
              EVP_CipherUpdate(ctx, nullptr, &n, aad.data(), aad.size()) == 1 &&
              (!len || (EVP_CipherUpdate(ctx, out, &n, in, len) == 1 && size_t(n) == len)) &&
              (encrypt || EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, kTagLen, tag) == 1) &&
              EVP_CipherFinal_ex(ctx, last, &n) == 1 && n == 0 &&
              (!encrypt || EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, kTagLen, tag) == 1);
    EVP_CIPHER_CTX_free(ctx);
    if (!ok && err) *err = encrypt ? "encryption failed" : "clip authentication failed (wrong clipboard key or corrupt data)";
    return ok;
}
