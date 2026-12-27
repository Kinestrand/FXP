#include "../src/main.cpp"
#include <cassert>

int main() {
    OleInitialize(nullptr);
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g_d2d);
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&g_dw);
    MakeFonts();
    g_hwnd = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 900, 600, nullptr, nullptr, nullptr, nullptr);
    assert(g_hwnd && EnsureRT(g_hwnd, g_rt, g_br));
    auto& pane = P[0];
    for (bool dual : {true, false}) {
        g_dual = dual;
        pane.tabs.resize(5);
        for (auto& t : pane.tabs) t.path = PC;
        pane.cur = 4;
        auto check = [&](float width, int expected, bool all) {
            g_hits.clear();
            g_rt->BeginDraw();
            DrawPanel(0, 0, width, 600);
            assert(SUCCEEDED(g_rt->EndDraw()));
            int tabs = 0, menus = 0, plus = 0;
            for (auto& hit : g_hits) {
                tabs += hit.kind == H_TAB;
                menus += hit.kind == H_TABLIST;
                plus += hit.kind == H_NEWTAB;
            }
            assert(tabs == expected && menus == int(all) && plus == 1);
            assert(pane.firstTab <= pane.cur && pane.cur < pane.firstTab + tabs);
        };
        auto closeActive = [&]() {
            for (auto hit : g_hits) if (hit.kind == H_CLOSE && hit.b == pane.cur) {
                OnClick(hit.r.left + 4, hit.r.top + 5, false);
                return;
            }
            assert(false);
        };
        float fit = 4 * 158.f + (dual ? 38.f : 72.f);
        check(fit, 3, true);
        closeActive();
        check(fit, 4, false);
        check(fit - 1, 3, true);
        check(fit + 1, 4, false);
        for (int i = 3; i >= 1; --i) {
            closeActive();
            check(fit, i, false);
        }
        check(170, 1, false);
    }
    puts("Tab strip close and resize passed");
}

