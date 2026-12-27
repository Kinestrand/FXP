// Offline checks: New folder (Ctrl+Shift+N) selects the new folder and opens the inline rename box.
#include "../src/main.cpp"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <filesystem>

namespace fs = std::filesystem;

static wstring SelectedName(int pi) {
    Tab& t = T(pi);
    return t.sel < (int)t.vis.size() ? t.e[t.vis[t.sel]].name : L"<none>";
}
static void Fresh(int pi) { P[pi].mode = 0; P[pi].edit.clear(); P[pi].sel = false; P[pi].selEnd = wstring::npos; }

int main() {
    const fs::path base = fs::temp_directory_path() / (L"FXP-newfolder-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    assert(fs::create_directory(base));
    for (auto n : {L"alpha.txt", L"Beta", L"zeta.doc", L"New folder notes"}) {
        if (wcschr(n, L'.')) { std::ofstream(base / n) << "x"; } else fs::create_directory(base / n);
    }
    NewTab(0, base.wstring()); NewTab(1, base.wstring());
    g_act = 0;

    // 1. plain folder: new folder selected, rename box open, whole default name selected
    Fresh(0);
    T(0).nosel = true;  // as after a blank click
    NewFolder(0);
    assert(fs::is_directory(base / L"New folder"));
    assert(SelectedName(0) == L"New folder");
    assert(IsSel(T(0), T(0).sel) && T(0).msel.empty());
    assert(T(0).revealSelection);
    assert(P[0].mode == 4 && P[0].edit == L"New folder");
    assert(P[0].sel && P[0].selEnd == wstring::npos);
    assert(T(0).renameNew.empty());  // consumed once the rename box opened
    // typing replaces the selected default name
    OnChar(L'R');
    assert(P[0].edit == L"R");
    // Esc leaves the box and keeps the default name on disk
    assert(OnKey(VK_ESCAPE));
    assert(P[0].mode == 0 && fs::is_directory(base / L"New folder"));
    puts("plain ok");

    // 2. second new folder gets "New folder (2)"
    Fresh(0);
    NewFolder(0);
    assert(fs::is_directory(base / L"New folder (2)"));
    assert(SelectedName(0) == L"New folder (2)" && P[0].mode == 4 && P[0].edit == L"New folder (2)");
    Fresh(0);
    puts("numbering ok");

    // 3. sorted descending by name: still selected
    T(0).sortCol = 0; T(0).asc = false; Resort(T(0), L"");
    NewFolder(0);
    assert(fs::is_directory(base / L"New folder (3)"));
    assert(SelectedName(0) == L"New folder (3)" && P[0].mode == 4);
    T(0).asc = true; Resort(T(0), L"");
    Fresh(0);
    puts("sorted ok");

    // 4. a name filter that hides "New folder" is dropped so the new folder shows and is renamed
    T(0).filter = L"zeta"; Resort(T(0), L"");
    assert(VisibleRowNamed(T(0), L"New folder (4)") < 0);
    NewFolder(0);
    assert(T(0).filter.empty());
    assert(SelectedName(0) == L"New folder (4)" && P[0].mode == 4);
    Fresh(0);
    puts("filtered ok");

    // 5. right panel, while the left panel is active
    g_act = 0;
    NewFolder(1);
    assert(SelectedName(1) == L"New folder (5)" && P[1].mode == 4 && P[1].edit == L"New folder (5)");
    assert(P[0].mode == 0);
    Fresh(1);
    puts("right panel ok");

    // 6. a second tab in the left panel
    NewTab(0, base.wstring());
    assert(P[0].tabs.size() == 2 && P[0].cur == 1);
    NewFolder(0);
    assert(SelectedName(0) == L"New folder (6)" && P[0].mode == 4);
    Fresh(0);
    puts("second tab ok");

    // 7. listing that arrives in the background (network / cloud folders): rename starts when the listing lands
    {
        Tab& t = T(0);
        wstring nm = L"New folder (7)";
        fs::create_directory(base / nm);
        t.renameNew = nm; t.loading = true;
        ApplyPendingNewFolderRename(0);
        assert(P[0].mode == 0 && t.renameNew == nm);  // still waiting
        bool ok; t.e = Enumerate(t.path, true, ok); t.loading = false; Resort(t, nm);
        ApplyPendingNewFolderRename(0);
        assert(SelectedName(0) == nm && P[0].mode == 4 && t.renameNew.empty());
        Fresh(0);
    }
    puts("background listing ok");

    // 8. F2 still opens the same editor on the selected item
    SelectOnly(T(0), 0);
    assert(OnKey(VK_F2));
    assert(P[0].mode == 4 && P[0].edit == SelectedName(0) && P[0].sel);
    Fresh(0);
    puts("F2 ok");

    // 9. switch folders before a slow (network) listing returns, and the destination has a folder of the same name:
    //    the pending rename must be dropped, not fire in the destination
    {
        const fs::path other = base.parent_path() / (base.filename().wstring() + L"-other");
        const wstring nm = L"New folder (9)";
        assert(fs::create_directory(other));
        fs::create_directory(other / nm);
        fs::create_directory(base / nm);
        Tab& t = T(0);
        // the state NewFolder leaves on a slow folder: listing in flight, rename pending
        t.cancel = std::make_shared<std::atomic<bool>>(false);
        t.loading = true; t.renameNew = nm;
        auto staleTok = t.cancel; wstring stalePath = t.path; int tabId = t.id;
        Go(0, other.wstring());  // the user opens another folder first
        assert(t.path != stalePath && t.renameNew.empty() && P[0].mode == 0);
        // the old folder's listing lands late: stale, ignored
        bool ok; auto* late = new EnumMsg{tabId, stalePath, Enumerate(stalePath, true, ok), ok, staleTok};
        ApplyEnum(late);
        assert(P[0].mode == 0 && t.renameNew.empty() && t.path != stalePath);
        // and when the destination itself lists in the background, the same-named folder there is left alone
        t.cancel = std::make_shared<std::atomic<bool>>(false); t.loading = true; t.e.clear(); t.vis.clear();
        ApplyEnum(new EnumMsg{tabId, t.path, Enumerate(t.path, true, ok), ok, t.cancel});
        assert(!t.loading && VisibleRowNamed(t, nm) >= 0);
        assert(P[0].mode == 0 && t.renameNew.empty());
        Go(0, base.wstring());
        Fresh(0);
        fs::remove_all(other);
    }
    puts("folder switched before listing ok");

    // 10. any newer Load of the same folder (refresh, sort, F5) also cancels a pending rename
    {
        Tab& t = T(0);
        t.renameNew = L"New folder (9)"; t.loading = true;
        Load(t, L"");
        assert(t.renameNew.empty());
        ApplyPendingNewFolderRename(0);
        assert(P[0].mode == 0);
    }
    puts("superseded load ok");

    // 11. an inline editor that is already open is never replaced by a delayed rename
    {
        Tab& t = T(0);
        SelectOnly(t, 0);
        wstring first = SelectedName(0);
        P[0].mode = 4; P[0].edit = L"half typed"; P[0].car = 4; P[0].sel = false;
        t.renameNew = L"New folder (9)";
        ApplyPendingNewFolderRename(0);
        assert(P[0].mode == 4 && P[0].edit == L"half typed" && P[0].car == 4 && !P[0].sel);
        assert(SelectedName(0) == first && t.renameNew.empty());
        P[0].mode = 1; P[0].edit = t.path;  // the address bar counts too
        t.renameNew = L"New folder (9)";
        ApplyPendingNewFolderRename(0);
        assert(P[0].mode == 1 && P[0].edit == t.path && t.renameNew.empty());
        Fresh(0);
        // with the editor closed again, a delayed rename starts as usual
        t.renameNew = L"New folder (9)";
        ApplyPendingNewFolderRename(0);
        assert(P[0].mode == 4 && P[0].edit == L"New folder (9)");
        Fresh(0);
    }
    puts("editor already active ok");

    // 12. opening the rename box starts a new type-ahead name (New folder and F2 alike)
    {
        auto typed = [] { g_typeAhead.prefix = L"ne"; g_typeAhead.lastTick = GetTickCount64(); assert(g_typeAhead.Active(GetTickCount64())); };
        typed();
        NewFolder(0);
        assert(P[0].mode == 4 && g_typeAhead.prefix.empty() && !g_typeAhead.Active(GetTickCount64()));
        Fresh(0);
        typed();
        SelectOnly(T(0), 0);
        StartInlineRename(0, 0);
        assert(g_typeAhead.prefix.empty());
        Fresh(0);
    }
    puts("type-ahead reset ok");

    fs::remove_all(base);
    puts("ALL NEW FOLDER RENAME TESTS PASSED");
    return 0;
}