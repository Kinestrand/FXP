#include "../src/main.cpp"
#include <cassert>
#include <filesystem>


int main() {
    namespace fs = std::filesystem;
    using fxp::linked::Pair;
    Pair unc{{10, 20}, {L"\\\\server\\share", L"D:\\"}};
    assert(unc.target(0, L"\\\\SERVER\\share\\資料") == L"D:\\資料");
    assert(unc.target(1, L"D:\\資料\\..") == L"\\\\server\\share");
    assert(unc.target(0, L"\\\\server\\share2").empty());
    assert(unc.target(0, L"::PC").empty());

    const fs::path base = fs::temp_directory_path() / (L"FXP-link-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    assert(fs::create_directory(base));
    const auto left = base / L"left", right = base / L"right";
    for (const auto& root : {left, right}) fs::create_directories(root / L"Photos" / L"2026");
    fs::create_directory(left / L"Only here");
    NewTab(0, left.wstring()); NewTab(1, right.wstring());
    assert(CanLinkBrowsing()); ToggleLinkedBrowsing();
    Go(0, (left / L"Photos").wstring());
    assert(T(1).path == right / L"Photos");
    Go(1, (right / L"Photos" / L"2026").wstring());
    assert(T(0).path == left / L"Photos" / L"2026");
    Back(0); assert(T(1).path == right / L"Photos");
    Fwd(1); assert(T(0).path == left / L"Photos" / L"2026");
    Go(0, Parent(T(0).path)); assert(T(1).path == right / L"Photos");
    BrowseRequest missing{g_linkRequest[0], 0, T(0).id, BrowseMove::Open,
        (left / L"Only here").wstring(), (right / L"Only here").wstring(), false, T(0).cancel, T(1).cancel};
    CheckBrowseRequest(missing);
    for (int pane : {0, 1}) {
        StartSearch(pane, L"missing.txt");
        assert(FinishBrowse(missing).empty());
        assert(T(pane).sq == L"missing.txt");
        assert(T(0).path == left / L"Photos" && T(1).path == right / L"Photos");
        Load(T(pane));
        missing.sourceToken = T(0).cancel; missing.companionToken = T(1).cancel;
    }
    assert(FinishBrowse(missing) == (right / L"Only here").wstring());
    assert(T(0).path == left / L"Only here" && T(1).path == right / L"Photos");
    NewTab(1, base.wstring()); assert(!LinkedBrowsingEnabled());
    Go(0, left.wstring()); assert(T(1).path == base);
    P[1].cur = 0; assert(LinkedBrowsingEnabled());
    Go(0, base.wstring()); assert(!LinkedBrowsingEnabled());
    assert(T(1).path == right / L"Photos");
    ToggleLinkedBrowsing(); ToggleLinkedBrowsing();
    Go(1, right.wstring()); assert(T(0).path == base && !LinkedBrowsingEnabled());
    ToggleLinkedBrowsing(); UnlinkClosedTab(0, T(0).id);
    assert(!LinkedBrowsingEnabled());
    Tab& tab = T(0); tab.path.clear(); tab.collection = true; tab.back.clear();
    Go(0, left.wstring()); assert(!tab.collection && tab.back.empty());
    fs::remove_all(base);
}
