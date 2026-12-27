#include "../src/main.cpp"
#include "../src/compare.h"
#include <cassert>

static Entry File(const wchar_t* name, DWORD modified = 1, long long size = 1, bool directory = false) {
    Entry entry;
    entry.name = name; entry.mt.dwLowDateTime = modified; entry.size = size; entry.dir = directory;
    return entry;
}

enum Scenario { Inspect, Select, Refresh, CancelEarly };
static Scenario scenario;
static unsigned ticks;
static void CALLBACK InspectDialog(HWND, UINT, UINT_PTR timer, DWORD) {
    using namespace fxpcompare;
    HWND dialog = GetActiveWindow();
    assert(++ticks < 100 && dialog);
    auto* state = (Dialog*)GetWindowLongPtrW(dialog, DWLP_USER);
    if (!state) return;
    if (scenario == CancelEarly) {
        KillTimer(nullptr, timer);
        SendDlgItemMessageW(dialog, IDCANCEL, BM_CLICK, 0, 0);
        return;
    }
    if (!state->displayed) return;
    if (scenario == Refresh && !state->stale) {
        T(0).cancel = std::make_shared<std::atomic<bool>>(false);
        SendMessageW(dialog, WM_TIMER, 1, 0);
        assert(state->stale && !IsWindowEnabled(GetDlgItem(dialog, SELECT_LEFT)));
        assert(ListView_GetItemCount(GetDlgItem(dialog, FILES)) == 0);
    } else if (scenario == Inspect) {
        assert(state->group == LeftOnly && state->hidden[0] == 1);
        assert(ListView_GetItemCount(GetDlgItem(dialog, FILES)) == 2);
    }
    KillTimer(nullptr, timer);
    if (scenario == Select) {
        assert(SetTimer(nullptr, 0, 50, [](HWND, UINT, UINT_PTR id, DWORD) {
            HWND confirm = GetActiveWindow();
            assert(GetDlgItem(confirm, IDYES));
            KillTimer(nullptr, id);
            SendDlgItemMessageW(confirm, IDYES, BM_CLICK, 0, 0);
        }));
    }
    SendDlgItemMessageW(dialog, scenario == Select ? SELECT_LEFT : IDCANCEL, BM_CLICK, 0, 0);
}
static void OpenTestDialog(Scenario test) {
    scenario = test; ticks = 0;
    assert(SetTimer(nullptr, 0, 50, InspectDialog));
    assert(OnKey(VK_F9));
}

int main() {
    using namespace fxpcompare;
    std::atomic<bool> stop = false;
    vector<Entry> left{File(L"Left"), File(L"new", 3), File(L"old", 1), File(L"equal"), File(L"size", 2, 16), File(L"folder", 5, 123, true), File(L"kind", 4, 0, true)};
    vector<Entry> right{File(L"Right"), File(L"new", 2), File(L"old", 3), File(L"EQUAL"), File(L"size", 2, 1), File(L"folder", 9, 999, true), File(L"kind")};
    auto groups = Compare(left, right, CaseMode::Insensitive, CaseMode::Insensitive, stop);
    for (auto kind : {LeftOnly, RightOnly, LeftNewer, RightNewer, Same, SizeDifferent, BothFolders, Conflict}) assert(groups[kind].size() == 1);
    assert(groups[Ambiguous].empty());
    assert(Compare({}, {}, CaseMode::Sensitive, CaseMode::Sensitive, stop)[Same].empty());
    assert(Compare({File(L"abc")}, {File(L"ABC")}, CaseMode::Sensitive, CaseMode::Sensitive, stop)[LeftOnly].size() == 1);
    assert(!Compare({File(L"abc"), File(L"ABC")}, {File(L"ABC")}, CaseMode::Sensitive, CaseMode::Insensitive, stop)[Ambiguous].empty());
    assert(!Compare({File(L"abc")}, {File(L"ABC")}, CaseMode::Unknown, CaseMode::Unknown, stop)[Ambiguous].empty());

    wchar_t temp[MAX_PATH]{}, root[MAX_PATH]{};
    assert(GetTempPathW(MAX_PATH, temp) && GetTempFileNameW(temp, L"fxc", 0, root));
    assert(DeleteFileW(root) && CreateDirectoryW(root, nullptr));
    wstring hidden = Join(root, L"hidden.txt");
    HANDLE file = CreateFileW(hidden.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_HIDDEN, nullptr);
    assert(file != INVALID_HANDLE_VALUE); CloseHandle(file);
    bool ok = false;
    auto visible = Enumerate(root, false, ok);
    assert(ok && Compare(visible, {}, CaseMode::Insensitive, CaseMode::Insensitive, stop)[LeftOnly].empty());
    visible = Enumerate(root, true, ok);
    assert(ok && Compare(visible, {}, CaseMode::Insensitive, CaseMode::Insensitive, stop)[LeftOnly].size() == 1);
    for (int side = 0; side < 2; ++side) {
        Tab& active = P[side].tabs.emplace_back();
        active.path = root; active.id = 100 + side;
    }
    Tab& inactive = P[0].tabs.emplace_back(); inactive.path = root; inactive.id = 200;
    g_cache[root] = {GetTickCount64(), visible};
    SetShowHidden(false);
    assert(g_cache.empty() && inactive.e.empty() && T(0).e.empty() && T(1).e.empty());
    auto stale = inactive.cancel;
    SetShowHidden(true);
    assert(inactive.e.size() == 1 && T(0).e.size() == 1 && T(1).e.size() == 1);
    inactive.loading = true;
    ApplyEnum(new EnumMsg{inactive.id, root, {}, true, stale});
    assert(inactive.loading && inactive.e.size() == 1 && g_cache.empty());
    ApplyEnum(new EnumMsg{inactive.id, root, {}, true, inactive.cancel});
    assert(!inactive.loading && inactive.e.empty());
    for (auto& panel : P) panel.tabs.clear();
    assert(DeleteFileW(hidden.c_str()) && RemoveDirectoryW(root));

    wchar_t current[MAX_PATH]{}; GetCurrentDirectoryW(MAX_PATH, current);
    for (int side = 0; side < 2; ++side) {
        P[side].tabs.emplace_back();
        T(side).id = side + 1; T(side).path = current;
        T(side).cancel = std::make_shared<std::atomic<bool>>(false);
    }
    g_dual = true;
    T(0).e = {File(L"included"), File(L"filtered")};
    T(0).filter = L"included";
    Resort(T(0), L"");
    OpenTestDialog(CancelEarly);
    assert(T(0).filter == L"included" && T(0).msel.empty());
    OpenTestDialog(Inspect);
    assert(T(0).filter == L"included" && T(0).msel.empty());
    OpenTestDialog(Select);
    assert(T(0).filter.empty());
    assert(SelPaths(0).size() == 2 && T(1).msel.empty());
    OpenTestDialog(Refresh);
    T(0).collection = true;
    assert(!CanCompareFolders());
}
