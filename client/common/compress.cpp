#include "compress.h"
#include <zstd.h>

bool zstd_compress(const Bytes& in, Bytes& out) {
    out.resize(ZSTD_compressBound(in.size()));
    size_t n = ZSTD_compress(out.data(), out.size(), in.data(), in.size(), 3);
    if (ZSTD_isError(n)) return false;
    out.resize(n);
    return true;
}

bool zstd_decompress(const uint8_t* in, size_t size, size_t raw_size, Bytes& out) {
    if (ZSTD_findFrameCompressedSize(in, size) != size) return false;
    out.resize(raw_size);
    size_t n = ZSTD_decompress(out.data(), out.size(), in, size);
    return !ZSTD_isError(n) && n == raw_size;
}
