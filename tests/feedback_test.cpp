// Offline tests for fxp::feedback: JSON escaping, payload serialization, response parsing,
// Windows version detection, and a full WinHTTP POST against a local loopback server.
#include <winsock2.h>
#include <ws2tcpip.h>
#include "../src/feedback.h"
#include <cassert>
#include <cstdio>
#include <string>
#include <thread>

#pragma comment(lib, "ws2_32.lib")

using namespace fxp::feedback;

int main() {
    // JsonEscape checks.
    assert(JsonEscape("a\"b\\c\nd\te\x01") == "a\\\"b\\\\c\\nd\\te\\u0001");
    puts("escape ok");

    // BuildPayloadJson checks.
    Report rep;
    rep.isFeature = true;
    rep.title = L"Add \"dark\" mode";
    rep.description = L"Line 1\nLine 2\\path";
    rep.contact = L"tester@example.com";
    rep.appVersion = L"FXP 1.0";
    rep.osVersion = L"Windows 11 (10.0.26100)";
    std::string payload = BuildPayloadJson(rep);
    assert(payload.find("\"kind\":\"feature\"") != std::string::npos);
    assert(payload.find("\"title\":\"Add \\\"dark\\\" mode\"") != std::string::npos);
    assert(payload.find("\"description\":\"Line 1\\nLine 2\\\\path\"") != std::string::npos);
    assert(payload.find("\"contact\":\"tester@example.com\"") != std::string::npos);
    puts("payload ok");

    // ParseResponseJson checks.
    auto okRes = ParseResponseJson(201, "{\"ok\":true,\"id\":\"FXP-0007\"}");
    assert(okRes.ok && okRes.httpStatus == 201 && okRes.reportId == L"FXP-0007");

    auto badRes = ParseResponseJson(400, "{\"ok\":false,\"error\":\"Summary is required.\"}");
    assert(!badRes.ok && badRes.httpStatus == 400 && badRes.error == L"Summary is required.");

    auto rateRes = ParseResponseJson(429, "{\"ok\":false,\"error\":\"Too many reports.\"}");
    assert(!rateRes.ok && rateRes.httpStatus == 429 && rateRes.error == L"Too many reports.");

    auto junkRes = ParseResponseJson(502, "<html>bad gateway</html>");
    assert(!junkRes.ok && junkRes.httpStatus == 502 && !junkRes.error.empty());
    puts("parse ok");

    // OS version check.
    std::wstring osVer = DetectWindowsVersion();
    assert(osVer.find(L"Windows") != std::wstring::npos);
    puts("osver ok");

    // Loopback WinHTTP POST test.
    WSADATA wsa{};
    assert(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    SOCKET listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    assert(listenSock != INVALID_SOCKET);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    assert(bind(listenSock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    int addrLen = sizeof(addr);
    assert(getsockname(listenSock, reinterpret_cast<sockaddr*>(&addr), &addrLen) == 0);
    INTERNET_PORT port = ntohs(addr.sin_port);
    assert(listen(listenSock, 1) == 0);

    std::string received;
    std::thread server([&]() {
        SOCKET client = accept(listenSock, nullptr, nullptr);
        if (client == INVALID_SOCKET) return;
        char buf[4096];
        int total = 0;
        for (;;) {
            int n = recv(client, buf, sizeof(buf), 0);
            if (n <= 0) break;
            received.append(buf, n);
            total += n;
            size_t headerEnd = received.find("\r\n\r\n");
            if (headerEnd != std::string::npos) {
                size_t clPos = received.find("Content-Length:");
                if (clPos == std::string::npos) clPos = received.find("content-length:");
                int contentLen = 0;
                if (clPos != std::string::npos) contentLen = atoi(received.c_str() + clPos + 15);
                if ((int)(received.size() - (headerEnd + 4)) >= contentLen) break;
            }
            if (total > 16384) break;
        }
        const std::string body = "{\"ok\":true,\"id\":\"FXP-0042\"}";
        const std::string resp =
            "HTTP/1.1 201 Created\r\n"
            "Content-Type: application/json; charset=utf-8\r\n"
            "Content-Length: " + std::to_string(body.size()) + "\r\n"
            "Connection: close\r\n\r\n" + body;
        send(client, resp.c_str(), (int)resp.size(), 0);
        closesocket(client);
    });

    Report liveRep;
    liveRep.isFeature = false;
    liveRep.title = L"Loopback bug test";
    liveRep.description = L"Verifying WinHTTP POST payload.";
    liveRep.appVersion = L"FXP Test";
    liveRep.osVersion = osVer;

    SubmitResult res = Submit(liveRep, L"127.0.0.1", port, L"/api/reports", false);
    server.join();
    closesocket(listenSock);
    WSACleanup();

    assert(received.rfind("POST /api/reports HTTP/1.", 0) == 0);
    assert(received.find("\"kind\":\"bug\"") != std::string::npos);
    assert(received.find("\"title\":\"Loopback bug test\"") != std::string::npos);
    assert(received.find("\"description\":\"Verifying WinHTTP POST payload.\"") != std::string::npos);
    assert(res.ok && res.httpStatus == 201 && res.reportId == L"FXP-0042");
    puts("loopback http ok");

    puts("feedback: all passed");
    return 0;
}
