#pragma once

#include "protocol.h"

// Returns false if compression is unavailable or fails.
bool zstd_compress(const Bytes& in, Bytes& out);

// raw_size is the exact decompressed size. Returns false on malformed input.
bool zstd_decompress(const uint8_t* in, size_t in_size, size_t raw_size, Bytes& out);
