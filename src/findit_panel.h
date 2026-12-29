#pragma once
// Direct2D + DirectWrite Global Search Panel (Ctrl+Shift+F) for FXP, backed by fxp::findit::FindItClient.
// Included from src/main.cpp after drawing helpers, theme macros, Go(), and SetClipText() are declared.

static constexpr UINT WM_FINDIT_EVENT = WM_APP + 55;
static constexpr UINT_PTR FINDIT_DEBOUNCE_TIMER = 81;

struct FindItPanelState {
    bool open = false;
    wstring query;
    bool selAll = false;
    int scopeMode = 1;   // 0 = All Drives, 1 = Current Folder (default on open), 2 = Current Drive
    int typeMode = 0;    // 0 = All, 1 = Files, 2 = Folders
    int sortCol = 0;     // 0 = Relevance, 1 = Name, 2 = Folder, 3 = Size, 4 = Modified
    bool sortDesc = true;
    int sel = 0;
    int scroll = 0;
    int visibleRows = 16;
    uint64_t pendingReqId = 0;
    bool searching = false;
    fxp::findit::FindItResults results;
    fxp::findit::FindItStatus status;
    // Duplicates mode
    int mode = 0;                 // 0 = Search, 1 = Duplicates
    fxp::findit::DupeResults dup;
    fxp::findit::DupeProgress dupProgress;
    uint64_t dupReqId = 0;
    bool dupScanning = false;
    bool dupHasResults = false;
    int dupSel = 0;
    int dupScroll = 0;
    int dupVisibleRows = 12;
    wstring dupMessage;
    wstring dupScanScope;
    int dupActionPending = 0;     // 0 none, 1 recycle, 2 hard-link
    uint64_t dupActionId = 0;
    std::vector<std::pair<wstring, std::vector<wstring>>> dupLinkQueue;
    size_t dupLinkNext = 0;
    size_t dupLinkOk = 0;
    std::vector<wstring> dupLinkFail;
    // Views (Explorer's standard views) and the Search-mode duplicates filter
    int view = 5;                 // fxp::findit::FIV_* (5 = Details)
    bool viewLoaded = false;
    bool viewMenu = false;
    float viewBtnRight = 0;
    float scrollPx = 0, scrollPxX = 0;
    float dupScrollPx = 0, dupScrollPxX = 0;
    bool dupFilter = false;       // Search mode: list filtered to duplicates within the results
    bool dupFilterScanning = false;
    uint64_t dupFilterReqId = 0;
    uint64_t dupFilterCount = 0;  // number of search results compared
    wstring dupFilterQuery;
};

static FindItPanelState g_fi;

static void DupFilterOff(bool cancelScan);
static void LoadFindItViewOnce();

static void EnsureFindItStarted() {
    if (!g_findit.IsRunning()) {
        g_findit.Start(g_hwnd, WM_FINDIT_EVENT);
        g_fi.status = g_findit.GetStatus();
    }
}

static wstring FindItSortFieldName(int col) {
    switch (col) {
        case 1: return L"name";
        case 2: return L"path";
        case 3: return L"size";
        case 4: return L"modified";
        default: return L"relevance";
    }
}

static wstring FindItEffectiveQuery() {
    wstring q = g_fi.query;
    if (g_fi.typeMode == 1) {
        if (!q.empty()) q += L" ";
        q += L"type:file";
    } else if (g_fi.typeMode == 2) {
        if (!q.empty()) q += L" ";
        q += L"type:dir";
    }
    return q;
}

// Drive root of a path that has a drive letter, or empty otherwise.
static wstring FindItDriveRootOf(const wstring& path) {
    if (path.size() < 2 || path[1] != L':') return L"";
    wchar_t d = path[0];
    if (!((d >= L'A' && d <= L'Z') || (d >= L'a' && d <= L'z'))) return L"";
    wstring root;
    root += d;
    root += L":\\";
    return root;
}

// True when the active pane shows a real local fixed folder that FindIt can scope to.
static bool FindItCurrentFolderIsLocal() {
    const Tab& t = T(g_act);
    return !t.collection && !t.path.empty() && t.path != PC && fxp::findit::IsLocalFixedPath(t.path);
}

static bool FindItCurrentDriveIsLocal() {
    const Tab& t = T(g_act);
    if (t.collection || t.path.empty() || t.path == PC) return false;
    wstring root = FindItDriveRootOf(t.path);
    return !root.empty() && fxp::findit::IsLocalFixedPath(root);
}

// Ctrl+Shift+F starts on the current folder. If the active pane is not a local fixed folder
// (This PC, a collection, a network share), fall back to its drive when that is local, else all drives.
static int FindItDefaultScope() {
    if (FindItCurrentFolderIsLocal()) return 1;
    if (FindItCurrentDriveIsLocal()) return 2;
    return 0;
}

static wstring FindItScopeForQuery() {
    if (g_fi.scopeMode == 1 && FindItCurrentFolderIsLocal()) return T(g_act).path;
    if (g_fi.scopeMode == 2 && FindItCurrentDriveIsLocal()) return FindItDriveRootOf(T(g_act).path);
    return L"";
}

static void DispatchFindItQuery() {
    KillTimer(g_hwnd, FINDIT_DEBOUNCE_TIMER);
    if (g_fi.dupFilter) DupFilterOff(true);
    EnsureFindItStarted();
    g_fi.status = g_findit.GetStatus();
    if (!g_findit.IsRunning()) {
        g_fi.searching = false;
        g_fi.results = {};
        return;
    }

    wstring scope = FindItScopeForQuery();

    wstring eq = FindItEffectiveQuery();
    if (eq.empty()) {
        g_fi.searching = false;
        g_fi.results = {};
        g_fi.sel = 0;
        g_fi.scroll = 0;
        return;
    }

    g_fi.searching = true;
    g_fi.pendingReqId = g_findit.RequestQuery(
        eq,
        scope,
        500,
        FindItSortFieldName(g_fi.sortCol),
        g_fi.sortDesc ? L"desc" : L"asc",
        g_fi.typeMode != 1);
}

static void ScheduleFindItQuery() {
    if (g_hwnd) SetTimer(g_hwnd, FINDIT_DEBOUNCE_TIMER, 100, nullptr);
}

static void OpenFindItPanel() {
    if (g_cp) CloseCp();
    g_sideFocus = false;
    for (auto& p : P) p.mode = 0;
    EnsureFindItStarted();
    g_fi.open = true;
    LoadFindItViewOnce();
    g_fi.viewMenu = false;
    g_fi.scopeMode = FindItDefaultScope();
    g_fi.selAll = !g_fi.query.empty();
    g_fi.status = g_findit.GetStatus();
    if (!g_fi.query.empty()) DispatchFindItQuery();
}

static void CloseFindItPanel() {
    KillTimer(g_hwnd, FINDIT_DEBOUNCE_TIMER);
    if (g_fi.dupScanning) {
        g_findit.RequestDuplicatesCancel();
        g_fi.dupScanning = false;
    }
    if (g_fi.dupFilterScanning) g_findit.RequestDuplicatesCancel();
    g_fi.dupFilterScanning = false;
    g_fi.dupFilter = false;
    g_fi.viewMenu = false;
    g_fi.open = false;
    g_fi.selAll = false;
}

static void OnFindItDupAction(const fxp::findit::DupeActionResult& a);
static void DupRebuildRows();
static void DupRecomputeTotals();

static void OnFindItEvent(WPARAM kind) {
    g_fi.status = g_findit.GetStatus();
    if (kind == fxp::findit::EVENT_DUP_PROGRESS) {
        auto p = g_findit.GetDupeProgress();
        if (g_fi.dupFilter && g_fi.mode == 0) {
            if (g_fi.dupFilterScanning && (p.requestId == g_fi.dupFilterReqId || p.requestId == 0)) g_fi.dupProgress = std::move(p);
            return;
        }
        if (g_fi.dupScanning && (p.requestId == g_fi.dupReqId || p.requestId == 0)) g_fi.dupProgress = std::move(p);
        return;
    }
    if (kind == fxp::findit::EVENT_DUP_RESULTS) {
        auto r = g_findit.GetDupeResults();
        if (g_fi.dupFilter && g_fi.mode == 0) {
            if (!g_fi.dupFilterScanning || r.requestId != g_fi.dupFilterReqId) return;
            g_fi.dupFilterScanning = false;
            g_fi.dupHasResults = true;
            g_fi.dup = std::move(r);
            g_fi.dupSel = 0;
            g_fi.dupScroll = 0;
            g_fi.dupScrollPx = 0;
            g_fi.dupScrollPxX = 0;
            if (g_fi.dup.cancelled) g_fi.dupMessage = L"Scan cancelled.";
            else g_fi.dupMessage.clear();
            DupRebuildRows();
            return;
        }
        if (r.requestId != g_fi.dupReqId) return;
        g_fi.dupScanning = false;
        g_fi.dupHasResults = true;
        g_fi.dup = std::move(r);
        g_fi.dupSel = 0;
        g_fi.dupScroll = 0;
        if (g_fi.dup.cancelled) g_fi.dupMessage = L"Scan cancelled.";
        else g_fi.dupMessage.clear();
        DupRebuildRows();
        return;
    }
    if (kind == fxp::findit::EVENT_DUP_ACTION) {
        OnFindItDupAction(g_findit.GetDupeAction());
        return;
    }
    if (kind == fxp::findit::EVENT_RESULTS) {
        auto latest = g_findit.GetLatestResults();
        if (latest.requestId == g_fi.pendingReqId || g_fi.pendingReqId == 0) {
            if (g_fi.dupFilter) DupFilterOff(true);
            g_fi.results = std::move(latest);
            g_fi.searching = false;
            g_fi.sel = 0;
            g_fi.scroll = 0;
        }
    } else if (kind == fxp::findit::EVENT_READY && g_fi.open && !g_fi.query.empty()) {
        DispatchFindItQuery();
    }
}

static void FindItClampScroll();
static void FindItDropFromResults(const std::vector<wstring>& paths) {
    if (paths.empty()) return;
    auto lower = [](std::wstring p) { for (auto& c : p) c = (wchar_t)towlower(c); return p; };
    std::vector<wstring> gone;
    for (const auto& p : paths) gone.push_back(lower(p));
    auto& hits = g_fi.results.hits;
    size_t before = hits.size();
    hits.erase(std::remove_if(hits.begin(), hits.end(), [&](const fxp::findit::FindItHit& h) {
        return std::find(gone.begin(), gone.end(), lower(h.path)) != gone.end();
    }), hits.end());
    size_t removed = before - hits.size();
    g_fi.results.total = g_fi.results.total > removed ? g_fi.results.total - removed : 0;
    if (g_fi.dupFilterCount > removed) g_fi.dupFilterCount -= removed; else g_fi.dupFilterCount = 0;
    FindItClampScroll();
}

static void OnFindItDupAction(const fxp::findit::DupeActionResult& a) {
    if (g_fi.dupActionPending == 0 || a.requestId != g_fi.dupActionId) return;
    std::vector<wstring> done;
    std::vector<wstring> failed;
    for (const auto& it : a.items) {
        if (it.ok) done.push_back(it.path);
        else failed.push_back(it.path + L": " + it.message);
    }
    if (g_fi.dupActionPending == 1) {
        fxp::findit::DupeRemovePaths(g_fi.dup.groups, done);
        if (g_fi.dupFilter) FindItDropFromResults(done);
        DupRecomputeTotals();
        g_fi.dupActionPending = 0;
        g_fi.dupMessage = L"Moved " + std::to_wstring(done.size()) + L" file" + (done.size() == 1 ? L"" : L"s") + L" to the Recycle Bin.";
        if (!failed.empty()) g_fi.dupMessage += L"  " + std::to_wstring(failed.size()) + L" failed (" + failed[0] + L")";
        DupRebuildRows();
        return;
    }
    // Hard-link: one request per group, run sequentially.
    g_fi.dupLinkOk += done.size();
    for (auto& f : failed) g_fi.dupLinkFail.push_back(f);
    fxp::findit::DupeRemovePaths(g_fi.dup.groups, done);
    if (g_fi.dupFilter) FindItDropFromResults(done);
    g_fi.dupLinkNext++;
    if (g_fi.dupLinkNext < g_fi.dupLinkQueue.size()) {
        auto& job = g_fi.dupLinkQueue[g_fi.dupLinkNext];
        g_fi.dupActionId = g_findit.RequestDuplicatesHardlink(job.first, job.second);
        return;
    }
    g_fi.dupActionPending = 0;
    DupRecomputeTotals();
    g_fi.dupMessage = L"Replaced " + std::to_wstring(g_fi.dupLinkOk) + L" duplicate" + (g_fi.dupLinkOk == 1 ? L"" : L"s") + L" with hard links.";
    if (!g_fi.dupLinkFail.empty()) g_fi.dupMessage += L"  " + std::to_wstring(g_fi.dupLinkFail.size()) + L" failed (" + g_fi.dupLinkFail[0] + L")";
    g_fi.dupLinkQueue.clear();
    DupRebuildRows();
}

static void FindItClampScroll() {
    int n = (int)g_fi.results.hits.size();
    if (n <= 0) { g_fi.sel = 0; g_fi.scroll = 0; return; }
    g_fi.sel = std::clamp(g_fi.sel, 0, n - 1);
    int vis = std::max(1, g_fi.visibleRows);
    if (g_fi.sel < g_fi.scroll) g_fi.scroll = g_fi.sel;
    if (g_fi.sel >= g_fi.scroll + vis) g_fi.scroll = g_fi.sel - vis + 1;
    g_fi.scroll = std::clamp(g_fi.scroll, 0, std::max(0, n - vis));
}

static void FindItActivateHit(int idx, bool ctrl, bool shift) {
    if (idx < 0 || idx >= (int)g_fi.results.hits.size()) return;
    const auto hit = g_fi.results.hits[idx];
    CloseFindItPanel();

    if (ctrl && g_dual) {
        int other = 1 - g_act;
        if (hit.isDir) {
            Go(other, hit.path);
        } else {
            wstring parent = fxp::findit::ParentFolderOf(hit.path);
            if (!parent.empty()) Go(other, parent, BrowseMove::Open, hit.name);
        }
        return;
    }

    if (shift) {
        wstring parent = fxp::findit::ParentFolderOf(hit.path);
        if (!parent.empty()) Go(g_act, parent, BrowseMove::Open, hit.name);
        return;
    }

    if (hit.isDir) {
        Go(g_act, hit.path);
    } else {
        ShellExecuteW(g_hwnd, L"open", hit.path.c_str(), nullptr,
                      hit.folder.empty() ? nullptr : hit.folder.c_str(), SW_SHOWNORMAL);
    }
}

// ======================= Duplicates mode =======================

struct DupViewRow {
    int group = 0;
    int file = -1;   // -1 = group header
};

static std::vector<DupViewRow> g_dupRows;

static void DupRebuildRows() {
    g_dupRows.clear();
    for (int g = 0; g < (int)g_fi.dup.groups.size(); ++g) {
        g_dupRows.push_back({ g, -1 });
        if (g_fi.dup.groups[g].expanded) {
            for (int f = 0; f < (int)g_fi.dup.groups[g].files.size(); ++f) g_dupRows.push_back({ g, f });
        }
    }
    int n = (int)g_dupRows.size();
    if (n == 0) { g_fi.dupSel = 0; g_fi.dupScroll = 0; return; }
    g_fi.dupSel = std::clamp(g_fi.dupSel, 0, n - 1);
    int vis = std::max(1, g_fi.dupVisibleRows);
    if (g_fi.dupSel < g_fi.dupScroll) g_fi.dupScroll = g_fi.dupSel;
    if (g_fi.dupSel >= g_fi.dupScroll + vis) g_fi.dupScroll = g_fi.dupSel - vis + 1;
    g_fi.dupScroll = std::clamp(g_fi.dupScroll, 0, std::max(0, n - vis));
}

static void DupRecomputeTotals() {
    uint64_t wasted = 0, files = 0;
    for (const auto& g : g_fi.dup.groups) { wasted += g.wasted; files += g.files.size(); }
    g_fi.dup.stats.wastedBytes = wasted;
    g_fi.dup.stats.groups = g_fi.dup.groups.size();
    g_fi.dup.stats.duplicateFiles = files;
}

static void StartDuplicateScan() {
    EnsureFindItStarted();
    g_fi.status = g_findit.GetStatus();
    if (!g_findit.IsRunning()) {
        g_fi.dupMessage = L"FindIt sidecar (bin\\findit.exe) is not available.";
        return;
    }
    g_fi.dupScanning = true;
    g_fi.dupHasResults = false;
    g_fi.dup.groups.clear();
    g_fi.dup.cancelled = false;
    g_fi.dupSel = 0;
    g_fi.dupScroll = 0;
    g_fi.dupProgress = {};
    g_fi.dupMessage.clear();
    g_fi.dupScanScope = FindItScopeForQuery();
    g_fi.dupReqId = g_findit.RequestDuplicates(g_fi.dupScanScope, 1);
    DupRebuildRows();
}

static void CancelDuplicateScan() {
    if (!g_fi.dupScanning) return;
    g_findit.RequestDuplicatesCancel();
    g_fi.dupMessage = L"Cancelling...";
}

static size_t DupCheckedTotal() {
    size_t n = 0;
    for (const auto& g : g_fi.dup.groups) n += fxp::findit::DupeCheckedCount(g);
    return n;
}

static uint64_t DupCheckedBytes() {
    uint64_t b = 0;
    for (const auto& g : g_fi.dup.groups) b += (uint64_t)fxp::findit::DupeCheckedCount(g) * g.size;
    return b;
}

static void DupRecycleSelected() {
    std::vector<std::wstring> paths;
    for (const auto& g : g_fi.dup.groups) {
        size_t checked = fxp::findit::DupeCheckedCount(g);
        if (checked >= g.files.size()) continue;   // never remove every copy of a group
        for (const auto& f : g.files) if (f.checked) paths.push_back(f.path);
    }
    if (paths.empty()) {
        g_fi.dupMessage = L"Nothing selected. Use Keep newest / oldest / shortest path or tick copies to remove.";
        return;
    }
    wstring msg = L"Move " + std::to_wstring(paths.size()) + L" duplicate file" + (paths.size() == 1 ? L"" : L"s") +
                  L" (" + fxp::findit::FormatSize(DupCheckedBytes()) + L") to the Recycle Bin?\n\n"
                  L"At least one copy of every file stays. You can restore recycled files from the Recycle Bin.";
    if (MessageBoxW(g_hwnd, msg.c_str(), L"Recycle duplicates", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
    g_fi.dupActionPending = 1;
    g_fi.dupActionId = g_findit.RequestDuplicatesRecycle(paths);
    g_fi.dupMessage = L"Moving to Recycle Bin...";
}

static void DupHardlinkSelected() {
    size_t groupsWithChecks = 0, count = 0;
    for (const auto& g : g_fi.dup.groups) {
        size_t c = fxp::findit::DupeCheckedCount(g);
        if (c > 0 && fxp::findit::DupeKeptIndex(g) != (size_t)-1) { groupsWithChecks++; count += c; }
    }
    if (count == 0) {
        g_fi.dupMessage = L"Nothing selected. Tick the copies to replace with hard links first.";
        return;
    }
    wstring msg = L"Replace " + std::to_wstring(count) + L" checked duplicate" + (count == 1 ? L"" : L"s") +
                  L" in " + std::to_wstring(groupsWithChecks) + L" group" + (groupsWithChecks == 1 ? L"" : L"s") +
                  L" with NTFS hard links to the unchecked copy kept in each group?\n\n"
                  L"The paths stay the same and the disk space is freed, but the linked paths then share one file: "
                  L"editing one edits all of them. Hard links only work within the same drive.";
    if (MessageBoxW(g_hwnd, msg.c_str(), L"Hard-link duplicates", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
    g_fi.dupLinkQueue.clear();
    for (const auto& g : g_fi.dup.groups) {
        size_t keep = fxp::findit::DupeKeptIndex(g);
        if (keep == (size_t)-1) continue;
        std::vector<std::wstring> paths;
        for (size_t i = 0; i < g.files.size(); ++i) if (g.files[i].checked && i != keep) paths.push_back(g.files[i].path);
        if (!paths.empty()) g_fi.dupLinkQueue.push_back({ g.files[keep].path, paths });
    }
    if (g_fi.dupLinkQueue.empty()) return;
    g_fi.dupLinkNext = 0;
    g_fi.dupLinkOk = 0;
    g_fi.dupLinkFail.clear();
    g_fi.dupActionPending = 2;
    auto& job = g_fi.dupLinkQueue[0];
    g_fi.dupActionId = g_findit.RequestDuplicatesHardlink(job.first, job.second);
    g_fi.dupMessage = L"Creating hard links...";
}

static void DupRevealRow(int row) {
    if (row < 0 || row >= (int)g_dupRows.size()) return;
    const DupViewRow vr = g_dupRows[row];
    const auto g = g_fi.dup.groups[vr.group];
    int fi = vr.file >= 0 ? vr.file : 0;
    if (fi >= (int)g.files.size()) return;
    const auto f = g.files[fi];
    CloseFindItPanel();
    wstring parent = fxp::findit::ParentFolderOf(f.path);
    if (!parent.empty()) Go(g_act, parent, BrowseMove::Open, f.name);
}

static void DupToggleRow(int row) {
    if (row < 0 || row >= (int)g_dupRows.size()) return;
    const DupViewRow vr = g_dupRows[row];
    if (vr.file < 0) {
        g_fi.dup.groups[vr.group].expanded = !g_fi.dup.groups[vr.group].expanded;
    } else {
        if (!fxp::findit::DupeToggleChecked(g_fi.dup.groups[vr.group], (size_t)vr.file)) {
            g_fi.dupMessage = L"At least one copy in each group must stay unchecked (kept).";
        } else {
            g_fi.dupMessage.clear();
        }
    }
    DupRebuildRows();
}

static wstring DupStageLabel(const wstring& stage) {
    if (stage == L"enumerate") return L"Stage 1/4: grouping by size";
    if (stage == L"identity") return L"Stage 2/4: checking hard links and cloud files";
    if (stage == L"partial") return L"Stage 3/4: comparing file heads and tails";
    if (stage == L"full") return L"Stage 4/4: hashing full contents";
    if (stage == L"done") return L"Finishing";
    return L"Starting";
}


// ======================= Views and thumbnails =======================

static void LoadFindItViewOnce() {
    if (g_fi.viewLoaded) return;
    g_fi.viewLoaded = true;
    g_fi.view = fxp::findit::LoadFindItView(fxp::findit::FindItSettingsPath());
}

static void SetFindItView(int v) {
    v = fxp::findit::ClampFindItView(v);
    g_fi.viewMenu = false;
    if (v == g_fi.view) return;
    g_fi.view = v;
    g_fi.scrollPx = 0;
    g_fi.scrollPxX = 0;
    g_fi.dupScrollPx = 0;
    g_fi.dupScrollPxX = 0;
    fxp::findit::SaveFindItView(fxp::findit::FindItSettingsPath(), v);
}

// True when the list area shows duplicate groups (Duplicates mode, or the Search-mode duplicates filter).
static bool FindItShowingDupes() { return g_fi.mode == 1 || g_fi.dupFilter; }

struct FiThumb {
    int state = 0;   // 0 queued, 1 ready, 2 failed
    int w = 0, h = 0;
    std::vector<uint8_t> px;
    ID2D1Bitmap* bmp = nullptr;
    uint64_t used = 0;
};
static std::map<std::wstring, FiThumb> g_fiTh;
static std::mutex g_fiThMu;
static std::vector<std::pair<std::wstring, int>> g_fiThQ;   // newest visible requests last
static std::condition_variable g_fiThCv;
static bool g_fiThStarted = false;
static uint64_t g_fiThClock = 0;
static constexpr size_t FINDIT_THUMB_CACHE_MAX = 600;

static bool FindItIsCloudPlaceholder(const std::wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return false;
    return (a & (0x00400000 /*RECALL_ON_DATA_ACCESS*/ | 0x00040000 /*RECALL_ON_OPEN*/ | 0x00001000 /*OFFLINE*/)) != 0;
}

static void FindItThumbWorker() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    for (;;) {
        std::pair<std::wstring, int> rq;
        {
            std::unique_lock<std::mutex> lk(g_fiThMu);
            g_fiThCv.wait(lk, [] { return !g_fiThQ.empty(); });
            rq = g_fiThQ.back();
            g_fiThQ.pop_back();
        }
        FiThumb out; out.state = 2;
        const std::wstring& path = rq.first;
        int sz = rq.second;
        DWORD attrs = GetFileAttributesW(path.c_str());
        bool dir = attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
        // Cloud placeholders: never ask for a thumbnail (that would download the file); icon only.
        bool iconOnly = dir || sz <= 32 || FindItIsCloudPlaceholder(path);
        IShellItemImageFactory* f = nullptr;
        if (attrs != INVALID_FILE_ATTRIBUTES && SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&f)))) {
            HBITMAP hb = nullptr;
            HRESULT hr = f->GetImage(SIZE{sz, sz}, iconOnly ? SIIGBF_ICONONLY : (SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK), &hb);
            if ((FAILED(hr) || !hb) && !iconOnly) {   // no thumbnail for this type: fall back to the icon
                hb = nullptr;
                hr = f->GetImage(SIZE{sz, sz}, SIIGBF_ICONONLY, &hb);
            }
            if (SUCCEEDED(hr) && hb) {
                BITMAP bm{};
                GetObjectW(hb, sizeof bm, &bm);
                if (bm.bmWidth > 0 && bm.bmHeight > 0) {
                    BITMAPINFO bi{}; bi.bmiHeader = {sizeof bi.bmiHeader, bm.bmWidth, -bm.bmHeight, 1, 32, BI_RGB};
                    out.px.resize((size_t)bm.bmWidth * bm.bmHeight * 4);
                    HDC dc = GetDC(nullptr);
                    if (GetDIBits(dc, hb, 0, bm.bmHeight, out.px.data(), &bi, DIB_RGB_COLORS)) { out.w = bm.bmWidth; out.h = bm.bmHeight; out.state = 1; }
                    ReleaseDC(nullptr, dc);
                }
                DeleteObject(hb);
            }
            f->Release();
        }
        {
            std::lock_guard<std::mutex> lk(g_fiThMu);
            auto it = g_fiTh.find(std::to_wstring(sz) + L"|" + path);
            uint64_t used = it != g_fiTh.end() ? it->second.used : 0;
            if (it != g_fiTh.end() && it->second.bmp) it->second.bmp->Release();
            out.used = used;
            g_fiTh[std::to_wstring(sz) + L"|" + path] = std::move(out);
        }
        if (g_hwnd) PostMessageW(g_hwnd, WM_APP + 9, 0, 0);
    }
}

// Bitmap for a visible item, or null while loading / unavailable. Never blocks on extraction.
static ID2D1Bitmap* FindItThumb(const std::wstring& path, int px) {
    if (path.empty()) return nullptr;
    if (!g_fiThStarted) { g_fiThStarted = true; std::thread(FindItThumbWorker).detach(); }
    std::wstring key = std::to_wstring(px) + L"|" + path;
    std::lock_guard<std::mutex> lk(g_fiThMu);
    auto it = g_fiTh.find(key);
    if (it == g_fiTh.end()) {
        if (g_fiTh.size() >= FINDIT_THUMB_CACHE_MAX) {   // LRU eviction
            auto victim = g_fiTh.end();
            for (auto i = g_fiTh.begin(); i != g_fiTh.end(); ++i)
                if (i->second.state != 0 && (victim == g_fiTh.end() || i->second.used < victim->second.used)) victim = i;
            if (victim != g_fiTh.end()) {
                if (victim->second.bmp) victim->second.bmp->Release();
                g_fiTh.erase(victim);
            }
        }
        FiThumb t; t.used = ++g_fiThClock;
        g_fiTh[key] = std::move(t);
        if (g_fiThQ.size() > 400) g_fiThQ.erase(g_fiThQ.begin());
        g_fiThQ.push_back({path, px});
        g_fiThCv.notify_one();
        return nullptr;
    }
    FiThumb& s = it->second;
    s.used = ++g_fiThClock;
    if (s.state != 1) return nullptr;
    if (!s.bmp && g_rt)
        g_rt->CreateBitmap(D2D1::SizeU(s.w, s.h), s.px.data(), s.w * 4,
            D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &s.bmp);
    return s.bmp;
}

static void DropFindItThumbs() {   // render target lost: pixels stay cached, bitmaps are rebuilt on demand
    std::lock_guard<std::mutex> lk(g_fiThMu);
    for (auto& kv : g_fiTh) if (kv.second.bmp) { kv.second.bmp->Release(); kv.second.bmp = nullptr; }
}

// Draws the item's shell thumbnail/icon inside box (aspect kept), or the drawn glyph meanwhile.
static void DrawFindItThumb(const std::wstring& path, bool isDir, int req, RF box) {
    ID2D1Bitmap* b = FindItThumb(path, req);
    if (b) {
        D2D1_SIZE_F s = b->GetSize();
        float bw = box.right - box.left, bh = box.bottom - box.top;
        float sc = std::min(bw / std::max(1.f, s.width), bh / std::max(1.f, s.height));
        float dw = s.width * sc, dh = s.height * sc;
        g_rt->DrawBitmap(b, R(box.left + (bw - dw) / 2, box.top + (bh - dh) / 2, dw, dh), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        return;
    }
    float side = std::min(box.right - box.left, box.bottom - box.top);
    float sc = std::max(1.f, side / 16.f);
    float ix = box.left + ((box.right - box.left) - 16.f * sc) / 2, iy = box.top + ((box.bottom - box.top) - 16.f * sc) / 2;
    D2D1_MATRIX_3X2_F old; g_rt->GetTransform(&old);
    g_rt->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc, D2D1::Point2F(0, 0)) * D2D1::Matrix3x2F::Translation(ix, iy) * old);
    if (isDir) FolderIcon(0, 1, C_FOLDER); else FileIcon(0, 0);
    g_rt->SetTransform(old);
}

// One display row of the list area.
struct FiDisp {
    bool header = false;
    int group = -1;
    int file = -1;
    int hit = -1;
    int dupRow = -1;
    std::wstring path, name, folder;
    uint64_t size = 0;
    int64_t modified = 0;
    bool isDir = false;
    bool checked = false;
};
static std::vector<FiDisp> g_fiDisp;
static fxp::findit::FindItLayout g_fiLayout;
static RF g_fiListRect = {};
static bool g_fiLayoutValid = false;

static void BuildFindItDisp() {
    g_fiDisp.clear();
    if (FindItShowingDupes()) {
        for (int i = 0; i < (int)g_dupRows.size(); ++i) {
            const DupViewRow& vr = g_dupRows[i];
            if (vr.group < 0 || vr.group >= (int)g_fi.dup.groups.size()) continue;
            const auto& g = g_fi.dup.groups[vr.group];
            FiDisp d; d.group = vr.group; d.file = vr.file; d.dupRow = i;
            if (vr.file < 0) d.header = true;
            else if (vr.file < (int)g.files.size()) {
                const auto& f = g.files[vr.file];
                d.path = f.path; d.name = f.name; d.folder = f.folder; d.size = g.size; d.modified = f.modified; d.checked = f.checked;
            }
            g_fiDisp.push_back(std::move(d));
        }
    } else {
        for (int i = 0; i < (int)g_fi.results.hits.size(); ++i) {
            const auto& h = g_fi.results.hits[i];
            FiDisp d; d.hit = i; d.path = h.path; d.name = h.name; d.folder = h.folder; d.size = h.size; d.modified = h.modified; d.isDir = h.isDir;
            g_fiDisp.push_back(std::move(d));
        }
    }
}

static int& FindItCurSel() { return FindItShowingDupes() ? g_fi.dupSel : g_fi.sel; }
static float& FindItCurScroll() {
    if (FindItShowingDupes()) return g_fi.view == fxp::findit::FIV_LIST ? g_fi.dupScrollPxX : g_fi.dupScrollPx;
    return g_fi.view == fxp::findit::FIV_LIST ? g_fi.scrollPxX : g_fi.scrollPx;
}

static void FindItEnsureSelVisible() {
    if (!g_fiLayoutValid) return;
    bool horiz = g_fi.view == fxp::findit::FIV_LIST;
    float len = horiz ? (g_fiListRect.right - g_fiListRect.left) : (g_fiListRect.bottom - g_fiListRect.top);
    FindItCurScroll() = fxp::findit::FindItScrollToShow(g_fiLayout, FindItCurSel(), FindItCurScroll(), len - 2.f, horiz);
}

// Draws the view button (right-aligned ending at right) and returns its left edge.
static float DrawFindItViewButton(float right, float y) {
    LoadFindItViewOnce();
    std::wstring label = std::wstring(L"View: ") + fxp::findit::FindItViewName(g_fi.view) + L"  ▾";
    float w = TW(label, fL) + 20.f;
    RF r = R(right - w, y, w, 24.f);
    Fill(r, g_fi.viewMenu ? C_ACTIVE : C_ALT, 5.f);
    if (!g_fi.viewMenu) Stroke(r, C_LINE, 5.f, 1.f);
    Txt(label, R(r.left + 10.f, r.top + 4.f, w - 14.f, 18.f), C_TEXT, fL);
    AddHit(r, H_FINDIT_VIEW, 0);
    return r.left;
}

static void DrawFindItViewMenu(float px, float py, float pw, float ph) {
    if (!g_fi.viewMenu) return;
    float w = 230.f, ih = 26.f;
    float x = g_fi.viewBtnRight - w;
    float y = py + 40.f;
    RF menu = R(x, y, w, ih * (float)fxp::findit::FIV_COUNT + 8.f);
    Fill(menu, C_PANEL, 6.f);
    Stroke(menu, C_SELLINE, 6.f, 1.2f);
    AddHit(menu, H_FINDIT_BG);
    for (int v = 0; v < fxp::findit::FIV_COUNT; ++v) {
        RF ir = R(x + 4.f, y + 4.f + v * ih, w - 8.f, ih);
        if (v == g_fi.view) Fill(ir, C_SELFILL, 4.f);
        Txt(fxp::findit::FindItViewName(v), R(ir.left + 10.f, ir.top + 4.f, w - 110.f, 18.f), C_TEXT, fL);
        Txt(L"Ctrl+Shift+" + std::to_wstring(v + 1), R(ir.right - 100.f, ir.top + 4.f, 92.f, 18.f), C_DIM, fR);
        AddHit(ir, H_FINDIT_VIEW_ITEM, v);
    }
    (void)pw; (void)ph;
}

static std::wstring FindItTypeOf(const std::wstring& name, bool isDir) {
    if (isDir) return L"File folder";
    size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos || dot + 1 >= name.size()) return L"File";
    std::wstring ext = name.substr(dot + 1);
    for (auto& c : ext) c = (wchar_t)towupper(c);
    return ext + L" file";
}

// Draws the non-Details views of the current display rows inside list.
static void DrawFindItAltView(RF list, bool dupMode) {
    using namespace fxp::findit;
    std::vector<char> hdr;
    hdr.reserve(g_fiDisp.size());
    for (const auto& d : g_fiDisp) hdr.push_back(d.header ? 1 : 0);
    float lw = list.right - list.left - 4.f, lh = list.bottom - list.top - 4.f;
    g_fiLayout = FindItLayoutCells(hdr, g_fi.view, lw, lh);
    g_fiListRect = list;
    g_fiLayoutValid = true;
    FindItViewMetrics m = FindItMetricsForView(g_fi.view);
    bool horiz = g_fi.view == FIV_LIST;
    float& scroll = FindItCurScroll();
    float viewLen = horiz ? lw : lh;
    float content = horiz ? g_fiLayout.contentW : g_fiLayout.contentH;
    scroll = std::clamp(scroll, 0.f, std::max(0.f, content - viewLen));
    int sel = FindItCurSel();

    g_rt->PushAxisAlignedClip(R(list.left + 1.f, list.top + 1.f, list.right - list.left - 2.f, list.bottom - list.top - 2.f), D2D1_ANTIALIAS_MODE_ALIASED);
    for (const auto& c : g_fiLayout.cells) {
        float cx = list.left + 2.f + c.x - (horiz ? scroll : 0.f);
        float cy = list.top + 2.f + c.y - (horiz ? 0.f : scroll);
        if (horiz) { if (cx + c.w < list.left || cx > list.right) continue; }
        else { if (cy + c.h < list.top || cy > list.bottom) continue; }
        const FiDisp& d = g_fiDisp[c.item];
        RF cell = R(cx, cy, c.w, c.h);
        bool selected = c.item == sel;
        if (c.header) {
            const auto& g = g_fi.dup.groups[d.group];
            Fill(cell, C_ALT);
            if (selected) { Fill(cell, C_SELFILL); Fill(R(cell.left, cell.top, 3.f, c.h), C_SELLINE); }
            std::wstring h = std::wstring(g.expanded ? L"▾  " : L"▸  ") + std::to_wstring(g.files.size()) + L" copies · " +
                             FormatSize(g.size) + L" each · " + FormatSize(g.wasted) + L" wasted";
            Txt(h, R(cx + 10.f, cy + 4.f, c.w - 20.f, 18.f), C_TEXT, fB);
            AddHit(cell, H_FINDIT_ITEM, c.item);
            continue;
        }
        RF inner = R(cx + 2.f, cy + 2.f, c.w - 4.f, c.h - 4.f);
        if (selected) {
            Fill(inner, C_SELFILL, 5.f);
            Stroke(R(inner.left + .5f, inner.top + .5f, inner.right - inner.left - 1.f, inner.bottom - inner.top - 1.f), C_SELLINE, 5.f, 1.f);
        } else if (d.checked) {
            Stroke(R(inner.left + .5f, inner.top + .5f, inner.right - inner.left - 1.f, inner.bottom - inner.top - 1.f), C_WARN, 5.f, 1.f);
        }
        UINT32 nameCol = d.checked ? C_WARN : (d.isDir ? C_FOLDER : C_TEXT);
        auto checkbox = [&](float bx, float by) {
            if (!dupMode) return;
            RF box = R(bx, by, 14.f, 14.f);
            Fill(box, C_PANEL, 2.f);
            Stroke(box, d.checked ? C_SELLINE : C_LINE, 2.f, 1.2f);
            if (d.checked) Fill(R(box.left + 3.f, box.top + 3.f, 8.f, 8.f), C_SELLINE, 1.f);
            AddHit(R(bx - 4.f, by - 4.f, 22.f, 22.f), H_FINDIT_ITEM_CHECK, c.item);
        };
        float ip = (float)m.iconPx;
        if (m.iconAbove) {
            float ix = cx + (c.w - ip) / 2, iy = cy + 8.f;
            DrawFindItThumb(d.path, d.isDir, m.requestPx, R(ix, iy, ip, ip));
            checkbox(cx + 6.f, cy + 6.f);
            float nameTop = iy + ip + 4.f;
            Txt(d.name, R(cx + 4.f, nameTop, c.w - 8.f, std::max(18.f, cy + c.h - nameTop - 4.f)), nameCol, fL);
        } else if (g_fi.view == FIV_TILES) {
            float ix = cx + 8.f, iy = cy + (c.h - ip) / 2;
            DrawFindItThumb(d.path, d.isDir, m.requestPx, R(ix, iy, ip, ip));
            float tx = ix + ip + 10.f, tw = cx + c.w - tx - 6.f;
            Txt(d.name, R(tx, cy + 5.f, tw, 18.f), nameCol, fL);
            Txt(d.folder, R(tx, cy + 22.f, tw, 18.f), C_DIM, fL);
            Txt(d.isDir ? L"File folder" : FormatSize(d.size, false), R(tx, cy + 39.f, tw, 18.f), C_DIM, fL);
            checkbox(cx + c.w - 22.f, cy + 6.f);
        } else if (g_fi.view == FIV_CONTENT) {
            float ix = cx + 10.f, iy = cy + (c.h - ip) / 2;
            DrawFindItThumb(d.path, d.isDir, m.requestPx, R(ix, iy, ip, ip));
            float tx = ix + ip + 14.f;
            checkbox(cx + c.w - 90.f, cy + 8.f);
            float tw = cx + c.w - tx - (dupMode ? 100.f : 200.f);
            Txt(d.name, R(tx, cy + 8.f, tw, 20.f), nameCol, fB);
            Txt(d.folder, R(tx, cy + 29.f, tw, 18.f), C_DIM, fL);
            Txt(FindItTypeOf(d.name, d.isDir) + (d.isDir ? L"" : L"  ·  " + FormatSize(d.size, false)) + L"  ·  " + FormatTimestamp(d.modified),
                R(tx, cy + 48.f, tw, 18.f), C_DIM, fL);
            if (dupMode) Txt(d.checked ? L"remove" : L"keep", R(cx + c.w - 70.f, cy + 28.f, 60.f, 18.f), d.checked ? C_WARN : C_OK, fR);
        } else {   // Small icons, List
            float ix = cx + 6.f + (dupMode ? 18.f : 0.f), iy = cy + (c.h - ip) / 2;
            DrawFindItThumb(d.path, d.isDir, m.requestPx, R(ix, iy, ip, ip));
            checkbox(cx + 5.f, cy + (c.h - 14.f) / 2);
            Txt(d.name, R(ix + ip + 6.f, cy + (c.h - 18.f) / 2, cx + c.w - (ix + ip + 10.f), 18.f), nameCol, fL);
        }
        AddHit(inner, H_FINDIT_ITEM, c.item);
    }
    g_rt->PopAxisAlignedClip();

    // Scrollbar
    if (content > viewLen && content > 0) {
        float frac = viewLen / content, pos = scroll / content;
        if (horiz) {
            float bw = std::max(20.f, lw * frac);
            Fill(R(list.left + 2.f + (lw - bw) * (scroll / std::max(1.f, content - viewLen)), list.bottom - 6.f, bw, 4.f), C_LINE, 2.f);
        } else {
            float bh = std::max(20.f, lh * frac);
            Fill(R(list.right - 6.f, list.top + 2.f + (lh - bh) * pos, 4.f, bh), C_LINE, 2.f);
        }
    }
}

// Small 16px icon in the Details name column.
static void DrawFindItDetailsIcon(const FiDisp& d, float x, float y) {
    DrawFindItThumb(d.path, d.isDir, 32, R(x, y, 16.f, 16.f));
}


// ======================= Search-mode duplicates filter =======================

static void DupFilterOff(bool cancelScan) {
    if (cancelScan && g_fi.dupFilterScanning) g_findit.RequestDuplicatesCancel();
    g_fi.dupFilter = false;
    g_fi.dupFilterScanning = false;
    g_fi.dupFilterReqId = 0;
    g_fi.viewMenu = false;
}

// Compares the files in the current search results with each other (never with copies outside
// the results). The sidecar re-runs the query without the result cap, so a truncated page is
// still covered in full.
static void StartDupFilter() {
    if (g_fi.searching || g_fi.results.hits.empty()) return;
    EnsureFindItStarted();
    g_fi.status = g_findit.GetStatus();
    g_fi.dupFilter = true;
    g_fi.viewMenu = false;
    g_fi.dup.groups.clear();
    g_fi.dup.cancelled = false;
    g_fi.dupHasResults = false;
    g_fi.dupSel = 0;
    g_fi.dupScroll = 0;
    g_fi.dupScrollPx = 0;
    g_fi.dupScrollPxX = 0;
    g_fi.dupProgress = {};
    g_fi.dupMessage.clear();
    g_fi.dupFilterQuery = FindItEffectiveQuery();
    g_fi.dupFilterCount = g_fi.results.total;
    if (!g_findit.IsRunning()) {
        g_fi.dupFilterScanning = false;
        g_fi.dupMessage = L"FindIt sidecar (bin\\findit.exe) is not available.";
        DupRebuildRows();
        return;
    }
    g_fi.dupFilterScanning = true;
    g_fi.dupScanScope = FindItScopeForQuery();
    g_fi.dupFilterReqId = g_findit.RequestDuplicatesForQuery(
        g_fi.dupFilterQuery, g_fi.dupScanScope, FindItSortFieldName(g_fi.sortCol), g_fi.sortDesc ? L"desc" : L"asc", 1);
    g_fi.dupReqId = g_fi.dupFilterReqId;
    DupRebuildRows();
}

static void CancelDupFilterScan() {
    if (!g_fi.dupFilterScanning) return;
    g_findit.RequestDuplicatesCancel();
    g_fi.dupMessage = L"Cancelling...";
}

// Header Duplicates button while in Search mode.
static void OnFindItDuplicatesButtonInSearch() {
    if (g_fi.dupFilter) { DupFilterOff(true); return; }
    if (!g_fi.searching && !g_fi.results.hits.empty()) { StartDupFilter(); return; }
    // No finished search results: open the standalone Duplicates scan as before.
    g_fi.mode = 1;
}

static std::wstring DupFilterStatusText() {
    std::wstring n = fxp::findit::FormatCount(g_fi.dupFilterCount);
    std::wstring within = L"Duplicates within " + n + (g_fi.dupFilterCount == 1 ? L" search result" : L" search results");
    if (g_fi.dupFilterScanning) {
        const auto& p = g_fi.dupProgress;
        std::wstring line = within + L"   ·   " + DupStageLabel(p.stage);
        if (p.stageTotal > 0) line += L"   " + fxp::findit::FormatCount(p.stageDone) + L" / " + fxp::findit::FormatCount(p.stageTotal);
        line += L"   ·   hashed " + fxp::findit::FormatSize(p.bytesHashed);
        return line;
    }
    if (!g_fi.dupMessage.empty() && g_fi.dup.cancelled) return within + L"   ·   Scan cancelled.";
    if (!g_fi.dupHasResults) return within;
    const auto& st = g_fi.dup.stats;
    std::wstring line = within + L"   ·   " + fxp::findit::FormatCount(st.groups) + (st.groups == 1 ? L" duplicate group, " : L" duplicate groups, ") +
        fxp::findit::FormatSize(st.wastedBytes) + L" wasted   ·   cloud skipped " + std::to_wstring(st.cloudSkipped) +
        L"   ·   hard links skipped " + std::to_wstring(st.hardlinksSkipped);
    return line;
}


// Search mode with the duplicates filter on: same groups, checkboxes, keep helpers and actions as
// Duplicates mode, drawn under the search box in whichever view is selected.
static void DrawFindItDupFilterBody(float px, float py, float pw, float ph, float yTop) {
    float y = yTop + 42.f;
    float cx = px + 16.f;
    float listX = px + 16.f;
    float listW = pw - 32.f;
    auto drawPill = [&](const wstring& label, bool active, int hitKind, int aVal, bool enabled = true) {
        float w = TW(label, fL) + 20.f;
        RF r = R(cx, y, w, 24.f);
        Fill(r, active && enabled ? C_ACTIVE : C_ALT, 5.f);
        if (!(active && enabled)) Stroke(r, C_LINE, 5.f, 1.f);
        Txt(label, R(r.left + 10.f, r.top + 4.f, w - 16.f, 18.f), enabled ? C_TEXT : C_DIM, fL);
        if (enabled) AddHit(r, hitKind, aVal);
        cx += w + 6.f;
    };

    // Status + progress
    Txt(DupFilterStatusText(), R(listX, y + 3.f, listW - 230.f, 20.f), g_fi.dupFilterScanning ? C_WARN : C_DIM, fL);
    {
        float rx = px + pw - 16.f;
        auto rightPill = [&](const wstring& label, int hitKind) {
            float w = TW(label, fL) + 20.f;
            RF r = R(rx - w, y, w, 24.f);
            Fill(r, C_ALT, 5.f);
            Stroke(r, C_LINE, 5.f, 1.f);
            Txt(label, R(r.left + 10.f, r.top + 4.f, w - 16.f, 18.f), C_TEXT, fL);
            AddHit(r, hitKind, 0);
            rx -= w + 6.f;
        };
        rightPill(L"Show all results", H_FINDIT_DUP_FILTER);
        if (g_fi.dupFilterScanning) rightPill(L"Cancel", H_FINDIT_DUP_FILTER_CANCEL);
    }
    RF bar = R(listX, y + 26.f, listW, 4.f);
    Fill(bar, C_ALT, 2.f);
    if (g_fi.dupFilterScanning && g_fi.dupProgress.stageTotal > 0) {
        float frac = std::clamp((float)g_fi.dupProgress.stageDone / (float)g_fi.dupProgress.stageTotal, 0.f, 1.f);
        if (frac > 0.f) Fill(R(bar.left, bar.top, listW * frac, 4.f), C_SELLINE, 2.f);
    } else if (g_fi.dupHasResults && !g_fi.dup.cancelled) {
        Fill(bar, C_SELLINE, 2.f);
    }

    // Keep helpers
    y += 34.f;
    cx = listX;
    {
        bool haveGroups = !g_fi.dup.groups.empty() && !g_fi.dupFilterScanning && g_fi.dupActionPending == 0;
        const wchar_t* labels[3] = { L"Keep newest", L"Keep oldest", L"Keep shortest path" };
        for (int m = 0; m < 3; ++m) drawPill(labels[m], false, H_FINDIT_DUP_KEEP, m, haveGroups);
        if (haveGroups) {
            Txt(L"Checked copies are the ones recycled or hard-linked; one copy per group always stays.",
                R(cx + 8.f, y + 4.f, px + pw - 16.f - cx - 8.f, 18.f), C_DIM, fL);
        }
    }

    // List
    y += 32.f;
    float actionH = 36.f;
    float footerH = 34.f;
    float listH = std::max(60.f, (py + ph - footerH - actionH - 8.f) - y);
    const float rowH = 26.f;
    g_fi.dupVisibleRows = std::max(1, (int)(listH / rowH));
    DupRebuildRows();
    RF listRect = R(listX, y, listW, listH);
    Fill(listRect, C_APP, 4.f);
    Stroke(listRect, C_LINE, 4.f, 1.f);
    if (g_dupRows.empty()) {
        g_fiLayoutValid = false;
        wstring msg = g_fi.dupFilterScanning ? L"Looking for duplicates in the search results..."
                    : (g_fi.dupHasResults ? (g_fi.dup.cancelled ? L"Scan cancelled." : L"No duplicates within these search results.") : L"");
        if (!msg.empty()) Txt(msg, R(listX + 16.f, y + 18.f, listW - 32.f, 24.f), C_DIM, fL);
    } else if (g_fi.view != fxp::findit::FIV_DETAILS) {
        BuildFindItDisp();
        DrawFindItAltView(listRect, true);
    } else {
        g_fiLayoutValid = false;
        int n = (int)g_dupRows.size();
        int end = std::min(n, g_fi.dupScroll + g_fi.dupVisibleRows);
        for (int i = g_fi.dupScroll; i < end; ++i) {
            const DupViewRow& vr = g_dupRows[i];
            const auto& g = g_fi.dup.groups[vr.group];
            float ry = y + (i - g_fi.dupScroll) * rowH;
            RF row = R(listX + 1.f, ry, listW - 2.f, rowH);
            if (vr.file < 0) {
                Fill(row, C_ALT);
                if (i == g_fi.dupSel) { Fill(row, C_SELFILL); Fill(R(row.left, row.top, 3.f, rowH), C_SELLINE); }
                wstring hdr = wstring(g.expanded ? L"▾  " : L"▸  ") + std::to_wstring(g.files.size()) + L" copies · " +
                              fxp::findit::FormatSize(g.size) + L" each · " + fxp::findit::FormatSize(g.wasted) + L" wasted";
                Txt(hdr, R(listX + 10.f, ry + 5.f, listW - 20.f, 18.f), C_TEXT, fB);
                AddHit(row, H_FINDIT_DUP_ROW, i);
            } else {
                const auto& f = g.files[vr.file];
                if (i == g_fi.dupSel) { Fill(row, C_SELFILL); Fill(R(row.left, row.top, 3.f, rowH), C_SELLINE); }
                RF box = R(listX + 26.f, ry + 6.f, 14.f, 14.f);
                Stroke(box, f.checked ? C_SELLINE : C_LINE, 2.f, 1.2f);
                if (f.checked) Fill(R(box.left + 3.f, box.top + 3.f, 8.f, 8.f), C_SELLINE, 1.f);
                float nameW = listW * 0.26f;
                float modW = 128.f;
                float foldX = listX + 50.f + nameW;
                float foldW = std::max(80.f, listX + listW - modW - foldX - 70.f);
                DrawFindItThumb(f.path, false, 32, R(listX + 46.f, ry + 5.f, 16.f, 16.f));
                Txt(f.name, R(listX + 68.f, ry + 5.f, nameW - 26.f, 18.f), f.checked ? C_WARN : C_TEXT, fL);
                Txt(f.folder, R(foldX, ry + 5.f, foldW, 18.f), C_DIM, fL);
                Txt(fxp::findit::FormatTimestamp(f.modified), R(foldX + foldW, ry + 5.f, modW - 8.f, 18.f), C_DIM, fR);
                Txt(f.checked ? L"remove" : L"keep", R(listX + listW - 66.f, ry + 5.f, 58.f, 18.f), f.checked ? C_WARN : C_OK, fR);
                AddHit(row, H_FINDIT_DUP_ROW, i);
                AddHit(R(listX + 20.f, ry, 26.f, rowH), H_FINDIT_DUP_CHECK, i);
            }
        }
    }

    // Actions
    y = py + ph - footerH - actionH + 4.f;
    cx = listX;
    {
        bool canAct = !g_fi.dup.groups.empty() && !g_fi.dupFilterScanning && g_fi.dupActionPending == 0 && DupCheckedTotal() > 0;
        drawPill(L"Recycle selected", true, H_FINDIT_DUP_RECYCLE, 0, canAct);
        drawPill(L"Hard-link selected", false, H_FINDIT_DUP_LINK, 0, canAct);
        if (DupCheckedTotal() > 0) {
            wstring sel = std::to_wstring(DupCheckedTotal()) + L" selected · " + fxp::findit::FormatSize(DupCheckedBytes());
            Txt(sel, R(cx + 8.f, y + 4.f, 300.f, 18.f), C_DIM, fL);
        }
    }

    // Footer
    float fy = py + ph - footerH;
    Fill(R(px + 1.f, fy, pw - 2.f, 1.f), C_LINE);
    wstring left = g_fi.dupMessage;
    if (left.empty()) left = DupFilterStatusText();
    Txt(left, R(px + 16.f, fy + 8.f, pw - 32.f, 20.f), C_DIM, fL);
}

static void DrawDuplicatesPanel(float px, float py, float pw, float ph) {
    float y = py + 12.f;
    float cx = px + 16.f;
    auto drawPill = [&](const wstring& label, bool active, int hitKind, int aVal, bool enabled = true) {
        float w = TW(label, fL) + 20.f;
        RF r = R(cx, y, w, 24.f);
        Fill(r, active && enabled ? C_ACTIVE : C_ALT, 5.f);
        if (!(active && enabled)) Stroke(r, C_LINE, 5.f, 1.f);
        Txt(label, R(r.left + 10.f, r.top + 4.f, w - 16.f, 18.f), enabled ? C_TEXT : C_DIM, fL);
        if (enabled) AddHit(r, hitKind, aVal);
        cx += w + 6.f;
    };

    // ---- Header: title + mode toggle + close ----
    Txt(L"FindIt", R(cx, y + 1.f, 70.f, 24.f), C_TEXT, fB);
    cx += 70.f;
    drawPill(L"Search", false, H_FINDIT_MODE, 0);
    drawPill(L"Duplicates", true, H_FINDIT_MODE, 1);
    Txt(L"Space: tick    Enter / double-click: show in folder    Esc: close",
        R(cx + 10.f, y + 4.f, px + pw - 60.f - cx, 20.f), C_DIM, fL);
    RF closeBtn = R(px + pw - 38.f, y - 2.f, 26.f, 24.f);
    Fill(closeBtn, C_ALT, 4.f);
    Txt(L"✕", R(closeBtn.left + 7.f, closeBtn.top + 3.f, 16.f, 18.f), C_DIM, fL);
    AddHit(closeBtn, H_FINDIT_CLOSE);
    g_fi.viewBtnRight = closeBtn.left - 8.f;
    DrawFindItViewButton(g_fi.viewBtnRight, y - 2.f);

    // ---- Scope + Scan ----
    y += 36.f;
    cx = px + 16.f;
    Txt(L"Scope:", R(cx, y + 4.f, 48.f, 18.f), C_DIM, fL);
    cx += 48.f;
    drawPill(L"Current Folder", g_fi.scopeMode == 1, H_FINDIT_SCOPE, 1);
    drawPill(L"Current Drive", g_fi.scopeMode == 2, H_FINDIT_SCOPE, 2);
    drawPill(L"All Drives", g_fi.scopeMode == 0, H_FINDIT_SCOPE, 0);
    cx += 12.f;
    if (g_fi.dupScanning) drawPill(L"Cancel", true, H_FINDIT_DUP_SCAN, 0);
    else drawPill(L"Scan", true, H_FINDIT_DUP_SCAN, 0, g_fi.dupActionPending == 0);

    // ---- Progress / status ----
    y += 32.f;
    float listX = px + 16.f;
    float listW = pw - 32.f;
    {
        wstring line;
        if (g_fi.dupScanning) {
            const auto& p = g_fi.dupProgress;
            line = DupStageLabel(p.stage);
            if (p.stageTotal > 0) line += L"   " + fxp::findit::FormatCount(p.stageDone) + L" / " + fxp::findit::FormatCount(p.stageTotal);
            line += L"   ·   hashed " + fxp::findit::FormatSize(p.bytesHashed);
            line += L"   ·   cloud skipped " + std::to_wstring(p.cloudSkipped);
            line += L"   ·   hard links skipped " + std::to_wstring(p.hardlinksSkipped);
        } else if (g_fi.dupHasResults) {
            const auto& st = g_fi.dup.stats;
            if (g_fi.dup.cancelled) {
                line = L"Scan cancelled.";
            } else {
                line = fxp::findit::FormatCount(st.groups) + (st.groups == 1 ? L" duplicate group, " : L" duplicate groups, ") +
                       fxp::findit::FormatSize(st.wastedBytes) + L" wasted   ·   " +
                       fxp::findit::FormatCount(st.filesInScope) + L" files scanned   ·   cloud skipped " +
                       std::to_wstring(st.cloudSkipped) + L"   ·   hard links skipped " +
                       std::to_wstring(st.hardlinksSkipped) + L"   ·   " +
                       std::to_wstring(st.durationMs) + L" ms";
                if (!g_fi.dupScanScope.empty()) line += L"   ·   " + g_fi.dupScanScope;
            }
        } else {
            wstring scoped = FindItScopeForQuery();
            line = L"Press Scan to find exact duplicate files in " + (scoped.empty() ? wstring(L"all indexed drives") : scoped) + L".";
        }
        Txt(line, R(listX, y, listW, 20.f), g_fi.dupScanning ? C_WARN : C_DIM, fL);
        RF bar = R(listX, y + 21.f, listW, 4.f);
        Fill(bar, C_ALT, 2.f);
        if (g_fi.dupScanning && g_fi.dupProgress.stageTotal > 0) {
            float frac = std::clamp((float)g_fi.dupProgress.stageDone / (float)g_fi.dupProgress.stageTotal, 0.f, 1.f);
            if (frac > 0.f) Fill(R(bar.left, bar.top, listW * frac, 4.f), C_SELLINE, 2.f);
        } else if (g_fi.dupHasResults && !g_fi.dup.cancelled) {
            Fill(bar, C_SELLINE, 2.f);
        }
    }

    // ---- Keep helpers ----
    y += 32.f;
    cx = listX;
    {
        bool haveGroups = !g_fi.dup.groups.empty() && !g_fi.dupScanning && g_fi.dupActionPending == 0;
        const wchar_t* labels[3] = { L"Keep newest", L"Keep oldest", L"Keep shortest path" };
        for (int m = 0; m < 3; ++m) drawPill(labels[m], false, H_FINDIT_DUP_KEEP, m, haveGroups);
        if (haveGroups) {
            Txt(L"Checked copies are the ones recycled or hard-linked; one copy per group always stays.",
                R(cx + 8.f, y + 4.f, px + pw - 16.f - cx - 8.f, 18.f), C_DIM, fL);
        }
    }

    // ---- List ----
    y += 32.f;
    float actionH = 36.f;
    float footerH = 34.f;
    float listH = std::max(60.f, (py + ph - footerH - actionH - 8.f) - y);
    const float rowH = 26.f;
    g_fi.dupVisibleRows = std::max(1, (int)(listH / rowH));
    DupRebuildRows();

    RF listRect = R(listX, y, listW, listH);
    Fill(listRect, C_APP, 4.f);
    Stroke(listRect, C_LINE, 4.f, 1.f);

    if (g_fi.view != fxp::findit::FIV_DETAILS) {
        BuildFindItDisp();
        if (g_dupRows.empty()) {
            wstring msg = g_fi.dupScanning ? L"Scanning..." : (g_fi.dupHasResults ? L"No duplicate files found." : L"");
            if (!msg.empty()) Txt(msg, R(listX + 16.f, y + 18.f, listW - 32.f, 24.f), C_DIM, fL);
            g_fiLayoutValid = false;
        } else {
            DrawFindItAltView(listRect, true);
        }
    } else if (g_dupRows.empty()) {
        g_fiLayoutValid = false;
        wstring msg = g_fi.dupScanning ? L"Scanning..." : (g_fi.dupHasResults ? L"No duplicate files found." : L"");
        if (!msg.empty()) Txt(msg, R(listX + 16.f, y + 18.f, listW - 32.f, 24.f), C_DIM, fL);
    } else {
        int n = (int)g_dupRows.size();
        int end = std::min(n, g_fi.dupScroll + g_fi.dupVisibleRows);
        for (int i = g_fi.dupScroll; i < end; ++i) {
            const DupViewRow& vr = g_dupRows[i];
            const auto& g = g_fi.dup.groups[vr.group];
            float ry = y + (i - g_fi.dupScroll) * rowH;
            RF row = R(listX + 1.f, ry, listW - 2.f, rowH);
            if (vr.file < 0) {
                Fill(row, C_ALT);
                if (i == g_fi.dupSel) {
                    Fill(row, C_SELFILL);
                    Fill(R(row.left, row.top, 3.f, rowH), C_SELLINE);
                }
                wstring hdr = wstring(g.expanded ? L"▾  " : L"▸  ") + std::to_wstring(g.files.size()) + L" copies · " +
                              fxp::findit::FormatSize(g.size) + L" each · " + fxp::findit::FormatSize(g.wasted) + L" wasted";
                Txt(hdr, R(listX + 10.f, ry + 5.f, listW - 20.f, 18.f), C_TEXT, fB);
                AddHit(row, H_FINDIT_DUP_ROW, i);
            } else {
                const auto& f = g.files[vr.file];
                if (i == g_fi.dupSel) {
                    Fill(row, C_SELFILL);
                    Fill(R(row.left, row.top, 3.f, rowH), C_SELLINE);
                }
                RF box = R(listX + 26.f, ry + 6.f, 14.f, 14.f);
                Stroke(box, f.checked ? C_SELLINE : C_LINE, 2.f, 1.2f);
                if (f.checked) Fill(R(box.left + 3.f, box.top + 3.f, 8.f, 8.f), C_SELLINE, 1.f);
                float nameW = listW * 0.26f;
                float modW = 128.f;
                float foldX = listX + 50.f + nameW;
                float foldW = std::max(80.f, listX + listW - modW - foldX - 70.f);
                DrawFindItThumb(f.path, false, 32, R(listX + 46.f, ry + 5.f, 16.f, 16.f));
                Txt(f.name, R(listX + 68.f, ry + 5.f, nameW - 26.f, 18.f), f.checked ? C_WARN : C_TEXT, fL);
                Txt(f.folder, R(foldX, ry + 5.f, foldW, 18.f), C_DIM, fL);
                Txt(fxp::findit::FormatTimestamp(f.modified), R(foldX + foldW, ry + 5.f, modW - 8.f, 18.f), C_DIM, fR);
                Txt(f.checked ? L"remove" : L"keep", R(listX + listW - 66.f, ry + 5.f, 58.f, 18.f), f.checked ? C_WARN : C_OK, fR);
                AddHit(row, H_FINDIT_DUP_ROW, i);
                AddHit(R(listX + 20.f, ry, 26.f, rowH), H_FINDIT_DUP_CHECK, i);
            }
        }
    }

    // ---- Action buttons ----
    y = py + ph - footerH - actionH + 4.f;
    cx = listX;
    {
        bool canAct = !g_fi.dup.groups.empty() && !g_fi.dupScanning && g_fi.dupActionPending == 0 && DupCheckedTotal() > 0;
        drawPill(L"Recycle selected", true, H_FINDIT_DUP_RECYCLE, 0, canAct);
        drawPill(L"Hard-link selected", false, H_FINDIT_DUP_LINK, 0, canAct);
        if (DupCheckedTotal() > 0) {
            wstring sel = std::to_wstring(DupCheckedTotal()) + L" selected · " + fxp::findit::FormatSize(DupCheckedBytes());
            Txt(sel, R(cx + 8.f, y + 4.f, 300.f, 18.f), C_DIM, fL);
        }
    }

    // ---- Footer ----
    float fy = py + ph - footerH;
    Fill(R(px + 1.f, fy, pw - 2.f, 1.f), C_LINE);
    wstring left = g_fi.dupMessage;
    if (left.empty()) {
        left = g_fi.status.state == L"indexing"
            ? (L"Indexing... " + fxp::findit::FormatCount(g_fi.status.files) + L" files")
            : (L"Index ready · " + fxp::findit::FormatCount(g_fi.status.files) + L" files");
    }
    Txt(left, R(px + 16.f, fy + 8.f, pw - 32.f, 20.f), C_DIM, fL);
    DrawFindItViewMenu(px, py, pw, ph);
}

static void DrawFindItPanel(float W, float H) {
    if (!g_fi.open) return;
    if (g_fi.mode == 1) {
        Fill(R(0, 0, W, H), 0x000000, 0, 0.56f);
        float dpw = std::clamp(W * 0.84f, 540.f, 1140.f);
        float dph = std::clamp(H * 0.82f, 380.f, 700.f);
        float dpx = (W - dpw) * 0.5f;
        float dpy = (H - dph) * 0.5f;
        RF dpanel = R(dpx, dpy, dpw, dph);
        Fill(dpanel, C_PANEL, 8.f);
        Stroke(dpanel, C_LINE, 8.f, 1.2f);
        AddHit(dpanel, H_FINDIT_BG);
        DrawDuplicatesPanel(dpx, dpy, dpw, dph);
        return;
    }

    // Dimmed backdrop behind the overlay
    Fill(R(0, 0, W, H), 0x000000, 0, 0.56f);

    float pw = std::clamp(W * 0.84f, 540.f, 1140.f);
    float ph = std::clamp(H * 0.82f, 380.f, 700.f);
    float px = (W - pw) * 0.5f;
    float py = (H - ph) * 0.5f;

    RF panel = R(px, py, pw, ph);
    Fill(panel, C_PANEL, 8.f);
    Stroke(panel, C_LINE, 8.f, 1.2f);
    AddHit(panel, H_FINDIT_BG);

    // ---- Header ----
    float y = py + 12.f;
    Txt(L"FindIt", R(px + 16.f, y, 60.f, 24.f), C_TEXT, fB);
    {
        float mx = px + 86.f;
        auto modePill = [&](const wchar_t* label, bool active, int m) {
            float w = TW(label, fL) + 20.f;
            RF r = R(mx, y - 2.f, w, 24.f);
            Fill(r, active ? C_ACTIVE : C_ALT, 5.f);
            if (!active) Stroke(r, C_LINE, 5.f, 1.f);
            Txt(label, R(r.left + 10.f, r.top + 4.f, w - 16.f, 18.f), C_TEXT, fL);
            AddHit(r, H_FINDIT_MODE, m);
            mx += w + 6.f;
        };
        modePill(L"Search", !g_fi.dupFilter, 0);
        modePill(L"Duplicates", g_fi.dupFilter, 1);
    }

    RF closeBtn = R(px + pw - 38.f, y - 2.f, 26.f, 24.f);
    Fill(closeBtn, C_ALT, 4.f);
    Txt(L"✕", R(closeBtn.left + 7.f, closeBtn.top + 3.f, 16.f, 18.f), C_DIM, fL);
    AddHit(closeBtn, H_FINDIT_CLOSE);
    g_fi.viewBtnRight = closeBtn.left - 8.f;
    float viewLeft = DrawFindItViewButton(g_fi.viewBtnRight, y - 2.f);
    Txt(g_fi.dupFilter ? L"Space: tick    Enter: show in folder    Esc: close"
                       : L"Enter: Open   Shift+Enter: Reveal   Ctrl+Enter: Other pane   Tab: Scope   Esc: Close",
        R(px + 290.f, y + 2.f, viewLeft - 10.f - (px + 290.f), 20.f), C_DIM, fR);

    // ---- Query Input ----
    y += 32.f;
    RF inputBox = R(px + 16.f, y, pw - 32.f, 34.f);
    Fill(inputBox, C_APP, 6.f);
    Stroke(inputBox, C_SELLINE, 6.f, 1.2f);
    AddHit(inputBox, H_FINDIT_INPUT);

    if (g_fi.query.empty()) {
        Txt(L"Search files...  (*.rs  ext:cpp,h  size:>1mb  date:7d  !target)",
            R(inputBox.left + 12.f, inputBox.top + 8.f, inputBox.right - inputBox.left - 44.f, 20.f),
            C_FILE, fL);
    } else {
        if (g_fi.selAll) {
            float tw = std::min(TW(g_fi.query, fL), inputBox.right - inputBox.left - 50.f);
            Fill(R(inputBox.left + 10.f, inputBox.top + 6.f, tw + 4.f, 22.f), C_SELFILL, 3.f);
        }
        wstring disp = g_fi.selAll ? g_fi.query : (g_fi.query + L"|");
        Txt(disp, R(inputBox.left + 12.f, inputBox.top + 8.f, inputBox.right - inputBox.left - 44.f, 20.f),
            C_TEXT, fL);

        RF clearBtn = R(inputBox.right - 28.f, inputBox.top + 5.f, 22.f, 24.f);
        Txt(L"✕", R(clearBtn.left + 5.f, clearBtn.top + 3.f, 16.f, 18.f), C_DIM, fL);
        AddHit(clearBtn, H_FINDIT_CLEAR);
    }

    // ---- Scope & Filter Pills ----
    y += 42.f;
    float cx = px + 16.f;
    auto drawPill = [&](const wstring& label, bool active, int hitKind, int aVal) {
        float w = TW(label, fL) + 20.f;
        RF r = R(cx, y, w, 24.f);
        Fill(r, active ? C_ACTIVE : C_ALT, 5.f);
        if (!active) Stroke(r, C_LINE, 5.f, 1.f);
        Txt(label, R(r.left + 10.f, r.top + 4.f, w - 16.f, 18.f), C_TEXT, fL);
        AddHit(r, hitKind, aVal);
        cx += w + 6.f;
    };

    Txt(L"Scope:", R(cx, y + 4.f, 48.f, 18.f), C_DIM, fL);
    cx += 48.f;
    drawPill(L"All Drives", g_fi.scopeMode == 0, H_FINDIT_SCOPE, 0);
    drawPill(L"Current Folder", g_fi.scopeMode == 1, H_FINDIT_SCOPE, 1);
    drawPill(L"Current Drive", g_fi.scopeMode == 2, H_FINDIT_SCOPE, 2);

    cx += 14.f;
    Txt(L"Type:", R(cx, y + 4.f, 42.f, 18.f), C_DIM, fL);
    cx += 42.f;
    drawPill(L"All", g_fi.typeMode == 0, H_FINDIT_TYPE, 0);
    drawPill(L"Files", g_fi.typeMode == 1, H_FINDIT_TYPE, 1);
    drawPill(L"Folders", g_fi.typeMode == 2, H_FINDIT_TYPE, 2);

    // Relevance reset pill on right
    {
        wstring rLabel = g_fi.sortCol == 0 ? (g_fi.sortDesc ? L"Sort: Relevance ▼" : L"Sort: Relevance ▲")
                                           : L"Sort: Relevance";
        float rw = TW(rLabel, fL) + 18.f;
        RF rr = R(px + pw - 16.f - rw, y, rw, 24.f);
        Fill(rr, g_fi.sortCol == 0 ? C_SELFILL : C_ALT, 5.f);
        Stroke(rr, g_fi.sortCol == 0 ? C_SELLINE : C_LINE, 5.f, 1.f);
        Txt(rLabel, R(rr.left + 9.f, rr.top + 4.f, rw - 14.f, 18.f), C_TEXT, fL);
        AddHit(rr, H_FINDIT_COL, 0);
    }

    if (g_fi.dupFilter) {
        DrawFindItDupFilterBody(px, py, pw, ph, y);
        DrawFindItViewMenu(px, py, pw, ph);
        return;
    }

    // ---- Column Headers ----
    y += 32.f;
    float listX = px + 16.f;
    float listW = pw - 32.f;
    float wName = listW * 0.29f;
    float wSize = 86.f;
    float wMod  = 128.f;
    float wFold = std::max(120.f, listW - wName - wSize - wMod);

    RF hdr = R(listX, y, listW, 24.f);
    const bool detailsView = g_fi.view == fxp::findit::FIV_DETAILS;
    if (detailsView) {
    Fill(hdr, C_APP, 4.f);
    Stroke(hdr, C_LINE, 4.f, 1.f);
    }

    auto colLabel = [&](const wchar_t* title, int colId) -> wstring {
        wstring s = title;
        if (g_fi.sortCol == colId) s += (g_fi.sortDesc ? L" ▼" : L" ▲");
        return s;
    };

    RF cName = R(listX, y, wName, 24.f);
    RF cFold = R(listX + wName, y, wFold, 24.f);
    RF cSize = R(listX + wName + wFold, y, wSize, 24.f);
    RF cMod  = R(listX + wName + wFold + wSize, y, wMod, 24.f);
    if (detailsView) {

    Txt(colLabel(L"Name", 1),     R(cName.left + 30.f, y + 4.f, wName - 34.f, 18.f), g_fi.sortCol == 1 ? C_TEXT : C_DIM, fB);
    Txt(colLabel(L"Folder", 2),   R(cFold.left + 6.f, y + 4.f, wFold - 12.f, 18.f), g_fi.sortCol == 2 ? C_TEXT : C_DIM, fB);
    Txt(colLabel(L"Size", 3),     R(cSize.left + 4.f, y + 4.f, wSize - 10.f, 18.f), g_fi.sortCol == 3 ? C_TEXT : C_DIM, fR);
    Txt(colLabel(L"Modified", 4), R(cMod.left + 4.f,  y + 4.f, wMod - 12.f,  18.f), g_fi.sortCol == 4 ? C_TEXT : C_DIM, fR);

    AddHit(cName, H_FINDIT_COL, 1);
    AddHit(cFold, H_FINDIT_COL, 2);
    AddHit(cSize, H_FINDIT_COL, 3);
    AddHit(cMod,  H_FINDIT_COL, 4);
    }

    // ---- Results List ----
    y += detailsView ? 28.f : 4.f;
    float footerH = 34.f;
    float listH = std::max(80.f, (py + ph - footerH - 8.f) - y);
    const float rowH = 26.f;
    g_fi.visibleRows = std::max(1, (int)(listH / rowH));
    FindItClampScroll();

    RF listRect = R(listX, y, listW, listH);
    Fill(listRect, C_APP, 4.f);
    Stroke(listRect, C_LINE, 4.f, 1.f);

    if (!g_fi.status.available && !g_findit.IsRunning()) {
        Txt(L"FindIt sidecar (bin\\findit.exe) not found. Run build.bat to build it.",
            R(listX + 16.f, y + 18.f, listW - 32.f, 24.f), C_WARN, fL);
    } else if (g_fi.query.empty() && g_fi.typeMode == 0) {
        Txt(L"Start typing to search across indexed drives.",
            R(listX + 16.f, y + 18.f, listW - 32.f, 24.f), C_DIM, fL);
    } else if (g_fi.searching && g_fi.results.hits.empty()) {
        Txt(L"Searching...", R(listX + 16.f, y + 18.f, listW - 32.f, 24.f), C_DIM, fL);
    } else if (g_fi.results.hits.empty()) {
        Txt(L"No matching files.", R(listX + 16.f, y + 18.f, listW - 32.f, 24.f), C_DIM, fL);
    } else if (g_fi.view != fxp::findit::FIV_DETAILS) {
        BuildFindItDisp();
        DrawFindItAltView(listRect, false);
    } else {
        int n = (int)g_fi.results.hits.size();
        int end = std::min(n, g_fi.scroll + g_fi.visibleRows);
        for (int i = g_fi.scroll; i < end; ++i) {
            const auto& hit = g_fi.results.hits[i];
            float ry = y + (i - g_fi.scroll) * rowH;
            RF row = R(listX + 1.f, ry, listW - 2.f, rowH);
            if (i == g_fi.sel) {
                Fill(row, C_SELFILL);
                Fill(R(row.left, row.top, 3.f, rowH), C_SELLINE);
            } else if ((i & 1) == 1) {
                Fill(row, C_ALT);
            }

            UINT32 nameCol = hit.isDir ? C_FOLDER : C_TEXT;
            DrawFindItThumb(hit.path, hit.isDir, 32, R(cName.left + 8.f, ry + 5.f, 16.f, 16.f));
            Txt(hit.name, R(cName.left + 30.f, ry + 5.f, wName - 36.f, 18.f), nameCol, fL);
            Txt(hit.folder, R(cFold.left + 6.f, ry + 5.f, wFold - 12.f, 18.f), C_DIM, fL);
            Txt(fxp::findit::FormatSize(hit.size, hit.isDir),
                R(cSize.left + 4.f, ry + 5.f, wSize - 10.f, 18.f), C_DIM, fR);
            Txt(fxp::findit::FormatTimestamp(hit.modified),
                R(cMod.left + 4.f, ry + 5.f, wMod - 12.f, 18.f), C_DIM, fR);

            AddHit(row, H_FINDIT_ROW, i);
        }
    }

    // ---- Status Footer ----
    float fy = py + ph - footerH;
    Fill(R(px + 1.f, fy, pw - 2.f, 1.f), C_LINE);

    wstring leftStatus;
    if (g_fi.searching) {
        leftStatus = L"Searching...";
    } else if (!g_fi.results.hits.empty()) {
        if (g_fi.results.truncated) {
            leftStatus = L"Showing " + std::to_wstring(g_fi.results.hits.size()) + L" of " +
                         fxp::findit::FormatCount(g_fi.results.total) + L" matches · " +
                         std::to_wstring(g_fi.results.durationMs) + L" ms";
        } else {
            leftStatus = fxp::findit::FormatCount(g_fi.results.total) +
                         (g_fi.results.total == 1 ? L" match · " : L" matches · ") +
                         std::to_wstring(g_fi.results.durationMs) + L" ms";
        }
    } else {
        wstring scoped = FindItScopeForQuery();
        leftStatus = scoped.empty() ? L"Scope: All indexed drives" : (L"Scope: " + scoped);
    }
    Txt(leftStatus, R(px + 16.f, fy + 8.f, pw * 0.48f, 20.f), C_DIM, fL);

    wstring rightStatus;
    if (!g_fi.status.available && !g_findit.IsRunning()) {
        rightStatus = L"Index: Unavailable";
    } else if (g_fi.status.state == L"indexing") {
        rightStatus = L"Indexing... " + fxp::findit::FormatCount(g_fi.status.files) + L" files";
    } else {
        rightStatus = L"Ready · " + fxp::findit::FormatCount(g_fi.status.files) + L" files";
        if (!g_fi.status.method.empty()) rightStatus += L" (" + g_fi.status.method + L")";
    }

    RF reindexBtn = R(px + pw - 86.f, fy + 5.f, 70.f, 24.f);
    Fill(reindexBtn, C_ALT, 4.f);
    Stroke(reindexBtn, C_LINE, 4.f, 1.f);
    Txt(L"Reindex", R(reindexBtn.left + 10.f, reindexBtn.top + 4.f, 56.f, 18.f), C_TEXT, fL);
    AddHit(reindexBtn, H_FINDIT_REINDEX);

    Txt(rightStatus, R(px + pw * 0.48f, fy + 8.f, pw * 0.52f - 96.f, 20.f),
        g_fi.status.state == L"indexing" ? C_WARN : C_OK, fR);
    DrawFindItViewMenu(px, py, pw, ph);
}

static bool HandleFindItClick(const Hit* h, bool dbl) {
    if (!g_fi.open) return false;
    if (!h || h->kind < H_FINDIT_BG) {
        CloseFindItPanel();
        return true;
    }
    if (g_fi.viewMenu && h->kind != H_FINDIT_VIEW_ITEM && h->kind != H_FINDIT_VIEW) {
        g_fi.viewMenu = false;
        if (h->kind == H_FINDIT_BG) return true;
    }
    if (h->kind == H_FINDIT_VIEW) { g_fi.viewMenu = !g_fi.viewMenu; return true; }
    if (h->kind == H_FINDIT_VIEW_ITEM) { SetFindItView(h->a); return true; }
    if (h->kind == H_FINDIT_MODE) {
        g_fi.viewMenu = false;
        if (g_fi.mode == 0) {
            if (h->a == 1) OnFindItDuplicatesButtonInSearch();
            else if (g_fi.dupFilter) DupFilterOff(true);
        } else if (h->a == 0) {
            g_fi.mode = 0;
            if (g_fi.dupScanning) { g_findit.RequestDuplicatesCancel(); g_fi.dupScanning = false; }
            if (!g_fi.query.empty()) DispatchFindItQuery();
        }
        return true;
    }
    if (h->kind == H_FINDIT_ITEM || h->kind == H_FINDIT_ITEM_CHECK) {
        int item = h->a;
        if (item < 0 || item >= (int)g_fiDisp.size()) return true;
        const FiDisp d = g_fiDisp[item];
        FindItCurSel() = item;
        if (FindItShowingDupes()) {
            if (h->kind == H_FINDIT_ITEM_CHECK || (dbl && d.header)) DupToggleRow(d.dupRow);
            else if (dbl) DupRevealRow(d.dupRow);
        } else if (dbl) {
            bool ctrl = GetKeyState(VK_CONTROL) < 0;
            bool shift = GetKeyState(VK_SHIFT) < 0;
            FindItActivateHit(d.hit, ctrl, shift);
        }
        return true;
    }
    if (g_fi.mode == 0 && g_fi.dupFilter) {
        switch (h->kind) {
            case H_FINDIT_CLOSE: CloseFindItPanel(); return true;
            case H_FINDIT_DUP_FILTER: DupFilterOff(true); return true;
            case H_FINDIT_DUP_FILTER_CANCEL: CancelDupFilterScan(); return true;
            case H_FINDIT_DUP_KEEP: {
                auto mode = h->a == 1 ? fxp::findit::DupeKeepMode::Oldest
                          : h->a == 2 ? fxp::findit::DupeKeepMode::ShortestPath
                                      : fxp::findit::DupeKeepMode::Newest;
                fxp::findit::DupeAutoSelect(g_fi.dup.groups, mode);
                g_fi.dupMessage.clear();
                return true;
            }
            case H_FINDIT_DUP_ROW:
                g_fi.dupSel = h->a;
                if (dbl) {
                    if (h->a >= 0 && h->a < (int)g_dupRows.size() && g_dupRows[h->a].file < 0) DupToggleRow(h->a);
                    else DupRevealRow(h->a);
                }
                return true;
            case H_FINDIT_DUP_CHECK:
                g_fi.dupSel = h->a;
                DupToggleRow(h->a);
                return true;
            case H_FINDIT_DUP_RECYCLE: DupRecycleSelected(); return true;
            case H_FINDIT_DUP_LINK: DupHardlinkSelected(); return true;
            case H_FINDIT_CLEAR:
                DupFilterOff(true);
                g_fi.query.clear();
                g_fi.selAll = false;
                DispatchFindItQuery();
                return true;
            default:
                return true;   // scope / type changes wait until the filter is off
        }
    }
    if (g_fi.mode == 1) {
        switch (h->kind) {
            case H_FINDIT_CLOSE:
                CloseFindItPanel();
                return true;
            case H_FINDIT_SCOPE:
                if (g_fi.scopeMode != h->a) {
                    g_fi.scopeMode = h->a;
                    if (!g_fi.dupScanning) StartDuplicateScan();
                }
                return true;
            case H_FINDIT_DUP_SCAN:
                if (g_fi.dupScanning) CancelDuplicateScan();
                else StartDuplicateScan();
                return true;
            case H_FINDIT_DUP_KEEP: {
                auto mode = h->a == 1 ? fxp::findit::DupeKeepMode::Oldest
                          : h->a == 2 ? fxp::findit::DupeKeepMode::ShortestPath
                                      : fxp::findit::DupeKeepMode::Newest;
                fxp::findit::DupeAutoSelect(g_fi.dup.groups, mode);
                g_fi.dupMessage.clear();
                return true;
            }
            case H_FINDIT_DUP_ROW:
                g_fi.dupSel = h->a;
                if (dbl) {
                    if (h->a >= 0 && h->a < (int)g_dupRows.size() && g_dupRows[h->a].file < 0) DupToggleRow(h->a);
                    else DupRevealRow(h->a);
                }
                return true;
            case H_FINDIT_DUP_CHECK:
                g_fi.dupSel = h->a;
                DupToggleRow(h->a);
                return true;
            case H_FINDIT_DUP_RECYCLE:
                DupRecycleSelected();
                return true;
            case H_FINDIT_DUP_LINK:
                DupHardlinkSelected();
                return true;
            default:
                return true;
        }
    }
    switch (h->kind) {
        case H_FINDIT_CLOSE:
            CloseFindItPanel();
            return true;
        case H_FINDIT_CLEAR:
            g_fi.query.clear();
            g_fi.selAll = false;
            DispatchFindItQuery();
            return true;
        case H_FINDIT_SCOPE:
            g_fi.scopeMode = h->a;
            DispatchFindItQuery();
            return true;
        case H_FINDIT_TYPE:
            g_fi.typeMode = h->a;
            DispatchFindItQuery();
            return true;
        case H_FINDIT_COL:
            if (g_fi.sortCol == h->a) g_fi.sortDesc = !g_fi.sortDesc;
            else { g_fi.sortCol = h->a; g_fi.sortDesc = (h->a == 0 || h->a == 3 || h->a == 4); }
            DispatchFindItQuery();
            return true;
        case H_FINDIT_ROW:
            g_fi.sel = h->a;
            if (dbl) {
                bool ctrl = GetKeyState(VK_CONTROL) < 0;
                bool shift = GetKeyState(VK_SHIFT) < 0;
                FindItActivateHit(h->a, ctrl, shift);
            }
            return true;
        case H_FINDIT_REINDEX:
            EnsureFindItStarted();
            g_findit.RequestIndex();
            g_fi.status = g_findit.GetStatus();
            return true;
        default:
            return true;
    }
}

// Keyboard navigation for the icon / list / tiles / content views. Returns false if the key is not a navigation key.
static bool FindItAltViewNavKey(WPARAM vk) {
    using namespace fxp::findit;
    if (g_fi.view == FIV_DETAILS) return false;
    bool nav = vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN || vk == VK_HOME || vk == VK_END || vk == VK_PRIOR || vk == VK_NEXT;
    if (!nav) return false;
    if (FindItShowingDupes()) DupRebuildRows();
    BuildFindItDisp();
    int n = (int)g_fiDisp.size();
    if (n == 0) return true;
    int& sel = FindItCurSel();
    sel = std::clamp(sel, 0, n - 1);
    bool list = g_fi.view == FIV_LIST;
    int dir = -1;
    if (vk == VK_LEFT) dir = list ? 2 : 0;
    else if (vk == VK_RIGHT) dir = list ? 3 : 1;
    else if (vk == VK_UP) dir = list ? 0 : 2;
    else if (vk == VK_DOWN) dir = list ? 1 : 3;
    if (dir >= 0) {
        if (g_fiLayoutValid) sel = FindItMoveSelection(g_fiLayout, sel, dir);
    } else if (vk == VK_HOME) sel = 0;
    else if (vk == VK_END) sel = n - 1;
    else if (vk == VK_NEXT || vk == VK_PRIOR) {
        for (int i = 0; i < 3 && g_fiLayoutValid; ++i) sel = FindItMoveSelection(g_fiLayout, sel, vk == VK_NEXT ? 3 : 2);
    }
    sel = std::clamp(sel, 0, n - 1);
    FindItEnsureSelVisible();
    return true;
}

static bool HandleFindItKey(WPARAM vk, bool ctrl, bool shift) {
    if (!g_fi.open) return false;

    if (vk == VK_ESCAPE) {
        if (g_fi.viewMenu) { g_fi.viewMenu = false; return true; }
        if (g_fi.mode == 0 && g_fi.dupFilter) { DupFilterOff(true); return true; }
        CloseFindItPanel();
        return true;
    }
    if (ctrl && shift && ((vk >= '1' && vk <= '8') || (vk >= VK_NUMPAD1 && vk <= VK_NUMPAD8))) {
        int v = (vk >= VK_NUMPAD1 && vk <= VK_NUMPAD8) ? (int)(vk - VK_NUMPAD1) : (int)(vk - '1');
        SetFindItView(v);
        return true;
    }
    if (g_fi.mode == 0 && g_fi.dupFilter) {
        int n = (int)g_dupRows.size();
        bool alt = g_fi.view != fxp::findit::FIV_DETAILS;
        if (alt && FindItAltViewNavKey(vk)) return true;
        int vis = std::max(1, g_fi.dupVisibleRows);
        if (!alt && vk == VK_DOWN) g_fi.dupSel++;
        else if (!alt && vk == VK_UP) g_fi.dupSel--;
        else if (!alt && vk == VK_NEXT) g_fi.dupSel += std::max(1, vis - 1);
        else if (!alt && vk == VK_PRIOR) g_fi.dupSel -= std::max(1, vis - 1);
        else if (!alt && vk == VK_HOME) g_fi.dupSel = 0;
        else if (!alt && vk == VK_END) g_fi.dupSel = n - 1;
        else if (vk == VK_SPACE) { DupToggleRow(g_fi.dupSel); return true; }
        else if (vk == VK_RETURN) {
            if (g_fi.dupSel >= 0 && g_fi.dupSel < n && g_dupRows[g_fi.dupSel].file < 0) DupToggleRow(g_fi.dupSel);
            else if (!g_fi.dupFilterScanning) DupRevealRow(g_fi.dupSel);
            return true;
        }
        else if (vk == VK_BACK) {
            DupFilterOff(true);
            if (g_fi.selAll) { g_fi.query.clear(); g_fi.selAll = false; }
            else if (!g_fi.query.empty()) g_fi.query.pop_back();
            ScheduleFindItQuery();
            return true;
        }
        else return true;
        if (n > 0) g_fi.dupSel = std::clamp(g_fi.dupSel, 0, n - 1);
        DupRebuildRows();
        return true;
    }
    if (g_fi.mode == 1) {
        if (g_fi.view != fxp::findit::FIV_DETAILS && FindItAltViewNavKey(vk)) return true;
        int n = (int)g_dupRows.size();
        int vis = std::max(1, g_fi.dupVisibleRows);
        if (vk == VK_TAB) {
            g_fi.scopeMode = g_fi.scopeMode == 1 ? 2 : (g_fi.scopeMode == 2 ? 0 : 1);
            if (!g_fi.dupScanning) StartDuplicateScan();
            return true;
        }
        if (vk == VK_DOWN) g_fi.dupSel++;
        else if (vk == VK_UP) g_fi.dupSel--;
        else if (vk == VK_NEXT) g_fi.dupSel += std::max(1, vis - 1);
        else if (vk == VK_PRIOR) g_fi.dupSel -= std::max(1, vis - 1);
        else if (vk == VK_HOME) g_fi.dupSel = 0;
        else if (vk == VK_END) g_fi.dupSel = n - 1;
        else if (vk == VK_SPACE) { DupToggleRow(g_fi.dupSel); return true; }
        else if (vk == VK_LEFT || vk == VK_RIGHT) {
            if (g_fi.dupSel >= 0 && g_fi.dupSel < n) {
                const DupViewRow vr = g_dupRows[g_fi.dupSel];
                bool want = vk == VK_RIGHT;
                if (g_fi.dup.groups[vr.group].expanded != want) {
                    g_fi.dup.groups[vr.group].expanded = want;
                    DupRebuildRows();
                    for (int i = 0; i < (int)g_dupRows.size(); ++i)
                        if (g_dupRows[i].group == vr.group && g_dupRows[i].file < 0) { g_fi.dupSel = i; break; }
                }
            }
            DupRebuildRows();
            return true;
        }
        else if (vk == VK_RETURN) {
            if (g_fi.dupScanning) return true;
            if (n == 0) { StartDuplicateScan(); return true; }
            if (g_fi.dupSel >= 0 && g_fi.dupSel < n && g_dupRows[g_fi.dupSel].file < 0) DupToggleRow(g_fi.dupSel);
            else DupRevealRow(g_fi.dupSel);
            return true;
        }
        else if (vk == VK_F5) { if (!g_fi.dupScanning) StartDuplicateScan(); return true; }
        else return true;
        DupRebuildRows();
        return true;
    }
    if (vk == VK_TAB) {
        g_fi.scopeMode = g_fi.scopeMode == 1 ? 2 : (g_fi.scopeMode == 2 ? 0 : 1);  // folder -> drive -> all drives
        DispatchFindItQuery();
        return true;
    }
    if (g_fi.view != fxp::findit::FIV_DETAILS && FindItAltViewNavKey(vk)) return true;
    if (vk == VK_DOWN) { g_fi.sel++; FindItClampScroll(); return true; }
    if (vk == VK_UP) { g_fi.sel--; FindItClampScroll(); return true; }
    if (vk == VK_NEXT) { g_fi.sel += std::max(1, g_fi.visibleRows - 1); FindItClampScroll(); return true; }
    if (vk == VK_PRIOR) { g_fi.sel -= std::max(1, g_fi.visibleRows - 1); FindItClampScroll(); return true; }
    if (vk == VK_HOME && ctrl) { g_fi.sel = 0; FindItClampScroll(); return true; }
    if (vk == VK_END && ctrl) { g_fi.sel = (int)g_fi.results.hits.size() - 1; FindItClampScroll(); return true; }

    if (vk == VK_RETURN) {
        if (!g_fi.results.hits.empty()) {
            FindItActivateHit(g_fi.sel, ctrl, shift);
        } else {
            DispatchFindItQuery();
        }
        return true;
    }

    if (vk == VK_BACK) {
        if (g_fi.selAll) { g_fi.query.clear(); g_fi.selAll = false; }
        else if (!g_fi.query.empty()) g_fi.query.pop_back();
        ScheduleFindItQuery();
        return true;
    }

    if (ctrl && vk == 'A') { g_fi.selAll = true; return true; }
    if (ctrl && vk == 'C') {
        if (g_fi.selAll && !g_fi.query.empty()) {
            SetClipText(g_fi.query);
        } else if (g_fi.sel >= 0 && g_fi.sel < (int)g_fi.results.hits.size()) {
            SetClipText(g_fi.results.hits[g_fi.sel].path);
        }
        return true;
    }
    if (ctrl && vk == 'X') {
        if (!g_fi.query.empty()) {
            SetClipText(g_fi.query);
            g_fi.query.clear();
            g_fi.selAll = false;
            ScheduleFindItQuery();
        }
        return true;
    }
    if (ctrl && vk == 'V') {
        if (OpenClipboard(g_hwnd)) {
            if (HANDLE hc = GetClipboardData(CF_UNICODETEXT)) {
                if (auto* s = (const wchar_t*)GlobalLock(hc)) {
                    wstring add = s;
                    GlobalUnlock(hc);
                    add.erase(std::remove_if(add.begin(), add.end(),
                              [](wchar_t c) { return c == L'\r' || c == L'\n'; }), add.end());
                    if (g_fi.selAll) { g_fi.query.clear(); g_fi.selAll = false; }
                    g_fi.query += add;
                    ScheduleFindItQuery();
                }
            }
            CloseClipboard();
        }
        return true;
    }

    return true;
}

static bool HandleFindItChar(wchar_t c) {
    if (!g_fi.open) return false;
    if (g_fi.mode == 1) return true;
    if (c < 32 || c == 127) return true;
    if (GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_MENU) < 0) return true;
    if (g_fi.dupFilter) DupFilterOff(true);
    if (g_fi.selAll) { g_fi.query.clear(); g_fi.selAll = false; }
    g_fi.query += c;
    ScheduleFindItQuery();
    return true;
}

static bool HandleFindItWheel(short delta) {
    if (!g_fi.open) return false;
    int step = -(delta / WHEEL_DELTA) * 3;
    if (g_fi.view != fxp::findit::FIV_DETAILS && g_fiLayoutValid) {
        bool horiz = g_fi.view == fxp::findit::FIV_LIST;
        float len = horiz ? (g_fiListRect.right - g_fiListRect.left) : (g_fiListRect.bottom - g_fiListRect.top);
        float content = horiz ? g_fiLayout.contentW : g_fiLayout.contentH;
        float px = -(delta / (float)WHEEL_DELTA) * (horiz ? 210.f : 3.f * fxp::findit::FindItMetricsForView(g_fi.view).cellH / 2.f);
        FindItCurScroll() = std::clamp(FindItCurScroll() + px, 0.f, std::max(0.f, content - len + 2.f));
        return true;
    }
    if (g_fi.mode == 0 && g_fi.dupFilter) {
        int dn = (int)g_dupRows.size();
        int dvis = std::max(1, g_fi.dupVisibleRows);
        g_fi.dupScroll = std::clamp(g_fi.dupScroll + step, 0, std::max(0, dn - dvis));
        return true;
    }
    if (g_fi.mode == 1) {
        int dn = (int)g_dupRows.size();
        int dvis = std::max(1, g_fi.dupVisibleRows);
        g_fi.dupScroll = std::clamp(g_fi.dupScroll + step, 0, std::max(0, dn - dvis));
        return true;
    }
    int n = (int)g_fi.results.hits.size();
    int vis = std::max(1, g_fi.visibleRows);
    g_fi.scroll = std::clamp(g_fi.scroll + step, 0, std::max(0, n - vis));
    return true;
}
