// Offline and real-Win32 checks for right-click drag-and-drop Move/Copy menu.
#include "../src/main.cpp"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>

namespace fs = std::filesystem;

struct HdropDataObject : IDataObject {
    HGLOBAL hdrop = nullptr;
    ULONG refs = 1;
    explicit HdropDataObject(const vector<wstring>& paths) : hdrop(CollectionDropFiles(paths)) {}
    ~HdropDataObject() { if (hdrop) GlobalFree(hdrop); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_IDataObject) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --refs; if (r == 0) delete this; return r; }
    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* fmt, STGMEDIUM* med) override {
        if (!fmt || !med) return E_INVALIDARG;
        if (fmt->cfFormat != CF_HDROP || !(fmt->tymed & TYMED_HGLOBAL)) return DV_E_FORMATETC;
        SIZE_T sz = GlobalSize(hdrop);
        HGLOBAL copy = GlobalAlloc(GHND, sz);
        if (!copy) return E_OUTOFMEMORY;
        void* src = GlobalLock(hdrop);
        void* dst = GlobalLock(copy);
        if (!src || !dst) {
            if (src) GlobalUnlock(hdrop);
            if (dst) GlobalUnlock(copy);
            GlobalFree(copy);
            return E_OUTOFMEMORY;
        }
        memcpy(dst, src, sz);
        GlobalUnlock(copy);
        GlobalUnlock(hdrop);
        med->tymed = TYMED_HGLOBAL;
        med->hGlobal = copy;
        med->pUnkForRelease = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* fmt) override {
        if (!fmt) return E_INVALIDARG;
        return (fmt->cfFormat == CF_HDROP && (fmt->tymed & TYMED_HGLOBAL)) ? S_OK : DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD, IEnumFORMATETC**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }
};

static POINTL DipToScreen(HWND hwnd, float dx, float dy) {
    UINT dpi = GetDpiForWindow(hwnd);
    if (!dpi) dpi = 96;
    POINT pt{(LONG)std::lround(dx * dpi / 96.f), (LONG)std::lround(dy * dpi / 96.f)};
    ClientToScreen(hwnd, &pt);
    return POINTL{pt.x, pt.y};
}

static void WriteText(const fs::path& p, const char* s) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f << s;
}

static wstring MenuText(HMENU menu, UINT pos) {
    wchar_t buf[128]{};
    GetMenuStringW(menu, pos, buf, 128, MF_BYPOSITION);
    return buf;
}

int main() {
    HRESULT oleHr = OleInitialize(nullptr);
    assert(SUCCEEDED(oleHr));

    g_hwnd = CreateWindowExW(0, L"STATIC", L"FXPRightDragTest", WS_OVERLAPPEDWINDOW,
                             100, 100, 900, 600, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    assert(g_hwnd != nullptr);

    const fs::path base = fs::temp_directory_path() /
        (L"FXP-rightdrag-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    const fs::path src = base / L"src";
    const fs::path dst = base / L"dst";
    const fs::path dst2 = base / L"dst2";
    const fs::path sub = src / L"folderA";
    const fs::path child = sub / L"deep";
    assert(fs::create_directories(child));
    assert(fs::create_directories(dst));
    assert(fs::create_directories(dst2));
    WriteText(src / L"one.txt", "one");
    WriteText(src / L"two.txt", "two");
    WriteText(sub / L"nested.txt", "nested");

    // 1. DragSrc checks for right and left drags
    {
        DragSrc rsrc(true);
        IDropSource* pSrc = nullptr;
        assert(SUCCEEDED(rsrc.QueryInterface(IID_IDropSource, (void**)&pSrc)) && pSrc == &rsrc);
        assert(rsrc.QueryContinueDrag(FALSE, MK_RBUTTON) == S_OK);
        assert(rsrc.QueryContinueDrag(FALSE, 0) == DRAGDROP_S_DROP);
        assert(rsrc.QueryContinueDrag(TRUE, MK_RBUTTON) == DRAGDROP_S_CANCEL);
        assert(rsrc.QueryContinueDrag(FALSE, MK_RBUTTON | MK_LBUTTON) == DRAGDROP_S_CANCEL);

        DragSrc lsrc(false);
        assert(lsrc.QueryContinueDrag(FALSE, MK_LBUTTON) == S_OK);
        assert(lsrc.QueryContinueDrag(FALSE, 0) == DRAGDROP_S_DROP);
        assert(lsrc.QueryContinueDrag(FALSE, MK_LBUTTON | MK_RBUTTON) == DRAGDROP_S_CANCEL);
    }
    puts("DragSrc ok");

    // 2. EvaluateDropPolicy checks
    {
        vector<wstring> sel = {(src / L"one.txt").wstring(), sub.wstring()};
        auto diff = EvaluateDropPolicy(dst.wstring(), sel, src.wstring(), true);
        assert(diff.allowed && diff.canMove && diff.canCopy && !diff.sameFolder);

        auto sameRight = EvaluateDropPolicy(src.wstring(), sel, src.wstring(), true);
        assert(sameRight.allowed && !sameRight.canMove && sameRight.canCopy && sameRight.sameFolder);

        auto sameLeft = EvaluateDropPolicy(src.wstring(), sel, src.wstring(), false);
        assert(!sameLeft.allowed);

        auto selfFolder = EvaluateDropPolicy(sub.wstring(), sel, src.wstring(), true);
        assert(!selfFolder.allowed);

        auto descFolder = EvaluateDropPolicy(child.wstring(), sel, src.wstring(), true);
        assert(!descFolder.allowed);
        assert(!EvaluateDropPolicy(child.wstring(), sel, src.wstring(), false).allowed);
    }
    puts("EvaluateDropPolicy ok");

    // 3. BuildRightDropMenu checks on real Win32 HMENU
    {
        HMENU m1 = BuildRightDropMenu(true, true);
        assert(m1 && GetMenuItemCount(m1) == 4);
        assert(MenuText(m1, 0) == L"&Move here");
        assert(MenuText(m1, 1) == L"&Copy here");
        assert((GetMenuState(m1, 0, MF_BYPOSITION) & (MF_GRAYED | MF_DISABLED)) == 0);
        assert((GetMenuState(m1, 1, MF_BYPOSITION) & (MF_GRAYED | MF_DISABLED)) == 0);
        assert((GetMenuState(m1, 2, MF_BYPOSITION) & MF_SEPARATOR) != 0);
        assert(MenuText(m1, 3) == L"Cancel");
        DestroyMenu(m1);

        HMENU m2 = BuildRightDropMenu(false, true);
        assert(m2 && GetMenuItemCount(m2) == 4);
        assert((GetMenuState(m2, 0, MF_BYPOSITION) & MF_GRAYED) != 0);
        assert((GetMenuState(m2, 1, MF_BYPOSITION) & (MF_GRAYED | MF_DISABLED)) == 0);
        DestroyMenu(m2);
    }
    puts("BuildRightDropMenu ok");

    // 4. TargetAt checks across hit kinds
    P[0] = Panel{}; P[1] = Panel{};
    NewTab(0, src.wstring());
    NewTab(1, dst.wstring());
    Tab collectionTab; collectionTab.id = g_nextId++; collectionTab.collection = true;
    P[1].tabs.push_back(collectionTab);
    Tab pcTab; pcTab.id = g_nextId++; pcTab.path = PC;
    P[1].tabs.push_back(pcTab);

    int folderRow = -1, fileRow = -1;
    for (int i = 0; i < (int)T(0).vis.size(); ++i) {
        const auto& e = T(0).e[T(0).vis[i]];
        if (e.name == L"folderA") folderRow = i;
        if (e.name == L"one.txt") fileRow = i;
    }
    assert(folderRow >= 0 && fileRow >= 0);

    g_hits.clear();
    g_hits.push_back({R(220, 10, 60, 22), H_TABLIST, 0, 0, L""});
    g_hits.push_back({R(220, 40, 260, 24), H_ROW, 0, folderRow, L""});
    g_hits.push_back({R(220, 70, 260, 24), H_ROW, 0, fileRow, L""});
    g_hits.push_back({R(220, 120, 260, 200), H_PANEL, 0, 0, L""});
    g_hits.push_back({R(520, 10, 120, 22), H_TAB, 1, 0, L""});
    g_hits.push_back({R(650, 10, 120, 22), H_TAB, 1, 1, L""});
    g_hits.push_back({R(780, 10, 100, 22), H_TAB, 1, 2, L""});
    g_hits.push_back({R(520, 40, 140, 22), H_CRUMB, 1, 0, dst2.wstring()});
    g_hits.push_back({R(10, 100, 180, 24), H_SIDE, 0, 0, dst.wstring()});
    g_hits.push_back({R(520, 120, 260, 200), H_PANEL, 1, 0, L""});

    {
        int hp = -1, hr = -1; wstring hs;
        assert(g_dropTgt.TargetAt(DipToScreen(g_hwnd, 240, 20), hp, hr, hs).empty());
        assert(Norm(g_dropTgt.TargetAt(DipToScreen(g_hwnd, 240, 50), hp, hr, hs)) == Norm(sub.wstring()) && hp == 0 && hr == folderRow);
        assert(Norm(g_dropTgt.TargetAt(DipToScreen(g_hwnd, 240, 80), hp, hr, hs)) == Norm(src.wstring()) && hp == 0 && hr == -1);
        assert(Norm(g_dropTgt.TargetAt(DipToScreen(g_hwnd, 560, 20), hp, hr, hs)) == Norm(dst.wstring()));
        assert(g_dropTgt.TargetAt(DipToScreen(g_hwnd, 680, 20), hp, hr, hs).empty());  // collection tab
        assert(g_dropTgt.TargetAt(DipToScreen(g_hwnd, 800, 20), hp, hr, hs).empty());  // PC tab
        assert(Norm(g_dropTgt.TargetAt(DipToScreen(g_hwnd, 560, 50), hp, hr, hs)) == Norm(dst2.wstring()));
        assert(Norm(g_dropTgt.TargetAt(DipToScreen(g_hwnd, 50, 110), hp, hr, hs)) == Norm(dst.wstring()) && hs == dst.wstring());
        assert(Norm(g_dropTgt.TargetAt(DipToScreen(g_hwnd, 560, 150), hp, hr, hs)) == Norm(dst.wstring()) && hp == 1 && hr == -1);
    }
    puts("TargetAt ok");

    // 5. WM_RBUTTONDOWN keeps multi-selection on selected rows, selects unselected rows, and arms g_pendR
    {
        T(0).msel = {L"one.txt", L"folderA"};
        T(0).nosel = false;
        T(0).sel = folderRow;
        g_pend = g_pendR = false;
        UINT dpi = GetDpiForWindow(g_hwnd); if (!dpi) dpi = 96;
        LPARAM lp = MAKELPARAM((int)std::lround(240 * dpi / 96.f), (int)std::lround(50 * dpi / 96.f));
        Proc(g_hwnd, WM_RBUTTONDOWN, MK_RBUTTON, lp);
        assert(g_pend && g_pendR && g_pendPi == 0 && g_pendRow == folderRow);
        assert(T(0).msel.size() == 2);
        Proc(g_hwnd, WM_CAPTURECHANGED, 0, 0);
        assert(!g_pend && !g_pendR);

        // Unselected row becomes the single selection on right-button press
        T(0).msel = {L"folderA"};
        T(0).sel = folderRow;
        lp = MAKELPARAM((int)std::lround(240 * dpi / 96.f), (int)std::lround(80 * dpi / 96.f));
        Proc(g_hwnd, WM_RBUTTONDOWN, MK_RBUTTON, lp);
        assert(g_pend && g_pendR && g_pendRow == fileRow);
        assert(IsSel(T(0), fileRow) && !IsSel(T(0), folderRow));
        Proc(g_hwnd, WM_CAPTURECHANGED, 0, 0);
        ReleaseCapture();
    }
    puts("WM_RBUTTONDOWN ok");

    // 6. End-to-end DropTgt tests (including keys == 0 on Drop() to reproduce the original bug)
    g_dropSilentForTest = true;
    const POINTL dstPt = DipToScreen(g_hwnd, 560, 150);
    const POINTL dst2Pt = DipToScreen(g_hwnd, 560, 50);
    const POINTL srcPt = DipToScreen(g_hwnd, 240, 150);

    // 6a. Copy multiple selected files + folder (with nested file)
    {
        vector<wstring> dragItems = {(src / L"one.txt").wstring(), sub.wstring()};
        auto* dobj = new HdropDataObject(dragItems);
        auto extracted = ExtractDropPaths(dobj);
        assert(extracted.size() == 2);

        g_dragFrom = src.wstring();
        g_dragItems = dragItems;
        g_dragRight = true;
        bool prompted = false;
        g_rightDropPrompt = [&](POINTL, bool canMove, bool canCopy) {
            prompted = true;
            assert(canMove && canCopy);
            return RightDropAction::Copy;
        };
        DWORD eff = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
        assert(SUCCEEDED(g_dropTgt.DragEnter(dobj, MK_RBUTTON, dst2Pt, &eff)));
        eff = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
        assert(SUCCEEDED(g_dropTgt.DragOver(MK_RBUTTON, dst2Pt, &eff)));
        eff = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
        assert(SUCCEEDED(g_dropTgt.Drop(dobj, 0, dst2Pt, &eff)));
        assert(prompted && eff == DROPEFFECT_COPY);
        assert(fs::exists(src / L"one.txt") && fs::exists(sub / L"nested.txt"));
        assert(fs::exists(dst2 / L"one.txt") && fs::exists(dst2 / L"folderA" / L"nested.txt"));
        g_dragFrom.clear(); g_dragItems.clear(); g_dragRight = false; g_rightDropPrompt = nullptr;
        dobj->Release();
    }
    puts("Right-drag Copy ok");

    // 6b. Move multiple selected files + folder (with nested file)
    {
        vector<wstring> dragItems = {(src / L"one.txt").wstring(), sub.wstring()};
        auto* dobj = new HdropDataObject(dragItems);
        g_dragFrom = src.wstring();
        g_dragItems = dragItems;
        g_dragRight = true;
        bool prompted = false;
        g_rightDropPrompt = [&](POINTL, bool canMove, bool canCopy) {
            prompted = true;
            assert(canMove && canCopy);
            return RightDropAction::Move;
        };
        DWORD eff = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
        assert(SUCCEEDED(g_dropTgt.DragEnter(dobj, MK_RBUTTON, dstPt, &eff)));
        eff = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
        assert(SUCCEEDED(g_dropTgt.DragOver(MK_RBUTTON, dstPt, &eff)));
        eff = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
        assert(SUCCEEDED(g_dropTgt.Drop(dobj, 0, dstPt, &eff)));
        assert(prompted && eff == DROPEFFECT_MOVE);
        assert(!fs::exists(src / L"one.txt") && !fs::exists(sub));
        assert(fs::exists(dst / L"one.txt") && fs::exists(dst / L"folderA" / L"nested.txt"));
        g_dragFrom.clear(); g_dragItems.clear(); g_dragRight = false; g_rightDropPrompt = nullptr;
        dobj->Release();
    }
    puts("Right-drag Move ok");

    // 6c. Right-drag onto same folder + Copy (Move disabled, Copy creates duplicate)
    {
        vector<wstring> dragItems = {(src / L"two.txt").wstring()};
        auto* dobj = new HdropDataObject(dragItems);
        g_dragFrom = src.wstring();
        g_dragItems = dragItems;
        g_dragRight = true;
        bool prompted = false;
        g_rightDropPrompt = [&](POINTL, bool canMove, bool canCopy) {
            prompted = true;
            assert(!canMove && canCopy);
            return RightDropAction::Copy;
        };
        DWORD eff = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
        assert(SUCCEEDED(g_dropTgt.DragEnter(dobj, MK_RBUTTON, srcPt, &eff)));
        assert((eff & DROPEFFECT_COPY) != 0);
        eff = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
        assert(SUCCEEDED(g_dropTgt.Drop(dobj, 0, srcPt, &eff)));
        assert(prompted && eff == DROPEFFECT_COPY);
        int txtCount = 0;
        for (const auto& entry : fs::directory_iterator(src)) {
            if (entry.is_regular_file()) ++txtCount;
        }
        assert(txtCount == 2 && fs::exists(src / L"two.txt"));
        g_dragFrom.clear(); g_dragItems.clear(); g_dragRight = false; g_rightDropPrompt = nullptr;
        dobj->Release();
    }
    puts("Right-drag same-folder Copy ok");

    // 6d. Cancel leaves files untouched
    {
        vector<wstring> dragItems = {(src / L"two.txt").wstring()};
        auto* dobj = new HdropDataObject(dragItems);
        g_dragFrom = src.wstring();
        g_dragItems = dragItems;
        g_dragRight = true;
        bool prompted = false;
        g_rightDropPrompt = [&](POINTL, bool, bool) {
            prompted = true;
            return RightDropAction::Cancel;
        };
        DWORD eff = DROPEFFECT_COPY | DROPEFFECT_MOVE;
        assert(SUCCEEDED(g_dropTgt.DragEnter(dobj, MK_RBUTTON, dstPt, &eff)));
        eff = DROPEFFECT_COPY | DROPEFFECT_MOVE;
        assert(SUCCEEDED(g_dropTgt.Drop(dobj, 0, dstPt, &eff)));
        assert(prompted && eff == DROPEFFECT_NONE);
        assert(fs::exists(src / L"two.txt") && !fs::exists(dst / L"two.txt"));
        g_dragFrom.clear(); g_dragItems.clear(); g_dragRight = false; g_rightDropPrompt = nullptr;
        dobj->Release();
    }
    puts("Right-drag Cancel ok");

    // 6e. External right-drag (g_dragItems empty, paths come solely from CF_HDROP)
    {
        vector<wstring> ext = {(src / L"two.txt").wstring()};
        auto* dobj = new HdropDataObject(ext);
        g_dragFrom.clear(); g_dragItems.clear(); g_dragRight = false;
        bool prompted = false;
        g_rightDropPrompt = [&](POINTL, bool canMove, bool canCopy) {
            prompted = true;
            assert(canMove && canCopy);
            return RightDropAction::Copy;
        };
        DWORD eff = DROPEFFECT_COPY | DROPEFFECT_MOVE;
        assert(SUCCEEDED(g_dropTgt.DragEnter(dobj, MK_RBUTTON, dstPt, &eff)));
        eff = DROPEFFECT_COPY | DROPEFFECT_MOVE;
        assert(SUCCEEDED(g_dropTgt.Drop(dobj, 0, dstPt, &eff)));
        assert(prompted && eff == DROPEFFECT_COPY);
        assert(fs::exists(src / L"two.txt") && fs::exists(dst / L"two.txt"));
        g_rightDropPrompt = nullptr;
        dobj->Release();
    }
    puts("External right-drag ok");

    // 6f. Left-drag does not open the right-drag prompt
    {
        vector<wstring> dragItems = {(src / L"two.txt").wstring()};
        auto* dobj = new HdropDataObject(dragItems);
        g_dragFrom = src.wstring();
        g_dragItems = dragItems;
        g_dragRight = false;
        bool prompted = false;
        g_rightDropPrompt = [&](POINTL, bool, bool) {
            prompted = true;
            return RightDropAction::Copy;
        };
        DWORD eff = DROPEFFECT_COPY | DROPEFFECT_MOVE;
        assert(SUCCEEDED(g_dropTgt.DragEnter(dobj, MK_LBUTTON, dst2Pt, &eff)));
        eff = DROPEFFECT_COPY | DROPEFFECT_MOVE;
        assert(SUCCEEDED(g_dropTgt.Drop(dobj, 0, dst2Pt, &eff)));
        assert(!prompted);
        g_dragFrom.clear(); g_dragItems.clear(); g_rightDropPrompt = nullptr;
        dobj->Release();
    }
    puts("Left-drag bypass ok");

    // 7. Real Win32 ShowRightDropMenu popup smoke test (opens #32768 popup menu and dismisses cleanly)
    {
        std::atomic<bool> sawMenu{false};
        std::thread dismisser([&] {
            for (int i = 0; i < 200; ++i) {
                HWND menuWnd = FindWindowW(L"#32768", nullptr);
                if (menuWnd) {
                    sawMenu.store(true);
                    PostMessageW(menuWnd, WM_KEYDOWN, VK_ESCAPE, 0);
                    PostMessageW(g_hwnd, WM_CANCELMODE, 0, 0);
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            PostMessageW(g_hwnd, WM_CANCELMODE, 0, 0);
        });
        RightDropAction act = ShowRightDropMenu(dstPt, true, true);
        dismisser.join();
        assert(sawMenu.load() && act == RightDropAction::Cancel);
    }
    puts("ShowRightDropMenu Win32 popup ok");

    DestroyWindow(g_hwnd);
    g_hwnd = nullptr;
    fs::remove_all(base);
    OleUninitialize();
    puts("ALL RIGHT DRAG TESTS PASSED");
    return 0;
}
