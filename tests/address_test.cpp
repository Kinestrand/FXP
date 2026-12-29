// Offline tests for fxp::address::Resolve covering Windows environment variables,
// shell: names, CLSIDs, file: URIs, ~ home shortcuts, friendly names, relative paths,
// drive-letter normalization, UNC paths, ZIP archives, .lnk folder shortcuts, and files.
#include "../src/address.h"
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;
using namespace fxp::address;

static bool EqPath(const std::wstring& a, const std::wstring& b) {
    return _wcsicmp(NormFolder(a).c_str(), NormFolder(b).c_str()) == 0;
}

static bool CreateShortcut(const fs::path& lnkPath, const fs::path& targetPath) {
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl)))) return false;
    sl->SetPath(targetPath.wstring().c_str());
    IPersistFile* pf = nullptr;
    bool ok = false;
    if (SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&pf)))) {
        ok = SUCCEEDED(pf->Save(lnkPath.wstring().c_str(), TRUE));
        pf->Release();
    }
    sl->Release();
    return ok;
}

static std::wstring ToFileUri(const fs::path& p) {
    wchar_t buf[4096]{};
    DWORD len = 4096;
    HRESULT hr = UrlCreateFromPathW(p.wstring().c_str(), buf, &len, 0);
    assert(SUCCEEDED(hr));
    return buf;
}

int main() {
    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    assert(SUCCEEDED(co));

    fs::path root = fs::temp_directory_path() / L"fxp-addr test";
    fs::remove_all(root);
    fs::create_directories(root / L"sub" / L"nested");
    fs::create_directories(root / L"sibling");
    {
        std::ofstream f(root / L"sub" / L"hello.txt", std::ios::binary);
        f << "hello";
    }
    // Create a real ZIP archive using Windows' built-in tar.exe.
    fs::path zipPath = root / L"sample.zip";
    wchar_t sys[MAX_PATH]{};
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring cmd = L"\"\"" + std::wstring(sys) + L"\\tar.exe\" -a -cf \"" + zipPath.wstring() +
                       L"\" -C \"" + (root / L"sub").wstring() + L"\" hello.txt\"";
    assert(_wsystem(cmd.c_str()) == 0 && fs::exists(zipPath));

    fs::path lnkPath = root / L"go-sub.lnk";
    assert(CreateShortcut(lnkPath, root / L"sub"));

    assert(SetEnvironmentVariableW(L"FXP_TEST_ROOT", root.wstring().c_str()));

    // Environment variables.
    std::wstring appData = KnownPath(FOLDERID_RoamingAppData);
    std::wstring localAppData = KnownPath(FOLDERID_LocalAppData);
    std::wstring profile = KnownPath(FOLDERID_Profile);
    std::wstring windir = KnownPath(FOLDERID_Windows);
    std::wstring tempDir = TempDirPath();
    assert(!appData.empty() && !localAppData.empty() && !profile.empty() && !windir.empty() && !tempDir.empty());

    auto r = Resolve(L"%APPDATA%");
    assert(r.kind == Kind::Folder && EqPath(r.path, appData));
    r = Resolve(L"%appdata%");
    assert(r.kind == Kind::Folder && EqPath(r.path, appData));
    r = Resolve(L"%LOCALAPPDATA%");
    assert(r.kind == Kind::Folder && EqPath(r.path, localAppData));
    r = Resolve(L"%USERPROFILE%");
    assert(r.kind == Kind::Folder && EqPath(r.path, profile));
    r = Resolve(L"%WINDIR%");
    assert(r.kind == Kind::Folder && EqPath(r.path, windir));
    r = Resolve(L"%TEMP%");
    assert(r.kind == Kind::Folder && EqPath(r.path, tempDir));
    r = Resolve(L"%FXP_TEST_ROOT%");
    assert(r.kind == Kind::Folder && EqPath(r.path, root.wstring()));
    r = Resolve(L"%FXP_TEST_ROOT%/sub");
    assert(r.kind == Kind::Folder && EqPath(r.path, (root / L"sub").wstring()));
    r = Resolve(L"  \"%FXP_TEST_ROOT%\\sub\"  ");
    assert(r.kind == Kind::Folder && EqPath(r.path, (root / L"sub").wstring()));
    puts("env ok");

    // Slashes, bare drive, file URI, home shorthand.
    r = Resolve(L"C:/Windows/System32");
    assert(r.kind == Kind::Folder && EqPath(r.path, L"C:\\Windows\\System32"));
    r = Resolve(L"C:\\\\Windows///System32\\\\");
    assert(r.kind == Kind::Folder && EqPath(r.path, L"C:\\Windows\\System32"));
    r = Resolve(L"C:");
    assert(r.kind == Kind::Folder && EqPath(r.path, L"C:\\"));
    r = Resolve(ToFileUri(root / L"sub"));
    assert(r.kind == Kind::Folder && EqPath(r.path, (root / L"sub").wstring()));
    r = Resolve(L"~");
    assert(r.kind == Kind::Folder && EqPath(r.path, profile));
    std::wstring desktop = KnownPath(FOLDERID_Desktop);
    if (!desktop.empty() && _wcsnicmp(desktop.c_str(), profile.c_str(), profile.size()) == 0) {
        r = Resolve(L"~\\Desktop");
        assert(r.kind == Kind::Folder && EqPath(r.path, desktop));
    }
    puts("slashes/uri/home ok");

    // shell: commands and CLSIDs.
    r = Resolve(L"shell:appdata");
    assert(r.kind == Kind::Folder && EqPath(r.path, appData));
    r = Resolve(L"shell:startup");
    assert(r.kind == Kind::Folder && EqPath(r.path, KnownPath(FOLDERID_Startup)));
    r = Resolve(L"shell:downloads");
    assert(r.kind == Kind::Folder && EqPath(r.path, KnownPath(FOLDERID_Downloads)));
    r = Resolve(L"shell:temp");
    assert(r.kind == Kind::Folder && EqPath(r.path, tempDir));
    r = Resolve(L"shell:MyComputerFolder");
    assert(r.kind == Kind::ThisPC && r.path == L"::PC");
    r = Resolve(L"shell:NetworkPlacesFolder");
    assert(r.kind == Kind::Folder && r.path == L"\\\\");
    r = Resolve(L"shell:RecycleBinFolder");
    assert(r.kind == Kind::ShellVirtual);
    r = Resolve(L"::{20D04FE0-3AEA-1069-A2D8-08002B30309D}");
    assert(r.kind == Kind::ThisPC && r.path == L"::PC");
    r = Resolve(L"::{F02C1A0D-BE21-4350-88B0-7367FC96EF3C}");
    assert(r.kind == Kind::Folder && r.path == L"\\\\");
    // shell:<known>\subpath fallback.
    fs::path appSub = fs::path(appData) / L"Microsoft";
    if (fs::is_directory(appSub)) {
        r = Resolve(L"shell:appdata\\Microsoft");
        assert(r.kind == Kind::Folder && EqPath(r.path, appSub.wstring()));
    }
    puts("shell/clsid ok");

    // Friendly folder names.
    r = Resolve(L"This PC");
    assert(r.kind == Kind::ThisPC && r.path == L"::PC");
    r = Resolve(L"Network");
    assert(r.kind == Kind::Folder && r.path == L"\\\\");
    r = Resolve(L"Desktop");
    assert(r.kind == Kind::Folder && EqPath(r.path, desktop));
    r = Resolve(L"Downloads");
    assert(r.kind == Kind::Folder && EqPath(r.path, KnownPath(FOLDERID_Downloads)));
    r = Resolve(L"Documents");
    assert(r.kind == Kind::Folder && EqPath(r.path, KnownPath(FOLDERID_Documents)));
    r = Resolve(L"AppData");
    assert(r.kind == Kind::Folder && EqPath(r.path, appData));
    r = Resolve(L"Temp");
    assert(r.kind == Kind::Folder && EqPath(r.path, tempDir));
    r = Resolve(L"Windows");
    assert(r.kind == Kind::Folder && EqPath(r.path, windir));
    r = Resolve(L"Windows\\System32");
    assert(r.kind == Kind::Folder && EqPath(r.path, L"C:\\Windows\\System32"));
    puts("friendly ok");

    // Relative paths and root-relative paths.
    r = Resolve(L"sub", root.wstring());
    assert(r.kind == Kind::Folder && EqPath(r.path, (root / L"sub").wstring()));
    r = Resolve(L"..", (root / L"sub").wstring());
    assert(r.kind == Kind::Folder && EqPath(r.path, root.wstring()));
    r = Resolve(L"..\\sibling", (root / L"sub").wstring());
    assert(r.kind == Kind::Folder && EqPath(r.path, (root / L"sibling").wstring()));
    r = Resolve(L"\\Windows", L"C:\\Users");
    assert(r.kind == Kind::Folder && EqPath(r.path, L"C:\\Windows"));
    puts("relative ok");

    // UNC paths (lexical, no network probes).
    r = Resolve(L"\\\\");
    assert(r.kind == Kind::Folder && r.path == L"\\\\");
    r = Resolve(L"\\\\server");
    assert(r.kind == Kind::Folder && r.path == L"\\\\server");
    r = Resolve(L"\\\\server\\share");
    assert(r.kind == Kind::Folder && r.path == L"\\\\server\\share");
    r = Resolve(L"//server/share/dir");
    assert(r.kind == Kind::Folder && r.path == L"\\\\server\\share\\dir");
    puts("unc ok");

    // Regular file, ZIP archive, .lnk folder shortcut, and invalid path.
    r = Resolve((root / L"sub" / L"hello.txt").wstring());
    assert(r.kind == Kind::File && EqPath(r.path, (root / L"sub").wstring()) && _wcsicmp(r.selectName.c_str(), L"hello.txt") == 0);
    r = Resolve(zipPath.wstring());
    assert(r.kind == Kind::Folder && EqPath(r.path, zipPath.wstring()));
    r = Resolve(lnkPath.wstring());
    assert(r.kind == Kind::Folder && EqPath(r.path, (root / L"sub").wstring()));
    r = Resolve(L"C:\\definitely_does_not_exist_fxp_12345");
    assert(r.kind == Kind::Invalid);
    r = Resolve(L"   ");
    assert(r.kind == Kind::Invalid);
    puts("file/zip/lnk/invalid ok");

    SetEnvironmentVariableW(L"FXP_TEST_ROOT", nullptr);
    fs::remove_all(root);
    CoUninitialize();
    puts("address: all passed");
    return 0;
}
