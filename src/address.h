#pragma once
// Resolves Windows address bar inputs: environment variables (%APPDATA%), shell: names,
// CLSID ::{...} paths, file: URIs, ~ home shortcuts, friendly folder names, UNC shares,
// relative paths, ZIP archives, .lnk folder shortcuts, and ordinary file/folder paths.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <algorithm>
#include <cwctype>
#include <string>
#include <vector>
#include "zipview.h"

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")

namespace fxp::address {

enum class Kind { Invalid, Folder, ThisPC, File, ShellVirtual };

struct Result {
    Kind kind = Kind::Invalid;
    std::wstring path;
    std::wstring selectName;
};

inline std::wstring Trim(std::wstring s) {
    size_t a = 0;
    while (a < s.size() && iswspace(s[a])) ++a;
    size_t b = s.size();
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

inline std::wstring Unquote(std::wstring s) {
    s = Trim(std::move(s));
    if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"') {
        s = Trim(s.substr(1, s.size() - 2));
    }
    return s;
}

inline std::wstring ToLower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

inline bool StartsWithCI(const std::wstring& s, const wchar_t* prefix) {
    size_t n = wcslen(prefix);
    return s.size() >= n && _wcsnicmp(s.c_str(), prefix, n) == 0;
}

inline std::wstring KnownPath(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p) out = p;
    CoTaskMemFree(p);
    return out;
}

inline std::wstring TempDirPath() {
    wchar_t buf[MAX_PATH + 1]{};
    DWORD n = GetTempPathW(MAX_PATH + 1, buf);
    if (n == 0) return {};
    if (n <= MAX_PATH) return std::wstring(buf, n);
    std::vector<wchar_t> big(n + 1);
    DWORD n2 = GetTempPathW(n + 1, big.data());
    return n2 > 0 ? std::wstring(big.data(), n2) : std::wstring{};
}

inline std::wstring ExpandEnv(const std::wstring& s) {
    if (s.find(L'%') == std::wstring::npos) return s;
    DWORD need = ExpandEnvironmentStringsW(s.c_str(), nullptr, 0);
    if (need == 0) return s;
    std::vector<wchar_t> buf(need + 1);
    DWORD wrote = ExpandEnvironmentStringsW(s.c_str(), buf.data(), need + 1);
    if (wrote == 0) return s;
    return std::wstring(buf.data());
}

inline std::wstring NormFolder(std::wstring p) {
    for (auto& c : p) if (c == L'/') c = L'\\';
    // Strip extended-length prefixes so shell and UI code see standard paths.
    if (StartsWithCI(p, L"\\\\?\\UNC\\")) {
        p = L"\\\\" + p.substr(8);
    } else if (p.size() >= 6 && p.rfind(L"\\\\?\\", 0) == 0 && iswalpha(p[4]) && p[5] == L':') {
        p = p.substr(4);
    }
    // Collapse consecutive backslashes while preserving a leading UNC double backslash.
    bool unc = p.rfind(L"\\\\", 0) == 0;
    std::wstring out;
    out.reserve(p.size());
    size_t i = 0;
    if (unc) {
        out = L"\\\\";
        while (i < p.size() && p[i] == L'\\') ++i;
    }
    bool prevSlash = false;
    for (; i < p.size(); ++i) {
        if (p[i] == L'\\') {
            if (!prevSlash) out.push_back(L'\\');
            prevSlash = true;
        } else {
            out.push_back(p[i]);
            prevSlash = false;
        }
    }
    p = std::move(out);
    // Append backslash to bare drive letters BEFORE any GetFullPathNameW call.
    if (p.size() == 2 && iswalpha(p[0]) && p[1] == L':') p.push_back(L'\\');
    if (unc) {
        while (p.size() > 2 && p.back() == L'\\') p.pop_back();
    } else {
        while (p.size() > 3 && p.back() == L'\\') p.pop_back();
    }
    return p;
}

inline std::wstring FullPathLexical(const std::wstring& p) {
    DWORD need = GetFullPathNameW(p.c_str(), 0, nullptr, nullptr);
    if (need == 0) return p;
    std::vector<wchar_t> buf(need + 1);
    DWORD wrote = GetFullPathNameW(p.c_str(), need + 1, buf.data(), nullptr);
    if (wrote == 0) return p;
    return std::wstring(buf.data(), wrote);
}

inline std::wstring ResolveLnkTarget(const std::wstring& lnkPath) {
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl)))) return {};
    IPersistFile* pf = nullptr;
    std::wstring target;
    if (SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&pf)))) {
        if (SUCCEEDED(pf->Load(lnkPath.c_str(), STGM_READ))) {
            wchar_t buf[MAX_PATH * 4]{};
            if (SUCCEEDED(sl->GetPath(buf, (int)(sizeof(buf) / sizeof(buf[0])), nullptr, SLGP_RAWPATH)) && buf[0]) {
                target = ExpandEnv(buf);
            }
        }
        pf->Release();
    }
    sl->Release();
    return target;
}

inline std::wstring ParentDir(const std::wstring& p) {
    size_t i = p.find_last_of(L'\\');
    if (i == std::wstring::npos) return p;
    if (i == 2 && p.size() >= 3 && iswalpha(p[0]) && p[1] == L':') return p.substr(0, 3);
    if (i == 1 && p[0] == L'\\') return p.size() > 2 ? L"\\\\" : p;
    return p.substr(0, i);
}

inline std::wstring LeafName(const std::wstring& p) {
    size_t i = p.find_last_of(L'\\');
    return i == std::wstring::npos ? p : p.substr(i + 1);
}

inline bool EndsWithCI(const std::wstring& s, const wchar_t* suffix) {
    size_t n = wcslen(suffix);
    return s.size() >= n && _wcsicmp(s.c_str() + (s.size() - n), suffix) == 0;
}

inline Result ClassifyFilesystemPath(std::wstring p, int lnkDepth = 0) {
    p = NormFolder(std::move(p));
    if (p.empty()) return {};
    if (p == L"\\\\") return {Kind::Folder, L"\\\\", {}};
    if (p.rfind(L"\\\\", 0) == 0) {
        size_t shareSlash = p.find(L'\\', 2);
        if (shareSlash == std::wstring::npos) return {Kind::Folder, p, {}};
        if (p.find(L"\\.") != std::wstring::npos || p.find(L"\\..") != std::wstring::npos) {
            p = NormFolder(FullPathLexical(p));
        }
        return {Kind::Folder, p, {}};
    }
    if (p.size() >= 3 && iswalpha(p[0]) && p[1] == L':' && p[2] == L'\\') {
        p = NormFolder(FullPathLexical(p));
        DWORD attr = GetFileAttributesW(p.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES) {
            if (attr & FILE_ATTRIBUTE_DIRECTORY) return {Kind::Folder, p, {}};
            if (fxp::zip::IsFolder(p)) return {Kind::Folder, p, {}};
            if (lnkDepth < 2 && EndsWithCI(p, L".lnk")) {
                std::wstring target = ResolveLnkTarget(p);
                if (!target.empty()) {
                    Result tr = ClassifyFilesystemPath(target, lnkDepth + 1);
                    if (tr.kind == Kind::Folder || tr.kind == Kind::ThisPC) return tr;
                }
            }
            std::wstring parent = ParentDir(p);
            std::wstring leaf = LeafName(p);
            if (!parent.empty() && !leaf.empty()) return {Kind::File, parent, leaf};
            return {Kind::Invalid, {}, {}};
        }
        if (fxp::zip::IsFolder(p)) return {Kind::Folder, p, {}};
    }
    return {};
}

inline bool PidlEqualsKnown(PIDLIST_ABSOLUTE pidl, REFKNOWNFOLDERID id) {
    PIDLIST_ABSOLUTE kp = nullptr;
    if (FAILED(SHGetKnownFolderIDList(id, 0, nullptr, &kp))) return false;
    bool eq = ILIsEqual(pidl, kp) != FALSE;
    CoTaskMemFree(kp);
    return eq;
}

inline Result ResolveShellPidl(const std::wstring& shellName) {
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(SHParseDisplayName(shellName.c_str(), nullptr, &pidl, 0, nullptr)) || !pidl) {
        return {};
    }
    Result res;
    if (PidlEqualsKnown(pidl, FOLDERID_ComputerFolder)) {
        res = {Kind::ThisPC, L"::PC", {}};
    } else if (PidlEqualsKnown(pidl, FOLDERID_NetworkFolder)) {
        res = {Kind::Folder, L"\\\\", {}};
    } else {
        wchar_t buf[4096]{};
        if (SHGetPathFromIDListEx(pidl, buf, 4096, GPFIDL_DEFAULT) && buf[0]) {
            res = ClassifyFilesystemPath(buf);
        } else {
            res = {Kind::ShellVirtual, shellName, {}};
        }
    }
    CoTaskMemFree(pidl);
    return res;
}

inline std::wstring JoinSub(const std::wstring& base, const std::wstring& tail) {
    if (tail.empty()) return base;
    std::wstring b = NormFolder(base);
    if (!b.empty() && b.back() == L'\\') return b + tail;
    return b + L"\\" + tail;
}

inline Result ResolveFriendlyFolder(const std::wstring& headLower, const std::wstring& tail) {
    if (tail.empty()) {
        if (headLower == L"this pc" || headLower == L"computer" || headLower == L"my computer") {
            return {Kind::ThisPC, L"::PC", {}};
        }
        if (headLower == L"network") {
            return {Kind::Folder, L"\\\\", {}};
        }
        if (headLower == L"recycle bin") {
            return ResolveShellPidl(L"shell:RecycleBinFolder");
        }
        if (headLower == L"control panel") {
            return ResolveShellPidl(L"shell:ControlPanelFolder");
        }
        if (headLower == L"applications" || headLower == L"apps") {
            return ResolveShellPidl(L"shell:AppsFolder");
        }
    }

    if (headLower == L"temp") {
        std::wstring base = TempDirPath();
        return base.empty() ? Result{} : ClassifyFilesystemPath(JoinSub(base, tail));
    }
    if (headLower == L"onedrive") {
        std::wstring base = KnownPath(FOLDERID_SkyDrive);
        if (base.empty()) {
            std::wstring env = ExpandEnv(L"%OneDrive%");
            if (env != L"%OneDrive%") base = env;
        }
        return base.empty() ? Result{} : ClassifyFilesystemPath(JoinSub(base, tail));
    }

    struct Entry { const wchar_t* name; const KNOWNFOLDERID* id; };
    static const Entry table[] = {
        {L"desktop", &FOLDERID_Desktop},
        {L"documents", &FOLDERID_Documents},
        {L"my documents", &FOLDERID_Documents},
        {L"downloads", &FOLDERID_Downloads},
        {L"pictures", &FOLDERID_Pictures},
        {L"my pictures", &FOLDERID_Pictures},
        {L"videos", &FOLDERID_Videos},
        {L"my videos", &FOLDERID_Videos},
        {L"music", &FOLDERID_Music},
        {L"my music", &FOLDERID_Music},
        {L"home", &FOLDERID_Profile},
        {L"profile", &FOLDERID_Profile},
        {L"userprofile", &FOLDERID_Profile},
        {L"appdata", &FOLDERID_RoamingAppData},
        {L"roaming", &FOLDERID_RoamingAppData},
        {L"localappdata", &FOLDERID_LocalAppData},
        {L"programdata", &FOLDERID_ProgramData},
        {L"program files", &FOLDERID_ProgramFiles},
        {L"program files (x86)", &FOLDERID_ProgramFilesX86},
        {L"windows", &FOLDERID_Windows},
        {L"system32", &FOLDERID_System},
        {L"fonts", &FOLDERID_Fonts},
        {L"startup", &FOLDERID_Startup},
        {L"sendto", &FOLDERID_SendTo},
        {L"recent", &FOLDERID_Recent},
        {L"favorites", &FOLDERID_Favorites},
        {L"links", &FOLDERID_Links},
        {L"saved games", &FOLDERID_SavedGames},
        {L"screenshots", &FOLDERID_Screenshots},
        {L"contacts", &FOLDERID_Contacts},
        {L"searches", &FOLDERID_SavedSearches},
        {L"public", &FOLDERID_Public},
        {L"users", &FOLDERID_UserProfiles},
    };
    for (const auto& e : table) {
        if (headLower == e.name) {
            std::wstring base = KnownPath(*e.id);
            if (base.empty()) return {};
            return ClassifyFilesystemPath(JoinSub(base, tail));
        }
    }
    return {};
}

inline Result Resolve(const std::wstring& rawInput, const std::wstring& currentDir = L"") {
    std::wstring s = Unquote(rawInput);
    if (s.empty()) return {};

    // 2. Internal virtual marker for This PC.
    if (_wcsicmp(s.c_str(), L"::PC") == 0) {
        return {Kind::ThisPC, L"::PC", {}};
    }

    // 3. file: URI support (e.g. file:///C:/Users/Name/My%20Docs).
    if (StartsWithCI(s, L"file:")) {
        wchar_t buf[4096]{};
        DWORD len = 4096;
        if (SUCCEEDED(PathCreateFromUrlW(s.c_str(), buf, &len, 0)) && buf[0]) {
            s = Unquote(buf);
        }
    }

    // 4. Environment variables (%APPDATA%, %LOCALAPPDATA%, %USERPROFILE%, %TEMP%, custom vars, etc.).
    s = Unquote(ExpandEnv(s));
    if (s.empty()) return {};

    // 5. Home directory shorthand (~, ~/, ~\).
    if (s == L"~" || (s.size() >= 2 && s[0] == L'~' && (s[1] == L'\\' || s[1] == L'/'))) {
        std::wstring home = KnownPath(FOLDERID_Profile);
        if (!home.empty()) {
            std::wstring tail = s.size() > 2 ? s.substr(2) : L"";
            for (auto& c : tail) if (c == L'/') c = L'\\';
            s = tail.empty() ? home : JoinSub(home, tail);
        }
    }

    // 6. shell: commands and ::{CLSID} shell namespace paths.
    if (StartsWithCI(s, L"shell:")) {
        std::wstring sh = s;
        for (auto& c : sh) if (c == L'/') c = L'\\';
        size_t slash = sh.find(L'\\', 6);
        std::wstring head = slash == std::wstring::npos ? sh : sh.substr(0, slash);
        std::wstring tail = slash == std::wstring::npos ? L"" : sh.substr(slash + 1);
        if (_wcsicmp(head.c_str(), L"shell:temp") == 0) {
            std::wstring base = TempDirPath();
            return base.empty() ? Result{} : ClassifyFilesystemPath(JoinSub(base, tail));
        }
        Result r = ResolveShellPidl(sh);
        if (r.kind != Kind::Invalid) return r;
        if (!tail.empty()) {
            Result hr = ResolveShellPidl(head);
            if (hr.kind == Kind::Folder && hr.path != L"\\\\") {
                return ClassifyFilesystemPath(JoinSub(hr.path, tail));
            }
        }
        return {};
    }
    if (s.rfind(L"::", 0) == 0) {
        return ResolveShellPidl(s);
    }

    // 7. Standardize slashes and handle drive-root, drive-relative, UNC, and drive-rooted paths.
    for (auto& c : s) if (c == L'/') c = L'\\';
    if (s.size() >= 1 && s[0] == L'\\' && (s.size() == 1 || s[1] != L'\\')) {
        if (currentDir.size() >= 2 && iswalpha(currentDir[0]) && currentDir[1] == L':') {
            s = currentDir.substr(0, 2) + s;
        }
    } else if (s.size() >= 3 && iswalpha(s[0]) && s[1] == L':' && s[2] != L'\\') {
        if (currentDir.size() >= 2 && iswalpha(currentDir[0]) && currentDir[1] == L':' &&
            towlower(currentDir[0]) == towlower(s[0])) {
            s = JoinSub(currentDir, s.substr(2));
        } else {
            s = s.substr(0, 2) + L"\\" + s.substr(2);
        }
    }

    if (s.rfind(L"\\\\", 0) == 0 || (s.size() >= 2 && iswalpha(s[0]) && s[1] == L':')) {
        return ClassifyFilesystemPath(s);
    }

    // 8. Relative path against the active folder.
    bool hasBase = !currentDir.empty() && _wcsicmp(currentDir.c_str(), L"::PC") != 0 && currentDir != L"\\\\";
    if (hasBase && currentDir.rfind(L"\\\\", 0) == 0 && currentDir.find(L'\\', 2) == std::wstring::npos) {
        hasBase = false;
    }
    if (hasBase) {
        Result rel = ClassifyFilesystemPath(JoinSub(currentDir, s));
        if (rel.kind != Kind::Invalid) return rel;
    }

    // 9. Friendly Windows folder names (e.g. Desktop, Downloads, AppData, Windows\System32).
    size_t slash = s.find(L'\\');
    std::wstring head = slash == std::wstring::npos ? s : s.substr(0, slash);
    std::wstring tail = slash == std::wstring::npos ? L"" : s.substr(slash + 1);
    Result fr = ResolveFriendlyFolder(ToLower(head), tail);
    if (fr.kind != Kind::Invalid) return fr;

    // 10. Final fallback: ask the Windows shell directly for localized virtual/known names.
    if (s.find(L"://") == std::wstring::npos) {
        Result sr = ResolveShellPidl(s);
        if (sr.kind != Kind::Invalid) return sr;
    }

    return {};
}

inline bool OpenShellVirtual(HWND hwnd, const std::wstring& shellName) {
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(SHParseDisplayName(shellName.c_str(), nullptr, &pidl, 0, nullptr)) || !pidl) {
        return false;
    }
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_IDLIST;
    sei.hwnd = hwnd;
    sei.lpVerb = L"open";
    sei.lpIDList = pidl;
    sei.nShow = SW_SHOWNORMAL;
    BOOL ok = ShellExecuteExW(&sei);
    CoTaskMemFree(pidl);
    return ok != FALSE;
}

}  // namespace fxp::address
