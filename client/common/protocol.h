#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include "version.h"

using Bytes = std::vector<uint8_t>;
enum class Mode { Unset, Copier, Paster, Both };

// Client policy only. Never infer permission from the absence of a restriction.
constexpr bool can_send(Mode mode) { return mode == Mode::Copier || mode == Mode::Both; }
constexpr bool can_fetch(Mode mode) { return mode == Mode::Paster || mode == Mode::Both; }
const char* mode_name(Mode mode);
Mode parse_mode(const std::string& name);
constexpr size_t kMaxPayloadRaw = 256u << 20;
constexpr size_t kMaxInfo = 384;
constexpr size_t kSectionOverhead = 12 + 16;  // AES-GCM nonce and tag
constexpr size_t kMaxBlob = 32u << 20;
constexpr size_t kMaxPayload = kMaxBlob - 8 - kMaxInfo - 2 * kSectionOverhead;
constexpr size_t kBodyHeader = 14;   // timestamp, host length, entry count
constexpr size_t kEntryHeader = 19;  // kind, name length, mtime, attributes, data length
constexpr char kTextFormat[] = "CF_UNICODETEXT";

std::string hex_encode(const uint8_t* p, size_t n);
inline std::string hex_encode(const Bytes& b) { return hex_encode(b.data(), b.size()); }
bool hex_decode(const std::string& s, Bytes& out);
std::string format_size(uint64_t n);
void wipe(Bytes& b);
