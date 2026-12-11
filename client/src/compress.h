// LZNT1 compression via ntdll's RtlCompressBuffer/RtlDecompressBuffer,
// which are built into every Windows version (and wine). Chosen over the
// Compression API (cabinet.dll) because wine does not implement that, so it
// could not be tested on the development machine.
#pragma once

#include "util.h"

// Returns false if compression is unavailable or fails.
bool lznt1_compress(const Bytes& in, Bytes& out);

// raw_size is the exact decompressed size. Returns false on malformed input.
bool lznt1_decompress(const uint8_t* in, size_t in_size, size_t raw_size, Bytes& out);
