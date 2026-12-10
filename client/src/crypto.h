// Key derivation, clip encryption and local key storage. Uses only Windows
// CNG (bcrypt.dll) and DPAPI (crypt32.dll). See docs/protocol.md.
#pragma once

#include <string>

#include "util.h"

constexpr int kKdfIterations = 600000;

struct Keys {
    Bytes id;   // 32 bytes; hex-encoded in the URL
    Bytes key;  // 32 bytes; AES-256-GCM key
};

// Derives the clip ID and encryption key from username and password.
// Takes a noticeable time (PBKDF2 with kKdfIterations). Returns false on a
// CNG failure, with a message in *err.
bool derive_keys(const std::wstring& username, const std::wstring& password, Keys& out, std::string* err);

// Encrypts plaintext into a blob bound to the given ID.
bool encrypt_blob(const Keys& k, const Bytes& plaintext, Bytes& blob, std::string* err);
// Decrypts and authenticates a blob. Fails if the blob was tampered with or
// made with different keys.
bool decrypt_blob(const Keys& k, const Bytes& blob, Bytes& plaintext, std::string* err);

// DPAPI (current Windows user) protection for storing keys in the INI.
bool dpapi_protect(const Bytes& in, Bytes& out);
bool dpapi_unprotect(const Bytes& in, Bytes& out);

// Primitives, exposed for tests.
bool pbkdf2_sha256(const Bytes& password, const Bytes& salt, int iterations, size_t len, Bytes& out);
bool hmac_sha256(const Bytes& key, const Bytes& data, Bytes& out);
bool random_bytes(uint8_t* p, size_t n);
