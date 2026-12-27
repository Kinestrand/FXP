#pragma once
#include <array>

namespace fxpcompare {
enum Group { LeftOnly, RightOnly, LeftNewer, RightNewer, SizeDifferent, Conflict, Ambiguous, BothFolders, Same, GroupCount };
static constexpr const wchar_t* labels[] = {L"Left only", L"Right only", L"Left newer", L"Right newer", L"Size different", L"File/folder conflicts", L"Ambiguous names", L"Folders on both sides", L"Same size and date"};
enum class CaseMode { Sensitive, Insensitive, Unknown };
struct Match { wstring name[2]; };
using Groups = std::array<vector<Match>, GroupCount>;

static CaseMode DirectoryCase(const wstring& path) {
    HANDLE handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return CaseMode::Unknown;
    FILE_CASE_SENSITIVE_INFO info{};
    BOOL ok = GetFileInformationByHandleEx(handle, FileCaseSensitiveInfo, &info, sizeof info);
    CloseHandle(handle);
    if (ok) return (info.Flags & FILE_CS_FLAG_CASE_SENSITIVE_DIR) ? CaseMode::Sensitive : CaseMode::Insensitive;
    // Filesystems without the per-directory query may still explicitly report case-insensitive names.
    wchar_t root[MAX_PATH]; DWORD flags = 0;
    if (GetVolumePathNameW(path.c_str(), root, MAX_PATH) && GetVolumeInformationW(root, nullptr, 0, nullptr, nullptr, &flags, nullptr, 0)
        && !(flags & FILE_CASE_SENSITIVE_SEARCH)) return CaseMode::Insensitive;
    return CaseMode::Unknown;
}

static Groups Compare(const vector<Entry>& left, const vector<Entry>& right, CaseMode leftCase, CaseMode rightCase, const std::atomic<bool>& stop) {
    Groups result;
    const bool bothSensitive = leftCase == CaseMode::Sensitive && rightCase == CaseMode::Sensitive;
    auto less = [bothSensitive](const wstring& a, const wstring& b) {
        return CompareStringOrdinal(a.c_str(), (int)a.size(), b.c_str(), (int)b.size(), !bothSensitive) == CSTR_LESS_THAN;
    };
    struct Bucket { vector<const Entry*> sides[2]; };
    std::map<wstring, Bucket, decltype(less)> names(less);
    for (int side = 0; side < 2; ++side) {
        for (const Entry& entry : side ? right : left) {
            if (stop.load()) return {};
            names[entry.name].sides[side].push_back(&entry);
        }
    }
    for (const auto& pair : names) {
        if (stop.load()) return {};
        const auto& sides = pair.second.sides;
        const Entry* a = sides[0].empty() ? nullptr : sides[0].front();
        const Entry* b = sides[1].empty() ? nullptr : sides[1].front();
        bool uncertainCase = leftCase != CaseMode::Insensitive || rightCase != CaseMode::Insensitive;
        if (sides[0].size() > 1 || sides[1].size() > 1 || (a && b && uncertainCase && a->name != b->name)) {
            // Do not invent pairings between files colliding under one side's name rules.
            for (int side = 0; side < 2; ++side) for (const auto* e : sides[side]) {
                Match row; row.name[side] = e->name; result[Ambiguous].push_back(std::move(row));
            }
            continue;
        }
        Group group;
        if (!a) group = RightOnly;
        else if (!b) group = LeftOnly;
        else if (a->dir != b->dir) group = Conflict;
        else if (a->dir) group = BothFolders;
        else {
            LONG order = CompareFileTime(&a->mt, &b->mt);
            if (order > 0) group = LeftNewer;
            else if (order < 0) group = RightNewer;
            else group = a->size != b->size ? SizeDifferent : Same;
        }
        result[group].push_back({a ? a->name : L"", b ? b->name : L""});
    }
    return result;
}

struct Listing {
    int id;
    wstring path;
    std::shared_ptr<std::atomic<bool>> token;
};
struct Job {
    Listing source[2];
    Groups groups;
    bool showHidden = g_showHidden != 0;
    std::atomic<bool> done{false}, stop{false};
};
static bool Ordinary(const Tab& t) {
    if (t.path.empty() || t.path == PC || t.collection || !t.sq.empty() || t.loading || t.err) return false;
    if (t.path.rfind(L"\\\\", 0) == 0) {
        size_t sep = t.path.find(L'\\', 2);
        if (sep == wstring::npos || sep + 1 >= t.path.size()) return false;
    }
    return true;
}
static bool Current(const Job& job) {
    if (!g_dual || job.showHidden != (g_showHidden != 0)) return false;
    for (int side = 0; side < 2; ++side) {
        if (P[side].tabs.empty()) return false;
        const Tab& t = T(side);
        const auto& from = job.source[side];
        if (!Ordinary(t) || from.id != t.id || from.path != t.path || from.token != t.cancel) return false;
    }
    return true;
}

struct Dialog {
    std::shared_ptr<Job> job;
    Group group = LeftOnly;
    bool displayed = false, stale = false;
    std::set<wstring> names[2];
    size_t hidden[2]{};
};
enum { GROUPS = 201, FILES, STATUS, SELECT_LEFT, SELECT_RIGHT };

static void ShowGroup(HWND h, Dialog& d) {
    const auto& rows = d.job->groups[d.group];
    ListView_SetItemCount(GetDlgItem(h, FILES), (int)rows.size());
    InvalidateRect(GetDlgItem(h, FILES), nullptr, TRUE);
    for (int side = 0; side < 2; ++side) {
        auto& names = d.names[side]; names.clear();
        for (const auto& row : rows) if (!row.name[side].empty()) names.insert(row.name[side]);
        const Tab& t = T(side);
        d.hidden[side] = names.size();
        for (int v : t.vis) if (names.count(t.e[v].name)) --d.hidden[side];
        EnableWindow(GetDlgItem(h, SELECT_LEFT + side), !names.empty() && d.group != Ambiguous);
    }
    wstring status = d.group == BothFolders ? L"Folder contents have not been compared." : L"";
    if (d.group == Ambiguous) status = L"These names cannot be paired safely.";
    if (d.hidden[0] || d.hidden[1]) status += L"  Hidden by filters: left " + std::to_wstring(d.hidden[0]) + L", right " + std::to_wstring(d.hidden[1]);
    SetDlgItemTextW(h, STATUS, status.c_str());
}

static void CheckResult(HWND h, Dialog& d) {
    if (!Current(*d.job)) {
        d.stale = true; d.job->stop = true;
        KillTimer(h, 1);
        ListView_SetItemCount(GetDlgItem(h, FILES), 0);
        SendDlgItemMessageW(h, GROUPS, CB_RESETCONTENT, 0, 0);
        for (int id : {GROUPS, SELECT_LEFT, SELECT_RIGHT}) EnableWindow(GetDlgItem(h, id), FALSE);
        SetDlgItemTextW(h, STATUS, L"A folder changed. Close this window and compare again.");
        return;
    }
    if (d.displayed || !d.job->done.load()) return;
    d.displayed = true;
    for (int i = 0; i < GroupCount; ++i) {
        auto count = d.job->groups[i].size();
        if (!count) continue;
        wstring name = wstring(labels[i]) + L"  (" + std::to_wstring(count) + L")";
        LRESULT index = SendDlgItemMessageW(h, GROUPS, CB_ADDSTRING, 0, (LPARAM)name.c_str());
        SendDlgItemMessageW(h, GROUPS, CB_SETITEMDATA, index, i);
        if (!index) d.group = (Group)i;
    }
    if (SendDlgItemMessageW(h, GROUPS, CB_GETCOUNT, 0, 0) == 0) {
        SetDlgItemTextW(h, STATUS, L"Both folders are empty.");
        return;
    }
    EnableWindow(GetDlgItem(h, GROUPS), TRUE);
    SendDlgItemMessageW(h, GROUPS, CB_SETCURSEL, 0, 0);
    ShowGroup(h, d);
}

static bool SelectNames(Tab& tab, const std::set<wstring>& names) {
    int first = -1; size_t count = 0;
    for (int i = 0; i < (int)tab.vis.size(); ++i) if (names.count(tab.e[tab.vis[i]].name)) {
        if (first < 0) first = i;
        ++count;
    }
    if (first < 0 || count != names.size()) return false;
    SelectOnly(tab, first);
    tab.msel = names;
    tab.revealSelection = true;
    return true;
}

static void SelectGroup(HWND h, Dialog& d, int side) {
    if (!Current(*d.job)) { CheckResult(h, d); return; }
    if (!d.displayed || d.group == Ambiguous || d.names[side].empty()) return;
    if (d.hidden[side]) {
        wstring message = std::to_wstring(d.hidden[side]) + L" matching entries are hidden. Clear this pane's filters and select the entire group?";
        if (MessageBoxW(h, message.c_str(), L"Compare folders", MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION) != IDYES) return;
        if (!Current(*d.job)) { CheckResult(h, d); return; }
        ClearFilters(side);
    }
    if (SelectNames(T(side), d.names[side])) {
        g_act = side;
        EndDialog(h, IDOK);
    }
}

static INT_PTR CALLBACK DialogProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    auto* d = reinterpret_cast<Dialog*>(GetWindowLongPtrW(h, DWLP_USER));
    if (msg == WM_INITDIALOG) {
        d = reinterpret_cast<Dialog*>(l);
        SetWindowLongPtrW(h, DWLP_USER, l);
        SetWindowTextW(h, L"Compare folders");
        auto child = [&](const wchar_t* cls, const wstring& text, DWORD style, int id, RECT bounds) {
            MapDialogRect(h, &bounds);
            HWND window = CreateWindowExW(0, cls, text.c_str(), WS_CHILD | WS_VISIBLE | style,
                bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
                h, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
            SendMessageW(window, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), FALSE);
            return window;
        };
        child(L"Static", d->job->showHidden ? L"Current folder level, including hidden items" : L"Current folder level, excluding hidden items", 0, -1, {7, 6, 343, 18});
        for (int side = 0; side < 2; ++side) {
            int y = 22 + 17 * side;
            child(L"Static", side ? L"Right" : L"Left", 0, -1, {7, y + 2, 41, y + 14});
            child(L"Edit", d->job->source[side].path, WS_TABSTOP | WS_BORDER | ES_READONLY | ES_AUTOHSCROLL, -1, {44, y, 343, y + 14});
        }
        child(L"ComboBox", L"Result group", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL | WS_DISABLED, GROUPS, {7, 59, 230, 181});
        HWND list = child(WC_LISTVIEWW, L"Comparison results", WS_TABSTOP | WS_BORDER | LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS,
            FILES, {7, 79, 343, 190});
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        RECT client{}; GetClientRect(list, &client);
        for (int side = 0; side < 2; ++side) {
            wchar_t left[] = L"Left", right[] = L"Right";
            LVCOLUMNW col{}; col.mask = LVCF_TEXT | LVCF_WIDTH;
            col.pszText = side ? right : left;
            col.cx = (client.right - GetSystemMetrics(SM_CXVSCROLL) - 2) / 2;
            ListView_InsertColumn(list, side, &col);
        }
        child(L"Static", L"Comparing folders...", 0, STATUS, {7, 195, 343, 214});
        child(L"Button", L"Select in left pane", WS_TABSTOP | WS_DISABLED, SELECT_LEFT, {7, 218, 109, 235});
        child(L"Button", L"Select in right pane", WS_TABSTOP | WS_DISABLED, SELECT_RIGHT, {115, 218, 219, 235});
        child(L"Button", L"Close", WS_TABSTOP | BS_DEFPUSHBUTTON, IDCANCEL, {286, 218, 343, 235});
        SetTimer(h, 1, 100, nullptr);
        return TRUE;
    }
    if (!d) return FALSE;
    if (msg == WM_TIMER && w == 1) { CheckResult(h, *d); return TRUE; }
    if (msg == WM_NOTIFY && ((NMHDR*)l)->idFrom == FILES && ((NMHDR*)l)->code == LVN_GETDISPINFOW) {
        auto& row = ((NMLVDISPINFOW*)l)->item;
        if ((row.mask & LVIF_TEXT) && d->displayed && !d->stale && row.iSubItem >= 0 && row.iSubItem < 2) {
            const auto& rows = d->job->groups[d->group];
            if (row.iItem >= 0 && (size_t)row.iItem < rows.size()) lstrcpynW(row.pszText, rows[row.iItem].name[row.iSubItem].c_str(), row.cchTextMax);
        }
        return TRUE;
    }
    if (msg == WM_COMMAND) {
        int id = LOWORD(w);
        if (id == GROUPS && HIWORD(w) == CBN_SELCHANGE && !d->stale) {
            if (!Current(*d->job)) { CheckResult(h, *d); return TRUE; }
            LRESULT index = SendDlgItemMessageW(h, GROUPS, CB_GETCURSEL, 0, 0);
            if (index != CB_ERR) {
                d->group = (Group)SendDlgItemMessageW(h, GROUPS, CB_GETITEMDATA, index, 0);
                ShowGroup(h, *d);
            }
            return TRUE;
        }
        if (id == SELECT_LEFT || id == SELECT_RIGHT) { SelectGroup(h, *d, id - SELECT_LEFT); return TRUE; }
        if (id == IDCANCEL) { EndDialog(h, IDCANCEL); return TRUE; }
    }
    if (msg == WM_CLOSE) { EndDialog(h, IDCANCEL); return TRUE; }
    return FALSE;
}
} // namespace fxpcompare

static bool CanCompareFolders() {
    return g_dual && !P[0].tabs.empty() && !P[1].tabs.empty() && fxpcompare::Ordinary(T(0)) && fxpcompare::Ordinary(T(1));
}

static void CompareFolders() {
    using namespace fxpcompare;
    if (!CanCompareFolders()) return;
    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_LISTVIEW_CLASSES};
    if (!InitCommonControlsEx(&controls)) return;
    auto job = std::make_shared<Job>();
    for (int side = 0; side < 2; ++side) job->source[side] = {T(side).id, T(side).path, T(side).cancel};
    std::thread([job, left = T(0).e, right = T(1).e] {
        CaseMode a = DirectoryCase(job->source[0].path);
        if (job->stop.load()) return;
        CaseMode b = DirectoryCase(job->source[1].path);
        job->groups = Compare(left, right, a, b, job->stop);
        job->done.store(true);
    }).detach();
    Dialog state{job};
    struct { DLGTEMPLATE dialog; WORD menu, windowClass, title; } spec{};
    spec.dialog.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER;
    spec.dialog.cx = 350; spec.dialog.cy = 242;
    INT_PTR result = DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &spec.dialog, g_hwnd, fxpcompare::DialogProc, (LPARAM)&state);
    job->stop = true;
    if (result == IDOK) { SyncPreview(); InvalidateRect(g_hwnd, nullptr, FALSE); }
}
