#pragma once
#include <windows.h>
#include <string>
#include <vector>

namespace fxp::linked {
using std::wstring;

inline wstring FullFolder(const wstring& path) {
    if (path.empty() || path.find(L"::") == 0) return {};
    DWORD size = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (!size) return {};
    wstring full(size, L'\0');
    DWORD used = GetFullPathNameW(path.c_str(), size, full.data(), nullptr);
    if (!used || used >= size) return {};
    full.resize(used);
    while (full.size() > 3 && full.back() == L'\\') full.pop_back();
    if (full.starts_with(L"\\\\")) {
        auto serverEnd = full.find(L'\\', 2);
        if (serverEnd == wstring::npos || serverEnd + 1 == full.size()) return {};
    }
    return full;
}

inline bool Same(const wstring& a, const wstring& b) {
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

struct Pair {
    int ids[2]{};
    wstring roots[2];

    bool matches(int left, int right) const { return left && ids[0] == left && ids[1] == right; }
    wstring target(int pane, const wstring& path) const {
        const wstring full = FullFolder(path);
        const auto& root = roots[pane];
        if (root.empty() || full.size() < root.size() || !Same(full.substr(0, root.size()), root)) return {};
        if (full.size() == root.size()) return roots[1 - pane];
        size_t pos = root.size();
        if (root.back() != L'\\' && full[pos++] != L'\\') return {};
        const auto& other = roots[1 - pane];
        return other + (other.back() == L'\\' ? L"" : L"\\") + full.substr(pos);
    }
};

enum class Move { Open, Back, Forward };
inline void History(Move move, const wstring& current, const wstring& dest,
                    std::vector<wstring>& back, std::vector<wstring>& forward) {
    if (Same(current, dest)) return;
    if (move == Move::Back && !back.empty() && Same(back.back(), dest)) {
        forward.push_back(current);
        back.pop_back();
    } else if (move == Move::Forward && !forward.empty() && Same(forward.back(), dest)) {
        back.push_back(current);
        forward.pop_back();
    } else {
        if (!current.empty()) back.push_back(current);
        forward.clear();
    }
}

inline bool CanRead(const wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    bool ok = GetFileInformationByHandle(h, &info) && (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
    CloseHandle(h);
    return ok;
}
}
