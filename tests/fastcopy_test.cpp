// Offline checks for the parallel copy / move engine (src/fastcopy.h).
#include "../src/fastcopy.h"
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
namespace fs = std::filesystem;
using namespace fxp::fastcopy;

static void Put(const fs::path& p, const std::string& s) { fs::create_directories(p.parent_path()); std::ofstream(p, std::ios::binary) << s; }
static std::string Get(const fs::path& p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
static Outcome Run(bool move, std::vector<fs::path> src, const fs::path& dst, Resolve r = Resolve::KeepBoth, size_t* asked = nullptr) {
    std::vector<std::wstring> s;
    for (auto& p : src) s.push_back(p.wstring());
    Progress pr;
    auto out = Transfer(move, s, dst.wstring(), pr, [&](size_t n, const std::wstring&) { if (asked) *asked = n; return r; });
    assert(pr.done >= pr.total);
    return out;
}

int main() {
    fs::path root = fs::temp_directory_path() / L"fxp-fastcopy-test";
    fs::remove_all(root);
    fs::path a = root / L"a", b = root / L"b";
    Put(a / L"one.txt", "1");
    Put(a / L"tree" / L"x.txt", "x");
    Put(a / L"tree" / L"deep" / L"y.txt", "y");
    Put(a / L"empty.bin", "");
    std::string big(9 << 20, 'z');  // above the "big file first" threshold
    Put(a / L"big.bin", big);
    fs::create_directories(b);

    // copy files and a whole tree
    auto o = Run(false, {a / L"one.txt", a / L"tree", a / L"empty.bin", a / L"big.bin"}, b);
    assert(o.whole.empty() && o.failed.empty() && o.files == 5);
    assert(Get(b / L"tree" / L"deep" / L"y.txt") == "y" && Get(b / L"big.bin") == big && fs::file_size(b / L"empty.bin") == 0);
    assert(fs::exists(a / L"one.txt"));
    puts("copy ok");

    // files of 256 MB and up are copied without the file cache; the bytes must still all arrive
    {
        std::string huge(detail::UNBUFFERED_MIN + 4097, '\0');  // an odd size: the last block is partial
        for (size_t i = 0; i < huge.size(); i += 4093) huge[i] = char(i / 4093);
        Put(a / L"huge.bin", huge);
        o = Run(false, {a / L"huge.bin"}, b);
        assert(o.failed.empty() && o.files == 1 && Get(b / L"huge.bin") == huge);
        fs::remove(a / L"huge.bin");
        fs::remove(b / L"huge.bin");
    }
    puts("uncached big-file copy ok");

    // a copy into its own folder makes "name (2)"
    o = Run(false, {a / L"one.txt"}, a);
    assert(Get(a / L"one (2).txt") == "1");
    fs::remove(a / L"one (2).txt");
    puts("same-folder copy ok");

    // clashes are asked once, for all of them
    Put(a / L"one.txt", "new");
    Put(a / L"tree" / L"x.txt", "new");
    size_t asked = 0;
    o = Run(false, {a / L"one.txt", a / L"tree"}, b, Resolve::Skip, &asked);
    assert(asked == 3 &&Get(b / L"one.txt") == "1" && Get(b / L"tree" / L"x.txt") == "x");
    o = Run(false, {a / L"one.txt", a / L"tree"}, b, Resolve::KeepBoth);
    assert(Get(b / L"one (2).txt") == "new" && Get(b / L"tree" / L"x (2).txt") == "new" && Get(b / L"one.txt") == "1");
    o = Run(false, {a / L"one.txt"}, b, Resolve::Replace);
    assert(Get(b / L"one.txt") == "new");
    for (auto& e : fs::directory_iterator(b)) assert(e.path().extension() != L".fxpart");
    puts("conflicts ok");

    // cancel at the question changes nothing
    o = Run(false, {a / L"one.txt"}, b, Resolve::Cancel);
    assert(o.cancelled);
    puts("cancel ok");

    // a folder into itself goes to the shell
    o = Run(false, {a}, a / L"tree");
    assert(o.whole.size() == 1 && o.files == 0);
    puts("into-itself ok");

    // move on one volume: renames, merged folders removed once empty
    fs::path c = root / L"c";
    Put(c / L"tree" / L"z.txt", "z");
    o = Run(true, {a / L"tree"}, c);
    assert(o.failed.empty() && !fs::exists(a / L"tree"));
    assert(Get(c / L"tree" / L"x.txt") == "new" && Get(c / L"tree" / L"deep" / L"y.txt") == "y" && Get(c / L"tree" / L"z.txt") == "z");
    puts("same-volume move ok");

    // move onto another volume (the build folder, when it is on another drive than TEMP)
    fs::path other = fs::absolute(L"build") / L"fastcopy-xvol";
    fs::remove_all(other);
    fs::create_directories(other);
    if (root.root_name() != other.root_name()) {
        o = Run(true, {c / L"tree", a / L"big.bin"}, other);
        assert(o.failed.empty() && !fs::exists(c / L"tree") && !fs::exists(a / L"big.bin"));
        assert(Get(other / L"tree" / L"deep" / L"y.txt") == "y" && Get(other / L"big.bin") == big);
        puts("cross-volume move ok");
    } else puts("cross-volume move skipped (same drive)");
    fs::remove_all(other);

    fs::remove_all(root);
    puts("fastcopy: all passed");
    return 0;
}
