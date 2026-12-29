// FXP: native dual-pane file manager. Win32 + Direct2D + DirectWrite, no browser.
#define UNICODE
#define _UNICODE
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <commctrl.h>
#include <sstream>
#pragma comment(lib, "comctl32.lib")
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <propsys.h>
#include <propvarutil.h>
#include <dwmapi.h>
#include <d2d1.h>
#include <wincodec.h>
#include <dwrite.h>
#include <winnetwk.h>
#include <lm.h>
#include <set>
#include <functional>
#include <string>
#include <vector>
#include <map>
#include <algorithm>
#include <thread>
#include <cwchar>
#include <cstdint>
#include <dxgiformat.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <semaphore>
#include <condition_variable>
#include "collections.h"
#include "foldericons.h"
#include "aigen.h"
#include "linkedbrowse.h"
#include "typeahead.h"
#include "fastcopy.h"
#include "folderwatch.h"
#include "zipview.h"
#include "address.h"
#include "feedback.h"
#include "findit.h"
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Data.Pdf.h>
#include <winrt/Windows.UI.h>
#pragma comment(lib, "windowsapp.lib")

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "mpr.lib")
#pragma comment(lib, "netapi32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "propsys.lib")

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_CAPTION_COLOR
#define DWMWA_CAPTION_COLOR 35
#endif

using std::wstring;
using std::vector;
typedef D2D1_RECT_F RF;

// ---- themes (all dark) ----
struct Theme {
    const wchar_t* name;
    UINT32 app, side, panel, alt, active, selline, selfill, ok, warn, folder, text, dim, line, file;
};
static const Theme THEMES[] = {
    {L"Blackmagic",  0x0C0E12, 0x0F1217, 0x13161C, 0x161921, 0x2F6FD6, 0x388BFD, 0x162C4B, 0x22C55E, 0xEF4444, 0xE3B341, 0xE6EDF3, 0x8B949E, 0x1F2430, 0x6E7681},
    {L"Midnight",    0x0A0F1E, 0x0D1426, 0x111A30, 0x141F3A, 0x4C7DFF, 0x6C9BFF, 0x1B2D5C, 0x34D399, 0xF87171, 0xF2C14E, 0xE4ECFF, 0x8497C0, 0x1D2A4A, 0x5C6C94},
    {L"Graphite",    0x121212, 0x181818, 0x1E1E1E, 0x222222, 0x8A8A8A, 0xB0B0B0, 0x333333, 0x4ADE80, 0xF87171, 0xD9A441, 0xEDEDED, 0x9A9A9A, 0x2C2C2C, 0x6A6A6A},
    {L"Ember",       0x120C0A, 0x181010, 0x1E1512, 0x231A16, 0xD9622B, 0xFF8A4C, 0x4A2414, 0x84CC16, 0xEF4444, 0xF5B942, 0xF3E9E2, 0xA8958A, 0x2E211B, 0x7A685E},
    {L"Forest",      0x090F0C, 0x0D1511, 0x111C16, 0x14211A, 0x2FA66A, 0x4CD98F, 0x14402B, 0x4ADE80, 0xF87171, 0xE3B341, 0xE3F2EA, 0x84A395, 0x1B2C23, 0x587566},
    {L"Violet Night",0x0D0B14, 0x120F1C, 0x181425, 0x1C1730, 0x8B5CF6, 0xA78BFA, 0x2E1F5C, 0x34D399, 0xF87171, 0xF0C05A, 0xEEE9FF, 0x9A90BD, 0x261F3D, 0x6B6290},
    {L"Onyx",        0x000000, 0x090909, 0x171717, 0x212121, 0x3B82F6, 0x60A5FA, 0x1E3A5F, 0x22C55E, 0xEF4444, 0xE3B341, 0xF2F2F2, 0x9CA3AF, 0x333333, 0x6B7280},
};
static const int NTHEMES = (int)(sizeof THEMES / sizeof THEMES[0]);
// Custom theme: the user picks 5 colors, the other nine are derived from them. It sits after the presets (index NTHEMES).
enum { CC_BG, CC_PANEL, CC_ACCENT, CC_TEXT, CC_LINE };
static UINT32 g_cc[5] = {0x0C0E12, 0x13161C, 0x2F6FD6, 0xE6EDF3, 0x1F2430};
static Theme g_custom;
static UINT32 Mix(UINT32 a, UINT32 b, float t) {
    UINT32 o = 0;
    for (int s = 16; s >= 0; s -= 8) o |= (UINT32)(((a >> s) & 255) * (1 - t) + ((b >> s) & 255) * t + .5f) << s;
    return o;
}
static void BuildCustom() {
    UINT32 bg = g_cc[CC_BG], pn = g_cc[CC_PANEL], ac = g_cc[CC_ACCENT], tx = g_cc[CC_TEXT], ln = g_cc[CC_LINE];
    g_custom = {L"Custom", bg, Mix(bg, pn, .5f), pn, Mix(pn, tx, .05f), ac, Mix(ac, 0xFFFFFF, .25f), Mix(pn, ac, .35f),
                0x22C55E, 0xEF4444, 0xE3B341, tx, Mix(tx, bg, .45f), ln, Mix(tx, bg, .6f)};
}
static const Theme* ThemeAt(int i) { return i >= NTHEMES ? &g_custom : &THEMES[i]; }
static const Theme* g_th = &THEMES[0];
#define C_APP g_th->app
#define C_SIDE g_th->side
#define C_PANEL g_th->panel
#define C_ALT g_th->alt
#define C_ACTIVE g_th->active
#define C_SELLINE g_th->selline
#define C_SELFILL g_th->selfill
#define C_OK g_th->ok
#define C_WARN g_th->warn
#define C_FOLDER g_th->folder
#define C_TEXT g_th->text
#define C_DIM g_th->dim
#define C_LINE g_th->line
#define C_FILE g_th->file

// ---- layout (DIPs) ----
static const float SBW = 250, TABH = 32, NAVH = 34, HDRH = 26, FOOTH = 28;
static float g_rowh[2] = {24, 24};  // row height per panel (density); DrawPanel binds it to ROWH
static const float W_TYPE = 80, W_DATE = 140, W_FOLD = 56, W_FILES = 48, W_SIZE = 74, W_ATTR = 70;

// ---- model ----
static fxp::FileCollection g_collection;
struct XVal { wstring s; double n = 0; bool num = false; };  // one Windows property value: display text, and a number to sort by when it has one
struct Entry {
    wstring name, type;
    bool dir = false;
    FILETIME mt{}, ct{}, at{};  // modified, created, accessed
    DWORD attr = 0;
    long long size = -1;
    int folders = -1, files = -1;
    bool cloud = false;
    UINT32 customColor = 0;  // custom folder color read from desktop.ini, 0 = default
    wstring ico;             // custom folder icon file from desktop.ini, drawn in the row
    fxp::ReferenceStatus status = fxp::ReferenceStatus::Available;
    std::map<wstring, XVal> xv;  // Windows property columns by canonical name, filled off the UI thread
};
struct Tab {
    bool collection = false;
    int id = 0;
    wstring path;
    vector<wstring> back, fwd;
    vector<Entry> e;
    vector<int> vis;
    int sel = 0, top = 0, sortCol = 0;
    bool revealSelection = true;
    std::set<wstring> msel;  // multi-selection by name (Ctrl/Shift/band); empty = just the focused row `sel`
    int anchor = 0;          // Shift-range start
    bool nosel = false;      // nothing selected (blank click)
    bool asc = true;
    wstring filter, pendingKeep;
    wstring renameNew;      // a folder just created with New folder: select it and open the rename box once it is listed
    wstring sq;             // search text while the list shows search results (names are paths relative to `path`)
    bool scap = false;      // the results were cut at SEARCH_MAX
    bool ssub = true;       // the results include subfolders
    std::set<wstring> types;  // Category names and lowercase extensions, scoped to this tab.
    bool invertTypes = false;
    bool loading = false, refreshing = false, err = false;
    ULONGLONG lastAutoReloadMs = 0;
    std::shared_ptr<std::atomic<bool>> cancel;
};
struct Panel {
    vector<Tab> tabs;
    int cur = 0;
    int firstTab = 0;
    int tabWheel = 0;
    bool sel = false;  // path/search text is fully selected: typing replaces it, Ctrl+C copies it
    int mode = 0;  // 0 normal, 1 path edit, 2 filter typing, 3 search typing
    int view = 0;  // this panel only: 0 detailed list, 1 small thumbnails, 2 large thumbnails
    int cols = 1, rows = 10;  // items per row and visible rows, set when the panel is drawn
    float ly0 = 0, ly1 = 0;   // vertical extent of the item area, for the selection band
    float thumbY = 0, thumbH = 0;
    int wheelRemainder = 0;
    wstring edit;
    size_t selEnd = wstring::npos, car = 0;  // F2 rename: selected text is [0, selEnd) (npos = all); car = caret
};
struct Drive { wchar_t letter; wstring label, net; double pct; unsigned long long freeB; bool ok; };
struct SItem { int sec; wstring label, path; };
struct CountMsg { int tabId; wstring path, name; int folders, files; long long size; };
struct EnumMsg { int tabId; wstring path; vector<Entry> e; bool ok; std::shared_ptr<std::atomic<bool>> token; bool inPlace = false; };
struct DeleteJob { int id = 0; vector<wstring> paths; vector<wstring> parents; bool permanent = false; };
struct DeleteDoneMsg { int jobId = 0; vector<wstring> parents; vector<wstring> paths; bool ok = false; bool aborted = false; };
struct PvData { int kind = 0; int pages = 0; int w = 0, h = 0; vector<uint8_t> px; wstring text, note; vector<float> mv; vector<uint32_t> mi; };  // kind: 0 none, 1 image, 2 text, 3 3D mesh (xyz verts in [-1,1], triangle indices)
struct PvMsg { int gen; wstring path; PvData d; };

enum { H_CPCREATE = 100, H_CPOPEN, H_CPRENAME, H_CPSTYLE, H_CPSAVE, H_CPBACK, H_CPAI, H_CPGPT };
enum { H_FINDIT_BG = 200, H_FINDIT_INPUT, H_FINDIT_CLEAR, H_FINDIT_SCOPE, H_FINDIT_TYPE, H_FINDIT_COL, H_FINDIT_ROW, H_FINDIT_REINDEX, H_FINDIT_CLOSE, H_FINDIT_MODE, H_FINDIT_DUP_SCAN, H_FINDIT_DUP_ROW, H_FINDIT_DUP_CHECK, H_FINDIT_DUP_KEEP, H_FINDIT_DUP_RECYCLE, H_FINDIT_DUP_LINK, H_FINDIT_VIEW, H_FINDIT_VIEW_ITEM, H_FINDIT_ITEM, H_FINDIT_ITEM_CHECK, H_FINDIT_DUP_FILTER, H_FINDIT_DUP_FILTER_CANCEL };
enum { H_PANEL, H_ROW, H_SCROLL, H_HEADER, H_TAB, H_CLOSE, H_NEWTAB, H_TABLIST, H_NAV, H_CRUMB, H_CRUMBBG,
       H_SIDE, H_SECTION, H_SIDEFILTER, H_FOOTFILTER, H_PREFS, H_FEEDBACK, H_VIEW, H_TYPEFILT, H_CLEARFILT, H_SPLIT,
       P_PVDOCK, P_TYPESORT, P_THEME, P_FONT, P_DENS, P_HIDDEN, P_COUNTSLOW, P_FONTBOX, P_FONTPICK, P_FONTBG, P_CCOLOR, P_STARTMODE, P_STARTSET, P_HANDLER, P_SAVE, H_PREVIEW, H_CPBG, H_CPSET, H_CPICON, H_CPADD, H_CPRESET, H_COLSZ };
struct Hit { RF r; int kind, a, b; wstring s; };

static Panel P[2];
static fxp::TypeAhead g_typeAhead;  // letters typed in the file list within the last second
static int g_act = 0, g_nextId = 1, g_scrollPane = -1;
static float g_thumbOffset = 0;
static float g_split = 0.5f;     // share of the width right of the sidebar that the left panel gets (drag the divider)
static float g_divX = 0;         // divider x in DIPs, set when painting
static bool g_dragDiv = false;
static bool g_dual = true;       // two panels side by side; false = one full-width panel
static int g_only = 0;           // the panel that stays when g_dual is false
// Built-in columns after Name. Bit k of g_colMask shows column k; its sort index is k + 1. g_colOrder is left to right.
static const int NCOL = 8;
static const wchar_t* const g_colName[NCOL] = {L"Type", L"Date Modified", L"Folders", L"Files", L"Size", L"Date Created", L"Date Accessed", L"Attributes"};
static const bool g_colRight[NCOL] = {false, false, true, true, true, false, false, false};
static const int g_colOrder[NCOL] = {0, 1, 5, 6, 7, 2, 3, 4};
static const float g_colDef[NCOL] = {W_TYPE, W_DATE, W_FOLD, W_FILES, W_SIZE, W_DATE, W_DATE, W_ATTR};
static float g_colW[2][NCOL] = {{W_TYPE, W_DATE, W_FOLD, W_FILES, W_SIZE, W_DATE, W_DATE, W_ATTR}, {W_TYPE, W_DATE, W_FOLD, W_FILES, W_SIZE, W_DATE, W_DATE, W_ATTR}};  // per panel; drag a header's left edge to resize; double-click resets
// Windows property columns (Dimensions, Length, Authors ... anything Explorer can show). Sort index 100 + position.
struct PropCol { PROPERTYKEY key{}; wstring canon, label; bool right = false; float w[2] = {120, 120}; };
static vector<PropCol> g_xcols;
static float& ColW(int pi, int idx) { return idx >= 100 ? g_xcols[idx - 100].w[pi] : g_colW[pi][idx - 1]; }
static float ColDef(int idx) { return idx >= 100 ? (g_xcols[idx - 100].right ? 80.f : 120.f) : g_colDef[idx - 1]; }
// A property column from its canonical name (System.Image.Dimensions): Windows' own label, numbers right-aligned.
static bool MakeCol(const wstring& canon, PropCol& c) {
    if (canon.empty() || FAILED(PSGetPropertyKeyFromName(canon.c_str(), &c.key))) return false;
    c.canon = canon; c.label = canon;
    IPropertyDescription* d = nullptr;
    if (SUCCEEDED(PSGetPropertyDescription(c.key, IID_PPV_ARGS(&d)))) {
        PWSTR s = nullptr;
        if (SUCCEEDED(d->GetDisplayName(&s)) && s) { if (*s) c.label = s; CoTaskMemFree(s); }
        VARTYPE vt = VT_EMPTY;
        if (SUCCEEDED(d->GetPropertyType(&vt)))
            switch (vt) {
                case VT_I1: case VT_UI1: case VT_I2: case VT_UI2: case VT_I4: case VT_UI4: case VT_I8: case VT_UI8:
                case VT_INT: case VT_UINT: case VT_R4: case VT_R8: case VT_DECIMAL: case VT_CY: c.right = true; break;
            }
        d->Release();
    }
    c.w[0] = c.w[1] = c.right ? 80.f : 120.f;
    return true;
}
static int g_dragCol = -1, g_dragPane = 0;
static float g_dragX0 = 0, g_dragW0 = 0;
static unsigned g_colMask = 0x1F;  // shown built-in columns, see g_colName
static vector<Hit> g_hits;
static int g_nextDeleteJobId = 1;
static vector<DeleteJob> g_deleteJobs;
static std::atomic<int> g_bgDeleteCount{0};
static bool g_deleteSilentForTest = false;
static std::function<bool(const vector<wstring>&, bool, bool&)> g_deleteRunnerForTest;
// drag-and-drop target highlight (set while a drag is over the window): pane + row, pane alone (row -1), or a sidebar path
static int g_dropPane = -1, g_dropRow = -1;
static wstring g_dropSide;
// selection band (drag on blank space in a list)
static struct { bool on = false; int pane = 0; float x0 = 0, y0 = 0, x1 = 0, y1 = 0; std::set<wstring> base; } g_band;
static vector<Drive> g_drives;
static vector<SItem> g_side;
static float g_sideScroll = 0, g_sideContent = 0;
static bool g_secOpen[4] = {true, true, true, true};
static wstring g_sideFilter;
static bool g_sideFocus = false;
static HWND g_hwnd, g_prefs;
static wstring g_fontName = L"Segoe UI";
static vector<wstring> g_fonts;  // installed font families, filled when the picker first opens
static int g_fontScroll = 0;
static bool g_fontOpen = false;
static int g_themeIdx = 0, g_fontSize = 13, g_density[2] = {1, 1}, g_showHidden = 1, g_countSlow = 0, g_searchSub = 1;  // g_searchSub: search goes into subfolders (Tab in the search box flips it)
static std::map<wstring, std::pair<ULONGLONG, vector<Entry>>> g_cache;  // slow-path listings, 10 s

// Quick Look preview state (Space toggles)
static bool g_pv = false, g_pvLoading = false, g_pvDir = false;
static int g_typeSort = 0;  // Type filter menu order: 0 by file count, 1 alphabetical
static int g_pvDock = 1;  // 0 over the list, 1 beside it, 2 floating
static HWND g_pvFloat = nullptr;
static void UpdatePreviewWindow();
static int g_startMode = 0;  // start-up folders: 0 reopen the last ones, 1 open the ones chosen in Preferences
static wstring g_startSet[2];  // chosen start-up tabs per panel, '|' separated
static int g_pvGen = 0, g_pvFolders = -1, g_pvFiles = -1;
static wstring g_pvPath, g_pvName, g_pvType;
static long long g_pvSize = -1;
static FILETIME g_pvMt{};
static PvData g_pvD;
static struct ID2D1Bitmap* g_pvBmp = nullptr;
static vector<std::pair<wstring, PvData>> g_pvCache;  // last 24 previews
static bool g_cp = false;  // folder icon picker (right-click -> Folder icon...)
static wstring g_cpMsg, g_cpQuery;
static int g_cpSet = 0, g_cpScroll = 0;
static vector<fxp::FolderIconLibrary> g_libs;
static const wchar_t* MINE_UUID = L"{5d2c8e11-7b3a-4f60-9a1e-4678494f4e53}";  // "My Icons" set
static int g_cpMode = 0, g_crStyle = 1;  // picker mode: 0 browse, 1 renaming a set, 2 creating an icon from an image, 3 AI design
static struct IWICBitmap* g_crSrc = nullptr;   // the chosen image, at most 512 px
static ID2D1Bitmap* g_crBmp = nullptr;         // the same image on the window render target
static wstring g_aiText, g_aiSent;             // last description; the one sent for the image in progress
static wstring g_aiReady, g_aiError;           // an image not yet saved; a failure not yet shown
static bool g_aiBusy = false;                  // ChatGPT running
static bool g_crAi = false;                    // the icon creator is showing g_aiReady
static IContextMenu2* g_cm2 = nullptr;
static IContextMenu3* g_cm3 = nullptr;
static vector<Hit> g_phits;

static ID2D1Factory* g_d2d;
static IDWriteFactory* g_dw;
static ID2D1HwndRenderTarget* g_rt;
static ID2D1SolidColorBrush* g_br;
static ID2D1HwndRenderTarget* g_prt;
static ID2D1SolidColorBrush* g_pbr;
static IDWriteTextFormat *fL, *fR, *fB, *fM;

// ---- helpers ----
static const wchar_t* const PC = L"::PC";  // virtual folder: the list of drives ("This PC")
static wstring Join(const wstring& a, const wstring& b) {
    if (a == PC) return b;  // rows in This PC are drive roots like "C:\"
    return (!a.empty() && a.back() == L'\\') ? a + b : a + L"\\" + b;
}
// Collection rows use the absolute path as their stable selection key; search rows are relative to the tab root.
static wstring RowPath(const Tab& tab, const Entry& entry) {
    return tab.collection ? entry.name : Join(tab.path, entry.name);
}
static wstring Norm(wstring p) {
    while (p.size() > 3 && p.back() == L'\\') p.pop_back();
    if (p.size() == 2 && p[1] == L':') p += L'\\';
    return p;
}
static wstring Parent(const wstring& p) {
    if (p == PC) return p;
    if (p == L"\\\\" || (p.size() == 3 && p[1] == L':' && p[2] == L'\\')) return PC;  // network top and drive roots go up to This PC
    size_t i = p.find_last_of(L'\\');
    if (i == wstring::npos) return p;
    if (i == 1 && p[0] == L'\\') return p.size() > 2 ? L"\\\\" : p;  // server root goes up to the server list
    if (i < 2) return p;
    if (i == 2 && p[1] == L':') return p.size() > 3 ? p.substr(0, 3) : p;
    return p.substr(0, i);
}
static wstring Known(REFKNOWNFOLDERID id) {
    PWSTR s = nullptr; wstring r;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &s))) r = s;
    CoTaskMemFree(s);
    return r;
}
static bool IsDir(const wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
static bool IsSameOrUnderPath(const wstring& candidate, const wstring& ancestor) {
    if (candidate.empty() || ancestor.empty()) return false;
    wstring c = Norm(candidate), a = Norm(ancestor);
    if (_wcsicmp(c.c_str(), a.c_str()) == 0) return true;
    if (c.size() > a.size()) {
        if (a.back() == L'\\') return _wcsnicmp(c.c_str(), a.c_str(), a.size()) == 0;
        return _wcsnicmp(c.c_str(), (a + L"\\").c_str(), a.size() + 1) == 0;
    }
    return false;
}
static bool IsPathAffectedByDelete(const wstring& folderPath, const vector<DeleteJob>& jobs) {
    if (folderPath.empty() || folderPath == PC || jobs.empty()) return false;
    wstring nf = Norm(folderPath);
    for (const auto& job : jobs) {
        for (const auto& parent : job.parents) {
            if (_wcsicmp(nf.c_str(), parent.c_str()) == 0) return true;
        }
        for (const auto& p : job.paths) {
            if (IsSameOrUnderPath(nf, p)) return true;
        }
    }
    return false;
}
static bool IsPreviewAffectedByDelete(const wstring& pvPath, const vector<wstring>& paths) {
    if (pvPath.empty()) return false;
    for (const auto& p : paths) {
        if (IsSameOrUnderPath(pvPath, p)) return true;
    }
    return false;
}
static wstring FmtSize(long long b) {
    if (b < 0) return L"--";
    if (b < 1024) return std::to_wstring(b) + L" B";
    const wchar_t* u[] = {L"KB", L"MB", L"GB", L"TB"};
    double v = (double)b / 1024; int i = 0;
    while (v >= 1024 && i < 3) { v /= 1024; i++; }
    wchar_t buf[32];
    swprintf(buf, 32, L"%.1f", v);
    wstring s = buf;
    if (s.size() > 2 && s.substr(s.size() - 2) == L".0") s.resize(s.size() - 2);
    return s + L" " + u[i];
}
// Attribute letters as Explorer shows them
static wstring AttrText(DWORD a) {
    static const std::pair<DWORD, wchar_t> letters[] = {{FILE_ATTRIBUTE_READONLY, L'R'}, {FILE_ATTRIBUTE_HIDDEN, L'H'}, {FILE_ATTRIBUTE_SYSTEM, L'S'},
        {FILE_ATTRIBUTE_DIRECTORY, L'D'}, {FILE_ATTRIBUTE_ARCHIVE, L'A'}, {FILE_ATTRIBUTE_COMPRESSED, L'C'}, {FILE_ATTRIBUTE_ENCRYPTED, L'E'},
        {FILE_ATTRIBUTE_OFFLINE, L'O'}, {FILE_ATTRIBUTE_REPARSE_POINT, L'L'}, {0x80000, L'P'}, {0x100000, L'U'}};  // P pinned, U online-only
    wstring r;
    for (auto& [bit, ch] : letters) if (a & bit) r += ch;
    return r;
}
static wstring FmtDate(const FILETIME& ft) {
    FILETIME l; SYSTEMTIME s;
    FileTimeToLocalFileTime(&ft, &l); FileTimeToSystemTime(&l, &s);
    wchar_t b[48];
    swprintf(b, 48, L"%d/%d/%d %d:%02d %s", s.wMonth, s.wDay, s.wYear,
             s.wHour % 12 ? s.wHour % 12 : 12, s.wMinute, s.wHour < 12 ? L"AM" : L"PM");
    return b;
}
static wstring TypeOf(const wstring& name) {
    static std::map<wstring, wstring> cache;
    static std::mutex mu;  // called from listing threads too
    std::lock_guard<std::mutex> lk(mu);
    size_t d = name.find_last_of(L'.');
    wstring ext = d == wstring::npos ? L"" : name.substr(d);
    for (auto& c : ext) c = (wchar_t)towlower(c);
    auto it = cache.find(ext);
    if (it != cache.end()) return it->second;
    SHFILEINFOW fi{};
    wstring probe = L"x" + ext;
    SHGetFileInfoW(probe.c_str(), FILE_ATTRIBUTE_NORMAL, &fi, sizeof fi, SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES);
    return cache[ext] = fi.szTypeName[0] ? fi.szTypeName : L"File";
}
static Tab& T(int pi) { return P[pi].tabs[P[pi].cur]; }

// ---- model operations ----
static wstring FilterExtension(const Entry& entry) {
    if (entry.dir) return {};
    const size_t dot = entry.name.find_last_of(L'.');
    const size_t slash = entry.name.find_last_of(L"/\\");
    if (dot == wstring::npos || (slash != wstring::npos && dot < slash) || dot + 1 == entry.name.size()) return {};
    wstring ext = entry.name.substr(dot);
    for (auto& c : ext) c = (wchar_t)towlower(c);
    return ext;
}

static const wchar_t* FilterCategory(const Entry& entry, const wstring& ext) {
    if (entry.dir) return L"Folders";
    static const std::map<wstring, wstring> byExtension = [] {
        std::map<wstring, wstring> categories;
        const struct { const wchar_t* name; const wchar_t* extensions; } groups[] = {
            {L"Documents", L"txt rtf doc docx odt pdf xls xlsx ods ppt pptx odp csv tsv md epub pages numbers key"},
            {L"Executables", L"exe com msi msix msp msu appx bat cmd ps1 scr"},
            {L"Images", L"jpg jpeg jfif png gif webp bmp tif tiff ico svg avif heic heif dng raw cr2 cr3 nef psd"},
            {L"Video", L"mp4 m4v mkv avi mov webm wmv mpg mpeg ts mts m2ts flv 3gp"},
            {L"Audio", L"mp3 wav flac m4a aac ogg opus wma aiff aif mid midi"},
            {L"Archives", L"zip 7z rar tar gz bz2 xz zst tgz cab iso"},
            {L"Code and data", L"c cpp h hpp cs java js jsx tsx py rs go rb php sh html css json xml yaml yml sql toml ini"}
        };
        for (const auto& group : groups) {
            std::wistringstream input(group.extensions);
            for (wstring item; input >> item;) categories.emplace(L"." + item, group.name);
        }
        return categories;
    }();
    auto found = byExtension.find(ext);
    return found == byExtension.end() ? L"Other files" : found->second.c_str();
}

static void Resort(Tab& t, const wstring& keep) {
    auto key = [&](const Entry& a, const Entry& b) {
        if (a.dir != b.dir) return a.dir;
        int c = 0;
        switch (t.sortCol) {
            case 1: c = _wcsicmp(a.type.c_str(), b.type.c_str()); break;
            case 2: c = CompareFileTime(&a.mt, &b.mt); break;
            case 3: c = (a.folders > b.folders) - (a.folders < b.folders); break;
            case 4: c = (a.files > b.files) - (a.files < b.files); break;
            case 5: c = (a.size > b.size) - (a.size < b.size); break;
            case 6: c = CompareFileTime(&a.ct, &b.ct); break;
            case 7: c = CompareFileTime(&a.at, &b.at); break;
            case 8: c = (a.attr > b.attr) - (a.attr < b.attr); break;
            default:
                if (t.sortCol >= 100 && t.sortCol - 100 < (int)g_xcols.size()) {
                    const wstring& k = g_xcols[t.sortCol - 100].canon;
                    auto ia = a.xv.find(k), ib = b.xv.find(k);
                    bool ha = ia != a.xv.end() && !ia->second.s.empty(), hb = ib != b.xv.end() && !ib->second.s.empty();
                    if (ha != hb) c = ha ? -1 : 1;
                    else if (ha && ia->second.num && ib->second.num) c = (ia->second.n > ib->second.n) - (ia->second.n < ib->second.n);
                    else if (ha) c = StrCmpLogicalW(ia->second.s.c_str(), ib->second.s.c_str());
                }
        }
        if (t.collection && t.sortCol == 0) c = _wcsicmp(PathFindFileNameW(a.name.c_str()), PathFindFileNameW(b.name.c_str()));
        if (c == 0) return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
        return t.asc ? c < 0 : c > 0;
    };
    std::stable_sort(t.e.begin(), t.e.end(), key);
    t.vis.clear();
    for (int i = 0; i < (int)t.e.size(); i++) {
        const wchar_t* name = t.e[i].name.c_str();
        if (!t.filter.empty() && !StrStrIW(t.collection ? PathFindFileNameW(name) : name, t.filter.c_str())) continue;
        if (!t.types.empty()) {
            const Entry& entry = t.e[i];
            const wstring ext = FilterExtension(entry);
            const bool matches = t.types.count(FilterCategory(entry, ext)) || (!entry.dir && t.types.count(ext));
            if (matches == t.invertTypes) continue;
        }
        t.vis.push_back(i);
    }
    t.sel = 0;
    for (int i = 0; i < (int)t.vis.size(); i++)
        if (!keep.empty() && t.e[t.vis[i]].name == keep) { t.sel = i; break; }
    t.top = std::min(t.top, std::max(0, (int)t.vis.size() - 1));
    t.revealSelection = true;
    if (!t.msel.empty()) {  // drop names that are gone or filtered out
        std::set<wstring> k;
        for (int v : t.vis) if (t.msel.count(t.e[v].name)) k.insert(t.e[v].name);
        t.msel.swap(k);
        if (t.msel.empty()) t.nosel = true;
    }
}
// Network shares and cloud folders (OneDrive, Google Drive) are listed off the UI thread, never opened
// to hydrate placeholders, and only counted when the user opts in.
static bool IsSlow(const wstring& p) {
    if (p.rfind(L"\\\\", 0) == 0) return true;
    if (p.size() >= 2 && p[1] == L':') {
        wchar_t root[] = {p[0], L':', L'\\', 0};
        if (GetDriveTypeW(root) == DRIVE_REMOTE) return true;
        for (auto& d : g_drives)
            if (towupper(d.letter) == towupper(p[0]) && StrStrIW(d.label.c_str(), L"Google Drive")) return true;
    }
    return StrStrIW(p.c_str(), L"\\OneDrive") != nullptr;
}
// Machines Windows has discovered on the network (what Explorer's Network folder lists), as \\NAME parsing names.
static void NetworkComputers(std::set<wstring>& seen, const std::function<void(const wstring&)>& add) {
    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    PIDLIST_ABSOLUTE pidl = nullptr;
    IShellFolder* sf = nullptr; IEnumIDList* en = nullptr;
    if (SUCCEEDED(SHGetKnownFolderIDList(FOLDERID_NetworkFolder, 0, nullptr, &pidl)) &&
        SUCCEEDED(SHBindToObject(nullptr, pidl, nullptr, IID_PPV_ARGS(&sf))) &&
        SUCCEEDED(sf->EnumObjects(nullptr, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS, &en))) {
        PITEMID_CHILD c;
        while (en->Next(1, &c, nullptr) == S_OK) {
            STRRET sr;
            if (SUCCEEDED(sf->GetDisplayNameOf(c, SHGDN_FORPARSING, &sr))) {
                wchar_t nm[MAX_PATH];
                if (SUCCEEDED(StrRetToBufW(&sr, c, nm, MAX_PATH)) && wcsncmp(nm, L"\\\\", 2) == 0) {
                    wstring n = nm + 2;
                    if (n.find(L'\\') == wstring::npos && seen.insert(n).second) add(n);
                }
            }
            CoTaskMemFree(c);
        }
    }
    if (en) en->Release();
    if (sf) sf->Release();
    CoTaskMemFree(pidl);
    if (SUCCEEDED(co)) CoUninitialize();
}
// FindFirstFile cannot list \\ or \\server. \\server lists its disk shares; \\ lists the servers we hold connections to.
static bool UncTop(const wstring& path, bool hidden, vector<Entry>& v) {
    wstring p = path;
    while (p.size() > 2 && p.back() == L'\\') p.pop_back();
    if (p.rfind(L"\\\\", 0) != 0 || p.find(L'\\', 2) != wstring::npos) return false;  // not \\ or \\server
    auto add = [&](const wstring& n) { Entry e; e.name = n; e.dir = true; e.type = L"Dir"; v.push_back(std::move(e)); };
    if (p.size() == 2) {
        HANDLE h;
        if (WNetOpenEnumW(RESOURCE_CONNECTED, RESOURCETYPE_DISK, 0, nullptr, &h) != NO_ERROR) return true;
        std::set<wstring> seen;
        std::vector<BYTE> buf(32768);
        for (;;) {
            DWORD cnt = (DWORD)-1, sz = (DWORD)buf.size();
            if (WNetEnumResourceW(h, &cnt, buf.data(), &sz) != NO_ERROR) break;
            for (DWORD i = 0; i < cnt; i++) {
                wstring rn = ((NETRESOURCEW*)buf.data())[i].lpRemoteName ? ((NETRESOURCEW*)buf.data())[i].lpRemoteName : L"";
                if (rn.rfind(L"\\\\", 0) != 0) continue;
                size_t b = rn.find(L'\\', 2);
                wstring s = rn.substr(2, b == wstring::npos ? b : b - 2);
                if (seen.insert(s).second) add(s);
            }
        }
        WNetCloseEnum(h);
        NetworkComputers(seen, add);
        return true;
    }
    SHARE_INFO_1* si = nullptr; DWORD n = 0, t = 0;
    if (NetShareEnum((LPWSTR)p.c_str(), 1, (LPBYTE*)&si, MAX_PREFERRED_LENGTH, &n, &t, nullptr) != NERR_Success) return false;
    for (DWORD i = 0; i < n; i++) {
        bool disk = (si[i].shi1_type & ~STYPE_SPECIAL) == STYPE_DISKTREE;
        bool hid = si[i].shi1_netname[0] && si[i].shi1_netname[wcslen(si[i].shi1_netname) - 1] == L'$';
        if (disk && (hidden || !hid)) add(si[i].shi1_netname);
    }
    NetApiBufferFree(si);
    return true;
}
static vector<Entry> Enumerate(const wstring& path, bool hidden, bool& ok, bool inspect = false) {
    vector<Entry> v;
    if (path == PC) {
        for (auto& d : g_drives) {
            Entry e; e.name = wstring(1, d.letter) + L":\\"; e.dir = true;
            e.type = d.label.empty() || d.label == L"…" ? L"Drive" : d.label;
            v.push_back(std::move(e));
        }
        ok = true; return v;
    }
    if (UncTop(path, hidden, v)) { ok = true; return v; }
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(Join(path, L"*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    ok = h != INVALID_HANDLE_VALUE;
    if (!ok) return v;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (!hidden && (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)) continue;
        Entry e;
        e.name = fd.cFileName;
        e.dir = fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
        e.mt = fd.ftLastWriteTime; e.ct = fd.ftCreationTime; e.at = fd.ftLastAccessTime; e.attr = fd.dwFileAttributes;
        // RECALL_ON_DATA_ACCESS | RECALL_ON_OPEN | OFFLINE: cloud placeholder, content not on disk
        e.cloud = (fd.dwFileAttributes & (0x400000 | 0x40000 | 0x1000)) != 0;
        if (e.dir) {
            e.type = L"Dir";
            // Explorer only honors desktop.ini on READONLY or SYSTEM folders, so only those are inspected (local paths only)
            if (inspect && !e.cloud && (fd.dwFileAttributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM))) {
                UINT32 c = 0; wstring ico;
                if (fxp::FolderIconEngine::InspectFolderCustomization(Join(path, e.name), c, ico)) { e.customColor = c; e.ico = ico; }
            }
        } else {
            e.type = TypeOf(e.name) + (e.cloud ? L" ☁" : L"");
            e.size = ((long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        }
        v.push_back(std::move(e));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return v;
}
// folder/file counts and sizes off the UI thread: cancellable, at most 3 listings counting at once
static std::counting_semaphore<3> g_sem(3);
static void StartCount(Tab& t) {
    vector<wstring> dirs;
    for (auto& e : t.e) if (e.dir && !e.cloud) dirs.push_back(e.name);
    if (dirs.empty()) return;
    HWND hw = g_hwnd; int id = t.id; wstring base = t.path; auto tok = t.cancel;
    std::thread([hw, id, base, dirs, tok] {
        g_sem.acquire();
        for (auto& n : dirs) {
            if (tok->load()) break;
            auto* m = new CountMsg{id, base, n, 0, 0, 0};
            WIN32_FIND_DATAW f;
            HANDLE hh = FindFirstFileExW(Join(Join(base, n), L"*").c_str(), FindExInfoBasic, &f, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
            if (hh != INVALID_HANDLE_VALUE) {
                do {
                    if (tok->load()) break;
                    if (!wcscmp(f.cFileName, L".") || !wcscmp(f.cFileName, L"..")) continue;
                    if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) m->folders++;
                    else { m->files++; m->size += ((long long)f.nFileSizeHigh << 32) | f.nFileSizeLow; }
                } while (FindNextFileW(hh, &f));
                FindClose(hh);
            }
            if (tok->load() || !PostMessageW(hw, WM_APP + 1, 0, (LPARAM)m)) { delete m; if (tok->load()) break; }
        }
        g_sem.release();
    }).detach();
}
// Windows property columns: read each file's property store off the UI thread, only for the columns shown,
// never for cloud placeholders (reading would download them). Results arrive in batches (WM_APP + 40).
struct PropMsg { int tabId; std::shared_ptr<std::atomic<bool>> token; bool last = false; vector<std::pair<wstring, std::map<wstring, XVal>>> rows; };
static std::counting_semaphore<2> g_propSem(2);
static XVal ReadProp(IPropertyStore* ps, const PROPERTYKEY& k) {
    XVal v;
    PROPVARIANT pv; PropVariantInit(&pv);
    if (SUCCEEDED(ps->GetValue(k, &pv)) && pv.vt != VT_EMPTY) {
        PWSTR s = nullptr;
        if (SUCCEEDED(PSFormatForDisplayAlloc(k, pv, PDFF_DEFAULT, &s))) { v.s = s; CoTaskMemFree(s); }
        if (pv.vt == VT_FILETIME) { v.n = (double)(((ULONGLONG)pv.filetime.dwHighDateTime << 32) | pv.filetime.dwLowDateTime); v.num = true; }
        else if (pv.vt != VT_LPWSTR && pv.vt != VT_BSTR && !(pv.vt & VT_VECTOR)) { double d; if (SUCCEEDED(PropVariantToDouble(pv, &d))) { v.n = d; v.num = true; } }
    }
    PropVariantClear(&pv);
    return v;
}
static void StartProps(Tab& t) {
    if (g_xcols.empty() || t.collection || t.path == PC || !t.cancel) return;
    if (wstring z, in; !t.collection && fxp::zip::Split(t.path, z, in)) return;
    vector<std::pair<wstring, PROPERTYKEY>> keys;
    for (auto& c : g_xcols) keys.push_back({c.canon, c.key});
    vector<std::pair<wstring, wstring>> todo;  // entry name, full path
    for (auto& e : t.e) {
        if (e.cloud || e.status != fxp::ReferenceStatus::Available) continue;
        for (auto& k : keys) if (!e.xv.count(k.first)) { todo.push_back({e.name, RowPath(t, e)}); break; }
    }
    if (todo.empty()) return;
    std::thread([hw = g_hwnd, id = t.id, tok = t.cancel, keys, todo] {
        g_propSem.acquire();
        HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        auto* m = new PropMsg{id, tok};
        ULONGLONG sent = GetTickCount64();
        auto flush = [&](bool last) {
            m->last = last;
            if (tok->load() || !PostMessageW(hw, WM_APP + 40, 0, (LPARAM)m)) delete m;
            m = new PropMsg{id, tok}; sent = GetTickCount64();
        };
        for (size_t i = 0; i < todo.size() && !tok->load(); i++) {
            std::map<wstring, XVal> vals;
            IPropertyStore* ps = nullptr;
            if (SUCCEEDED(SHGetPropertyStoreFromParsingName(todo[i].second.c_str(), nullptr, GPS_BESTEFFORT, IID_PPV_ARGS(&ps)))) {
                for (auto& k : keys) vals[k.first] = ReadProp(ps, k.second);
                ps->Release();
            } else for (auto& k : keys) vals[k.first];  // unreadable: empty values, so it is not asked again
            m->rows.push_back({todo[i].first, std::move(vals)});
            if (m->rows.size() >= 256 || GetTickCount64() - sent > 250) flush(false);
        }
        flush(true);
        delete m;
        if (SUCCEEDED(co)) CoUninitialize();
        g_propSem.release();
    }).detach();
}
static void ApplyProps(PropMsg* m) {
    for (auto& p : P)
        for (auto& t : p.tabs) {
            if (t.id != m->tabId || t.cancel != m->token) continue;
            std::map<wstring, Entry*> byName;
            for (auto& e : t.e) byName[e.name] = &e;
            for (auto& r : m->rows)
                if (auto it = byName.find(r.first); it != byName.end())
                    for (auto& kv : r.second) it->second->xv[kv.first] = std::move(kv.second);
            if (m->last && t.sortCol >= 100) {  // sort once everything is in, keeping the selection and scroll
                wstring keep = (!t.nosel && t.sel < (int)t.vis.size()) ? t.e[t.vis[t.sel]].name : L"";
                bool reveal = t.revealSelection;
                Resort(t, keep);
                t.revealSelection = reveal;
            }
        }
    delete m;
}
static void Load(Tab& t, const wstring& keep = L"", bool useCache = false) {
    if (t.cancel) t.cancel->store(true);  // stale listing and counting work stops
    t.cancel = std::make_shared<std::atomic<bool>>(false);
    t.err = false; t.refreshing = false; t.pendingKeep = keep; t.sq.clear(); t.scap = false;
    t.renameNew.clear();  // a newer load supersedes a pending New folder rename (NewFolder sets it again after its own Load)
    if (t.collection) {
        t.e.clear();
        for (const auto& path : g_collection.paths) {
            Entry row; row.name = path; row.type = L"Checking"; row.status = fxp::ReferenceStatus::Checking;
            t.e.push_back(std::move(row));
        }
        Resort(t, keep);
        t.loading = !t.e.empty();
        if (!t.loading) return;
        std::thread([hw = g_hwnd, id = t.id, rows = t.e, token = t.cancel]() mutable {
            for (auto& row : rows) {
                if (token->load()) return;
                WIN32_FILE_ATTRIBUTE_DATA data{};
                row.status = fxp::collectionStatus(row.name, data);
                if (row.status != fxp::ReferenceStatus::Available) {
                    row.type = row.status == fxp::ReferenceStatus::Missing ? L"Missing" : L"Unavailable";
                    continue;
                }
                row.dir = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                row.cloud = (data.dwFileAttributes & (0x400000 | 0x40000 | FILE_ATTRIBUTE_OFFLINE)) != 0;
                row.mt = data.ftLastWriteTime; row.ct = data.ftCreationTime; row.at = data.ftLastAccessTime; row.attr = data.dwFileAttributes;
                row.type = row.dir ? L"Dir" : TypeOf(PathFindFileNameW(row.name.c_str()));
                if (!row.dir) row.size = ((long long)data.nFileSizeHigh << 32) | data.nFileSizeLow;
            }
            auto* result = new EnumMsg{id, {}, std::move(rows), true, token};
            if (token->load() || !PostMessageW(hw, WM_APP + 4, 0, (LPARAM)result)) delete result;
        }).detach();
        return;
    }
    if (t.path == PC) {  // no folder counting, no worker thread
        bool ok;
        t.e = Enumerate(t.path, true, ok); t.loading = false;
        Resort(t, keep);
        return;
    }
    if (wstring zipFile, inner; fxp::zip::Split(t.path, zipFile, inner)) {  // inside a ZIP file: read-only, no counting
        bool ok;
        t.e.clear();
        for (auto& i : fxp::zip::List(zipFile, inner, ok)) {
            Entry row; row.name = i.name; row.dir = i.dir; row.mt = i.mt; row.size = i.size;
            row.type = i.dir ? L"Dir" : TypeOf(i.name);
            t.e.push_back(std::move(row));
        }
        t.err = !ok; t.loading = false;
        Resort(t, keep);
        return;
    }
    if (!IsSlow(t.path)) {
        bool ok;
        t.e = Enumerate(t.path, g_showHidden != 0, ok, true);
        t.err = !ok; t.loading = false;
        Resort(t, keep);
        if (!IsPathAffectedByDelete(t.path, g_deleteJobs)) StartCount(t);
        StartProps(t);
        return;
    }
    auto it = g_cache.find(t.path);
    if (useCache && it != g_cache.end() && GetTickCount64() - it->second.first < 10000) {
        t.e = it->second.second; t.loading = false;
        Resort(t, keep);
        if (g_countSlow) StartCount(t);
        StartProps(t);
        return;
    }
    t.e.clear(); t.vis.clear(); t.sel = 0; t.loading = true;
    HWND hw = g_hwnd; int id = t.id; wstring base = t.path; bool hid = g_showHidden != 0; auto tok = t.cancel;
    std::thread([hw, id, base, hid, tok] {
        bool ok;
        auto* m = new EnumMsg{id, base, Enumerate(base, hid, ok), ok, tok};
        if (tok->load() || !PostMessageW(hw, WM_APP + 4, 0, (LPARAM)m)) delete m;
    }).detach();
}
static void ApplyPendingNewFolderRename(int pi);
static void ApplyEnum(EnumMsg* m) {
    for (auto& p : P)
        for (auto& t : p.tabs)
            if (t.id == m->tabId && t.path == m->path && t.cancel == m->token && (m->inPlace ? t.refreshing : t.loading)) {
                if (t.collection && t.sel < (int)t.vis.size()) t.pendingKeep = t.e[t.vis[t.sel]].name;
                wstring keep = m->inPlace ? ((!t.nosel && t.sel < (int)t.vis.size()) ? t.e[t.vis[t.sel]].name : L"") : t.pendingKeep;
                bool oldReveal = t.revealSelection;
                if (!g_xcols.empty()) {  // keep property values for files that did not change
                    std::map<wstring, Entry*> old;
                    for (auto& e : t.e) if (!e.xv.empty()) old[e.name] = &e;
                    for (auto& e : m->e)
                        if (auto it = old.find(e.name); it != old.end() && it->second->size == e.size && !CompareFileTime(&it->second->mt, &e.mt))
                            e.xv = std::move(it->second->xv);
                }
                t.e = std::move(m->e); t.err = !m->ok;
                t.refreshing = false;
                if (!m->inPlace) t.loading = false;
                if (!t.collection && m->ok) g_cache[t.path] = {GetTickCount64(), t.e};
                Resort(t, keep);
                if (m->inPlace) t.revealSelection = oldReveal;
                if (!t.collection && !IsPathAffectedByDelete(t.path, g_deleteJobs) && (!IsSlow(t.path) || g_countSlow)) StartCount(t);
                StartProps(t);
                if (!m->inPlace) for (int pi = 0; pi < 2; pi++) if (!P[pi].tabs.empty() && &T(pi) == &t) ApplyPendingNewFolderRename(pi);
            }
    delete m;
}
static void Reload(Tab& t) {
    wstring keep = t.sel < (int)t.vis.size() ? t.e[t.vis[t.sel]].name : L"";
    Load(t, keep);
}
static void ReloadAsync(Tab& t) {
    if (t.collection || t.path == PC) { Reload(t); return; }
    if (!t.sq.empty() || t.loading || t.refreshing) return;
    if (!g_hwnd || !IsWindow(g_hwnd)) { Reload(t); return; }
    if (t.cancel) t.cancel->store(true);
    t.cancel = std::make_shared<std::atomic<bool>>(false);
    t.refreshing = true;
    HWND hw = g_hwnd; int id = t.id; wstring base = t.path;
    bool hid = g_showHidden != 0; bool inspect = !IsSlow(base); auto tok = t.cancel;
    std::thread([hw, id, base, hid, inspect, tok] {
        bool ok = false;
        auto* m = new EnumMsg{id, base, Enumerate(base, hid, ok, inspect), ok, tok, true};
        if (tok->load() || !PostMessageW(hw, WM_APP + 4, 0, (LPARAM)m)) delete m;
    }).detach();
}
static fxp::linked::Pair g_link;
static uint64_t g_linkRequest[2]{};
using BrowseMove = fxp::linked::Move;

static bool LinkedBrowsingEnabled() {
    return g_dual && g_link.matches(T(0).id, T(1).id);
}
static bool CanLinkBrowsing() {
    if (!g_dual) return false;
    for (int i = 0; i < 2; ++i) {
        const Tab& t = T(i);
        if (t.collection || t.err || t.loading || !t.sq.empty() || fxp::linked::FullFolder(t.path).empty()) return false;
    }
    return true;
}
static void ToggleLinkedBrowsing() {
    ++g_linkRequest[0]; ++g_linkRequest[1];
    if (LinkedBrowsingEnabled()) g_link = {};
    else if (CanLinkBrowsing()) g_link = {{T(0).id, T(1).id}, {fxp::linked::FullFolder(T(0).path), fxp::linked::FullFolder(T(1).path)}};
}
static void UnlinkClosedTab(int pi, int id) {
    if (id == g_link.ids[pi]) { g_link = {}; ++g_linkRequest[0]; ++g_linkRequest[1]; }
}
static void OpenFolderInPane(int pi, const wstring& path, BrowseMove move, const wstring& keep = L"") {
    Tab& t = T(pi);
    fxp::linked::History(move, t.path, path, t.back, t.fwd);
    t.collection = false;
    t.path = path; t.filter.clear(); t.types.clear(); t.invertTypes = false; t.top = 0; t.msel.clear(); t.nosel = false;
    P[pi].mode = 0;
    Load(t, keep, true);
}
struct BrowseRequest {
    uint64_t serial;
    int pi, id;
    BrowseMove move;
    wstring source, companion;
    bool outside;
    std::shared_ptr<std::atomic<bool>> sourceToken, companionToken;
    bool sourceOk = false, companionOk = false;
    wstring keep;
};
static void CheckBrowseRequest(BrowseRequest& r) {
    r.sourceOk = r.source == PC || (r.outside && fxp::linked::FullFolder(r.source).empty()) || fxp::linked::CanRead(r.source);
    if (r.sourceOk && !r.companion.empty()) r.companionOk = fxp::linked::CanRead(r.companion);
}
static wstring FinishBrowse(const BrowseRequest& r) {
    if (r.serial != g_linkRequest[r.pi] || T(r.pi).id != r.id || T(r.pi).cancel != r.sourceToken) return {};
    if (!r.companion.empty() && (!LinkedBrowsingEnabled() || T(1 - r.pi).cancel != r.companionToken)) return {};
    const bool follow = !r.companion.empty() && LinkedBrowsingEnabled() && T(1 - r.pi).sq.empty();
    if (r.sourceOk) {
        if (r.outside) g_link = {};
        OpenFolderInPane(r.pi, r.source, r.move, r.keep);
        if (follow && r.companionOk && !fxp::linked::Same(T(1 - r.pi).path, r.companion))
            OpenFolderInPane(1 - r.pi, r.companion, r.move);
    }
    if (!r.sourceOk) return r.source;
    if (follow && !r.companionOk) return r.companion;
    return {};
}
static void ShowBrowseResult(const BrowseRequest& r) {
    const wstring failed = FinishBrowse(r);
    if (!failed.empty()) MessageBoxW(g_hwnd, (L"Could not open " + failed).c_str(), L"Browse folders", MB_OK | MB_ICONINFORMATION);
}
static void Go(int pi, wstring path, BrowseMove move = BrowseMove::Open, const wstring& keep = L"") {
    path = Norm(path);
    if (path.empty()) return;
    if (path != PC && !IsSlow(path) && !IsDir(path) && !fxp::zip::IsFolder(path)) {
        auto resolved = fxp::address::Resolve(path);
        if (resolved.kind == fxp::address::Kind::ThisPC || resolved.kind == fxp::address::Kind::Folder) {
            path = Norm(resolved.path);
        } else if (resolved.kind == fxp::address::Kind::File) {
            path = Norm(resolved.path);
            if (keep.empty()) return Go(pi, path, move, resolved.selectName);
        }
    }
    Tab& t = T(pi);
    ++g_linkRequest[pi];
    if (LinkedBrowsingEnabled()) ++g_linkRequest[1 - pi];
    bool member = g_link.ids[pi] == t.id;
    wstring target = member ? g_link.target(pi, path) : L"";
    bool outside = member && target.empty();
    if (!LinkedBrowsingEnabled() || !T(1 - pi).sq.empty()) target.clear();
    if (target.empty() && !outside && !t.collection) {
        if (path == PC || IsSlow(path) || IsDir(path) || fxp::zip::IsFolder(path)) OpenFolderInPane(pi, path, move, keep);
        return;
    }
    BrowseRequest request{g_linkRequest[pi], pi, t.id, move, path, target, outside, t.cancel, T(1 - pi).cancel, false, false, keep};
    if (IsSlow(path) || (!target.empty() && IsSlow(target))) {
        HWND hwnd = g_hwnd;
        std::thread([hwnd, request]() mutable {
            CheckBrowseRequest(request);
            auto* result = new BrowseRequest(std::move(request));
            if (!PostMessageW(hwnd, WM_APP + 22, 0, (LPARAM)result)) delete result;
        }).detach();
    } else {
        CheckBrowseRequest(request);
        ShowBrowseResult(request);
    }
}
static void StartAddressEdit(int pi) {
    Panel& pn = P[pi];
    Tab& t = T(pi);
    pn.mode = 1;
    pn.edit = t.collection ? L"" : (t.path == PC ? L"This PC" : t.path);
    pn.sel = true;
}
static void NavigateAddress(int pi, const wstring& rawInput, bool interactive) {
    Tab& t = T(pi);
    wstring base = (t.collection || t.path == PC) ? L"" : t.path;
    auto res = fxp::address::Resolve(rawInput, base);
    switch (res.kind) {
        case fxp::address::Kind::ThisPC:
        case fxp::address::Kind::Folder:
            Go(pi, res.path);
            return;
        case fxp::address::Kind::File:
            Go(pi, res.path, BrowseMove::Open, res.selectName);
            return;
        case fxp::address::Kind::ShellVirtual:
            if (!fxp::address::OpenShellVirtual(g_hwnd, res.path) && interactive) {
                MessageBoxW(g_hwnd, (L"FXP cannot open \"" + rawInput + L"\".").c_str(), L"Address", MB_OK | MB_ICONWARNING);
            }
            return;
        case fxp::address::Kind::Invalid:
        default:
            if (interactive && !fxp::address::Trim(rawInput).empty()) {
                MessageBoxW(g_hwnd, (L"FXP cannot find \"" + rawInput + L"\".\n\nCheck the path and try again.").c_str(), L"Address", MB_OK | MB_ICONWARNING);
            }
            return;
    }
}
static void NewTab(int pi, const wstring& path) {
    Tab t; t.id = g_nextId++; t.path = path.empty() ? PC : Norm(path);
    P[pi].tabs.push_back(std::move(t));
    P[pi].cur = (int)P[pi].tabs.size() - 1;
    Load(T(pi));
}
static int MaxScrollRow(const Tab& t, const Panel& p) {
    int totalRows = t.vis.empty() ? 0 : 1 + ((int)t.vis.size() - 1) / p.cols;
    return std::max(0, totalRows - p.rows);
}
static void ScrollToRow(int pi, int row) {
    Tab& t = T(pi);
    t.top = std::clamp(row, 0, MaxScrollRow(t, P[pi])) * P[pi].cols;
    t.revealSelection = false;
}
// ---- selection: plain click/arrow = one item, Ctrl = toggle, Shift = range from the anchor, band = drag a rectangle ----
static bool IsSel(const Tab& t, int i) {
    if (t.nosel || i < 0 || i >= (int)t.vis.size()) return false;
    return t.msel.empty() ? i == t.sel : t.msel.count(t.e[t.vis[i]].name) > 0;
}
static int SelectedActionRow(const Tab& t) {
    if (IsSel(t, t.sel)) return t.sel;
    for (int i = 0; i < (int)t.vis.size(); ++i) if (IsSel(t, i)) return i;
    return -1;
}
static void SelectOnly(Tab& t, int i) { t.msel.clear(); t.nosel = false; t.sel = t.anchor = i; }
static void SelectRange(Tab& t, int a, int b, bool add) {
    if (!add) t.msel.clear();
    else if (t.msel.empty() && !t.nosel && t.sel < (int)t.vis.size()) t.msel.insert(t.e[t.vis[t.sel]].name);
    for (int i = std::min(a, b); i <= std::max(a, b); i++) t.msel.insert(t.e[t.vis[i]].name);
    t.nosel = false;
}
static void SelectAll(Tab& t) { if (!t.vis.empty()) SelectRange(t, 0, (int)t.vis.size() - 1, false); }
static void ClickSel(Tab& t, int i, bool ctrl, bool shift) {
    if (i < 0 || i >= (int)t.vis.size()) return;
    if (shift) { SelectRange(t, std::min(t.anchor, (int)t.vis.size() - 1), i, ctrl); t.sel = i; }
    else if (ctrl) {
        if (t.msel.empty() && !t.nosel && t.sel < (int)t.vis.size()) t.msel.insert(t.e[t.vis[t.sel]].name);
        const wstring& n = t.e[t.vis[i]].name;
        if (!t.msel.erase(n)) t.msel.insert(n);
        t.nosel = t.msel.empty();
        t.sel = t.anchor = i;
    } else SelectOnly(t, i);
}
static void MoveTo(int pi, int index, bool extend = false) {
    Tab& t = T(pi);
    if (t.vis.empty()) return;
    int n = std::clamp(index, 0, (int)t.vis.size() - 1);
    if (extend) { SelectRange(t, std::min(t.anchor, (int)t.vis.size() - 1), n, false); t.sel = n; }
    else SelectOnly(t, n);
    t.revealSelection = true;
}
static void Move(int pi, int delta, bool extend = false) {
    MoveTo(pi, T(pi).sel + delta, extend);
}
static vector<wstring> SelPaths(int pi) {
    Tab& t = T(pi);
    vector<wstring> r;
    if (t.nosel) return r;
    if (t.msel.empty()) { if (t.sel < (int)t.vis.size()) r.push_back(RowPath(t, t.e[t.vis[t.sel]])); return r; }
    for (int v : t.vis) if (t.msel.count(t.e[v].name)) r.push_back(RowPath(t, t.e[v]));
    return r;
}
static wstring SelPath(int pi) {
    Tab& t = T(pi);
    return t.sel < (int)t.vis.size() ? RowPath(t, t.e[t.vis[t.sel]]) : L"";
}
static bool CollectionSelectionAvailable(int pi) {
    const Tab& tab = T(pi);
    bool selected = false;
    for (int i = 0; i < (int)tab.vis.size(); ++i) if (IsSel(tab, i)) {
        if (tab.e[tab.vis[i]].status != fxp::ReferenceStatus::Available) return false;
        selected = true;
    }
    return selected;
}
// CF_HDROP supports absolute paths from different parent folders in the same copy operation.
static HGLOBAL CollectionDropFiles(const vector<wstring>& paths) {
    if (paths.empty()) return nullptr;
    wstring names;
    for (const auto& p : paths) { names += p; names.push_back(0); }
    names.push_back(0);
    HGLOBAL block = GlobalAlloc(GHND, sizeof(DROPFILES) + names.size() * sizeof(wchar_t));
    if (!block) return nullptr;
    auto* drop = static_cast<DROPFILES*>(GlobalLock(block));
    if (!drop) { GlobalFree(block); return nullptr; }
    drop->pFiles = sizeof(DROPFILES); drop->fWide = TRUE;
    memcpy(drop + 1, names.data(), names.size() * sizeof(wchar_t));
    GlobalUnlock(block);
    return block;
}
static void CopyCollectionFiles(int pi) {
    if (!CollectionSelectionAvailable(pi)) return;
    HGLOBAL block = CollectionDropFiles(SelPaths(pi));
    if (!block) return;
    if (OpenClipboard(g_hwnd)) {
        if (EmptyClipboard() && SetClipboardData(CF_HDROP, block)) block = nullptr;
        CloseClipboard();
    }
    if (block) GlobalFree(block);
}
// Opens a file with its usual program. A file inside a ZIP is unpacked to a temporary folder first, off the UI thread.
static void OpenFile(const wstring& p) {
    if (!fxp::zip::IsInside(p)) { ShellExecuteW(g_hwnd, L"open", p.c_str(), nullptr, Parent(p).c_str(), SW_SHOWNORMAL); return; }
    std::thread([hw = g_hwnd, p] {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (!fxp::zip::OpenItem(p, hw)) MessageBoxW(hw, (L"Could not open " + p).c_str(), L"Open", MB_OK | MB_ICONINFORMATION);
        if (SUCCEEDED(hr)) CoUninitialize();
    }).detach();
}
static void Open(int pi) {
    Tab& t = T(pi);
    auto ps = SelPaths(pi);
    if (t.collection) {
        if (!CollectionSelectionAvailable(pi)) return;
        for (int v : t.vis) {
            const auto& entry = t.e[v];
            if (entry.status != fxp::ReferenceStatus::Available || std::find(ps.begin(), ps.end(), entry.name) == ps.end()) continue;
            if (entry.dir) { if (ps.size() == 1) { NewTab(pi, entry.name); return; } }
            else ShellExecuteW(g_hwnd, L"open", entry.name.c_str(), nullptr, Parent(entry.name).c_str(), SW_SHOWNORMAL);
        }
        return;
    }
    if (ps.size() > 1) {  // several selected: open every file, like Explorer
        for (auto& p : ps) if (!IsDir(p) && !fxp::zip::IsFolder(p)) OpenFile(p);
        return;
    }
    if (ps.empty()) return;
    int row = SelectedActionRow(t);
    if (row < 0) return;
    bool isDir = t.e[t.vis[row]].dir;
    const wstring& p = ps.front();
    if (isDir || fxp::zip::IsZipFile(p)) Go(pi, p);  // a ZIP file opens in the pane, like a folder
    else OpenFile(p);
}
static void OpenCollection(int pi) {
    auto& panel = P[pi];
    auto tab = std::find_if(panel.tabs.begin(), panel.tabs.end(), [](const Tab& t) { return t.collection; });
    if (tab == panel.tabs.end()) {
        Tab t; t.id = g_nextId++; t.collection = true;
        panel.tabs.push_back(std::move(t)); panel.cur = (int)panel.tabs.size() - 1;
    } else panel.cur = (int)(tab - panel.tabs.begin());
    panel.mode = 0; g_act = pi;
    Load(T(pi));
}
static void RefreshCollections() {
    for (auto& pane : P) for (auto& tab : pane.tabs) if (tab.collection) Reload(tab);
}
static void AddToCollection(int pi) {
    if (T(pi).collection) return;
    bool changed = false;
    for (const auto& path : SelPaths(pi)) if (g_collection.add(path)) changed = true;
    if (changed) for (auto& tab : P[pi].tabs) if (tab.collection) Reload(tab);
    if (!g_collection.paths.empty()) { g_dual = true; OpenCollection(1 - pi); g_act = pi; }
}
static void RemoveFromCollection(int pi) {
    if (!T(pi).collection) return;
    for (const auto& path : SelPaths(pi)) g_collection.remove(path);
    RefreshCollections();
}
static void OpenContainingFolder(int pi) {
    if (!T(pi).collection || T(pi).nosel) return;
    wstring path = SelPath(pi);
    if (path.empty()) return;
    NewTab(pi, Parent(path));
    wstring leaf = PathFindFileNameW(path.c_str());
    if (T(pi).loading) T(pi).pendingKeep = leaf;
    else Resort(T(pi), leaf);
}
static void DropPvBitmap();
static void SyncPreview();
static int StartAsyncDelete(const vector<wstring>& rawPaths, bool permanent) {
    if (rawPaths.empty()) return 0;
    vector<wstring> normPaths, parents;
    normPaths.reserve(rawPaths.size());
    for (const auto& p : rawPaths) {
        if (p.empty()) continue;
        wstring np = Norm(p);
        normPaths.push_back(np);
        wstring par = Norm(Parent(np));
        bool seen = false;
        for (const auto& existing : parents) {
            if (_wcsicmp(existing.c_str(), par.c_str()) == 0) { seen = true; break; }
        }
        if (!seen) parents.push_back(std::move(par));
    }
    if (normPaths.empty()) return 0;
    if (g_pv && IsPreviewAffectedByDelete(g_pvPath, normPaths)) {
        ++g_pvGen; g_pvPath.clear(); g_pvD = PvData{}; g_pvName.clear(); g_pvLoading = false;
        DropPvBitmap();
        if (g_pvFloat) InvalidateRect(g_pvFloat, nullptr, FALSE);
    }
    for (int pi = 0; pi < 2; ++pi) {
        for (auto& t : P[pi].tabs) {
            if (t.collection || t.path == PC || !t.cancel) continue;
            bool affected = false;
            wstring nf = Norm(t.path);
            for (const auto& par : parents) {
                if (_wcsicmp(nf.c_str(), par.c_str()) == 0) { affected = true; break; }
            }
            if (!affected) {
                for (const auto& p : normPaths) {
                    if (IsSameOrUnderPath(nf, p)) { affected = true; break; }
                }
            }
            if (affected) {
                t.cancel->store(true);
                if (!t.loading && !t.refreshing) t.cancel = std::make_shared<std::atomic<bool>>(false);
            }
        }
    }
    const int jobId = g_nextDeleteJobId++;
    g_deleteJobs.push_back(DeleteJob{jobId, normPaths, parents, permanent});
    ++g_bgDeleteCount;
    if (g_hwnd && IsWindow(g_hwnd)) InvalidateRect(g_hwnd, nullptr, FALSE);
    HWND hw = g_hwnd;
    vector<wstring> pathsCopy = rawPaths;
    bool silent = g_deleteSilentForTest;
    auto runner = g_deleteRunnerForTest;
    std::thread([hw, jobId, paths = std::move(pathsCopy), parents = std::move(parents), normPaths = std::move(normPaths), permanent, silent, runner]() mutable {
        HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        bool ok = false, aborted = false;
        if (runner) {
            ok = runner(paths, permanent, aborted);
        } else {
            size_t chars = 1;
            for (const auto& s : paths) chars += s.size() + 1;
            wstring from;
            from.reserve(chars);
            for (const auto& s : paths) { from += s; from.push_back(0); }
            from.push_back(0);
            SHFILEOPSTRUCTW s{};
            s.hwnd = silent ? nullptr : hw;
            s.wFunc = FO_DELETE;
            s.pFrom = from.c_str();
            s.fFlags = permanent ? 0 : FOF_ALLOWUNDO;
            if (silent) s.fFlags |= FOF_SILENT | FOF_NOCONFIRMATION | FOF_NOERRORUI;
            int rc = SHFileOperationW(&s);
            aborted = (s.fAnyOperationsAborted != FALSE);
            ok = (rc == 0 && !aborted);
        }
        if (SUCCEEDED(comHr)) CoUninitialize();
        --g_bgDeleteCount;
        auto* msg = new DeleteDoneMsg{jobId, std::move(parents), std::move(normPaths), ok, aborted};
        if (!hw || !IsWindow(hw) || !PostMessageW(hw, WM_APP + 23, 0, (LPARAM)msg)) delete msg;
    }).detach();
    return jobId;
}
static void ApplyDeleteDone(DeleteDoneMsg* m) {
    if (!m) return;
    g_deleteJobs.erase(
        std::remove_if(g_deleteJobs.begin(), g_deleteJobs.end(), [&](const DeleteJob& j) { return j.id == m->jobId; }),
        g_deleteJobs.end());
    for (int pi = 0; pi < 2; ++pi) {
        for (auto& t : P[pi].tabs) {
            if (P[pi].mode == 4 && !P[pi].tabs.empty() && &t == &T(pi)) continue;
            if (t.collection) { Reload(t); continue; }
            if (t.path == PC) continue;
            wstring nf = Norm(t.path);
            if (!t.sq.empty()) {
                bool searchAffected = false;
                for (const auto& p : m->paths) {
                    if (IsSameOrUnderPath(p, nf) || IsSameOrUnderPath(nf, p)) { searchAffected = true; break; }
                }
                if (searchAffected) {
                    wstring keep = (!t.nosel && t.sel < (int)t.vis.size()) ? t.e[t.vis[t.sel]].name : L"";
                    t.e.erase(std::remove_if(t.e.begin(), t.e.end(), [&](const Entry& e) {
                        return GetFileAttributesW(RowPath(t, e).c_str()) == INVALID_FILE_ATTRIBUTES;
                    }), t.e.end());
                    Resort(t, keep);
                }
                continue;
            }
            bool affected = false;
            for (const auto& par : m->parents) {
                if (_wcsicmp(nf.c_str(), par.c_str()) == 0) { affected = true; break; }
            }
            if (!affected) {
                for (const auto& p : m->paths) {
                    if (IsSameOrUnderPath(nf, p)) { affected = true; break; }
                }
            }
            if (!affected) continue;
            if (!IsDir(t.path)) {
                wstring up = t.path;
                while (up != PC && !IsDir(up)) {
                    wstring prev = up;
                    up = Parent(up);
                    if (up == prev) { up = PC; break; }
                }
                t.path = up;
                Load(t);
            } else {
                ReloadAsync(t);
            }
        }
    }
    SyncPreview();
    if (g_hwnd && IsWindow(g_hwnd)) InvalidateRect(g_hwnd, nullptr, FALSE);
    delete m;
}
// FXP never writes into an archive.
static void ZipReadOnly(HWND hw) {
    MessageBoxW(hw, L"FXP opens ZIP files read-only. Copy the files out (Ctrl+F6) to change them.", L"ZIP archive", MB_OK | MB_ICONINFORMATION);
}
static void FileOp(UINT op, const vector<wstring>& from, const wstring& to, FILEOP_FLAGS fl) {
    bool zip = !to.empty() && fxp::zip::IsWithin(to);
    for (auto& f : from) zip |= fxp::zip::IsInside(f);
    if (zip) { ZipReadOnly(g_hwnd); return; }
    if (op == FO_DELETE) { StartAsyncDelete(from, (fl & FOF_ALLOWUNDO) == 0); return; }
    wstring f;
    for (auto& s : from) { f += s; f.push_back(0); }
    f.push_back(0);
    wstring d = to; d.push_back(0); d.push_back(0);
    SHFILEOPSTRUCTW s{};
    s.hwnd = g_hwnd; s.wFunc = op; s.pFrom = f.c_str();
    s.pTo = to.empty() ? nullptr : d.c_str(); s.fFlags = fl;
    SHFileOperationW(&s);
    Reload(T(0)); Reload(T(1));
}
static void FileOp(UINT op, const wstring& from, const wstring& to, FILEOP_FLAGS fl) { FileOp(op, vector<wstring>{from}, to, fl); }

// Copy and move run on the parallel engine (fastcopy.h); what it leaves (links, a folder into itself,
// files in use or denied) goes to the shell, which can ask or elevate.
static fxp::fastcopy::Resolve AskClash(HWND hw, size_t n, const wstring& first) {
    wstring msg = n == 1 ? L"\"" + first + L"\" already exists here."
                         : std::to_wstring(n) + L" items already exist here, including \"" + first + L"\".";
    msg += L"\n\nYes: replace\nNo: keep both\nCancel: stop";
    int r = MessageBoxW(hw, msg.c_str(), L"FXP", MB_YESNOCANCEL | MB_ICONQUESTION);
    using fxp::fastcopy::Resolve;
    return r == IDYES ? Resolve::Replace : r == IDNO ? Resolve::KeepBoth : Resolve::Cancel;
}
// Blocking; needs COM on the calling thread for the progress window. silent: no windows (tests).
static bool RunTransfer(HWND hw, bool move, const vector<wstring>& from, const wstring& to, bool silent) {
    // ZIP archives: never written to; files come out through Windows' ZIP folder, which shows its own progress
    bool fromZip = std::any_of(from.begin(), from.end(), [](const wstring& f) { return fxp::zip::IsInside(f); });
    if (fxp::zip::IsWithin(to) || (fromZip && move)) { if (!silent) ZipReadOnly(hw); return false; }
    if (fromZip) return fxp::zip::Extract(from, to, silent ? nullptr : hw);
    fxp::fastcopy::Progress pr;
    fxp::fastcopy::AskFn ask;
    if (!silent) ask = [hw](size_t n, const wstring& f) { return AskClash(hw, n, f); };
    IProgressDialog* dlg = nullptr;
    if (!silent && SUCCEEDED(CoCreateInstance(CLSID_ProgressDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        dlg->SetTitle(move ? L"Moving" : L"Copying");
        dlg->SetLine(1, (L"To " + to).c_str(), TRUE, nullptr);
        dlg->StartProgressDialog(hw, nullptr, PROGDLG_NORMAL | PROGDLG_AUTOTIME, nullptr);
    }
    fxp::fastcopy::Outcome out;
    std::atomic<bool> fin{false};
    std::thread work([&] { out = fxp::fastcopy::Transfer(move, from, to, pr, ask); fin = true; });
    while (!fin) {
        if (dlg) {
            if (dlg->HasUserCancelled()) pr.cancel = true;
            dlg->SetProgress64(pr.done, std::max<uint64_t>(pr.total, 1));
        }
        Sleep(dlg ? 100 : 5);
    }
    work.join();
    if (dlg) { dlg->StopProgressDialog(); dlg->Release(); }
    if (out.cancelled) return false;
    bool ok = true;
    auto shell = [&](const vector<wstring>& items, const wstring& dest) {
        wstring f;
        bool beside = false;
        for (const auto& s : items) { f += s; f.push_back(0); beside |= _wcsicmp(Parent(s).c_str(), dest.c_str()) == 0; }
        f.push_back(0);
        wstring d = dest; d.push_back(0); d.push_back(0);
        SHFILEOPSTRUCTW s{};
        s.hwnd = silent ? nullptr : hw;
        s.wFunc = move ? FO_MOVE : FO_COPY;
        s.pFrom = f.c_str(); s.pTo = d.c_str();
        s.fFlags = FOF_ALLOWUNDO;
        if (beside && !move) s.fFlags |= FOF_RENAMEONCOLLISION;
        if (silent) s.fFlags |= FOF_SILENT | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_NOCONFIRMMKDIR;
        if (SHFileOperationW(&s) != 0 || s.fAnyOperationsAborted) ok = false;
    };
    if (!out.whole.empty()) shell(out.whole, to);
    std::map<wstring, vector<wstring>> byDir;
    for (const auto& [f, d] : out.failed) byDir[d].push_back(f);
    for (const auto& [d, fs] : byDir) shell(fs, d);
    return ok;
}
static std::atomic<int> g_bgTransferCount{0};
// Runs a transfer off the UI thread; the window reloads its tabs when it ends (WM_APP + 24).
static void StartTransfer(bool move, vector<wstring> from, wstring to) {
    if (from.empty() || to.empty()) return;
    HWND hw = g_hwnd;
    ++g_bgTransferCount;
    std::thread([hw, move, from = std::move(from), to = std::move(to)] {
        struct Guard { ~Guard() { --g_bgTransferCount; } } guard;
        HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        RunTransfer(hw, move, from, to, false);
        if (SUCCEEDED(hr)) CoUninitialize();
        if (hw && IsWindow(hw)) PostMessageW(hw, WM_APP + 24, 0, 0);
    }).detach();
}
static void SetClipText(const wstring& s) {
    if (!OpenClipboard(g_hwnd)) return;
    EmptyClipboard();
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (s.size() + 1) * sizeof(wchar_t));
    if (g) { memcpy(GlobalLock(g), s.c_str(), (s.size() + 1) * sizeof(wchar_t)); GlobalUnlock(g); SetClipboardData(CF_UNICODETEXT, g); }
    CloseClipboard();
}
// Absolute PIDLs for a list of paths; the caller frees them with FreePidls.
static vector<PIDLIST_ABSOLUTE> Pidls(const vector<wstring>& ps) {
    vector<PIDLIST_ABSOLUTE> r;
    for (auto& p : ps) { PIDLIST_ABSOLUTE pl = nullptr; if (SUCCEEDED(SHParseDisplayName(p.c_str(), nullptr, &pl, 0, nullptr))) r.push_back(pl); }
    return r;
}
static void FreePidls(vector<PIDLIST_ABSOLUTE>& v) { for (auto p : v) CoTaskMemFree(p); v.clear(); }
// IContextMenu for several items that share one parent folder (items elsewhere, e.g. in search results, are left out).
static void* ItemsUI(const vector<PIDLIST_ABSOLUTE>& pl, IShellFolder*& sf, REFIID riid) {
    sf = nullptr;
    if (pl.empty()) return nullptr;
    PCUITEMID_CHILD c0 = nullptr;
    if (FAILED(SHBindToParent(pl[0], IID_PPV_ARGS(&sf), &c0))) return nullptr;
    PIDLIST_ABSOLUTE par = ILClone(pl[0]); ILRemoveLastID(par);
    vector<PCUITEMID_CHILD> kids;
    for (auto p : pl) {
        PIDLIST_ABSOLUTE pp = ILClone(p); ILRemoveLastID(pp);
        if (ILIsEqual(pp, par)) kids.push_back(ILFindLastID(p));
        ILFree(pp);
    }
    ILFree(par);
    void* o = nullptr;
    sf->GetUIObjectOf(g_hwnd, (UINT)kids.size(), kids.data(), riid, nullptr, &o);
    return o;
}
static IContextMenu* ItemsMenu(const vector<PIDLIST_ABSOLUTE>& pl, IShellFolder*& sf) { return (IContextMenu*)ItemsUI(pl, sf, IID_IContextMenu); }
// Run a shell verb ("copy", "cut", "paste", "properties") on the items, or on a folder's background (paste, folder properties),
// so the clipboard and dialogs behave exactly like Explorer's.
static void ShellVerb(const vector<wstring>& items, const char* verb, bool background) {
    auto pl = Pidls(items);
    if (pl.empty()) return;
    IShellFolder* sf = nullptr; IContextMenu* cm = nullptr;
    if (background) {
        if (SUCCEEDED(SHBindToObject(nullptr, pl[0], nullptr, IID_PPV_ARGS(&sf)))) sf->CreateViewObject(g_hwnd, IID_PPV_ARGS(&cm));
    } else cm = ItemsMenu(pl, sf);
    if (cm) {
        HMENU m = CreatePopupMenu();
        cm->QueryContextMenu(m, 0, 1, 0x7FFF, CMF_NORMAL);
        CMINVOKECOMMANDINFO ci{sizeof ci};
        ci.hwnd = g_hwnd; ci.lpVerb = verb; ci.nShow = SW_SHOWNORMAL;
        cm->InvokeCommand(&ci);
        DestroyMenu(m); cm->Release();
        SetTimer(g_hwnd, 77, 900, nullptr);  // pick up pastes and renames done by the shell
    }
    if (sf) sf->Release();
    FreePidls(pl);
}
static void ShellVerb(const wstring& p, const char* verb, bool background) { ShellVerb(vector<wstring>{p}, verb, background); }
// Pastes files from the clipboard with the parallel engine; anything else (virtual items) goes to the shell.
static void PasteInto(const wstring& dir) {
    if (fxp::zip::IsWithin(dir)) { ZipReadOnly(g_hwnd); return; }  // the shell's paste would write into the archive
    vector<wstring> files;
    bool cut = false;
    if (OpenClipboard(g_hwnd)) {
        if (HANDLE h = GetClipboardData(CF_HDROP)) {
            HDROP d = (HDROP)h;
            UINT n = DragQueryFileW(d, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < n; ++i) {
                wstring p(DragQueryFileW(d, i, nullptr, 0), L'\0');
                DragQueryFileW(d, i, p.data(), (UINT)p.size() + 1);
                files.push_back(p);
            }
            static UINT effFmt = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
            if (HANDLE e = GetClipboardData(effFmt)) {
                if (auto* v = (DWORD*)GlobalLock(e)) { cut = (*v & DROPEFFECT_MOVE) != 0; GlobalUnlock(e); }
            }
            if (cut && !files.empty()) EmptyClipboard();  // a cut pastes once, like Explorer
        }
        CloseClipboard();
    }
    if (files.empty()) ShellVerb(dir, "paste", true);
    else StartTransfer(cut, std::move(files), dir);
}
static void Back(int pi) {
    Tab& t = T(pi);
    if (t.back.empty()) return;
    Go(pi, t.back.back(), BrowseMove::Back);
}
static void Fwd(int pi) {
    Tab& t = T(pi);
    if (t.fwd.empty()) return;
    Go(pi, t.fwd.back(), BrowseMove::Forward);
}
static void SetFilter(int pi, const wstring& f) {
    Tab& t = T(pi); t.filter = f;
    Resort(t, L"");
}

// ---- search (Ctrl+F) ----
// Everything's index answers (es.exe, so the Everything service must be running); its query syntax passes straight through
// (spaces = AND, !x = NOT, *.txt, ext:, size:, dm: ...). Network folders, or no es.exe / Everything not running, fall back to a
// plain recursive name scan (terms, !term, wildcards only). Note: Everything only knows volumes it indexes, so an
// unindexed volume returns nothing instead of falling back.
struct SearchMsg { int tabId; wstring path, q; vector<Entry> e; bool capped; std::shared_ptr<std::atomic<bool>> token; };
static const size_t SEARCH_MAX = 5000;

static wstring FindEs() {
    wstring path = fxp::ai::Env(L"PATH");
    wchar_t b[MAX_PATH];
    if (!path.empty()) {
        DWORD len = SearchPathW(path.c_str(), L"es.exe", nullptr, MAX_PATH, b, nullptr);
        if (len && len < MAX_PATH) return b;
    }
    for (const wchar_t* d : {L"%ProgramFiles%\\Everything\\es.exe", L"%ProgramFiles(x86)%\\Everything\\es.exe",
                             L"%LOCALAPPDATA%\\Microsoft\\WinGet\\Links\\es.exe"}) {
        ExpandEnvironmentStringsW(d, b, MAX_PATH);
        if (GetFileAttributesW(b) != INVALID_FILE_ATTRIBUTES) return b;
    }
    return L"";
}
static bool EverythingSearch(const wstring& base, const wstring& q, vector<wstring>& out, const std::atomic<bool>& stop) {
    wstring es = FindEs();
    if (es.empty()) return false;
    wchar_t tmp[MAX_PATH], tf[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp); GetTempFileNameW(tmp, L"fxs", 0, tf);
    wstring bq = base + (base.back() == L'\\' ? L"\\" : L"");  // a root like C:\ would otherwise escape the closing quote
    wstring cmd = L"\"" + es + L"\" -n " + std::to_wstring(SEARCH_MAX + 1) + L" -path \"" + bq + L"\" -export-txt \"" + tf + L"\" -utf8-bom " + q;
    STARTUPINFOW si{sizeof si}; PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) { DeleteFileW(tf); return false; }
    while (WaitForSingleObject(pi.hProcess, 40) == WAIT_TIMEOUT)
        if (stop.load()) { TerminateProcess(pi.hProcess, 1); break; }
    DWORD rc = 1; GetExitCodeProcess(pi.hProcess, &rc);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    bool ok = rc == 0 && !stop.load();  // nonzero: Everything isn't running (or es.exe rejected the query)
    if (ok) {
        HANDLE f = CreateFileW(tf, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            std::string raw(GetFileSize(f, nullptr), '\0'); DWORD got = 0;
            ReadFile(f, raw.data(), (DWORD)raw.size(), &got, nullptr); CloseHandle(f);
            size_t o = raw.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
            int n = MultiByteToWideChar(CP_UTF8, 0, raw.data() + o, (int)(got - o), nullptr, 0);
            wstring w(n, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, raw.data() + o, (int)(got - o), w.data(), n);
            for (size_t a = 0; a < w.size();) {
                size_t b = w.find(L'\n', a); if (b == wstring::npos) b = w.size();
                wstring line = w.substr(a, b - a);
                while (!line.empty() && line.back() == L'\r') line.pop_back();
                if (!line.empty()) out.push_back(std::move(line));
                a = b + 1;
            }
        }
    }
    DeleteFileW(tf);
    return ok;
}
static void ScanSearch(const wstring& base, const wstring& q, vector<wstring>& out, const std::atomic<bool>& stop, bool sub = true) {
    vector<wstring> terms;
    for (size_t a = 0; a < q.size();) {
        while (a < q.size() && q[a] == L' ') a++;
        size_t b = q.find(L' ', a); if (b == wstring::npos) b = q.size();
        if (b > a) { wstring t = q.substr(a, b - a); t.erase(std::remove(t.begin(), t.end(), L'"'), t.end()); if (!t.empty()) terms.push_back(t); }
        a = b;
    }
    auto hit = [&](const wchar_t* name) {
        for (auto t : terms) {
            bool neg = t[0] == L'!'; if (neg) t.erase(0, 1);
            if (t.empty()) continue;
            bool m = t.find_first_of(L"*?") != wstring::npos ? PathMatchSpecW(name, t.c_str()) != 0 : StrStrIW(name, t.c_str()) != nullptr;
            if (m == neg) return false;
        }
        return true;
    };
    vector<wstring> dirs{base};
    while (!dirs.empty() && out.size() <= SEARCH_MAX && !stop.load()) {
        wstring d = std::move(dirs.back()); dirs.pop_back();
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileExW(Join(d, L"*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            wstring full = Join(d, fd.cFileName);
            if (hit(fd.cFileName)) out.push_back(full);
            if (sub && (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) dirs.push_back(std::move(full));
        } while (FindNextFileW(h, &fd) && !stop.load());
        FindClose(h);
    }
}
static fxp::findit::FindItClient g_findit;
static bool FindItSearch(const wstring& base, const wstring& q, vector<wstring>& out, const std::atomic<bool>& stop) {
    if (!g_findit.IsReady() || !fxp::findit::IsLocalFixedPath(base)) return false;
    fxp::findit::FindItResults res;
    if (!g_findit.QuerySync(q, base, SEARCH_MAX + 1, res, stop, 8000)) return false;
    out.reserve(res.hits.size());
    for (auto& hit : res.hits) out.push_back(std::move(hit.path));
    return true;
}
static void StartSearch(int pi, const wstring& q) {
    if (T(pi).collection) return;
    Tab& t = T(pi);
    if (t.cancel) t.cancel->store(true);
    t.cancel = std::make_shared<std::atomic<bool>>(false);
    t.sq = q; t.ssub = g_searchSub != 0; t.scap = false; t.err = false; t.loading = true; t.filter.clear(); t.types.clear(); t.invertTypes = false;
    t.e.clear(); t.vis.clear(); t.sel = 0; t.top = 0; t.msel.clear(); t.nosel = false;
    HWND hw = g_hwnd; int id = t.id; wstring base = t.path; bool hid = g_showHidden != 0, sub = t.ssub; auto tok = t.cancel;
    std::thread([hw, id, base, q, hid, sub, tok] {
        vector<wstring> r;
        bool net = base.rfind(L"\\\\", 0) == 0 || (base.size() >= 2 && base[1] == L':' && GetDriveTypeW((base.substr(0, 2) + L"\\").c_str()) == DRIVE_REMOTE);
        if (!sub || net || (!FindItSearch(base, q, r, *tok) && !EverythingSearch(base, q, r, *tok))) { r.clear(); if (!tok->load()) ScanSearch(base, q, r, *tok, sub); }  // one folder is a single listing; Everything's -path always goes into subfolders
        if (tok->load()) return;
        auto* m = new SearchMsg{id, base, q, {}, r.size() > SEARCH_MAX, tok};
        size_t skip = base.size() + (base.back() == L'\\' ? 0 : 1);
        for (auto& full : r) {
            if (m->e.size() >= SEARCH_MAX) break;
            WIN32_FILE_ATTRIBUTE_DATA a;
            if (full.size() <= skip || _wcsnicmp(full.c_str(), base.c_str(), base.size()) != 0 || !GetFileAttributesExW(full.c_str(), GetFileExInfoStandard, &a)) continue;  // outside the folder or gone from disk
            if (!hid && (a.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)) continue;
            Entry e;
            e.name = full.substr(skip);
            e.dir = a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
            e.mt = a.ftLastWriteTime;
            e.cloud = (a.dwFileAttributes & (0x400000 | 0x40000 | 0x1000)) != 0;
            if (e.dir) e.type = L"Dir";
            else { e.type = TypeOf(e.name) + (e.cloud ? L" ☁" : L""); e.size = ((long long)a.nFileSizeHigh << 32) | a.nFileSizeLow; }
            m->e.push_back(std::move(e));
        }
        if (!PostMessageW(hw, WM_APP + 10, 0, (LPARAM)m)) delete m;
    }).detach();
}
static void ApplySearch(SearchMsg* m) {
    for (auto& p : P)
        for (auto& t : p.tabs)
            if (t.id == m->tabId && t.path == m->path && t.sq == m->q && t.loading && t.cancel == m->token) {
                t.e = std::move(m->e); t.scap = m->capped; t.loading = false;
                Resort(t, L"");
            }
    delete m;
}

// ---- quick look ----
static bool TextExt(const wstring& name) {
    static const wchar_t* ex[] = {L".txt", L".md", L".json", L".xml", L".html", L".htm", L".css", L".js", L".ts", L".cpp", L".c", L".h",
                                  L".hpp", L".py", L".bat", L".cmd", L".ps1", L".ini", L".cfg", L".log", L".csv", L".yaml", L".yml",
                                  L".toml", L".rs", L".go", L".java", L".cs", L".sh", L".lua", L".sql", L".rc", L".gitignore"};
    for (auto* e : ex) {
        size_t n = wcslen(e);
        if (name.size() >= n && _wcsicmp(name.c_str() + name.size() - n, e) == 0) return true;
    }
    return false;
}
static bool ReadText(const wstring& p, wstring& out) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    vector<char> b(65536); DWORD n = 0;
    ReadFile(h, b.data(), (DWORD)b.size(), &n, nullptr);
    CloseHandle(h);
    if (n >= 2 && (uint8_t)b[0] == 0xFF && (uint8_t)b[1] == 0xFE) out.assign((wchar_t*)(b.data() + 2), (n - 2) / 2);
    else {
        for (DWORD i = 0; i < n && i < 2000; i++) if (!b[i]) return false;  // binary
        int off = (n >= 3 && (uint8_t)b[0] == 0xEF && (uint8_t)b[1] == 0xBB && (uint8_t)b[2] == 0xBF) ? 3 : 0;
        int len = MultiByteToWideChar(CP_UTF8, 0, b.data() + off, (int)n - off, nullptr, 0);
        out.resize(len);
        if (len) MultiByteToWideChar(CP_UTF8, 0, b.data() + off, (int)n - off, out.data(), len);
    }
    wstring clean; int lines = 0;
    for (size_t i = 0, col = 0; i < out.size() && lines < 150; i++) {
        wchar_t c = out[i];
        if (c == L'\r') continue;
        if (c == L'\t') { clean += L"    "; col += 4; continue; }
        if (c == L'\n') { clean += c; lines++; col = 0; continue; }
        if (col++ < 240) clean += c;
    }
    out = clean;
    return true;
}
static bool GrabThumb(const wstring& path, int sz, PvData& d) {
    IShellItemImageFactory* f = nullptr;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&f)))) return false;
    HBITMAP hb = nullptr;
    HRESULT hr = f->GetImage(SIZE{sz, sz}, SIIGBF_BIGGERSIZEOK, &hb);
    f->Release();
    if (FAILED(hr) || !hb) return false;
    BITMAP bm{}; GetObject(hb, sizeof bm, &bm);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = bm.bmWidth; bi.bmiHeader.biHeight = -bm.bmHeight;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    d.w = bm.bmWidth; d.h = bm.bmHeight; d.px.assign((size_t)d.w * d.h * 4, 0);
    HDC dc = GetDC(nullptr);
    GetDIBits(dc, hb, 0, d.h, d.px.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc); DeleteObject(hb);
    bool anyAlpha = false;
    for (size_t i = 3; i < d.px.size(); i += 4) if (d.px[i]) { anyAlpha = true; break; }
    if (!anyAlpha) for (size_t i = 3; i < d.px.size(); i += 4) d.px[i] = 255;
    d.kind = 1;
    return true;
}
// ---- 3D model preview (.obj, .stl): loaded off the UI thread, drawn by a small software rasterizer you can rotate ----
static float g_pvYaw = 0.6f, g_pvPitch = 0.35f, g_pvZoom = 1.f;
static bool g_meshDirty = true, g_dragMesh = false;
static int g_meshW = 0, g_meshH = 0, g_mx = 0, g_my = 0;
static struct ID2D1Bitmap* g_meshBmp = nullptr;
static bool MeshExt(const wstring& name) {
    wstring e = PathFindExtensionW(name.c_str());
    return _wcsicmp(e.c_str(), L".obj") == 0 || _wcsicmp(e.c_str(), L".stl") == 0;
}
static bool LoadMesh(const wstring& p, PvData& d) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{}; GetFileSizeEx(h, &sz);
    if (sz.QuadPart > (150ll << 20)) { CloseHandle(h); d.note = L"Model too large to preview"; return true; }
    vector<char> b((size_t)sz.QuadPart + 1, 0); DWORD got = 0;
    BOOL ok = ReadFile(h, b.data(), (DWORD)sz.QuadPart, &got, nullptr);
    CloseHandle(h);
    if (!ok) return false;
    size_t n = got;
    bool stl = _wcsicmp(PathFindExtensionW(p.c_str()), L".stl") == 0;
    vector<float>& v = d.mv; vector<uint32_t>& ix = d.mi;
    if (stl) {
        uint32_t nt = n >= 84 ? *(uint32_t*)(b.data() + 80) : 0;
        if (n >= 84 && 84 + 50ull * nt == n) {  // binary STL: 50 bytes per triangle
            for (uint32_t t = 0; t < nt; t++) {
                const float* f = (const float*)(b.data() + 84 + 50ull * t + 12);
                for (int k = 0; k < 9; k++) v.push_back(f[k]);
            }
        } else {  // ASCII STL
            const char* s = b.data();
            while ((s = strstr(s, "vertex")) != nullptr) {
                char* e = nullptr; s += 6;
                for (int k = 0; k < 3; k++) { v.push_back(strtof(s, &e)); s = e; }
            }
        }
        for (uint32_t i = 0; i < v.size() / 3; i++) ix.push_back(i);
    } else {  // OBJ: v lines, f lines (any polygon, fan-triangulated, negative indices allowed)
        const char* s = b.data();
        while (*s) {
            const char* ln = s;
            while (*s && *s != '\n') s++;
            if (ln[0] == 'v' && (ln[1] == ' ' || ln[1] == '\t')) {
                char* e = nullptr; const char* q = ln + 1;
                for (int k = 0; k < 3; k++) { v.push_back(strtof(q, &e)); q = e; }
            } else if (ln[0] == 'f' && (ln[1] == ' ' || ln[1] == '\t')) {
                vector<uint32_t> poly; const char* q = ln + 1; int nv = (int)(v.size() / 3);
                while (q < s) {
                    while (q < s && (*q == ' ' || *q == '\t')) q++;
                    if (q >= s || *q == '\r') break;
                    char* e = nullptr; long id = strtol(q, &e, 10);
                    if (e == q) break;
                    id = id < 0 ? nv + id : id - 1;
                    if (id >= 0 && id < nv) poly.push_back((uint32_t)id);
                    q = e;
                    while (q < s && *q != ' ' && *q != '\t') q++;  // skip /vt/vn
                }
                for (size_t k = 2; k < poly.size(); k++) { ix.push_back(poly[0]); ix.push_back(poly[k - 1]); ix.push_back(poly[k]); }
            }
            if (*s) s++;
        }
    }
    size_t nvx = v.size() / 3;
    if (!nvx || ix.size() < 3) { v.clear(); ix.clear(); d.note = L"No mesh found in this file"; return true; }
    float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
    for (size_t i = 0; i < nvx; i++) for (int k = 0; k < 3; k++) { mn[k] = std::min(mn[k], v[3 * i + k]); mx[k] = std::max(mx[k], v[3 * i + k]); }
    float ext = std::max({mx[0] - mn[0], mx[1] - mn[1], mx[2] - mn[2], 1e-9f});
    for (size_t i = 0; i < nvx; i++) for (int k = 0; k < 3; k++) v[3 * i + k] = (v[3 * i + k] - (mn[k] + mx[k]) / 2) * 2.f / ext;
    d.kind = 3;
    return true;
}
// Flat-shaded, z-buffered orthographic render of the current mesh at the current yaw/pitch/zoom into premultiplied BGRA.
static void RenderMesh(int W, int H, const PvData& d, vector<uint8_t>& out, bool fast) {
    out.assign((size_t)W * H * 4, 0);
    size_t nv = d.mv.size() / 3;
    if (!nv) return;
    float cy = cosf(g_pvYaw), sy = sinf(g_pvYaw), cp = cosf(g_pvPitch), sp = sinf(g_pvPitch), sc = std::min(W, H) * 0.36f * g_pvZoom;
    vector<float> rx(nv), ry(nv), rz(nv);
    for (size_t i = 0; i < nv; i++) {
        float x = d.mv[3 * i], y = d.mv[3 * i + 1], z = d.mv[3 * i + 2];
        float x1 = cy * x + sy * z, z1 = -sy * x + cy * z;
        rx[i] = W / 2.f + x1 * sc; ry[i] = H / 2.f - (cp * y - sp * z1) * sc; rz[i] = (sp * y + cp * z1) * sc;  // larger z = nearer the viewer; same scale as x and y so the normals come out right
    }
    vector<float> zb((size_t)W * H, -1e30f);
    const float L[3] = {0.35f, 0.55f, 0.76f};
    // At rest every triangle is drawn. While dragging a huge model only every step-th is, each grown to cover the gaps.
    size_t nt = d.mi.size() / 3, step = fast ? nt / 200000 + 1 : 1;
    float grow = step > 1 ? sqrtf((float)step) : 1.f;
    auto edge = [](float ax, float ay, float bx, float by, float cx, float cyy) { return (bx - ax) * (cyy - ay) - (by - ay) * (cx - ax); };
    for (size_t t = 0; t < nt; t += step) {
        uint32_t a = d.mi[3 * t], b = d.mi[3 * t + 1], c = d.mi[3 * t + 2];
        float ux = rx[b] - rx[a], uy = -(ry[b] - ry[a]), uz = rz[b] - rz[a], vx = rx[c] - rx[a], vy = -(ry[c] - ry[a]), vz = rz[c] - rz[a];
        float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx, nl = sqrtf(nx * nx + ny * ny + nz * nz);
        if (nl < 1e-12f) continue;
        float shade = 0.22f + 0.78f * fabsf((nx * L[0] + ny * L[1] + nz * L[2]) / nl);
        uint8_t R8 = (uint8_t)(200 * shade), G8 = (uint8_t)(212 * shade), B8 = (uint8_t)(235 * shade);
        float ax = rx[a], ay = ry[a], bx = rx[b], by = ry[b], cx = rx[c], cyy = ry[c];
        if (grow > 1.f) {
            float mx = (ax + bx + cx) / 3, my = (ay + by + cyy) / 3;
            ax = mx + (ax - mx) * grow; ay = my + (ay - my) * grow; bx = mx + (bx - mx) * grow; by = my + (by - my) * grow;
            cx = mx + (cx - mx) * grow; cyy = my + (cyy - my) * grow;
        }
        float area = edge(ax, ay, bx, by, cx, cyy);
        if (fabsf(area) < 1e-6f) continue;
        int x0 = std::max(0, (int)floorf(std::min({ax, bx, cx}))), x1 = std::min(W - 1, (int)ceilf(std::max({ax, bx, cx})));
        int y0 = std::max(0, (int)floorf(std::min({ay, by, cyy}))), y1 = std::min(H - 1, (int)ceilf(std::max({ay, by, cyy})));
        for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
            float px = x + .5f, py = y + .5f;
            float w0 = edge(bx, by, cx, cyy, px, py) / area, w1 = edge(cx, cyy, ax, ay, px, py) / area, w2 = 1 - w0 - w1;
            if (w0 < 0 || w1 < 0 || w2 < 0) continue;
            float z = w0 * rz[a] + w1 * rz[b] + w2 * rz[c];
            size_t o = (size_t)y * W + x;
            if (z <= zb[o]) continue;
            zb[o] = z;
            uint8_t* q = &out[o * 4]; q[0] = B8; q[1] = G8; q[2] = R8; q[3] = 255;
        }
    }
}
// ---- PDF preview: Windows' own PDF renderer (Windows.Data.Pdf) draws one page to a PNG, WIC decodes it ----
static int g_pvPage = 0;       // page shown for the previewed PDF
static bool g_pvForce = false;  // reload the same file (page changed)
static bool PdfExt(const wstring& name) { return _wcsicmp(PathFindExtensionW(name.c_str()), L".pdf") == 0; }
static bool RenderPdf(const wstring& path, int page, PvData& d) {
    namespace wp = winrt::Windows::Data::Pdf;
    namespace ws = winrt::Windows::Storage;
    try {
        auto file = ws::StorageFile::GetFileFromPathAsync(path).get();
        auto doc = wp::PdfDocument::LoadFromFileAsync(file).get();
        uint32_t count = doc.PageCount();
        if (!count) return false;
        auto pg = doc.GetPage(std::clamp<uint32_t>((uint32_t)std::max(page, 0), 0, count - 1));
        auto sz = pg.Size();
        float sc = 1100.f / std::max(std::max(sz.Width, sz.Height), 1.f);  // longest side about 1100 px
        wp::PdfPageRenderOptions opt;
        opt.DestinationWidth((uint32_t)std::max(1.f, sz.Width * sc));
        opt.DestinationHeight((uint32_t)std::max(1.f, sz.Height * sc));
        opt.BackgroundColor(winrt::Windows::UI::Color{255, 255, 255, 255});
        ws::Streams::InMemoryRandomAccessStream st;
        pg.RenderToStreamAsync(st, opt).get();
        uint32_t len = (uint32_t)st.Size();
        ws::Streams::DataReader rd(st.GetInputStreamAt(0));
        rd.LoadAsync(len).get();
        vector<uint8_t> png(len);
        rd.ReadBytes(winrt::array_view<uint8_t>(png));
        // PNG -> premultiplied BGRA
        IWICImagingFactory* wic = nullptr;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return false;
        IWICStream* ms = nullptr; IWICBitmapDecoder* dec = nullptr; IWICBitmapFrameDecode* fr = nullptr; IWICFormatConverter* cv = nullptr;
        bool ok = false;
        if (SUCCEEDED(wic->CreateStream(&ms)) && SUCCEEDED(ms->InitializeFromMemory(png.data(), len)) &&
            SUCCEEDED(wic->CreateDecoderFromStream(ms, nullptr, WICDecodeMetadataCacheOnDemand, &dec)) && SUCCEEDED(dec->GetFrame(0, &fr)) &&
            SUCCEEDED(wic->CreateFormatConverter(&cv)) &&
            SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
            UINT w = 0, h = 0; cv->GetSize(&w, &h);
            d.px.assign((size_t)w * h * 4, 0);
            if (SUCCEEDED(cv->CopyPixels(nullptr, w * 4, (UINT)d.px.size(), d.px.data()))) { d.w = (int)w; d.h = (int)h; d.kind = 1; d.pages = (int)count; ok = true; }
        }
        for (IUnknown* u : {(IUnknown*)cv, (IUnknown*)fr, (IUnknown*)dec, (IUnknown*)ms, (IUnknown*)wic}) if (u) u->Release();
        return ok;
    } catch (...) { return false; }
}
static void DropPvBitmap() {
    if (g_pvBmp) { g_pvBmp->Release(); g_pvBmp = nullptr; }
    if (g_meshBmp) { g_meshBmp->Release(); g_meshBmp = nullptr; }
    g_meshDirty = true;
}
static void ClosePreview() {
    g_pv = false; g_pvPath.clear(); g_pvGen++; DropPvBitmap();
    UpdatePreviewWindow();
}
// Follows the selection of the active panel. Cloud placeholders are never opened.
static void SyncPreview() {
    if (!g_pv) return;
    Tab& t = T(g_act);
    if (t.nosel || t.sel >= (int)t.vis.size()) {
        if (!g_pvPath.empty()) {
            ++g_pvGen; g_pvPath.clear(); g_pvD = PvData{}; g_pvName.clear(); g_pvLoading = false;
            DropPvBitmap();
            if (g_pvFloat) InvalidateRect(g_pvFloat, nullptr, FALSE);
        }
        return;
    }
    const Entry& e = t.e[t.vis[t.sel]];
    wstring p = RowPath(t, e);
    if (p == g_pvPath && (!t.collection || g_pvType == e.type) && !g_pvForce) return;
    if (g_pvFloat) InvalidateRect(g_pvFloat, nullptr, FALSE);
    if (p != g_pvPath) g_pvPage = 0;
    g_pvForce = false;
    g_pvPath = p; g_pvName = e.name; g_pvType = e.type; g_pvSize = e.size; g_pvMt = e.mt;
    g_pvDir = e.dir; g_pvFolders = e.folders; g_pvFiles = e.files;
    DropPvBitmap(); g_pvD = PvData{}; g_pvLoading = false;
    int gen = ++g_pvGen;
    if (e.status != fxp::ReferenceStatus::Available) { g_pvD.note = e.type; return; }
    for (auto& c : g_pvCache) if (c.first == p && !PdfExt(e.name)) { g_pvD = c.second; return; }
    if (e.cloud) { g_pvD.note = L"Cloud file, not downloaded"; return; }
    if (e.dir) return;
    g_pvLoading = true;
    HWND hw = g_hwnd; wstring name = e.name; int page = g_pvPage;
    std::thread([hw, gen, p, name, page] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        auto* m = new PvMsg{gen, p, {}};
        wstring txt;
        if (MeshExt(name) && LoadMesh(p, m->d)) {}
        else if (PdfExt(name) && RenderPdf(p, page, m->d)) {}
        else if (TextExt(name) && ReadText(p, txt)) { m->d.kind = 2; m->d.text = txt; }
        else if (!GrabThumb(p, 512, m->d)) m->d.note = L"No preview available";
        CoUninitialize();
        if (!PostMessageW(hw, WM_APP + 5, 0, (LPARAM)m)) delete m;
    }).detach();
}
static void TogglePreview() {
    if (g_pv) { ClosePreview(); return; }
    g_pv = true; g_pvPath.clear(); g_pvName.clear();
    UpdatePreviewWindow();
    SyncPreview();
}
static void ApplyPreview(PvMsg* m) {
    if (g_pv && m->gen == g_pvGen) {
        g_pvD = m->d; g_pvLoading = false; DropPvBitmap();
        if (g_pvFloat) InvalidateRect(g_pvFloat, nullptr, FALSE);
        if (m->d.kind != 3 && m->d.pages == 0) g_pvCache.push_back({m->path, m->d});  // meshes are big; they reload on demand
        if (g_pvCache.size() > 24) g_pvCache.erase(g_pvCache.begin());
    }
    delete m;
}

// ---- folder icons (sets of .ico files, applied through desktop.ini) ----
static wstring IconsRoot() {
    wstring d = fxp::FolderIconEngine::GetIconsDirectory();
    return d.empty() ? Known(FOLDERID_RoamingAppData) + L"\\FXP\\icons" : d;
}
static void OpenPicker(const wstring& selectUuid = L"") {
    try { g_libs = fxp::FolderIconEngine::EnumerateLibraries(); } catch (...) { g_libs.clear(); }
    std::sort(g_libs.begin(), g_libs.end(), [](auto& a, auto& b) { return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0; });
    for (auto& l : g_libs) std::sort(l.icons.begin(), l.icons.end(), [](auto& a, auto& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    g_cpSet = 0;
    for (int i = 0; i < (int)g_libs.size(); i++) if (!selectUuid.empty() && g_libs[i].uuid == selectUuid) g_cpSet = i;
    if (g_cpMode == 3) g_aiText = g_cpQuery;
    g_cpQuery.clear(); g_cpScroll = 0; g_cpMsg.clear(); g_cpMode = 0; g_cp = true;
}
static void DropIcoCache();
static std::map<wstring, std::pair<UINT32, wstring>> g_sideIco;  // sidebar path -> (color, .ico) from desktop.ini
// ico empty = reset to the default folder. Only local folders are touched.
static void ApplyFolderIcon(int pi, const wstring& ico) {
    Tab& t = T(pi);
    if (t.sel >= (int)t.vis.size() || !t.e[t.vis[t.sel]].dir) { g_cpMsg = L"Select a folder first"; return; }
    if (t.collection) { g_cpMsg = L"Open the containing folder to change the icon"; return; }
    if (IsSlow(t.path)) { g_cpMsg = L"Not available on network or cloud folders"; return; }
    wstring p = SelPath(pi);
    bool ok = fxp::FolderIconEngine::ResetFolder(p);  // also clears any previous folder icon file
    if (ok && !ico.empty()) ok = fxp::FolderIconEngine::ApplyIconFile(p, ico, std::filesystem::path(ico).stem().wstring());
    if (!ok) { g_cpMsg = ico.empty() ? L"Could not reset this folder" : L"Could not apply the icon to this folder"; return; }
    g_cpMsg.clear(); g_cp = false;
    g_sideIco.clear();
    DropIcoCache();  // the same file name may now hold a different picture
    Reload(t);
}
// The "My Icons" set folder, created on first use.
static wstring MineDir() {
    std::error_code ec;
    wstring dir = IconsRoot() + L"\\" + MINE_UUID;
    std::filesystem::create_directories(dir, ec);
    wstring ini = dir + L"\\library.ini";
    if (!PathFileExistsW(ini.c_str())) WritePrivateProfileStringW(L"properties", L"name", L"My Icons", ini.c_str());
    return dir;
}
// Copies a chosen .ico into the "My Icons" set, then applies it to the selected folder.
static void AddIconFromFile(int pi) {
    wchar_t f[MAX_PATH] = {};
    OPENFILENAMEW o{sizeof o};
    o.hwndOwner = g_hwnd; o.lpstrFilter = L"Icons (*.ico)\0*.ico\0"; o.lpstrFile = f; o.nMaxFile = MAX_PATH;
    o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&o)) return;
    wstring dest = MineDir() + L"\\" + PathFindFileNameW(f);
    if (!CopyFileW(f, dest.c_str(), FALSE)) { g_cpMsg = L"Could not add the icon"; return; }
    OpenPicker(MINE_UUID);
    ApplyFolderIcon(pi, dest);
}

// ---- icon bitmaps: .ico files decoded at the pixel size drawn, cached per path and size, released when the render target is lost ----
static IWICImagingFactory* Wic() {
    static IWICImagingFactory* f = nullptr;
    if (!f) CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    return f;
}
struct IcoBmp { ID2D1Bitmap* b = nullptr; bool bad = false; };
static std::map<std::pair<wstring, UINT>, IcoBmp> g_ico;
static size_t g_icoBytes = 0;
static void DropIcoCache() {
    for (auto& kv : g_ico) { if (kv.second.b) kv.second.b->Release(); }
    g_ico.clear();
    g_icoBytes = 0;
}
static void DropIcoBitmaps() {
    DropIcoCache();
    if (g_crBmp) { g_crBmp->Release(); g_crBmp = nullptr; }
}
// dip: the size it will be drawn at. High-DPI screens get more pixels.
static ID2D1Bitmap* IcoBitmap(const wstring& path, float dip) {
    float dx = 96, dy = 96;
    g_rt->GetDpi(&dx, &dy);
    UINT px = (UINT)(dip * dx / 96.f + .5f);
    if (g_icoBytes > (150u << 20)) DropIcoCache();  // clear-all cap; evict oldest if scrolling ever stutters
    IcoBmp& c = g_ico[{path, px}];
    if (c.b || c.bad) return c.b;
    IWICBitmap* src = fxp::FolderIconEngine::DecodeIcon(Wic(), path, px);
    c.bad = !src || FAILED(g_rt->CreateBitmapFromWicBitmap(src, &c.b));
    if (src) src->Release();
    if (c.b) { D2D1_SIZE_U z = c.b->GetPixelSize(); g_icoBytes += (size_t)z.width * z.height * 4; }
    return c.b;
}

// ---- icon creator: any image -> multi-size .ico (WIC decodes and encodes, Direct2D draws) ----
static bool LoadCrImage(const wstring& path, bool cut = false) {  // cut: make a flat background transparent
    IWICImagingFactory* w = Wic();
    if (!w) return false;
    IWICBitmapDecoder* d = nullptr; IWICBitmapFrameDecode* fr = nullptr; IWICFormatConverter* cv = nullptr;
    IWICBitmapScaler* sc = nullptr; IWICBitmap* out = nullptr;
    bool ok = false; UINT iw = 0, ih = 0;
    if (SUCCEEDED(w->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d)) &&
        SUCCEEDED(d->GetFrame(0, &fr)) && SUCCEEDED(w->CreateFormatConverter(&cv)) &&
        SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) &&
        SUCCEEDED(cv->GetSize(&iw, &ih)) && iw && ih) {
        IWICBitmapSource* src = cv;
        float k = std::min(1.f, 512.f / (float)std::max(iw, ih));
        if (k < 1.f && SUCCEEDED(w->CreateBitmapScaler(&sc)) &&
            SUCCEEDED(sc->Initialize(cv, std::max(1u, (UINT)(iw * k)), std::max(1u, (UINT)(ih * k)), WICBitmapInterpolationModeFant))) src = sc;
        if (SUCCEEDED(w->CreateBitmapFromSource(src, WICBitmapCacheOnLoad, &out))) {
            IWICBitmapLock* lock = nullptr; UINT ow = 0, oh = 0, stride = 0, bytes = 0; BYTE* data = nullptr;
            out->GetSize(&ow, &oh);
            WICRect rc{0, 0, (INT)ow, (INT)oh};
            if (cut && SUCCEEDED(out->Lock(&rc, WICBitmapLockWrite, &lock))) {
                if (SUCCEEDED(lock->GetStride(&stride)) && SUCCEEDED(lock->GetDataPointer(&bytes, &data)))
                    fxp::ai::CutBackground(data, (int)ow, (int)oh, (int)stride);
                lock->Release();
            }
            if (g_crSrc) g_crSrc->Release();
            g_crSrc = out; ok = true;
        }
    }
    for (IUnknown* u : {(IUnknown*)sc, (IUnknown*)cv, (IUnknown*)fr, (IUnknown*)d}) if (u) u->Release();
    return ok;
}
static void EndCreate() {
    if (g_cpMode == 3) g_aiText = g_cpQuery;  // keep the description for next time
    g_cpMode = 0; g_cpQuery.clear();
    if (g_crBmp) { g_crBmp->Release(); g_crBmp = nullptr; }
    if (g_crSrc) { g_crSrc->Release(); g_crSrc = nullptr; }
}
static void CloseCp() { g_cp = false; EndCreate(); }
// Fills a rounded rectangle with the image, scaled to cover it and centered.
static void ImgRR(ID2D1RenderTarget* rt, ID2D1Bitmap* img, float l, float t, float w, float h, float rad) {
    D2D1_SIZE_F s = img->GetSize();
    float k = std::max(w / s.width, h / s.height);
    ID2D1BitmapBrush* b = nullptr;
    if (FAILED(rt->CreateBitmapBrush(img, &b))) return;
    b->SetInterpolationMode(D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    b->SetTransform(D2D1::Matrix3x2F::Scale(k, k) * D2D1::Matrix3x2F::Translation(l + (w - s.width * k) / 2, t + (h - s.height * k) / 2));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(l, t, l + w, t + h), rad, rad), b);
    b->Release();
}
// style 0: the image alone; 1: a folder with the image coming out of it; 2: a folder with the image on its front.
static void ComposeIcon(ID2D1RenderTarget* rt, ID2D1Bitmap* img, int style, float S) {
    ID2D1SolidColorBrush* b = nullptr;
    rt->CreateSolidColorBrush(D2D1::ColorF(0), &b);
    if (!b) return;
    auto rr = [&](float l, float t, float w, float h, float r, UINT32 c) {
        b->SetColor(D2D1::ColorF(c));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(l * S, t * S, (l + w) * S, (t + h) * S), r * S, r * S), b);
    };
    if (style == 0) ImgRR(rt, img, 0.04f * S, 0.04f * S, 0.92f * S, 0.92f * S, 0.14f * S);
    else {
        rr(0.05f, 0.16f, 0.42f, 0.14f, 0.04f, 0xB8862B);
        rr(0.05f, 0.22f, 0.90f, 0.68f, 0.07f, 0xC99A2E);
        if (style == 1) {
            D2D1_MATRIX_3X2_F m0; rt->GetTransform(&m0);
            rt->SetTransform(D2D1::Matrix3x2F::Rotation(-6.f, D2D1::Point2F(0.5f * S, 0.45f * S)) * m0);
            rr(0.20f, 0.02f, 0.60f, 0.60f, 0.04f, 0xFFFFFF);
            ImgRR(rt, img, 0.23f * S, 0.05f * S, 0.54f * S, 0.54f * S, 0.025f * S);
            rt->SetTransform(m0);
        }
        rr(0.05f, 0.38f, 0.90f, 0.52f, 0.07f, 0xE3B341);
        if (style == 2) {
            rr(0.36f, 0.46f, 0.52f, 0.38f, 0.04f, 0xFFFFFF);
            ImgRR(rt, img, 0.38f * S, 0.48f * S, 0.48f * S, 0.34f * S, 0.025f * S);
        }
    }
    b->Release();
}
// One size of the chosen style, rendered off-screen and returned as PNG bytes (empty on failure).
static std::vector<BYTE> IconPng(int S) {
    std::vector<BYTE> out;
    IWICImagingFactory* w = Wic();
    IWICBitmap* wb = nullptr; ID2D1RenderTarget* rt = nullptr; ID2D1Bitmap* img = nullptr;
    IStream* st = nullptr; IWICBitmapEncoder* en = nullptr; IWICBitmapFrameEncode* fe = nullptr; IPropertyBag2* pb = nullptr;
    if (w && g_crSrc && SUCCEEDED(w->CreateBitmap(S, S, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &wb)) &&
        SUCCEEDED(g_d2d->CreateWicBitmapRenderTarget(wb, D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_PREMULTIPLIED)), &rt)) &&
        SUCCEEDED(rt->CreateBitmapFromWicBitmap(g_crSrc, &img))) {
        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(0, 0.f));
        ComposeIcon(rt, img, g_crStyle, (float)S);
        if (SUCCEEDED(rt->EndDraw()) && (st = SHCreateMemStream(nullptr, 0)) && SUCCEEDED(w->CreateEncoder(GUID_ContainerFormatPng, nullptr, &en)) &&
            SUCCEEDED(en->Initialize(st, WICBitmapEncoderNoCache)) && SUCCEEDED(en->CreateNewFrame(&fe, &pb)) &&
            SUCCEEDED(fe->Initialize(pb)) && SUCCEEDED(fe->SetSize(S, S))) {
            WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
            fe->SetPixelFormat(&pf);
            if (SUCCEEDED(fe->WriteSource(wb, nullptr)) && SUCCEEDED(fe->Commit()) && SUCCEEDED(en->Commit())) {
                STATSTG ss{};
                st->Stat(&ss, STATFLAG_NONAME);
                LARGE_INTEGER z{};
                st->Seek(z, STREAM_SEEK_SET, nullptr);
                out.resize((size_t)ss.cbSize.QuadPart);
                ULONG got = 0;
                st->Read(out.data(), (ULONG)out.size(), &got);
                out.resize(got);
            }
        }
    }
    for (IUnknown* u : {(IUnknown*)pb, (IUnknown*)fe, (IUnknown*)en, (IUnknown*)st, (IUnknown*)img, (IUnknown*)rt, (IUnknown*)wb}) if (u) u->Release();
    return out;
}
// .ico = 6-byte header + 16-byte entry per size + the PNG frames (Windows Vista and later read PNG frames).
static bool SaveCrIco(const wstring& dest) {
    const int sz[] = {256, 64, 48, 32, 16};
    const int n = 5;
    std::vector<std::vector<BYTE>> png;
    for (int s : sz) { png.push_back(IconPng(s)); if (png.back().empty()) return false; }
    std::vector<BYTE> f(6 + 16 * n);
    auto w16 = [&](size_t o, WORD v) { memcpy(&f[o], &v, 2); };
    auto w32 = [&](size_t o, DWORD v) { memcpy(&f[o], &v, 4); };
    w16(2, 1); w16(4, n);
    DWORD off = (DWORD)f.size();
    for (int i = 0; i < n; i++) {
        size_t o = 6 + 16 * i;
        f[o] = f[o + 1] = sz[i] == 256 ? 0 : (BYTE)sz[i];
        w16(o + 4, 1); w16(o + 6, 32); w32(o + 8, (DWORD)png[i].size()); w32(o + 12, off);
        off += (DWORD)png[i].size();
    }
    for (auto& p : png) f.insert(f.end(), p.begin(), p.end());
    HANDLE h = CreateFileW(dest.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    bool ok = WriteFile(h, f.data(), (DWORD)f.size(), &wrote, nullptr) && wrote == f.size();
    CloseHandle(h);
    return ok;
}
static void StartCreate() {
    wchar_t f[MAX_PATH] = {};
    OPENFILENAMEW o{sizeof o};
    o.hwndOwner = g_hwnd;
    o.lpstrFilter = L"Images\0*.jpg;*.jpeg;*.png;*.gif;*.bmp;*.tif;*.tiff;*.webp;*.heic;*.ico\0All files\0*.*\0";
    o.lpstrFile = f; o.nMaxFile = MAX_PATH; o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&o)) return;
    if (!LoadCrImage(f)) { g_cpMsg = L"Could not read that image"; return; }
    if (g_crBmp) { g_crBmp->Release(); g_crBmp = nullptr; }
    g_cpMode = 2; g_cpMsg.clear(); g_crAi = false;
    g_cpQuery = std::filesystem::path(f).stem().wstring();
}
// Saves the icon into the "My Icons" set, then applies it to the selected folder.
static void SaveCreatedIcon(int pi) {
    wstring name;
    for (wchar_t c : g_cpQuery) name += wcschr(L"\\/:*?\"<>|", c) ? L'_' : c;
    while (!name.empty() && (name.back() == L' ' || name.back() == L'.')) name.pop_back();
    if (name.empty()) name = L"icon";
    wstring dest = MineDir() + L"\\" + name + L".ico";
    if (!SaveCrIco(dest)) { g_cpMsg = L"Could not create the icon"; return; }
    if (g_crAi) g_aiReady.clear();
    DropIcoBitmaps();  // an overwritten icon must be read again
    EndCreate();
    OpenPicker(MINE_UUID);
    ApplyFolderIcon(pi, dest);
}

// ---- AI designs (see aigen.h): mode 3 takes a description, the finished image opens in the icon creator ----
static bool ShowAiImage(const wstring& path) {
    if (!LoadCrImage(path, true)) return false;
    if (g_crBmp) { g_crBmp->Release(); g_crBmp = nullptr; }
    g_cpMode = 2; g_crStyle = 0; g_cpMsg.clear();
    g_aiReady = path; g_crAi = true;  // kept until saved or dismissed with Back, so closing the picker loses nothing
    wstring name;
    for (wchar_t c : g_aiSent.substr(0, 40)) name += wcschr(L"\\/:*?\"<>|", c) ? L'_' : c;
    while (!name.empty() && (wcschr(L" ,;:.-_", name.back()) || IS_HIGH_SURROGATE(name.back()))) name.pop_back();
    if (name.empty()) name = L"icon";
    g_cpQuery = name;  // the suggested icon name, numbered so an earlier design is not replaced
    for (int n = 2; PathFileExistsW((MineDir() + L"\\" + g_cpQuery + L".ico").c_str()); n++) g_cpQuery = name + L" " + std::to_wstring(n);
    return true;
}
static void StartAi() {
    g_cpMode = 3; g_cpQuery = g_aiText;
    g_cpMsg = g_aiBusy ? L"Making the image. This can take a few minutes." : g_aiError;
    g_aiError.clear();
    if (!g_aiReady.empty() && !ShowAiImage(g_aiReady)) { g_aiReady.clear(); g_cpMsg = L"Could not read that image"; }
}
static void AiChatGpt() {
    if (g_aiBusy) return;
    if (g_cpQuery.empty()) { g_cpMsg = L"Describe the design first"; return; }
    if (fxp::ai::FindCodex().empty()) {
        ShellExecuteW(g_hwnd, L"open", fxp::ai::kCodexInstallUrl, nullptr, nullptr, SW_SHOWNORMAL);
        g_cpMsg = L"Install Codex, then choose Make with ChatGPT again";
        return;
    }
    g_aiText = g_aiSent = g_cpQuery; g_aiBusy = true;
    g_cpMsg = L"Making the image. This can take a few minutes.";
    HWND hw = g_hwnd;
    std::thread([hw, what = g_aiText] {
        auto* r = new fxp::ai::Result{fxp::ai::Status::Failed, L"", L"ChatGPT request failed"};
        try { *r = fxp::ai::Generate(what); } catch (...) {}
        if (!PostMessageW(hw, WM_APP + 11, 0, (LPARAM)r)) delete r;
    }).detach();
}
static void ApplyAi(fxp::ai::Result* r) {
    std::unique_ptr<fxp::ai::Result> own(r);
    g_aiBusy = false;
    bool open = g_cp && g_cpMode == 3;
    if (r->status == fxp::ai::Status::Ok) {
        if (!open) g_aiReady = r->image;  // shown the next time the AI view opens
        else if (!ShowAiImage(r->image)) g_cpMsg = L"Could not read that image";
    } else if (!open) {
        if (r->status == fxp::ai::Status::Failed) {
            g_aiError = r->error;
            MessageBoxW(g_hwnd, r->error.c_str(), L"AI folder design", MB_OK | MB_ICONWARNING);
        } else if (r->status == fxp::ai::Status::NeedsSignIn) {
            MessageBoxW(g_hwnd, L"Codex needs you to sign in with ChatGPT. Open Generate with AI and choose Make with ChatGPT.", L"AI folder design", MB_OK | MB_ICONINFORMATION);
        } else if (r->status == fxp::ai::Status::NotInstalled) {
            MessageBoxW(g_hwnd, L"Codex CLI is not installed.", L"AI folder design", MB_OK | MB_ICONWARNING);
        }
    } else if (open) {  // never pop a sign-in window over a closed picker
        if (r->status == fxp::ai::Status::Failed) g_cpMsg = r->error;
        else if (r->status == fxp::ai::Status::NeedsSignIn && fxp::ai::SignIn()) g_cpMsg = L"Sign in in your browser, then choose Make with ChatGPT again";
        else g_cpMsg = L"Could not start Codex";
    }
}

// ---- drawing ----
static void Brush(UINT32 c, float a = 1.f) { g_br->SetColor(D2D1::ColorF(c, a)); }
static void Fill(RF r, UINT32 c, float rad = 0, float a = 1.f) {
    Brush(c, a);
    if (rad > 0) g_rt->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), g_br);
    else g_rt->FillRectangle(r, g_br);
}
static void Stroke(RF r, UINT32 c, float rad, float w) {
    Brush(c);
    if (rad > 0) g_rt->DrawRoundedRectangle(D2D1::RoundedRect(r, rad, rad), g_br, w);
    else g_rt->DrawRectangle(r, g_br, w);
}
static void Txt(const wstring& s, RF r, UINT32 c, IDWriteTextFormat* f) {
    if (s.empty()) return;
    Brush(c);
    g_rt->DrawText(s.c_str(), (UINT32)s.size(), f, r, g_br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}
static float TW(const wstring& s, IDWriteTextFormat* f) {
    IDWriteTextLayout* l = nullptr;
    g_dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), f, 10000, 40, &l);
    DWRITE_TEXT_METRICS m{};
    if (l) { l->GetMetrics(&m); l->Release(); }
    return m.widthIncludingTrailingWhitespace;
}
static RF R(float x, float y, float w, float h) { return D2D1::RectF(x, y, x + w, y + h); }
static void AddHit(RF r, int kind, int a = 0, int b = 0, const wstring& s = L"") { g_hits.push_back({r, kind, a, b, s}); }
static void FolderIcon(float x, float y, UINT32 c) {
    Fill(R(x, y, 7, 4), c, 1.5f);
    Fill(R(x, y + 2, 16, 11), c, 2.f);
}
// Folder glyph for a sidebar entry: its picked .ico or color when desktop.ini has one, else the theme folder.
static bool DrawShell(const wstring& path, int req, RF box);
static void SideFolderIcon(float x, float y, const wstring& path) {
    auto it = g_sideIco.find(path);
    if (it == g_sideIco.end()) {
        UINT32 c = 0; wstring ico;
        if (!IsSlow(path)) fxp::FolderIconEngine::InspectFolderCustomization(path, c, ico);
        it = g_sideIco.emplace(path, std::make_pair(c, ico)).first;
    }
    if (path == L"\\\\") {  // Network: a small monitor instead of a folder
        Fill(R(x + 1, y, 14, 10), C_DIM, 2.f); Fill(R(x + 3, y + 2, 10, 6), C_SIDE);
        Fill(R(x + 7, y + 10, 2, 3), C_DIM); Fill(R(x + 4, y + 13, 8, 2), C_DIM, 1.f);
        return;
    }
    ID2D1Bitmap* ib = it->second.second.empty() ? nullptr : IcoBitmap(it->second.second, 16);
    if (ib) g_rt->DrawBitmap(ib, R(x, y - 1, 16, 16), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    else if (it->second.first || !DrawShell(path == PC ? L"shell:MyComputerFolder" : path, 32, R(x, y - 1, 16, 16)))
        FolderIcon(x, y, it->second.first ? it->second.first : C_FOLDER);  // Windows' own icon (OneDrive cloud, Documents, Pictures...) unless a color was picked
}
static void FileIcon(float x, float y) {
    Fill(R(x + 2, y, 12, 15), C_FILE, 2.f);
    Fill(R(x + 4, y + 4, 8, 1), C_PANEL); Fill(R(x + 4, y + 7, 8, 1), C_PANEL);
}

// ---- Windows shell icons and thumbnails: fetched off the UI thread, cached per path and size ----
// px <= 48 asks for the file's icon only; bigger asks for the real thumbnail (pictures, videos, PDFs...), falling back to the icon.
struct ShImg { int state = 0; int w = 0, h = 0; vector<uint8_t> px; ID2D1Bitmap* bmp = nullptr; };  // state: 0 queued, 1 ready, 2 failed
static std::map<wstring, ShImg> g_sh;
static std::mutex g_shMu;
static vector<std::pair<wstring, int>> g_shQ;  // pending requests, newest first (the visible rows)
static std::counting_semaphore<> g_shSem(0);
static bool g_shStarted = false;
static void ShellWorker() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    for (;;) {
        g_shSem.acquire();
        std::pair<wstring, int> rq;
        { std::lock_guard<std::mutex> lk(g_shMu); if (g_shQ.empty()) continue; rq = g_shQ.back(); g_shQ.pop_back(); }
        ShImg out; out.state = 2;
        IShellItemImageFactory* f = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(rq.first.c_str(), nullptr, IID_PPV_ARGS(&f)))) {
            HBITMAP hb = nullptr;
            int sz = rq.second;
            if (SUCCEEDED(f->GetImage(SIZE{sz, sz}, sz <= 48 ? SIIGBF_ICONONLY : SIIGBF_BIGGERSIZEOK, &hb)) && hb) {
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
        { std::lock_guard<std::mutex> lk(g_shMu); g_sh[std::to_wstring(rq.second) + L"|" + rq.first] = std::move(out); }
        if (g_hwnd) PostMessageW(g_hwnd, WM_APP + 9, 0, 0);
    }
}
// Bitmap for path at px size, or null while it is still loading or unavailable (callers fall back to the drawn glyph).
static ID2D1Bitmap* ShellBitmap(const wstring& path, int px) {
    if (!g_shStarted) { g_shStarted = true; std::thread(ShellWorker).detach(); }
    wstring key = std::to_wstring(px) + L"|" + path;
    std::lock_guard<std::mutex> lk(g_shMu);
    auto it = g_sh.find(key);
    if (it == g_sh.end()) {
        if (g_sh.size() > 1500) { for (auto& kv : g_sh) if (kv.second.bmp) kv.second.bmp->Release(); g_sh.clear(); }
        g_sh[key] = ShImg{};
        g_shQ.push_back({path, px});
        g_shSem.release();
        return nullptr;
    }
    ShImg& s = it->second;
    if (s.state != 1) return nullptr;
    if (!s.bmp)
        g_rt->CreateBitmap(D2D1::SizeU(s.w, s.h), s.px.data(), s.w * 4,
            D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &s.bmp);
    return s.bmp;
}
static void DropShellBitmaps() {  // the render target was lost; pixels stay cached, bitmaps are rebuilt on demand
    std::lock_guard<std::mutex> lk(g_shMu);
    for (auto& kv : g_sh) if (kv.second.bmp) { kv.second.bmp->Release(); kv.second.bmp = nullptr; }
}
// Draws a shell image inside a box, keeping its aspect ratio. False if it is not available yet.
static bool DrawShell(const wstring& path, int req, RF box) {
    ID2D1Bitmap* b = ShellBitmap(path, req);
    if (!b) return false;
    D2D1_SIZE_F s = b->GetSize();
    float bw = box.right - box.left, bh = box.bottom - box.top, sc = std::min(bw / s.width, bh / s.height);
    float dw = s.width * sc, dh = s.height * sc;
    g_rt->DrawBitmap(b, R(box.left + (bw - dw) / 2, box.top + (bh - dh) / 2, dw, dh), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    return true;
}

static void DrawPreview(int pi, float x, float w, float H, bool docked) {
    float top = docked ? 8 : TABH + NAVH + 8, bot = H - (docked ? 8 : FOOTH + 8);
    if (docked) Fill(R(x, 0, w, H), C_SIDE);  // own strip beside the list, nothing underneath
    RF ov = R(x + 12, top, w - 24, bot - top);
    Fill(ov, C_SIDE, 10.f, docked ? 1.f : 0.98f);
    Stroke(R(x + 12.5f, top + 0.5f, w - 25, bot - top - 1), C_LINE, 10.f, 1.f);
    if (!g_pvFloat) AddHit(ov, H_PREVIEW, pi);
    if (g_pvName.empty()) { Txt(L"No item selected", ov, C_DIM, fL); return; }
    float ix = x + 28, iw = w - 56, infoH = 88, ch = bot - top - infoH - 24, cy = top + 14;
    RF content = R(ix, cy, iw, ch);
    if (g_pvLoading) Txt(L"Loading…", content, C_DIM, fL);
    else if (g_pvD.kind == 1) {
        if (!g_pvBmp)
            g_rt->CreateBitmap(D2D1::SizeU(g_pvD.w, g_pvD.h), g_pvD.px.data(), g_pvD.w * 4,
                D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &g_pvBmp);
        if (g_pvBmp) {
            float sc = std::min(std::min(iw / g_pvD.w, ch / g_pvD.h), 2.f);
            float dw = g_pvD.w * sc, dh = g_pvD.h * sc;
            g_rt->DrawBitmap(g_pvBmp, R(ix + (iw - dw) / 2, cy + (ch - dh) / 2, dw, dh), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
    } else if (g_pvD.kind == 3) {
        int mw = std::max(16, (int)(iw * 1.5f)), mh = std::max(16, (int)(ch * 1.5f));  // render a little oversized so edges stay smooth
        if (g_meshDirty || !g_meshBmp || mw != g_meshW || mh != g_meshH) {
            vector<uint8_t> px; RenderMesh(mw, mh, g_pvD, px, g_dragMesh);
            if (g_meshBmp) { g_meshBmp->Release(); g_meshBmp = nullptr; }
            g_rt->CreateBitmap(D2D1::SizeU(mw, mh), px.data(), mw * 4,
                D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &g_meshBmp);
            g_meshW = mw; g_meshH = mh; g_meshDirty = false;
        }
        if (g_meshBmp) g_rt->DrawBitmap(g_meshBmp, content, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    } else if (g_pvD.kind == 2) {
        int maxLines = std::max(1, (int)(ch / ((g_fontSize - 1) * 1.4f)));
        wstring s; int n = 0;
        for (size_t i = 0; i < g_pvD.text.size() && n < maxLines; i++) { s += g_pvD.text[i]; if (g_pvD.text[i] == L'\n') n++; }
        Brush(C_TEXT);
        g_rt->DrawText(s.c_str(), (UINT32)s.size(), fM, content, g_br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    } else if (!g_pvD.note.empty()) Txt(g_pvD.note, content, C_DIM, fL);
    else if (g_pvDir) Txt(L"Folder", content, C_DIM, fL);
    float y0 = bot - infoH;
    Fill(R(ix, y0, iw, 1), C_LINE);
    Txt(g_pvName, R(ix, y0 + 6, iw, 26), C_TEXT, fB);
    wstring meta = g_pvDir ? L"Folder" : g_pvType;
    if (g_pvDir) { if (g_pvFolders > 0 || g_pvFiles > 0) meta += L"   " + std::to_wstring(std::max(g_pvFolders, 0)) + L" folders, " + std::to_wstring(std::max(g_pvFiles, 0)) + L" files"; }
    else if (g_pvSize >= 0) meta += L"   " + FmtSize(g_pvSize) + (g_pvD.kind == 3 ? L"   " + std::to_wstring(g_pvD.mi.size() / 3) + L" triangles" : L"");
    if (g_pvD.pages > 1) meta += L"   Page " + std::to_wstring(g_pvPage + 1) + L" of " + std::to_wstring(g_pvD.pages);
    Txt(meta, R(ix, y0 + 32, iw, 24), C_DIM, fL);
    Txt(L"Modified " + FmtDate(g_pvMt), R(ix, y0 + 56, iw, 24), C_DIM, fL);
}

static void PickerBtn(int pi, float x, float y, float w, const wchar_t* s, int kind, int b = 0) {
    RF r = R(x, y, w, 28);
    Fill(r, C_APP, 6.f);
    Stroke(R(x + 0.5f, y + 0.5f, w - 1, 27), C_LINE, 6.f, 1.f);
    Txt(s, R(x + 12, y, w - 16, 28), C_TEXT, fL);
    AddHit(r, kind, pi, b);
}
// One line of a picker text box with its text cursor after `typed`. Long text slides left so the cursor stays in view.
static void InputText(RF b, const wstring& typed, const wstring& after = L"", UINT32 c = C_TEXT) {
    float tw = TW(typed, fL), x = b.left + 10 - std::max(0.f, tw - (b.right - b.left - 18));
    g_rt->PushAxisAlignedClip(R(b.left + 10, b.top, b.right - b.left - 16, b.bottom - b.top), D2D1_ANTIALIAS_MODE_ALIASED);
    Txt(typed + after, R(x, b.top, 10000, b.bottom - b.top), c, fL);
    Fill(R(x + tw, b.top + 6, 1.5f, 16), C_TEXT);
    g_rt->PopAxisAlignedClip();
}
static void DrawIconCreator(int pi, float cx, float top, float cw, float ch) {
    if (!g_crBmp && g_crSrc) g_rt->CreateBitmapFromWicBitmap(g_crSrc, &g_crBmp);
    Txt(L"Name", R(cx + 16, top + 62, 50, 28), C_DIM, fL);
    RF nb = R(cx + 66, top + 62, cw - 82, 28);
    Fill(nb, C_APP, 6.f);
    Stroke(R(nb.left + 0.5f, nb.top + 0.5f, cw - 83, 27), C_LINE, 6.f, 1.f);
    InputText(nb, g_cpQuery);
    const wchar_t* sn[] = {L"Image only", L"Image out of folder", L"Image on folder"};
    float cwid = (cw - 32 - 20) / 3, cy = top + 106;
    for (int i = 0; i < 3; i++) {
        float x = cx + 16 + i * (cwid + 10);
        bool on = i == g_crStyle;
        Fill(R(x, cy, cwid, 176), C_APP, 8.f);
        Stroke(R(x + 0.5f, cy + 0.5f, cwid - 1, 175), on ? C_SELLINE : C_LINE, 8.f, on ? 2.f : 1.f);
        float S = std::min(cwid - 20, 128.f);
        if (g_crBmp) {
            D2D1_MATRIX_3X2_F m; g_rt->GetTransform(&m);
            g_rt->SetTransform(D2D1::Matrix3x2F::Translation(x + (cwid - S) / 2, cy + 10) * m);
            ComposeIcon(g_rt, g_crBmp, i, S);
            g_rt->SetTransform(m);
        }
        Txt(sn[i], R(x + 8, cy + 148, cwid - 12, 22), C_TEXT, fL);
        AddHit(R(x, cy, cwid, 176), H_CPSTYLE, pi, i);
    }
    float by = top + ch - 40;
    Txt(g_cpMsg.empty() ? L"Saved to the My Icons set as <name>.ico, then applied to the selected folder." : g_cpMsg,
        R(cx + 16, by - 30, cw - 32, 24), g_cpMsg.empty() ? C_DIM : C_WARN, fL);
    PickerBtn(pi, cx + 16, by, 110, L"Back", H_CPBACK);
    PickerBtn(pi, cx + cw - 16 - 150, by, 150, L"Save and apply", H_CPSAVE);
}

static void DrawAi(int pi, float cx, float top, float cw, float ch) {
    RF box = R(cx + 16, top + 62, cw - 32, 96);
    Fill(box, C_APP, 6.f);
    Stroke(R(box.left + 0.5f, box.top + 0.5f, cw - 33, 95), C_LINE, 6.f, 1.f);
    wstring s = g_cpQuery.empty() ? L"Describe the folder design" : g_cpQuery;
    IDWriteTextLayout* tl = nullptr;
    if (SUCCEEDED(g_dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), fL, cw - 52, 10000, &tl))) {  // tall: fL would cut off overflow with "..."
        tl->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        tl->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        DWRITE_TRIMMING none{DWRITE_TRIMMING_GRANULARITY_NONE, 0, 0};
        tl->SetTrimming(&none, nullptr);  // so a long unbroken word, such as a web address, wraps too
        float px = 0, py = 0; DWRITE_HIT_TEST_METRICS hm{};
        tl->HitTestTextPosition((UINT32)g_cpQuery.size(), FALSE, &px, &py, &hm);  // 0 while the placeholder shows
        float dy = std::max(0.f, py + hm.height - 80);
        if (dy > 0) dy = std::ceil(dy / hm.height) * hm.height;  // long text scrolls by whole lines to keep the cursor in view
        g_rt->PushAxisAlignedClip(R(box.left, box.top + 8, cw - 32, 80), D2D1_ANTIALIAS_MODE_ALIASED);
        Brush(g_cpQuery.empty() ? C_DIM : C_TEXT);
        g_rt->DrawTextLayout(D2D1::Point2F(box.left + 10, box.top + 8 - dy), tl, g_br);
        Fill(R(std::min(box.left + 10 + px, box.right - 6), box.top + 8 - dy + py, 1.5f, hm.height), C_TEXT);  // text cursor
        g_rt->PopAxisAlignedClip();
        tl->Release();
    }
    Txt(g_cpMsg, R(cx + 16, top + 208, cw - 32, 24), C_WARN, fL);
    PickerBtn(pi, cx + 16, top + 170, std::min(180.f, cw - 32), L"Make with ChatGPT", H_CPGPT);
    PickerBtn(pi, cx + 16, top + ch - 40, 110, L"Back", H_CPBACK);
}

static void DrawIconPicker(int pi, float x, float w, float H) {
    Tab& t = T(pi);
    float cw = std::min(540.f, w - 32), top = TABH + NAVH + 8, bot = H - FOOTH - 8;
    float ch = std::min(520.f, bot - top), cx = x + w - cw - 16;
    RF card = R(cx, top, cw, ch);
    Fill(card, C_SIDE, 10.f, 0.98f);
    Stroke(R(cx + 0.5f, top + 0.5f, cw - 1, ch - 1), C_LINE, 10.f, 1.f);
    AddHit(card, H_CPBG, pi);
    Txt(L"Folder icon", R(cx + 16, top + 10, cw - 60, 26), C_TEXT, fB);
    RF xb = R(cx + cw - 96, top + 8, 80, 26);
    Fill(xb, C_APP, 6.f);
    Stroke(R(xb.left + 0.5f, xb.top + 0.5f, 79, 25), C_LINE, 6.f, 1.f);
    Txt(L"Cancel", R(xb.left + 10, xb.top, 66, 26), C_TEXT, fL);
    AddHit(xb, H_CPBG, pi, 1);
    wstring name = (t.sel < (int)t.vis.size() && t.e[t.vis[t.sel]].dir) ? t.e[t.vis[t.sel]].name : L"";
    Txt(name.empty() ? L"Select a folder" : name, R(cx + 16, top + 34, cw - 32, 22), C_DIM, fL);
    if (g_cpMode == 2) { DrawIconCreator(pi, cx, top, cw, ch); return; }
    if (g_cpMode == 3) { DrawAi(pi, cx, top, cw, ch); return; }
    bool ren = g_cpMode == 1;
    wstring sq = ren ? L"" : g_cpQuery;  // the search text; while renaming, the box holds the new set name
    RF sb = R(cx + 16, top + 62, cw - 32, 28);
    Fill(sb, C_APP, 6.f);
    Stroke(R(sb.left + 0.5f, sb.top + 0.5f, cw - 33, 27), C_LINE, 6.f, 1.f);
    if (ren) InputText(sb, L"New set name:  " + g_cpQuery, L"   (Enter saves, Esc cancels)");
    else InputText(sb, sq, sq.empty() ? L"Type to search all icons" : L"", sq.empty() ? C_DIM : C_TEXT);
    bool narrow = cw < 540;  // the buttons go in two columns when three do not fit
    float gy = top + 100, gh = ch - 100 - (narrow ? 138 : 104), lw = 140;
    if (g_libs.empty()) Txt(L"No icon packs installed. Use Generate with AI or Pick image.", R(cx + 16, gy, cw - 32, 24), C_DIM, fL);
    for (int i = 0; i < (int)g_libs.size() && (i + 1) * 26 <= gh; i++) {
        RF r = R(cx + 16, gy + i * 26, lw - 8, 24);
        if (sq.empty() && i == g_cpSet) Fill(r, C_SELFILL, 6.f);
        Txt(g_libs[i].name, R(r.left + 8, r.top, lw - 24, 24), C_TEXT, fL);
        AddHit(r, H_CPSET, pi, i);
    }
    struct It { wstring path, stem; };
    vector<It> items;
    wstring q = sq; std::transform(q.begin(), q.end(), q.begin(), ::towlower);
    for (int i = 0; i < (int)g_libs.size(); i++) {
        if (q.empty() && i != g_cpSet) continue;
        for (auto& f : g_libs[i].icons) {
            wstring stem = std::filesystem::path(f).stem().wstring(), lo = stem;
            std::transform(lo.begin(), lo.end(), lo.begin(), ::towlower);
            if (q.empty() || lo.find(q) != wstring::npos) items.push_back({g_libs[i].folderPath + L"\\" + f, stem});
        }
    }
    const float cellW = 62, cellH = 58;
    float gx = cx + 16 + lw, gwid = cw - 32 - lw;
    int cols = std::max(1, (int)(gwid / cellW)), rowsV = std::max(1, (int)(gh / cellH));
    int total = ((int)items.size() + cols - 1) / cols;
    g_cpScroll = std::clamp(g_cpScroll, 0, std::max(0, total - rowsV));
    if (items.empty() && !g_libs.empty()) Txt(sq.empty() ? L"This set is empty" : L"No icons found",R(gx, gy, gwid, 24), C_DIM, fL);
    for (int k = g_cpScroll * cols; k < (int)items.size() && k < (g_cpScroll + rowsV) * cols; k++) {
        float cxk = gx + (k % cols) * cellW, cyk = gy + (k / cols - g_cpScroll) * cellH;
        RF cell = R(cxk, cyk, cellW - 2, cellH - 2);
        if (ID2D1Bitmap* ib = IcoBitmap(items[k].path, 32))
            g_rt->DrawBitmap(ib, R(cxk + 13, cyk + 2, 32, 32), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        Txt(items[k].stem, R(cxk + 2, cyk + 36, cellW - 6, 18), C_DIM, fL);
        AddHit(cell, H_CPICON, pi, 0, items[k].path);
    }
    float by = top + ch - 40;
    if (!g_cpMsg.empty()) Txt(g_cpMsg, R(cx + 16, by - (narrow ? 100 : 66), cw - 32, 24), C_WARN, fL);
    float half = (cw - 40) / 2;
    auto btn = [&](int col, int row, float wx, float wy, float ww, const wchar_t* s, int kind) {  // wide x, y, width
        if (narrow) PickerBtn(pi, cx + 16 + col * (half + 8), by - (2 - row) * 34, half, s, kind);
        else PickerBtn(pi, cx + 16 + wx, by - wy, ww, s, kind);
    };
    if (!ren && !g_libs.empty()) btn(0, 0, 0, 34, 150, L"Rename this set", H_CPRENAME);
    btn(1, 0, 158, 34, 190, L"Open icons folder", H_CPOPEN);
    btn(0, 1, 0, 0, 150, L"Reset to default", H_CPRESET);
    btn(1, 1, 158, 0, 150, L"Add .ico file…", H_CPADD);
    btn(0, 2, 316, 0, 192, L"Create icon from image…", H_CPCREATE);
    if (!ren) btn(1, 2, 356, 34, 152, L"Generate with AI…", H_CPAI);
}

static vector<std::pair<wstring, wstring>> Crumbs(const wstring& p) {
    vector<std::pair<wstring, wstring>> v;
    size_t i;
    if (p == PC) return {{L"This PC", PC}};
    v.push_back({L"This PC", PC});  // the first crumb of every real path, so you can climb above the drive
    if (p.rfind(L"\\\\", 0) == 0) {
        size_t a = p.find(L'\\', 2), b = a == wstring::npos ? wstring::npos : p.find(L'\\', a + 1);
        i = b == wstring::npos ? p.size() : b;
        v.push_back({p.substr(0, i), p.substr(0, i)});
    } else {
        size_t b = p.find(L'\\');
        i = b == wstring::npos ? p.size() : b;
        v.push_back({p.substr(0, i), p.substr(0, i) + L"\\"});
    }
    while (i < p.size()) {
        if (p[i] == L'\\') { i++; continue; }
        size_t b = p.find(L'\\', i);
        if (b == wstring::npos) b = p.size();
        v.push_back({p.substr(i, b - i), p.substr(0, b)});
        i = b;
    }
    return v;
}

static void DrawPanel(int pi, float x, float w, float H) {
    Panel& pn = P[pi];
    Tab& t = T(pi);
    const float ROWH = g_rowh[pi];
    bool act = pi == g_act;
    if (act && g_pv) SyncPreview();
    // docked preview takes a strip off the right side so the file list stays visible (needs room, else it overlays)
    float dockW = (g_pv && act && g_pvDock == 1 && w > 560) ? std::clamp(w * 0.4f, 260.f, 460.f) : 0.f, fullW = w;
    w -= dockW;
    Fill(R(x, 0, w, H), C_PANEL);
    AddHit(R(x, 0, w, H), H_PANEL, pi);
    // tab strip
    Fill(R(x, 0, w, TABH), C_APP);
    int n = (int)pn.tabs.size();
    // Keep the active tab in view without moving the strip after every click.
    // Check the fit before reserving room for All, including after a resize.
    constexpr float tabPitch = 158.f, listPitch = 60.f;
    const float available = w - (g_dual ? 38.f : 72.f);
    const bool overflow = n > 1 && n * tabPitch > available;
    const float room = std::max(1.f, available - (overflow ? listPitch : 0.f));
    const int visible = std::clamp(int(room / tabPitch), 1, n);
    const float tw = std::max(1.f, std::min(215.f, room / visible - 2));
    pn.firstTab = std::clamp(pn.firstTab, std::max(0, pn.cur - visible + 1), std::min(pn.cur, n - visible));
    for (int i = pn.firstTab; i < pn.firstTab + visible; ++i) {
        float tx = x + 6 + (i - pn.firstTab) * (tw + 2);
        bool cur = i == pn.cur;
        auto cr = Crumbs(pn.tabs[i].path);
        Fill(R(tx, 4, tw, TABH - 4 + 8), cur ? C_PANEL : C_SIDE, 7.f);
        if (cur) Fill(R(tx + 3, 4, tw - 6, 3), C_ACTIVE);
        if (pn.tabs[i].collection) FolderIcon(tx + 10, 11, C_FOLDER);
        else SideFolderIcon(tx + 10, 11, pn.tabs[i].path);  // same glyph as the sidebar: the folder's own icon/color, not path depth
        Txt(pn.tabs[i].collection ? L"Collection" : cr.back().first, R(tx + 32, 4, tw - 58, TABH - 4), cur ? C_TEXT : C_DIM, fL);
        AddHit(R(tx, 4, tw, TABH - 4), H_TAB, pi, i);
        if (n > 1 || g_dual) {  // closing a panel's last tab collapses to the single-column layout
            Txt(L"×", R(tx + tw - 22, 4, 18, TABH - 4), C_DIM, fR);
            AddHit(R(tx + tw - 22, 4, 18, TABH - 4), H_CLOSE, pi, i);
        }
    }
    float px = x + 6 + visible * (tw + 2);
    if (overflow) {
        RF listButton = R(px, 4, 58, TABH - 4);
        Fill(listButton, C_SIDE, 5.f);
        Txt(L"All " + std::to_wstring(n) + L" \x25BE", listButton, C_TEXT, fB);
        AddHit(listButton, H_TABLIST, pi);
        px += listPitch;
    }
    Txt(L"+", R(px, 4, 24, TABH - 4), C_DIM, fB);
    AddHit(R(px, 4, 24, TABH - 4), H_NEWTAB, pi);
    if (!g_dual) {  // split button: brings the second panel back
        RF sb = R(x + w - 34, 6, 26, TABH - 8);
        Fill(sb, C_SIDE, 5.f);
        Stroke(R(sb.left + 6, sb.top + 6, 6, sb.bottom - sb.top - 12), C_DIM, 1.f, 1.4f);
        Stroke(R(sb.left + 14, sb.top + 6, 6, sb.bottom - sb.top - 12), C_DIM, 1.f, 1.4f);
        AddHit(sb, H_SPLIT, pi);
    }
    // nav row
    float ny = TABH;
    Fill(R(x, ny, w, NAVH), C_PANEL);
    // back, forward, up: drawn as thick vector arrows (dx,dy = pointing direction)
    const float dirs[3][2] = {{-1, 0}, {1, 0}, {0, -1}};
    for (int i = 0; i < 3; i++) {
        float bx = x + 8 + i * 30;
        bool en = i == 0 ? !t.back.empty() : i == 1 ? !t.fwd.empty() : true;
        Fill(R(bx, ny + 4, 28, NAVH - 8), C_APP, 5.f);
        Brush(en ? C_TEXT : C_FILE);
        float cx = bx + 14, cy = ny + NAVH / 2, dx = dirs[i][0], dy = dirs[i][1], px = -dy, py = dx;
        auto ln = [&](float ax, float ay, float bx2, float by2) {
            g_rt->DrawLine(D2D1::Point2F(cx + dx * ax + px * ay, cy + dy * ax + py * ay),
                           D2D1::Point2F(cx + dx * bx2 + px * by2, cy + dy * bx2 + py * by2), g_br, 2.6f);
        };
        ln(-7, 0, 7, 0); ln(7, 0, 1.5f, -5.5f); ln(7, 0, 1.5f, 5.5f);
        AddHit(R(bx, ny + 4, 26, NAVH - 8), H_NAV, pi, i);
    }
    float bx0 = x + 104, bw = w - 112;
    RF bar = R(bx0, ny + 4, bw, NAVH - 8);
    Fill(bar, C_APP, 5.f);
    AddHit(bar, H_CRUMBBG, pi);
    if (pn.mode == 1) {
        if (pn.sel) Fill(R(bx0 + 6, ny + 5, std::min(TW(pn.edit, fL) + 4, bw - 12), NAVH - 10), C_SELFILL, 3.f);
        Txt(pn.edit + (pn.sel ? L"" : L"|"), R(bx0 + 8, ny + 4, bw - 16, NAVH - 8), C_TEXT, fL);
        Stroke(bar, C_SELLINE, 5.f, 1.f);
    } else if (t.collection) {
        Txt(L"Collection", R(bx0 + 8, ny + 4, bw - 16, NAVH - 8), C_TEXT, fL);
    } else {
        auto cr = Crumbs(t.path);
        float avail = bw - 16, tot = 0;
        vector<float> ws;
        for (auto& c : cr) ws.push_back(TW(c.first, fL) + 22);
        size_t s = 0;
        for (float v : ws) tot += v;
        while (tot > avail && s + 1 < cr.size()) tot -= ws[s++];
        float cx = bx0 + 8;
        if (s > 0) { Txt(L"…", R(cx, ny + 4, 16, NAVH - 8), C_DIM, fL); cx += 18; }
        for (size_t i = s; i < cr.size(); i++) {
            float sw = ws[i] - 22;
            Txt(cr[i].first, R(cx, ny + 4, sw + 4, NAVH - 8), i + 1 == cr.size() ? C_TEXT : C_DIM, fL);
            AddHit(R(cx, ny + 4, sw, NAVH - 8), H_CRUMB, pi, 0, cr[i].second);
            cx += sw;
            if (i + 1 < cr.size()) { Txt(L"›", R(cx, ny + 4, 18, NAVH - 8), C_FILE, fL); cx += 22; }
        }
    }
    // header
    float hy = TABH + NAVH;
    Fill(R(x, hy, w, HDRH), C_SIDE);
    struct Col { const wchar_t* n; float x, w; bool right; int idx; };  // idx: the sort column, 0 Name, 1..NCOL built-in, 100+ property
    constexpr float barW = 14.f;
    vector<Col> cols = {{L"Name", x + 32, 0, false, 0}};
    for (int k : g_colOrder) if (g_colMask >> k & 1) cols.push_back({g_colName[k], 0, g_colW[pi][k], g_colRight[k], k + 1});
    for (size_t j = 0; j < g_xcols.size(); j++) cols.push_back({g_xcols[j].label.c_str(), 0, g_xcols[j].w[pi], g_xcols[j].right, 100 + (int)j});
    float used = 0, colRoom = w - barW - 6 - 32 - 150;  // Name keeps at least 150
    size_t fit = 1;
    for (; fit < cols.size() && used + cols[fit].w <= colRoom; fit++) used += cols[fit].w;
    const size_t dropped = cols.size() - fit;  // columns that do not fit drop off the right end until the panel is wider
    cols.resize(fit);
    float edge = x + w - barW - 6 - used;
    cols[0].w = edge - x - 40;
    for (size_t i = 1; i < cols.size(); i++) { cols[i].x = edge; edge += cols[i].w; }
    if (pn.view == 0 && t.collection) {
        float nameWidth = std::max(1.f, w - 46) * .45f;
        Txt(L"Name", R(x + 32, hy, nameWidth, HDRH), C_TEXT, fB);
        Txt(L"Containing folder", R(x + 36 + nameWidth, hy, w - nameWidth - 44, HDRH), C_DIM, fB);
    } else if (pn.view == 0) {
        AddHit(R(x, hy, w, HDRH), H_HEADER, pi, -1);  // empty part of the bar; right-click anywhere on it picks columns (-1 = no sort)
        if (dropped) Txt(L"+" + std::to_wstring(dropped), R(x + w - barW - 6, hy, barW + 6, HDRH), C_SELLINE, fB);  // columns turned on but out of room
        for (auto& c : cols) {
            wstring label = c.n;
            if (t.sortCol == c.idx) label += t.asc ? L" ▲" : L" ▼";
            bool typeOn = c.idx == 1 && !t.types.empty();
            Txt(label, R(c.x, hy, c.w - (c.right ? 10 : 0), HDRH), typeOn || t.sortCol == c.idx ? C_TEXT : C_DIM, c.right ? fR : fB);
            AddHit(R(c.idx == 0 ? x : c.x, hy, c.w + (c.idx == 0 ? 32 : 0), HDRH), H_HEADER, pi, c.idx);
            if (c.idx == 1) {  // filter button inside the Type header cell
                RF fr = R(c.x + c.w - 22, hy + 3, 20, HDRH - 6);
                if (typeOn) Fill(fr, C_SELFILL, 4.f);
                Txt(L"▾", fr, typeOn ? C_SELLINE : C_DIM, fB);
                AddHit(fr, H_TYPEFILT, pi);
            }
            if (c.idx >= 1) AddHit(R(c.x - 3, hy, 7, HDRH), H_COLSZ, pi, c.idx);  // grip on the column's left edge
        }
    }
    // rows
    float ry = hy + HDRH, rh = H - FOOTH - ry;
    pn.ly0 = ry; pn.ly1 = H - FOOTH;
    // grid views: tile size and how many tiles fit per row
    const float tileW = pn.view == 2 ? 240.f : 96.f, tileH = pn.view == 2 ? 240.f : 96.f, icoPx = pn.view == 2 ? 192.f : 48.f;
    int ncols = pn.view == 0 ? 1 : std::max(1, (int)((w - barW - 8) / tileW));
    int nrows = std::max(1, (int)(rh / (pn.view == 0 ? ROWH : tileH)));
    bool wasInView = t.sel >= t.top && t.sel < t.top + pn.rows * pn.cols;
    bool resized = pn.cols != ncols || pn.rows != nrows;
    pn.cols = ncols; pn.rows = nrows;
    int per = ncols * nrows;
    int row = t.top / ncols;
    if (t.revealSelection || (resized && wasInView)) {
        int selectedRow = t.sel / ncols;
        row = std::clamp(row, selectedRow - nrows + 1, selectedRow);
    }
    ScrollToRow(pi, row);
    // F2 rename edits the name where it sits: an opaque box with the selection and caret
    auto renameBox = [&](RF r) {
        float bx = r.left + 4, tw = TW(pn.edit, fL), cw = TW(pn.edit.substr(0, std::min(pn.car, pn.edit.size())), fL);
        Fill(r, C_PANEL, 3.f); Stroke(r, C_SELLINE, 3.f, 2.f);
        if (pn.sel) Fill(R(bx, r.top + 3, std::min(pn.selEnd == wstring::npos ? tw : TW(pn.edit.substr(0, pn.selEnd), fL), r.right - bx - 4) + 2, r.bottom - r.top - 6), C_SELFILL, 2.f);
        Txt(pn.edit, R(bx, r.top, r.right - bx - 2, r.bottom - r.top), C_TEXT, fL);
        if (!pn.sel) Fill(R(bx + cw, r.top + 4, 1.5f, r.bottom - r.top - 8), C_TEXT);
    };
    bool renaming = act && pn.mode == 4;
    g_rt->PushAxisAlignedClip(R(x, ry, std::max(0.f, w - barW), std::max(0.f, rh)), D2D1_ANTIALIAS_MODE_ALIASED);
    for (int i = t.top; i < (int)t.vis.size() && i < t.top + per; i++) {
        const Entry& e = t.e[t.vis[i]];
        if (pn.view != 0) {  // thumbnail tile: big icon over the name
            int k = i - t.top;
            float tx = x + 4 + (k % ncols) * tileW, ty = ry + (k / ncols) * tileH;
            RF tr2 = R(tx + 2, ty + 2, tileW - 4, tileH - 4);
            if (IsSel(t, i)) {
                Fill(tr2, C_SELFILL, 6.f);
                if (i == t.sel) Stroke(R(tx + 2.5f, ty + 2.5f, tileW - 5, tileH - 5), act ? C_SELLINE : C_LINE, 6.f, 1.f);
            }
            if (pi == g_dropPane && i == g_dropRow) Stroke(R(tx + 2.5f, ty + 2.5f, tileW - 5, tileH - 5), C_SELLINE, 6.f, 2.f);
            RF hit = tr2;
            hit.right = std::min(hit.right, x + w - barW);
            hit.bottom = std::min(hit.bottom, pn.ly1);
            AddHit(hit, H_ROW, pi, i);
            float ix = tx + (tileW - icoPx) / 2, iy = ty + 8, sc = icoPx / 16.f;
            ID2D1Bitmap* ib = e.dir && !e.ico.empty() ? IcoBitmap(e.ico, icoPx) : nullptr;
            if (ib) g_rt->DrawBitmap(ib, R(ix, iy, icoPx, icoPx), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            else if (!e.dir && e.status == fxp::ReferenceStatus::Available && DrawShell(RowPath(t, e), e.cloud ? 48 : (pn.view == 2 ? 384 : 96), R(ix, iy, icoPx, icoPx))) {}  // cloud placeholders: icon only, never recall the file
            else {  // the 16-px vector glyphs, scaled up
                D2D1_MATRIX_3X2_F old; g_rt->GetTransform(&old);
                g_rt->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc, D2D1::Point2F(0, 0)) * D2D1::Matrix3x2F::Translation(ix, iy) * old);
                if (e.dir) FolderIcon(0, 1, e.customColor ? e.customColor : C_FOLDER); else FileIcon(0, 0);
                g_rt->SetTransform(old);
            }
            if (renaming && i == t.sel) renameBox(R(tx + 4, ty + 8 + icoPx + 2, tileW - 8, 24));
            else Txt(t.collection ? (e.status == fxp::ReferenceStatus::Available ? L"" : e.type + L"  ") + std::wstring(PathFindFileNameW(e.name.c_str())) + L"  " + Parent(e.name) : e.name, R(tx + 6, ty + 8 + icoPx + 4, tileW - 12, tileH - icoPx - 16), C_TEXT, fL);
            continue;
        }
        float y = ry + (i - t.top) * ROWH;
        if (i & 1) Fill(R(x, y, w, ROWH), C_ALT);
        if (IsSel(t, i)) {
            Fill(R(x + 3, y + 1, w - 6, ROWH - 2), C_SELFILL, 4.f);
            if (i == t.sel) Stroke(R(x + 3.5f, y + 1.5f, w - 7, ROWH - 3), act ? C_SELLINE : C_LINE, 4.f, 1.f);
        }
        if (pi == g_dropPane && i == g_dropRow) {
            Fill(R(x + 3, y + 1, w - 6, ROWH - 2), C_SELFILL, 4.f);
            Stroke(R(x + 3.5f, y + 1.5f, w - 7, ROWH - 3), C_SELLINE, 4.f, 2.f);
        }
        AddHit(R(x, y, w - barW, std::min(ROWH, pn.ly1 - y)), H_ROW, pi, i);
        if (e.dir) {
            ID2D1Bitmap* ib = e.ico.empty() ? nullptr : IcoBitmap(e.ico, 16);
            if (ib) g_rt->DrawBitmap(ib, R(x + 8, y + (ROWH - 16) / 2, 16, 16), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            else FolderIcon(x + 10, y + (ROWH - 13) / 2, e.customColor ? e.customColor : C_FOLDER);
        } else if (e.status != fxp::ReferenceStatus::Available || !DrawShell(RowPath(t, e), 32, R(x + 8, y + (ROWH - 16) / 2, 16, 16))) FileIcon(x + 10, y + (ROWH - 15) / 2);
        if (t.collection) {
            float available = std::max(1.f, w - barW - 38);
            float nameWidth = available * .45f;
            wstring leaf = PathFindFileNameW(e.name.c_str());
            if (leaf.empty()) leaf = e.name;
            if (e.status != fxp::ReferenceStatus::Available) leaf = e.type + L"  " + leaf;
            Txt(leaf, R(x + 32, y, nameWidth, ROWH), C_TEXT, fL);
            Txt(Parent(e.name), R(x + 36 + nameWidth, y, available - nameWidth, ROWH), C_DIM, fL);
            continue;
        }
        if (renaming && i == t.sel) renameBox(R(cols[0].x - 4, y + 1, std::max(cols[0].w, 260.f), ROWH - 2));
        else Txt(e.name, R(cols[0].x, y, cols[0].w, ROWH), C_TEXT, fL);
        for (auto& c : cols) {
            if (c.idx == 0) continue;
            RF cr2 = R(c.x, y, c.w - (c.right ? 10 : 4), ROWH);
            switch (c.idx) {
                case 1: Txt(e.type, cr2, C_DIM, fL); break;
                case 2: if (e.mt.dwHighDateTime | e.mt.dwLowDateTime) Txt(FmtDate(e.mt), cr2, C_DIM, fL); break;
                case 3: Txt(e.dir && e.folders > 0 ? std::to_wstring(e.folders) : L"--", cr2, e.dir ? C_DIM : C_FILE, fR); break;
                case 4: Txt(e.dir && e.files > 0 ? std::to_wstring(e.files) : L"--", cr2, e.dir ? C_DIM : C_FILE, fR); break;
                case 5: Txt(e.dir ? (e.size > 0 ? FmtSize(e.size) : L"--") : FmtSize(e.size), cr2, C_DIM, fR); break;
                case 6: if (e.ct.dwHighDateTime | e.ct.dwLowDateTime) Txt(FmtDate(e.ct), cr2, C_DIM, fL); break;
                case 7: if (e.at.dwHighDateTime | e.at.dwLowDateTime) Txt(FmtDate(e.at), cr2, C_DIM, fL); break;
                case 8: Txt(AttrText(e.attr), cr2, C_DIM, fL); break;
                default: if (auto it = e.xv.find(g_xcols[c.idx - 100].canon); it != e.xv.end()) Txt(it->second.s, cr2, C_DIM, c.right ? fR : fL); break;
            }
        }
    }
    g_rt->PopAxisAlignedClip();
    if (rh > 0) {
        int maxRow = MaxScrollRow(t, pn);
        pn.thumbH = std::min(rh, std::max(24.f, rh * nrows / (maxRow + nrows)));
        pn.thumbY = ry + (maxRow ? (rh - pn.thumbH) * (t.top / ncols) / maxRow : 0.f);
        Fill(R(x + w - barW, ry, barW, rh), C_SIDE);
        if (maxRow) {
            Fill(R(x + w - barW + 3, pn.thumbY, barW - 6, pn.thumbH), C_DIM, 4.f);
            AddHit(R(x + w - barW, ry, barW, rh), H_SCROLL, pi);
        }
    }
    if (t.loading && !t.collection) Txt(L"Loading…", R(x + 16, ry + 6, w - 32, ROWH), C_DIM, fL);
    else if (t.err) Txt(L"Cannot open this folder", R(x + 16, ry + 6, w - 32, ROWH), C_WARN, fL);
    else if (!t.sq.empty() && t.e.empty()) Txt(L"No matches", R(x + 16, ry + 6, w - 32, ROWH), C_DIM, fL);
    // footer
    float fy = H - FOOTH;
    Fill(R(x, fy, w, FOOTH), C_SIDE);
    RF fb = R(x + 8, fy + 3, std::min(w * 0.35f, 280.f), FOOTH - 6);
    Fill(fb, C_APP, 5.f);
    AddHit(fb, H_FOOTFILTER, pi);
    if (!t.filter.empty() || !t.types.empty()) {  // one click drops the name filter and every type filter
        RF cb = R(fb.right + 8, fy + 3, 118, FOOTH - 6);
        Fill(cb, C_SELFILL, 5.f);
        Stroke(R(cb.left + .5f, cb.top + .5f, 117, FOOTH - 7), C_SELLINE, 5.f, 1.f);
        Txt(L"✕  Clear filters", cb, C_TEXT, fL);
        AddHit(cb, H_CLEARFILT, pi);
    }
    // view: detailed list, small thumbnails, large thumbnails
    for (int v = 0; v < 3; v++) {
        float bx = x + w - 236 - (3 - v) * 30;
        RF vb = R(bx, fy + 2, 26, FOOTH - 4);
        if (pn.view == v) Fill(vb, C_SELFILL, 5.f);
        Brush(pn.view == v ? C_TEXT : C_DIM);
        float cx = bx + 13, cy = fy + FOOTH / 2;
        if (v == 0) for (int r = -1; r <= 1; r++) { g_rt->FillRectangle(R(cx - 7, cy + r * 5 - 1, 3, 2), g_br); g_rt->FillRectangle(R(cx - 2, cy + r * 5 - 1, 9, 2), g_br); }
        else if (v == 1) for (int r = 0; r < 2; r++) for (int c = 0; c < 2; c++) g_rt->FillRectangle(R(cx - 6 + c * 7, cy - 6 + r * 7, 5, 5), g_br);
        else g_rt->FillRectangle(R(cx - 6, cy - 6, 12, 12), g_br);
        AddHit(vb, H_VIEW, pi, v);
    }
    int nd = 0, nf = 0;
    for (int v : t.vis) (t.e[v].dir ? nd : nf)++;
    RF ft = R(fb.left + 8, fb.top, fb.right - fb.left - 16, FOOTH - 6);
    if (pn.mode == 3) {  // search typing (F2 rename is drawn on the row)
        const wchar_t* lb = L"Search: ";
        if (pn.sel) Fill(R(ft.left + TW(lb, fL), ft.top + 3, std::min(TW(pn.edit, fL) + 4, ft.right - ft.left - TW(lb, fL)), ft.bottom - ft.top - 6), C_SELFILL, 3.f);
        Txt(wstring(lb) + pn.edit + (pn.sel ? L"" : L"|") + (g_searchSub ? L"    [This folder and subfolders, Tab changes]" : L"    [This folder only, Tab changes]"), ft, C_TEXT, fL); Stroke(fb, C_SELLINE, 5.f, 1.f);
    }
    else if (pn.mode == 2) { Txt(t.filter + L"|", ft, C_TEXT, fL); Stroke(fb, C_SELLINE, 5.f, 1.f); }
    else if (!t.sq.empty() && t.filter.empty()) Txt(L"Search: " + t.sq + (t.ssub ? L"  in this folder and subfolders" : L"  in this folder only") + (t.loading ? L" …" : L"  (" + std::to_wstring(t.e.size()) + (t.scap ? L"+)" : L")")), ft, C_TEXT, fL);
    else Txt(t.filter.empty() ? L"Filter " + std::to_wstring(t.e.size()) + L" items..." : t.filter, ft, t.filter.empty() ? C_FILE : C_TEXT, fL);
    if (!g_deleteJobs.empty()) {
        float dx = (!t.filter.empty() || !t.types.empty()) ? fb.right + 134 : fb.right + 12;
        float dw = (x + w - 332) - dx;
        if (dw >= 72) {
            wstring ds = g_deleteJobs.size() > 1 ? (L"Deleting (" + std::to_wstring(g_deleteJobs.size()) + L")…") : L"Deleting…";
            Txt(ds, R(dx, fy, dw, FOOTH), C_TEXT, fL);
        }
    }
    { int ns = t.nosel ? 0 : t.msel.empty() ? 0 : (int)t.msel.size();
      wstring cnt = std::to_wstring(nd) + L" Folders   " + std::to_wstring(nf) + L" Files";
      if (ns > 1) cnt = std::to_wstring(ns) + L" selected";
      Txt(cnt, R(x + w - 220, fy, 212, FOOTH), ns > 1 ? C_TEXT : C_DIM, fR); }
    if (pi == g_dropPane && g_dropRow < 0) Stroke(R(x + 1.5f, 1.5f, w - 3, H - 3), C_SELLINE, 0, 3.f);
    if (g_pv && act && !g_pvFloat) DrawPreview(pi, dockW > 0 ? x + w : x, dockW > 0 ? dockW : w, H, dockW > 0);
    w = fullW;
    if (g_cp && act) DrawIconPicker(pi, x, w, H);
    // border
    if (act) Stroke(R(x + 0.75f, 0.75f, w - 1.5f, H - 1.5f), C_ACTIVE, 0, 1.5f);
    else Fill(R(x, 0, 1, H), C_LINE);
}

static void DrawSidebar(float H) {
    Fill(R(0, 0, SBW, H), C_SIDE);
    // the list scrolls under the filter box (top) and Preferences bar (bottom), which are drawn over it afterwards
    g_sideScroll = std::clamp(g_sideScroll, 0.f, std::max(0.f, g_sideContent - (H - 72)));
    auto shown = [&](float yy) { return yy >= 42 && yy < H - 82; };  // hit areas only where visible
    const wchar_t* secName[] = {L"Quick Access", L"Bookmarks", L"Storage", L"User folders"};
    // the sidebar entry matching the active tab's folder gets a highlight and an accent bar
    auto norm = [](wstring s) { while (s.size() > 1 && (s.back() == L'\\' || s.back() == L'/')) s.pop_back(); return s; };
    wstring here = norm(T(g_act).path);
    auto isHere = [&](const wstring& p) { return !here.empty() && _wcsicmp(norm(p).c_str(), here.c_str()) == 0; };
    auto isDrop = [&](const wstring& p) { return !g_dropSide.empty() && _wcsicmp(norm(p).c_str(), norm(g_dropSide).c_str()) == 0; };
    auto mark = [&](float my, float mh) {
        Fill(R(6, my, SBW - 12, mh), C_SELFILL, 5.f);
        Fill(R(6, my + 4, 3, mh - 8), C_SELLINE, 1.5f);
    };
    float y = 46 - g_sideScroll;
    for (int s = 0; s < 4; s++) {
        wstring head = (g_secOpen[s] ? L"⌵  " : L"›  ") + wstring(secName[s]);
        Txt(head, R(14, y, SBW - 28, 24), C_DIM, fB);
        if (shown(y)) AddHit(R(0, y, SBW, 24), H_SECTION, s);
        y += 26;
        if (!g_secOpen[s]) continue;
        if (s == 2) {
            for (auto& d : g_drives) {
                if (isHere(wstring(1, d.letter) + L":\\")) mark(y - 2, 34);
                if (isDrop(wstring(1, d.letter) + L":\\")) Stroke(R(6, y - 2, SBW - 12, 34), C_SELLINE, 5.f, 2.f);
                Txt(wstring(1, d.letter) + L":  " + d.label, R(24, y, SBW - 120, 20), C_TEXT, fL);
                if (d.ok) {
                    wchar_t b[32]; swprintf(b, 32, L"%.0f GB free", d.freeB / 1073741824.0);
                    Txt(b, R(SBW - 110, y, 98, 20), C_DIM, fR);
                    Fill(R(24, y + 22, SBW - 40, 6), C_LINE, 3.f);
                    Fill(R(24, y + 22, (SBW - 40) * (float)std::min(1.0, d.pct), 6), d.pct > 0.9 ? C_WARN : C_OK, 3.f);
                }
                if (shown(y)) AddHit(R(0, y, SBW, 34), H_SIDE, 0, 0, wstring(1, d.letter) + L":\\");
                y += 38;
            }
            continue;
        }
        for (auto& it : g_side) {
            if (it.sec != s) continue;
            if (!g_sideFilter.empty() && !StrStrIW(it.label.c_str(), g_sideFilter.c_str())) continue;
            if (isHere(it.path)) mark(y, 24);
            if (isDrop(it.path)) Stroke(R(6, y, SBW - 12, 24), C_SELLINE, 5.f, 2.f);
            SideFolderIcon(22, y + 5, it.path);
            Txt(it.label, R(46, y, SBW - 56, 24), C_TEXT, fL);
            if (shown(y)) AddHit(R(0, y, SBW, 24), H_SIDE, 0, 0, it.path);
            y += 26;
        }
        y += 6;
    }
    g_sideContent = y + g_sideScroll;
    Fill(R(0, 0, SBW, 42), C_SIDE);
    RF fb = R(10, 10, SBW - 20, 26);
    Fill(fb, C_APP, 5.f);
    AddHit(fb, H_SIDEFILTER);
    RF ft = R(18, 10, SBW - 36, 26);
    if (g_sideFocus) { Txt(g_sideFilter + L"|", ft, C_TEXT, fL); Stroke(fb, C_SELLINE, 5.f, 1.f); }
    else Txt(g_sideFilter.empty() ? L"Filter Quick Access..." : g_sideFilter, ft, g_sideFilter.empty() ? C_FILE : C_TEXT, fL);
    Fill(R(0, H - 72, SBW, 72), C_SIDE);
    Fill(R(0, H - 72, SBW, 1), C_LINE);
    // Clean vector speech-bubble icon for feedback row.
    Stroke(R(18, H - 60, 14, 10), C_DIM, 2.f, 1.3f);
    Brush(C_DIM);
    g_rt->DrawLine(D2D1::Point2F(22, H - 50), D2D1::Point2F(20, H - 46), g_br, 1.3f);
    g_rt->DrawLine(D2D1::Point2F(20, H - 46), D2D1::Point2F(26, H - 50), g_br, 1.3f);
    Txt(L"Report bug / feature", R(40, H - 71, SBW - 52, 32), C_DIM, fL);
    AddHit(R(0, H - 72, SBW, 34), H_FEEDBACK);
    Fill(R(14, H - 38, SBW - 28, 1), C_LINE);
    Txt(L"⚙  Preferences", R(18, H - 36, SBW - 36, 34), C_DIM, fL);
    AddHit(R(0, H - 38, SBW, 38), H_PREFS);
}

static bool EnsureRT(HWND h, ID2D1HwndRenderTarget*& rt, ID2D1SolidColorBrush*& br) {
    if (rt) return true;
    RECT rc; GetClientRect(h, &rc);
    if (FAILED(g_d2d->CreateHwndRenderTarget(D2D1::RenderTargetProperties(),
            D2D1::HwndRenderTargetProperties(h, D2D1::SizeU(rc.right, rc.bottom)), &rt))) return false;
    rt->CreateSolidColorBrush(D2D1::ColorF(0), &br);
    return true;
}
#include "findit_panel.h"

static void Paint() {
    if (g_pv) SyncPreview();
    if (!EnsureRT(g_hwnd, g_rt, g_br)) return;
    UINT dpi = GetDpiForWindow(g_hwnd);
    g_rt->SetDpi((float)dpi, (float)dpi);
    RECT rc; GetClientRect(g_hwnd, &rc);
    float W = rc.right * 96.f / dpi, H = rc.bottom * 96.f / dpi;
    g_rt->BeginDraw();
    g_rt->Clear(D2D1::ColorF(C_APP));
    g_hits.clear();
    DrawSidebar(H);
    float avail = W - SBW, pw = avail < 520 ? avail / 2 : std::clamp(avail * g_split, 260.f, avail - 260.f);
    if (g_dual) {
        g_divX = SBW + pw;
        DrawPanel(0, SBW, pw, H);
        DrawPanel(1, SBW + pw, avail - pw, H);
    } else {
        g_divX = -1000; g_act = g_only;
        DrawPanel(g_only, SBW, avail, H);
    }
    if (g_dragDiv) Fill(R(g_divX - 1, 0, 2, H), C_SELLINE);
    if (g_band.on) {
        RF b = D2D1::RectF(std::min(g_band.x0, g_band.x1), std::min(g_band.y0, g_band.y1), std::max(g_band.x0, g_band.x1), std::max(g_band.y0, g_band.y1));
        g_br->SetColor(D2D1::ColorF(C_SELLINE, 0.18f)); g_rt->FillRectangle(b, g_br);
        Stroke(b, C_SELLINE, 0, 1.f);
    }
    DrawFindItPanel(W, H);
    if (g_rt->EndDraw() == D2DERR_RECREATE_TARGET) {
        DropPvBitmap(); DropIcoBitmaps(); DropShellBitmaps(); DropFindItThumbs(); g_br->Release(); g_rt->Release(); g_br = nullptr; g_rt = nullptr;
    }
}

// ---- settings, fonts, chrome ----
static wstring IniPath() {
    static wstring p;
    if (p.empty()) {
        wstring d = Known(FOLDERID_RoamingAppData) + L"\\FXP";
        SHCreateDirectoryExW(nullptr, d.c_str(), nullptr);
        p = d + L"\\settings.ini";
    }
    return p;
}
static bool SaveSettings() {
    const wstring path = IniPath();
    bool saved = true;
    auto write = [&](const wchar_t* key, const wstring& value) {
        if (!WritePrivateProfileStringW(L"FXP", key, value.c_str(), path.c_str())) saved = false;
    };
    auto w = [&](const wchar_t* key, int value) { write(key, std::to_wstring(value)); };
    w(L"theme", g_themeIdx); w(L"font", g_fontSize); w(L"density", g_density[0]); w(L"densityb", g_density[1]); w(L"hidden", g_showHidden);
    w(L"countslow", g_countSlow); w(L"split", (int)(g_split * 1000)); w(L"dual", g_dual); w(L"only", g_only); w(L"pvdock", g_pvDock); w(L"typesort", g_typeSort); w(L"searchsub", g_searchSub); w(L"view", P[0].view); w(L"view1", P[1].view); w(L"cols", (int)g_colMask);
    for (int k = 0; k < NCOL; k++) { w((L"colw" + std::to_wstring(k)).c_str(), (int)g_colW[0][k]); w((L"colwb" + std::to_wstring(k)).c_str(), (int)g_colW[1][k]); }
    wstring xc;  // property columns: System.Name,leftWidth,rightWidth;...
    for (auto& c : g_xcols) xc += c.canon + L"," + std::to_wstring((int)c.w[0]) + L"," + std::to_wstring((int)c.w[1]) + L";";
    write(L"xcols", xc);
    w(L"startmode", g_startMode);
    write(L"startL", g_startSet[0]);
    write(L"startR", g_startSet[1]);
    write(L"fontname", g_fontName);
    const wchar_t* ck[] = {L"cc_bg", L"cc_panel", L"cc_accent", L"cc_text", L"cc_line"};
    for (int i = 0; i < 5; i++) w(ck[i], (int)g_cc[i]);
    return saved;
}
static wstring TabList(int pi) {
    wstring s;
    for (auto& t : P[pi].tabs) { if (t.collection) continue; if (!s.empty()) s += L'|'; s += t.path; }
    return s;
}
static wstring IniStr(const wchar_t* k) {
    vector<wchar_t> b(16384);
    GetPrivateProfileStringW(L"FXP", k, L"", b.data(), (DWORD)b.size(), IniPath().c_str());
    return b.data();
}
// Folders that still exist, from a '|' separated list (network paths are taken on trust, as in Go).
static vector<wstring> ValidDirs(const wstring& s) {
    vector<wstring> v;
    for (size_t a = 0; a <= s.size();) {
        size_t b = s.find(L'|', a);
        if (b == wstring::npos) b = s.size();
        wstring p = s.substr(a, b - a);
        if (!p.empty() && (IsSlow(p) || IsDir(p))) v.push_back(p);
        a = b + 1;
    }
    return v;
}
// Bookmarks are the sidebar's section 1. Once the user changes them the whole list is kept in the ini and replaces the defaults.
static void SaveBookmarks() {
    wstring s;
    for (auto& it : g_side) if (it.sec == 1) { if (!s.empty()) s += L'|'; s += it.path; }
    WritePrivateProfileStringW(L"FXP", L"bm", s.c_str(), IniPath().c_str());
    WritePrivateProfileStringW(L"FXP", L"bmset", L"1", IniPath().c_str());
}
static void ToggleBookmark(bool add) {
    if (T(g_act).collection) return;  // Ctrl+B adds the active folder, Ctrl+Shift+B removes it
    wstring p = T(g_act).path;
    auto it = std::find_if(g_side.begin(), g_side.end(), [&](const SItem& s) { return s.sec == 1 && !_wcsicmp(s.path.c_str(), p.c_str()); });
    if (add) {
        if (it != g_side.end()) return;
        wstring n = PathFindFileNameW(p.c_str());
        g_side.push_back({1, n.empty() || n == L"\\" ? p : n, p});
    } else {
        if (it == g_side.end()) return;
        g_side.erase(it);
    }
    SaveBookmarks();
}
static int SavedTabIndex(const Panel& pane) {
    int index = -1;
    for (int i = 0; i <= pane.cur && i < (int)pane.tabs.size(); ++i)
        if (!pane.tabs[i].collection) ++index;
    return std::max(0, index);
}
static void SaveLast() {
    for (int i = 0; i < 2; i++) {
        const wchar_t* k = i ? L"lastR" : L"lastL";
        WritePrivateProfileStringW(L"FXP", k, TabList(i).c_str(), IniPath().c_str());
        WritePrivateProfileStringW(L"FXP", i ? L"curR" : L"curL", std::to_wstring(SavedTabIndex(P[i])).c_str(), IniPath().c_str());
    }
}
static void ApplyDensity() {
    for (int i = 0; i < 2; i++) {
        float base = g_density[i] == 0 ? 20.f : g_density[i] == 2 ? 30.f : 24.f;
        float pad = g_density[i] == 0 ? 5.f : g_density[i] == 2 ? 14.f : 9.f;
        g_rowh[i] = std::max(base, (float)g_fontSize + pad);
    }
}
static const int FONT_MIN = 8, FONT_MAX = 22;
static void LoadSettings() {
    auto r = [](const wchar_t* k, int d) { return (int)GetPrivateProfileIntW(L"FXP", k, d, IniPath().c_str()); };
    const wchar_t* ck[] = {L"cc_bg", L"cc_panel", L"cc_accent", L"cc_text", L"cc_line"};
    for (int i = 0; i < 5; i++) g_cc[i] = (UINT32)r(ck[i], (int)g_cc[i]) & 0xFFFFFF;
    BuildCustom();
    wchar_t fnm[128];
    GetPrivateProfileStringW(L"FXP", L"fontname", L"Segoe UI", fnm, 128, IniPath().c_str());
    g_fontName = fnm[0] ? fnm : L"Segoe UI";
    g_themeIdx = std::clamp(r(L"theme", 0), 0, NTHEMES);
    g_fontSize = std::clamp(r(L"font", 13), FONT_MIN, FONT_MAX);
    g_density[0] = std::clamp(r(L"density", 1), 0, 2);
    g_density[1] = std::clamp(r(L"densityb", g_density[0]), 0, 2);  // old settings: right panel follows the left
    g_showHidden = r(L"hidden", 1) != 0;
    g_countSlow = r(L"countslow", 0) != 0;
    g_split = std::clamp(r(L"split", 500) / 1000.f, 0.f, 1.f);
    g_dual = r(L"dual", 1) != 0;
    g_only = std::clamp(r(L"only", 0), 0, 1);
    g_pvDock = std::clamp(r(L"pvdock", 1), 0, 2);
    g_typeSort = r(L"typesort", 0) != 0;
    g_searchSub = r(L"searchsub", 1) != 0;
    g_startMode = r(L"startmode", 0) != 0;
    g_startSet[0] = IniStr(L"startL"); g_startSet[1] = IniStr(L"startR");
    P[0].view = std::clamp(r(L"view", 0), 0, 2);
    P[1].view = std::clamp(r(L"view1", 0), 0, 2);
    g_colMask = (unsigned)r(L"cols", 0x1F) & ((1u << NCOL) - 1);
    for (int k = 0; k < NCOL; k++) {
        g_colW[0][k] = (float)std::clamp(r((L"colw" + std::to_wstring(k)).c_str(), (int)g_colDef[k]), 30, 400);
        g_colW[1][k] = (float)std::clamp(r((L"colwb" + std::to_wstring(k)).c_str(), (int)g_colW[0][k]), 30, 400);  // old settings: right panel starts from the left one's widths
    }
    g_xcols.clear();
    std::wstringstream xs(IniStr(L"xcols"));
    for (wstring item; std::getline(xs, item, L';');) {
        std::wstringstream is(item);
        wstring canon, a, b;
        std::getline(is, canon, L','); std::getline(is, a, L','); std::getline(is, b, L',');
        PropCol c;
        if (!MakeCol(canon, c)) continue;
        if (!a.empty()) { c.w[0] = (float)std::clamp(_wtoi(a.c_str()), 30, 400); c.w[1] = (float)std::clamp(_wtoi(b.c_str()), 30, 400); }
        g_xcols.push_back(std::move(c));
    }
    g_th = ThemeAt(g_themeIdx);
    ApplyDensity();
}
static IDWriteTextFormat* MkFmt(float size, DWRITE_FONT_WEIGHT wt, DWRITE_TEXT_ALIGNMENT al, const wchar_t* fam = nullptr) {
    IDWriteTextFormat* f = nullptr;
    if (FAILED(g_dw->CreateTextFormat(fam ? fam : g_fontName.c_str(), nullptr, wt, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &f)) || !f)
        return nullptr;
    f->SetTextAlignment(al);
    f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    IDWriteInlineObject* sign = nullptr;
    if (SUCCEEDED(g_dw->CreateEllipsisTrimmingSign(f, &sign)) && sign) {
        DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        f->SetTrimming(&tr, sign);
        sign->Release();
    }
    return f;
}
static void MakeFonts() {
    for (auto* f : {fL, fR, fB}) if (f) f->Release();
    fL = MkFmt((float)g_fontSize, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    fR = MkFmt((float)g_fontSize, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING);
    fB = MkFmt((float)g_fontSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    if (fM) fM->Release();
    g_dw->CreateTextFormat(L"Consolas", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                           (float)g_fontSize - 1, L"en-us", &fM);
    fM->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
}
static void ApplyChrome(HWND h) {
    auto cr = [](UINT32 c) { return (COLORREF)RGB((c >> 16) & 255, (c >> 8) & 255, c & 255); };
    BOOL dark = TRUE; COLORREF cap = cr(g_th->app), txt = cr(g_th->text);
    DwmSetWindowAttribute(h, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof dark);
    DwmSetWindowAttribute(h, DWMWA_CAPTION_COLOR, &cap, sizeof cap);
    DwmSetWindowAttribute(h, 36 /*DWMWA_TEXT_COLOR*/, &txt, sizeof txt);
}
static void PreviewWheel(short delta) {
    if (g_pvD.kind == 3) {
        g_pvZoom = std::clamp(g_pvZoom * powf(1.1f, delta / (float)WHEEL_DELTA), 0.3f, 6.f);
        g_meshDirty = true;
    } else if (g_pvD.pages > 1) {
        int page = std::clamp(g_pvPage - (delta > 0 ? 1 : -1), 0, g_pvD.pages - 1);
        if (page != g_pvPage) { g_pvPage = page; g_pvForce = true; SyncPreview(); }
    }
}
static void BeginMeshDrag(HWND h, LPARAM point, bool reset) {
    if (reset) { g_pvYaw = 0.6f; g_pvPitch = 0.35f; g_pvZoom = 1.f; }
    else {
        g_dragMesh = true; SetCapture(h);
        g_mx = GET_X_LPARAM(point); g_my = GET_Y_LPARAM(point);
    }
    g_meshDirty = true;
    InvalidateRect(h, nullptr, FALSE);
}
static void MoveMesh(HWND h, LPARAM point) {
    int mx = GET_X_LPARAM(point), my = GET_Y_LPARAM(point);
    g_pvYaw += (mx - g_mx) * 0.01f;
    g_pvPitch = std::clamp(g_pvPitch + (my - g_my) * 0.01f, -1.55f, 1.55f);
    g_mx = mx; g_my = my; g_meshDirty = true;
    InvalidateRect(h, nullptr, FALSE);
}

static ID2D1HwndRenderTarget* g_floatRT = nullptr;
static ID2D1SolidColorBrush* g_floatBrush = nullptr;
static void ReleaseFloatTarget() {
    DropPvBitmap();
    if (g_floatBrush) { g_floatBrush->Release(); g_floatBrush = nullptr; }
    if (g_floatRT) { g_floatRT->Release(); g_floatRT = nullptr; }
}
static LRESULT CALLBACK FloatPreviewProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_PAINT: {
            PAINTSTRUCT ps; BeginPaint(h, &ps);
            if (EnsureRT(h, g_floatRT, g_floatBrush)) {
                UINT dpi = GetDpiForWindow(h);
                g_floatRT->SetDpi((float)dpi, (float)dpi);
                auto size = g_floatRT->GetSize();
                g_floatRT->BeginDraw(); g_floatRT->Clear(D2D1::ColorF(C_SIDE));
                std::swap(g_rt, g_floatRT); std::swap(g_br, g_floatBrush);
                DrawPreview(g_act, 0, size.width, size.height, true);
                std::swap(g_rt, g_floatRT); std::swap(g_br, g_floatBrush);
                if (g_floatRT->EndDraw() == D2DERR_RECREATE_TARGET) {
                    ReleaseFloatTarget(); InvalidateRect(h, nullptr, FALSE);
                }
            }
            EndPaint(h, &ps); return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_SIZE:
            if (g_floatRT) g_floatRT->Resize(D2D1::SizeU(LOWORD(l), HIWORD(l)));
            InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_GETMINMAXINFO: {
            int dpi = GetDpiForWindow(h);
            ((MINMAXINFO*)l)->ptMinTrackSize = {MulDiv(280, dpi, 96), MulDiv(240, dpi, 96)};
            return 0;
        }
        case WM_DPICHANGED: {
            RECT r = *(RECT*)l;
            SetWindowPos(h, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE | SWP_NOZORDER);
            return 0;
        }
        case WM_EXITSIZEMOVE: {
            RECT r; GetWindowRect(h, &r);
            wchar_t value[96];
            swprintf_s(value, L"%ld %ld %ld %ld", r.left, r.top, r.right, r.bottom);
            WritePrivateProfileStringW(L"FXP", L"previewRect", value, IniPath().c_str());
            return 0;
        }
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
            if (g_pvD.kind == 3) BeginMeshDrag(h, l, m == WM_LBUTTONDBLCLK);
            return 0;
        case WM_MOUSEMOVE: if (g_dragMesh && GetCapture() == h) MoveMesh(h, l); return 0;
        case WM_LBUTTONUP: if (GetCapture() == h) ReleaseCapture(); return 0;
        case WM_CAPTURECHANGED:
            g_dragMesh = false; g_meshDirty = true; InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_MOUSEWHEEL: PreviewWheel(GET_WHEEL_DELTA_WPARAM(w)); InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_KEYDOWN:
            if (w == VK_SPACE || w == VK_ESCAPE) { SendMessageW(h, WM_CLOSE, 0, 0); return 0; }
            if (w == VK_HOME || w == VK_END || w == VK_UP || w == VK_DOWN || w == VK_LEFT || w == VK_RIGHT ||
                w == VK_PRIOR || w == VK_NEXT) { SendMessageW(g_hwnd, m, w, l); return 0; }
            break;
        case WM_CLOSE:
            ClosePreview(); InvalidateRect(g_hwnd, nullptr, FALSE); return 0;
        case WM_DESTROY:
            ReleaseFloatTarget(); g_pvFloat = nullptr; return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void UpdatePreviewWindow() {
    if (!g_pv || g_pvDock != 2) {
        if (g_pvFloat) DestroyWindow(g_pvFloat);
        return;
    }
    if (g_pvFloat) return;
    RECT r{};
    wstring saved = IniStr(L"previewRect");
    bool restore = swscanf_s(saved.c_str(), L"%ld %ld %ld %ld", &r.left, &r.top, &r.right, &r.bottom) == 4 &&
                   r.right > r.left && r.bottom > r.top;
    if (!restore) GetWindowRect(g_hwnd, &r);
    MONITORINFO mi{sizeof mi};
    if (!GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi)) return;
    RECT work = mi.rcWork;
    int dpi = GetDpiForWindow(g_hwnd);
    LONG width = std::min(work.right - work.left, restore ? r.right - r.left : (LONG)MulDiv(680, dpi, 96));
    LONG height = std::min(work.bottom - work.top, restore ? r.bottom - r.top : (LONG)MulDiv(560, dpi, 96));
    LONG x = restore ? r.left : r.left + (r.right - r.left - width) / 2;
    LONG y = restore ? r.top : r.top + (r.bottom - r.top - height) / 2;
    DropPvBitmap();  // each preview bitmap belongs to the window that drew it
    g_pvFloat = CreateWindowExW(WS_EX_TOOLWINDOW, L"FXPPreview", L"FXP Preview",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME,
        std::clamp(x, work.left, work.right - width), std::clamp(y, work.top, work.bottom - height),
        width, height, g_hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (g_pvFloat) { ApplyChrome(g_pvFloat); ShowWindow(g_pvFloat, SW_SHOWNOACTIVATE); }
}
static void Repaint() {
    InvalidateRect(g_hwnd, nullptr, FALSE);
    if (g_pvFloat) { ApplyChrome(g_pvFloat); InvalidateRect(g_pvFloat, nullptr, FALSE); }
    if (g_prefs) InvalidateRect(g_prefs, nullptr, FALSE);
}

// ---- preferences window ----
static const float PW = 860, PH = 870;
static const float FONT_SLIDER_X = 200.f, FONT_SLIDER_W = 244.f, FONT_SLIDER_R = 7.f;
static bool g_prefsSaveFailed = false;
static bool g_dragFont = false;
static bool SetFontFromSliderX(float x) {
    float span = FONT_SLIDER_W - 2.f * FONT_SLIDER_R;
    float u = std::clamp((x - (FONT_SLIDER_X + FONT_SLIDER_R)) / span, 0.f, 1.f);
    int sz = std::clamp(FONT_MIN + (int)lroundf(u * (FONT_MAX - FONT_MIN)), FONT_MIN, FONT_MAX);
    if (sz == g_fontSize) return false;
    g_fontSize = sz;
    MakeFonts();
    ApplyDensity();
    return true;
}
static void LoadFontList() {
    if (!g_fonts.empty()) return;
    IDWriteFontCollection* fc = nullptr;
    g_dw->GetSystemFontCollection(&fc);
    if (!fc) return;
    for (UINT32 i = 0; i < fc->GetFontFamilyCount(); i++) {
        IDWriteFontFamily* ff = nullptr; IDWriteLocalizedStrings* ns = nullptr;
        if (FAILED(fc->GetFontFamily(i, &ff)) || FAILED(ff->GetFamilyNames(&ns))) { if (ff) ff->Release(); continue; }
        UINT32 idx = 0, len = 0; BOOL ex = FALSE;
        ns->FindLocaleName(L"en-us", &idx, &ex);
        if (!ex) idx = 0;
        ns->GetStringLength(idx, &len);
        wstring s(len, L'\0');
        ns->GetString(idx, s.data(), len + 1);
        g_fonts.push_back(s);
        ns->Release(); ff->Release();
    }
    fc->Release();
    std::sort(g_fonts.begin(), g_fonts.end(), [](const wstring& a, const wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
}
static void PickCustomColor(int i) {
    static COLORREF custom[16];
    UINT32 c = g_cc[i];
    CHOOSECOLORW cc{sizeof cc};
    cc.hwndOwner = g_prefs; cc.lpCustColors = custom; cc.Flags = CC_RGBINIT | CC_FULLOPEN;
    cc.rgbResult = RGB((c >> 16) & 255, (c >> 8) & 255, c & 255);
    if (!ChooseColorW(&cc)) return;
    g_cc[i] = (GetRValue(cc.rgbResult) << 16) | (GetGValue(cc.rgbResult) << 8) | GetBValue(cc.rgbResult);
    BuildCustom();
    g_themeIdx = NTHEMES; g_th = &g_custom;
    ApplyChrome(g_hwnd); ApplyChrome(g_prefs);
}
static void DrawToggle(float x, float y, bool on) {
    Fill(R(x, y, 44, 24), on ? C_ACTIVE : C_LINE, 12.f);
    Brush(C_TEXT);
    g_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x + (on ? 32.f : 12.f), y + 12), 8, 8), g_br);
}
static void DrawSeg(float x, float y, float w, const wchar_t* label, bool on, int kind, int a) {
    RF r = R(x, y, w, 28);
    Fill(r, on ? C_SELFILL : C_APP, 6.f);
    Stroke(R(x + 0.5f, y + 0.5f, w - 1, 27), on ? C_SELLINE : C_LINE, 6.f, 1.f);
    Txt(label, r, on ? C_TEXT : C_DIM, fL);
    g_hits.push_back({r, kind, a, 0, L""});
}
// Folder handler: Windows opens folders and drives with FXP when these per-user keys point at this exe (same keys as tools\*.reg).
static const wchar_t* HANDLER_KEYS[] = {L"Software\\Classes\\Directory\\shell\\open", L"Software\\Classes\\Drive\\shell\\open"};
static wstring HandlerCmd() {
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    return L"\"" + wstring(exe) + L"\" \"%1\"";
}
static bool HandlerOn() {
    wchar_t buf[1024]; DWORD n = sizeof buf;
    if (RegGetValueW(HKEY_CURRENT_USER, (wstring(HANDLER_KEYS[0]) + L"\\command").c_str(), nullptr, RRF_RT_REG_SZ, nullptr, buf, &n) != ERROR_SUCCESS) return false;
    return _wcsicmp(buf, HandlerCmd().c_str()) == 0;
}
static void SetHandler(bool on) {
    for (const wchar_t* k : HANDLER_KEYS) {
        if (!on) { RegDeleteTreeW(HKEY_CURRENT_USER, k); continue; }
        wstring c = HandlerCmd(), ck = wstring(k) + L"\\command";
        RegSetKeyValueW(HKEY_CURRENT_USER, ck.c_str(), nullptr, REG_SZ, c.c_str(), (DWORD)((c.size() + 1) * sizeof(wchar_t)));
        RegSetKeyValueW(HKEY_CURRENT_USER, ck.c_str(), L"DelegateExecute", REG_SZ, L"", sizeof(wchar_t));
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}
static void DrawPrefs() {
    Txt(L"Theme", R(24, 14, 200, 24), C_DIM, fB);
    for (int i = 0; i <= NTHEMES; i++) {
        const Theme& t = *ThemeAt(i);
        float x = 24 + (i % 3) * 164, y = 44 + (i / 3) * 92;
        bool on = i == g_themeIdx;
        Fill(R(x, y, 152, 80), t.panel, 8.f);
        Stroke(R(x + 0.5f, y + 0.5f, 151, 79), on ? t.selline : t.line, 8.f, on ? 2.f : 1.f);
        UINT32 sw[] = {t.app, t.side, t.active, t.folder, t.selfill};
        for (int k = 0; k < 5; k++) Fill(R(x + 12 + k * 26, y + 12, 20, 20), sw[k], 5.f);
        Txt(t.name, R(x + 12, y + 42, 130, 28), t.text, fL);
        AddHit(R(x, y, 152, 80), P_THEME, i);
    }
    const float o = 92 + 48;  // third row of theme cards + the font row
    Txt(L"Font", R(24, 330, 160, 28), C_TEXT, fL);
    RF fbx = R(200, 330, 304, 28);
    Fill(fbx, C_APP, 6.f);
    Stroke(R(200.5f, 330.5f, 303, 27), g_fontOpen ? C_SELLINE : C_LINE, 6.f, 1.f);
    Txt(g_fontName, R(212, 330, 260, 28), C_TEXT, fL);
    Txt(L"⌵", R(476, 330, 24, 28), C_DIM, fL);
    AddHit(fbx, P_FONTBOX);
    float fy = 238 + o;
    Txt(L"Text size", R(24, fy, 160, 28), C_TEXT, fL);
    float ft = (float)(g_fontSize - FONT_MIN) / (float)(FONT_MAX - FONT_MIN);
    float thumbX = FONT_SLIDER_X + FONT_SLIDER_R + ft * (FONT_SLIDER_W - 2.f * FONT_SLIDER_R);
    Fill(R(FONT_SLIDER_X, fy + 11.f, FONT_SLIDER_W, 6.f), C_APP, 3.f);
    Stroke(R(FONT_SLIDER_X + 0.5f, fy + 11.5f, FONT_SLIDER_W - 1.f, 5.f), C_LINE, 3.f, 1.f);
    Fill(R(FONT_SLIDER_X, fy + 11.f, std::max(6.f, thumbX - FONT_SLIDER_X), 6.f), C_ACTIVE, 3.f);
    D2D1_ELLIPSE knob = D2D1::Ellipse(D2D1::Point2F(thumbX, fy + 14.f), FONT_SLIDER_R, FONT_SLIDER_R);
    Brush(g_dragFont ? C_SELLINE : C_TEXT);
    g_rt->FillEllipse(knob, g_br);
    Brush(C_SELLINE);
    g_rt->DrawEllipse(knob, g_br, 1.5f);
    Txt(std::to_wstring(g_fontSize) + L" px", R(FONT_SLIDER_X + FONT_SLIDER_W + 12.f, fy, 56.f, 28.f), C_TEXT, fL);
    AddHit(R(FONT_SLIDER_X - 4.f, fy, FONT_SLIDER_W + 8.f, 28.f), P_FONT);
    const wchar_t* dn[] = {L"Compact", L"Normal", L"Comfortable"};
    for (int p = 0; p < 2; p++) {
        Txt(p ? L"Row density, right" : L"Row density, left", R(24, 286 + o + p * 48, 170, 28), C_TEXT, fL);
        for (int i = 0; i < 3; i++) DrawSeg(200 + i * 110, 286 + o + p * 48, 104, dn[i], g_density[p] == i, P_DENS, p * 3 + i);
    }
    const float o2 = o + 48;  // rows below the second density row
    Txt(L"Show hidden files", R(24, 334 + o2, 160, 28), C_TEXT, fL);
    DrawToggle(200, 336 + o2, g_showHidden);
    AddHit(R(200, 334 + o2, 44, 28), P_HIDDEN);
    Txt(L"Count network/cloud", R(24, 382 + o2, 170, 28), C_TEXT, fL);
    DrawToggle(200, 384 + o2, g_countSlow);
    AddHit(R(200, 382 + o2, 44, 28), P_COUNTSLOW);
    Txt(L"Preview (Space)", R(24, 430 + o2, 170, 28), C_TEXT, fL);
    DrawSeg(200, 430 + o2, 96, L"Beside list", g_pvDock == 1, P_PVDOCK, 1);
    DrawSeg(304, 430 + o2, 96, L"Over list", g_pvDock == 0, P_PVDOCK, 0);
    DrawSeg(408, 430 + o2, 96, L"Floating", g_pvDock == 2, P_PVDOCK, 2);
    Txt(L"Type menu order", R(24, 478 + o2, 170, 28), C_TEXT, fL);
    DrawSeg(200, 478 + o2, 150, L"Most files", g_typeSort == 0, P_TYPESORT, 0);
    DrawSeg(360, 478 + o2, 144, L"A to Z", g_typeSort == 1, P_TYPESORT, 1);
    Txt(L"Start with", R(24, 526 + o2, 170, 28), C_TEXT, fL);
    DrawSeg(200, 526 + o2, 150, L"Last folders", g_startMode == 0, P_STARTMODE, 0);
    DrawSeg(360, 526 + o2, 144, L"Chosen folders", g_startMode == 1, P_STARTMODE, 1);
    if (g_startMode == 1) {
        DrawSeg(200, 574 + o2, 304, L"Set to current folders", false, P_STARTSET, 0);
        for (int i = 0; i < 2; i++) {
            wstring s = g_startSet[i];
            size_t n = std::count(s.begin(), s.end(), L'|'), b = s.find(L'|');
            if (b != wstring::npos) s = s.substr(0, b) + L"  +" + std::to_wstring(n);
            Txt(s, R(200, 612 + o2 + i * 24, 304, 24), C_DIM, fL);
        }
    }

    // custom theme creator: five clearly named colors, a live preview underneath
    const float cx = 560;
    Fill(R(cx - 20, 14, 1, PH - 28), C_LINE);
    Txt(L"Create your own theme", R(cx, 14, 276, 24), C_DIM, fB);
    const wchar_t* cn[5] = {L"Window background", L"Sidebar and panels", L"Accent (selection, tabs)", L"Text", L"Borders and dividers"};
    for (int i = 0; i < 5; i++) {
        float y = 44 + i * 58;
        Txt(cn[i], R(cx, y, 276, 22), C_TEXT, fL);
        Fill(R(cx, y + 26, 44, 24), g_cc[i], 5.f);
        Stroke(R(cx + 0.5f, y + 26.5f, 43, 23), C_DIM, 5.f, 1.f);
        wchar_t hx[16]; swprintf(hx, 16, L"#%06X", g_cc[i]);
        Txt(hx, R(cx + 56, y + 26, 100, 24), C_DIM, fL);
        AddHit(R(cx, y, 276, 52), P_CCOLOR, i);
    }
    const Theme& ct = g_custom;
    float py = 346;
    Fill(R(cx, py, 276, 150), ct.app, 8.f);
    Stroke(R(cx + 0.5f, py + 0.5f, 275, 149), ct.line, 8.f, 1.f);
    Fill(R(cx + 1, py + 1, 76, 148), ct.side, 7.f);
    Txt(L"Quick", R(cx + 10, py + 10, 60, 22), ct.dim, fL);
    Fill(R(cx + 84, py + 10, 182, 130), ct.panel, 6.f);
    Txt(L"Documents", R(cx + 94, py + 14, 160, 26), ct.text, fL);
    Fill(R(cx + 88, py + 44, 174, 26), ct.selfill, 4.f);
    Stroke(R(cx + 88.5f, py + 44.5f, 173, 25), ct.selline, 4.f, 1.f);
    Txt(L"Pictures", R(cx + 94, py + 44, 160, 26), ct.text, fL);
    Txt(L"notes.txt", R(cx + 94, py + 74, 160, 26), ct.dim, fL);
    Fill(R(cx + 88, py + 108, 174, 3), ct.active, 1.5f);

    // which program opens folders that other apps and the desktop ask for
    bool hOn = HandlerOn();
    Txt(L"Open folders with", R(cx, 520, 276, 24), C_DIM, fB);
    DrawSeg(cx, 550, 132, L"Explorer", !hOn, P_HANDLER, 0);
    DrawSeg(cx + 144, 550, 132, L"FXP", hOn, P_HANDLER, 1);
    DrawSeg(cx + 120, 604, 156, L"Save preferences", true, P_SAVE, 0);
    if (g_prefsSaveFailed) Txt(L"Changes could not be saved.", R(cx, 644, 276, 28), C_TEXT, fL);

    // font list drawn last so it sits over the rows below it
    if (g_fontOpen) {
        const int vis = 8;
        int mx = std::max(0, (int)g_fonts.size() - vis);
        g_fontScroll = std::clamp(g_fontScroll, 0, mx);
        RF lb = R(200, 360, 304, vis * 28 + 8);
        Fill(lb, C_PANEL, 8.f);
        Stroke(R(200.5f, 360.5f, 303, vis * 28 + 7), C_SELLINE, 8.f, 1.f);
        AddHit(lb, P_FONTBG);
        for (int k = 0; k < vis && g_fontScroll + k < (int)g_fonts.size(); k++) {
            const wstring& fn = g_fonts[g_fontScroll + k];
            RF rr = R(204, 364 + k * 28, 296, 28);
            if (fn == g_fontName) Fill(rr, C_SELFILL, 4.f);
            IDWriteTextFormat* pf = MkFmt(14.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, fn.c_str());
            Txt(fn, R(212, rr.top, 280, 28), C_TEXT, pf);
            pf->Release();
            AddHit(rr, P_FONTPICK, g_fontScroll + k);
        }
        if ((int)g_fonts.size() > vis) {  // scroll thumb
            float th = (vis * 28.f) * vis / g_fonts.size();
            Fill(R(496, 364 + (vis * 28.f - th) * g_fontScroll / mx, 3, th), C_DIM, 1.5f);
        }
    }
}
static void PrefsPaint() {
    if (!EnsureRT(g_prefs, g_prt, g_pbr)) return;
    UINT dpi = GetDpiForWindow(g_prefs);
    g_prt->SetDpi((float)dpi, (float)dpi);
    std::swap(g_rt, g_prt); std::swap(g_br, g_pbr); std::swap(g_hits, g_phits);
    g_rt->BeginDraw();
    g_rt->Clear(D2D1::ColorF(C_PANEL));
    g_hits.clear();
    g_rt->SetTransform(D2D1::Matrix3x2F::Translation(-(float)GetScrollPos(g_prefs, SB_HORZ), -(float)GetScrollPos(g_prefs, SB_VERT)));
    DrawPrefs();
    g_rt->SetTransform(D2D1::Matrix3x2F::Identity());
    if (g_rt->EndDraw() == D2DERR_RECREATE_TARGET) { g_br->Release(); g_rt->Release(); g_br = nullptr; g_rt = nullptr; }
    std::swap(g_rt, g_prt); std::swap(g_br, g_pbr); std::swap(g_hits, g_phits);
}
static void SaveAndClosePrefs() {
    g_prefsSaveFailed = !SaveSettings();
    if (!g_prefsSaveFailed) DestroyWindow(g_prefs);
    else MessageBoxW(g_prefs, (L"FXP could not save your preferences to\n" + IniPath() +
                     L"\n\nCheck that the file is writable and try again.").c_str(), L"Preferences", MB_OK | MB_ICONERROR);
}
static void SetShowHidden(bool show) {
    g_showHidden = show;
    g_cache.clear();
    for (auto& panel : P) for (auto& tab : panel.tabs)
        if (!tab.collection && tab.sq.empty()) Reload(tab);
    for (int side = 0; side < 2; ++side)
        if (!P[side].tabs.empty() && !T(side).sq.empty()) StartSearch(side, T(side).sq);
}
static void PrefsClick(float x, float y) {
    Hit hit{};
    bool found = false;
    for (int i = (int)g_phits.size() - 1; i >= 0 && !found; i--) {
        const Hit& c = g_phits[i];
        if (x >= c.r.left && x < c.r.right && y >= c.r.top && y < c.r.bottom) { hit = c; found = true; }
    }
    if (!found) { if (g_fontOpen) { g_fontOpen = false; Repaint(); } return; }
    if (g_fontOpen && hit.kind != P_FONTPICK && hit.kind != P_FONTBG && hit.kind != P_FONTBOX) g_fontOpen = false;
    switch (hit.kind) {
        case P_SAVE: SaveAndClosePrefs(); return;
        case P_FONTBOX:
            g_fontOpen = !g_fontOpen;
            if (g_fontOpen) {
                LoadFontList();
                auto f = std::find(g_fonts.begin(), g_fonts.end(), g_fontName);
                g_fontScroll = f == g_fonts.end() ? 0 : std::max(0, (int)(f - g_fonts.begin()) - 3);
            }
            Repaint(); return;
        case P_FONTBG: return;
        case P_FONTPICK: g_fontName = g_fonts[hit.a]; g_fontOpen = false; MakeFonts(); break;
        case P_CCOLOR: PickCustomColor(hit.a); break;
        case P_THEME: g_themeIdx = hit.a; g_th = ThemeAt(g_themeIdx); ApplyChrome(g_hwnd); ApplyChrome(g_prefs); break;
        case P_FONT: g_dragFont = true; SetCapture(g_prefs); SetFontFromSliderX(x); break;
        case P_DENS: g_density[hit.a / 3] = hit.a % 3; ApplyDensity(); break;
        case P_PVDOCK: g_pvDock = hit.a; UpdatePreviewWindow(); break;
        case P_TYPESORT: g_typeSort = hit.a; break;
        case P_STARTMODE: g_startMode = hit.a; break;
        case P_HANDLER: SetHandler(hit.a == 1); break;
        case P_STARTSET: g_startSet[0] = TabList(0); g_startSet[1] = TabList(1); break;
        case P_HIDDEN: SetShowHidden(!g_showHidden); break;
        case P_COUNTSLOW: g_countSlow = !g_countSlow; Reload(T(0)); Reload(T(1)); break;
    }
    g_prefsSaveFailed = !SaveSettings();
    Repaint();
}
static LRESULT CALLBACK PrefsProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h, &ps); PrefsPaint(); EndPaint(h, &ps); return 0; }
        case WM_ERASEBKGND: return 1;
        case WM_SIZE: {
            RECT r{}; GetClientRect(h, &r);
            UINT dpi = GetDpiForWindow(h);
            for (int axis : {SB_HORZ, SB_VERT}) {
                SCROLLINFO si{sizeof(si), SIF_RANGE | SIF_PAGE};
                si.nMax = (int)(axis == SB_HORZ ? PW : PH) - 1;
                si.nPage = (UINT)MulDiv(axis == SB_HORZ ? r.right : r.bottom, 96, dpi);
                SetScrollInfo(h, axis, &si, TRUE);
                GetClientRect(h, &r);
            }
            if (g_prt) g_prt->Resize(D2D1::SizeU(r.right, r.bottom));
            InvalidateRect(h, nullptr, FALSE); return 0;
        }
        case WM_VSCROLL: case WM_HSCROLL: {
            int axis = m == WM_VSCROLL ? SB_VERT : SB_HORZ;
            SCROLLINFO si{sizeof(si), SIF_ALL}; GetScrollInfo(h, axis, &si);
            switch (LOWORD(w)) {
                case SB_LINEUP: si.nPos -= 28; break;
                case SB_LINEDOWN: si.nPos += 28; break;
                case SB_PAGEUP: si.nPos -= (int)si.nPage; break;
                case SB_PAGEDOWN: si.nPos += (int)si.nPage; break;
                case SB_TOP: si.nPos = 0; break;
                case SB_BOTTOM: si.nPos = si.nMax; break;
                case SB_THUMBPOSITION: case SB_THUMBTRACK: si.nPos = si.nTrackPos; break;
                default: return 0;
            }
            si.fMask = SIF_POS; SetScrollInfo(h, axis, &si, TRUE);
            InvalidateRect(h, nullptr, FALSE); return 0;
        }
        case WM_LBUTTONDOWN: {
            float s = 96.f / GetDpiForWindow(h);
            PrefsClick(GET_X_LPARAM(l) * s + GetScrollPos(h, SB_HORZ), GET_Y_LPARAM(l) * s + GetScrollPos(h, SB_VERT));
            return 0;
        }
        case WM_MOUSEMOVE:
            if (g_dragFont && GetCapture() == h) {
                float s = 96.f / GetDpiForWindow(h);
                if (SetFontFromSliderX(GET_X_LPARAM(l) * s + GetScrollPos(h, SB_HORZ))) Repaint();
            }
            return 0;
        case WM_LBUTTONUP:
            if (g_dragFont) {
                g_dragFont = false;
                if (GetCapture() == h) ReleaseCapture();
                g_prefsSaveFailed = !SaveSettings();
                Repaint();
            }
            return 0;
        case WM_CAPTURECHANGED:
            if (g_dragFont) {
                g_dragFont = false;
                g_prefsSaveFailed = !SaveSettings();
                Repaint();
            }
            return 0;
        case WM_MOUSEWHEEL:
            if (g_fontOpen) { g_fontScroll -= GET_WHEEL_DELTA_WPARAM(w) / 120 * 2; Repaint(); }
            else {
                int axis = GET_KEYSTATE_WPARAM(w) & MK_SHIFT ? SB_HORZ : SB_VERT;
                SetScrollPos(h, axis, GetScrollPos(h, axis) - MulDiv(GET_WHEEL_DELTA_WPARAM(w), 56, WHEEL_DELTA), TRUE);
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        case WM_KEYDOWN:
            if (w == VK_HOME || w == VK_END || w == VK_PRIOR || w == VK_NEXT) {
                SendMessageW(h, WM_VSCROLL, w == VK_HOME ? SB_TOP : w == VK_END ? SB_BOTTOM : w == VK_PRIOR ? SB_PAGEUP : SB_PAGEDOWN, 0); return 0;
            }
            if (w == VK_RETURN || (w == 'S' && (GetKeyState(VK_CONTROL) < 0))) { SaveAndClosePrefs(); return 0; }
            if (w == VK_ESCAPE) { if (g_fontOpen) { g_fontOpen = false; Repaint(); } else DestroyWindow(h); return 0; }
            break;
        case WM_DESTROY:
            g_fontOpen = false;
            g_dragFont = false;
            if (g_pbr) { g_pbr->Release(); g_pbr = nullptr; }
            if (g_prt) { g_prt->Release(); g_prt = nullptr; }
            g_prefs = nullptr;
            return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static void OpenPrefs() {
    if (g_prefs) { SetForegroundWindow(g_prefs); return; }
    UINT dpi = GetDpiForWindow(g_hwnd);
    RECT rc{0, 0, (LONG)(PW * dpi / 96), (LONG)(PH * dpi / 96)};
    DWORD st = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectExForDpi(&rc, st, FALSE, 0, dpi);
    RECT pr; GetWindowRect(g_hwnd, &pr);
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTONEAREST), &monitor);
    const RECT area = monitor.rcWork;
    LONG w = std::min(rc.right - rc.left, area.right - area.left), h = std::min(rc.bottom - rc.top, area.bottom - area.top);
    LONG x = std::clamp(pr.left + (pr.right - pr.left - w) / 2, area.left, area.right - w);
    LONG y = std::clamp(pr.top + (pr.bottom - pr.top - h) / 2, area.top, area.bottom - h);
    g_prefs = CreateWindowExW(0, L"FXPPrefs", L"Preferences", st, x, y, w, h, g_hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    ApplyChrome(g_prefs);
    ShowWindow(g_prefs, SW_SHOW);
}

// ---- input ----
static const Hit* HitAt(float x, float y) {
    for (int i = (int)g_hits.size() - 1; i >= 0; i--)
        if (x >= g_hits[i].r.left && x < g_hits[i].r.right && y >= g_hits[i].r.top && y < g_hits[i].r.bottom) return &g_hits[i];
    return nullptr;
}
static void ClearFilters(int pi) {
    Tab& t = T(pi);
    t.filter.clear(); t.types.clear(); t.invertTypes = false; P[pi].mode = 0;
    Resort(t, L"");
}
struct FilterChoice {
    wstring key;
    int count;
    bool extension;
};
struct FilterDialog {
    vector<FilterChoice> choices;
    std::set<wstring> selected;
    bool invert;
};
enum { TYPE_LIST = 101, TYPE_ALL, TYPE_INVERT, TYPE_CLEAR };

static void ReadFilterChecks(HWND list, FilterDialog& state) {
    for (int i = 0; i < ListView_GetItemCount(list); ++i) {
        LVITEMW row{};
        row.mask = LVIF_PARAM; row.iItem = i;
        if (!ListView_GetItem(list, &row)) continue;
        const wstring& key = state.choices[row.lParam].key;
        if (ListView_GetCheckState(list, i)) state.selected.insert(key);
        else state.selected.erase(key);
    }
}

static void FillFilterList(HWND dialog, const FilterDialog& state) {
    HWND list = GetDlgItem(dialog, TYPE_LIST);
    const bool all = IsDlgButtonChecked(dialog, TYPE_ALL) == BST_CHECKED;
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(list);
    for (size_t i = 0; i < state.choices.size(); ++i) {
        const auto& choice = state.choices[i];
        const bool selected = state.selected.count(choice.key) != 0;
        if (choice.extension && choice.count < 10 && !all && !selected) continue;
        wstring label = choice.key.empty() ? L"(No extension)" : choice.key;
        label += L"  (" + std::to_wstring(choice.count) + L")";
        LVITEMW row{};
        row.mask = LVIF_TEXT | LVIF_PARAM;
        row.iItem = ListView_GetItemCount(list); row.pszText = label.data(); row.lParam = i;
        const int index = ListView_InsertItem(list, &row);
        if (index >= 0) ListView_SetCheckState(list, index, selected);
    }
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, nullptr, TRUE);
}

static INT_PTR CALLBACK FilterDialogProc(HWND dialog, UINT msg, WPARAM w, LPARAM l) {
    auto* state = reinterpret_cast<FilterDialog*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (msg == WM_INITDIALOG) {
        state = reinterpret_cast<FilterDialog*>(l);
        SetWindowLongPtrW(dialog, DWLP_USER, l);
        SetWindowTextW(dialog, L"Filter by type");
        auto control = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int id, RECT bounds) {
            MapDialogRect(dialog, &bounds);
            HWND child = CreateWindowExW(0, cls, text, WS_VISIBLE | WS_CHILD | WS_TABSTOP | style,
                bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
                dialog, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
            SendMessageW(child, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), FALSE);
            return child;
        };
        control(L"Button", L"Show all extensions", BS_AUTOCHECKBOX, TYPE_ALL, {7, 6, 162, 20});
        HWND list = control(WC_LISTVIEWW, L"File types", WS_BORDER | LVS_REPORT | LVS_NOCOLUMNHEADER | LVS_SINGLESEL,
            TYPE_LIST, {7, 24, 199, 179});
        ListView_SetExtendedListViewStyle(list, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
        RECT rect{}; GetClientRect(list, &rect);
        LVCOLUMNW col{}; col.mask = LVCF_WIDTH; col.cx = rect.right - GetSystemMetrics(SM_CXVSCROLL) - 2;
        ListView_InsertColumn(list, 0, &col);
        control(L"Button", L"Invert filter", BS_AUTOCHECKBOX, TYPE_INVERT, {7, 183, 130, 198});
        CheckDlgButton(dialog, TYPE_INVERT, state->invert ? BST_CHECKED : BST_UNCHECKED);
        control(L"Button", L"Clear all filters", BS_PUSHBUTTON, TYPE_CLEAR, {7, 204, 79, 220});
        control(L"Button", L"Apply", BS_DEFPUSHBUTTON, IDOK, {92, 204, 141, 220});
        control(L"Button", L"Cancel", BS_PUSHBUTTON, IDCANCEL, {148, 204, 199, 220});
        FillFilterList(dialog, *state);
        SetFocus(list);
        return FALSE;
    }
    if (msg == WM_COMMAND && state) {
        int command = LOWORD(w);
        if (command == TYPE_ALL || command == IDOK) {
            ReadFilterChecks(GetDlgItem(dialog, TYPE_LIST), *state);
            if (command == TYPE_ALL) FillFilterList(dialog, *state);
            else {
                state->invert = !state->selected.empty() && IsDlgButtonChecked(dialog, TYPE_INVERT) == BST_CHECKED;
                EndDialog(dialog, IDOK);
            }
            return TRUE;
        }
        if (command == TYPE_CLEAR || command == IDCANCEL) { EndDialog(dialog, command); return TRUE; }
    }
    if (msg == WM_CLOSE) { EndDialog(dialog, IDCANCEL); return TRUE; }
    return FALSE;
}

static void TypeFilterMenu(int pi) {
    Tab& tab = T(pi);
    FilterDialog state{{}, tab.types, tab.invertTypes};
    std::map<wstring, int> groups, extensions;
    for (const auto& entry : tab.e) {
        wstring ext = FilterExtension(entry);
        ++groups[FilterCategory(entry, ext)];
        if (!entry.dir) ++extensions[ext];
    }
    for (const auto& key : state.selected) {
        auto& counts = key.empty() || key.front() == L'.' ? extensions : groups;
        counts.try_emplace(key, 0);
    }
    for (const auto& [key, count] : groups) state.choices.push_back({key, count, false});
    for (const auto& [key, count] : extensions) state.choices.push_back({key, count, true});
    std::sort(state.choices.begin(), state.choices.end(), [](const FilterChoice& a, const FilterChoice& b) {
        if (a.extension != b.extension) return !a.extension;
        if (g_typeSort == 0 && a.count != b.count) return a.count > b.count;
        return a.key < b.key;
    });
    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_LISTVIEW_CLASSES};
    if (!InitCommonControlsEx(&controls)) return;
    struct { DLGTEMPLATE dialog; WORD menu, windowClass, title; } spec{};
    spec.dialog.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER;
    spec.dialog.cx = 206; spec.dialog.cy = 227;
    INT_PTR result = DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &spec.dialog, g_hwnd, FilterDialogProc, (LPARAM)&state);
    if (result == TYPE_CLEAR) ClearFilters(pi);
    if (result == IDOK) {
        tab.types = std::move(state.selected);
        tab.invertTypes = state.invert;
        Resort(tab, L"");
    }
}
// Every column Windows can show (the list behind Explorer's "More..."), minus the ones FXP already has built in.
struct PropChoice { wstring canon, label; };
struct ColDialog { vector<PropChoice> all; std::set<wstring> on; bool filling = false; };
enum { COL_FILTER = 201, COL_LIST };
static vector<PropChoice> ViewableProps() {
    static const std::set<wstring> builtIn = {L"System.ItemNameDisplay", L"System.ItemTypeText", L"System.DateModified", L"System.DateCreated",
        L"System.DateAccessed", L"System.FileAttributes", L"System.Size"};
    vector<PropChoice> v;
    IPropertyDescriptionList* list = nullptr;
    if (FAILED(PSEnumeratePropertyDescriptions(PDEF_VIEWABLE, IID_PPV_ARGS(&list)))) return v;
    UINT n = 0; list->GetCount(&n);
    for (UINT i = 0; i < n; i++) {
        IPropertyDescription* d = nullptr;
        if (FAILED(list->GetAt(i, IID_PPV_ARGS(&d)))) continue;
        PWSTR canon = nullptr, label = nullptr;
        if (SUCCEEDED(d->GetCanonicalName(&canon)) && SUCCEEDED(d->GetDisplayName(&label)) && label && *label && !builtIn.count(canon))
            v.push_back({canon, label});
        CoTaskMemFree(canon); CoTaskMemFree(label);
        d->Release();
    }
    list->Release();
    std::sort(v.begin(), v.end(), [](const PropChoice& a, const PropChoice& b) {
        int c = _wcsicmp(a.label.c_str(), b.label.c_str());
        return c ? c < 0 : a.canon < b.canon;
    });
    return v;
}
static void FillColList(HWND dialog, ColDialog& st) {
    HWND list = GetDlgItem(dialog, COL_LIST);
    wchar_t q[128]{}; GetDlgItemTextW(dialog, COL_FILTER, q, 128);
    st.filling = true;
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(list);
    for (size_t i = 0; i < st.all.size(); i++) {
        auto& c = st.all[i];
        if (*q && !StrStrIW(c.label.c_str(), q) && !StrStrIW(c.canon.c_str(), q)) continue;
        LVITEMW row{};
        row.mask = LVIF_TEXT | LVIF_PARAM; row.iItem = ListView_GetItemCount(list); row.pszText = c.label.data(); row.lParam = (LPARAM)i;
        int index = ListView_InsertItem(list, &row);
        if (index < 0) continue;
        ListView_SetItemText(list, index, 1, c.canon.data());
        ListView_SetCheckState(list, index, st.on.count(c.canon) != 0);
    }
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, nullptr, TRUE);
    st.filling = false;
}
static INT_PTR CALLBACK ColDialogProc(HWND dialog, UINT msg, WPARAM w, LPARAM l) {
    auto* st = reinterpret_cast<ColDialog*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (msg == WM_INITDIALOG) {
        st = reinterpret_cast<ColDialog*>(l);
        SetWindowLongPtrW(dialog, DWLP_USER, l);
        SetWindowTextW(dialog, L"Choose columns");
        auto control = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int id, RECT bounds) {
            MapDialogRect(dialog, &bounds);
            HWND child = CreateWindowExW(0, cls, text, WS_VISIBLE | WS_CHILD | WS_TABSTOP | style,
                bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
                dialog, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
            SendMessageW(child, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), FALSE);
            return child;
        };
        HWND edit = control(L"Edit", L"", WS_BORDER | ES_AUTOHSCROLL, COL_FILTER, {7, 6, 259, 19});
        SendMessageW(edit, EM_SETCUEBANNER, TRUE, (LPARAM)L"Search columns");
        HWND list = control(WC_LISTVIEWW, L"Columns", WS_BORDER | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS, COL_LIST, {7, 24, 259, 224});
        ListView_SetExtendedListViewStyle(list, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
        RECT rect{}; GetClientRect(list, &rect);
        int cw = rect.right - GetSystemMetrics(SM_CXVSCROLL) - 2;
        LVCOLUMNW col{}; col.mask = LVCF_WIDTH | LVCF_TEXT;
        col.cx = cw * 11 / 20; col.pszText = (LPWSTR)L"Column"; ListView_InsertColumn(list, 0, &col);
        col.cx = cw - col.cx; col.pszText = (LPWSTR)L"Windows name"; ListView_InsertColumn(list, 1, &col);
        control(L"Button", L"OK", BS_DEFPUSHBUTTON, IDOK, {156, 230, 205, 246});
        control(L"Button", L"Cancel", BS_PUSHBUTTON, IDCANCEL, {210, 230, 259, 246});
        FillColList(dialog, *st);
        SetFocus(edit);
        return FALSE;
    }
    if (msg == WM_NOTIFY && st && !st->filling) {
        auto* nm = reinterpret_cast<NMLISTVIEW*>(l);
        if (nm->hdr.idFrom == COL_LIST && nm->hdr.code == LVN_ITEMCHANGED && (nm->uChanged & LVIF_STATE) &&
            ((nm->uNewState ^ nm->uOldState) & LVIS_STATEIMAGEMASK) && nm->lParam >= 0 && nm->lParam < (LPARAM)st->all.size()) {
            const wstring& canon = st->all[nm->lParam].canon;
            if (ListView_GetCheckState(nm->hdr.hwndFrom, nm->iItem)) st->on.insert(canon); else st->on.erase(canon);
        }
    }
    if (msg == WM_COMMAND && st) {
        if (LOWORD(w) == COL_FILTER && HIWORD(w) == EN_CHANGE) { FillColList(dialog, *st); return TRUE; }
        if (LOWORD(w) == IDOK || LOWORD(w) == IDCANCEL) { EndDialog(dialog, LOWORD(w)); return TRUE; }
    }
    if (msg == WM_CLOSE) { EndDialog(dialog, IDCANCEL); return TRUE; }
    return FALSE;
}
// Property columns changed: tabs sorted by one keep it if it is still shown, then the new values are read.
static void PropColsChanged(const vector<wstring>& before) {
    for (auto& p : P)
        for (auto& t : p.tabs) {
            if (t.sortCol < 100) continue;
            int at = 0;
            if (t.sortCol - 100 < (int)before.size())
                for (size_t j = 0; j < g_xcols.size(); j++) if (g_xcols[j].canon == before[t.sortCol - 100]) at = 100 + (int)j;
            t.sortCol = at;
        }
    for (auto& p : P) for (auto& t : p.tabs) StartProps(t);
    SaveSettings();
}
// Right-click on the column bar: choose which columns show (Name always stays). Saved with the preferences.
static void ColumnsMenu(POINT pt) {
    static const wchar_t* const common[] = {L"System.Image.Dimensions", L"System.Media.Duration", L"System.Title", L"System.Author",
        L"System.Keywords", L"System.Rating", L"System.Comment", L"System.Photo.DateTaken", L"System.Music.Artist", L"System.Music.AlbumTitle",
        L"System.Video.FrameRate", L"System.Audio.EncodingBitrate", L"System.Company", L"System.FileVersion"};
    static vector<PropCol> commonCols;  // Windows labels, looked up once
    if (commonCols.empty()) for (auto* n : common) { PropCol c; if (MakeCol(n, c)) commonCols.push_back(std::move(c)); }
    auto shownAt = [](const wstring& canon) {
        for (size_t j = 0; j < g_xcols.size(); j++) if (g_xcols[j].canon == canon) return (int)j;
        return -1;
    };
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING | MF_CHECKED | MF_GRAYED, 99, L"Name");
    for (int k : g_colOrder) AppendMenuW(m, MF_STRING | (g_colMask >> k & 1 ? MF_CHECKED : 0), 100 + k, g_colName[k]);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    for (size_t i = 0; i < commonCols.size(); i++)
        AppendMenuW(m, MF_STRING | (shownAt(commonCols[i].canon) >= 0 ? MF_CHECKED : 0), 200 + i, commonCols[i].label.c_str());
    for (size_t j = 0; j < g_xcols.size(); j++) {  // other shown property columns, so they can be turned off here too
        bool isCommon = false;
        for (auto& c : commonCols) if (c.canon == g_xcols[j].canon) isCommon = true;
        if (!isCommon) AppendMenuW(m, MF_STRING | MF_CHECKED, 300 + j, g_xcols[j].label.c_str());
    }
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, 400, L"More…");
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_hwnd, nullptr);
    DestroyMenu(m);
    vector<wstring> before;
    for (auto& c : g_xcols) before.push_back(c.canon);
    if (cmd >= 100 && cmd < 100 + NCOL) { g_colMask ^= 1u << (cmd - 100); SaveSettings(); }
    else if (cmd >= 200 && cmd < 200 + (int)commonCols.size()) {
        const PropCol& c = commonCols[cmd - 200];
        int at = shownAt(c.canon);
        if (at >= 0) g_xcols.erase(g_xcols.begin() + at); else g_xcols.push_back(c);
        PropColsChanged(before);
    } else if (cmd >= 300 && cmd < 300 + (int)g_xcols.size()) {
        g_xcols.erase(g_xcols.begin() + (cmd - 300));
        PropColsChanged(before);
    } else if (cmd == 400) {
        INITCOMMONCONTROLSEX controls{sizeof controls, ICC_LISTVIEW_CLASSES};
        InitCommonControlsEx(&controls);
        ColDialog st;
        st.all = ViewableProps();
        for (auto& c : g_xcols) st.on.insert(c.canon);
        struct { DLGTEMPLATE dialog; WORD menu, windowClass, title; } spec{};
        spec.dialog.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER;
        spec.dialog.cx = 266; spec.dialog.cy = 253;
        if (DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &spec.dialog, g_hwnd, ColDialogProc, (LPARAM)&st) != IDOK) return;
        vector<PropCol> next;
        for (auto& c : g_xcols) if (st.on.count(c.canon)) next.push_back(c);  // shown ones keep their place and width
        for (auto& ch : st.all)
            if (st.on.count(ch.canon) && std::none_of(next.begin(), next.end(), [&](const PropCol& c) { return c.canon == ch.canon; })) {
                PropCol c;
                if (MakeCol(ch.canon, c)) next.push_back(std::move(c));
            }
        g_xcols = std::move(next);
        PropColsChanged(before);
    }
}
static int g_deferPi = 0, g_deferRow = -1;  // plain click on a row inside a multi-selection: collapse to it on release unless a drag began
static void FocusScrolledPanel(int pi) {
    g_act = pi;
    g_sideFocus = false;
    for (auto& panel : P) panel.mode = 0;
    SyncPreview();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}
enum { FB_BUG = 301, FB_FEATURE, FB_TITLE, FB_DESC, FB_CONTACT, FB_STATUS };
struct FeedbackDialogState {
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
    HFONT font = nullptr;
    bool sending = false;
};
static wstring GetDlgItemTextStr(HWND dialog, int id, int maxChars) {
    vector<wchar_t> buf(maxChars + 1, L'\0');
    GetDlgItemTextW(dialog, id, buf.data(), maxChars + 1);
    return buf.data();
}
static void SetFeedbackControlsEnabled(HWND dialog, bool enabled) {
    static constexpr int ids[] = {FB_BUG, FB_FEATURE, FB_TITLE, FB_DESC, FB_CONTACT, IDOK};
    for (int id : ids) {
        EnableWindow(GetDlgItem(dialog, id), enabled ? TRUE : FALSE);
    }
}
static INT_PTR CALLBACK FeedbackDialogProc(HWND dialog, UINT msg, WPARAM w, LPARAM l) {
    auto* st = reinterpret_cast<FeedbackDialogState*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (msg == WM_INITDIALOG) {
        st = reinterpret_cast<FeedbackDialogState*>(l);
        SetWindowLongPtrW(dialog, DWLP_USER, l);
        SetWindowTextW(dialog, L"Report a bug or feature request");
        ApplyChrome(dialog);
        UINT dpi = GetDpiForWindow(dialog);
        st->font = CreateFontW(-MulDiv(10, (int)dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        HFONT useFont = st->font ? st->font : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        auto control = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int id, RECT bounds) {
            MapDialogRect(dialog, &bounds);
            HWND child = CreateWindowExW(0, cls, text, WS_VISIBLE | WS_CHILD | WS_TABSTOP | style,
                bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
                dialog, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
            SendMessageW(child, WM_SETFONT, (WPARAM)useFont, FALSE);
            return child;
        };
        control(L"Button", L"Bug report", BS_AUTORADIOBUTTON | WS_GROUP, FB_BUG, {10, 8, 92, 22});
        control(L"Button", L"Feature request", BS_AUTORADIOBUTTON, FB_FEATURE, {98, 8, 200, 22});
        CheckRadioButton(dialog, FB_BUG, FB_FEATURE, FB_BUG);

        auto label = [&](const wchar_t* text, RECT bounds) {
            MapDialogRect(dialog, &bounds);
            HWND child = CreateWindowExW(0, L"Static", text, WS_VISIBLE | WS_CHILD,
                bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
                dialog, nullptr, GetModuleHandleW(nullptr), nullptr);
            SendMessageW(child, WM_SETFONT, (WPARAM)useFont, FALSE);
            return child;
        };
        label(L"Summary", {10, 27, 250, 38});
        HWND title = control(L"Edit", L"", WS_BORDER | ES_AUTOHSCROLL, FB_TITLE, {10, 38, 250, 52});
        SendMessageW(title, EM_SETCUEBANNER, TRUE, (LPARAM)L"Short title");
        SendMessageW(title, EM_SETLIMITTEXT, 200, 0);

        label(L"Details", {10, 58, 250, 69});
        HWND desc = control(L"Edit", L"", WS_BORDER | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL, FB_DESC, {10, 69, 250, 146});
        SendMessageW(desc, EM_SETLIMITTEXT, 8000, 0);

        label(L"Contact (optional)", {10, 152, 250, 163});
        HWND contact = control(L"Edit", L"", WS_BORDER | ES_AUTOHSCROLL, FB_CONTACT, {10, 163, 250, 177});
        SendMessageW(contact, EM_SETCUEBANNER, TRUE, (LPARAM)L"Email or handle if you want a reply");
        SendMessageW(contact, EM_SETLIMITTEXT, 200, 0);

        RECT sr{10, 182, 250, 196};
        MapDialogRect(dialog, &sr);
        HWND status = CreateWindowExW(0, L"Static", L"", WS_VISIBLE | WS_CHILD | SS_LEFTNOWORDWRAP,
            sr.left, sr.top, sr.right - sr.left, sr.bottom - sr.top,
            dialog, (HMENU)(INT_PTR)FB_STATUS, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(status, WM_SETFONT, (WPARAM)useFont, FALSE);

        control(L"Button", L"Send", BS_DEFPUSHBUTTON, IDOK, {146, 200, 195, 216});
        control(L"Button", L"Cancel", BS_PUSHBUTTON, IDCANCEL, {201, 200, 250, 216});
        SetFocus(title);
        return FALSE;
    }
    if (msg == WM_COMMAND && st) {
        int cmd = LOWORD(w);
        if (cmd == IDCANCEL) {
            st->alive->store(false);
            EndDialog(dialog, IDCANCEL);
            return TRUE;
        }
        if (cmd == IDOK && !st->sending) {
            wstring title = fxp::address::Trim(GetDlgItemTextStr(dialog, FB_TITLE, 200));
            wstring desc = fxp::address::Trim(GetDlgItemTextStr(dialog, FB_DESC, 8000));
            wstring contact = fxp::address::Trim(GetDlgItemTextStr(dialog, FB_CONTACT, 200));
            if (title.empty()) {
                SetDlgItemTextW(dialog, FB_STATUS, L"Please enter a summary.");
                SetFocus(GetDlgItem(dialog, FB_TITLE));
                return TRUE;
            }
            if (desc.empty()) {
                SetDlgItemTextW(dialog, FB_STATUS, L"Please enter details.");
                SetFocus(GetDlgItem(dialog, FB_DESC));
                return TRUE;
            }
            fxp::feedback::Report report;
            report.isFeature = IsDlgButtonChecked(dialog, FB_FEATURE) == BST_CHECKED;
            report.title = title;
            report.description = desc;
            report.contact = contact;
            report.appVersion = fxp::feedback::APP_VERSION;
            report.osVersion = fxp::feedback::DetectWindowsVersion();

            st->sending = true;
            SetFeedbackControlsEnabled(dialog, false);
            SetDlgItemTextW(dialog, FB_STATUS, L"Sending...");
            auto alive = st->alive;
            std::thread([dialog, alive, report = std::move(report)]() {
                auto* res = new fxp::feedback::SubmitResult(fxp::feedback::Submit(report));
                if (!alive->load() || !PostMessageW(dialog, WM_APP + 50, 0, (LPARAM)res)) {
                    delete res;
                }
            }).detach();
            return TRUE;
        }
    }
    if (msg == WM_APP + 50 && st) {
        std::unique_ptr<fxp::feedback::SubmitResult> res(reinterpret_cast<fxp::feedback::SubmitResult*>(l));
        st->sending = false;
        if (res && res->ok) {
            MessageBoxW(dialog, (L"Sent. Reference: " + res->reportId).c_str(), L"Feedback", MB_OK | MB_ICONINFORMATION);
            st->alive->store(false);
            EndDialog(dialog, IDOK);
        } else {
            SetFeedbackControlsEnabled(dialog, true);
            wstring err = (res && !res->error.empty()) ? res->error : L"Unknown error.";
            SetDlgItemTextW(dialog, FB_STATUS, (L"Could not send: " + err).c_str());
        }
        return TRUE;
    }
    if (msg == WM_CLOSE && st) {
        st->alive->store(false);
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    if (msg == WM_DESTROY && st) {
        st->alive->store(false);
        if (st->font) { DeleteObject(st->font); st->font = nullptr; }
    }
    return FALSE;
}
static void OpenFeedbackDialog() {
    FeedbackDialogState state;
    struct { DLGTEMPLATE dialog; WORD menu, windowClass, title; } spec{};
    spec.dialog.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER;
    spec.dialog.cx = 260; spec.dialog.cy = 224;
    DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &spec.dialog, g_hwnd, FeedbackDialogProc, (LPARAM)&state);
}
static void OnClick(float x, float y, bool dbl) {
    const Hit* h = HitAt(x, y);
    if (HandleFindItClick(h, dbl)) return;
    if (g_cp && (!h || h->kind < H_CPBG)) { CloseCp(); return; }  // click outside the picker cancels it
    if (!h) return;
    Hit hit = *h;
    bool keepMode = hit.kind == H_CRUMBBG || hit.kind == H_FOOTFILTER;
    g_sideFocus = hit.kind == H_SIDEFILTER;
    if (hit.kind == H_SIDE || hit.kind == H_SECTION || hit.kind == H_SIDEFILTER || hit.kind == H_PREFS || hit.kind == H_FEEDBACK) {
        for (auto& p : P) p.mode = 0;
    } else {
        g_act = hit.a;
        for (int i = 0; i < 2; i++) if (!(keepMode && i == hit.a)) P[i].mode = 0;
    }
    switch (hit.kind) {
        case H_SIDE: Go(g_act, hit.s); break;
        case H_SECTION: g_secOpen[hit.a] = !g_secOpen[hit.a]; break;
        case H_PREFS: OpenPrefs(); break;
        case H_FEEDBACK: OpenFeedbackDialog(); break;
        case H_PREVIEW: ClosePreview(); break;
        case H_CPBG: if (hit.b == 1) CloseCp(); break;
        case H_CPSET: g_cpSet = hit.b; g_cpQuery.clear(); g_cpMode = 0; g_cpScroll = 0; break;
        case H_CPCREATE: StartCreate(); break;
        case H_CPOPEN: CloseCp(); Go(hit.a, IconsRoot()); break;
        case H_CPRENAME: if (g_cpSet < (int)g_libs.size()) { g_cpMode = 1; g_cpQuery = g_libs[g_cpSet].name; } break;
        case H_CPSTYLE: g_crStyle = hit.b; break;
        case H_CPSAVE: SaveCreatedIcon(hit.a); break;
        case H_CPBACK: if (g_cpMode == 2 && g_crAi) g_aiReady.clear(); EndCreate(); break;
        case H_CPICON: ApplyFolderIcon(hit.a, hit.s); break;
        case H_CPRESET: ApplyFolderIcon(hit.a, L""); break;
        case H_CPADD: AddIconFromFile(hit.a); break;
        case H_CPAI: StartAi(); break;
        case H_CPGPT: if (!dbl) AiChatGpt(); break;  // a double-click already acted on its first click
        case H_ROW: {
            Tab& t = T(hit.a);
            bool c = GetKeyState(VK_CONTROL) < 0, s = GetKeyState(VK_SHIFT) < 0;
            g_deferRow = -1;
            if (dbl && !c && !s) { SelectOnly(t, hit.b); Open(hit.a); }
            else if (!c && !s && t.msel.size() > 1 && IsSel(t, hit.b)) { t.sel = hit.b; g_deferPi = hit.a; g_deferRow = hit.b; }  // may be the start of dragging the group; collapse on release
            else ClickSel(t, hit.b, c, s);
            break;
        }
        case H_PANEL: {  // blank space: clear the selection (Ctrl/Shift keep it)
            Tab& t = T(hit.a);
            if (y >= P[hit.a].ly0 && y < P[hit.a].ly1 && GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_SHIFT) >= 0) { t.msel.clear(); t.nosel = true; }
            break;
        }
        case H_VIEW: P[hit.a].view = hit.b; SaveSettings(); break;
        case H_TYPEFILT: TypeFilterMenu(hit.a); break;
        case H_CLEARFILT: ClearFilters(hit.a); break;
        case H_HEADER: {
            if (hit.b < 0) break;
            Tab& t = T(hit.a);
            if (t.sortCol == hit.b) t.asc = !t.asc; else { t.sortCol = hit.b; t.asc = hit.b <= 1 || hit.b == 8 || (hit.b >= 100 && !g_xcols[hit.b - 100].right); }
            wstring keep = t.sel < (int)t.vis.size() ? t.e[t.vis[t.sel]].name : L"";
            Resort(t, keep);
            break;
        }
        case H_TAB: P[hit.a].cur = hit.b; break;
        case H_TABLIST: {
            Panel& pane = P[hit.a];
            HMENU menu = CreatePopupMenu();
            if (!menu) break;
            for (int i = 0; i < (int)pane.tabs.size(); ++i) {
                const Tab& tab = pane.tabs[i];
                wstring label = tab.collection ? L"Collection" : (tab.path == PC ? L"This PC" : tab.path);
                for (size_t at = 0; (at = label.find(L'&', at)) != wstring::npos; at += 2)
                    label.insert(at, 1, L'&');
                AppendMenuW(menu, MF_STRING | (i == pane.cur ? MF_CHECKED : 0), i + 1, label.c_str());
            }
            POINT pt{};
            GetCursorPos(&pt);
            int pick = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_hwnd, nullptr);
            DestroyMenu(menu);
            if (pick > 0 && pick <= (int)pane.tabs.size()) pane.cur = pick - 1;
            break;
        }
        case H_CLOSE:
            UnlinkClosedTab(hit.a, P[hit.a].tabs[hit.b].id);
            if (P[hit.a].tabs.size() > 1) {
                if (hit.b < P[hit.a].cur) --P[hit.a].cur;
                P[hit.a].tabs.erase(P[hit.a].tabs.begin() + hit.b);
                P[hit.a].cur = std::min(P[hit.a].cur, (int)P[hit.a].tabs.size() - 1);
            } else if (g_dual) {  // last tab of this panel: drop to one column, keeping the other panel
                g_dual = false; g_only = 1 - hit.a; g_act = g_only; SaveSettings();
            }
            break;
        case H_SPLIT: g_dual = true; g_act = 1 - hit.a; SaveSettings(); break;
        case H_NEWTAB: NewTab(hit.a, T(hit.a).path); break;
        case H_NAV: if (hit.b == 0) Back(hit.a); else if (hit.b == 1) Fwd(hit.a); else Go(hit.a, Parent(T(hit.a).path)); break;
        case H_CRUMB: Go(hit.a, hit.s); break;
        case H_CRUMBBG: StartAddressEdit(hit.a); break;
        case H_FOOTFILTER: P[hit.a].mode = 2; break;
    }
}

static void ShowContextMenu(int pi, int row, POINT scr);
static void ShowBackgroundMenu(int pi, POINT scr);
static bool CanCompareFolders();
static void CompareFolders();
static void OpenCollection(int pi);
static void AddToCollection(int pi);
static void RunBatchRename(int pi);

// Preserve the displayed order so numbered previews match the pane.
static vector<wstring> BatchRenameNames(const Tab& t) {
    vector<wstring> names;
    if (t.collection || t.path == PC || !t.sq.empty() || t.nosel || t.msel.size() < 2) return names;
    for (int index : t.vis) {
        const Entry& entry = t.e[index];
        if (!t.msel.count(entry.name)) continue;
        if (entry.dir) return {};
        names.push_back(entry.name);
    }
    return names;
}
// New folder, then rename it in place: the new folder is selected, scrolled into view and opened in the F2 rename box
// with its whole default name selected, so typing replaces it. Enter commits, Esc keeps the default name.
static void StartInlineRename(int pi, int row) {  // same editor F2 opens
    Panel& pn = P[pi];
    Tab& t = T(pi);
    g_typeAhead.Reset();  // the rename box starts a new name: letters typed before it must not carry over
    SelectOnly(t, row);
    const Entry& en = t.e[t.vis[row]];
    t.revealSelection = true;
    pn.mode = 4; pn.edit = en.name; pn.sel = true;
    size_t dot = en.name.find_last_of(L'.');  // select the name only, never the extension
    pn.selEnd = !en.dir && dot != wstring::npos && dot > 0 ? dot : wstring::npos;
    pn.car = pn.selEnd == wstring::npos ? pn.edit.size() : pn.selEnd;
}
static int VisibleRowNamed(const Tab& t, const wstring& name) {
    for (int i = 0; i < (int)t.vis.size(); i++)
        if (_wcsicmp(t.e[t.vis[i]].name.c_str(), name.c_str()) == 0) return i;
    return -1;
}
static void ApplyPendingNewFolderRename(int pi) {
    if (P[pi].tabs.empty()) return;
    Tab& t = T(pi);
    if (t.renameNew.empty() || t.loading) return;  // network and cloud folders list in the background: wait for the listing
    wstring name = t.renameNew;
    t.renameNew.clear();
    if (P[pi].mode != 0) return;  // an inline editor (rename, address bar, filter, search) is already active: never replace it
    if (t.collection || t.path == PC || !t.sq.empty()) return;
    int row = VisibleRowNamed(t, name);
    if (row < 0) {  // a name or type filter hides it: drop the filters so the new folder can be seen and renamed
        bool listed = false;
        for (const Entry& e : t.e) if (_wcsicmp(e.name.c_str(), name.c_str()) == 0) listed = true;
        if (!listed) return;
        t.filter.clear(); t.types.clear(); t.invertTypes = false;
        Resort(t, name);
        row = VisibleRowNamed(t, name);
        if (row < 0) return;
    }
    StartInlineRename(pi, row);
}
static void NewFolder(int pi) {  // new folder here, selected and ready to rename
    if (fxp::zip::IsWithin(T(pi).path)) { ZipReadOnly(g_hwnd); return; }
    Tab& t = T(pi);
    if (t.collection || t.path == PC || !t.sq.empty()) return;
    wstring nm = L"New folder";
    for (int i = 2; GetFileAttributesW(Join(t.path, nm).c_str()) != INVALID_FILE_ATTRIBUTES; i++) nm = L"New folder (" + std::to_wstring(i) + L")";
    if (!CreateDirectoryW(Join(t.path, nm).c_str(), nullptr)) return;
    Load(t, nm);
    t.renameNew = nm;  // after Load, which clears it: only this listing may start the rename
    ApplyPendingNewFolderRename(pi);
}
static void EditIns(Panel& pn, const wstring& s) {  // rename box: replace the selection, or insert at the caret
    size_t a = pn.car, b = pn.car;
    if (pn.sel) { a = 0; b = pn.selEnd == wstring::npos ? pn.edit.size() : std::min(pn.selEnd, pn.edit.size()); }
    pn.edit.replace(a, b - a, s); pn.car = a + s.size(); pn.sel = false;
}
static bool OnKey(WPARAM vk) {
    bool ctrl = GetKeyState(VK_CONTROL) < 0, alt = GetKeyState(VK_MENU) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    Panel& pn = P[g_act];
    switch (vk) {  // moving by other means starts a new name
        case VK_UP: case VK_DOWN: case VK_LEFT: case VK_RIGHT: case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT:
        case VK_RETURN: case VK_ESCAPE: case VK_BACK: case VK_TAB: g_typeAhead.Reset(); break;
    }
    if (g_cp && vk == VK_ESCAPE) { if (g_cpMode) EndCreate(); else CloseCp(); return true; }
    if (g_cp && vk == VK_RETURN) {
        if (g_cpMode == 1 && g_cpSet < (int)g_libs.size() && !g_cpQuery.empty()) {  // commit the new set name
            wstring uuid = g_libs[g_cpSet].uuid;
            WritePrivateProfileStringW(L"properties", L"name", g_cpQuery.c_str(), (g_libs[g_cpSet].folderPath + L"\\library.ini").c_str());
            OpenPicker(uuid);
        } else if (g_cpMode == 2) SaveCreatedIcon(g_act);
        return true;
    }
    if (HandleFindItKey(vk, ctrl, shift)) return true;
    if (g_cp && vk == VK_BACK) { if (!g_cpQuery.empty()) { g_cpQuery.pop_back(); g_cpScroll = 0; } return true; }
    if (g_cp && g_cpMode) {  // typing in the picker: paste goes into its box, and file shortcuts stay off
        if (ctrl && vk == 'V' && OpenClipboard(g_hwnd)) {
            if (HANDLE h = GetClipboardData(CF_UNICODETEXT))
                if (auto* s = (const wchar_t*)GlobalLock(h)) {
                    for (; *s && g_cpQuery.size() < 600; s++) {
                        if (*s >= 32) g_cpQuery += *s;
                        else if (!g_cpQuery.empty() && g_cpQuery.back() != L' ') g_cpQuery += L' ';  // line breaks and tabs
                    }
                    GlobalUnlock(h);
                }
            CloseClipboard();
        }
        return false;
    }
    if (g_pv && vk == VK_ESCAPE) { ClosePreview(); return true; }
    if (g_sideFocus) {
        if (vk == VK_ESCAPE) { g_sideFocus = false; g_sideFilter.clear(); return true; }
        if (vk == VK_RETURN) { g_sideFocus = false; return true; }
        if (vk == VK_BACK) { if (!g_sideFilter.empty()) g_sideFilter.pop_back(); return true; }
        return false;
    }
    if (pn.mode) {
        if (vk == VK_ESCAPE) { if (pn.mode == 2) SetFilter(g_act, L""); pn.mode = 0; return true; }
        if (vk == VK_TAB && pn.mode == 3) { g_searchSub = !g_searchSub; return true; }  // search scope: this folder only, or with subfolders
        if (vk == VK_RETURN) {
            int m = pn.mode; pn.mode = 0;
            if (m == 1) NavigateAddress(g_act, pn.edit, true);
            else if (m == 3 && !pn.edit.empty()) StartSearch(g_act, pn.edit);
            else if (m == 4) {  // F2 rename: skip empty names and characters Windows forbids
                wstring old = SelPath(g_act), nn = pn.edit;
                if (!old.empty() && !nn.empty() && nn.find_first_of(L"\\/:*?\"<>|") == wstring::npos && nn != T(g_act).e[T(g_act).vis[T(g_act).sel]].name) {
                    FileOp(FO_RENAME, old, Join(Parent(old), nn), FOF_ALLOWUNDO);
                    Load(T(g_act), nn);
                }
            }
            return true;
        }
        if (ctrl && pn.mode != 2 && (vk == 'A' || vk == 'C' || vk == 'V' || vk == 'X')) {
            if (vk == 'A') { pn.sel = true; pn.selEnd = wstring::npos; pn.car = pn.edit.size(); }
            else if (vk == 'C' || vk == 'X') {
                if (OpenClipboard(g_hwnd)) {
                    EmptyClipboard();
                    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (pn.edit.size() + 1) * sizeof(wchar_t));
                    if (g) { memcpy(GlobalLock(g), pn.edit.c_str(), (pn.edit.size() + 1) * sizeof(wchar_t)); GlobalUnlock(g); SetClipboardData(CF_UNICODETEXT, g); }
                    CloseClipboard();
                }
                if (vk == 'X') { pn.edit.clear(); pn.sel = false; pn.car = 0; }
            } else if (OpenClipboard(g_hwnd)) {
                if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
                    if (auto* s = (const wchar_t*)GlobalLock(h)) {
                        wstring add = s; GlobalUnlock(h);
                        add.erase(std::remove_if(add.begin(), add.end(), [](wchar_t c) { return c == L'\r' || c == L'\n'; }), add.end());
                        if (pn.mode == 4) EditIns(pn, add);
                        else { if (pn.sel) pn.edit.clear(); pn.edit += add; pn.sel = false; }
                    }
                }
                CloseClipboard();
            }
            return true;
        }
        if (pn.mode == 4) {  // caret editing in the rename box
            size_t n = pn.edit.size();
            switch (vk) {
                case VK_BACK: if (pn.sel) EditIns(pn, L""); else if (pn.car > 0) pn.edit.erase(--pn.car, 1); return true;
                case VK_DELETE: if (pn.sel) EditIns(pn, L""); else if (pn.car < n) pn.edit.erase(pn.car, 1); return true;
                case VK_LEFT: pn.car = pn.sel ? 0 : pn.car > 0 ? pn.car - 1 : 0; pn.sel = false; return true;
                case VK_RIGHT: pn.car = pn.sel ? (pn.selEnd == wstring::npos ? n : pn.selEnd) : std::min(n, pn.car + 1); pn.sel = false; return true;
                case VK_HOME: pn.car = 0; pn.sel = false; return true;
                case VK_END: pn.car = n; pn.sel = false; return true;
                case VK_UP: case VK_DOWN: return true;
            }
        }
        if (vk == VK_BACK) {
            if (pn.sel && pn.mode != 2) { pn.edit.clear(); pn.sel = false; return true; }
            if (pn.mode != 2) { if (!pn.edit.empty()) pn.edit.pop_back(); }
            else if (!T(g_act).filter.empty()) { wstring f = T(g_act).filter; f.pop_back(); SetFilter(g_act, f); }
            return true;
        }
        if (pn.mode == 4) return false;  // no navigation or other shortcuts while renaming
    }
    if (vk == VK_ESCAPE && !T(g_act).sq.empty()) { Reload(T(g_act)); return true; }  // leave the search results
    int o = 1 - g_act;
    switch (vk) {
        case VK_TAB:
            if (ctrl) { int n = (int)pn.tabs.size(); pn.cur = (pn.cur + (shift ? n - 1 : 1)) % n; }  // Ctrl+Tab, Ctrl+Shift+Tab
            else if (g_dual) g_act = o;
            return true;
        case VK_UP: if (alt) Go(g_act, Parent(T(g_act).path)); else Move(g_act, -pn.cols, shift); return true;
        case VK_DOWN: Move(g_act, pn.cols, shift); return true;
        case VK_LEFT: if (alt) { Back(g_act); return true; } if (pn.view) { Move(g_act, -1, shift); return true; } return false;
        case VK_RIGHT: if (alt) { Fwd(g_act); return true; } if (pn.view) { Move(g_act, 1, shift); return true; } return false;
        case VK_PRIOR: Move(g_act, -pn.rows * pn.cols, shift); return true;
        case VK_NEXT: Move(g_act, pn.rows * pn.cols, shift); return true;
        case VK_HOME: MoveTo(g_act, 0, shift); return true;
        case VK_END: MoveTo(g_act, (int)T(g_act).vis.size() - 1, shift); return true;
        case 'A': if (ctrl) { SelectAll(T(g_act)); return true; } return false;
        case VK_SPACE: if (ctrl) {  // Ctrl+Space toggles the focused item
            Tab& t = T(g_act); if (t.sel < (int)t.vis.size()) ClickSel(t, t.sel, true, false); return true; } return false;
        case VK_RETURN:
            if (alt) { auto ps = SelPaths(g_act); if (!ps.empty() && T(g_act).path != PC && (!T(g_act).collection || (ps.size() == 1 && CollectionSelectionAvailable(g_act)))) ShellVerb(ps, "properties", false); }  // Alt+Enter
            else Open(g_act);
            return true;
        case VK_BACK: Go(g_act, Parent(T(g_act).path)); return true;
        case 'R': if (!ctrl) return false; [[fallthrough]];
        case VK_F5: if (!T(g_act).sq.empty()) StartSearch(g_act, T(g_act).sq); else Reload(T(g_act)); return true;
        case 'E': if (!ctrl) return false; [[fallthrough]];  // Ctrl+E and F3 search like Explorer
        case VK_F3: case 'F':
            if (vk == 'F' && !ctrl) return false;
            if (vk == 'F' && ctrl && shift) { OpenFindItPanel(); return true; }
            pn.mode = T(g_act).collection ? 2 : 3;
            pn.edit = pn.mode == 2 ? T(g_act).filter : T(g_act).sq;
            pn.sel = true; return true;
        case 'M': if (ctrl && !alt && !shift) { ToggleLinkedBrowsing(); return true; } return false;
        case VK_F9: if (CanCompareFolders()) CompareFolders(); return true;
        case VK_F2: {
            Tab& t = T(g_act);
            if (t.collection || t.nosel) return true;
            if (fxp::zip::IsWithin(t.path)) { ZipReadOnly(g_hwnd); return true; }
            if (t.msel.size() > 1) { RunBatchRename(g_act); return true; }
            int row = SelectedActionRow(t);
            if (t.path != PC && t.sq.empty() && row >= 0) StartInlineRename(g_act, row);
            return true;
        }
        case VK_F4: StartAddressEdit(g_act); return true;  // focus the address bar
        case 'D': if (alt) { StartAddressEdit(g_act); return true; } return false;  // Alt+D
        case 'C': case 'X': {
            auto ps = SelPaths(g_act);
            if (ctrl && shift && vk == 'C') {  // Ctrl+Shift+C: copy the full path(s) as text
                wstring s; for (auto& p : ps) { if (!s.empty()) s += L"\r\n"; s += p; }
                if (!s.empty()) SetClipText(s);
            } else if (ctrl && T(g_act).collection) {
                if (vk == 'C') CopyCollectionFiles(g_act);
            } else if (ctrl && !ps.empty() && T(g_act).path != PC) ShellVerb(ps, vk == 'C' ? "copy" : "cut", false);
            return ctrl;
        }
        case 'V': if (ctrl && !T(g_act).collection && T(g_act).path != PC) PasteInto(T(g_act).path); return ctrl;
        case VK_APPS: case VK_F10: {  // Menu key and Shift+F10 open the context menu
            if (vk == VK_F10 && !shift) return false;
            POINT pt; GetCursorPos(&pt);
            auto& t = T(g_act);
            int row = SelectedActionRow(t);
            if (row < 0) ShowBackgroundMenu(g_act, pt);
            else ShowContextMenu(g_act, row, pt);
            return true;
        }
        case VK_DELETE: {  // Shift+Delete skips the Recycle Bin (the shell asks first)
            auto ps = SelPaths(g_act);
            if (T(g_act).collection) { RemoveFromCollection(g_act); return true; }
            if (!ps.empty() && T(g_act).path != PC) FileOp(FO_DELETE, ps, L"", shift ? 0 : FOF_ALLOWUNDO);
            return true;
        }
        case VK_F6: {
            auto ps = SelPaths(g_act);
            if (T(o).collection || (T(g_act).collection && (!ctrl || !CollectionSelectionAvailable(g_act)))) return true;
            if (!ps.empty() && T(g_act).path != PC && T(o).path != PC && (ctrl || shift)) StartTransfer(!ctrl, ps, T(o).path);
            return true;
        }
        case 'N':
            if (ctrl && shift) { NewFolder(g_act); return true; }
            return false;
        case 'B': if (ctrl) { ToggleBookmark(!shift); return true; } return false;
        case 'T': if (ctrl) { NewTab(g_act, T(g_act).path); return true; } return false;
        case 'W':
            if (ctrl && pn.tabs.size() > 1) {
                UnlinkClosedTab(g_act, T(g_act).id);
                pn.tabs.erase(pn.tabs.begin() + pn.cur);
                pn.cur = std::min(pn.cur, (int)pn.tabs.size() - 1);
                return true;
            }
            return false;
        case 'L': if (ctrl) { StartAddressEdit(g_act); return true; } return false;
        case VK_OEM_COMMA: if (ctrl) { OpenPrefs(); return true; } return false;
    }
    return false;
}
// Type-to-select: jump to the next item whose displayed name starts with what was just typed (see typeahead.h).
static void TypeToSelect(int pi, wchar_t c, uint64_t now) {
    Tab& t = T(pi);
    vector<wstring> names;
    names.reserve(t.vis.size());
    for (int v : t.vis) {
        const Entry& en = t.e[v];
        wstring leaf = en.name;
        if (t.collection) { leaf = PathFindFileNameW(en.name.c_str()); if (leaf.empty()) leaf = en.name; }  // collections list the file name only
        names.push_back(std::move(leaf));
    }
    int current = t.nosel ? -1 : t.sel;
    int hit = fxp::TypeAheadFeed(g_typeAhead, names, current, c, now);
    if (hit >= 0) MoveTo(pi, hit);
}
static void OnChar(wchar_t c) {
    if (HandleFindItChar(c)) return;
    if (c < 32 || c == 127) return;
    if (g_cp) { g_cpQuery += c; g_cpScroll = 0; return; }
    if (g_sideFocus) { g_sideFilter += c; return; }
    Panel& pn = P[g_act];
    if (pn.mode == 4) { EditIns(pn, wstring(1, c)); return; }
    if (pn.mode == 1 || pn.mode == 3) { if (pn.sel) { pn.edit.clear(); pn.sel = false; } pn.edit += c; return; }
    if (pn.mode == 2) { SetFilter(g_act, T(g_act).filter + c); return; }
    if (c == L'/') { g_typeAhead.Reset(); pn.mode = 2; return; }
    bool modifier = GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_MENU) < 0;
    if (modifier) return;
    uint64_t now = GetTickCount64();
    if (c == L' ' && !g_typeAhead.Active(now)) { TogglePreview(); return; }  // a space only extends a name being typed
    TypeToSelect(g_act, c, now);  // every other character jumps to the next item starting with it, like Explorer
}

static void ApplyCount(CountMsg* m) {
    for (auto& p : P)
        for (auto& t : p.tabs)
            if (t.id == m->tabId && t.path == m->path)
                for (auto& e : t.e)
                    if (e.name == m->name) { e.folders = m->folders; e.files = m->files; e.size = m->size; }
    delete m;
}

// Plugins: each plugins\*.ini next to FXP.exe is [Plugin] name=, exe=, args=  ({path} = target folder). FXP just launches the tool.
struct Plugin { wstring name, exe, args; };
static vector<Plugin> LoadPlugins() {
    vector<Plugin> v;
    wchar_t mp[MAX_PATH]; GetModuleFileNameW(nullptr, mp, MAX_PATH);
    wstring dir = Parent(mp) + L"\\plugins\\";
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((dir + L"*.ini").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return v;
    do {
        auto get = [&](const wchar_t* k) { wchar_t b[2048]; GetPrivateProfileStringW(L"Plugin", k, L"", b, 2048, (dir + fd.cFileName).c_str()); return wstring(b); };
        Plugin p{get(L"name"), get(L"exe"), get(L"args")};
        if (!p.name.empty() && !p.exe.empty()) {
            if (PathIsRelativeW(p.exe.c_str())) {
                wchar_t full[MAX_PATH * 4];
                DWORD n = GetFullPathNameW((dir + p.exe).c_str(), MAX_PATH * 4, full, nullptr);
                if (n && n < MAX_PATH * 4) p.exe = full;
            }
            if (GetFileAttributesW(p.exe.c_str()) != INVALID_FILE_ATTRIBUTES) v.push_back(p);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return v;
}
static void RunPlugin(const Plugin& pl, wstring path) {
    if (path.empty() || path == PC || path == L"\\\\") return;
    if (path.size() == 3 && path[1] == L':' && path[2] == L'\\') path.push_back(L'\\');  // keep C:\ escaped inside quotes
    else if (path.size() > 3 && path.back() == L'\\') path.pop_back();  // a trailing \ would escape the closing quote
    wstring a = pl.args;
    for (size_t i; (i = a.find(L"{path}")) != wstring::npos;) a.replace(i, 6, path);
    if ((INT_PTR)ShellExecuteW(g_hwnd, L"open", pl.exe.c_str(), a.c_str(), Parent(pl.exe).c_str(), SW_SHOWNORMAL) <= 32)
        MessageBoxW(g_hwnd, (L"Could not start " + pl.exe).c_str(), pl.name.c_str(), MB_OK | MB_ICONWARNING);
}

// Explorer's own context menu for the item under the cursor, with FXP entries on top.
static void ShowContextMenu(int pi, int row, POINT scr) {
    Tab& t = T(pi);
    if (row < 0 || row >= (int)t.vis.size()) return;
    if (!IsSel(t, row)) SelectOnly(t, row);  // right-click inside the selection keeps it, so the menu acts on all of it
    t.sel = row;
    if (t.collection) {
        HMENU menu = CreatePopupMenu();
        UINT available = CollectionSelectionAvailable(pi) ? MF_ENABLED : MF_GRAYED;
        AppendMenuW(menu, MF_STRING | available, 1, L"Open");
        AppendMenuW(menu, MF_STRING, 2, L"Open containing folder");
        AppendMenuW(menu, MF_STRING | available, 3, L"Copy files\tCtrl+C");
        AppendMenuW(menu, MF_STRING, 4, L"Remove from collection\tDelete");
        int cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, scr.x, scr.y, g_hwnd, nullptr);
        DestroyMenu(menu);
        if (cmd == 1) Open(pi);
        if (cmd == 2) OpenContainingFolder(pi);
        if (cmd == 3) CopyCollectionFiles(pi);
        if (cmd == 4) RemoveFromCollection(pi);
        return;
    }
    const Entry e = t.e[t.vis[row]];
    wstring p = RowPath(t, e);
    auto paths = SelPaths(pi);
    bool multi = paths.size() > 1;
    auto pidls = Pidls(paths);
    IShellFolder* sf = nullptr;
    IContextMenu* cm = ItemsMenu(pidls, sf);
    enum { ID_ICON = 1, ID_OTHER, ID_COLLECT, ID_BATCH_RENAME, FIRST = 100 };
    HMENU menu = CreatePopupMenu();
    if (t.path != PC) AppendMenuW(menu, MF_STRING, ID_COLLECT, L"Add to collection");
    if (multi && BatchRenameNames(t).size() >= 2)
        AppendMenuW(menu, MF_STRING, ID_BATCH_RENAME, L"Batch rename…\tF2");
    if (e.dir && !multi) {
        AppendMenuW(menu, MF_STRING, ID_ICON, L"Folder icon…");
        AppendMenuW(menu, MF_STRING, ID_OTHER, L"Open in other panel");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    auto plugins = LoadPlugins();  // enum ids 10.. stay below FIRST
    for (size_t i = 0; i < plugins.size() && i < 80; i++) AppendMenuW(menu, MF_STRING, 10 + i, plugins[i].name.c_str());
    if (!plugins.empty()) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    if (cm) {
        cm->QueryContextMenu(menu, GetMenuItemCount(menu), FIRST, 0x7FFF, CMF_NORMAL | (GetKeyState(VK_SHIFT) < 0 ? CMF_EXTENDEDVERBS : 0));
        cm->QueryInterface(IID_PPV_ARGS(&g_cm3));
        if (!g_cm3) cm->QueryInterface(IID_PPV_ARGS(&g_cm2));
    }
    SetForegroundWindow(g_hwnd);
    int cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, scr.x, scr.y, g_hwnd, nullptr);
    if (g_cm3) { g_cm3->Release(); g_cm3 = nullptr; }
    if (g_cm2) { g_cm2->Release(); g_cm2 = nullptr; }
    if (cmd == ID_COLLECT) AddToCollection(pi);
    else if (cmd == ID_BATCH_RENAME) RunBatchRename(pi);
    else if (cmd == ID_ICON) OpenPicker();
    else if (cmd == ID_OTHER) { if (!g_dual) { g_dual = true; SaveSettings(); } Go(1 - pi, p); }
    else if (cmd >= 10 && cmd < FIRST && cmd - 10 < (int)plugins.size()) RunPlugin(plugins[cmd - 10], e.dir ? p : t.path);
    else if (cmd >= FIRST && cm) {
        char verbA[64]{}; wchar_t verbW[64]{};
        cm->GetCommandString(cmd - FIRST, GCS_VERBA, nullptr, verbA, _countof(verbA));
        cm->GetCommandString(cmd - FIRST, GCS_VERBW, nullptr, (LPSTR)verbW, _countof(verbW));
        if ((_stricmp(verbA, "delete") == 0 || _wcsicmp(verbW, L"delete") == 0) && t.path != PC && !paths.empty()) {
            StartAsyncDelete(paths, GetKeyState(VK_SHIFT) < 0);
        } else {
            CMINVOKECOMMANDINFOEX ci{sizeof ci};
            ci.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE;
            ci.hwnd = g_hwnd; ci.nShow = SW_SHOWNORMAL; ci.ptInvoke = scr;
            ci.lpVerb = MAKEINTRESOURCEA(cmd - FIRST); ci.lpVerbW = MAKEINTRESOURCEW(cmd - FIRST);
            cm->InvokeCommand((CMINVOKECOMMANDINFO*)&ci);
            SetTimer(g_hwnd, 77, 900, nullptr);  // pick up deletes, renames and pastes done by the menu
        }
    }
    DestroyMenu(menu);
    if (cm) cm->Release();
    if (sf) sf->Release();
    FreePidls(pidls);
}
// Right-click on blank space: New folder, Paste, Select all, Refresh, Properties of the folder.
static void ShowBackgroundMenu(int pi, POINT scr) {
    Tab& t = T(pi);
    if (t.collection) {
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, 1, L"Refresh\tF5");
        int cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, scr.x, scr.y, g_hwnd, nullptr);
        DestroyMenu(menu); if (cmd == 1) Reload(t);
        return;
    }
    if (t.path == PC) return;
    enum { M_NEW = 1, M_PASTE, M_ALL, M_REFRESH, M_PROPS, M_COMPARE, M_LINK, M_COLLECTION };
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, M_NEW, L"New folder\tCtrl+Shift+N");
    AppendMenuW(menu, MF_STRING, M_PASTE, L"Paste\tCtrl+V");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, M_ALL, L"Select all\tCtrl+A");
    AppendMenuW(menu, MF_STRING, M_REFRESH, L"Refresh\tF5");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (CanCompareFolders() ? 0 : MF_GRAYED), M_COMPARE, L"Compare folders…\tF9");
    const bool linked = LinkedBrowsingEnabled();
    AppendMenuW(menu, MF_STRING | (linked ? MF_CHECKED : 0) | (linked || CanLinkBrowsing() ? 0 : MF_GRAYED),
                M_LINK, L"Linked browsing\tCtrl+M");
    AppendMenuW(menu, MF_STRING, M_COLLECTION, L"Open collection");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, M_PROPS, L"Properties");
    SetForegroundWindow(g_hwnd);
    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, scr.x, scr.y, 0, g_hwnd, nullptr);
    DestroyMenu(menu);
    switch (cmd) {
        case M_NEW: NewFolder(pi); break;
        case M_PASTE: PasteInto(t.path); break;
        case M_ALL: SelectAll(t); break;
        case M_REFRESH: Reload(t); break;
        case M_COMPARE: CompareFolders(); break;
        case M_LINK: ToggleLinkedBrowsing(); break;
        case M_COLLECTION: OpenCollection(pi); break;
        case M_PROPS: ShellVerb(t.path, "properties", true); break;
    }
}

// Drag a row out of FXP into Teams, Explorer, a browser upload box, etc. The shell builds the file data object and drag image.
enum class RightDropAction { Cancel = 0, Move, Copy };
struct RightDropPolicy { bool allowed = false; bool canMove = false; bool canCopy = false; bool sameFolder = false; };

static bool g_pend = false, g_pendR = false;  // a mouse button (right if g_pendR) is down on a row and may turn into a drag
static POINT g_pendPt{};
static int g_pendPi = 0, g_pendRow = -1;

static wstring g_dragFrom;          // folder the dragged items come from (empty = the drag is from another program)
static vector<wstring> g_dragItems;  // full paths being dragged from FXP
static bool g_dragRight = false;
static std::function<RightDropAction(POINTL, bool, bool)> g_rightDropPrompt;
static bool g_dropSilentForTest = false;

struct DragSrc : IDropSource {
    DWORD btn = MK_LBUTTON;
    explicit DragSrc(bool right) : btn(right ? MK_RBUTTON : MK_LBUTTON) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID r, void** o) override {
        if (r == IID_IUnknown || r == IID_IDropSource) { *o = this; return S_OK; }
        *o = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL esc, DWORD keys) override {
        DWORD other = (btn == MK_RBUTTON) ? MK_LBUTTON : MK_RBUTTON;
        if (esc || (keys & other)) return DRAGDROP_S_CANCEL;
        if (!(keys & btn)) return DRAGDROP_S_DROP;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }
};

static vector<wstring> ExtractDropPaths(IDataObject* d) {
    vector<wstring> paths;
    if (!d) return paths;
    FORMATETC fm{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM sm{};
    if (FAILED(d->GetData(&fm, &sm))) return paths;
    if (sm.tymed == TYMED_HGLOBAL && sm.hGlobal) {
        HDROP drop = static_cast<HDROP>(sm.hGlobal);
        UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        paths.reserve(count);
        for (UINT i = 0; i < count; ++i) {
            UINT len = DragQueryFileW(drop, i, nullptr, 0);
            if (!len) continue;
            wstring p(len, L'\0');
            if (DragQueryFileW(drop, i, p.data(), len + 1)) paths.push_back(std::move(p));
        }
    }
    ReleaseStgMedium(&sm);
    return paths;
}

static RightDropPolicy EvaluateDropPolicy(const wstring& tp, const vector<wstring>& items, const wstring& dragFrom, bool rightDrag) {
    if (tp.empty()) return {};
    const wstring ntp = Norm(tp);
    for (const auto& p : items) {
        wstring q = Norm(p);
        if (_wcsicmp(ntp.c_str(), q.c_str()) == 0) return {};
        if (ntp.size() > q.size() && _wcsnicmp(ntp.c_str(), (q + L"\\").c_str(), q.size() + 1) == 0) return {};
    }
    bool sameFolder = false;
    if (!items.empty()) {
        sameFolder = true;
        for (const auto& p : items) {
            if (_wcsicmp(Norm(Parent(p)).c_str(), ntp.c_str()) != 0) { sameFolder = false; break; }
        }
    } else if (!dragFrom.empty()) {
        sameFolder = (_wcsicmp(Norm(dragFrom).c_str(), ntp.c_str()) == 0);
    }
    if (!rightDrag && sameFolder) return {false, false, false, true};
    return {true, !sameFolder, true, sameFolder};
}

static HMENU BuildRightDropMenu(bool canMove, bool canCopy) {
    enum { RD_MOVE = 1, RD_COPY = 2, RD_CANCEL = 3 };
    HMENU menu = CreatePopupMenu();
    if (!menu) return nullptr;
    AppendMenuW(menu, MF_STRING | (canMove ? MF_ENABLED : MF_GRAYED), RD_MOVE, L"&Move here");
    AppendMenuW(menu, MF_STRING | (canCopy ? MF_ENABLED : MF_GRAYED), RD_COPY, L"&Copy here");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, RD_CANCEL, L"Cancel");
    return menu;
}

static RightDropAction ShowRightDropMenu(POINTL pt, bool canMove, bool canCopy) {
    enum { RD_MOVE = 1, RD_COPY = 2, RD_CANCEL = 3 };
    HMENU menu = BuildRightDropMenu(canMove, canCopy);
    if (!menu) return RightDropAction::Cancel;
    SetForegroundWindow(g_hwnd);
    int cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, g_hwnd, nullptr);
    PostMessageW(g_hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
    if (cmd == RD_MOVE && canMove) return RightDropAction::Move;
    if (cmd == RD_COPY && canCopy) return RightDropAction::Copy;
    return RightDropAction::Cancel;
}

static void ReloadAllTabs() {
    for (auto& pn : P) for (auto& t : pn.tabs) Reload(t);
    if (g_hwnd) { SyncPreview(); InvalidateRect(g_hwnd, nullptr, FALSE); }
}

static bool ExecuteDropFileOp(RightDropAction act, const vector<wstring>& from, const wstring& to, bool sameFolder, bool silent) {
    if (act == RightDropAction::Cancel || from.empty() || to.empty()) return false;
    (void)sameFolder;  // a copy into its own folder becomes "name (2)" in the engine
    bool move = act == RightDropAction::Move;
    if (!silent) { StartTransfer(move, from, to); return true; }
    bool ok = RunTransfer(nullptr, move, from, to, true);
    ReloadAllTabs();
    return ok;
}

static void StartFileDrag(int pi, int row, bool rightDrag) {
    Tab& t = T(pi);
    if (t.collection || t.path == PC) return;  // the shell drag helper only supports one common source folder
    if (row < 0 || row >= (int)t.vis.size()) return;
    auto ps = SelPaths(pi);
    if (ps.empty() || !IsSel(t, row)) ps = {RowPath(t, t.e[t.vis[row]])};
    if (ps.empty()) return;
    auto pl = Pidls(ps);
    IShellFolder* sf = nullptr;
    if (auto* dobj = (IDataObject*)ItemsUI(pl, sf, IID_IDataObject)) {
        g_dragFrom = t.sq.empty() ? t.path : Parent(ps[0]); g_dragItems = ps; g_dragRight = rightDrag;
        DWORD eff = 0;
        DragSrc src(rightDrag);
        SHDoDragDrop(g_hwnd, dobj, &src, DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK, &eff);
        g_dragFrom.clear(); g_dragItems.clear(); g_dragRight = false;
        dobj->Release();
        SetTimer(g_hwnd, 77, 900, nullptr);  // a move leaves the source folder
    }
    if (sf) sf->Release();
    FreePidls(pl);
}

// Window-wide drop target: files dragged from either panel (or from Explorer) can be dropped on a folder row, a panel's blank
// space (= that panel's folder), a tab, a breadcrumb, or a sidebar folder/drive. Left-drag uses the shell's default drop rules;
// right-drag opens a Move/Copy popup menu on drop.
struct DropTgt : IDropTarget {
    IDropTarget* sh = nullptr; wstring shPath; IDataObject* data = nullptr;
    bool rightDrag = false;
    vector<wstring> extPaths;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID r, void** o) override {
        if (r == IID_IUnknown || r == IID_IDropTarget) { *o = this; return S_OK; }
        *o = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    const vector<wstring>& SrcPaths() const { return !g_dragItems.empty() ? g_dragItems : extPaths; }
    // Folder under the cursor ("" = none) and the highlight to draw for it.
    wstring TargetAt(POINTL pt, int& hp, int& hr, wstring& hs) {
        hp = -1; hr = -1; hs.clear();
        POINT c{pt.x, pt.y}; ScreenToClient(g_hwnd, &c);
        UINT dpi = g_hwnd ? GetDpiForWindow(g_hwnd) : 96;
        float k = 96.f / (dpi ? dpi : 96);
        const Hit* h = HitAt(c.x * k, c.y * k);
        if (!h) return L"";
        auto pane = [&](int pi) -> wstring { Tab& t = T(pi); if (t.collection || t.path == PC) return L""; hp = pi; return t.path; };
        switch (h->kind) {
            case H_ROW: {
                Tab& t = T(h->a);
                if (t.collection) return L"";
                if (h->b >= 0 && h->b < (int)t.vis.size() && t.e[t.vis[h->b]].dir) { hp = h->a; hr = h->b; return RowPath(t, t.e[t.vis[h->b]]); }
                return t.sq.empty() ? pane(h->a) : L"";
            }
            case H_PANEL: return P[h->a].tabs.empty() || T(h->a).collection || !T(h->a).sq.empty() ? L"" : pane(h->a);
            case H_TABLIST: return L"";
            case H_TAB: { auto& tb = P[h->a].tabs[h->b]; return (tb.collection || tb.path == PC) ? L"" : tb.path; }
            case H_CRUMB: return h->s == PC ? L"" : h->s;
            case H_SIDE: if (h->s.empty() || h->s == PC) return L""; hs = h->s; return h->s;
        }
        return L"";
    }
    bool Bad(const wstring& tp) {  // dropping where the items already are, or a folder into itself
        return !EvaluateDropPolicy(tp, SrcPaths(), g_dragFrom, rightDrag).allowed;
    }
    void Drop_() { if (sh) { sh->DragLeave(); sh->Release(); sh = nullptr; } shPath.clear(); }
    void Clear() {
        Drop_();
        if (data) { data->Release(); data = nullptr; }
        rightDrag = false;
        extPaths.clear();
        bool had = g_dropPane >= 0 || !g_dropSide.empty();
        g_dropPane = -1; g_dropRow = -1; g_dropSide.clear();
        if (had && g_hwnd) { InvalidateRect(g_hwnd, nullptr, FALSE); UpdateWindow(g_hwnd); }
    }
    void Update(DWORD keys, POINTL pt, DWORD* eff) {
        const DWORD allowed = *eff;
        if (keys & MK_RBUTTON) rightDrag = true;
        int hp, hr; wstring hs;
        wstring tp = TargetAt(pt, hp, hr, hs);
        RightDropPolicy policy = EvaluateDropPolicy(tp, SrcPaths(), g_dragFrom, rightDrag);
        if (!policy.allowed || !IsDir(tp)) { tp.clear(); hp = -1; hr = -1; hs.clear(); }
        if (hp != g_dropPane || hr != g_dropRow || hs != g_dropSide) {
            g_dropPane = hp; g_dropRow = hr; g_dropSide = hs;
            if (g_hwnd) { InvalidateRect(g_hwnd, nullptr, FALSE); UpdateWindow(g_hwnd); }
        }
        if (tp != shPath || (!sh && !tp.empty())) {
            Drop_();
            if (!tp.empty() && data) {
                auto pl = Pidls({tp});
                IShellFolder* sf = nullptr;
                sh = (IDropTarget*)ItemsUI(pl, sf, IID_IDropTarget);
                if (sf) sf->Release();
                FreePidls(pl);
                shPath = tp;
                if (sh) { DWORD e = allowed; if (FAILED(sh->DragEnter(data, keys, pt, &e))) { sh->Release(); sh = nullptr; } else *eff = e; }
            }
        } else if (sh) { DWORD e = allowed; if (SUCCEEDED(sh->DragOver(keys, pt, &e))) *eff = e; }
        if (tp.empty()) *eff = DROPEFFECT_NONE;
        else if (rightDrag) {
            if (!SrcPaths().empty()) {
                if (policy.sameFolder) *eff = (allowed & DROPEFFECT_COPY) ? DROPEFFECT_COPY : DROPEFFECT_NONE;
                else if (*eff == DROPEFFECT_NONE) *eff = (allowed & DROPEFFECT_MOVE) ? DROPEFFECT_MOVE : (allowed & DROPEFFECT_COPY);
            } else if (!sh) *eff = DROPEFFECT_NONE;
        } else if (!sh) *eff = DROPEFFECT_NONE;
    }
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* d, DWORD keys, POINTL pt, DWORD* eff) override {
        Clear(); data = d; if (data) data->AddRef();
        rightDrag = ((keys & MK_RBUTTON) != 0) || g_dragRight;
        if (g_dragItems.empty()) extPaths = ExtractDropPaths(d);
        Update(keys, pt, eff); return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD keys, POINTL pt, DWORD* eff) override {
        if (keys & MK_RBUTTON) rightDrag = true;
        Update(keys, pt, eff); return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override { Clear(); return S_OK; }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* d, DWORD keys, POINTL pt, DWORD* eff) override {
        const bool isRight = rightDrag || ((keys & MK_RBUTTON) != 0) || g_dragRight;
        if (isRight) {
            int hp = -1, hr = -1; wstring hs;
            wstring tp = TargetAt(pt, hp, hr, hs);
            vector<wstring> src = !g_dragItems.empty() ? g_dragItems : (!extPaths.empty() ? extPaths : ExtractDropPaths(d));
            RightDropPolicy policy = EvaluateDropPolicy(tp, src, g_dragFrom, true);
            if (!policy.allowed || !IsDir(tp)) {
                *eff = DROPEFFECT_NONE;
                Clear();
                return S_OK;
            }
            if (hp != g_dropPane || hr != g_dropRow || hs != g_dropSide) {
                g_dropPane = hp; g_dropRow = hr; g_dropSide = hs;
                if (g_hwnd) { InvalidateRect(g_hwnd, nullptr, FALSE); UpdateWindow(g_hwnd); }
            }
            RightDropAction act = g_rightDropPrompt ? g_rightDropPrompt(pt, policy.canMove, policy.canCopy)
                                                    : ShowRightDropMenu(pt, policy.canMove, policy.canCopy);
            g_dropPane = -1; g_dropRow = -1; g_dropSide.clear();
            if (g_hwnd) { InvalidateRect(g_hwnd, nullptr, FALSE); UpdateWindow(g_hwnd); }
            if (act == RightDropAction::Cancel ||
                (act == RightDropAction::Move && !policy.canMove) ||
                (act == RightDropAction::Copy && !policy.canCopy)) {
                *eff = DROPEFFECT_NONE;
                Clear();
                return S_OK;
            }
            if (!src.empty()) {
                bool ok = ExecuteDropFileOp(act, src, tp, policy.sameFolder, g_dropSilentForTest);
                *eff = ok ? (act == RightDropAction::Move ? DROPEFFECT_MOVE : DROPEFFECT_COPY) : DROPEFFECT_NONE;
                Clear();
                if (g_hwnd) SetTimer(g_hwnd, 77, 900, nullptr);
                return S_OK;
            }
            if (!sh || tp != shPath) {
                Drop_();
                auto pl = Pidls({tp});
                IShellFolder* sf = nullptr;
                sh = (IDropTarget*)ItemsUI(pl, sf, IID_IDropTarget);
                if (sf) sf->Release();
                FreePidls(pl);
                shPath = tp;
                if (sh) {
                    DWORD e = DROPEFFECT_COPY | DROPEFFECT_MOVE;
                    if (FAILED(sh->DragEnter(d, MK_LBUTTON, pt, &e))) { sh->Release(); sh = nullptr; }
                }
            }
            if (sh) {
                const DWORD wanted = (act == RightDropAction::Move) ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
                const DWORD forcedKeys = (act == RightDropAction::Move) ? MK_SHIFT : MK_CONTROL;
                DWORD e = wanted;
                sh->DragOver(forcedKeys, pt, &e);
                e = wanted;
                sh->Drop(d, forcedKeys, pt, &e);
                *eff = e;
                sh->Release(); sh = nullptr; shPath.clear();
            } else {
                *eff = DROPEFFECT_NONE;
            }
            Clear();
            if (g_hwnd) SetTimer(g_hwnd, 77, 900, nullptr);
            return S_OK;
        }
        Update(keys, pt, eff);
        if (sh) { DWORD e = *eff; sh->Drop(d, keys, pt, &e); *eff = e; sh->Release(); sh = nullptr; shPath.clear(); }
        else *eff = DROPEFFECT_NONE;
        Clear();
        if (g_hwnd) SetTimer(g_hwnd, 77, 900, nullptr);  // show the moved / copied files
        return S_OK;
    }
};
static DropTgt g_dropTgt;


// ---- splash: assetsxp-splash.png is embedded as resource 2 and shown until the main window is up ----
static HWND g_splash = nullptr; static HBITMAP g_splashBmp = nullptr; static DWORD g_splashT0 = 0;
static void ShowSplash(HINSTANCE hi) {
    HRSRC rs = FindResourceW(hi, MAKEINTRESOURCEW(2), RT_RCDATA); if (!rs) return;
    HGLOBAL hg = LoadResource(hi, rs); void* data = hg ? LockResource(hg) : nullptr; if (!data) return;
    IWICImagingFactory* wic = Wic(); if (!wic) return;
    IWICStream* st = nullptr; IWICBitmapDecoder* dec = nullptr; IWICBitmapFrameDecode* fr = nullptr; IWICBitmapScaler* sc = nullptr; IWICFormatConverter* cv = nullptr;
    UINT dpi = GetDpiForSystem(), W = 880 * dpi / 96, H = 500 * dpi / 96;
    if (SUCCEEDED(wic->CreateStream(&st)) && SUCCEEDED(st->InitializeFromMemory((BYTE*)data, SizeofResource(hi, rs))) &&
        SUCCEEDED(wic->CreateDecoderFromStream(st, nullptr, WICDecodeMetadataCacheOnDemand, &dec)) && SUCCEEDED(dec->GetFrame(0, &fr)) &&
        SUCCEEDED(wic->CreateBitmapScaler(&sc)) && SUCCEEDED(sc->Initialize(fr, W, H, WICBitmapInterpolationModeFant)) &&
        SUCCEEDED(wic->CreateFormatConverter(&cv)) && SUCCEEDED(cv->Initialize(sc, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
        BITMAPINFO bi{}; bi.bmiHeader = {sizeof(BITMAPINFOHEADER), (LONG)W, -(LONG)H, 1, 32, BI_RGB};
        void* px = nullptr; g_splashBmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &px, nullptr, 0);
        if (g_splashBmp && FAILED(cv->CopyPixels(nullptr, W * 4, W * H * 4, (BYTE*)px))) { DeleteObject(g_splashBmp); g_splashBmp = nullptr; }
    }
    for (IUnknown* u : {(IUnknown*)cv, (IUnknown*)sc, (IUnknown*)fr, (IUnknown*)dec, (IUnknown*)st}) if (u) u->Release();
    if (!g_splashBmp) return;
    WNDCLASSEXW wc{sizeof wc}; wc.hInstance = hi; wc.lpszClassName = L"FXPSplash"; wc.hCursor = LoadCursorW(nullptr, IDC_WAIT);
    wc.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT {
        if (m == WM_PAINT) {
            PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps), mem = CreateCompatibleDC(dc);
            BITMAP b; GetObject(g_splashBmp, sizeof b, &b); SelectObject(mem, g_splashBmp);
            BitBlt(dc, 0, 0, b.bmWidth, b.bmHeight, mem, 0, 0, SRCCOPY); DeleteDC(mem); EndPaint(h, &ps); return 0;
        }
        return DefWindowProcW(h, m, w, l);
    };
    RegisterClassExW(&wc);
    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    g_splash = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"FXPSplash", L"FXP", WS_POPUP, wa.left + ((wa.right - wa.left) - (int)W) / 2, wa.top + ((wa.bottom - wa.top) - (int)H) / 2, W, H, nullptr, nullptr, hi, nullptr);
    ShowWindow(g_splash, SW_SHOWNOACTIVATE); UpdateWindow(g_splash); g_splashT0 = GetTickCount();
}
#include "compare.h"
#include "batchrename.h"

static void RunBatchRename(int pi) {
    const Tab& source = T(pi);
    auto names = BatchRenameNames(source);
    if (names.size() < 2) {
        MessageBoxW(g_hwnd, L"Select two or more files in one folder to batch rename them.", L"Batch rename", MB_OK | MB_ICONINFORMATION);
        return;
    }
    const int id = source.id;
    const wstring folder = source.path;
    if (!fxp_rename::Show(g_hwnd, folder, names)) return;
    for (auto& tab : P[pi].tabs) {
        if (tab.id == id && tab.path == folder) { Reload(tab); break; }
    }
}

// Change notifications for the folder shown in each panel (WM_APP + 30 carries the folder, see folderwatch.h).
static fxp::watch::Watcher g_watch;
static bool Watchable(const Tab& t) { return !t.collection && t.path != PC && t.sq.empty() && !IsSlow(t.path) && !fxp::zip::IsWithin(t.path); }
// Called on every paint: a new folder or tab always repaints, and an unchanged set costs one comparison.
static void SyncWatches() {
    vector<wstring> want;
    for (auto& pn : P) {
        if (pn.tabs.empty() || pn.mode == 4) continue;
        const Tab& t = pn.tabs[std::min(pn.cur, (int)pn.tabs.size() - 1)];
        if (Watchable(t)) want.push_back(t.path);
    }
    g_watch.Set(std::move(want));
}
// A watched folder changed: reload the panels showing it (big lists and folders being deleted from in the background).
static void OnFolderChanged(HWND h, const wstring& folder) {
    const ULONGLONG now = GetTickCount64();
    for (auto& pn : P) {
        if (pn.tabs.empty() || pn.mode == 4) continue;
        Tab& t = pn.tabs[std::min(pn.cur, (int)pn.tabs.size() - 1)];
        if (_wcsicmp(t.path.c_str(), folder.c_str()) || !Watchable(t) || t.loading || t.refreshing) continue;
        const bool deletingHere = IsPathAffectedByDelete(t.path, g_deleteJobs);
        if (deletingHere && now - t.lastAutoReloadMs < 2500) continue;
        t.lastAutoReloadMs = now;
        if (deletingHere || t.e.size() >= 1000) ReloadAsync(t);
        else { Reload(t); InvalidateRect(h, nullptr, FALSE); }
    }
}

static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto dip = [&](int v) { return v * 96.f / GetDpiForWindow(h); };
    switch (m) {
        case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h, &ps); Paint(); EndPaint(h, &ps); SyncWatches(); return 0; }
        case WM_APP + 30: {
            std::unique_ptr<wstring> folder((wstring*)l);
            OnFolderChanged(h, *folder);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_SIZE: if (g_rt) g_rt->Resize(D2D1::SizeU(LOWORD(l), HIWORD(l))); InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_DPICHANGED: {
            RECT* r = (RECT*)l;
            SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_SETCURSOR:
            if (LOWORD(l) == HTCLIENT) {
                POINT pt; GetCursorPos(&pt); ScreenToClient(h, &pt);
                if (g_dragDiv || g_dragCol >= 0 || std::fabs(dip(pt.x) - g_divX) <= 4) { SetCursor(LoadCursorW(nullptr, IDC_SIZEWE)); return TRUE; }
                { const Hit* gh = HitAt(dip(pt.x), dip(pt.y)); if (gh && gh->kind == H_COLSZ) { SetCursor(LoadCursorW(nullptr, IDC_SIZEWE)); return TRUE; } }
                if (g_pv && g_pvD.kind == 3) {  // 3D model: the preview is a rotate surface
                    const Hit* ph = HitAt(dip(pt.x), dip(pt.y));
                    if (g_dragMesh || (ph && ph->kind == H_PREVIEW)) { SetCursor(LoadCursorW(nullptr, IDC_SIZEALL)); return TRUE; }
                }
            }
            break;
        case WM_MOUSEMOVE:
            if (g_scrollPane >= 0) {
                Panel& p = P[g_scrollPane];
                float travel = p.ly1 - p.ly0 - p.thumbH;
                if (travel > 0) {
                    float fraction = std::clamp((dip(GET_Y_LPARAM(l)) - p.ly0 - g_thumbOffset) / travel, 0.f, 1.f);
                    ScrollToRow(g_scrollPane, (int)std::lround(fraction * MaxScrollRow(T(g_scrollPane), p)));
                    InvalidateRect(h, nullptr, FALSE);
                }
                return 0;
            }
            if (g_pend) {
                POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                const bool right = g_pendR;
                if (!(w & (right ? MK_RBUTTON : MK_LBUTTON))) { g_pend = false; g_pendR = false; ReleaseCapture(); }
                else if (abs(pt.x - g_pendPt.x) > GetSystemMetrics(SM_CXDRAG) || abs(pt.y - g_pendPt.y) > GetSystemMetrics(SM_CYDRAG)) {
                    g_pend = false; g_pendR = false; g_deferRow = -1; ReleaseCapture();
                    StartFileDrag(g_pendPi, g_pendRow, right);
                    return 0;
                }
            }
            if (g_band.on) {
                if (!(w & MK_LBUTTON)) { g_band.on = false; ReleaseCapture(); }
                else {
                    g_band.x1 = dip(GET_X_LPARAM(l)); g_band.y1 = dip(GET_Y_LPARAM(l));
                    Tab& bt = T(g_band.pane);
                    float bl = std::min(g_band.x0, g_band.x1), br = std::max(g_band.x0, g_band.x1), btp = std::min(g_band.y0, g_band.y1), bb = std::max(g_band.y0, g_band.y1);
                    std::set<wstring> s = g_band.base; int last = -1;
                    for (auto& hh : g_hits)
                        if (hh.kind == H_ROW && hh.a == g_band.pane && hh.b < (int)bt.vis.size() && hh.r.left < br && hh.r.right > bl && hh.r.top < bb && hh.r.bottom > btp) { s.insert(bt.e[bt.vis[hh.b]].name); last = hh.b; }
                    bt.msel = s; bt.nosel = s.empty();
                    if (last >= 0) bt.sel = bt.anchor = last;
                    InvalidateRect(h, nullptr, FALSE);
                }
                return 0;
            }
            if (g_dragMesh && GetCapture() == h) MoveMesh(h, l);
            if (g_dragCol >= 0) {
                ColW(g_dragPane, g_dragCol) = std::clamp(g_dragW0 + g_dragX0 - dip(GET_X_LPARAM(l)), 30.f, 400.f);
                InvalidateRect(h, nullptr, FALSE);
            }
            if (g_dragDiv) {
                RECT rc; GetClientRect(h, &rc);
                float avail = dip(rc.right) - SBW;
                if (avail > 0) g_split = std::clamp((dip(GET_X_LPARAM(l)) - SBW) / avail, 0.f, 1.f);
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP:
            if (g_scrollPane >= 0) {
                int pi = g_scrollPane;
                ReleaseCapture();
                FocusScrolledPanel(pi);
                return 0;
            }
            if (g_pend) {
                g_pend = false; g_pendR = false; ReleaseCapture();
                if (g_deferRow >= 0) { SelectOnly(T(g_deferPi), g_deferRow); g_deferRow = -1; SyncPreview(); InvalidateRect(h, nullptr, FALSE); }  // click without a drag: select just that row
            }
            if (g_band.on) { g_band.on = false; ReleaseCapture(); InvalidateRect(h, nullptr, FALSE); }
            if (g_dragDiv) { g_dragDiv = false; ReleaseCapture(); SaveSettings(); InvalidateRect(h, nullptr, FALSE); }
            if (g_dragCol >= 0) { g_dragCol = -1; ReleaseCapture(); SaveSettings(); InvalidateRect(h, nullptr, FALSE); }
            if (g_dragMesh) { g_dragMesh = false; ReleaseCapture(); g_meshDirty = true; InvalidateRect(h, nullptr, FALSE); }  // redraw with every triangle
            return 0;
        case WM_CAPTURECHANGED: g_scrollPane = -1; g_dragDiv = false; g_dragMesh = false; g_dragCol = -1; g_band.on = false; g_pend = false; g_pendR = false; g_deferRow = -1; return 0;
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: {
            const Hit* gh = HitAt(dip(GET_X_LPARAM(l)), dip(GET_Y_LPARAM(l)));
            if (!g_cp && gh && gh->kind == H_SCROLL) {
                int pi = gh->a;
                Panel& p = P[pi];
                float y = dip(GET_Y_LPARAM(l));
                if (y >= p.thumbY && y < p.thumbY + p.thumbH) {
                    g_scrollPane = pi;
                    g_thumbOffset = y - p.thumbY;
                    SetCapture(h);
                } else {
                    ScrollToRow(pi, T(pi).top / p.cols + (y < p.thumbY ? -p.rows : p.rows));
                    FocusScrolledPanel(pi);
                }
                InvalidateRect(h, nullptr, FALSE);
                return 0;
            }
            if (gh && gh->kind == H_COLSZ) {
                if (m == WM_LBUTTONDBLCLK) { ColW(gh->a, gh->b) = ColDef(gh->b); SaveSettings(); }
                else { g_dragCol = gh->b; g_dragPane = gh->a; g_dragX0 = dip(GET_X_LPARAM(l)); g_dragW0 = ColW(gh->a, gh->b); SetCapture(h); }
                InvalidateRect(h, nullptr, FALSE); return 0;
            }
        }
            if (std::fabs(dip(GET_X_LPARAM(l)) - g_divX) <= 4) {  // grab the divider; double-click puts it back in the middle
                if (m == WM_LBUTTONDBLCLK) { g_split = 0.5f; SaveSettings(); } else { g_dragDiv = true; SetCapture(h); }
                InvalidateRect(h, nullptr, FALSE); return 0;
            }
            if (g_pv && g_pvD.kind == 3) {  // drag a 3D model to rotate it; double-click resets the view
                const Hit* ph = HitAt(dip(GET_X_LPARAM(l)), dip(GET_Y_LPARAM(l)));
                if (ph && ph->kind == H_PREVIEW) {
                    BeginMeshDrag(h, l, m == WM_LBUTTONDBLCLK); return 0;
                }
            }
            OnClick(dip(GET_X_LPARAM(l)), dip(GET_Y_LPARAM(l)), m == WM_LBUTTONDBLCLK);
            if (m == WM_LBUTTONDOWN) {
                const Hit* rh = HitAt(dip(GET_X_LPARAM(l)), dip(GET_Y_LPARAM(l)));
                if (rh && rh->kind == H_ROW && IsSel(T(rh->a), rh->b)) {
                    g_pend = true; g_pendR = false; g_pendPt = {GET_X_LPARAM(l), GET_Y_LPARAM(l)}; g_pendPi = rh->a; g_pendRow = rh->b;
                    SetCapture(h);
                } else if (rh && rh->kind == H_PANEL) {  // blank space in a list: rubber-band selection
                    float bx = dip(GET_X_LPARAM(l)), by = dip(GET_Y_LPARAM(l));
                    if (by >= P[rh->a].ly0 && by < P[rh->a].ly1) {
                        Tab& bt = T(rh->a);
                        g_band.on = true; g_band.pane = rh->a; g_band.x0 = g_band.x1 = bx; g_band.y0 = g_band.y1 = by;
                        g_band.base.clear();
                        if (GetKeyState(VK_CONTROL) < 0 && !bt.nosel) {
                            if (bt.msel.empty() && bt.sel < (int)bt.vis.size()) g_band.base.insert(bt.e[bt.vis[bt.sel]].name);
                            else g_band.base = bt.msel;
                        }
                        SetCapture(h);
                    }
                }
            }
            SyncPreview();
            InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_RBUTTONDOWN: {  // right-drag a row: FXP shows a Move / Copy popup menu on drop
            if (g_cp) return 0;
            const Hit* rh = HitAt(dip(GET_X_LPARAM(l)), dip(GET_Y_LPARAM(l)));
            if (rh && rh->kind == H_ROW && !g_pend) {
                Tab& rt = T(rh->a);
                if (rh->b >= 0 && rh->b < (int)rt.vis.size()) {
                    g_act = rh->a;
                    if (!IsSel(rt, rh->b)) { SelectOnly(rt, rh->b); SyncPreview(); InvalidateRect(h, nullptr, FALSE); }
                    if (!rt.collection && rt.path != PC) {
                        g_pend = g_pendR = true; g_pendPt = {GET_X_LPARAM(l), GET_Y_LPARAM(l)}; g_pendPi = rh->a; g_pendRow = rh->b; g_deferRow = -1;
                        SetCapture(h);
                    }
                }
            }
            return 0;
        }
        case WM_RBUTTONUP: {
            if (g_pend && g_pendR) { g_pend = g_pendR = false; ReleaseCapture(); }
            const Hit* hh = HitAt(dip(GET_X_LPARAM(l)), dip(GET_Y_LPARAM(l)));
            if (hh && (hh->kind == H_HEADER || hh->kind == H_TYPEFILT)) {
                POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)}; ClientToScreen(h, &pt);
                ColumnsMenu(pt);
                InvalidateRect(h, nullptr, FALSE);
            } else if (hh && hh->kind == H_SIDE) {  // a drive or sidebar folder: plugins only
                wstring sp = hh->s;
                if (sp != PC && sp != L"\\\\" && IsDir(sp)) {
                    auto pl = LoadPlugins();
                    if (!pl.empty()) {
                        POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)}; ClientToScreen(h, &pt);
                        HMENU pm = CreatePopupMenu();
                        for (size_t i = 0; i < pl.size() && i < 80; i++) AppendMenuW(pm, MF_STRING, 10 + i, pl[i].name.c_str());
                        SetForegroundWindow(h);
                        int c = TrackPopupMenu(pm, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, h, nullptr);
                        DestroyMenu(pm);
                        if (c >= 10 && c - 10 < (int)pl.size()) RunPlugin(pl[c - 10], sp);
                    }
                }
            } else if (hh && hh->kind == H_ROW) {
                g_act = hh->a;
                POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)}; ClientToScreen(h, &pt);
                ShowContextMenu(hh->a, hh->b, pt);
                SyncPreview();
                InvalidateRect(h, nullptr, FALSE);
            } else if (hh && hh->kind == H_PANEL && dip(GET_Y_LPARAM(l)) >= P[hh->a].ly0 && dip(GET_Y_LPARAM(l)) < P[hh->a].ly1) {
                g_act = hh->a;
                POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)}; ClientToScreen(h, &pt);
                ShowBackgroundMenu(hh->a, pt);
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        }
        case WM_TIMER:
            if (w == FINDIT_DEBOUNCE_TIMER) { DispatchFindItQuery(); InvalidateRect(h, nullptr, FALSE); return 0; }
            if (w == 79) { KillTimer(h, 79); if (g_splash) { DestroyWindow(g_splash); g_splash = nullptr; } return 0; }
            if (w == 77) {
                KillTimer(h, 77);
                for (auto& pn : P) for (auto& t : pn.tabs) {
                    if (IsPathAffectedByDelete(t.path, g_deleteJobs) || t.e.size() >= 1000) ReloadAsync(t);
                    else Reload(t);
                }
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        case WM_INITMENUPOPUP: case WM_DRAWITEM: case WM_MEASUREITEM: case WM_MENUCHAR:
            if (g_cm3) { LRESULT r = 0; if (SUCCEEDED(g_cm3->HandleMenuMsg2(m, w, l, &r))) return r; }
            else if (g_cm2 && SUCCEEDED(g_cm2->HandleMenuMsg(m, w, l))) return 0;
            break;
        case WM_MOUSEWHEEL: {
            if (HandleFindItWheel(GET_WHEEL_DELTA_WPARAM(w))) { InvalidateRect(h, nullptr, FALSE); return 0; }
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)}; ScreenToClient(h, &pt);
            RECT rc; GetClientRect(h, &rc);
            float x = dip(pt.x);
            if (!g_cp && x >= SBW && dip(pt.y) >= 0 && dip(pt.y) < TABH) {
                int pi = g_dual ? (x > g_divX ? 1 : 0) : g_only;
                Panel& pane = P[pi];
                pane.tabWheel += GET_WHEEL_DELTA_WPARAM(w);
                pane.cur = std::clamp(pane.cur - pane.tabWheel / WHEEL_DELTA,
                                      0, (int)pane.tabs.size() - 1);
                pane.tabWheel %= WHEEL_DELTA;
                g_act = pi;
                InvalidateRect(h, nullptr, FALSE);
                return 0;
            }
            if (x < SBW) {  // sidebar list
                g_sideScroll -= GET_WHEEL_DELTA_WPARAM(w) / (float)WHEEL_DELTA * 60;
                InvalidateRect(h, nullptr, FALSE); return 0;
            }
            if (g_pv && (g_pvD.kind == 3 || g_pvD.pages > 1)) {
                const Hit* ph = HitAt(x, dip(pt.y));
                if (ph && ph->kind == H_PREVIEW) {
                    PreviewWheel(GET_WHEEL_DELTA_WPARAM(w)); InvalidateRect(h, nullptr, FALSE); return 0;
                }
            }
            if (g_cp && x > SBW) { g_cpScroll -= GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA; InvalidateRect(h, nullptr, FALSE); return 0; }
            if (x > SBW) {
                int pi = g_dual ? (x > g_divX ? 1 : 0) : g_only;
                Tab& t = T(pi);
                Panel& wp = P[pi];  // the panel under the cursor, with its own view geometry
                wp.wheelRemainder += GET_WHEEL_DELTA_WPARAM(w);
                int steps = wp.wheelRemainder / WHEEL_DELTA;
                wp.wheelRemainder %= WHEEL_DELTA;
                if (steps) ScrollToRow(pi, t.top / wp.cols - steps * (wp.view ? 1 : 3));
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        }
        case WM_SYSKEYDOWN: case WM_KEYDOWN:
            if (OnKey(w)) { SyncPreview(); InvalidateRect(h, nullptr, FALSE); return 0; }
            break;
        case WM_CHAR: OnChar((wchar_t)w); SyncPreview(); InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_APP + 22: {
            std::unique_ptr<BrowseRequest> request(reinterpret_cast<BrowseRequest*>(l));
            ShowBrowseResult(*request);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_APP + 9: InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_APP + 11: ApplyAi((fxp::ai::Result*)l); InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_APP + 5: ApplyPreview((PvMsg*)l); InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_APP + 1: ApplyCount((CountMsg*)l); InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_APP + 40: ApplyProps((PropMsg*)l); InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_APP + 2: {
            auto* d = (Drive*)l;
            for (auto& x : g_drives) if (x.letter == d->letter) x = *d;
            delete d;
            Repaint(); return 0;
        }
        case WM_COPYDATA: {
            auto* cds = (COPYDATASTRUCT*)l;
            if (cds && cds->dwData == 0x46585021 && cds->lpData && cds->cbData >= sizeof(wchar_t)) {
                wstring p((const wchar_t*)cds->lpData, cds->cbData / sizeof(wchar_t) - 1);
                if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
                auto resolved = fxp::address::Resolve(p);
                if (resolved.kind == fxp::address::Kind::ThisPC || resolved.kind == fxp::address::Kind::Folder) NewTab(g_act, resolved.path);
                else if (p == PC || IsDir(p) || fxp::zip::IsFolder(p)) NewTab(g_act, p);
                SetForegroundWindow(h);
                InvalidateRect(h, nullptr, FALSE);
            }
            return TRUE;
        }
        case WM_APP + 4: ApplyEnum((EnumMsg*)l); InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_APP + 10: ApplySearch((SearchMsg*)l); InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_FINDIT_EVENT: OnFindItEvent(w); InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_APP + 23: ApplyDeleteDone((DeleteDoneMsg*)l); return 0;
        case WM_APP + 24: ReloadAllTabs(); return 0;
        case WM_CLOSE:
            if ((g_bgDeleteCount.load() > 0 || g_bgTransferCount.load() > 0) &&
                MessageBoxW(h, L"File operations are still running in the background. Close FXP and cancel them?", L"FXP", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
                return 0;
            DestroyWindow(h);
            return 0;
        case WM_DESTROY: g_findit.Stop(); g_watch.Stop(); RevokeDragDrop(h); SaveLast(); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

// One thread per drive, so a dead share only leaves its own row blank instead of stalling the list.
static void ScanDrives(HWND hw) {
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; i++) {
        if (!(mask & (1u << i))) continue;
        wchar_t root[] = {(wchar_t)(L'A' + i), L':', L'\\', 0};
        UINT ty = GetDriveTypeW(root);
        if (ty != DRIVE_FIXED && ty != DRIVE_REMOTE && ty != DRIVE_REMOVABLE) continue;
        g_drives.push_back(Drive{root[0], L"…", L"", 0, 0, false});
        std::thread([hw, root0 = root[0], ty] {
            wchar_t root[] = {root0, L':', L'\\', 0};
            Drive d{root0, L"", L"", 0, 0, false};
            wchar_t lab[MAX_PATH] = {};
            GetVolumeInformationW(root, lab, MAX_PATH, nullptr, nullptr, nullptr, nullptr, 0);
            d.label = lab;
            if (ty == DRIVE_REMOTE) {
                wchar_t nm[MAX_PATH]; DWORD len = MAX_PATH; wchar_t loc[] = {root[0], L':', 0};
                if (WNetGetConnectionW(loc, nm, &len) == NO_ERROR) d.net = nm;
                if (d.label.empty()) d.label = d.net;
            }
            if (d.label.empty()) d.label = L"Local Disk";
            ULARGE_INTEGER fr, tot, tf;
            if (GetDiskFreeSpaceExW(root, &fr, &tot, &tf) && tot.QuadPart) {
                d.ok = true; d.freeB = fr.QuadPart; d.pct = 1.0 - (double)fr.QuadPart / (double)tot.QuadPart;
            }
            auto* m = new Drive(d);
            if (!PostMessageW(hw, WM_APP + 2, 0, (LPARAM)m)) delete m;
        }).detach();
    }
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR cmd, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    OleInitialize(nullptr);  // STA plus the OLE drag-and-drop machinery
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g_d2d);
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&g_dw);
    LoadSettings();
    MakeFonts();
    {   // FXP.exe --make-icon <image> <out.ico> [0|1|2]: the icon creator without the window
        int ac = 0; wchar_t** av = CommandLineToArgvW(GetCommandLineW(), &ac);
        if (av && ac >= 4 && wstring(av[1]) == L"--make-icon") {
            g_crStyle = ac > 4 ? _wtoi(av[4]) : 1;
            return LoadCrImage(av[2]) && SaveCrIco(av[3]) ? 0 : 1;
        }
    }

    if (cmd && *cmd) {  // a folder was passed (Explorer replacement): hand it to the running FXP as a new tab
        if (HWND other = FindWindowW(L"FXPWindow", nullptr)) {
            wstring a = cmd; a.erase(std::remove(a.begin(), a.end(), L'"'), a.end());
            COPYDATASTRUCT cds{0x46585021, (DWORD)((a.size() + 1) * sizeof(wchar_t)), a.data()};
            AllowSetForegroundWindow(ASFW_ANY);
            SendMessageW(other, WM_COPYDATA, 0, (LPARAM)&cds);
            return 0;
        }
    }
    WNDCLASSEXW wc{sizeof wc};
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = Proc; wc.hInstance = hi;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = (HICON)LoadImageW(hi, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    wc.hIconSm = (HICON)LoadImageW(hi, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    wc.lpszClassName = L"FXPWindow";
    RegisterClassExW(&wc);
    wc.lpfnWndProc = FloatPreviewProc; wc.lpszClassName = L"FXPPreview";
    RegisterClassExW(&wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = PrefsProc; wc.lpszClassName = L"FXPPrefs";
    RegisterClassExW(&wc);
    ShowSplash(hi);
    g_hwnd = CreateWindowExW(0, L"FXPWindow", L"FXP", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1500, 900, nullptr, nullptr, hi, nullptr);
    ApplyChrome(g_hwnd);

    wstring home = Known(FOLDERID_Profile), dl = Known(FOLDERID_Downloads);
    struct { int s; const wchar_t* n; const KNOWNFOLDERID* id; } qa[] = {
        {0, L"Desktop", &FOLDERID_Desktop}, {0, L"Documents", &FOLDERID_Documents}, {0, L"Downloads", &FOLDERID_Downloads},
        {0, L"Pictures", &FOLDERID_Pictures}, {0, L"Videos", &FOLDERID_Videos}, {0, L"Music", &FOLDERID_Music},
        {3, L"Home", &FOLDERID_Profile}, {3, L"AppData", &FOLDERID_RoamingAppData}};
    g_side.push_back({0, L"This PC", PC});
    g_side.push_back({0, L"Network", L"\\\\"});
    for (auto& q : qa) g_side.push_back({q.s, q.n, Known(*q.id)});
    { WIN32_FIND_DATAW fd;  // every OneDrive account, labeled with its own folder name ("OneDrive - Organization")
      HANDLE fh = FindFirstFileW((home + L"\\OneDrive*").c_str(), &fd);
      if (fh != INVALID_HANDLE_VALUE) {
          do if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) g_side.push_back({1, fd.cFileName, Join(home, fd.cFileName)});
          while (FindNextFileW(fh, &fd));
          FindClose(fh);
      } }
    wchar_t cwd[MAX_PATH]; GetCurrentDirectoryW(MAX_PATH, cwd);
    {
        wchar_t winDir[MAX_PATH]; GetWindowsDirectoryW(winDir, MAX_PATH);
        wstring cw = cwd, wd = winDir;
        if (_wcsnicmp(cw.c_str(), wd.c_str(), wd.size()) != 0)
            g_side.push_back({1, PathFindFileNameW(cwd), cwd});
    }
    wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
    g_side.push_back({3, L"Temp", Norm(tmp)});
    if (GetPrivateProfileIntW(L"FXP", L"bmset", 0, IniPath().c_str())) {
        g_side.erase(std::remove_if(g_side.begin(), g_side.end(), [](const SItem& s) { return s.sec == 1; }), g_side.end());
        for (auto& p : ValidDirs(IniStr(L"bm"))) {
            wstring n = PathFindFileNameW(p.c_str());
            g_side.push_back({1, n.empty() || n == L"\\" ? p : n, p});
        }
    }

    wstring arg = cmd ? cmd : L"";  // optional start folder: FXP.exe "D:\some folder"
    arg.erase(std::remove(arg.begin(), arg.end(), L'"'), arg.end());
    while (!arg.empty() && (arg.front() == L' ' || arg.front() == L'\t')) arg.erase(0, 1);
    while (!arg.empty() && (arg.back() == L' ' || arg.back() == L'\t')) arg.pop_back();
    if (!arg.empty()) {
        auto resolved = fxp::address::Resolve(arg);
        if (resolved.kind == fxp::address::Kind::ThisPC || resolved.kind == fxp::address::Kind::Folder) arg = resolved.path;
    }
    for (int i = 0; i < 2; i++) {
        vector<wstring> v = ValidDirs(IniStr(g_startMode ? (i ? L"startR" : L"startL") : (i ? L"lastR" : L"lastL")));
        if (i == 0 && !arg.empty() && (arg == PC || IsDir(arg) || fxp::zip::IsFolder(arg))) v = {arg};
        if (v.empty()) v.push_back(i ? (IsDir(dl) ? dl : home) : home);
        for (auto& p : v) NewTab(i, p);
        int cur = g_startMode ? 0 : (int)GetPrivateProfileIntW(L"FXP", i ? L"curR" : L"curL", 0, IniPath().c_str());
        P[i].cur = std::clamp(cur, 0, (int)P[i].tabs.size() - 1);
    }
    ScanDrives(g_hwnd);
    RegisterDragDrop(g_hwnd, &g_dropTgt);
    g_watch.Start(g_hwnd, WM_APP + 30);
    EnsureFindItStarted();  // the open folders report their own changes (folderwatch.h)
    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);
    if (g_splash) { DWORD el = GetTickCount() - g_splashT0; SetTimer(g_hwnd, 79, el >= 1500 ? 10 : 1500 - el, nullptr); }  // keep the splash up for at least 1.5 s
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    return 0;
}
