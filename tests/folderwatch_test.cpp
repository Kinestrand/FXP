// Checks fxp::watch::Watcher: a new file, a grown file, a deleted file and a renamed file each reach the window,
// a burst of 500 new files arrives as a few messages rather than 500, and an unwatched folder stays quiet.
#include "../src/folderwatch.h"
#pragma comment(lib, "user32.lib")
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
static int fails = 0;
#define CHECK(c, what) do { if (!(c)) { ++fails; std::printf("FAIL: %s\n", what); } else std::printf("ok: %s\n", what); } while (0)

static const UINT kMsg = WM_APP + 30;

// Messages for `dir` arriving within `ms`.
static int Pump(HWND w, const std::wstring& dir, DWORD ms) {
    int n = 0;
    ULONGLONG end = GetTickCount64() + ms;
    while (GetTickCount64() < end) {
        MSG m;
        while (PeekMessageW(&m, w, kMsg, kMsg, PM_REMOVE)) {
            auto* s = (std::wstring*)m.lParam;
            if (!_wcsicmp(s->c_str(), dir.c_str())) ++n;
            delete s;
        }
        Sleep(20);
    }
    return n;
}

int main() {
    fs::path root = fs::temp_directory_path() / L"fxp_watch_test";
    fs::remove_all(root);
    fs::create_directories(root / L"a");
    fs::create_directories(root / L"b");
    const std::wstring a = (root / L"a").wstring(), b = (root / L"b").wstring();
    HWND w = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);

    {
        fxp::watch::Watcher wt;
        wt.Start(w, kMsg);
        wt.Set({a});
        Sleep(200);  // let the thread open its handle

        { std::ofstream(root / L"a" / L"new.txt") << "x"; }
        CHECK(Pump(w, a, 800) >= 1, "new file is reported");

        { std::ofstream f(root / L"a" / L"new.txt", std::ios::app); f << std::string(5000, 'y'); }
        CHECK(Pump(w, a, 800) >= 1, "grown file is reported");

        fs::rename(root / L"a" / L"new.txt", root / L"a" / L"renamed.txt");
        CHECK(Pump(w, a, 800) >= 1, "rename is reported");

        fs::remove(root / L"a" / L"renamed.txt");
        CHECK(Pump(w, a, 800) >= 1, "delete is reported");

        for (int i = 0; i < 500; ++i) std::ofstream(root / L"a" / (L"f" + std::to_wstring(i))) << i;
        int burst = Pump(w, a, 1500);
        std::printf("   500 files -> %d message(s)\n", burst);
        CHECK(burst >= 1 && burst <= 10, "a burst of 500 files arrives as a few messages");

        { std::ofstream(root / L"b" / L"quiet.txt") << "x"; }
        CHECK(Pump(w, b, 600) == 0, "an unwatched folder stays quiet");

        wt.Set({b});
        Sleep(200);
        { std::ofstream(root / L"a" / L"after.txt") << "x"; }
        { std::ofstream(root / L"b" / L"now.txt") << "x"; }
        MSG m; int forA = 0, forB = 0;
        ULONGLONG end = GetTickCount64() + 800;
        while (GetTickCount64() < end) {
            while (PeekMessageW(&m, w, kMsg, kMsg, PM_REMOVE)) {
                auto* s = (std::wstring*)m.lParam;
                (!_wcsicmp(s->c_str(), a.c_str()) ? forA : forB)++;
                delete s;
            }
            Sleep(20);
        }
        CHECK(forA == 0 && forB >= 1, "switching the watched set moves the reports to the new folder");
    }  // Stop() joins the thread here
    CHECK(true, "watcher stops cleanly");

    DestroyWindow(w);
    fs::remove_all(root);
    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
