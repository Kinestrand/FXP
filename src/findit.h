#pragma once
// Self-contained C++20 Win32 sidecar client for FindIt (bin\findit.exe --serve).
// Communicates over anonymous stdin/stdout pipes using newline-delimited JSON,
// attached to a Win32 Job Object (JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE) so it never orphans.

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
#pragma comment(lib, "user32.lib")
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cmath>
#include <cwctype>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fxp::findit {

inline constexpr WPARAM EVENT_PROGRESS = 1;
inline constexpr WPARAM EVENT_READY    = 2;
inline constexpr WPARAM EVENT_RESULTS  = 3;
inline constexpr WPARAM EVENT_STATUS   = 4;
inline constexpr WPARAM EVENT_EXITED   = 5;
inline constexpr WPARAM EVENT_DUP_PROGRESS = 6;
inline constexpr WPARAM EVENT_DUP_RESULTS  = 7;
inline constexpr WPARAM EVENT_DUP_ACTION   = 8;

struct FindItHit {
    std::wstring path;
    std::wstring name;
    std::wstring folder;
    uint64_t size = 0;
    int64_t modified = 0;
    int64_t created = 0;
    bool isDir = false;
    double score = 0.0;
};

struct FindItStatus {
    std::wstring state = L"idle";   // "idle", "indexing", "ready", "unavailable"
    std::wstring method = L"";      // "cache", "mft", "walk", "mixed"
    uint64_t files = 0;
    uint64_t dirs = 0;
    uint64_t errors = 0;
    uint64_t excludedDirs = 0;
    uint64_t durationMs = 0;
    bool running = false;
    bool available = false;
};

struct FindItResults {
    uint64_t requestId = 0;
    uint64_t total = 0;
    bool truncated = false;
    uint64_t durationMs = 0;
    std::vector<FindItHit> hits;
};

// ---- UTF-8 / UTF-16 helpers ----
inline std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), out.data(), n, nullptr, nullptr);
    return out;
}

inline std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n);
    return out;
}

// ---- Path & display helpers ----
inline std::wstring ParentFolderOf(const std::wstring& fullPath) {
    if (fullPath.empty()) return {};
    size_t end = fullPath.size();
    while (end > 3 && (fullPath[end - 1] == L'\\' || fullPath[end - 1] == L'/')) end--;
    size_t pos = fullPath.find_last_of(L"\\/", end - 1);
    if (pos == std::wstring::npos) return {};
    if (pos == 2 && fullPath[1] == L':') return fullPath.substr(0, 3);
    if (pos == 0) return fullPath.substr(0, 1);
    return fullPath.substr(0, pos);
}

inline bool IsLocalFixedPath(const std::wstring& path) {
    if (path.size() < 2) return false;
    if (path[0] == L'\\' && path[1] == L'\\') return false;
    wchar_t drv = path[0];
    if (!((drv >= L'A' && drv <= L'Z') || (drv >= L'a' && drv <= L'z')) || path[1] != L':') {
        return false;
    }
    wchar_t root[4] = { drv, L':', L'\\', L'\0' };
    UINT dt = GetDriveTypeW(root);
    return dt == DRIVE_FIXED;
}

inline std::wstring FormatSize(uint64_t bytes, bool isDir = false) {
    if (isDir) return L"<DIR>";
    if (bytes < 1024) return std::to_wstring(bytes) + L" B";
    static const wchar_t* kUnits[] = { L"KB", L"MB", L"GB", L"TB" };
    double v = (double)bytes / 1024.0;
    int u = 0;
    while (v >= 1024.0 && u < 3) {
        v /= 1024.0;
        u++;
    }
    wchar_t buf[64];
    swprintf_s(buf, L"%.1f %s", v, kUnits[u]);
    return buf;
}

inline std::wstring FormatTimestamp(int64_t unixSecs) {
    if (unixSecs <= 0) return L"-";
    std::time_t tt = (std::time_t)unixSecs;
    std::tm tmLocal{};
    if (localtime_s(&tmLocal, &tt) != 0) return L"-";
    wchar_t buf[32];
    swprintf_s(buf, L"%04d-%02d-%02d %02d:%02d",
               tmLocal.tm_year + 1900, tmLocal.tm_mon + 1, tmLocal.tm_mday,
               tmLocal.tm_hour, tmLocal.tm_min);
    return buf;
}

inline std::wstring FormatCount(uint64_t n) {
    std::wstring s = std::to_wstring(n);
    std::wstring out;
    out.reserve(s.size() + s.size() / 3);
    size_t len = s.size();
    for (size_t i = 0; i < len; ++i) {
        if (i > 0 && (len - i) % 3 == 0) out += L',';
        out += s[i];
    }
    return out;
}

// ---- JSON encoding & lightweight parsing ----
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
                    out += (char)c;
                }
                break;
        }
    }
    return out;
}

inline std::string JsonEscapeW(const std::wstring& w) {
    return JsonEscape(WideToUtf8(w));
}

inline std::string BuildIndexRequest(uint64_t id, const std::vector<std::wstring>& roots = {}) {
    std::string s = "{\"id\":" + std::to_string(id) + ",\"cmd\":\"index\"";
    if (!roots.empty()) {
        s += ",\"roots\":[";
        for (size_t i = 0; i < roots.size(); ++i) {
            if (i > 0) s += ',';
            s += '"' + JsonEscapeW(roots[i]) + '"';
        }
        s += ']';
    }
    s += "}";
    return s;
}

inline std::string BuildQueryRequest(
    uint64_t id,
    const std::wstring& query,
    const std::wstring& scope,
    size_t limit,
    const std::wstring& sortField,
    const std::wstring& sortOrder,
    bool includeDirs)
{
    std::string s = "{\"id\":" + std::to_string(id) +
        ",\"cmd\":\"query\",\"query\":\"" + JsonEscapeW(query) + "\"";
    if (!scope.empty()) {
        s += ",\"scope\":\"" + JsonEscapeW(scope) + "\"";
    }
    s += ",\"limit\":" + std::to_string(limit);
    if (!sortField.empty()) {
        s += ",\"sort\":\"" + JsonEscapeW(sortField) + "\"";
    }
    if (!sortOrder.empty()) {
        s += ",\"order\":\"" + JsonEscapeW(sortOrder) + "\"";
    }
    s += ",\"include_dirs\":" + std::string(includeDirs ? "true" : "false") + "}";
    return s;
}

inline std::string BuildStatusRequest(uint64_t id) {
    return "{\"id\":" + std::to_string(id) + ",\"cmd\":\"status\"}";
}

inline std::string BuildCancelRequest(uint64_t id) {
    return "{\"id\":" + std::to_string(id) + ",\"cmd\":\"cancel\"}";
}

inline std::string BuildShutdownRequest(uint64_t id) {
    return "{\"id\":" + std::to_string(id) + ",\"cmd\":\"shutdown\"}";
}

namespace detail {

inline void SkipWs(const std::string& s, size_t& i) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) i++;
}

inline bool ParseJsonString(const std::string& s, size_t& i, std::string& out) {
    SkipWs(s, i);
    if (i >= s.size() || s[i] != '"') return false;
    i++;
    out.clear();
    while (i < s.size()) {
        char c = s[i++];
        if (c == '"') return true;
        if (c == '\\') {
            if (i >= s.size()) return false;
            char esc = s[i++];
            switch (esc) {
                case '"':  out += '"'; break;
                case '\\': out += '\\'; break;
                case '/':  out += '/'; break;
                case 'b':  out += '\b'; break;
                case 'f':  out += '\f'; break;
                case 'n':  out += '\n'; break;
                case 'r':  out += '\r'; break;
                case 't':  out += '\t'; break;
                case 'u': {
                    if (i + 4 > s.size()) return false;
                    unsigned code = 0;
                    for (int k = 0; k < 4; ++k) {
                        char h = s[i++];
                        code <<= 4;
                        if (h >= '0' && h <= '9') code |= (unsigned)(h - '0');
                        else if (h >= 'a' && h <= 'f') code |= (unsigned)(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') code |= (unsigned)(h - 'A' + 10);
                        else return false;
                    }
                    if (code < 0x80) out += (char)code;
                    else if (code < 0x800) {
                        out += (char)(0xC0 | (code >> 6));
                        out += (char)(0x80 | (code & 0x3F));
                    } else {
                        out += (char)(0xE0 | (code >> 12));
                        out += (char)(0x80 | ((code >> 6) & 0x3F));
                        out += (char)(0x80 | (code & 0x3F));
                    }
                    break;
                }
                default: out += esc; break;
            }
        } else {
            out += c;
        }
    }
    return false;
}

inline bool SkipJsonValue(const std::string& s, size_t& i);

inline bool SkipJsonObject(const std::string& s, size_t& i) {
    SkipWs(s, i);
    if (i >= s.size() || s[i] != '{') return false;
    i++;
    SkipWs(s, i);
    if (i < s.size() && s[i] == '}') { i++; return true; }
    while (i < s.size()) {
        std::string key;
        if (!ParseJsonString(s, i, key)) return false;
        SkipWs(s, i);
        if (i >= s.size() || s[i] != ':') return false;
        i++;
        if (!SkipJsonValue(s, i)) return false;
        SkipWs(s, i);
        if (i < s.size() && s[i] == ',') { i++; continue; }
        if (i < s.size() && s[i] == '}') { i++; return true; }
        return false;
    }
    return false;
}

inline bool SkipJsonArray(const std::string& s, size_t& i) {
    SkipWs(s, i);
    if (i >= s.size() || s[i] != '[') return false;
    i++;
    SkipWs(s, i);
    if (i < s.size() && s[i] == ']') { i++; return true; }
    while (i < s.size()) {
        if (!SkipJsonValue(s, i)) return false;
        SkipWs(s, i);
        if (i < s.size() && s[i] == ',') { i++; continue; }
        if (i < s.size() && s[i] == ']') { i++; return true; }
        return false;
    }
    return false;
}

inline bool SkipJsonValue(const std::string& s, size_t& i) {
    SkipWs(s, i);
    if (i >= s.size()) return false;
    char c = s[i];
    if (c == '"') { std::string tmp; return ParseJsonString(s, i, tmp); }
    if (c == '{') return SkipJsonObject(s, i);
    if (c == '[') return SkipJsonArray(s, i);
    while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']' &&
           s[i] != ' ' && s[i] != '\t' && s[i] != '\r' && s[i] != '\n') {
        i++;
    }
    return true;
}

inline bool ParseJsonInt64(const std::string& s, size_t& i, int64_t& out) {
    SkipWs(s, i);
    size_t start = i;
    if (i < s.size() && s[i] == '-') i++;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') i++;
    if (i == start) return false;
    try {
        out = std::stoll(s.substr(start, i - start));
        return true;
    } catch (...) { return false; }
}

inline bool ParseJsonUInt64(const std::string& s, size_t& i, uint64_t& out) {
    SkipWs(s, i);
    size_t start = i;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') i++;
    if (i == start) return false;
    try {
        out = std::stoull(s.substr(start, i - start));
        return true;
    } catch (...) { return false; }
}

inline bool ParseJsonDouble(const std::string& s, size_t& i, double& out) {
    SkipWs(s, i);
    size_t start = i;
    if (i < s.size() && s[i] == '-') i++;
    while (i < s.size() && ((s[i] >= '0' && s[i] <= '9') || s[i] == '.' || s[i] == 'e' || s[i] == 'E' || s[i] == '+' || s[i] == '-')) i++;
    if (i == start) return false;
    try {
        out = std::stod(s.substr(start, i - start));
        return true;
    } catch (...) { return false; }
}

inline bool ParseJsonBool(const std::string& s, size_t& i, bool& out) {
    SkipWs(s, i);
    if (s.compare(i, 4, "true") == 0) { out = true; i += 4; return true; }
    if (s.compare(i, 5, "false") == 0) { out = false; i += 5; return true; }
    return false;
}

inline bool ParseHitObject(const std::string& s, size_t& i, FindItHit& hit) {
    SkipWs(s, i);
    if (i >= s.size() || s[i] != '{') return false;
    i++;
    SkipWs(s, i);
    if (i < s.size() && s[i] == '}') { i++; return true; }
    while (i < s.size()) {
        std::string key;
        if (!ParseJsonString(s, i, key)) return false;
        SkipWs(s, i);
        if (i >= s.size() || s[i] != ':') return false;
        i++;
        if (key == "path") {
            std::string v;
            if (!ParseJsonString(s, i, v)) return false;
            hit.path = Utf8ToWide(v);
            hit.folder = ParentFolderOf(hit.path);
        } else if (key == "name") {
            std::string v;
            if (!ParseJsonString(s, i, v)) return false;
            hit.name = Utf8ToWide(v);
        } else if (key == "size") {
            if (!ParseJsonUInt64(s, i, hit.size)) return false;
        } else if (key == "modified") {
            if (!ParseJsonInt64(s, i, hit.modified)) return false;
        } else if (key == "created") {
            if (!ParseJsonInt64(s, i, hit.created)) return false;
        } else if (key == "is_dir") {
            if (!ParseJsonBool(s, i, hit.isDir)) return false;
        } else if (key == "score") {
            if (!ParseJsonDouble(s, i, hit.score)) return false;
        } else {
            if (!SkipJsonValue(s, i)) return false;
        }
        SkipWs(s, i);
        if (i < s.size() && s[i] == ',') { i++; continue; }
        if (i < s.size() && s[i] == '}') { i++; return true; }
        return false;
    }
    return false;
}

} // namespace detail

struct ParsedEvent {
    std::string type;
    uint64_t id = 0;
    bool hasId = false;
    // progress / ready / status fields
    std::string state;
    std::string method;
    uint64_t files = 0;
    uint64_t dirs = 0;
    uint64_t errors = 0;
    uint64_t excludedDirs = 0;
    uint64_t durationMs = 0;
    bool cancelled = false;
    // results fields
    uint64_t total = 0;
    bool truncated = false;
    std::vector<FindItHit> hits;
    // error message
    std::string message;
};

inline bool ParseEventLine(const std::string& line, ParsedEvent& ev) {
    size_t i = 0;
    detail::SkipWs(line, i);
    if (i >= line.size() || line[i] != '{') return false;
    i++;
    detail::SkipWs(line, i);
    if (i < line.size() && line[i] == '}') return true;

    while (i < line.size()) {
        std::string key;
        if (!detail::ParseJsonString(line, i, key)) return false;
        detail::SkipWs(line, i);
        if (i >= line.size() || line[i] != ':') return false;
        i++;

        if (key == "type") {
            if (!detail::ParseJsonString(line, i, ev.type)) return false;
        } else if (key == "id") {
            if (!detail::ParseJsonUInt64(line, i, ev.id)) return false;
            ev.hasId = true;
        } else if (key == "state") {
            if (!detail::ParseJsonString(line, i, ev.state)) return false;
        } else if (key == "method") {
            if (!detail::ParseJsonString(line, i, ev.method)) return false;
        } else if (key == "files") {
            if (!detail::ParseJsonUInt64(line, i, ev.files)) return false;
        } else if (key == "dirs") {
            if (!detail::ParseJsonUInt64(line, i, ev.dirs)) return false;
        } else if (key == "errors") {
            if (!detail::ParseJsonUInt64(line, i, ev.errors)) return false;
        } else if (key == "excluded_dirs") {
            if (!detail::ParseJsonUInt64(line, i, ev.excludedDirs)) return false;
        } else if (key == "duration_ms") {
            if (!detail::ParseJsonUInt64(line, i, ev.durationMs)) return false;
        } else if (key == "cancelled") {
            if (!detail::ParseJsonBool(line, i, ev.cancelled)) return false;
        } else if (key == "total") {
            if (!detail::ParseJsonUInt64(line, i, ev.total)) return false;
        } else if (key == "truncated") {
            if (!detail::ParseJsonBool(line, i, ev.truncated)) return false;
        } else if (key == "message") {
            if (!detail::ParseJsonString(line, i, ev.message)) return false;
        } else if (key == "hits") {
            detail::SkipWs(line, i);
            if (i >= line.size() || line[i] != '[') return false;
            i++;
            detail::SkipWs(line, i);
            if (i < line.size() && line[i] == ']') {
                i++;
            } else {
                while (i < line.size()) {
                    FindItHit hit;
                    if (!detail::ParseHitObject(line, i, hit)) return false;
                    ev.hits.push_back(std::move(hit));
                    detail::SkipWs(line, i);
                    if (i < line.size() && line[i] == ',') { i++; continue; }
                    if (i < line.size() && line[i] == ']') { i++; break; }
                    return false;
                }
            }
        } else {
            if (!detail::SkipJsonValue(line, i)) return false;
        }

        detail::SkipWs(line, i);
        if (i < line.size() && line[i] == ',') { i++; continue; }
        if (i < line.size() && line[i] == '}') { i++; return true; }
        return false;
    }
    return false;
}

// ---- Duplicate finder protocol (FindIt "duplicates" sidecar commands) ----

struct DupeFile {
    std::wstring path;
    std::wstring name;
    std::wstring folder;
    int64_t modified = 0;
    uint64_t volume = 0;
    std::wstring fileId;
    uint64_t links = 1;
    bool checked = false;
};

struct DupeGroup {
    uint64_t size = 0;
    uint64_t wasted = 0;
    std::wstring hash;
    bool expanded = true;
    std::vector<DupeFile> files;
};

struct DupeStats {
    uint64_t filesInScope = 0;
    uint64_t sizeCandidates = 0;
    uint64_t cloudSkipped = 0;
    uint64_t hardlinksSkipped = 0;
    uint64_t partialCacheHits = 0;
    uint64_t fullCacheHits = 0;
    uint64_t bytesHashed = 0;
    uint64_t errors = 0;
    uint64_t groups = 0;
    uint64_t duplicateFiles = 0;
    uint64_t wastedBytes = 0;
    uint64_t durationMs = 0;
};

struct DupeResults {
    uint64_t requestId = 0;
    bool ok = false;
    bool cancelled = false;
    std::vector<DupeGroup> groups;
    DupeStats stats;
};

struct DupeProgress {
    uint64_t requestId = 0;
    std::wstring stage;
    uint64_t stageDone = 0;
    uint64_t stageTotal = 0;
    uint64_t filesHashed = 0;
    uint64_t bytesHashed = 0;
    uint64_t cloudSkipped = 0;
    uint64_t hardlinksSkipped = 0;
    uint64_t groups = 0;
    uint64_t wastedBytes = 0;
};

struct DupeActionItem {
    std::wstring path;
    bool ok = false;
    std::wstring message;
};

struct DupeActionResult {
    uint64_t requestId = 0;
    std::string type;      // "duplicates_recycle" or "duplicates_hardlink"
    bool ok = false;
    uint64_t succeeded = 0;
    uint64_t failed = 0;
    std::vector<DupeActionItem> items;
};

inline std::string BuildDuplicatesRequest(uint64_t id, const std::wstring& scope, uint64_t minSize = 1) {
    std::string s = "{\"id\":" + std::to_string(id) + ",\"cmd\":\"duplicates\"";
    if (!scope.empty()) s += ",\"scope\":\"" + JsonEscapeW(scope) + "\"";
    s += ",\"min_size\":" + std::to_string(minSize) + "}";
    return s;
}

inline std::string BuildDuplicatesCancelRequest(uint64_t id) {
    return "{\"id\":" + std::to_string(id) + ",\"cmd\":\"duplicates_cancel\"}";
}

inline std::string BuildPathsArray(const std::vector<std::wstring>& paths) {
    std::string s = "[";
    for (size_t i = 0; i < paths.size(); ++i) {
        if (i > 0) s += ',';
        s += '"' + JsonEscapeW(paths[i]) + '"';
    }
    s += "]";
    return s;
}

inline std::string BuildDuplicatesRecycleRequest(uint64_t id, const std::vector<std::wstring>& paths) {
    return "{\"id\":" + std::to_string(id) + ",\"cmd\":\"duplicates_recycle\",\"paths\":" + BuildPathsArray(paths) + "}";
}

inline std::string BuildDuplicatesHardlinkRequest(uint64_t id, const std::wstring& keep, const std::vector<std::wstring>& paths) {
    return "{\"id\":" + std::to_string(id) + ",\"cmd\":\"duplicates_hardlink\",\"keep\":\"" + JsonEscapeW(keep) +
           "\",\"paths\":" + BuildPathsArray(paths) + "}";
}

namespace detail {

inline bool ParseDupeFileObject(const std::string& s, size_t& i, DupeFile& f) {
    SkipWs(s, i);
    if (i >= s.size() || s[i] != '{') return false;
    i++;
    SkipWs(s, i);
    if (i < s.size() && s[i] == '}') { i++; return true; }
    while (i < s.size()) {
        std::string key;
        if (!ParseJsonString(s, i, key)) return false;
        SkipWs(s, i);
        if (i >= s.size() || s[i] != ':') return false;
        i++;
        if (key == "path") {
            std::string v;
            if (!ParseJsonString(s, i, v)) return false;
            f.path = Utf8ToWide(v);
            f.folder = ParentFolderOf(f.path);
        } else if (key == "name") {
            std::string v;
            if (!ParseJsonString(s, i, v)) return false;
            f.name = Utf8ToWide(v);
        } else if (key == "modified") {
            if (!ParseJsonInt64(s, i, f.modified)) return false;
        } else if (key == "volume") {
            if (!ParseJsonUInt64(s, i, f.volume)) return false;
        } else if (key == "file_id") {
            std::string v;
            if (!ParseJsonString(s, i, v)) return false;
            f.fileId = Utf8ToWide(v);
        } else if (key == "links") {
            if (!ParseJsonUInt64(s, i, f.links)) return false;
        } else {
            if (!SkipJsonValue(s, i)) return false;
        }
        SkipWs(s, i);
        if (i < s.size() && s[i] == ',') { i++; continue; }
        if (i < s.size() && s[i] == '}') { i++; return true; }
        return false;
    }
    return false;
}

inline bool ParseDupeGroupObject(const std::string& s, size_t& i, DupeGroup& g) {
    SkipWs(s, i);
    if (i >= s.size() || s[i] != '{') return false;
    i++;
    SkipWs(s, i);
    if (i < s.size() && s[i] == '}') { i++; return true; }
    while (i < s.size()) {
        std::string key;
        if (!ParseJsonString(s, i, key)) return false;
        SkipWs(s, i);
        if (i >= s.size() || s[i] != ':') return false;
        i++;
        if (key == "size") {
            if (!ParseJsonUInt64(s, i, g.size)) return false;
        } else if (key == "wasted") {
            if (!ParseJsonUInt64(s, i, g.wasted)) return false;
        } else if (key == "hash") {
            std::string v;
            if (!ParseJsonString(s, i, v)) return false;
            g.hash = Utf8ToWide(v);
        } else if (key == "files") {
            SkipWs(s, i);
            if (i >= s.size() || s[i] != '[') return false;
            i++;
            SkipWs(s, i);
            if (i < s.size() && s[i] == ']') {
                i++;
            } else {
                while (i < s.size()) {
                    DupeFile f;
                    if (!ParseDupeFileObject(s, i, f)) return false;
                    g.files.push_back(std::move(f));
                    SkipWs(s, i);
                    if (i < s.size() && s[i] == ',') { i++; continue; }
                    if (i < s.size() && s[i] == ']') { i++; break; }
                    return false;
                }
            }
        } else {
            if (!SkipJsonValue(s, i)) return false;
        }
        SkipWs(s, i);
        if (i < s.size() && s[i] == ',') { i++; continue; }
        if (i < s.size() && s[i] == '}') { i++; return true; }
        return false;
    }
    return false;
}

inline bool ParseDupeStatsObject(const std::string& s, size_t& i, DupeStats& st) {
    SkipWs(s, i);
    if (i >= s.size() || s[i] != '{') return false;
    i++;
    SkipWs(s, i);
    if (i < s.size() && s[i] == '}') { i++; return true; }
    while (i < s.size()) {
        std::string key;
        if (!ParseJsonString(s, i, key)) return false;
        SkipWs(s, i);
        if (i >= s.size() || s[i] != ':') return false;
        i++;
        uint64_t* dst = nullptr;
        if (key == "files_in_scope") dst = &st.filesInScope;
        else if (key == "size_candidates") dst = &st.sizeCandidates;
        else if (key == "cloud_skipped") dst = &st.cloudSkipped;
        else if (key == "hardlinks_skipped") dst = &st.hardlinksSkipped;
        else if (key == "partial_cache_hits") dst = &st.partialCacheHits;
        else if (key == "full_cache_hits") dst = &st.fullCacheHits;
        else if (key == "bytes_hashed") dst = &st.bytesHashed;
        else if (key == "errors") dst = &st.errors;
        else if (key == "groups") dst = &st.groups;
        else if (key == "duplicate_files") dst = &st.duplicateFiles;
        else if (key == "wasted_bytes") dst = &st.wastedBytes;
        else if (key == "duration_ms") dst = &st.durationMs;
        if (dst) {
            if (!ParseJsonUInt64(s, i, *dst)) return false;
        } else {
            if (!SkipJsonValue(s, i)) return false;
        }
        SkipWs(s, i);
        if (i < s.size() && s[i] == ',') { i++; continue; }
        if (i < s.size() && s[i] == '}') { i++; return true; }
        return false;
    }
    return false;
}

// Walk top-level keys of a JSON object line, calling fn(key, s, i) positioned at the value.
template <typename Fn>
inline bool ForEachTopLevelKey(const std::string& line, Fn fn) {
    size_t i = 0;
    SkipWs(line, i);
    if (i >= line.size() || line[i] != '{') return false;
    i++;
    SkipWs(line, i);
    if (i < line.size() && line[i] == '}') return true;
    while (i < line.size()) {
        std::string key;
        if (!ParseJsonString(line, i, key)) return false;
        SkipWs(line, i);
        if (i >= line.size() || line[i] != ':') return false;
        i++;
        if (!fn(key, line, i)) return false;
        SkipWs(line, i);
        if (i < line.size() && line[i] == ',') { i++; continue; }
        if (i < line.size() && line[i] == '}') { i++; return true; }
        return false;
    }
    return false;
}

} // namespace detail

// Returns true if the line is a duplicates progress event.
inline bool ParseDupeProgressLine(const std::string& line, DupeProgress& p) {
    if (line.find("\"dupes_progress\"") == std::string::npos) return false;
    bool isProgress = false;
    bool ok = detail::ForEachTopLevelKey(line, [&](const std::string& key, const std::string& s, size_t& i) {
        if (key == "event") {
            std::string v;
            if (!detail::ParseJsonString(s, i, v)) return false;
            isProgress = (v == "dupes_progress");
            return true;
        }
        if (key == "id") return detail::ParseJsonUInt64(s, i, p.requestId);
        if (key == "stage") {
            std::string v;
            if (!detail::ParseJsonString(s, i, v)) return false;
            p.stage = Utf8ToWide(v);
            return true;
        }
        uint64_t* dst = nullptr;
        if (key == "stage_done") dst = &p.stageDone;
        else if (key == "stage_total") dst = &p.stageTotal;
        else if (key == "files_hashed") dst = &p.filesHashed;
        else if (key == "bytes_hashed") dst = &p.bytesHashed;
        else if (key == "cloud_skipped") dst = &p.cloudSkipped;
        else if (key == "hardlinks_skipped") dst = &p.hardlinksSkipped;
        else if (key == "groups") dst = &p.groups;
        else if (key == "wasted_bytes") dst = &p.wastedBytes;
        if (dst) return detail::ParseJsonUInt64(s, i, *dst);
        return detail::SkipJsonValue(s, i);
    });
    return ok && isProgress;
}

// Returns true if the line is a duplicates result.
inline bool ParseDupeResultsLine(const std::string& line, DupeResults& r) {
    if (line.find("\"type\":\"duplicates\"") == std::string::npos) return false;
    bool isResult = false;
    bool ok = detail::ForEachTopLevelKey(line, [&](const std::string& key, const std::string& s, size_t& i) {
        if (key == "type") {
            std::string v;
            if (!detail::ParseJsonString(s, i, v)) return false;
            isResult = (v == "duplicates");
            return true;
        }
        if (key == "id") return detail::ParseJsonUInt64(s, i, r.requestId);
        if (key == "ok") return detail::ParseJsonBool(s, i, r.ok);
        if (key == "cancelled") return detail::ParseJsonBool(s, i, r.cancelled);
        if (key == "stats") return detail::ParseDupeStatsObject(s, i, r.stats);
        if (key == "groups") {
            detail::SkipWs(s, i);
            if (i >= s.size() || s[i] != '[') return false;
            i++;
            detail::SkipWs(s, i);
            if (i < s.size() && s[i] == ']') { i++; return true; }
            while (i < s.size()) {
                DupeGroup g;
                if (!detail::ParseDupeGroupObject(s, i, g)) return false;
                r.groups.push_back(std::move(g));
                detail::SkipWs(s, i);
                if (i < s.size() && s[i] == ',') { i++; continue; }
                if (i < s.size() && s[i] == ']') { i++; return true; }
                return false;
            }
            return false;
        }
        return detail::SkipJsonValue(s, i);
    });
    return ok && isResult;
}

// Returns true if the line is a duplicates_recycle / duplicates_hardlink response.
inline bool ParseDupeActionLine(const std::string& line, DupeActionResult& a) {
    if (line.find("\"type\":\"duplicates_recycle\"") == std::string::npos &&
        line.find("\"type\":\"duplicates_hardlink\"") == std::string::npos) return false;
    bool isAction = false;
    bool ok = detail::ForEachTopLevelKey(line, [&](const std::string& key, const std::string& s, size_t& i) {
        if (key == "type") {
            std::string v;
            if (!detail::ParseJsonString(s, i, v)) return false;
            a.type = v;
            isAction = (v == "duplicates_recycle" || v == "duplicates_hardlink");
            return true;
        }
        if (key == "id") return detail::ParseJsonUInt64(s, i, a.requestId);
        if (key == "ok") return detail::ParseJsonBool(s, i, a.ok);
        if (key == "succeeded") return detail::ParseJsonUInt64(s, i, a.succeeded);
        if (key == "failed") return detail::ParseJsonUInt64(s, i, a.failed);
        if (key == "results") {
            detail::SkipWs(s, i);
            if (i >= s.size() || s[i] != '[') return false;
            i++;
            detail::SkipWs(s, i);
            if (i < s.size() && s[i] == ']') { i++; return true; }
            while (i < s.size()) {
                DupeActionItem item;
                detail::SkipWs(s, i);
                if (i >= s.size() || s[i] != '{') return false;
                i++;
                detail::SkipWs(s, i);
                if (i < s.size() && s[i] == '}') {
                    i++;
                } else {
                    while (i < s.size()) {
                        std::string k2;
                        if (!detail::ParseJsonString(s, i, k2)) return false;
                        detail::SkipWs(s, i);
                        if (i >= s.size() || s[i] != ':') return false;
                        i++;
                        if (k2 == "path") {
                            std::string v;
                            if (!detail::ParseJsonString(s, i, v)) return false;
                            item.path = Utf8ToWide(v);
                        } else if (k2 == "ok") {
                            if (!detail::ParseJsonBool(s, i, item.ok)) return false;
                        } else if (k2 == "message") {
                            std::string v;
                            if (!detail::ParseJsonString(s, i, v)) return false;
                            item.message = Utf8ToWide(v);
                        } else {
                            if (!detail::SkipJsonValue(s, i)) return false;
                        }
                        detail::SkipWs(s, i);
                        if (i < s.size() && s[i] == ',') { i++; continue; }
                        if (i < s.size() && s[i] == '}') { i++; break; }
                        return false;
                    }
                }
                a.items.push_back(std::move(item));
                detail::SkipWs(s, i);
                if (i < s.size() && s[i] == ',') { i++; continue; }
                if (i < s.size() && s[i] == ']') { i++; return true; }
                return false;
            }
            return false;
        }
        return detail::SkipJsonValue(s, i);
    });
    return ok && isAction;
}

// ---- Duplicate selection logic (shared by the panel and tests) ----

enum class DupeKeepMode { Newest, Oldest, ShortestPath };

inline size_t DupeCheckedCount(const DupeGroup& g) {
    size_t n = 0;
    for (const auto& f : g.files) if (f.checked) n++;
    return n;
}

// Auto-select duplicates for removal, always leaving at least one copy per group unchecked.
inline void DupeAutoSelect(std::vector<DupeGroup>& groups, DupeKeepMode mode) {
    for (auto& g : groups) {
        if (g.files.empty()) continue;
        size_t keep = 0;
        for (size_t i = 1; i < g.files.size(); ++i) {
            const DupeFile& a = g.files[i];
            const DupeFile& b = g.files[keep];
            bool better = false;
            switch (mode) {
                case DupeKeepMode::Newest: better = a.modified > b.modified; break;
                case DupeKeepMode::Oldest: better = a.modified < b.modified; break;
                case DupeKeepMode::ShortestPath:
                    better = a.path.size() < b.path.size() ||
                             (a.path.size() == b.path.size() && a.path < b.path);
                    break;
            }
            if (better) keep = i;
        }
        for (size_t i = 0; i < g.files.size(); ++i) g.files[i].checked = (i != keep);
    }
}

// Toggle a file's checkbox. Checking is refused if it would check every copy in the group.
// Returns true if the state changed.
inline bool DupeToggleChecked(DupeGroup& g, size_t idx) {
    if (idx >= g.files.size()) return false;
    if (!g.files[idx].checked && DupeCheckedCount(g) + 1 >= g.files.size()) return false;
    g.files[idx].checked = !g.files[idx].checked;
    return true;
}

// Index of the copy to keep in a group: the first unchecked file (or npos).
inline size_t DupeKeptIndex(const DupeGroup& g) {
    for (size_t i = 0; i < g.files.size(); ++i) if (!g.files[i].checked) return i;
    return (size_t)-1;
}

// Remove paths (case-insensitive) from groups; recompute wasted space; drop groups with < 2 files.
inline void DupeRemovePaths(std::vector<DupeGroup>& groups, const std::vector<std::wstring>& paths) {
    auto lower = [](std::wstring s) {
        for (auto& c : s) c = (wchar_t)towlower(c);
        return s;
    };
    std::vector<std::wstring> gone;
    for (const auto& p : paths) gone.push_back(lower(p));
    for (auto& g : groups) {
        g.files.erase(std::remove_if(g.files.begin(), g.files.end(), [&](const DupeFile& f) {
            std::wstring lp = lower(f.path);
            return std::find(gone.begin(), gone.end(), lp) != gone.end();
        }), g.files.end());
        g.wasted = g.files.size() >= 2 ? (uint64_t)(g.files.size() - 1) * g.size : 0;
    }
    groups.erase(std::remove_if(groups.begin(), groups.end(), [](const DupeGroup& g) {
        return g.files.size() < 2;
    }), groups.end());
}

// Locate bin\findit.exe beside the current executable (or fallback locations).
inline std::wstring FindExePath() {
    wchar_t modPath[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, modPath, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        std::wstring dir = ParentFolderOf(modPath);
        if (!dir.empty()) {
            std::wstring beside = dir + L"\\findit.exe";
            if (GetFileAttributesW(beside.c_str()) != INVALID_FILE_ATTRIBUTES) return beside;
            std::wstring parent = ParentFolderOf(dir);
            if (!parent.empty()) {
                std::wstring inBin = parent + L"\\bin\\findit.exe";
                if (GetFileAttributesW(inBin.c_str()) != INVALID_FILE_ATTRIBUTES) return inBin;
            }
        }
    }
    const wchar_t* fallbacks[] = {
        L"bin\\findit.exe",
        L"findit\\target\\release\\findit.exe"
    };
    for (const wchar_t* f : fallbacks) {
        if (GetFileAttributesW(f) != INVALID_FILE_ATTRIBUTES) return f;
    }
    return {};
}

// ---- Sidecar Client ----
inline std::string BuildDuplicatesForQueryRequest(uint64_t id, const std::wstring& query, const std::wstring& scope,
                                                  const std::wstring& sortField, const std::wstring& sortOrder,
                                                  uint64_t minSize = 1) {
    std::string s = "{\"id\":" + std::to_string(id) + ",\"cmd\":\"duplicates\"";
    s += ",\"query\":\"" + JsonEscapeW(query) + "\"";
    if (!scope.empty()) s += ",\"scope\":\"" + JsonEscapeW(scope) + "\"";
    if (!sortField.empty()) s += ",\"sort\":\"" + JsonEscapeW(sortField) + "\"";
    if (!sortOrder.empty()) s += ",\"order\":\"" + JsonEscapeW(sortOrder) + "\"";
    s += ",\"min_size\":" + std::to_string(minSize) + "}";
    return s;
}

// Duplicate scan over an explicit list of file paths (compared only with each other).
inline std::string BuildDuplicatesForPathsRequest(uint64_t id, const std::vector<std::wstring>& paths, uint64_t minSize = 1) {
    std::string s = "{\"id\":" + std::to_string(id) + ",\"cmd\":\"duplicates\"";
    s += ",\"paths\":" + BuildPathsArray(paths);
    s += ",\"min_size\":" + std::to_string(minSize) + "}";
    return s;
}

class FindItClient {
public:
    FindItClient() = default;
    ~FindItClient() { Stop(); }

    FindItClient(const FindItClient&) = delete;
    FindItClient& operator=(const FindItClient&) = delete;

    bool Start(HWND notifyHwnd, UINT notifyMsg, const std::wstring& exeOverride = L"", const std::wstring& extraArgs = L"") {
        Stop();
        std::wstring exe = exeOverride.empty() ? FindExePath() : exeOverride;
        if (exe.empty()) {
            std::lock_guard<std::mutex> lk(mu_);
            status_.available = false;
            status_.running = false;
            status_.state = L"unavailable";
            return false;
        }

        SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
        HANDLE stdinRd = nullptr, stdinWr = nullptr;
        HANDLE stdoutRd = nullptr, stdoutWr = nullptr;
        if (!CreatePipe(&stdinRd, &stdinWr, &sa, 0)) return false;
        if (!CreatePipe(&stdoutRd, &stdoutWr, &sa, 0)) {
            CloseHandle(stdinRd); CloseHandle(stdinWr);
            return false;
        }
        SetHandleInformation(stdinWr, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(stdoutRd, HANDLE_FLAG_INHERIT, 0);

        // Attach child to a Job Object with KILL_ON_JOB_CLOSE so it never orphans.
        HANDLE job = CreateJobObjectW(nullptr, nullptr);
        if (job) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
            jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
        }

        std::wstring cmd = L"\"" + exe + L"\" --serve";
        if (!extraArgs.empty()) {
            cmd += L" ";
            cmd += extraArgs;
        }

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = stdinRd;
        si.hStdOutput = stdoutWr;
        si.hStdError = GetStdHandle(STD_ERROR_HANDLE);

        PROCESS_INFORMATION pi{};
        BOOL ok = CreateProcessW(
            nullptr, cmd.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);

        CloseHandle(stdinRd);
        CloseHandle(stdoutWr);

        if (!ok) {
            CloseHandle(stdinWr);
            CloseHandle(stdoutRd);
            if (job) CloseHandle(job);
            std::lock_guard<std::mutex> lk(mu_);
            status_.available = false;
            status_.running = false;
            status_.state = L"unavailable";
            return false;
        }

        if (job) {
            AssignProcessToJobObject(job, pi.hProcess);
        }
        CloseHandle(pi.hThread);

        {
            std::lock_guard<std::mutex> lk(mu_);
            notifyHwnd_ = notifyHwnd;
            notifyMsg_ = notifyMsg;
            job_ = job;
            proc_ = pi.hProcess;
            stdinWr_ = stdinWr;
            stdoutRd_ = stdoutRd;
            status_.available = true;
            status_.running = true;
            status_.state = L"indexing";
        }
        stopping_.store(false);
        reader_ = std::thread(&FindItClient::ReaderLoop, this);
        return true;
    }

    void Stop() {
        stopping_.store(true);
        HANDLE proc = nullptr;
        HANDLE stdinWr = nullptr;
        HANDLE stdoutRd = nullptr;
        HANDLE job = nullptr;

        {
            std::lock_guard<std::mutex> lk(mu_);
            if (stdinWr_) {
                std::string bye = BuildShutdownRequest(++nextId_) + "\n";
                DWORD written = 0;
                WriteFile(stdinWr_, bye.data(), (DWORD)bye.size(), &written, nullptr);
            }
            stdinWr = stdinWr_;   stdinWr_ = nullptr;
            stdoutRd = stdoutRd_; stdoutRd_ = nullptr;
            proc = proc_;         proc_ = nullptr;
            job = job_;           job_ = nullptr;
            status_.running = false;
        }

        if (stdinWr) CloseHandle(stdinWr);
        if (proc) {
            if (WaitForSingleObject(proc, 400) == WAIT_TIMEOUT) {
                TerminateProcess(proc, 0);
                WaitForSingleObject(proc, 200);
            }
            CloseHandle(proc);
        }
        if (stdoutRd) CloseHandle(stdoutRd);
        if (job) CloseHandle(job);

        if (reader_.joinable()) reader_.join();
        cv_.notify_all();
    }

    bool IsRunning() const {
        std::lock_guard<std::mutex> lk(mu_);
        return status_.running && stdinWr_ != nullptr;
    }

    bool IsReady() const {
        std::lock_guard<std::mutex> lk(mu_);
        return status_.running && (status_.state == L"ready" || status_.files > 0);
    }

    FindItStatus GetStatus() const {
        std::lock_guard<std::mutex> lk(mu_);
        return status_;
    }

    FindItResults GetLatestResults() const {
        std::lock_guard<std::mutex> lk(mu_);
        return latestResults_;
    }

    uint64_t RequestIndex(const std::vector<std::wstring>& roots = {}) {
        std::lock_guard<std::mutex> lk(mu_);
        if (!stdinWr_) return 0;
        uint64_t id = ++nextId_;
        status_.state = L"indexing";
        SendLineLocked(BuildIndexRequest(id, roots));
        return id;
    }

    uint64_t RequestQuery(
        const std::wstring& query,
        const std::wstring& scope,
        size_t limit,
        const std::wstring& sortField = L"relevance",
        const std::wstring& sortOrder = L"desc",
        bool includeDirs = true)
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!stdinWr_) return 0;
        uint64_t id = ++nextId_;
        SendLineLocked(BuildQueryRequest(id, query, scope, limit, sortField, sortOrder, includeDirs));
        return id;
    }

    uint64_t RequestStatus() {
        std::lock_guard<std::mutex> lk(mu_);
        if (!stdinWr_) return 0;
        uint64_t id = ++nextId_;
        SendLineLocked(BuildStatusRequest(id));
        return id;
    }

    uint64_t RequestDuplicates(const std::wstring& scope, uint64_t minSize = 1) {
        std::lock_guard<std::mutex> lk(mu_);
        if (!stdinWr_) return 0;
        uint64_t id = ++nextId_;
        dupProgress_ = {};
        SendLineLocked(BuildDuplicatesRequest(id, scope, minSize));
        return id;
    }

    uint64_t RequestDuplicatesForQuery(const std::wstring& query, const std::wstring& scope,
                                       const std::wstring& sortField, const std::wstring& sortOrder, uint64_t minSize = 1) {
        std::lock_guard<std::mutex> lk(mu_);
        if (!stdinWr_) return 0;
        uint64_t id = ++nextId_;
        dupProgress_ = {};
        SendLineLocked(BuildDuplicatesForQueryRequest(id, query, scope, sortField, sortOrder, minSize));
        return id;
    }

    uint64_t RequestDuplicatesForPaths(const std::vector<std::wstring>& paths, uint64_t minSize = 1) {
        std::lock_guard<std::mutex> lk(mu_);
        if (!stdinWr_ || paths.empty()) return 0;
        uint64_t id = ++nextId_;
        dupProgress_ = {};
        SendLineLocked(BuildDuplicatesForPathsRequest(id, paths, minSize));
        return id;
    }

    uint64_t RequestDuplicatesCancel() {
        std::lock_guard<std::mutex> lk(mu_);
        if (!stdinWr_) return 0;
        uint64_t id = ++nextId_;
        SendLineLocked(BuildDuplicatesCancelRequest(id));
        return id;
    }

    uint64_t RequestDuplicatesRecycle(const std::vector<std::wstring>& paths) {
        std::lock_guard<std::mutex> lk(mu_);
        if (!stdinWr_ || paths.empty()) return 0;
        uint64_t id = ++nextId_;
        SendLineLocked(BuildDuplicatesRecycleRequest(id, paths));
        return id;
    }

    uint64_t RequestDuplicatesHardlink(const std::wstring& keep, const std::vector<std::wstring>& paths) {
        std::lock_guard<std::mutex> lk(mu_);
        if (!stdinWr_ || keep.empty() || paths.empty()) return 0;
        uint64_t id = ++nextId_;
        SendLineLocked(BuildDuplicatesHardlinkRequest(id, keep, paths));
        return id;
    }

    DupeProgress GetDupeProgress() const {
        std::lock_guard<std::mutex> lk(mu_);
        return dupProgress_;
    }

    DupeResults GetDupeResults() const {
        std::lock_guard<std::mutex> lk(mu_);
        return dupResults_;
    }

    DupeActionResult GetDupeAction() const {
        std::lock_guard<std::mutex> lk(mu_);
        return dupAction_;
    }

    uint64_t RequestCancel() {
        std::lock_guard<std::mutex> lk(mu_);
        if (!stdinWr_) return 0;
        uint64_t id = ++nextId_;
        SendLineLocked(BuildCancelRequest(id));
        return id;
    }

    // Synchronous query helper for FXP's Tier 1 (Ctrl+F) background search thread and tests.
    bool QuerySync(
        const std::wstring& query,
        const std::wstring& scope,
        size_t limit,
        FindItResults& out,
        const std::atomic<bool>& cancel,
        uint32_t timeoutMs = 10000,
        const std::wstring& sortField = L"relevance",
        const std::wstring& sortOrder = L"desc",
        bool includeDirs = true)
    {
        uint64_t reqId = 0;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (!stdinWr_ || !status_.running) return false;
            reqId = ++nextId_;
            syncTargetId_ = reqId;
            syncReady_ = false;
            if (!SendLineLocked(BuildQueryRequest(reqId, query, scope, limit, sortField, sortOrder, includeDirs))) {
                syncTargetId_ = 0;
                return false;
            }
        }

        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        std::unique_lock<std::mutex> lk(mu_);
        while (!syncReady_ && status_.running && !cancel.load()) {
            if (cv_.wait_until(lk, deadline) == std::cv_status::timeout) break;
        }
        bool ok = syncReady_ && !cancel.load();
        if (ok) out = std::move(syncResult_);
        syncTargetId_ = 0;
        syncReady_ = false;
        return ok;
    }

    // Wait until the sidecar emits a "ready" event (mainly for tests).
    bool WaitUntilReady(uint32_t timeoutMs = 10000) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        std::unique_lock<std::mutex> lk(mu_);
        while (status_.running && status_.state != L"ready") {
            if (cv_.wait_until(lk, deadline) == std::cv_status::timeout) break;
        }
        return status_.state == L"ready";
    }

private:
    bool SendLineLocked(const std::string& json) {
        if (!stdinWr_) return false;
        std::string line = json + "\n";
        DWORD written = 0;
        return WriteFile(stdinWr_, line.data(), (DWORD)line.size(), &written, nullptr) != 0 &&
               written == (DWORD)line.size();
    }

    void NotifyLocked(WPARAM kind) {
        if (notifyHwnd_ && IsWindow(notifyHwnd_)) {
            PostMessageW(notifyHwnd_, notifyMsg_, kind, 0);
        }
    }

    void ReaderLoop() {
        HANDLE rd = nullptr;
        {
            std::lock_guard<std::mutex> lk(mu_);
            rd = stdoutRd_;
        }
        if (!rd) return;

        std::string pending;
        pending.reserve(16384);
        char buf[8192];
        DWORD got = 0;

        while (!stopping_.load() && ReadFile(rd, buf, sizeof(buf), &got, nullptr) && got > 0) {
            pending.append(buf, buf + got);
            size_t start = 0;
            while (true) {
                size_t nl = pending.find('\n', start);
                if (nl == std::string::npos) break;
                std::string line = pending.substr(start, nl - start);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                start = nl + 1;
                if (!line.empty()) HandleLine(line);
            }
            if (start > 0) pending.erase(0, start);
        }

        {
            std::lock_guard<std::mutex> lk(mu_);
            status_.running = false;
            NotifyLocked(EVENT_EXITED);
        }
        cv_.notify_all();
    }

    void HandleLine(const std::string& line) {
        if (line.find("dup") != std::string::npos) {
            DupeProgress dp;
            if (ParseDupeProgressLine(line, dp)) {
                std::lock_guard<std::mutex> lk(mu_);
                dupProgress_ = std::move(dp);
                NotifyLocked(EVENT_DUP_PROGRESS);
                return;
            }
            DupeResults dr;
            if (ParseDupeResultsLine(line, dr)) {
                std::lock_guard<std::mutex> lk(mu_);
                dupResults_ = std::move(dr);
                NotifyLocked(EVENT_DUP_RESULTS);
                cv_.notify_all();
                return;
            }
            DupeActionResult da;
            if (ParseDupeActionLine(line, da)) {
                std::lock_guard<std::mutex> lk(mu_);
                dupAction_ = std::move(da);
                NotifyLocked(EVENT_DUP_ACTION);
                cv_.notify_all();
                return;
            }
        }
        ParsedEvent ev;
        if (!ParseEventLine(line, ev)) return;

        std::lock_guard<std::mutex> lk(mu_);
        if (ev.type == "progress") {
            status_.state = L"indexing";
            status_.files = ev.files;
            status_.dirs = ev.dirs;
            status_.errors = ev.errors;
            NotifyLocked(EVENT_PROGRESS);
        } else if (ev.type == "ready") {
            status_.state = L"ready";
            status_.method = Utf8ToWide(ev.method);
            status_.files = ev.files;
            status_.dirs = ev.dirs;
            status_.errors = ev.errors;
            status_.excludedDirs = ev.excludedDirs;
            status_.durationMs = ev.durationMs;
            NotifyLocked(EVENT_READY);
            cv_.notify_all();
        } else if (ev.type == "status") {
            status_.state = Utf8ToWide(ev.state);
            status_.method = Utf8ToWide(ev.method);
            status_.files = ev.files;
            status_.dirs = ev.dirs;
            status_.excludedDirs = ev.excludedDirs;
            NotifyLocked(EVENT_STATUS);
            cv_.notify_all();
        } else if (ev.type == "results") {
            FindItResults res;
            res.requestId = ev.id;
            res.total = ev.total;
            res.truncated = ev.truncated;
            res.durationMs = ev.durationMs;
            res.hits = std::move(ev.hits);

            if (syncTargetId_ != 0 && ev.hasId && ev.id == syncTargetId_) {
                syncResult_ = std::move(res);
                syncReady_ = true;
                cv_.notify_all();
            } else {
                latestResults_ = std::move(res);
                NotifyLocked(EVENT_RESULTS);
            }
        }
    }

    mutable std::mutex mu_;
    std::condition_variable cv_;
    HWND notifyHwnd_ = nullptr;
    UINT notifyMsg_ = 0;
    HANDLE job_ = nullptr;
    HANDLE proc_ = nullptr;
    HANDLE stdinWr_ = nullptr;
    HANDLE stdoutRd_ = nullptr;
    std::thread reader_;
    std::atomic<bool> stopping_{ false };
    uint64_t nextId_ = 0;
    FindItStatus status_;
    FindItResults latestResults_;
    uint64_t syncTargetId_ = 0;
    bool syncReady_ = false;
    FindItResults syncResult_;
    DupeProgress dupProgress_;
    DupeResults dupResults_;
    DupeActionResult dupAction_;
};


// ---- Duplicates restricted to a search result set ----

// Duplicate scan over the full set of files matched by the given query (re-run by the sidecar with no
// result cap, so a capped result page is still covered completely). Only those files are compared
// with each other; copies elsewhere are not considered.

// ---- FindIt panel views (Explorer's standard views) and grid layout math ----

enum FindItView {
    FIV_EXTRA_LARGE = 0,  // Ctrl+Shift+1
    FIV_LARGE = 1,        // Ctrl+Shift+2
    FIV_MEDIUM = 2,       // Ctrl+Shift+3
    FIV_SMALL = 3,        // Ctrl+Shift+4
    FIV_LIST = 4,         // Ctrl+Shift+5
    FIV_DETAILS = 5,      // Ctrl+Shift+6 (the original columns view)
    FIV_TILES = 6,        // Ctrl+Shift+7
    FIV_CONTENT = 7,      // Ctrl+Shift+8
    FIV_COUNT = 8
};

inline int ClampFindItView(int v) { return (v < 0 || v >= FIV_COUNT) ? (int)FIV_DETAILS : v; }

inline const wchar_t* FindItViewName(int v) {
    switch (ClampFindItView(v)) {
        case FIV_EXTRA_LARGE: return L"Extra large icons";
        case FIV_LARGE: return L"Large icons";
        case FIV_MEDIUM: return L"Medium icons";
        case FIV_SMALL: return L"Small icons";
        case FIV_LIST: return L"List";
        case FIV_TILES: return L"Tiles";
        case FIV_CONTENT: return L"Content";
        default: return L"Details";
    }
}

struct FindItViewMetrics {
    float cellW = 0;     // minimum cell width (0 = full width)
    float cellH = 26.f;
    int iconPx = 16;     // drawn icon/thumbnail box
    int requestPx = 32;  // size requested from the shell
    bool rowMajor = true;    // false = List view (items run top-to-bottom, then the next column)
    bool fullWidth = false;  // one item per row (Details, Content)
    bool iconAbove = false;  // icon views: thumbnail centred above the name
};

inline FindItViewMetrics FindItMetricsForView(int v) {
    FindItViewMetrics m;
    switch (ClampFindItView(v)) {
        case FIV_EXTRA_LARGE: m = { 272.f, 312.f, 256, 256, true, false, true }; break;
        case FIV_LARGE:       m = { 124.f, 150.f, 96, 96, true, false, true }; break;
        case FIV_MEDIUM:      m = { 92.f, 92.f, 48, 48, true, false, true }; break;
        case FIV_SMALL:       m = { 190.f, 24.f, 16, 32, true, false, false }; break;
        case FIV_LIST:        m = { 210.f, 22.f, 16, 32, false, false, false }; break;
        case FIV_TILES:       m = { 250.f, 60.f, 48, 48, true, false, false }; break;
        case FIV_CONTENT:     m = { 0.f, 76.f, 64, 64, true, true, false }; break;
        default:              m = { 0.f, 26.f, 16, 32, true, true, false }; break;
    }
    return m;
}

// One laid-out cell. item indexes the display rows passed to FindItLayoutCells.
struct FindItCell {
    int item = 0;
    bool header = false;
    float x = 0, y = 0, w = 0, h = 0;
};

struct FindItLayout {
    std::vector<FindItCell> cells;
    int cols = 1;
    int rowsPerCol = 1;   // List view only
    float contentW = 0;
    float contentH = 0;
};

// Places display rows (isHeader[i] != 0 marks a duplicate-group header, drawn as a full-width
// separator band) for the given view inside a viewport of width x height.
inline FindItLayout FindItLayoutCells(const std::vector<char>& isHeader, int view, float width, float height) {
    FindItLayout L;
    FindItViewMetrics m = FindItMetricsForView(view);
    const float W = std::max(1.f, width);
    const float gap = 4.f;
    L.cells.reserve(isHeader.size());
    if (m.fullWidth) {
        float y = 0;
        for (int i = 0; i < (int)isHeader.size(); ++i) {
            float h = isHeader[i] ? 26.f : m.cellH;
            L.cells.push_back({ i, isHeader[i] != 0, 0.f, y, W, h });
            y += h;
        }
        L.contentW = W;
        L.contentH = y;
        return L;
    }
    int cols = std::max(1, (int)(W / m.cellW));
    float cw = W / (float)cols;
    L.cols = cols;
    if (!m.rowMajor) {
        // List: column-major. Headers take a whole line across all columns.
        int per = std::max(1, (int)(std::max(1.f, height) / m.cellH));
        L.rowsPerCol = per;
        float y = 0;
        size_t i = 0;
        float maxX = W;
        while (i < isHeader.size()) {
            if (isHeader[i]) {
                L.cells.push_back({ (int)i, true, 0.f, y, W, 26.f });
                y += 26.f;
                ++i;
                continue;
            }
            size_t j = i;
            while (j < isHeader.size() && !isHeader[j]) ++j;
            int n = (int)(j - i);
            int ncols = (n + per - 1) / per;
            for (int k = 0; k < n; ++k) {
                int c = k / per, r = k % per;
                L.cells.push_back({ (int)(i + k), false, c * cw, y + r * m.cellH, cw, m.cellH });
            }
            int usedRows = std::min(n, per);
            y += usedRows * m.cellH + gap;
            maxX = std::max(maxX, ncols * cw);
            i = j;
        }
        L.contentW = maxX;
        L.contentH = y;
        return L;
    }
    float y = 0;
    int col = 0;
    for (int i = 0; i < (int)isHeader.size(); ++i) {
        if (isHeader[i]) {
            if (col != 0) { y += m.cellH; col = 0; }
            L.cells.push_back({ i, true, 0.f, y, W, 26.f });
            y += 26.f;
            continue;
        }
        L.cells.push_back({ i, false, col * cw, y, cw, m.cellH });
        if (++col == cols) { col = 0; y += m.cellH; }
    }
    if (col != 0) y += m.cellH;
    L.contentW = W;
    L.contentH = y;
    return L;
}

// Index (into layout.cells) of the cell for display row item, or -1.
inline int FindItCellOfItem(const FindItLayout& L, int item) {
    for (int i = 0; i < (int)L.cells.size(); ++i) if (L.cells[i].item == item) return i;
    return -1;
}

// Moves the selected display row in direction dir (0 left, 1 right, 2 up, 3 down).
// Returns the new display row, or sel if there is nowhere to go.
inline int FindItMoveSelection(const FindItLayout& L, int sel, int dir) {
    if (L.cells.empty()) return sel;
    int ci = FindItCellOfItem(L, sel);
    if (ci < 0) return L.cells[0].item;
    const FindItCell& c = L.cells[ci];
    float cx = c.x + c.w / 2, cy = c.y + c.h / 2;
    int best = -1;
    float bestScore = 0;
    for (int i = 0; i < (int)L.cells.size(); ++i) {
        if (i == ci) continue;
        const FindItCell& o = L.cells[i];
        float ox = o.x + o.w / 2, oy = o.y + o.h / 2;
        float dx = ox - cx, dy = oy - cy;
        const float eps = 1.f;
        bool ok = false;
        float primary = 0, secondary = 0;
        if (dir == 0) { ok = dx < -eps; primary = -dx; secondary = std::fabs(dy); }
        else if (dir == 1) { ok = dx > eps; primary = dx; secondary = std::fabs(dy); }
        else if (dir == 2) { ok = dy < -eps; primary = -dy; secondary = std::fabs(dx); }
        else { ok = dy > eps; primary = dy; secondary = std::fabs(dx); }
        if (!ok) continue;
        // Prefer the closest in the travel direction, then the closest sideways.
        // Sideways offset is weighted so a neighbour in the same row/column wins over a nearer diagonal.
        float score = primary + secondary * 3.f;
        if (best < 0 || score < bestScore) { best = i; bestScore = score; }
    }
    if (best < 0) return sel;
    // Moving up or down past a group header selects the header first (so it can be collapsed).
    if ((dir == 2 || dir == 3) && !c.header) {
        int hdr = -1;
        float hdrDist = 0;
        for (int i = 0; i < (int)L.cells.size(); ++i) {
            const FindItCell& o = L.cells[i];
            if (!o.header) continue;
            float oy = o.y + o.h / 2;
            bool between = dir == 3 ? (oy > cy && oy < L.cells[best].y + L.cells[best].h / 2)
                                    : (oy < cy && oy > L.cells[best].y + L.cells[best].h / 2);
            if (!between) continue;
            float d = std::fabs(oy - cy);
            if (hdr < 0 || d < hdrDist) { hdr = i; hdrDist = d; }
        }
        if (hdr >= 0) best = hdr;
    }
    return L.cells[best].item;
}

// Scroll offset (pixels) that brings display row sel fully into a viewport of viewLen
// along the scroll axis (vertical, or horizontal for the List view).
inline float FindItScrollToShow(const FindItLayout& L, int sel, float scroll, float viewLen, bool horizontal) {
    int ci = FindItCellOfItem(L, sel);
    if (ci < 0) return scroll;
    const FindItCell& c = L.cells[ci];
    float a = horizontal ? c.x : c.y;
    float b = horizontal ? c.x + c.w : c.y + c.h;
    if (c.header && horizontal) return scroll;
    if (a < scroll) scroll = a;
    if (b > scroll + viewLen) scroll = b - viewLen;
    float content = horizontal ? L.contentW : L.contentH;
    return std::clamp(scroll, 0.f, std::max(0.f, content - viewLen));
}

// ---- FindIt panel view persistence (%APPDATA%\FXP\settings.ini, same file as the rest of FXP) ----

inline std::wstring FindItSettingsPath() {
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, (DWORD)(sizeof buf / sizeof buf[0]));
    if (n == 0 || n >= sizeof buf / sizeof buf[0]) return L"";
    std::wstring d = std::wstring(buf) + L"\\FXP";
    CreateDirectoryW(d.c_str(), nullptr);
    return d + L"\\settings.ini";
}

inline int LoadFindItView(const std::wstring& ini) {
    if (ini.empty()) return FIV_DETAILS;
    return ClampFindItView((int)GetPrivateProfileIntW(L"FXP", L"finditview", FIV_DETAILS, ini.c_str()));
}

inline bool SaveFindItView(const std::wstring& ini, int view) {
    if (ini.empty()) return false;
    return WritePrivateProfileStringW(L"FXP", L"finditview", std::to_wstring(ClampFindItView(view)).c_str(), ini.c_str()) != 0;
}

} // namespace fxp::findit
