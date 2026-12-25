#pragma once
#include "protocol.h"

// Strict Unicode scalar values. Paths retain their original normalization.
bool valid_utf8(const std::string& text);
bool valid_relative_path(const std::string& path, std::string* why);
bool encode_text(const std::string& utf8, Bytes& clipboard);
bool decode_text(const Bytes& clipboard, std::string& utf8);
