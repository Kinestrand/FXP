// Offline checks for type-to-select: the matching rules (typeahead.h) and the file list wiring in main.cpp.
#include "../src/main.cpp"
#include <cassert>
#include <cstdio>

using fxp::TypeAhead;
using fxp::TypeAheadFeed;
using Names = std::vector<std::wstring>;

static int Type(TypeAhead& ta, const Names& n, int cur, const wchar_t* text, uint64_t t0, uint64_t gap = 100) {
    int at = cur;
    for (const wchar_t* c = text; *c; ++c, t0 += gap) {
        int hit = TypeAheadFeed(ta, n, at, *c, t0);
        if (hit >= 0) at = hit;
    }
    return at;
}

static void Rules() {
    Names n = {L"Alpha", L"archive.zip", L"Beta", L"readme.txt", L"report.pdf", L"Report2.doc", L"zeta"};
    TypeAhead ta;
    // one letter, case-insensitive, from the top
    assert(TypeAheadFeed(ta, n, 0, L'b', 1000) == 2);
    assert(TypeAheadFeed(ta, n, 0, L'B', 5000) == 2);
    ta.Reset();
    // a fresh letter starts after the current item, then wraps back to the first match
    assert(TypeAheadFeed(ta, n, 0, L'a', 0) == 1);
    ta.Reset();
    assert(TypeAheadFeed(ta, n, 1, L'a', 0) == 0);
    ta.Reset();
    // repeated same letter cycles: r -> readme, rr -> report.pdf, rrr -> Report2.doc, rrrr -> readme
    assert(Type(ta, n, 0, L"r", 0) == 3);
    ta.Reset();
    assert(Type(ta, n, 0, L"rr", 0) == 4);
    ta.Reset();
    assert(Type(ta, n, 0, L"rrr", 0) == 5);
    ta.Reset();
    assert(Type(ta, n, 0, L"rrrr", 0) == 3);
    ta.Reset();
    // prefixes: "re" stays on readme, "rep" goes to report.pdf, "report2" to Report2.doc
    assert(Type(ta, n, 0, L"re", 0) == 3);
    ta.Reset();
    assert(Type(ta, n, 0, L"rep", 0) == 4);
    ta.Reset();
    assert(Type(ta, n, 0, L"report2", 0) == 5);
    ta.Reset();
    // a pause of more than a second starts over: "r", pause, "e" means a fresh "e" search, and nothing starts with e
    int at = Type(ta, n, 0, L"r", 0);
    assert(at == 3);
    assert(TypeAheadFeed(ta, n, at, L'e', 5000) == -1);
    ta.Reset();
    // within a second keeps building
    at = Type(ta, n, 0, L"r", 0);
    assert(TypeAheadFeed(ta, n, at, L'e', 900) == 3);
    assert(TypeAheadFeed(ta, n, 3, L'p', 1800) == 4);  // 900 ms after the previous key, still the same word
    // space is part of the name while typing
    Names s = {L"my file", L"my_file", L"myth"};
    ta.Reset();
    assert(Type(ta, s, 2, L"my ", 0) == 0);
    // no match keeps the selection and reports -1
    ta.Reset();
    assert(TypeAheadFeed(ta, n, 2, L'q', 0) == -1);
    // empty list
    assert(TypeAheadFeed(ta, Names{}, 0, L'a', 0) == -1);
    // nothing selected yet (-1): the first match from the top is chosen
    ta.Reset();
    assert(TypeAheadFeed(ta, n, -1, L'a', 0) == 0);
    // non-ASCII letters fold too
    Names u = {L"Éclair", L"zebra"};
    ta.Reset();
    assert(TypeAheadFeed(ta, u, 1, L'\u00e9', 0) == 0);
    puts("rules ok");
}

static void List() {
    P[0].tabs.emplace_back();
    g_act = 0;
    Tab& tab = T(0);
    for (auto nm : {L"Documents", L"Downloads", L"notes.txt", L"Pictures", L"photo.png", L"report.pdf"}) {
        Entry e; e.name = nm; e.dir = (nm[0] == L'D' || nm[0] == L'P') && !wcschr(nm, L'.'); tab.e.push_back(e);
    }
    tab.vis = {0, 1, 2, 3, 4, 5};  // in this order
    tab.sel = 0; tab.anchor = 0; tab.msel.clear(); tab.nosel = false;
    g_typeAhead.Reset();
    uint64_t t = 100000;
    TypeToSelect(0, L'n', t);
    assert(tab.sel == 2 && tab.msel.empty() && !tab.nosel && tab.revealSelection);
    TypeToSelect(0, L'p', t += 2000);  assert(tab.sel == 3);   // Pictures
    TypeToSelect(0, L'p', t += 200);   assert(tab.sel == 4);   // photo.png (repeat cycles)
    TypeToSelect(0, L'p', t += 200);   assert(tab.sel == 3);   // back to Pictures
    TypeToSelect(0, L'r', t += 2000);  assert(tab.sel == 5);
    TypeToSelect(0, L'd', t += 2000);  assert(tab.sel == 0);   // wraps around to Documents
    TypeToSelect(0, L'o', t += 200);   assert(tab.sel == 0);   // "do" still Documents
    TypeToSelect(0, L'w', t += 200);   assert(tab.sel == 1);   // "dow" Downloads
    // a multi-selection collapses to the one jumped to, like arrow keys do
    tab.msel = {L"Documents", L"notes.txt"}; tab.nosel = false;
    TypeToSelect(0, L'r', t += 2000);  assert(tab.sel == 5 && tab.msel.empty());
    // a filtered list only searches what is shown
    tab.vis = {2, 4};
    tab.sel = 0;
    TypeToSelect(0, L'p', t += 2000);  assert(tab.sel == 1);
    TypeToSelect(0, L'd', t += 2000);  assert(tab.sel == 1);   // no D item is shown: stays put
    // collections list file names only, so match the leaf of the stored path
    tab.collection = true;
    tab.e.clear(); tab.vis.clear();
    for (auto nm : {L"C:\\work\\zed.txt", L"D:\\other\\alpha.txt"}) { Entry e; e.name = nm; tab.e.push_back(e); tab.vis.push_back((int)tab.e.size() - 1); }
    tab.sel = 0;
    TypeToSelect(0, L'a', t += 2000);  assert(tab.sel == 1);
    TypeToSelect(0, L'c', t += 2000);  assert(tab.sel == 1);   // "C:\work" is not a name, so no jump
    tab.collection = false;
    puts("list ok");
}

// Keys through the real OnChar: j, k, G and c are now ordinary letters, / still opens the filter, Ctrl blocks typing.
static void Keys() {
    Tab& tab = T(0);
    tab.collection = false;
    tab.e.clear(); tab.vis.clear();
    for (auto nm : {L"alpha", L"jazz", L"kilo", L"Gamma", L"charlie"}) { Entry e; e.name = nm; tab.e.push_back(e); tab.vis.push_back((int)tab.e.size() - 1); }
    tab.sel = 0; tab.nosel = false; P[0].mode = 0; g_cp = false; g_sideFocus = false;
    g_typeAhead.Reset();
    OnChar(L'j'); assert(tab.sel == 1);
    Sleep(1100); OnChar(L'k'); assert(tab.sel == 2);
    Sleep(1100); OnChar(L'G'); assert(tab.sel == 3);
    Sleep(1100); OnChar(L'c'); assert(tab.sel == 4 && !g_cp);
    Sleep(1100); OnChar(L'/'); assert(P[0].mode == 2); P[0].mode = 0;
    // typing in a text box never jumps
    P[0].mode = 4; P[0].edit = L""; P[0].car = 0; P[0].sel = false; tab.sel = 4;
    Sleep(1100); OnChar(L'a'); assert(tab.sel == 4 && P[0].edit == L"a");
    P[0].mode = 0; tab.sel = 4;
    puts("keys ok");
}

int main() {
    Rules();
    List();
    Keys();
    puts("ALL TYPEAHEAD TESTS PASSED");
    return 0;
}
