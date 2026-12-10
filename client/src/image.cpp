#include "image.h"

#include <windows.h>
#include <objbase.h>
#include <wincodec.h>

#include <cstdio>
#include <cstring>

namespace {

template <class T>
struct Com {
    T* p = nullptr;
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() {
        if (p) p->Release();
    }
    T** operator&() { return &p; }
    T* operator->() const { return p; }
    operator T*() const { return p; }
};

bool fail(std::string* err, const char* what, HRESULT hr) {
    if (err) {
        char buf[128];
        snprintf(buf, sizeof buf, "%s failed (HRESULT 0x%08lx)", what, (unsigned long)hr);
        *err = buf;
    }
    return false;
}

const uint32_t kMaxPixels = 200u * 1000 * 1000;

HRESULT make_factory(IWICImagingFactory** f) {
    return CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory,
                            (void**)f);
}

}  // namespace

bool dib_to_png(const Bytes& dib, Bytes& png, std::string* err) {
    if (dib.size() < sizeof(BITMAPINFOHEADER)) {
        if (err) *err = "DIB too small";
        return false;
    }
    BITMAPINFOHEADER bih;
    memcpy(&bih, dib.data(), sizeof bih);
    if (bih.biSize < sizeof(BITMAPINFOHEADER) || bih.biSize > dib.size()) {
        if (err) *err = "invalid DIB header";
        return false;
    }
    // Offset of the pixel data inside the packed DIB.
    size_t off = bih.biSize;
    if (bih.biSize == sizeof(BITMAPINFOHEADER)) {
        if (bih.biCompression == BI_BITFIELDS) off += 12;
        if (bih.biCompression == 6 /* BI_ALPHABITFIELDS */) off += 16;
    }
    size_t colors = bih.biClrUsed ? bih.biClrUsed : (bih.biBitCount <= 8 ? (size_t)1 << bih.biBitCount : 0);
    off += colors * 4;
    if (off > dib.size()) {
        if (err) *err = "invalid DIB layout";
        return false;
    }

    // Prepend a BITMAPFILEHEADER so WIC's BMP decoder can read it.
    Bytes bmp(sizeof(BITMAPFILEHEADER) + dib.size());
    BITMAPFILEHEADER bfh{};
    bfh.bfType = 0x4d42;  // "BM"
    bfh.bfSize = (DWORD)bmp.size();
    bfh.bfOffBits = (DWORD)(sizeof(BITMAPFILEHEADER) + off);
    memcpy(bmp.data(), &bfh, sizeof bfh);
    memcpy(bmp.data() + sizeof bfh, dib.data(), dib.size());

    Com<IWICImagingFactory> factory;
    Com<IWICStream> in;
    Com<IWICBitmapDecoder> decoder;
    Com<IWICBitmapFrameDecode> frame;
    Com<IWICFormatConverter> conv;
    Com<IStream> out;
    Com<IWICBitmapEncoder> encoder;
    Com<IWICBitmapFrameEncode> fenc;
    Com<IPropertyBag2> props;
    HRESULT hr;
    if (FAILED(hr = make_factory(&factory))) return fail(err, "create WIC factory", hr);
    if (FAILED(hr = factory->CreateStream(&in))) return fail(err, "WIC CreateStream", hr);
    if (FAILED(hr = in->InitializeFromMemory(bmp.data(), (DWORD)bmp.size())))
        return fail(err, "WIC InitializeFromMemory", hr);
    if (FAILED(hr = factory->CreateDecoderFromStream(in, nullptr, WICDecodeMetadataCacheOnDemand, &decoder)))
        return fail(err, "decode DIB", hr);
    if (FAILED(hr = decoder->GetFrame(0, &frame))) return fail(err, "decode DIB frame", hr);
    UINT w = 0, h = 0;
    frame->GetSize(&w, &h);
    if (FAILED(hr = factory->CreateFormatConverter(&conv))) return fail(err, "WIC CreateFormatConverter", hr);
    if (FAILED(hr = conv->Initialize(frame, GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone, nullptr, 0,
                                     WICBitmapPaletteTypeCustom)))
        return fail(err, "convert DIB pixels", hr);
    if (FAILED(hr = CreateStreamOnHGlobal(nullptr, TRUE, &out))) return fail(err, "CreateStreamOnHGlobal", hr);
    if (FAILED(hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)))
        return fail(err, "create PNG encoder", hr);
    if (FAILED(hr = encoder->Initialize(out, WICBitmapEncoderNoCache))) return fail(err, "PNG encoder init", hr);
    if (FAILED(hr = encoder->CreateNewFrame(&fenc, &props))) return fail(err, "PNG CreateNewFrame", hr);
    if (FAILED(hr = fenc->Initialize(props))) return fail(err, "PNG frame init", hr);
    if (FAILED(hr = fenc->SetSize(w, h))) return fail(err, "PNG SetSize", hr);
    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
    if (FAILED(hr = fenc->SetPixelFormat(&fmt))) return fail(err, "PNG SetPixelFormat", hr);
    if (FAILED(hr = fenc->WriteSource(conv, nullptr))) return fail(err, "PNG WriteSource", hr);
    if (FAILED(hr = fenc->Commit())) return fail(err, "PNG frame commit", hr);
    if (FAILED(hr = encoder->Commit())) return fail(err, "PNG commit", hr);

    STATSTG stat{};
    if (FAILED(hr = out->Stat(&stat, STATFLAG_NONAME))) return fail(err, "IStream::Stat", hr);
    HGLOBAL hg = nullptr;
    if (FAILED(hr = GetHGlobalFromStream(out, &hg))) return fail(err, "GetHGlobalFromStream", hr);
    const uint8_t* p = (const uint8_t*)GlobalLock(hg);
    if (!p) return fail(err, "GlobalLock", E_FAIL);
    png.assign(p, p + (size_t)stat.cbSize.QuadPart);
    GlobalUnlock(hg);
    return true;
}

bool png_to_dib(const Bytes& png, Bytes& dib, std::string* err) {
    Com<IWICImagingFactory> factory;
    Com<IWICStream> in;
    Com<IWICBitmapDecoder> decoder;
    Com<IWICBitmapFrameDecode> frame;
    Com<IWICFormatConverter> conv;
    HRESULT hr;
    if (FAILED(hr = make_factory(&factory))) return fail(err, "create WIC factory", hr);
    if (FAILED(hr = factory->CreateStream(&in))) return fail(err, "WIC CreateStream", hr);
    if (FAILED(hr = in->InitializeFromMemory((BYTE*)png.data(), (DWORD)png.size())))
        return fail(err, "WIC InitializeFromMemory", hr);
    if (FAILED(hr = factory->CreateDecoderFromStream(in, nullptr, WICDecodeMetadataCacheOnDemand, &decoder)))
        return fail(err, "decode PNG", hr);
    if (FAILED(hr = decoder->GetFrame(0, &frame))) return fail(err, "decode PNG frame", hr);
    UINT w = 0, h = 0;
    frame->GetSize(&w, &h);
    if (w == 0 || h == 0 || (uint64_t)w * h > kMaxPixels) {
        if (err) *err = "image dimensions out of range";
        return false;
    }
    if (FAILED(hr = factory->CreateFormatConverter(&conv))) return fail(err, "WIC CreateFormatConverter", hr);
    if (FAILED(hr = conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                     WICBitmapPaletteTypeCustom)))
        return fail(err, "convert PNG pixels", hr);
    Bytes px((size_t)w * h * 4);
    if (FAILED(hr = conv->CopyPixels(nullptr, w * 4, (UINT)px.size(), px.data()))) return fail(err, "CopyPixels", hr);

    size_t stride = ((size_t)w * 3 + 3) & ~(size_t)3;
    dib.assign(sizeof(BITMAPINFOHEADER) + stride * h, 0);
    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof bih;
    bih.biWidth = (LONG)w;
    bih.biHeight = (LONG)h;  // bottom-up
    bih.biPlanes = 1;
    bih.biBitCount = 24;
    bih.biCompression = BI_RGB;
    bih.biSizeImage = (DWORD)(stride * h);
    memcpy(dib.data(), &bih, sizeof bih);
    uint8_t* bits = dib.data() + sizeof bih;
    for (UINT y = 0; y < h; y++) {
        const uint8_t* src = px.data() + (size_t)y * w * 4;
        uint8_t* dst = bits + (size_t)(h - 1 - y) * stride;
        for (UINT x = 0; x < w; x++) {
            uint8_t a = src[4 * x + 3];
            // Premultiplied: result = c + (1 - a) * white.
            for (int c = 0; c < 3; c++) dst[3 * x + c] = (uint8_t)(src[4 * x + c] + (255 - a));
        }
    }
    return true;
}
