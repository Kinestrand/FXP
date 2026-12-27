// Checks FolderIconEngine::DecodeIcon. Run: tests\run.bat
// With a folder argument it also decodes every .ico under it and reports any that come out unreadable or invisible.
#define UNICODE
#define _UNICODE
#define NOMINMAX
#include "../src/foldericons.h"
#include <cstdio>
#include <cstdint>
#include <fstream>
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "windowscodecs.lib")

namespace fs = std::filesystem;
using fxp::FolderIconEngine;

static int g_failed = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); g_failed++; } } while (0)

// One solid color as PNG bytes.
static std::vector<BYTE> Png(IWICImagingFactory* w, UINT n, uint32_t bgra, UINT tall = 0) {
    UINT h = tall ? tall : n;
    std::vector<uint32_t> px((size_t)n * h, bgra);
    IStream* st = nullptr; IWICBitmapEncoder* enc = nullptr; IWICBitmapFrameEncode* fr = nullptr;
    CreateStreamOnHGlobal(nullptr, TRUE, &st);
    w->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc);
    enc->Initialize(st, WICBitmapEncoderNoCache);
    enc->CreateNewFrame(&fr, nullptr);
    fr->Initialize(nullptr);
    fr->SetSize(n, h);
    WICPixelFormatGUID f = GUID_WICPixelFormat32bppBGRA;
    fr->SetPixelFormat(&f);
    fr->WritePixels(h, n * 4, n * h * 4, (BYTE*)px.data());
    fr->Commit(); enc->Commit();
    STATSTG s{}; st->Stat(&s, STATFLAG_NONAME);
    std::vector<BYTE> out((size_t)s.cbSize.QuadPart);
    LARGE_INTEGER zero{}; st->Seek(zero, STREAM_SEEK_SET, nullptr);
    ULONG got = 0; st->Read(out.data(), (ULONG)out.size(), &got);
    fr->Release(); enc->Release(); st->Release();
    return out;
}

// One solid color as an .ico bitmap entry, 4 or 32 bits per pixel (header, palette, pixels, empty mask).
static std::vector<BYTE> Bmp(UINT n, WORD bits, uint32_t bgra) {
    BITMAPINFOHEADER h{sizeof h, (LONG)n, (LONG)n * 2, 1, bits, BI_RGB};
    std::vector<BYTE> out((BYTE*)&h, (BYTE*)&h + sizeof h);
    auto put = [&](uint32_t v) { out.insert(out.end(), (BYTE*)&v, (BYTE*)&v + 4); };
    if (bits == 4) {
        for (int i = 0; i < 16; i++) put(bgra & 0xFFFFFF);
        out.resize(out.size() + (size_t)((n * 4 + 31) / 32) * 4 * n);
    } else for (UINT i = 0; i < n * n; i++) put(bgra);
    out.resize(out.size() + (size_t)((n + 31) / 32) * 4 * n);
    return out;
}

static void WriteIco(const fs::path& p, const std::vector<std::pair<UINT, std::vector<BYTE>>>& im) {
    std::vector<BYTE> f(6 + 16 * im.size());
    auto w16 = [&](size_t o, WORD v) { memcpy(&f[o], &v, 2); };
    auto w32 = [&](size_t o, DWORD v) { memcpy(&f[o], &v, 4); };
    w16(2, 1); w16(4, (WORD)im.size());
    DWORD off = (DWORD)f.size();
    for (size_t i = 0; i < im.size(); i++) {
        size_t o = 6 + 16 * i;
        f[o] = f[o + 1] = (BYTE)(im[i].first == 256 ? 0 : im[i].first);
        WORD bits = 32;
        if (im[i].second[0] == sizeof(BITMAPINFOHEADER)) memcpy(&bits, &im[i].second[14], 2);
        f[o + 2] = bits == 4 ? 16 : 0;
        w16(o + 4, 1); w16(o + 6, bits); w32(o + 8, (DWORD)im[i].second.size()); w32(o + 12, off);
        off += (DWORD)im[i].second.size();
    }
    for (auto& e : im) f.insert(f.end(), e.second.begin(), e.second.end());
    std::ofstream(p, std::ios::binary).write((const char*)f.data(), f.size());
}

// Size and center pixel of what DecodeIcon returns; w = 0 if it returns nothing. anyAlpha: something is visible.
struct Got { UINT w = 0, h = 0; uint32_t mid = 0; bool anyAlpha = false; };
static Got Decode(IWICImagingFactory* w, const fs::path& p, UINT px) {
    Got g;
    IWICBitmap* b = FolderIconEngine::DecodeIcon(w, p.wstring(), px);
    if (!b) return g;
    b->GetSize(&g.w, &g.h);
    std::vector<uint32_t> buf((size_t)g.w * g.h);
    b->CopyPixels(nullptr, g.w * 4, (UINT)buf.size() * 4, (BYTE*)buf.data());
    g.mid = buf[(size_t)(g.h / 2) * g.w + g.w / 2];
    for (uint32_t v : buf) if (v >> 24) { g.anyAlpha = true; break; }
    b->Release();
    return g;
}

int wmain(int argc, wchar_t** argv) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IWICImagingFactory* w = nullptr;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&w));
    CHECK(w);
    if (!w) return 1;
    const uint32_t red = 0xFFFF0000, green = 0xFF00FF00, blue = 0xFF0000FF;
    fs::path dir = fs::temp_directory_path() / L"fxp-ico-test";
    fs::create_directories(dir);

    fs::path multi = dir / L"multi.ico", one = dir / L"one.ico", tiny = dir / L"tiny.ico";
    WriteIco(multi, {{256, Png(w, 256, blue)}, {16, Png(w, 16, red)}, {48, Png(w, 48, green)}});
    Got a = Decode(w, multi, 16), b = Decode(w, multi, 32), c = Decode(w, multi, 192), d = Decode(w, multi, 400);
    CHECK(a.w == 16 && a.mid == red);
    CHECK(b.w == 32 && b.mid == green);   // 48 is the smallest image that is big enough
    CHECK(c.w == 192 && c.mid == blue);   // large thumbnails come from the 256 image, not a small one
    CHECK(d.w == 256 && d.mid == blue);   // never enlarged here

    WriteIco(one, {{256, Png(w, 256, blue)}});
    Got e = Decode(w, one, 192), f = Decode(w, one, 16);
    CHECK(e.w == 192 && e.h == 192 && f.w == 16 && f.mid == blue);

    WriteIco(tiny, {{16, Png(w, 16, red)}, {48, Png(w, 48, green)}});
    Got g = Decode(w, tiny, 192);
    CHECK(g.w == 48 && g.mid == green);   // the largest there is

    // two color depths at one size: the 32-bit one wins, in either file order
    fs::path deep = dir / L"deep.ico";
    WriteIco(deep, {{32, Bmp(32, 4, red)}, {32, Bmp(32, 32, green)}});
    CHECK(Decode(w, deep, 32).mid == green);
    CHECK(Decode(w, deep, 16).mid == green);
    WriteIco(deep, {{32, Bmp(32, 32, green)}, {32, Bmp(32, 4, red)}});
    CHECK(Decode(w, deep, 32).mid == green);

    fs::path tall = dir / L"tall.ico";  // an absurdly tall image is not decoded
    WriteIco(tall, {{16, Png(w, 16, red, 30000)}});
    CHECK(Decode(w, tall, 16).w == 0);

    CHECK(Decode(w, dir / L"missing.ico", 32).w == 0);
    CHECK(DeleteFileW(one.c_str()));      // decoding does not keep the file open

    if (argc > 1) {
        int total = 0, bad = 0;
        for (auto& it : fs::recursive_directory_iterator(argv[1])) {
            if (_wcsicmp(it.path().extension().c_str(), L".ico")) continue;
            for (UINT px : {16u, 32u, 192u}) {
                Got r = Decode(w, it.path(), px);
                total++;
                if (!r.w || !r.anyAlpha) { bad++; wprintf(L"%ls at %u: %ls\n", r.w ? L"invisible" : L"unreadable", px, it.path().c_str()); break; }
            }
        }
        printf("%d decodes, %d files with a problem\n", total, bad);
        if (bad) g_failed++;
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
    w->Release();
    printf(g_failed ? "ico: %d checks failed\n" : "ico: all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
