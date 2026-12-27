#pragma once
// Browsing inside ZIP files. A path may run into an archive: C:\a\b.zip\docs\x is entry "docs/x" of C:\a\b.zip.
// Listing reads the archive's central directory ourselves (fast, ZIP64, UTF-8 or code page 437 names); getting files
// out goes through Windows' own ZIP folder (IFileOperation on its shell items), which unpacks and shows progress.
// Read-only: FXP never writes into an archive.
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <algorithm>
#include <cstdint>
#include <cwchar>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace fxp::zip {

struct Item {
    std::wstring name;  // just the name, no folder
    bool dir = false;
    long long size = -1;  // uncompressed; -1 for folders
    FILETIME mt{};
};

inline bool EndsWithZip(const std::wstring& s) {
    return s.size() > 4 && _wcsicmp(s.c_str() + s.size() - 4, L".zip") == 0;
}
inline bool IsFile(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
// An existing .zip file (not a folder named x.zip).
inline bool IsZipFile(const std::wstring& p) { return EndsWithZip(p) && IsFile(p); }

// Splits a path at the first existing .zip file in it. inner uses '/' and has no leading or trailing slash.
inline bool Split(const std::wstring& path, std::wstring& archive, std::wstring& inner) {
    for (size_t i = path.find(L'\\');; i = path.find(L'\\', i + 1)) {
        std::wstring head = i == std::wstring::npos ? path : path.substr(0, i);
        if (EndsWithZip(head) && IsFile(head)) {
            archive = head;
            inner = i == std::wstring::npos ? L"" : path.substr(i + 1);
            std::replace(inner.begin(), inner.end(), L'\\', L'/');
            while (!inner.empty() && inner.back() == L'/') inner.pop_back();
            return true;
        }
        if (i == std::wstring::npos) return false;
    }
}

namespace detail {
inline uint64_t Le(const unsigned char* p, int n) { uint64_t v = 0; for (int i = n - 1; i >= 0; --i) v = (v << 8) | p[i]; return v; }
inline bool ReadAt(HANDLE h, uint64_t pos, void* buf, DWORD n) {
    LARGE_INTEGER li; li.QuadPart = (LONGLONG)pos;
    DWORD got = 0;
    return SetFilePointerEx(h, li, nullptr, FILE_BEGIN) && ReadFile(h, buf, n, &got, nullptr) && got == n;
}
// An entry name that climbs out of the archive ("..") is left out of the listing.
inline bool Climbs(const std::wstring& n) {
    size_t s = 0;
    for (;;) {
        size_t e = n.find(L'/', s);
        if (n.compare(s, e == std::wstring::npos ? std::wstring::npos : e - s, L"..") == 0) return true;
        if (e == std::wstring::npos) return false;
        s = e + 1;
    }
}
struct Raw { std::wstring path; bool dir; long long size; FILETIME mt; };
// Every entry of the archive, with folders implied by deeper paths added. False if it is not a readable ZIP.
inline bool ReadAll(const std::wstring& archive, std::vector<Raw>& out) {
    HANDLE h = CreateFileW(archive.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    struct Closer { HANDLE h; ~Closer() { CloseHandle(h); } } closer{h};
    LARGE_INTEGER fsz; if (!GetFileSizeEx(h, &fsz) || fsz.QuadPart < 22) return false;
    const uint64_t size = (uint64_t)fsz.QuadPart;
    // end of central directory: in the last 22 + 65535 bytes (the comment can be that long)
    DWORD tail = (DWORD)(std::min<uint64_t>)(size, 22 + 65535);
    std::vector<unsigned char> t(tail);
    if (!ReadAt(h, size - tail, t.data(), tail)) return false;
    long e = -1;
    for (long i = (long)tail - 22; i >= 0; --i) if (Le(&t[i], 4) == 0x06054b50) { e = i; break; }
    if (e < 0) return false;
    uint64_t count = Le(&t[e + 10], 2), cdSize = Le(&t[e + 12], 4), cdOff = Le(&t[e + 16], 4);
    if (count == 0xFFFF || cdSize == 0xFFFFFFFF || cdOff == 0xFFFFFFFF) {  // ZIP64: its locator sits just before
        if (e < 20 || Le(&t[e - 20], 4) != 0x07064b50) return false;
        unsigned char z[56];
        if (!ReadAt(h, Le(&t[e - 12], 8), z, sizeof z) || Le(z, 4) != 0x06064b50) return false;
        count = Le(z + 32, 8); cdSize = Le(z + 40, 8); cdOff = Le(z + 48, 8);
    }
    if (cdSize > (64ull << 20) || cdSize > size || cdOff > size - cdSize) return false;
    std::vector<unsigned char> cd((size_t)cdSize);
    if (cdSize && !ReadAt(h, cdOff, cd.data(), (DWORD)cdSize)) return false;
    std::map<std::wstring, size_t> seen;  // lowercase path -> index in out
    auto add = [&](const std::wstring& p, bool dir, long long sz, FILETIME mt) {
        std::wstring k = p; CharLowerBuffW(k.data(), (DWORD)k.size());
        auto it = seen.find(k);
        if (it != seen.end()) { if (!dir) out[it->second] = {p, false, sz, mt}; return; }
        seen[k] = out.size(); out.push_back({p, dir, sz, mt});
    };
    size_t o = 0;
    for (uint64_t n = 0; n < count && o + 46 <= cd.size(); ++n) {
        const unsigned char* r = &cd[o];
        if (Le(r, 4) != 0x02014b50) return false;
        const uint32_t flags = (uint32_t)Le(r + 8, 2), dtime = (uint32_t)Le(r + 12, 2), ddate = (uint32_t)Le(r + 14, 2);
        uint64_t usize = Le(r + 24, 4);
        const size_t nl = (size_t)Le(r + 28, 2), xl = (size_t)Le(r + 30, 2), cl = (size_t)Le(r + 32, 2);
        if (o + 46 + nl + xl + cl > cd.size()) return false;
        std::string raw((const char*)r + 46, nl);
        if (usize == 0xFFFFFFFF)  // ZIP64 extra field: the uncompressed size comes first
            for (size_t x = o + 46 + nl; x + 4 <= o + 46 + nl + xl;) {
                size_t id = (size_t)Le(&cd[x], 2), len = (size_t)Le(&cd[x + 2], 2);
                if (id == 1 && len >= 8 && x + 12 <= cd.size()) { usize = Le(&cd[x + 4], 8); break; }
                x += 4 + len;
            }
        o += 46 + nl + xl + cl;
        UINT cp = (flags & 0x800) ? CP_UTF8 : 437;
        int wl = MultiByteToWideChar(cp, 0, raw.data(), (int)raw.size(), nullptr, 0);
        std::wstring name(wl, L'\0');
        MultiByteToWideChar(cp, 0, raw.data(), (int)raw.size(), name.data(), wl);
        std::replace(name.begin(), name.end(), L'\\', L'/');
        bool dir = !name.empty() && name.back() == L'/';
        while (!name.empty() && name.back() == L'/') name.pop_back();
        while (!name.empty() && name.front() == L'/') name.erase(0, 1);
        if (name.empty() || Climbs(name)) continue;
        FILETIME local{}, mt{};
        DosDateTimeToFileTime((WORD)ddate, (WORD)dtime, &local);
        LocalFileTimeToFileTime(&local, &mt);
        for (size_t s = name.find(L'/'); s != std::wstring::npos; s = name.find(L'/', s + 1))
            add(name.substr(0, s), true, -1, mt);  // folders the archive only implies
        add(name, dir, dir ? -1 : (long long)usize, mt);
    }
    return true;
}
}  // namespace detail

// The items directly inside `inner` ("" = the archive's top). ok = false when the archive can't be read.
inline std::vector<Item> List(const std::wstring& archive, const std::wstring& inner, bool& ok) {
    std::vector<detail::Raw> all;
    ok = detail::ReadAll(archive, all);
    std::vector<Item> r;
    const std::wstring pre = inner.empty() ? L"" : inner + L"/";
    for (auto& e : all) {
        if (e.path.size() <= pre.size() || _wcsnicmp(e.path.c_str(), pre.c_str(), pre.size())) continue;
        std::wstring rest = e.path.substr(pre.size());
        if (rest.find(L'/') != std::wstring::npos) continue;
        r.push_back({rest, e.dir, e.dir ? -1 : e.size, e.mt});
    }
    return r;
}

// The path names an archive or a folder inside one.
inline bool IsFolder(const std::wstring& path) {
    std::wstring a, in;
    if (!Split(path, a, in)) return false;
    if (in.empty()) return true;
    size_t s = in.rfind(L'/');
    std::wstring parent = s == std::wstring::npos ? L"" : in.substr(0, s);
    std::wstring leaf = s == std::wstring::npos ? in : in.substr(s + 1);
    bool ok;
    for (auto& i : List(a, parent, ok)) if (i.dir && !_wcsicmp(i.name.c_str(), leaf.c_str())) return true;
    return false;
}
// The path runs into an archive: the archive itself or anything in it.
inline bool IsWithin(const std::wstring& path) {
    std::wstring a, in;
    return Split(path, a, in);
}

// Something inside an archive (not the archive itself).
inline bool IsInside(const std::wstring& path) {
    std::wstring a, in;
    return Split(path, a, in) && !in.empty();
}

// Copies items inside archives into the folder `dest` through Windows' ZIP folder. Needs COM on this thread.
// hwnd = nullptr: no dialogs (tests). False if anything failed or was cancelled.
inline bool Extract(const std::vector<std::wstring>& items, const std::wstring& dest, HWND hwnd) {
    IFileOperation* op = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op)))) return false;
    op->SetOwnerWindow(hwnd);
    op->SetOperationFlags(hwnd ? FOF_ALLOWUNDO | FOFX_NOMINIMIZEBOX
                               : FOF_SILENT | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_NOCONFIRMMKDIR);
    IShellItem* to = nullptr;
    bool ok = SUCCEEDED(SHCreateItemFromParsingName(dest.c_str(), nullptr, IID_PPV_ARGS(&to)));
    for (size_t i = 0; ok && i < items.size(); ++i) {
        IShellItem* from = nullptr;
        ok = SUCCEEDED(SHCreateItemFromParsingName(items[i].c_str(), nullptr, IID_PPV_ARGS(&from))) &&
             SUCCEEDED(op->CopyItem(from, to, nullptr, nullptr));
        if (from) from->Release();
    }
    BOOL aborted = FALSE;
    if (ok) ok = SUCCEEDED(op->PerformOperations()) && SUCCEEDED(op->GetAnyOperationsAborted(&aborted)) && !aborted;
    if (to) to->Release();
    op->Release();
    return ok;
}

// Opens a file inside an archive with its usual program, after unpacking it to %TEMP%\FXP-zip\<n>\.
inline bool OpenItem(const std::wstring& path, HWND hwnd) {
    wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
    std::wstring dir = std::wstring(tmp) + L"FXP-zip\\" + std::to_wstring(std::hash<std::wstring>{}(path) % 1000000007);
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    std::wstring file = dir + L"\\" + path.substr(path.find_last_of(L'\\') + 1);
    DeleteFileW(file.c_str());  // a fresh copy each time: the archive may have changed
    if (!Extract({path}, dir, nullptr) || !IsFile(file)) return false;
    return (INT_PTR)ShellExecuteW(hwnd, L"open", file.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL) > 32;
}

}  // namespace fxp::zip
