#pragma once
#ifndef FXP_FOLDERICONS_H
#define FXP_FOLDERICONS_H

#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <string>
#include <vector>
#include <set>
#include <filesystem>
#include <algorithm>
#include <cwctype>

namespace fxp {

struct ColorPaletteEntry {
    const wchar_t* name;
    UINT32 d2dColor;      // 0xRRGGBB format for Direct2D
    const wchar_t* icoName;
};

// Known folder color presets mapped to Direct2D hex colors and icon filenames.
inline const ColorPaletteEntry kFolderColors[] = {
    { L"Red",    0xEF4444, L"red.ico" },
    { L"Green",  0x22C55E, L"green.ico" },
    { L"Blue",   0x3B82F6, L"blue.ico" },
    { L"Orange", 0xF97316, L"orange.ico" },
    { L"Azure",  0x06B6D4, L"azure.ico" },
    { L"Pink",   0xEC4899, L"pink.ico" },
    { L"Violet", 0x8B5CF6, L"violet.ico" },
    { L"White",  0xF8FAFC, L"white.ico" },
    { L"Black",  0x1E293B, L"black.ico" },
    { L"Gray",   0x64748B, L"gray.ico" },
    { L"Brown",  0x92400E, L"brown.ico" },
    { L"Lemon",  0xEAB308, L"lemon.ico" }
};

struct FolderIconLibrary {
    std::wstring uuid;
    std::wstring name;
    std::wstring iconFile;
    std::wstring folderPath;
    std::vector<std::wstring> icons;
};

class FolderIconEngine {
public:
    // Decodes an .ico at px pixels: the smallest image inside that is at least px (else the largest),
    // scaled down to px, as premultiplied BGRA. Null if the file cannot be read. The caller releases it.
    static IWICBitmap* DecodeIcon(IWICImagingFactory* w, const std::wstring& path, UINT px) {
        IWICBitmapDecoder* d = nullptr;
        if (!w || !px || FAILED(w->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d))) return nullptr;
        IWICBitmapFrameDecode* fr = nullptr;
        UINT n = 0, bw = 0, bh = 0;
        d->GetFrameCount(&n);
        for (UINT i = 0; i < n; i++) {
            IWICBitmapFrameDecode* f = nullptr;
            UINT fw = 0, fh = 0;
            if (FAILED(d->GetFrame(i, &f))) continue;
            f->GetSize(&fw, &fh);
            // Among equal sizes the first one wins: WIC lists the deepest color version first.
            if (fw && fh && fw <= 4096 && fh <= 4 * fw && (!fr || (fw >= px ? bw < px || fw < bw : fw > bw))) {
                if (fr) fr->Release();
                fr = f; bw = fw; bh = fh;
            } else f->Release();
        }
        IWICFormatConverter* cv = nullptr;
        IWICBitmapScaler* sc = nullptr;
        IWICBitmap* out = nullptr;
        if (fr && SUCCEEDED(w->CreateFormatConverter(&cv)) &&
            SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
            IWICBitmapSource* src = cv;
            if (bw > px && SUCCEEDED(w->CreateBitmapScaler(&sc)) &&
                SUCCEEDED(sc->Initialize(cv, px, std::max(1u, (UINT)((ULONGLONG)bh * px / bw)), WICBitmapInterpolationModeFant))) src = sc;
            if (FAILED(w->CreateBitmapFromSource(src, WICBitmapCacheOnLoad, &out))) out = nullptr;
        }
        for (IUnknown* u : {(IUnknown*)sc, (IUnknown*)cv, (IUnknown*)fr, (IUnknown*)d}) if (u) u->Release();
        return out;
    }

    static std::wstring ExeIconsDirectory() {
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(NULL, exe, MAX_PATH);
        PathRemoveFileSpecW(exe);
        return std::wstring(exe) + L"\\icons";
    }

    static std::wstring UserIconsDirectory() {
        wchar_t appData[MAX_PATH];
        if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, appData))) {
            return std::wstring(appData) + L"\\FXP\\icons";
        }
        return L"";
    }

    static bool IsDirWritable(const std::wstring& dir) {
        DWORD attr = GetFileAttributesW(dir.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) return false;
        std::wstring probe = dir + L"\\.fxp-write-test-" + std::to_wstring(GetCurrentProcessId());
        HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        CloseHandle(h);
        return true;
    }

    // Returns the writable folder for custom/AI icons: <exe dir>\icons if it already exists and is writable
    // (portable install), otherwise %APPDATA%\FXP\icons (Program Files and fresh installs).
    static std::wstring GetIconsDirectory() {
        std::wstring local = ExeIconsDirectory();
        if (IsDirWritable(local)) return local;
        std::wstring user = UserIconsDirectory();
        if (!user.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(user, ec);
            if (!ec || PathFileExistsW(user.c_str())) return user;
        }
        std::error_code ec;
        std::filesystem::create_directories(local, ec);
        return local;
    }

    // Inspects a folder's desktop.ini for a custom icon or preset color.
    static bool InspectFolderCustomization(const std::wstring& folderPath, UINT32& outColor, std::wstring& outIcoPath) {
        DWORD attr = GetFileAttributesW(folderPath.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) return false;
        if (!(attr & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM))) return false;

        std::wstring iniPath = folderPath + L"\\desktop.ini";
        if (!PathFileExistsW(iniPath.c_str())) return false;

        wchar_t iconRes[MAX_PATH] = {0};
        GetPrivateProfileStringW(L".ShellClassInfo", L"IconResource", L"", iconRes, MAX_PATH, iniPath.c_str());
        if (iconRes[0] == L'\0') {
            GetPrivateProfileStringW(L".ShellClassInfo", L"IconFile", L"", iconRes, MAX_PATH, iniPath.c_str());
        }
        if (iconRes[0] == L'\0') return false;

        std::wstring raw(iconRes);
        size_t comma = raw.find(L',');
        std::wstring icoName = (comma != std::wstring::npos) ? raw.substr(0, comma) : raw;
        while (!icoName.empty() && (icoName.front() == L' ' || icoName.front() == L'"')) icoName.erase(0, 1);
        while (!icoName.empty() && (icoName.back() == L' ' || icoName.back() == L'"')) icoName.pop_back();
        if (icoName.empty()) return false;

        outIcoPath = PathIsRelativeW(icoName.c_str()) ? (folderPath + L"\\" + icoName) : icoName;

        std::wstring stem = std::filesystem::path(icoName).stem().wstring();
        std::transform(stem.begin(), stem.end(), stem.begin(), ::towlower);
        if (stem.rfind(L"fxp-folder-", 0) == 0) stem = stem.substr(11);

        for (const auto& item : kFolderColors) {
            std::wstring testColor = item.name;
            std::transform(testColor.begin(), testColor.end(), testColor.begin(), ::towlower);
            if (stem == testColor) {
                outColor = item.d2dColor;
                return true;
            }
        }
        return true;
    }

    // Copies an .ico into folderPath and sets IconResource in desktop.ini, preserving existing metadata keys.
    static bool ApplyIconFile(const std::wstring& folderPath, const std::wstring& sourceIcoPath, const std::wstring& iconLabel) {
        if (!PathFileExistsW(folderPath.c_str())) return false;
        if (!PathFileExistsW(sourceIcoPath.c_str())) return false;

        std::wstring destIcoName = L"fxp-folder-" + iconLabel + L".ico";
        std::wstring destIcoPath = folderPath + L"\\" + destIcoName;
        std::wstring iniPath = folderPath + L"\\desktop.ini";

        if (PathFileExistsW(destIcoPath.c_str())) {
            SetFileAttributesW(destIcoPath.c_str(), FILE_ATTRIBUTE_NORMAL);
        }
        if (PathFileExistsW(iniPath.c_str())) {
            SetFileAttributesW(iniPath.c_str(), FILE_ATTRIBUTE_NORMAL);
        }

        if (!CopyFileW(sourceIcoPath.c_str(), destIcoPath.c_str(), FALSE)) {
            return false;
        }
        SetFileAttributesW(destIcoPath.c_str(), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);

        // Create desktop.ini with a UTF-16 LE BOM if missing so Unicode icon names work in Explorer.
        if (!PathFileExistsW(iniPath.c_str())) {
            HANDLE hFile = CreateFileW(iniPath.c_str(), GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
            if (hFile == INVALID_HANDLE_VALUE) {
                SetFileAttributesW(destIcoPath.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(destIcoPath.c_str());
                return false;
            }
            const BYTE bom[2] = { 0xFF, 0xFE };
            DWORD written = 0;
            BOOL okBom = WriteFile(hFile, bom, sizeof(bom), &written, NULL) && written == sizeof(bom);
            CloseHandle(hFile);
            if (!okBom) {
                DeleteFileW(iniPath.c_str());
                SetFileAttributesW(destIcoPath.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(destIcoPath.c_str());
                return false;
            }
        }

        std::wstring val = destIcoName + L",0";
        BOOL wrote = WritePrivateProfileStringW(L".ShellClassInfo", L"IconResource", val.c_str(), iniPath.c_str());
        WritePrivateProfileStringW(L".ShellClassInfo", L"IconFile", NULL, iniPath.c_str());
        WritePrivateProfileStringW(L".ShellClassInfo", L"IconIndex", NULL, iniPath.c_str());
        WritePrivateProfileStringW(NULL, NULL, NULL, iniPath.c_str());
        SetFileAttributesW(iniPath.c_str(), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
        if (!wrote) {
            SetFileAttributesW(destIcoPath.c_str(), FILE_ATTRIBUTE_NORMAL);
            DeleteFileW(destIcoPath.c_str());
            return false;
        }

        DWORD dirAttr = GetFileAttributesW(folderPath.c_str());
        if (dirAttr != INVALID_FILE_ATTRIBUTES) {
            SetFileAttributesW(folderPath.c_str(), dirAttr | FILE_ATTRIBUTE_READONLY);
        }

        SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATH | SHCNF_FLUSH, folderPath.c_str(), NULL);
        SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATH | SHCNF_FLUSH, folderPath.c_str(), NULL);
        return true;
    }

    // Removes FXP folder icon files and IconResource/IconFile entries while keeping other desktop.ini keys.
    static bool ResetFolder(const std::wstring& folderPath) {
        if (!PathFileExistsW(folderPath.c_str())) return false;

        std::wstring iniPath = folderPath + L"\\desktop.ini";
        bool removedIni = false;
        if (PathFileExistsW(iniPath.c_str())) {
            SetFileAttributesW(iniPath.c_str(), FILE_ATTRIBUTE_NORMAL);
            WritePrivateProfileStringW(L".ShellClassInfo", L"IconResource", NULL, iniPath.c_str());
            WritePrivateProfileStringW(L".ShellClassInfo", L"IconFile", NULL, iniPath.c_str());
            WritePrivateProfileStringW(L".ShellClassInfo", L"IconIndex", NULL, iniPath.c_str());
            WritePrivateProfileStringW(NULL, NULL, NULL, iniPath.c_str());

            wchar_t sections[4096] = {};
            DWORD slen = GetPrivateProfileSectionNamesW(sections, 4096, iniPath.c_str());
            bool hasOtherData = false;
            for (const wchar_t* s = sections; s < sections + slen && *s; s += wcslen(s) + 1) {
                wchar_t keys[4096] = {};
                DWORD klen = GetPrivateProfileSectionW(s, keys, 4096, iniPath.c_str());
                if (klen > 0 && keys[0] != 0) {
                    hasOtherData = true;
                    break;
                }
            }
            if (!hasOtherData) {
                DeleteFileW(iniPath.c_str());
                removedIni = true;
            } else {
                SetFileAttributesW(iniPath.c_str(), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
            }
        } else {
            removedIni = true;
        }

        WIN32_FIND_DATAW fd;
        const wchar_t* patterns[] = { L"\\fxp-folder-*.ico" };
        for (const wchar_t* pat : patterns) {
            std::wstring searchPattern = folderPath + pat;
            HANDLE hFind = FindFirstFileW(searchPattern.c_str(), &fd);
            if (hFind != INVALID_HANDLE_VALUE) {
                do {
                    std::wstring target = folderPath + L"\\" + fd.cFileName;
                    SetFileAttributesW(target.c_str(), FILE_ATTRIBUTE_NORMAL);
                    DeleteFileW(target.c_str());
                } while (FindNextFileW(hFind, &fd));
                FindClose(hFind);
            }
        }

        if (removedIni) {
            DWORD dirAttr = GetFileAttributesW(folderPath.c_str());
            if (dirAttr != INVALID_FILE_ATTRIBUTES) {
                SetFileAttributesW(folderPath.c_str(), dirAttr & ~FILE_ATTRIBUTE_READONLY);
            }
        }

        SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATH | SHCNF_FLUSH, folderPath.c_str(), NULL);
        SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATH | SHCNF_FLUSH, folderPath.c_str(), NULL);
        return true;
    }

    // Enumerates icon libraries from both the writable user dir and (if separate) <exe dir>\icons.
    static std::vector<FolderIconLibrary> EnumerateLibraries() {
        std::vector<FolderIconLibrary> result;
        std::set<std::wstring> seenUuids;
        std::vector<std::wstring> roots;
        std::wstring writable = GetIconsDirectory();
        if (!writable.empty()) roots.push_back(writable);
        std::wstring local = ExeIconsDirectory();
        if (!local.empty() && _wcsicmp(local.c_str(), writable.c_str()) != 0) roots.push_back(local);

        for (const auto& iconsDir : roots) {
            std::error_code ec;
            for (const auto& entry : std::filesystem::directory_iterator(iconsDir, ec)) {
                if (ec) break;
                std::error_code entryEc;
                if (!entry.is_directory(entryEc) || entryEc) continue;
                std::wstring uuid = entry.path().filename().wstring();
                std::wstring uuidKey = uuid;
                std::transform(uuidKey.begin(), uuidKey.end(), uuidKey.begin(), ::towlower);
                if (!seenUuids.insert(uuidKey).second) continue;

                std::wstring libPath = entry.path().wstring();
                std::wstring iniFile = libPath + L"\\library.ini";

                FolderIconLibrary lib;
                lib.uuid = uuid;
                lib.folderPath = libPath;

                if (PathFileExistsW(iniFile.c_str())) {
                    wchar_t buf[256];
                    GetPrivateProfileStringW(L"properties", L"name", lib.uuid.c_str(), buf, 256, iniFile.c_str());
                    lib.name = buf;
                    GetPrivateProfileStringW(L"properties", L"icon", L"", buf, 256, iniFile.c_str());
                    lib.iconFile = buf;
                } else {
                    lib.name = lib.uuid;
                }

                std::error_code fileEc;
                for (const auto& file : std::filesystem::directory_iterator(libPath, fileEc)) {
                    if (fileEc) break;
                    if (_wcsicmp(file.path().extension().c_str(), L".ico") == 0) {
                        lib.icons.push_back(file.path().filename().wstring());
                    }
                }
                result.push_back(std::move(lib));
            }
        }
        return result;
    }
};

} // namespace fxp

#endif // FXP_FOLDERICONS_H
