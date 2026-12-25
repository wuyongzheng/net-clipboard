#pragma once

#include "protocol.h"

// Append one frame after the header, bounded by the input size and clip limit.
bool append_zstd(const uint8_t* in, size_t size, Bytes& out);

// raw_size is the exact decompressed size. Returns false on malformed input.
bool zstd_decompress(const uint8_t* in, size_t in_size, size_t raw_size, Bytes& out);
