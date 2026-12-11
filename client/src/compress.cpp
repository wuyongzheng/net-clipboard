#include "compress.h"

#include <windows.h>

namespace {

const USHORT kFormatLznt1 = 0x0002;           // COMPRESSION_FORMAT_LZNT1
const USHORT kEngineMaximum = 0x0100;         // COMPRESSION_ENGINE_MAXIMUM
const LONG kStatusBufferAllZeros = 0x00000117;  // STATUS_BUFFER_ALL_ZEROS (success)

typedef LONG(WINAPI* GetWorkSpaceSizeFn)(USHORT, PULONG, PULONG);
typedef LONG(WINAPI* CompressFn)(USHORT, PUCHAR, ULONG, PUCHAR, ULONG, ULONG, PULONG, PVOID);
typedef LONG(WINAPI* DecompressFn)(USHORT, PUCHAR, ULONG, PUCHAR, ULONG, PULONG);

// Resolved at run time: the import library for ntdll is not part of every
// toolchain (MSVC needs the WDK for it).
template <class T>
T ntdll_fn(const char* name) {
    return (T)(void*)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), name);
}

}  // namespace

bool lznt1_compress(const Bytes& in, Bytes& out) {
    auto ws_size = ntdll_fn<GetWorkSpaceSizeFn>("RtlGetCompressionWorkSpaceSize");
    auto compress = ntdll_fn<CompressFn>("RtlCompressBuffer");
    if (!ws_size || !compress || in.empty() || in.size() > 0x7fffffff) return false;
    ULONG ws = 0, fragment_ws = 0;
    if (ws_size(kFormatLznt1 | kEngineMaximum, &ws, &fragment_ws) != 0) return false;
    Bytes workspace(ws);
    // Worst case: every 4 KB chunk stored raw plus its 2-byte header.
    out.resize(in.size() + in.size() / 4096 * 2 + 64);
    ULONG final_size = 0;
    LONG st = compress(kFormatLznt1 | kEngineMaximum, (PUCHAR)in.data(), (ULONG)in.size(), out.data(),
                       (ULONG)out.size(), 4096, &final_size, workspace.data());
    if (st != 0 && st != kStatusBufferAllZeros) return false;
    out.resize(final_size);
    return true;
}

bool lznt1_decompress(const uint8_t* in, size_t in_size, size_t raw_size, Bytes& out) {
    auto decompress = ntdll_fn<DecompressFn>("RtlDecompressBuffer");
    if (!decompress || in_size > 0x7fffffff || raw_size > 0x7fffffff) return false;
    out.resize(raw_size);
    ULONG final_size = 0;
    LONG st = decompress(kFormatLznt1, out.data(), (ULONG)out.size(), (PUCHAR)in, (ULONG)in_size, &final_size);
    return st == 0 && final_size == raw_size;
}
