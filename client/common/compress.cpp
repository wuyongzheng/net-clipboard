#include "compress.h"
#include <algorithm>
#include <zstd.h>

bool append_zstd(const uint8_t* in, size_t size, Bytes& out) {
    const size_t offset = out.size();
    if (offset >= kMaxPayload) return false;
    const size_t limit = std::min(size, kMaxPayload - offset);
    out.resize(offset + limit);
    size_t n = ZSTD_compress(out.data() + offset, limit, in, size, 3);
    if (ZSTD_isError(n)) {
        out.resize(offset);
        return false;
    }
    out.resize(offset + n);
    return true;
}

bool zstd_decompress(const uint8_t* in, size_t size, size_t raw_size, Bytes& out) {
    if (ZSTD_findFrameCompressedSize(in, size) != size) return false;
    out.resize(raw_size);
    size_t n = ZSTD_decompress(out.data(), out.size(), in, size);
    return !ZSTD_isError(n) && n == raw_size;
}
