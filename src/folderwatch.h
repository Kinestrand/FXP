#pragma once
// Folder change notifications for the open tabs, in place of checking each folder's timestamp once a second.
// One thread waits on a FindFirstChangeNotificationW handle per watched folder (not subfolders) and posts `msg`
// with lParam = new std::wstring(folder) to `hwnd`; the receiver deletes it. A burst of changes (a copy of
// thousands of files) is posted at most once per folder every 250 ms, so the list refreshes during the copy
// without a message per file. Catches added, removed and renamed items and files whose size or date changes.
#include <windows.h>
#include <algorithm>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fxp::watch {

inline constexpr DWORD kFilter = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                 FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE;
inline constexpr DWORD kCoalesceMs = 250;

class Watcher {
public:
    Watcher() : wake_(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {}
    ~Watcher() { Stop(); CloseHandle(wake_); }

    void Start(HWND hwnd, UINT msg) {
        hwnd_ = hwnd; msg_ = msg;
        if (!th_.joinable()) th_ = std::thread([this] { Run(); });
    }
    // The folders to watch, replacing the last set. Cheap when nothing changed: call it as often as you like.
    void Set(std::vector<std::wstring> paths) {
        std::sort(paths.begin(), paths.end(), [](auto& a, auto& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
        paths.erase(std::unique(paths.begin(), paths.end(), [](auto& a, auto& b) { return !_wcsicmp(a.c_str(), b.c_str()); }), paths.end());
        std::lock_guard<std::mutex> g(m_);
        if (paths == want_) return;
        want_ = std::move(paths);
        SetEvent(wake_);
    }
    void Stop() {
        { std::lock_guard<std::mutex> g(m_); stop_ = true; }
        SetEvent(wake_);
        if (th_.joinable()) th_.join();
    }

private:
    void Post(const std::wstring& p) {
        auto* s = new std::wstring(p);
        if (!PostMessageW(hwnd_, msg_, 0, (LPARAM)s)) delete s;
    }
    void Run() {
        std::map<std::wstring, HANDLE> cur;   // watched folder -> its change handle
        std::map<std::wstring, ULONGLONG> due; // folders with an unposted change -> when they may be posted
        for (;;) {
            std::vector<std::wstring> want;
            { std::lock_guard<std::mutex> g(m_); if (stop_) break; want = want_; }
            for (auto it = cur.begin(); it != cur.end();) {
                if (std::find(want.begin(), want.end(), it->first) == want.end()) {
                    FindCloseChangeNotification(it->second);
                    due.erase(it->first);
                    it = cur.erase(it);
                } else ++it;
            }
            for (auto& p : want) {
                if (cur.count(p) || cur.size() >= MAXIMUM_WAIT_OBJECTS - 1) continue;
                HANDLE h = FindFirstChangeNotificationW(p.c_str(), FALSE, kFilter);
                if (h != INVALID_HANDLE_VALUE) cur[p] = h;  // a folder that can't be watched just isn't
            }
            std::vector<HANDLE> hs{wake_};
            std::vector<const std::wstring*> names{nullptr};
            for (auto& [p, h] : cur) { hs.push_back(h); names.push_back(&p); }
            ULONGLONG now = GetTickCount64();
            DWORD wait = INFINITE;
            for (auto& [p, t] : due) wait = (std::min<DWORD>)(wait, t > now ? (DWORD)(t - now) : 0);
            DWORD r = WaitForMultipleObjects((DWORD)hs.size(), hs.data(), FALSE, wait);
            now = GetTickCount64();
            if (r > WAIT_OBJECT_0 && r < WAIT_OBJECT_0 + hs.size()) {
                const std::wstring p = *names[r - WAIT_OBJECT_0];
                if (!due.count(p)) due[p] = now + kCoalesceMs;  // first change of a burst: post it shortly
                if (!FindNextChangeNotification(hs[r - WAIT_OBJECT_0])) {  // the folder went away
                    FindCloseChangeNotification(cur[p]);
                    cur.erase(p);
                }
            }
            for (auto it = due.begin(); it != due.end();) {
                if (it->second <= now) { Post(it->first); it = due.erase(it); }
                else ++it;
            }
        }
        for (auto& [p, h] : cur) FindCloseChangeNotification(h);
    }

    HANDLE wake_;
    HWND hwnd_ = nullptr;
    UINT msg_ = 0;
    std::mutex m_;
    std::vector<std::wstring> want_;
    bool stop_ = false;
    std::thread th_;
};

}  // namespace fxp::watch
