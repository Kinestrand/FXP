#include "../src/main.cpp"
#include <cassert>

static void CALLBACK ChooseJpg(HWND, UINT, UINT_PTR timer, DWORD) {
    KillTimer(nullptr, timer);
    HWND dialog = GetActiveWindow();
    HWND list = GetDlgItem(dialog, TYPE_LIST);
    assert(list && ListView_GetItemCount(list) < 10);
    int jpg = -1;
    for (int i = 0; i < ListView_GetItemCount(list); ++i) {
        wchar_t text[128]{};
        ListView_GetItemText(list, i, 0, text, 128);
        if (wstring(text) == L".jpg  (300)") jpg = i;
    }
    assert(jpg >= 0);
    ListView_SetCheckState(list, jpg, TRUE);
    SendDlgItemMessageW(dialog, TYPE_ALL, BM_CLICK, 0, 0);
    assert(ListView_GetItemCount(list) > 250);
    for (int i = 0; i < 8; ++i)
        SendMessageW(list, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0);
    assert(ListView_GetTopIndex(list) > 0);
    assert(ListView_EnsureVisible(list, ListView_GetItemCount(list) - 1, FALSE));
    SendDlgItemMessageW(dialog, TYPE_INVERT, BM_CLICK, 0, 0);
    SendDlgItemMessageW(dialog, IDOK, BM_CLICK, 0, 0);
}

int main() {
    P[0].tabs.emplace_back();
    Tab& tab = T(0);
    auto add = [&](wstring name, bool directory = false) {
        Entry entry;
        entry.name = std::move(name);
        entry.dir = directory;
        entry.type = L"Shell description";
        tab.e.push_back(std::move(entry));
    };
    for (int i = 0; i < 300; ++i) add(L"photos\\" + std::to_wstring(i) + L".JPG");
    for (int i = 0; i < 250; ++i) add(L"sample.ext" + std::to_wstring(i));
    add(L"photo.png"); add(L"report.pdf"); add(L"nested.dir\\README"); add(L"archive.jpg", true);
    tab.types = {L".jpg"};
    Resort(tab, L"");
    assert(tab.vis.size() == 300);
    tab.types = {L"Images", L"Documents"};
    Resort(tab, L"");
    assert(tab.vis.size() == 302);
    tab.types = {L""};
    Resort(tab, L"");
    assert(tab.vis.size() == 1 && tab.e[tab.vis.front()].name == L"nested.dir\\README");
    ClearFilters(0);
    assert(SetTimer(nullptr, 0, 100, ChooseJpg));
    TypeFilterMenu(0);
    assert(tab.invertTypes && tab.types == std::set<wstring>{L".jpg"});
    assert(tab.vis.size() == 254);
    tab.filter = L"photo";
    Resort(tab, L"");
    assert(tab.vis.size() == 1 && tab.e[tab.vis.front()].name == L"photo.png");
    ClearFilters(0);
    assert(!tab.invertTypes && tab.vis.size() == 554);

    tab.msel = {L"photo.png", L"report.pdf"};
    SetFilter(0, L"sample");
    assert(!tab.vis.empty() && tab.msel.empty() && tab.nosel);
    assert(SelectedActionRow(tab) == -1);
    assert(OnKey(VK_F2) && P[0].mode == 0);
    ClearFilters(0);
    assert(SelectedActionRow(tab) == -1);

    tab.path = L"C:\\fixture";
    tab.nosel = false;
    tab.msel = {L"photo.png", L"report.pdf"};
    SetFilter(0, L"photo");
    assert(tab.msel == std::set<wstring>{L"photo.png"});
    tab.sel = int(tab.vis.size()) - 1;
    assert(!IsSel(tab, tab.sel));
    int selected = SelectedActionRow(tab);
    assert(selected >= 0 && tab.e[tab.vis[selected]].name == L"photo.png");
    assert(OnKey(VK_F2) && P[0].mode == 4 && P[0].edit == L"photo.png");
}
