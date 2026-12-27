// Checks src/aigen.h with a stand-in codex.cmd, so nothing is sent to any provider. Run: tests\run.bat
#define UNICODE
#define _UNICODE
#define NOMINMAX
#include "../src/aigen.h"
#include <cstdio>
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "user32.lib")

namespace ai = fxp::ai;
namespace fs = std::filesystem;

static int g_failed = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); g_failed++; } } while (0)

static void Put(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }
static std::string Get(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

int wmain() {
    // background removal: magenta around a green square
    const int N = 16;
    std::vector<uint8_t> px(N * N * 4);
    auto set = [&](int x, int y, int b, int g, int r) { uint8_t* p = &px[(y * N + x) * 4]; p[0] = b; p[1] = g; p[2] = r; p[3] = 255; };
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) set(x, y, 255, 0, 255);
    for (int y = 4; y < 12; y++) for (int x = 4; x < 12; x++) set(x, y, 0, 200, 0);
    set(8, 8, 255, 0, 255);  // the same color inside the art stays, because it does not touch the edge
    CHECK(ai::CutBackground(px.data(), N, N, N * 4));
    CHECK(px[3] == 0);
    CHECK(px[(8 * N + 8) * 4 + 3] == 255);
    CHECK(px[(6 * N + 6) * 4 + 3] == 255);
    CHECK(px[(4 * N + 4) * 4 + 3] == 0);  // the one-pixel fringe
    CHECK(!ai::CutBackground(px.data(), N, N, N * 4));  // already transparent: left alone
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) set(x, y, x * 16, y * 16, 128);  // a gradient is not a backdrop
    CHECK(!ai::CutBackground(px.data(), N, N, N * 4));

    CHECK(ai::ThreadId("noise\n{\"type\":\"thread.started\",\"thread_id\":\"01ab-cd_2\"}\n") == L"01ab-cd_2");
    CHECK(ai::ThreadId("{\"thread_id\":\"..\\..\\x\"}").empty());
    CHECK(ai::ThreadId("nothing here").empty());

    CHECK(ai::CodexCommand(L"C:\\a b\\codex.exe", L"login") == L"\"C:\\a b\\codex.exe\" login");
    CHECK(ai::CodexCommand(L"C:\\a b\\codex.cmd", L"login").find(L"cmd.exe\" /d /s /c \"\"C:\\a b\\codex.cmd\" login\"") != std::wstring::npos);

    // end to end against a stand-in codex, in a folder whose name has spaces
    fs::path root = fs::temp_directory_path() / L"fxp ai test";
    fs::remove_all(root);
    fs::create_directories(root / L"bin");
    fs::create_directories(root / L"home");
    std::wstring oldPath = ai::Env(L"PATH");
    SetEnvironmentVariableW(L"PATH", ((root / L"bin").wstring() + L";" + oldPath).c_str());
    SetEnvironmentVariableW(L"CODEX_HOME", (root / L"home").c_str());
    SetEnvironmentVariableW(L"OPENAI_API_KEY", L"not-a-real-key");
    Put(root / L"bin" / L"codex.cmd",
        "@echo off\r\n"
        "if not \"%1\"==\"login\" goto make\r\n"
        "if exist \"%CODEX_HOME%\\signedout\" (echo Not logged in& exit /b 1)\r\n"
        "if exist \"%CODEX_HOME%\\apikey\" (echo Logged in using an API key& exit /b 0)\r\n"
        "echo Logged in using ChatGPT 1>&2\r\n"
        "exit /b 0\r\n"
        ":make\r\n"
        "more > \"%CODEX_HOME%\\asked.txt\"\r\n"
        "echo %*> \"%CODEX_HOME%\\args.txt\"\r\n"
        "if defined OPENAI_API_KEY echo leaked> \"%CODEX_HOME%\\leaked.txt\"\r\n"
        "if exist \"%CODEX_HOME%\\noimage\" exit /b 1\r\n"
        "mkdir \"%CODEX_HOME%\\generated_images\\test-thread\"\r\n"
        "echo png> \"%CODEX_HOME%\\generated_images\\test-thread\\exec-1.png\"\r\n"
        "echo {\"type\":\"thread.started\",\"thread_id\":\"test-thread\"}\r\n");

    CHECK(ai::FindCodex() == (root / L"bin" / L"codex.cmd").wstring());
    ai::Result r = ai::Generate(L"reef \"quoted\" & echo hacked > x.txt");
    CHECK(r.status == ai::Status::Ok);
    CHECK(r.image == (root / L"home" / L"generated_images" / L"test-thread" / L"exec-1.png").wstring());
    CHECK(Get(root / L"home" / L"asked.txt").find("reef \"quoted\" & echo hacked > x.txt") != std::string::npos);  // arrived on stdin
    std::string args = Get(root / L"home" / L"args.txt");
    CHECK(args.find("reef") == std::string::npos);  // never on the command line
    CHECK(args.find("--sandbox read-only") != std::string::npos);
    CHECK(!fs::exists(root / L"home" / L"leaked.txt"));

    fs::remove_all(root / L"home" / L"generated_images");
    Put(root / L"home" / L"noimage", "");
    r = ai::Generate(L"x");
    CHECK(r.status == ai::Status::Failed && !r.error.empty());
    Put(root / L"home" / L"apikey", "");
    r = ai::Generate(L"x");
    CHECK(r.status == ai::Status::Failed && r.error == L"Codex is signed in with an API key, not ChatGPT. Run 'codex logout' and choose Make with ChatGPT again.");  // a key login is left alone
    Put(root / L"home" / L"signedout", "");
    CHECK(ai::Generate(L"x").status == ai::Status::NeedsSignIn);
    std::vector<wchar_t> env = ai::CleanEnv();
    std::wstring all(env.begin(), env.end());
    CHECK(all.find(L"NoDefaultCurrentDirectoryInExePath=1") != std::wstring::npos);
    CHECK(all.find(L"not-a-real-key") == std::wstring::npos);

    // downloads: only new, non-empty images count
    fs::path dl = root / L"downloads";
    fs::create_directories(dl);
    Put(dl / L"old.png", "x");
    Sleep(50);
    FILETIME since; GetSystemTimeAsFileTime(&since);
    Sleep(50);
    CHECK(ai::NewestImage(dl.wstring(), since).empty());
    Put(dl / L"half.png.crdownload", "x");
    Put(dl / L"empty.png", "");
    CHECK(ai::NewestImage(dl.wstring(), since).empty());
    Put(dl / L"downloaded.png", "x");
    CHECK(ai::NewestImage(dl.wstring(), since) == (dl / L"downloaded.png").wstring());

    fs::remove_all(root);
    printf(g_failed ? "%d checks failed\n" : "all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
