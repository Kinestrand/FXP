#pragma once
// WinHTTP client for sending user-submitted bug reports and feature requests to the 24/7 inbox.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#include <cstdio>
#include <string>
#include <vector>

#pragma comment(lib, "winhttp.lib")

namespace fxp::feedback {

inline constexpr const wchar_t* DEFAULT_HOST = L"fxp-feedback.kinestrand.app";
inline constexpr const wchar_t* DEFAULT_PATH = L"/api/reports";
inline constexpr INTERNET_PORT DEFAULT_PORT = INTERNET_DEFAULT_HTTPS_PORT;
inline constexpr const wchar_t* APP_VERSION = L"FXP 0.2.0";

struct Report {
    bool isFeature = false;
    std::wstring title;
    std::wstring description;
    std::wstring contact;
    std::wstring appVersion;
    std::wstring osVersion;
};

struct SubmitResult {
    bool ok = false;
    int httpStatus = 0;
    std::wstring reportId;
    std::wstring error;
};

inline std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int need = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (need <= 0) return {};
    std::string out(need, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), out.data(), need, nullptr, nullptr);
    return out;
}

inline std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int need = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (need <= 0) return {};
    std::wstring out(need, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), need);
    return out;
}

inline std::string JsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", (unsigned)c);
                    out += buf;
                } else {
                    out.push_back((char)c);
                }
                break;
        }
    }
    return out;
}

inline std::string BuildPayloadJson(const Report& r) {
    const std::string kind = r.isFeature ? "feature" : "bug";
    std::string out = "{\"kind\":\"";
    out += kind;
    out += "\",\"title\":\"";
    out += JsonEscape(WideToUtf8(r.title));
    out += "\",\"description\":\"";
    out += JsonEscape(WideToUtf8(r.description));
    out += "\",\"contact\":\"";
    out += JsonEscape(WideToUtf8(r.contact));
    out += "\",\"app_version\":\"";
    out += JsonEscape(WideToUtf8(r.appVersion.empty() ? std::wstring(APP_VERSION) : r.appVersion));
    out += "\",\"os_version\":\"";
    out += JsonEscape(WideToUtf8(r.osVersion));
    out += "\"}";
    return out;
}

namespace detail {

inline size_t FindKeyValue(const std::string& json, const char* key) {
    std::string needle = std::string("\"") + key + "\"";
    size_t pos = 0;
    while ((pos = json.find(needle, pos)) != std::string::npos) {
        size_t p = pos + needle.size();
        while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) ++p;
        if (p < json.size() && json[p] == ':') {
            ++p;
            while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) ++p;
            return p;
        }
        pos += needle.size();
    }
    return std::string::npos;
}

inline bool ReadJsonBool(const std::string& json, const char* key, bool& out) {
    size_t p = FindKeyValue(json, key);
    if (p == std::string::npos) return false;
    if (json.compare(p, 4, "true") == 0) { out = true; return true; }
    if (json.compare(p, 5, "false") == 0) { out = false; return true; }
    return false;
}

inline bool ReadJsonString(const std::string& json, const char* key, std::string& out) {
    size_t p = FindKeyValue(json, key);
    if (p == std::string::npos || p >= json.size() || json[p] != '"') return false;
    ++p;
    out.clear();
    while (p < json.size()) {
        char c = json[p++];
        if (c == '"') return true;
        if (c == '\\' && p < json.size()) {
            char e = json[p++];
            switch (e) {
                case '"':  out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/'); break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                case 'u':
                    if (p + 4 <= json.size()) {
                        unsigned code = 0;
                        if (sscanf_s(json.c_str() + p, "%4x", &code) == 1 && code < 0x80) {
                            out.push_back((char)code);
                        } else {
                            out.push_back('?');
                        }
                        p += 4;
                    }
                    break;
                default: out.push_back(e); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

}  // namespace detail

inline SubmitResult ParseResponseJson(int httpStatus, const std::string& body) {
    SubmitResult res;
    res.httpStatus = httpStatus;
    bool okFlag = false;
    bool hasOk = detail::ReadJsonBool(body, "ok", okFlag);
    std::string idUtf8, errUtf8;
    detail::ReadJsonString(body, "id", idUtf8);
    detail::ReadJsonString(body, "error", errUtf8);

    if (httpStatus >= 200 && httpStatus < 300 && hasOk && okFlag && !idUtf8.empty()) {
        res.ok = true;
        res.reportId = Utf8ToWide(idUtf8);
        return res;
    }
    res.ok = false;
    if (!errUtf8.empty()) {
        res.error = Utf8ToWide(errUtf8);
    } else if (httpStatus >= 400) {
        res.error = L"Server returned HTTP " + std::to_wstring(httpStatus) + L".";
    } else {
        res.error = L"Unexpected response from server.";
    }
    return res;
}

inline std::wstring DetectWindowsVersion() {
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    if (nt) {
        auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(nt, "RtlGetVersion"));
        if (fn) {
            OSVERSIONINFOW vi{};
            vi.dwOSVersionInfoSize = sizeof(vi);
            if (fn(&vi) == 0) {
                const wchar_t* label = L"Windows";
                if (vi.dwMajorVersion == 10 && vi.dwBuildNumber >= 22000) label = L"Windows 11";
                else if (vi.dwMajorVersion == 10) label = L"Windows 10";
                wchar_t buf[96]{};
                swprintf_s(buf, L"%s (%lu.%lu.%lu)", label, vi.dwMajorVersion, vi.dwMinorVersion, vi.dwBuildNumber);
                return buf;
            }
        }
    }
    return L"Windows";
}

inline SubmitResult Submit(
    const Report& r,
    const wchar_t* host = DEFAULT_HOST,
    INTERNET_PORT port = DEFAULT_PORT,
    const wchar_t* path = DEFAULT_PATH,
    bool useTls = true) {
    SubmitResult out;
    const std::string payload = BuildPayloadJson(r);

    HINTERNET session = WinHttpOpen(
        L"FXP/1.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!session) {
        session = WinHttpOpen(
            L"FXP/1.0",
            WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0);
    }
    if (!session) {
        out.error = L"Could not start network client (error " + std::to_wstring(GetLastError()) + L").";
        return out;
    }

    WinHttpSetTimeouts(session, 10000, 10000, 15000, 15000);

    HINTERNET conn = WinHttpConnect(session, host, port, 0);
    if (!conn) {
        out.error = L"Could not connect to feedback server (error " + std::to_wstring(GetLastError()) + L").";
        WinHttpCloseHandle(session);
        return out;
    }

    DWORD flags = useTls ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET req = WinHttpOpenRequest(conn, L"POST", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!req) {
        out.error = L"Could not create request (error " + std::to_wstring(GetLastError()) + L").";
        WinHttpCloseHandle(conn);
        WinHttpCloseHandle(session);
        return out;
    }

    const wchar_t* headers = L"Content-Type: application/json; charset=utf-8\r\nAccept: application/json\r\n";
    BOOL sent = WinHttpSendRequest(
        req,
        headers,
        (DWORD)-1L,
        const_cast<char*>(payload.data()),
        (DWORD)payload.size(),
        (DWORD)payload.size(),
        0);
    if (!sent || !WinHttpReceiveResponse(req, nullptr)) {
        out.error = L"Could not reach feedback server (error " + std::to_wstring(GetLastError()) + L").";
        WinHttpCloseHandle(req);
        WinHttpCloseHandle(conn);
        WinHttpCloseHandle(session);
        return out;
    }

    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    WinHttpQueryHeaders(
        req,
        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,
        &status,
        &statusSize,
        WINHTTP_NO_HEADER_INDEX);

    std::string body;
    constexpr size_t MAX_RESP = 65536;
    DWORD avail = 0;
    while (body.size() < MAX_RESP && WinHttpQueryDataAvailable(req, &avail) && avail > 0) {
        size_t chunk = avail;
        if (body.size() + chunk > MAX_RESP) chunk = MAX_RESP - body.size();
        size_t start = body.size();
        body.resize(start + chunk);
        DWORD read = 0;
        if (!WinHttpReadData(req, body.data() + start, (DWORD)chunk, &read) || read == 0) {
            body.resize(start);
            break;
        }
        body.resize(start + read);
    }

    WinHttpCloseHandle(req);
    WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);

    return ParseResponseJson((int)status, body);
}

}  // namespace fxp::feedback
