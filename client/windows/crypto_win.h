#pragma once
#include "crypto.h"
#include "util.h"

bool derive_keys(const std::wstring& username, const std::wstring& password, Keys& out, std::string* err);

// DPAPI (current Windows user) protection for storing keys in the INI.
bool dpapi_protect(const Bytes& in, Bytes& out);
bool dpapi_unprotect(const Bytes& in, Bytes& out);
