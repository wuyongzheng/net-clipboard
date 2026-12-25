#include "crypto_win.h"

#include <windows.h>
#include <bcrypt.h>
#include <wincrypt.h>

#include <cstdio>
#include <cstring>

#ifndef NT_SUCCESS
#define NT_SUCCESS(s) (((NTSTATUS)(s)) >= 0)
#endif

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
    if ((!username.empty() && u.empty()) || (!password.empty() && p.empty())) {
        SecureZeroMemory(p.data(), p.size());
        if (err) *err = "invalid Unicode in username or password";
        return false;
    }
    bool ok = derive_keys(u, p, out, err);
    SecureZeroMemory(p.data(), p.size());
    return ok;
}

// Runs AES-256-GCM. aad = magic || id.
bool aes_gcm(bool encrypt, const Keys& k, const Bytes& aad, const uint8_t* nonce,
             const uint8_t* in, size_t len, uint8_t* out, uint8_t* tag, std::string* err) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    NTSTATUS st = BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, nullptr, 0);
    if (!NT_SUCCESS(st)) {
        if (err) *err = status_msg("BCryptOpenAlgorithmProvider(AES)", st);
        return false;
    }
    bool ok = false;
    st = BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_GCM, sizeof(BCRYPT_CHAIN_MODE_GCM), 0);
    if (NT_SUCCESS(st))
        st = BCryptGenerateSymmetricKey(alg, &key, nullptr, 0, (PUCHAR)k.key.data(), (ULONG)k.key.size(), 0);
    if (NT_SUCCESS(st)) {
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
        BCRYPT_INIT_AUTH_MODE_INFO(info);
        info.pbNonce = (PUCHAR)nonce;
        info.cbNonce = kNonceLen;
        info.pbAuthData = (PUCHAR)aad.data();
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
