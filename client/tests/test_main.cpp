// Unit tests for the client's platform-independent logic and Windows crypto,
// run under wine or Windows:
//
//   tests.exe                 unit tests (paster-mode upload guard included)
//   tests.exe --e2e <host:port> <log> [<intercept host:port>]
//       round trips through a running server, direct and with it as manual
//       proxy; optionally checks that an intercepting server is detected
#include <windows.h>
#include <objbase.h>

#include <cstdio>
#include <cstring>

#include "../src/config.h"
#include "../src/crypto.h"
#include "../src/hotkey.h"
#include "../src/image.h"
#include "../src/log.h"
#include "../src/net.h"
#include "../src/payload.h"
#include "../src/clipboard.h"
#include "../src/compress.h"
#include "../src/formats.h"

static int g_failed = 0, g_checks = 0;

#define CHECK(cond)                                                    \
    do {                                                               \
        g_checks++;                                                    \
        if (!(cond)) {                                                 \
            g_failed++;                                                \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
        }                                                              \
    } while (0)

static Bytes B(const char* s) { return Bytes(s, s + strlen(s)); }

static void test_hex() {
    Bytes b{0x00, 0x7f, 0xff, 0xa5}, out;
    CHECK(hex_encode(b) == "007fffa5");
    CHECK(hex_decode("007FFFa5", out) && out == b);
    CHECK(!hex_decode("abc", out));
    CHECK(!hex_decode("zz", out));
}

static void test_pbkdf2_hmac() {
    Bytes out;
    CHECK(pbkdf2_sha256(B("password"), B("salt"), 1, 32, out));
    CHECK(hex_encode(out) == "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b");
    CHECK(pbkdf2_sha256(B("password"), B("salt"), 4096, 32, out));
    CHECK(hex_encode(out) == "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a");
    // RFC 4231 test case 2.
    CHECK(hmac_sha256(B("Jefe"), B("what do ya want for nothing?"), out));
    CHECK(hex_encode(out) == "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
}

static void test_derive_and_encrypt() {
    Keys a, a2, b;
    std::string err;
    CHECK(derive_keys(L"alice", L"pässword", a, &err));
    CHECK(derive_keys(L"alice", L"pässword", a2, &err));
    CHECK(derive_keys(L"bob", L"pässword", b, &err));
    CHECK(a.id.size() == 32 && a.key.size() == 32);
    CHECK(a.id == a2.id && a.key == a2.key);
    CHECK(a.id != b.id && a.key != b.key);
    CHECK(a.id != a.key);
    printf("derived id for alice: %s\n", hex_encode(a.id).c_str());

    Bytes plain = B("hello clipboard"), blob, out;
    CHECK(encrypt_blob(a, plain, blob, &err));
    CHECK(blob.size() == 4 + 12 + plain.size() + 16);
    CHECK(decrypt_blob(a, blob, out, &err) && out == plain);
    Bytes blob2;
    CHECK(encrypt_blob(a, plain, blob2, &err) && blob2 != blob);  // random nonce

    CHECK(!decrypt_blob(b, blob, out, &err));  // wrong keys
    Keys moved = a;
    moved.id = b.id;  // same key, different slot: AAD mismatch
    CHECK(!decrypt_blob(moved, blob, out, &err));
    Bytes tampered = blob;
    tampered[20] ^= 1;
    CHECK(!decrypt_blob(a, tampered, out, &err));
    tampered = blob;
    tampered.back() ^= 1;
    CHECK(!decrypt_blob(a, tampered, out, &err));
    CHECK(!decrypt_blob(a, Bytes(10), out, &err));

    Bytes empty;
    CHECK(encrypt_blob(a, empty, blob, &err) && decrypt_blob(a, blob, out, &err) && out.empty());
}

static void test_payload() {
    Payload p;
    p.created_unix_ms = 1765000000123ULL;
    p.host = "INTERNET-PC";
    p.entries.push_back({EntryKind::ClipboardFormat, "CF_UNICODETEXT", Bytes{'h', 0, 'i', 0, 0, 0}});
    p.entries.push_back({EntryKind::ClipboardFormat, "HTML Format", B("Version:0.9")});
    p.entries.push_back({EntryKind::ClipboardFormat, "PNG", Bytes(2000, 7)});
    Bytes s = serialize_payload(p);
    Payload q;
    CHECK(parse_payload(s, q));
    CHECK(q.created_unix_ms == p.created_unix_ms && q.host == p.host && q.entries.size() == 3);
    for (size_t i = 0; i < 3 && i < q.entries.size(); i++)
        CHECK(q.entries[i].name == p.entries[i].name && q.entries[i].data == p.entries[i].data);
    CHECK(p.describe() == "text, HTML, image (2.0 KB)");

    Bytes stored = serialize_payload(p, false);
    CHECK(parse_payload(stored, q) && q.entries.size() == 3 && q.entries[2].data == p.entries[2].data);
    for (const Bytes* v : {&s, &stored}) {
        Bytes trunc(v->begin(), v->end() - 1);
        CHECK(!parse_payload(trunc, q));
        Bytes bad = *v;
        bad[0] = 'X';
        CHECK(!parse_payload(bad, q));
    }
    Bytes extra = stored;
    extra.push_back(0);
    CHECK(!parse_payload(extra, q));
}

static void test_compress() {
    // Round trip of compressible data (wine's compressor may store it raw;
    // Windows compresses).
    Bytes in;
    for (int i = 0; i < 100000; i++) in.push_back((uint8_t)"<td>cell</td>\r\n"[i % 15]);
    Bytes packed, back;
    CHECK(lznt1_compress(in, packed));
    CHECK(lznt1_decompress(packed.data(), packed.size(), in.size(), back) && back == in);
    printf("LZNT1: %zu -> %zu bytes\n", in.size(), packed.size());
    // A truly compressed LZNT1 chunk: literals "abc", then a back-reference
    // (offset 3, length 9).
    const uint8_t chunk[] = {0x05, 0xb0, 0x08, 'a', 'b', 'c', 0x06, 0x20};
    CHECK(lznt1_decompress(chunk, sizeof chunk, 12, back) && back == B("abcabcabcabc"));
    CHECK(!lznt1_decompress(chunk, sizeof chunk, 13, back));  // wrong size
}

static Bytes random_bytes_n(size_t n) {
    Bytes b(n);
    random_bytes(b.data(), n);
    return b;
}

static void test_fit_payload() {
    Payload p;
    p.host = "h";
    p.entries.push_back({EntryKind::ClipboardFormat, "CF_ENHMETAFILE", random_bytes_n(3000)});
    p.entries.push_back({EntryKind::ClipboardFormat, "PowerPoint 14.0 Slides Package", random_bytes_n(3000)});
    p.entries.push_back({EntryKind::ClipboardFormat, "CF_UNICODETEXT", Bytes{'x', 0, 0, 0}});
    p.entries.push_back({EntryKind::ClipboardFormat, "XML Spreadsheet", random_bytes_n(3000)});
    Bytes out;
    std::vector<std::string> dropped;
    CHECK(fit_payload(p, 4000, out, &dropped) && out.size() <= 4000);
    CHECK(dropped.size() == 2 && dropped[0] == "CF_ENHMETAFILE" && dropped[1] == "XML Spreadsheet");
    CHECK(p.entries.size() == 2 && p.entries[0].name == "PowerPoint 14.0 Slides Package");
    CHECK(!fit_payload(p, 10, out, &dropped));  // not even the header fits
    Payload q;
    q.entries.push_back({EntryKind::ClipboardFormat, "Art::GVML ClipFormat", Bytes(10, 1)});
    CHECK(q.describe() == "shapes (10 B)");
}

static LRESULT CALLBACK test_wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

// Writes Office-style formats to the real clipboard and reads them back.
static void test_clipboard_round_trip() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = test_wnd_proc;
    wc.lpszClassName = L"nc-test";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowW(L"nc-test", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    CHECK(hwnd != nullptr);

    // A real EMF.
    HDC dc = CreateEnhMetaFileW(nullptr, nullptr, nullptr, nullptr);
    Rectangle(dc, 10, 10, 200, 100);
    HENHMETAFILE emf = CloseEnhMetaFile(dc);
    Bytes emf_bytes(GetEnhMetaFileBits(emf, 0, nullptr));
    GetEnhMetaFileBits(emf, (UINT)emf_bytes.size(), emf_bytes.data());
    DeleteEnhMetaFile(emf);

    // A real PNG (from a 2x2 DIB).
    Bytes dib(sizeof(BITMAPINFOHEADER) + 8 * 2), png;
    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof bih;
    bih.biWidth = 2;
    bih.biHeight = 2;
    bih.biPlanes = 1;
    bih.biBitCount = 24;
    memcpy(dib.data(), &bih, sizeof bih);
    std::string err;
    CHECK(dib_to_png(dib, png, &err));

    Payload p;
    p.entries.push_back({EntryKind::ClipboardFormat, "PowerPoint 14.0 Slides Package", random_bytes_n(5000)});
    p.entries.push_back({EntryKind::ClipboardFormat, "Art::GVML ClipFormat", random_bytes_n(4000)});
    p.entries.push_back({EntryKind::ClipboardFormat, "Biff12", random_bytes_n(3000)});
    p.entries.push_back({EntryKind::ClipboardFormat, "XML Spreadsheet", B("<?xml version=\"1.0\"?>")});
    p.entries.push_back({EntryKind::ClipboardFormat, "HTML Format", Bytes{'<', 'b', '>', 0}});
    p.entries.push_back({EntryKind::ClipboardFormat, "Rich Text Format", Bytes{'{', '\\', 'r', 't', 'f', '}', 0}});
    p.entries.push_back({EntryKind::ClipboardFormat, "CF_UNICODETEXT", Bytes{'h', 0, 'i', 0, 0, 0}});
    p.entries.push_back({EntryKind::ClipboardFormat, "PNG", png});
    p.entries.push_back({EntryKind::ClipboardFormat, "CF_ENHMETAFILE", emf_bytes});
    p.entries.push_back({EntryKind::ClipboardFormat, "Embed Source", Bytes(10, 1)});  // not allowed
    CHECK(write_clipboard(hwnd, p, &err));

    Payload q;
    std::string seen;
    CHECK(read_clipboard(hwnd, q, &seen, &err));
    printf("clipboard after write: %s\n", seen.c_str());
    CHECK(seen.find("Embed Source") == std::string::npos);
    CHECK(seen.find("CF_DIB") != std::string::npos);  // set along with PNG
    for (const auto& e : p.entries) {
        if (!find_format(e.name)) continue;
        const Entry* got = nullptr;
        for (const auto& g : q.entries)
            if (g.name == e.name) got = &g;
        bool same = got && got->data == e.data;
        if (!same) printf("  round trip mismatch for \"%s\"\n", e.name.c_str());
        CHECK(same);
    }
    CHECK(q.entries.size() == p.entries.size() - 1);
    DestroyWindow(hwnd);
}

static void test_hotkey() {
    UINT m, vk;
    CHECK(parse_hotkey(L"Ctrl+Alt+Shift+V", &m, &vk) && m == (MOD_CONTROL | MOD_ALT | MOD_SHIFT) && vk == 'V');
    CHECK(parse_hotkey(L" win + f12 ", &m, &vk) && m == MOD_WIN && vk == VK_F12);
    CHECK(parse_hotkey(L"Ctrl+9", &m, &vk) && vk == '9');
    CHECK(parse_hotkey(L"Shift+PageDown", &m, &vk) && vk == VK_NEXT);
    CHECK(!parse_hotkey(L"V", &m, &vk));
    CHECK(!parse_hotkey(L"Ctrl+", &m, &vk));
    CHECK(!parse_hotkey(L"Ctrl+V+Alt", &m, &vk));
    CHECK(!parse_hotkey(L"Ctrl+F25", &m, &vk));
    CHECK(!parse_hotkey(L"Ctrl+Alt", &m, &vk));
    CHECK(!parse_hotkey(L"", &m, &vk));
}

static void test_url() {
    Bytes id(32, 0xab);
    std::wstring want = L"https://h:8443/x/v1/clip/" + std::wstring(64, L'a');
    for (size_t i = 0; i < 64; i += 2) want[want.size() - 64 + i + 1] = L'b';
    CHECK(clip_url(L"https://h:8443/x/", id) == want);
    CHECK(clip_url(L"https://h:8443/x", id) == want);
}

static void test_dpapi() {
    Keys k{Bytes(32, 1), Bytes(32, 2)}, k2;
    std::string hex;
    CHECK(protect_keys(k, hex));
    CHECK(unprotect_keys(hex, k2) && k2.id == k.id && k2.key == k.key);
    CHECK(!unprotect_keys("00", k2));
}

static void test_image() {
    // 3x2 24-bit bottom-up DIB.
    const int w = 3, h = 2, stride = 12;
    Bytes dib(sizeof(BITMAPINFOHEADER) + stride * h);
    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof bih;
    bih.biWidth = w;
    bih.biHeight = h;
    bih.biPlanes = 1;
    bih.biBitCount = 24;
    bih.biCompression = BI_RGB;
    bih.biSizeImage = stride * h;
    memcpy(dib.data(), &bih, sizeof bih);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            for (int c = 0; c < 3; c++) dib[sizeof bih + y * stride + x * 3 + c] = (uint8_t)(40 * x + 100 * y + c);
    Bytes png, back;
    std::string err;
    bool ok = dib_to_png(dib, png, &err);
    if (!ok) printf("dib_to_png: %s\n", err.c_str());
    CHECK(ok && png.size() > 8 && memcmp(png.data(), "\x89PNG", 4) == 0);
    ok = ok && png_to_dib(png, back, &err);
    if (!ok) printf("png_to_dib: %s\n", err.c_str());
    CHECK(ok && back == dib);
    if (ok && back != dib) {
        printf("png %zu bytes; dib %zu vs %zu bytes\n", png.size(), dib.size(), back.size());
        for (size_t i = 0; i < dib.size() && i < back.size(); i++)
            if (dib[i] != back[i]) printf("  [%zu] %02x != %02x\n", i, dib[i], back[i]);
    }
}

static void test_upload_guard() {
    // In paster mode no upload may leave the process, whatever the URL.
    net_lock_mode(Mode::Paster);
    net_lock_mode(Mode::Copier);  // must be ignored
    CHECK(net_locked_mode() == Mode::Paster);
    std::string err;
    ProxyOptions direct;
    direct.mode = ProxyMode::None;
    CHECK(net_put_clip(direct, L"http://127.0.0.1:1/v1/clip/x", B("data"), &err) == NetStatus::Failed);
    CHECK(err.find("refused") != std::string::npos);
}

static void test_proxy_address() {
    std::wstring out;
    CHECK(normalize_proxy_address(L" proxy.corp:8080 ", out) && out == L"proxy.corp:8080");
    CHECK(normalize_proxy_address(L"http://10.0.0.1:3128/", out) && out == L"10.0.0.1:3128");
    CHECK(!normalize_proxy_address(L"proxy.corp", out));
    CHECK(!normalize_proxy_address(L"proxy.corp:", out));
    CHECK(!normalize_proxy_address(L":8080", out));
    CHECK(!normalize_proxy_address(L"proxy.corp:99999", out));
    CHECK(!normalize_proxy_address(L"user@proxy:80", out));
    CHECK(!normalize_proxy_address(L"proxy corp:80", out));
}

static void test_redact() {
    std::string id(64, 'a');
    std::string raw = "PUT /v1/clip/" + id + " HTTP/1.1\r\n"
                      "Proxy-Authorization: NTLM TlRMTVNTUAADAAAAGAAYAH\r\n"
                      "proxy-authenticate: Negotiate\r\n"
                      "Content-Length: 80\r\n\r\n";
    std::string r = redact_headers(raw);
    CHECK(r.find(id) == std::string::npos);
    CHECK(r.find("/v1/clip/aaaaaaaa... HTTP/1.1") != std::string::npos);
    CHECK(r.find("TlRM") == std::string::npos);
    CHECK(r.find("Proxy-Authorization: NTLM <redacted 22 chars>") != std::string::npos);
    CHECK(r.find("proxy-authenticate: Negotiate\r\n") != std::string::npos);
    CHECK(r.find("Content-Length: 80\r\n") != std::string::npos);
    std::string longer(65, 'b');  // not an ID
    CHECK(redact_headers(longer) == longer);
}

static void e2e_round_trip(const ProxyOptions& proxy, const std::wstring& server) {
    Keys k;
    std::string err;
    Bytes rnd(8);
    random_bytes(rnd.data(), rnd.size());
    CHECK(derive_keys(L"e2e-" + from_utf8(hex_encode(rnd)), L"secret", k, &err));
    std::wstring url = clip_url(server, k.id);
    Bytes blob, got, plain;
    CHECK(net_get_clip(proxy, url, got, &err) == NetStatus::NotFound);
    Payload p;
    p.created_unix_ms = now_unix_ms();
    p.host = "e2e";
    p.entries.push_back({EntryKind::ClipboardFormat, "CF_UNICODETEXT", Bytes{'o', 0, 'k', 0, 0, 0}});
    CHECK(encrypt_blob(k, serialize_payload(p), blob, &err));
    bool ok = net_put_clip(proxy, url, blob, &err) == NetStatus::Ok;
    if (!ok) printf("put: %s\n", err.c_str());
    CHECK(ok);
    ok = net_get_clip(proxy, url, got, &err) == NetStatus::Ok;
    if (!ok) printf("get: %s\n", err.c_str());
    CHECK(ok && got == blob);
    Payload q;
    CHECK(decrypt_blob(k, got, plain, &err) && parse_payload(plain, q) && q.entries.size() == 1 &&
          q.entries[0].data == p.entries[0].data);
}

// addr is the server's host:port. The second pass uses the server itself as
// a manual HTTP proxy for a fictitious host: Go's server accepts the
// absolute-form request line that a client sends to a proxy.
// intercept_addr is a server that answers like an intercepting proxy
// (client/tests/intercept_server.py): a 302 to an HTML page.
static void e2e_intercepted(const std::wstring& intercept_addr) {
    ProxyOptions direct;
    direct.mode = ProxyMode::None;
    Keys k{Bytes(32, 1), Bytes(32, 2)};
    std::wstring url = clip_url(L"http://" + intercept_addr, k.id);
    Bytes got;
    std::string err;
    CHECK(net_get_clip(direct, url, got, &err) == NetStatus::Intercepted);
    CHECK(err.find("HTTP 302") != std::string::npos);
    CHECK(net_put_clip(direct, url, B("data"), &err) == NetStatus::Intercepted);
    printf("intercepted as expected: %s\n", err.c_str());
}

static void e2e(const std::wstring& addr) {
    net_lock_mode(Mode::Copier);
    ProxyOptions direct;
    direct.mode = ProxyMode::None;
    e2e_round_trip(direct, L"http://" + addr);
    ProxyOptions manual;
    manual.mode = ProxyMode::Manual;
    manual.address = addr;
    e2e_round_trip(manual, L"http://net-clipboard.invalid");
}

int wmain(int argc, wchar_t** argv) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if ((argc == 4 || argc == 5) && wcscmp(argv[1], L"--e2e") == 0) {
        log_init(argv[3]);
        e2e(argv[2]);
        if (argc == 5) e2e_intercepted(argv[4]);
    } else if (argc == 1) {
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        log_init(std::wstring(tmp) + L"net-clipboard-tests.log");
        test_hex();
        test_pbkdf2_hmac();
        test_derive_and_encrypt();
        test_payload();
        test_compress();
        test_fit_payload();
        test_clipboard_round_trip();
        test_hotkey();
        test_url();
        test_dpapi();
        test_image();
        test_upload_guard();
        test_proxy_address();
        test_redact();
    } else {
        printf("usage: tests.exe [--e2e <server host:port> <log file> [<intercepting host:port>]]\n");
        return 2;
    }
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
