// AI folder designs without keys. ChatGPT: runs the user's own Codex CLI, which holds its own ChatGPT sign-in.
// FXP never reads, stores or sends a login.
#pragma once
#include <windows.h>
#include <shlwapi.h>
#include <string>
#include <vector>
#include <deque>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <cstdint>
#include <cstdlib>

namespace fxp::ai {

inline const wchar_t* const kCodexInstallUrl = L"https://developers.openai.com/codex/cli";

inline std::wstring Prompt(const std::wstring& what) {
    return L"Create exactly one square image: a Windows folder icon design. Theme: " + what +
           L". One folder, centered, filling most of the frame, bold simple shapes that stay readable at 16 pixels. "
           L"No text, no watermark, no drop shadow. Background: transparent, or else perfectly flat solid magenta.";
}

// Makes a flat background transparent: flood fill inward from the border, then trim the one-pixel fringe.
// Pixels are premultiplied BGRA. Does nothing if the corner is already transparent or the border is not one color.
inline bool CutBackground(uint8_t* px, int w, int h, int stride, int tol = 60) {
    if (w < 3 || h < 3) return false;
    auto at = [&](int x, int y) { return px + (size_t)y * stride + (size_t)x * 4; };
    std::vector<int> border;
    for (int x = 0; x < w; x++) { border.push_back(x); border.push_back((h - 1) * w + x); }
    for (int y = 1; y < h - 1; y++) { border.push_back(y * w); border.push_back(y * w + w - 1); }
    uint8_t key[4];
    memcpy(key, at(0, 0), 4);
    if (key[3] < 250) return false;
    auto close = [&](const uint8_t* p) { return p[3] >= 250 && abs(p[0] - key[0]) + abs(p[1] - key[1]) + abs(p[2] - key[2]) <= tol; };
    size_t same = 0;
    for (int i : border) if (close(at(i % w, i / w))) same++;
    if (same * 10 < border.size() * 8) return false;  // less than 80% of the edge matches: a picture, not a backdrop
    std::vector<uint8_t> cut((size_t)w * h);
    std::deque<int> q;
    auto visit = [&](int x, int y) {
        if (x < 0 || y < 0 || x >= w || y >= h || cut[(size_t)y * w + x] || !close(at(x, y))) return;
        cut[(size_t)y * w + x] = 1; q.push_back(y * w + x);
    };
    for (int i : border) visit(i % w, i / w);
    while (!q.empty()) {
        int i = q.front(); q.pop_front();
        int x = i % w, y = i / w;
        visit(x - 1, y); visit(x + 1, y); visit(x, y - 1); visit(x, y + 1);
    }
    std::vector<uint8_t> out = cut;
    for (int y = 1; y < h - 1; y++)
        for (int x = 1; x < w - 1; x++) {
            size_t i = (size_t)y * w + x;
            if (!cut[i] && (cut[i - 1] || cut[i + 1] || cut[i - w] || cut[i + w])) out[i] = 1;
        }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) if (out[(size_t)y * w + x]) memset(at(x, y), 0, 4);
    return true;
}

inline ULONGLONG Ticks(FILETIME t) { return ((ULONGLONG)t.dwHighDateTime << 32) | t.dwLowDateTime; }

// The newest non-empty image directly in dir that was created or written at or after `since`.
inline std::wstring NewestImage(const std::wstring& dir, FILETIME since) {
    std::wstring best;
    ULONGLONG bestT = Ticks(since);
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) return best;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const wchar_t* x = PathFindExtensionW(fd.cFileName);
        if (_wcsicmp(x, L".png") && _wcsicmp(x, L".jpg") && _wcsicmp(x, L".jpeg") && _wcsicmp(x, L".webp")) continue;
        if (!fd.nFileSizeLow && !fd.nFileSizeHigh) continue;
        ULONGLONG t = std::max(Ticks(fd.ftCreationTime), Ticks(fd.ftLastWriteTime));
        if (t >= bestT) { bestT = t; best = dir + L"\\" + fd.cFileName; }
    } while (FindNextFileW(f, &fd));
    FindClose(f);
    return best;
}

// The id in Codex's {"type":"thread.started","thread_id":"..."} line. Only id characters are accepted.
inline std::wstring ThreadId(const std::string& out) {
    size_t k = out.find("\"thread_id\"");
    if (k == std::string::npos) return L"";
    size_t c = out.find(':', k);
    size_t a = c == std::string::npos ? c : out.find('"', c + 1);
    if (a == std::string::npos) return L"";
    std::wstring id;
    for (size_t i = a + 1; i < out.size() && (isalnum((unsigned char)out[i]) || out[i] == '-' || out[i] == '_'); i++) id += (wchar_t)out[i];
    return id;
}

inline std::wstring Env(const wchar_t* name) {
    std::wstring b(32768, L'\0');
    DWORD n = GetEnvironmentVariableW(name, b.data(), 32768);
    b.resize(n < 32768 ? n : 0);
    return b;
}

// codex.exe or codex.cmd on PATH, else the npm global folder. Empty if not installed.
inline std::wstring FindCodex() {
    std::wstring path = Env(L"PATH");  // searched explicitly so the current folder is never a candidate
    wchar_t b[MAX_PATH];
    for (const wchar_t* n : {L"codex.exe", L"codex.cmd"}) {
        DWORD len = SearchPathW(path.c_str(), n, nullptr, MAX_PATH, b, nullptr);  // too long: returns the size needed
        if (len && len < MAX_PATH) return b;
    }
    std::wstring npm = Env(L"APPDATA") + L"\\npm\\codex.cmd";
    return PathFileExistsW(npm.c_str()) ? npm : L"";
}

inline std::wstring CodexHome() {
    std::wstring h = Env(L"CODEX_HOME");
    return h.empty() ? Env(L"USERPROFILE") + L"\\.codex" : h;
}

inline std::wstring SystemDir() {
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    return sys;
}

// The command line that runs codex with fixed arguments. A .cmd needs cmd.exe; user text goes through stdin only.
inline std::wstring CodexCommand(const std::wstring& codex, const std::wstring& args) {
    std::wstring c = L"\"" + codex + L"\" " + args;
    if (_wcsicmp(PathFindExtensionW(codex.c_str()), L".exe") == 0) return c;
    return L"\"" + SystemDir() + L"\\cmd.exe\" /d /s /c \"" + c + L"\"";
}

// This process's environment without API keys, so Codex can only use its ChatGPT sign-in and never bills a key.
// It also stops cmd.exe from running a node.exe or node.cmd that happens to sit in the current folder.
inline std::vector<wchar_t> CleanEnv() {
    std::vector<std::wstring> vars;
    wchar_t* all = GetEnvironmentStringsW();
    for (const wchar_t* p = all; all && *p; p += wcslen(p) + 1) {
        if (!_wcsnicmp(p, L"OPENAI_API_KEY=", 15) || !_wcsnicmp(p, L"CODEX_API_KEY=", 14) ||
            !_wcsnicmp(p, L"NoDefaultCurrentDirectoryInExePath=", 35)) continue;
        vars.emplace_back(p);
    }
    if (all) FreeEnvironmentStringsW(all);
    vars.emplace_back(L"NoDefaultCurrentDirectoryInExePath=1");
    std::sort(vars.begin(), vars.end(), [](const std::wstring& a, const std::wstring& b) {
        return _wcsicmp(a.c_str(), b.c_str()) < 0;
    });
    std::vector<wchar_t> out;
    for (const auto& v : vars) out.insert(out.end(), v.c_str(), v.c_str() + v.size() + 1);
    out.push_back(0);
    return out;
}

// Runs a hidden process: `input` on stdin, stdout and stderr together in `output`. Kills the whole tree on timeout.
inline bool Run(std::wstring cmd, const std::wstring& dir, const std::string& input, std::string& output, DWORD timeoutMs) {
    std::wstring inF = dir + L"\\in.txt", outF = dir + L"\\out.txt";
    { std::ofstream f(std::filesystem::path(inF), std::ios::binary); f << input; }
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE in = CreateFileW(inF.c_str(), GENERIC_READ, FILE_SHARE_READ, &sa, OPEN_EXISTING, 0, nullptr);
    HANDLE out = CreateFileW(outF.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, 0, nullptr);
    bool ok = false;
    if (in != INVALID_HANDLE_VALUE && out != INVALID_HANDLE_VALUE) {
        STARTUPINFOW si{sizeof si};
        si.dwFlags = STARTF_USESTDHANDLES; si.hStdInput = in; si.hStdOutput = out; si.hStdError = out;
        PROCESS_INFORMATION pi{};
        auto env = CleanEnv();
        HANDLE job = CreateJobObjectW(nullptr, nullptr);  // closing it ends cmd, node and codex together
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim{};
        lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (job) SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof lim);
        // Note: bInheritHandles also passes any other inheritable handle; use an attribute list if FXP ever creates some.
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT,
                           env.data(), dir.c_str(), &si, &pi)) {
            if (job) AssignProcessToJobObject(job, pi.hProcess);
            ResumeThread(pi.hThread);
            DWORD rc = 1;
            ok = WaitForSingleObject(pi.hProcess, timeoutMs) == WAIT_OBJECT_0 && GetExitCodeProcess(pi.hProcess, &rc) && rc == 0;
            if (!ok) {  // end the whole tree and let it release the temporary folder
                if (job) TerminateJobObject(job, 1);
                TerminateProcess(pi.hProcess, 1);
                WaitForSingleObject(pi.hProcess, 5000);
            }
            CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        }
        if (job) CloseHandle(job);
    }
    if (in != INVALID_HANDLE_VALUE) CloseHandle(in);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    std::ifstream f(std::filesystem::path(outF), std::ios::binary);
    output.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return ok;
}

enum class Status { Ok, NotInstalled, NeedsSignIn, Failed };
struct Result { Status status; std::wstring image, error; };

inline std::string Utf8(const std::wstring& w) {
    std::string s(WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), (int)s.size(), nullptr, nullptr);
    return s;
}

// Blocking (minutes): call from a worker thread. Uses the ChatGPT plan of whoever is signed in to Codex.
inline Result Generate(const std::wstring& what) {
    std::wstring codex = FindCodex();
    if (codex.empty()) return {Status::NotInstalled, L"", L""};
    wchar_t tmpBuf[MAX_PATH];
    DWORD tmpLen = GetTempPathW(MAX_PATH, tmpBuf);
    std::wstring tmpRoot = (tmpLen && tmpLen < MAX_PATH) ? std::wstring(tmpBuf, tmpLen) : Env(L"TEMP");
    while (!tmpRoot.empty() && tmpRoot.back() == L'\\') tmpRoot.pop_back();
    std::wstring dir = tmpRoot + L"\\fxp-ai-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    if (!CreateDirectoryW(dir.c_str(), nullptr)) return {Status::Failed, L"", L"Could not create a temporary folder"};
    Result r{Status::Failed, L"", L"ChatGPT did not return an image"};
    std::string out;
    bool status = Run(CodexCommand(codex, L"login status"), dir, "", out, 30000);
    if (out.find("Not logged in") != std::string::npos) {
        r = {Status::NeedsSignIn, L"", L""};
    } else if (!status) {
        r.error = L"Codex did not respond. Check that it runs.";
    } else if (out.find("using ChatGPT") == std::string::npos) {  // an API key login: never bill it, never replace it
        r.error = L"Codex is signed in with an API key, not ChatGPT. Run 'codex logout' and choose Make with ChatGPT again.";
    } else {
        FILETIME since;
        GetSystemTimeAsFileTime(&since);
        std::string ask = "Use your image generation tool once. Do not write code or files, and do not run commands. " + Utf8(Prompt(what));
        bool ran = Run(CodexCommand(codex, L"exec --json --skip-git-repo-check --ignore-user-config --ignore-rules "
                                           L"--sandbox read-only -c cli_auth_credentials_store=auto -c web_search=disabled "
                                           L"-c features.shell_tool=false -c features.view_image=false -c features.apps=false "
                                           L"-c features.plugins=false -c features.multi_agent=false -c features.hooks=false -"),
                       dir, ask, out, 300000);
        std::wstring id = ThreadId(out);  // only this run's folder, so another Codex session's picture is never taken
        std::wstring img = id.empty() ? L"" : NewestImage(CodexHome() + L"\\generated_images\\" + id, since);
        if (!img.empty()) r = {Status::Ok, img, L""};
        else if (!ran) r.error = L"ChatGPT request failed. Check your plan limit and update Codex.";
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    return r;
}

// Opens a console running `codex login`, which signs in through the browser. Codex keeps the login, not FXP.
inline bool SignIn() {
    std::wstring codex = FindCodex();
    if (codex.empty()) return false;
    static HANDLE running = nullptr;  // one sign-in window at a time
    if (running && WaitForSingleObject(running, 0) == WAIT_TIMEOUT) return true;
    if (running) CloseHandle(running);
    running = nullptr;
    std::wstring cmd = CodexCommand(codex, L"login"), dir = SystemDir();
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    auto env = CleanEnv();
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NEW_CONSOLE | CREATE_UNICODE_ENVIRONMENT, env.data(), dir.c_str(), &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    running = pi.hProcess;
    return true;
}

}  // namespace fxp::ai
