// Offline and real-Win32 checks for non-blocking background delete and async folder refresh.
#include "../src/main.cpp"
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

namespace fs = std::filesystem;

static LRESULT CALLBACK TestWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_APP + 1:
        case WM_APP + 4:
        case WM_APP + 10:
        case WM_APP + 23:
        case WM_TIMER:
            return Proc(h, m, w, l);
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

template <typename Pred>
static double PumpUntil(Pred&& pred, int timeoutMs) {
    const auto t0 = std::chrono::steady_clock::now();
    double maxStepMs = 0.0;
    while (!pred()) {
        auto stepStart = std::chrono::steady_clock::now();
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        double stepMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stepStart).count();
        if (stepMs > maxStepMs) maxStepMs = stepMs;
        if (pred()) break;
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        if (elapsed >= timeoutMs) break;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 15, QS_ALLINPUT);
    }
    assert(pred());
    return maxStepMs;
}

static void WriteBytes(const fs::path& p, const char* s) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f << s;
}

static bool HasEntryNamed(const Tab& t, const wstring& name) {
    for (const auto& e : t.e) {
        if (_wcsicmp(e.name.c_str(), name.c_str()) == 0) return true;
    }
    return false;
}

int main() {
    HRESULT oleHr = OleInitialize(nullptr);
    assert(SUCCEEDED(oleHr));

    WNDCLASSEXW wc{sizeof wc};
    wc.lpfnWndProc = TestWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"FXPAsyncDeleteTestWnd";
    RegisterClassExW(&wc);

    g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"FXPAsyncDeleteTest", WS_OVERLAPPEDWINDOW,
                             0, 0, 640, 480, nullptr, nullptr, wc.hInstance, nullptr);
    assert(g_hwnd != nullptr && IsWindow(g_hwnd));

    const fs::path base = fs::temp_directory_path() /
        (L"FXP-asyncdel-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    const fs::path src = base / L"src";
    const fs::path other = base / L"other";
    const fs::path victimDir = base / L"victimDir";
    const fs::path concA = base / L"concA";
    const fs::path concB = base / L"concB";
    assert(fs::create_directories(src));
    assert(fs::create_directories(other));
    assert(fs::create_directories(victimDir));
    assert(fs::create_directories(concA));
    assert(fs::create_directories(concB));

    WriteBytes(src / L"keep.txt", "keep");
    WriteBytes(src / L"blockA.txt", "a");
    WriteBytes(src / L"blockB.txt", "b");
    WriteBytes(other / L"hello.txt", "hello");
    WriteBytes(victimDir / L"inside.txt", "inside");

    P[0] = Panel{}; P[1] = Panel{};
    NewTab(0, src.wstring());
    NewTab(1, src.wstring());
    g_act = 0;

    // 1. UI responsiveness during active long delete (simulated blocked worker)
    {
        std::mutex mu;
        std::condition_variable cv;
        bool workerStarted = false;
        bool releaseWorker = false;

        g_deleteRunnerForTest = [&](const vector<wstring>& paths, bool permanent, bool& aborted) {
            assert(paths.size() == 2);
            assert(permanent);
            aborted = false;
            {
                std::lock_guard<std::mutex> lk(mu);
                workerStarted = true;
            }
            cv.notify_all();
            std::unique_lock<std::mutex> lk(mu);
            cv.wait(lk, [&] { return releaseWorker; });
            return true;
        };

        T(0).msel = {L"blockA.txt", L"blockB.txt"};
        T(0).nosel = false;

        auto t0 = std::chrono::steady_clock::now();
        // Send Shift+Delete via FileOp directly so we don't depend on GetKeyState(VK_SHIFT)
        FileOp(FO_DELETE, SelPaths(0), L"", 0);
        double callMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        assert(callMs < 200.0);
        assert(g_bgDeleteCount.load() == 1);
        assert(g_deleteJobs.size() == 1);

        {
            std::unique_lock<std::mutex> lk(mu);
            cv.wait(lk, [&] { return workerStarted; });
        }

        // Message loop and other panel remain responsive while worker is blocked
        DWORD_PTR msgRes = 0;
        assert(SendMessageTimeoutW(g_hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 100, &msgRes) != 0);
        g_act = 1;
        Go(1, other.wstring());
        assert(Norm(T(1).path) == Norm(other.wstring()));
        assert(IsPathAffectedByDelete(src.wstring(), g_deleteJobs));
        assert(!IsPathAffectedByDelete(other.wstring(), g_deleteJobs));

        // A change notification for the folder being deleted from: throttled and non-blocking
        T(0).lastAutoReloadMs = GetTickCount64();
        auto timerStart = std::chrono::steady_clock::now();
        Proc(g_hwnd, WM_APP + 30, 0, (LPARAM)new std::wstring(T(0).path));
        double timerMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - timerStart).count();
        assert(timerMs < 100.0);
        assert(!T(0).refreshing);  // throttled during active delete

        {
            std::lock_guard<std::mutex> lk(mu);
            releaseWorker = true;
        }
        cv.notify_all();

        PumpUntil([&] { return g_deleteJobs.empty() && g_bgDeleteCount.load() == 0; }, 5000);
        PumpUntil([&] { return !T(0).refreshing; }, 5000);
        g_deleteRunnerForTest = nullptr;
    }
    puts("UI responsiveness during blocked delete ok");

    // 2. Real SHFileOperationW background delete of 350 files (250 flat + 100 nested)
    {
        g_deleteSilentForTest = true;
        const fs::path bigSub = src / L"bigSub";
        assert(fs::create_directories(bigSub));
        vector<wstring> toDelete;
        for (int i = 0; i < 250; ++i) {
            fs::path fp = src / (L"file_" + std::to_wstring(i) + L".txt");
            WriteBytes(fp, "payload");
            toDelete.push_back(fp.wstring());
        }
        for (int i = 0; i < 100; ++i) {
            WriteBytes(bigSub / (L"nested_" + std::to_wstring(i) + L".txt"), "nested");
        }
        toDelete.push_back(bigSub.wstring());
        Reload(T(0));

        auto t0 = std::chrono::steady_clock::now();
        int jobId = StartAsyncDelete(toDelete, true);
        double startMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        assert(jobId > 0);
        assert(startMs < 200.0);

        // Switch panes and verify UI pump stays responsive while SHFileOperationW runs
        g_act = 1;
        Go(1, other.wstring());
        double maxStepMs = PumpUntil([&] { return g_deleteJobs.empty() && g_bgDeleteCount.load() == 0 && !T(0).refreshing; }, 15000);
        assert(maxStepMs < 500.0);

        assert(!fs::exists(bigSub));
        for (int i = 0; i < 250; ++i) {
            assert(!fs::exists(src / (L"file_" + std::to_wstring(i) + L".txt")));
        }
        assert(fs::exists(src / L"keep.txt"));
        assert(HasEntryNamed(T(0), L"keep.txt"));
        assert(!HasEntryNamed(T(0), L"bigSub"));
        assert(!HasEntryNamed(T(0), L"file_0.txt"));
    }
    puts("Real SHFileOperationW 350-file background delete ok");

    // 3. Concurrent background deletes
    {
        for (int i = 0; i < 20; ++i) {
            WriteBytes(concA / (L"a_" + std::to_wstring(i) + L".txt"), "a");
            WriteBytes(concB / (L"b_" + std::to_wstring(i) + L".txt"), "b");
        }
        int j1 = StartAsyncDelete({concA.wstring()}, true);
        int j2 = StartAsyncDelete({concB.wstring()}, true);
        assert(j1 > 0 && j2 > 0 && j1 != j2);
        PumpUntil([&] { return g_deleteJobs.empty() && g_bgDeleteCount.load() == 0; }, 10000);
        assert(!fs::exists(concA) && !fs::exists(concB));
    }
    puts("Concurrent background deletes ok");

    // 4. Preview release & StartCount cancel token on delete
    {
        const fs::path victimFile = src / L"previewVictim.txt";
        WriteBytes(victimFile, "preview");
        Reload(T(0));
        g_pv = true;
        g_pvPath = victimFile.wstring();
        auto oldTok = T(0).cancel;
        assert(oldTok != nullptr);

        StartAsyncDelete({victimFile.wstring()}, true);
        assert(g_pvPath.empty());
        assert(oldTok->load());
        PumpUntil([&] { return g_deleteJobs.empty() && g_bgDeleteCount.load() == 0 && !T(0).refreshing; }, 5000);
        g_pv = false;
        assert(!fs::exists(victimFile));
    }
    puts("Preview release & StartCount cancel ok");

    // 5. Tab inside a deleted directory navigates up to nearest existing parent
    {
        Go(1, victimDir.wstring());
        assert(Norm(T(1).path) == Norm(victimDir.wstring()));
        StartAsyncDelete({victimDir.wstring()}, true);
        PumpUntil([&] { return g_deleteJobs.empty() && g_bgDeleteCount.load() == 0; }, 10000);
        assert(!fs::exists(victimDir));
        assert(_wcsicmp(Norm(T(1).path).c_str(), Norm(base.wstring()).c_str()) == 0);
    }
    puts("Deleted current tab fallback navigation ok");

    // 6. ReloadAsync preserves revealSelection == false and picks up new files off-thread
    {
        const fs::path added = src / L"added_async.txt";
        WriteBytes(added, "added");
        T(0).revealSelection = false;
        ReloadAsync(T(0));
        assert(T(0).refreshing);
        PumpUntil([&] { return !T(0).refreshing; }, 5000);
        assert(!T(0).revealSelection);
        assert(HasEntryNamed(T(0), L"added_async.txt"));
    }
    puts("ReloadAsync preservation & refresh ok");

    g_deleteSilentForTest = false;
    DestroyWindow(g_hwnd);
    g_hwnd = nullptr;
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    fs::remove_all(base);
    OleUninitialize();
    puts("ALL ASYNC DELETE TESTS PASSED");
    return 0;
}
