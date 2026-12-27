// Checks fxp::zip: splitting paths at an archive, listing its folders (including folders the archive only implies
// and a non-ASCII name), telling folders from files, extracting a file and a folder, and refusing a broken archive.
// The archive is made by Windows' own tar.exe.
#include "../src/zipview.h"
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using namespace fxp::zip;

static void Put(const fs::path& p, const std::string& s) { fs::create_directories(p.parent_path()); std::ofstream(p, std::ios::binary) << s; }
static std::string Get(const fs::path& p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
static const Item* Find(const std::vector<Item>& v, const wchar_t* n) {
    for (auto& i : v) if (!_wcsicmp(i.name.c_str(), n)) return &i;
    return nullptr;
}

int main() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    fs::path root = fs::temp_directory_path() / L"fxp-zip-test";
    fs::remove_all(root);
    fs::path src = root / L"src";
    Put(src / L"a.txt", "hello");
    Put(src / L"docs" / L"b.txt", std::string(1000, 'b'));
    Put(src / L"docs" / L"deep" / L"c.txt", "c");
    Put(src / L"docs" / L"ünïcode.txt", "u");  // inside docs: no non-ASCII name on the command line
    const fs::path zip = root / L"test.zip";
    wchar_t sys[MAX_PATH]; GetSystemDirectoryW(sys, MAX_PATH);  // Windows' tar, not another one on PATH
    std::wstring cmd = L"\"\"" + std::wstring(sys) + L"\\tar.exe\" -a -cf \"" + zip.wstring() + L"\" -C \"" + src.wstring() + L"\" a.txt docs\"";
    assert(_wsystem(cmd.c_str()) == 0 && fs::exists(zip));
    const std::wstring z = zip.wstring();

    std::wstring a, in;
    assert(Split(z, a, in) && a == z && in.empty());
    assert(Split(z + L"\\docs\\deep", a, in) && a == z && in == L"docs/deep");
    assert(!Split(src.wstring(), a, in));
    assert(IsZipFile(z) && !IsZipFile(src.wstring()));
    puts("split ok");

    bool ok = false;
    auto top = List(z, L"", ok);
    assert(ok && top.size() == 2);
    assert(Find(top, L"a.txt") && Find(top, L"a.txt")->size == 5 && !Find(top, L"a.txt")->dir);
    assert(Find(top, L"docs") && Find(top, L"docs")->dir);
    auto docs = List(z, L"docs", ok);
    assert(ok && docs.size() == 3 && Find(docs, L"b.txt")->size == 1000 && Find(docs, L"deep")->dir && Find(docs, L"ünïcode.txt"));
    FILETIME zero{};
    assert(CompareFileTime(&Find(docs, L"b.txt")->mt, &zero) > 0);
    puts("list ok");

    assert(IsFolder(z) && IsFolder(z + L"\\docs") && IsFolder(z + L"\\DOCS\\deep"));
    assert(!IsFolder(z + L"\\a.txt") && !IsFolder(z + L"\\nope") && !IsFolder(src.wstring()));
    assert(IsWithin(z + L"\\a.txt") && IsWithin(z) && !IsWithin(src.wstring()));
    puts("folders ok");

    fs::path out = root / L"out";
    fs::create_directories(out);
    assert(Extract({z + L"\\a.txt", z + L"\\docs"}, out.wstring(), nullptr));
    assert(Get(out / L"a.txt") == "hello" && Get(out / L"docs" / L"deep" / L"c.txt") == "c");
    assert(Get(out / L"docs" / L"b.txt") == std::string(1000, 'b'));
    puts("extract ok");

    Put(root / L"broken.zip", "this is not a zip file at all, just text");
    auto none = List((root / L"broken.zip").wstring(), L"", ok);
    assert(!ok && none.empty());
    puts("broken archive ok");

    fs::remove_all(root);
    CoUninitialize();
    puts("zipview: all passed");
    return 0;
}
