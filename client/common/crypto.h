#pragma once
#include "protocol.h"

constexpr int kKdfIterations = 600000;

struct Keys {
    Bytes id;   // 32 bytes; hex-encoded in the URL
    Bytes key;  // 32 bytes; AES-256-GCM key
};

// Derives the clip ID and encryption key from username and password.
// Takes a noticeable time (PBKDF2 with kKdfIterations). Returns false on a
// failure, with a message in *err.
bool derive_keys(const std::string& username, const std::string& password, Keys& out, std::string* err);

struct ClipInfo;
// NCB2 binds both sections to the slot and the payload to this exact metadata.
bool decrypt_info(const Keys& k, const Bytes& section, ClipInfo& info, std::string* err);
bool encrypt_blob(const Keys& k, const Bytes& metadata, const Bytes& plaintext, Bytes& blob, std::string* err);
// Decrypts and authenticates a blob. Fails if the blob was tampered with or
// made with different keys.
bool decrypt_blob(const Keys& k, const Bytes& blob, Bytes& plaintext, std::string* err);

// Primitives, exposed for tests.
bool pbkdf2_sha256(const Bytes& password, const Bytes& salt, int iterations, size_t len, Bytes& out);
bool hmac_sha256(const Bytes& key, const Bytes& data, Bytes& out);
bool random_bytes(uint8_t* p, size_t n);

constexpr size_t kNonceLen = 12;
constexpr size_t kTagLen = 16;
bool aes_gcm(bool encrypt, const Keys& k, const Bytes& aad, const uint8_t* nonce,
             const uint8_t* in, size_t len, uint8_t* out, uint8_t* tag, std::string* err);
