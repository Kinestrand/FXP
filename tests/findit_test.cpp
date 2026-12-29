#include "../src/findit.h"
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace fxp::findit;
namespace fs = std::filesystem;

static void TestJsonAndHelpers() {
    assert(WideToUtf8(L"C:\\FindIt\\src") == "C:\\FindIt\\src");
    assert(Utf8ToWide("hello world") == L"hello world");
    assert(JsonEscape("a\\b\"c\nd") == "a\\\\b\\\"c\\nd");

    assert(ParentFolderOf(L"C:\\FindIt\\src\\main.rs") == L"C:\\FindIt\\src");
    assert(ParentFolderOf(L"C:\\file.txt") == L"C:\\");
    assert(IsLocalFixedPath(L"C:\\Windows"));
    assert(!IsLocalFixedPath(L"\\\\server\\share"));
    assert(!IsLocalFixedPath(L""));

    assert(FormatSize(0, false) == L"0 B");
    assert(FormatSize(1024, false) == L"1.0 KB");
    assert(FormatSize(0, true) == L"<DIR>");
    assert(FormatCount(1234567) == L"1,234,567");
    assert(FormatTimestamp(0) == L"-");

    std::string req = BuildQueryRequest(7, L"*.rs", L"C:\\FindIt", 50, L"name", L"asc", false);
    assert(req.find("\"id\":7") != std::string::npos);
    assert(req.find("\"cmd\":\"query\"") != std::string::npos);
    assert(req.find("\"query\":\"*.rs\"") != std::string::npos);
    assert(req.find("\"scope\":\"C:\\\\FindIt\"") != std::string::npos);
    assert(req.find("\"include_dirs\":false") != std::string::npos);

    ParsedEvent ev;
    std::string resLine =
        "{\"id\":7,\"type\":\"results\",\"total\":2,\"truncated\":false,\"duration_ms\":3,"
        "\"hits\":[{\"path\":\"C:\\\\Proj\\\\src\\\\main.rs\",\"name\":\"main.rs\","
        "\"size\":2048,\"modified\":1700000000,\"created\":1700000000,\"is_dir\":false,\"score\":850.50}]}";
    assert(ParseEventLine(resLine, ev));
    assert(ev.type == "results");
    assert(ev.hasId && ev.id == 7);
    assert(ev.total == 2);
    assert(ev.hits.size() == 1);
    assert(ev.hits[0].path == L"C:\\Proj\\src\\main.rs");
    assert(ev.hits[0].folder == L"C:\\Proj\\src");
    assert(ev.hits[0].name == L"main.rs");
    assert(ev.hits[0].size == 2048);
    assert(!ev.hits[0].isDir);

    ParsedEvent readyEv;
    assert(ParseEventLine("{\"type\":\"ready\",\"method\":\"cache\",\"files\":100,\"dirs\":12,\"errors\":0,\"excluded_dirs\":3,\"cancelled\":false,\"duration_ms\":5}", readyEv));
    assert(readyEv.type == "ready");
    assert(readyEv.method == "cache");
    assert(readyEv.files == 100);
    assert(readyEv.excludedDirs == 3);
}

static void TestSidecarIntegration() {
    std::wstring exe = FindExePath();
    assert(!exe.empty() && "bin\\findit.exe must exist before running findit_test");

    fs::path tmp = fs::temp_directory_path() / ("fxp_findit_test_" + std::to_string(GetCurrentProcessId()));
    fs::remove_all(tmp);
    fs::create_directories(tmp / "src");
    fs::create_directories(tmp / "docs");

    { std::ofstream f(tmp / "src" / "alpha.rs"); f << "fn alpha() {}"; }
    { std::ofstream f(tmp / "src" / "beta.rs"); f << std::string(4096, 'x'); }
    { std::ofstream f(tmp / "docs" / "notes.md"); f << "# notes"; }
    { std::ofstream f(tmp / "docs" / "readme.txt"); f << "hello"; }

    FindItClient client;
    assert(client.Start(nullptr, 0, exe, L"--no-auto-index --no-cache"));
    assert(client.IsRunning());

    client.RequestIndex({ tmp.wstring() });
    assert(client.WaitUntilReady(10000));

    auto st = client.GetStatus();
    assert(st.state == L"ready");
    assert(st.files == 4);

    std::atomic<bool> cancel{ false };
    FindItResults res;

    // 1. Wildcard query sorted by name ascending
    assert(client.QuerySync(L"*.rs", L"", 50, res, cancel, 5000, L"name", L"asc", true));
    assert(res.total == 2);
    assert(res.hits.size() == 2);
    assert(res.hits[0].name == L"alpha.rs");
    assert(res.hits[1].name == L"beta.rs");

    // 2. ext: filter
    assert(client.QuerySync(L"ext:md,txt", L"", 50, res, cancel, 5000, L"name", L"asc", false));
    assert(res.total == 2);
    assert(res.hits[0].name == L"notes.md");
    assert(res.hits[1].name == L"readme.txt");

    // 3. size: filter
    assert(client.QuerySync(L"size:>1kb", L"", 50, res, cancel, 5000, L"size", L"desc", false));
    assert(res.total == 1);
    assert(res.hits[0].name == L"beta.rs");
    assert(res.hits[0].size == 4096);

    client.Stop();
    assert(!client.IsRunning());
    fs::remove_all(tmp);
}

static void TestDuplicateProtocolParsing() {
    DupeProgress p;
    std::string prog = "{\"id\":4,\"event\":\"dupes_progress\",\"stage\":\"full\",\"stage_done\":3,\"stage_total\":10,"
        "\"files_hashed\":5,\"bytes_hashed\":123456,\"cloud_skipped\":2,\"hardlinks_skipped\":7,\"groups\":0,\"wasted_bytes\":0}";
    assert(ParseDupeProgressLine(prog, p));
    assert(p.requestId == 4);
    assert(p.stage == L"full");
    assert(p.stageDone == 3 && p.stageTotal == 10);
    assert(p.bytesHashed == 123456);
    assert(p.cloudSkipped == 2 && p.hardlinksSkipped == 7);

    DupeResults r;
    std::string res =
        "{\"id\":4,\"type\":\"duplicates\",\"ok\":true,\"cancelled\":false,\"groups\":["
        "{\"size\":1000,\"count\":3,\"wasted\":2000,\"hash\":\"abcd\",\"files\":["
        "{\"path\":\"C:\\\\a\\\\one.bin\",\"name\":\"one.bin\",\"modified\":100,\"volume\":42,\"file_id\":\"1a\",\"links\":1},"
        "{\"path\":\"C:\\\\bb\\\\two.bin\",\"name\":\"two.bin\",\"modified\":300,\"volume\":42,\"file_id\":\"1b\",\"links\":1},"
        "{\"path\":\"D:\\\\three.bin\",\"name\":\"three.bin\",\"modified\":200,\"volume\":43,\"file_id\":\"1c\",\"links\":2}]},"
        "{\"size\":50,\"count\":2,\"wasted\":50,\"hash\":\"ef01\",\"files\":["
        "{\"path\":\"C:\\\\x.txt\",\"name\":\"x.txt\",\"modified\":5,\"volume\":42,\"file_id\":\"2a\",\"links\":1},"
        "{\"path\":\"C:\\\\deep\\\\dir\\\\x.txt\",\"name\":\"x.txt\",\"modified\":9,\"volume\":42,\"file_id\":\"2b\",\"links\":1}]}"
        "],\"stats\":{\"files_in_scope\":99,\"size_candidates\":10,\"cloud_skipped\":2,\"hardlinks_skipped\":7,"
        "\"partial_candidates\":5,\"full_candidates\":5,\"partial_cache_hits\":1,\"full_cache_hits\":1,"
        "\"bytes_hashed\":10,\"errors\":0,\"groups\":2,\"duplicate_files\":5,\"wasted_bytes\":2050,\"duration_ms\":12,\"drives\":[]}}";
    assert(ParseDupeResultsLine(res, r));
    assert(r.requestId == 4 && r.ok && !r.cancelled);
    assert(r.groups.size() == 2);
    assert(r.groups[0].size == 1000 && r.groups[0].wasted == 2000);
    assert(r.groups[0].files.size() == 3);
    assert(r.groups[0].files[1].path == L"C:\\bb\\two.bin");
    assert(r.groups[0].files[1].folder == L"C:\\bb");
    assert(r.groups[0].files[2].links == 2);
    assert(r.groups[0].files[2].modified == 200);
    assert(r.stats.cloudSkipped == 2 && r.stats.hardlinksSkipped == 7);
    assert(r.stats.wastedBytes == 2050 && r.stats.durationMs == 12);

    // Search results and progress lines are not duplicate messages.
    DupeResults notDup;
    assert(!ParseDupeResultsLine("{\"id\":7,\"type\":\"results\",\"total\":0,\"hits\":[]}", notDup));
    DupeProgress notProg;
    assert(!ParseDupeProgressLine("{\"type\":\"progress\",\"files\":1}", notProg));

    DupeActionResult a;
    std::string act = "{\"id\":9,\"type\":\"duplicates_recycle\",\"ok\":false,\"succeeded\":1,\"failed\":1,\"results\":["
        "{\"path\":\"C:\\\\a\\\\one.bin\",\"ok\":true,\"message\":\"recycled\"},"
        "{\"path\":\"C:\\\\bb\\\\two.bin\",\"ok\":false,\"message\":\"recycle failed (code 32, aborted 0)\"}]}";
    assert(ParseDupeActionLine(act, a));
    assert(a.requestId == 9 && a.type == "duplicates_recycle" && !a.ok);
    assert(a.succeeded == 1 && a.failed == 1);
    assert(a.items.size() == 2 && a.items[0].ok && !a.items[1].ok);

    std::string req = BuildDuplicatesRequest(3, L"C:\\Projects\\App", 1);
    assert(req.find("\"cmd\":\"duplicates\"") != std::string::npos);
    assert(req.find("\"scope\":\"C:\\\\Projects\\\\App\"") != std::string::npos);
    assert(BuildDuplicatesCancelRequest(5).find("\"cmd\":\"duplicates_cancel\"") != std::string::npos);
    std::string rec = BuildDuplicatesRecycleRequest(6, { L"C:\\a b\\c.txt" });
    assert(rec.find("\"paths\":[\"C:\\\\a b\\\\c.txt\"]") != std::string::npos);
    std::string hl = BuildDuplicatesHardlinkRequest(7, L"C:\\keep.bin", { L"C:\\dup.bin" });
    assert(hl.find("\"keep\":\"C:\\\\keep.bin\"") != std::string::npos);
}

static void TestDuplicateSelectionLogic() {
    DupeResults r;
    std::string res =
        "{\"id\":1,\"type\":\"duplicates\",\"ok\":true,\"cancelled\":false,\"groups\":["
        "{\"size\":1000,\"count\":3,\"wasted\":2000,\"hash\":\"abcd\",\"files\":["
        "{\"path\":\"C:\\\\a\\\\one.bin\",\"name\":\"one.bin\",\"modified\":100,\"volume\":42,\"file_id\":\"1a\",\"links\":1},"
        "{\"path\":\"C:\\\\bb\\\\two.bin\",\"name\":\"two.bin\",\"modified\":300,\"volume\":42,\"file_id\":\"1b\",\"links\":1},"
        "{\"path\":\"D:\\\\three.bin\",\"name\":\"three.bin\",\"modified\":200,\"volume\":43,\"file_id\":\"1c\",\"links\":1}]},"
        "{\"size\":50,\"count\":2,\"wasted\":50,\"hash\":\"ef01\",\"files\":["
        "{\"path\":\"C:\\\\deep\\\\dir\\\\x.txt\",\"name\":\"x.txt\",\"modified\":9,\"volume\":42,\"file_id\":\"2b\",\"links\":1},"
        "{\"path\":\"C:\\\\x.txt\",\"name\":\"x.txt\",\"modified\":5,\"volume\":42,\"file_id\":\"2a\",\"links\":1}]}"
        "],\"stats\":{}}";
    assert(ParseDupeResultsLine(res, r));

    auto keepsOne = [](const std::vector<DupeGroup>& gs) {
        for (const auto& g : gs) {
            if (DupeCheckedCount(g) >= g.files.size()) return false;
            if (DupeKeptIndex(g) == (size_t)-1) return false;
        }
        return true;
    };

    auto groups = r.groups;
    DupeAutoSelect(groups, DupeKeepMode::Newest);
    assert(keepsOne(groups));
    assert(!groups[0].files[1].checked && groups[0].files[0].checked && groups[0].files[2].checked); // two.bin newest
    assert(!groups[1].files[0].checked && groups[1].files[1].checked);  // deep x.txt newer

    groups = r.groups;
    DupeAutoSelect(groups, DupeKeepMode::Oldest);
    assert(keepsOne(groups));
    assert(!groups[0].files[0].checked && groups[0].files[1].checked);
    assert(!groups[1].files[1].checked && groups[1].files[0].checked);  // C:\x.txt older

    groups = r.groups;
    DupeAutoSelect(groups, DupeKeepMode::ShortestPath);
    assert(keepsOne(groups));
    assert(!groups[0].files[0].checked);  // C:\a\one.bin ties D:\three.bin at 12 chars, tie goes to first
    assert(!groups[1].files[1].checked);  // C:\x.txt shortest

    // Manual toggling can never check every copy in a group.
    groups = r.groups;
    assert(DupeToggleChecked(groups[1], 0));
    assert(!DupeToggleChecked(groups[1], 1));
    assert(!groups[1].files[1].checked);
    assert(DupeToggleChecked(groups[1], 0));  // unchecking is always allowed
    assert(DupeCheckedCount(groups[1]) == 0);

    // Removing recycled/linked copies drops groups that fall below two files.
    groups = r.groups;
    DupeRemovePaths(groups, { L"c:\\BB\\two.bin", L"D:\\three.bin" });
    assert(groups.size() == 1);
    assert(groups[0].size == 50);
    DupeRemovePaths(groups, { L"C:\\x.txt" });
    assert(groups.empty());
}

static void TestDuplicateSidecarIntegration() {
    std::wstring exe = FindExePath();
    assert(!exe.empty());
    fs::path tmp = fs::temp_directory_path() / ("fxp_findit_dup_test_" + std::to_string(GetCurrentProcessId()));
    fs::remove_all(tmp);
    fs::create_directories(tmp / "one");
    fs::create_directories(tmp / "two");
    std::string payload(20000, 'd');
    { std::ofstream f(tmp / "one" / "dup.bin", std::ios::binary); f << payload; }
    { std::ofstream f(tmp / "two" / "dup_copy.bin", std::ios::binary); f << payload; }
    { std::ofstream f(tmp / "unique.bin", std::ios::binary); f << std::string(20000, 'u'); }

    FindItClient client;
    assert(client.Start(nullptr, 0, exe, L"--no-auto-index --no-cache"));
    client.RequestIndex({ tmp.wstring() });
    assert(client.WaitUntilReady(10000));
    uint64_t id = client.RequestDuplicates(tmp.wstring(), 1);
    assert(id != 0);

    DupeResults r;
    for (int i = 0; i < 200; ++i) {
        r = client.GetDupeResults();
        if (r.requestId == id) break;
        Sleep(50);
    }
    assert(r.requestId == id);
    assert(r.ok && !r.cancelled);
    assert(r.groups.size() == 1);
    assert(r.groups[0].files.size() == 2);
    assert(r.groups[0].wasted == 20000);

    // Hard-link the copy to the kept file through the sidecar, then recycle is not needed.
    uint64_t hid = client.RequestDuplicatesHardlink(r.groups[0].files[0].path, { r.groups[0].files[1].path });
    DupeActionResult a;
    for (int i = 0; i < 200; ++i) {
        a = client.GetDupeAction();
        if (a.requestId == hid) break;
        Sleep(50);
    }
    assert(a.requestId == hid);
    assert(a.ok && a.succeeded == 1);
    assert(fs::exists(tmp / "two" / "dup_copy.bin"));

    client.Stop();
    fs::remove_all(tmp);
}


static void TestScopedDuplicatesRequestBuilders() {
    std::string q = BuildDuplicatesForQueryRequest(11, L"*.png ext:png", L"C:\\Projects\\App", L"name", L"asc", 1);
    assert(q.find("\"id\":11") != std::string::npos);
    assert(q.find("\"cmd\":\"duplicates\"") != std::string::npos);
    assert(q.find("\"query\":\"*.png ext:png\"") != std::string::npos);
    assert(q.find("\"scope\":\"C:\\\\Projects\\\\App\"") != std::string::npos);
    assert(q.find("\"sort\":\"name\"") != std::string::npos);
    std::string all = BuildDuplicatesForQueryRequest(12, L"dup", L"", L"", L"", 1);
    assert(all.find("\"scope\"") == std::string::npos);
    assert(all.find("\"query\":\"dup\"") != std::string::npos);
    std::string p = BuildDuplicatesForPathsRequest(13, { L"C:\\a\\one.bin", L"C:\\b\\two.bin" });
    assert(p.find("\"paths\":[\"C:\\\\a\\\\one.bin\",\"C:\\\\b\\\\two.bin\"]") != std::string::npos);
}

static void TestScopedDuplicatesSidecar() {
    std::wstring exe = FindExePath();
    assert(!exe.empty());
    fs::path tmp = fs::temp_directory_path() / ("fxp_findit_scoped_dup_" + std::to_string(GetCurrentProcessId()));
    fs::remove_all(tmp);
    fs::create_directories(tmp / "one");
    fs::create_directories(tmp / "two");
    fs::create_directories(tmp / "three");
    std::string pic(30000, 'p');
    { std::ofstream f(tmp / "one" / "pic_a.dat", std::ios::binary); f << pic; }
    { std::ofstream f(tmp / "two" / "pic_b.dat", std::ios::binary); f << pic; }
    { std::ofstream f(tmp / "three" / "pic_c.dat", std::ios::binary); f << pic; }
    std::string note(12000, 'n');
    { std::ofstream f(tmp / "one" / "note_a.txt", std::ios::binary); f << note; }
    { std::ofstream f(tmp / "two" / "note_b.txt", std::ios::binary); f << note; }

    FindItClient client;
    assert(client.Start(nullptr, 0, exe, L"--no-auto-index --no-cache"));
    client.RequestIndex({ tmp.wstring() });
    assert(client.WaitUntilReady(10000));

    auto waitFor = [&](uint64_t id) {
        DupeResults r;
        for (int i = 0; i < 200; ++i) {
            r = client.GetDupeResults();
            if (r.requestId == id) break;
            Sleep(50);
        }
        assert(r.requestId == id);
        return r;
    };
    auto filesIn = [](const DupeResults& r) {
        size_t n = 0;
        for (const auto& g : r.groups) n += g.files.size();
        return n;
    };

    // Explicit paths: only the two listed copies, even though a third copy exists elsewhere.
    uint64_t id = client.RequestDuplicatesForPaths({ (tmp / "one" / "pic_a.dat").wstring(), (tmp / "two" / "pic_b.dat").wstring() });
    assert(id != 0);
    DupeResults r = waitFor(id);
    assert(r.ok && !r.cancelled);
    assert(r.groups.size() == 1);
    assert(filesIn(r) == 2);

    // Query scope: the sidecar re-runs the query with no cap and compares only the matched files.
    id = client.RequestDuplicatesForQuery(L"*.dat", tmp.wstring(), L"name", L"asc");
    r = waitFor(id);
    assert(r.ok && !r.cancelled);
    assert(r.groups.size() == 1);
    assert(filesIn(r) == 3);
    assert(r.stats.filesInScope == 3);

    id = client.RequestDuplicatesForQuery(L"*.txt", tmp.wstring(), L"name", L"asc");
    r = waitFor(id);
    assert(r.groups.size() == 1 && filesIn(r) == 2);

    // One listed copy of a duplicated file is not a duplicate within the result set.
    id = client.RequestDuplicatesForPaths({ (tmp / "three" / "pic_c.dat").wstring(), (tmp / "one" / "note_a.txt").wstring() });
    r = waitFor(id);
    assert(r.groups.empty());

    client.Stop();
    fs::remove_all(tmp);
}

static void TestViewLayoutAndPersistence() {
    using namespace fxp::findit;
    // View ids follow Explorer's Ctrl+Shift+1..8 order; invalid values fall back to Details.
    assert(ClampFindItView(-1) == FIV_DETAILS);
    assert(ClampFindItView(8) == FIV_DETAILS);
    assert(ClampFindItView(0) == FIV_EXTRA_LARGE);
    assert(std::wstring(FindItViewName(FIV_TILES)) == L"Tiles");
    assert(std::wstring(FindItViewName(FIV_CONTENT)) == L"Content");

    // Row-major icon grid: 400 px fits 4 medium cells of 92 px min.
    std::vector<char> flat(10, 0);
    FindItLayout g = FindItLayoutCells(flat, FIV_MEDIUM, 400.f, 400.f);
    assert(g.cols == 4);
    assert(g.cells.size() == 10);
    assert(g.cells[4].x == g.cells[0].x && g.cells[4].y > g.cells[0].y);   // item 4 starts the second row
    assert(g.cells[1].y == g.cells[0].y && g.cells[1].x > g.cells[0].x);
    assert(FindItMoveSelection(g, 1, 3) == 5);   // down
    assert(FindItMoveSelection(g, 5, 2) == 1);   // up
    assert(FindItMoveSelection(g, 5, 1) == 6);   // right
    assert(FindItMoveSelection(g, 5, 0) == 4);   // left
    assert(FindItMoveSelection(g, 0, 2) == 0);   // nothing above
    assert(FindItMoveSelection(g, 0, 0) == 0);

    // Details and Content: one item per row.
    FindItLayout d = FindItLayoutCells(flat, FIV_DETAILS, 600.f, 400.f);
    assert(d.cells[3].x == 0 && d.cells[3].y == 3 * 26.f && d.cells[3].w == 600.f);
    FindItLayout c = FindItLayoutCells(flat, FIV_CONTENT, 600.f, 400.f);
    assert(c.cells[2].y == 2 * 76.f && c.cells[2].w == 600.f);

    // Duplicate groups: headers are full-width separators and break the grid rows.
    // header, 3 files, header, 2 files. Medium grid with 4 columns.
    std::vector<char> dup = { 1, 0, 0, 0, 1, 0, 0 };
    FindItLayout dg = FindItLayoutCells(dup, FIV_MEDIUM, 400.f, 400.f);
    assert(dg.cells[0].header && dg.cells[0].w == 400.f);
    assert(dg.cells[1].y == dg.cells[3].y);
    assert(dg.cells[4].header && dg.cells[4].y >= dg.cells[1].y + dg.cells[1].h);
    assert(dg.cells[5].y >= dg.cells[4].y + dg.cells[4].h);
    assert(FindItMoveSelection(dg, 2, 3) == 4);   // down from a file lands on the next group header
    assert(FindItMoveSelection(dg, 4, 3) == 5 || FindItMoveSelection(dg, 4, 3) == 6);

    // List view: column-major, items run down each column.
    FindItLayout lv = FindItLayoutCells(flat, FIV_LIST, 640.f, 110.f);   // 22 px rows -> 5 per column
    assert(lv.rowsPerCol == 5);
    assert(lv.cells[1].x == lv.cells[0].x && lv.cells[1].y > lv.cells[0].y);
    assert(lv.cells[5].x > lv.cells[0].x && lv.cells[5].y == lv.cells[0].y);
    assert(FindItMoveSelection(lv, 0, 3) == 1);   // down the column
    assert(FindItMoveSelection(lv, 0, 1) == 5);   // right to the next column

    // Scroll-to-show keeps the selection visible.
    float sc = FindItScrollToShow(g, 9, 0.f, 100.f, false);
    assert(sc > 0.f);
    const FindItCell& last = g.cells[FindItCellOfItem(g, 9)];
    assert(last.y >= sc && last.y + last.h <= sc + 100.f + 0.01f);

    // Persistence round trip in a temp ini.
    fs::path ini = fs::temp_directory_path() / ("fxp_findit_view_" + std::to_string(GetCurrentProcessId()) + ".ini");
    fs::remove(ini);
    assert(LoadFindItView(ini.wstring()) == FIV_DETAILS);   // default
    assert(SaveFindItView(ini.wstring(), FIV_LARGE));
    assert(LoadFindItView(ini.wstring()) == FIV_LARGE);
    assert(SaveFindItView(ini.wstring(), 42));
    assert(LoadFindItView(ini.wstring()) == FIV_DETAILS);   // out-of-range saved value clamps
    fs::remove(ini);
}

int main() {
    TestJsonAndHelpers();
    TestSidecarIntegration();
    TestDuplicateProtocolParsing();
    TestDuplicateSelectionLogic();
    TestDuplicateSidecarIntegration();
    TestScopedDuplicatesRequestBuilders();
    TestScopedDuplicatesSidecar();
    TestViewLayoutAndPersistence();
    std::cout << "findit_test: all tests passed\n";
    return 0;
}
