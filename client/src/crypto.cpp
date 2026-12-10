#include "crypto.h"

#include <windows.h>
#include <bcrypt.h>
#include <wincrypt.h>

#include <cstdio>
#include <cstring>

#ifndef NT_SUCCESS
#define NT_SUCCESS(s) (((NTSTATUS)(s)) >= 0)
#endif

static const char kBlobMagic[4] = {'N', 'C', 'B', '1'};
static const size_t kNonceLen = 12;
static const size_t kTagLen = 16;
static const char kSaltPrefix[] = "net-clipboard/v1/";

static std::string status_msg(const char* what, NTSTATUS st) {
    char buf[96];
    snprintf(buf, sizeof buf, "%s failed (NTSTATUS 0x%08lx)", what, (unsigned long)st);
    return buf;
}

bool pbkdf2_sha256(const Bytes& password, const Bytes& salt, int iterations, size_t len, Bytes& out) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (!NT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG)))
        return false;
    out.assign(len, 0);
    // CNG rejects a null password pointer even with zero length.
    static UCHAR empty = 0;
    NTSTATUS st = BCryptDeriveKeyPBKDF2(alg, password.empty() ? &empty : (PUCHAR)password.data(),
                                        (ULONG)password.size(), salt.empty() ? &empty : (PUCHAR)salt.data(),
                                        (ULONG)salt.size(), (ULONGLONG)iterations, out.data(), (ULONG)len, 0);
    BCryptCloseAlgorithmProvider(alg, 0);
    return NT_SUCCESS(st);
}

bool hmac_sha256(const Bytes& key, const Bytes& data, Bytes& out) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    bool ok = false;
    if (!NT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG)))
        return false;
    out.assign(32, 0);
    if (NT_SUCCESS(BCryptCreateHash(alg, &h, nullptr, 0, (PUCHAR)key.data(), (ULONG)key.size(), 0)) &&
        NT_SUCCESS(BCryptHashData(h, (PUCHAR)data.data(), (ULONG)data.size(), 0)) &&
        NT_SUCCESS(BCryptFinishHash(h, out.data(), (ULONG)out.size(), 0)))
        ok = true;
    if (h) BCryptDestroyHash(h);
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

bool random_bytes(uint8_t* p, size_t n) {
    return NT_SUCCESS(BCryptGenRandom(nullptr, p, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}

bool derive_keys(const std::wstring& username, const std::wstring& password, Keys& out, std::string* err) {
    std::string u = to_utf8(username), p = to_utf8(password);
    Bytes pw(p.begin(), p.end());
    Bytes salt(kSaltPrefix, kSaltPrefix + strlen(kSaltPrefix));
    salt.insert(salt.end(), u.begin(), u.end());
    Bytes master;
    bool ok = pbkdf2_sha256(pw, salt, kKdfIterations, 32, master);
    wipe(pw);
    SecureZeroMemory(p.data(), p.size());
    if (ok) ok = hmac_sha256(master, Bytes{'i', 'd'}, out.id) && hmac_sha256(master, Bytes{'e', 'n', 'c'}, out.key);
    wipe(master);
    if (!ok && err) *err = "key derivation failed (CNG)";
    return ok;
}

// Runs AES-256-GCM. aad = magic || id.
static bool aes_gcm(bool encrypt, const Keys& k, const uint8_t* nonce, const uint8_t* in, size_t len, uint8_t* out,
                    uint8_t* tag, std::string* err) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    NTSTATUS st = BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, nullptr, 0);
    if (!NT_SUCCESS(st)) {
        if (err) *err = status_msg("BCryptOpenAlgorithmProvider(AES)", st);
        return false;
    }
    bool ok = false;
    Bytes aad(kBlobMagic, kBlobMagic + 4);
    aad.insert(aad.end(), k.id.begin(), k.id.end());
    st = BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_GCM, sizeof(BCRYPT_CHAIN_MODE_GCM), 0);
    if (NT_SUCCESS(st))
        st = BCryptGenerateSymmetricKey(alg, &key, nullptr, 0, (PUCHAR)k.key.data(), (ULONG)k.key.size(), 0);
    if (NT_SUCCESS(st)) {
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
        BCRYPT_INIT_AUTH_MODE_INFO(info);
        info.pbNonce = (PUCHAR)nonce;
        info.cbNonce = kNonceLen;
        info.pbAuthData = aad.data();
        info.cbAuthData = (ULONG)aad.size();
        info.pbTag = tag;
        info.cbTag = kTagLen;
        ULONG done = 0;
        // CNG wants non-null buffers even for empty input.
        static UCHAR dummy[1];
        PUCHAR pin = len ? (PUCHAR)in : dummy;
        PUCHAR pout = len ? out : dummy;
        if (encrypt)
            st = BCryptEncrypt(key, pin, (ULONG)len, &info, nullptr, 0, pout, (ULONG)len, &done, 0);
        else
            st = BCryptDecrypt(key, pin, (ULONG)len, &info, nullptr, 0, pout, (ULONG)len, &done, 0);
        ok = NT_SUCCESS(st) && done == len;
        if (!ok && err)
            *err = encrypt ? status_msg("BCryptEncrypt", st)
                           : "cannot decrypt clip (data was corrupted or encrypted with different credentials)";
    } else if (err) {
        *err = status_msg("AES-GCM setup", st);
    }
    if (key) BCryptDestroyKey(key);
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

bool encrypt_blob(const Keys& k, const Bytes& plaintext, Bytes& blob, std::string* err) {
    blob.assign(4 + kNonceLen + plaintext.size() + kTagLen, 0);
    memcpy(blob.data(), kBlobMagic, 4);
    uint8_t* nonce = blob.data() + 4;
    if (!random_bytes(nonce, kNonceLen)) {
        if (err) *err = "BCryptGenRandom failed";
        return false;
    }
    uint8_t* ct = nonce + kNonceLen;
    return aes_gcm(true, k, nonce, plaintext.data(), plaintext.size(), ct, ct + plaintext.size(), err);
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
    if (!aes_gcm(false, k, nonce, ct, len, plaintext.data(), tag.data(), err)) {
        wipe(plaintext);
        return false;
    }
    return true;
}

static const wchar_t kDpapiDesc[] = L"net-clipboard key";

bool dpapi_protect(const Bytes& in, Bytes& out) {
    DATA_BLOB src{(DWORD)in.size(), (BYTE*)in.data()}, dst{};
    if (!CryptProtectData(&src, kDpapiDesc, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &dst)) return false;
    out.assign(dst.pbData, dst.pbData + dst.cbData);
    LocalFree(dst.pbData);
    return true;
}

bool dpapi_unprotect(const Bytes& in, Bytes& out) {
    DATA_BLOB src{(DWORD)in.size(), (BYTE*)in.data()}, dst{};
    if (!CryptUnprotectData(&src, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &dst)) return false;
    out.assign(dst.pbData, dst.pbData + dst.cbData);
    SecureZeroMemory(dst.pbData, dst.cbData);
    LocalFree(dst.pbData);
    return true;
}
