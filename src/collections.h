#pragma once
#include <windows.h>
#include <algorithm>
#include <set>
#include <string>

namespace fxp {

enum class ReferenceStatus { Checking, Available, Missing, Unavailable };

inline ReferenceStatus collectionErrorStatus(DWORD error) {
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ReferenceStatus::Missing : ReferenceStatus::Unavailable;
}

inline ReferenceStatus collectionStatus(const std::wstring& path, WIN32_FILE_ATTRIBUTE_DATA& data) {
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return ReferenceStatus::Available;
    return collectionErrorStatus(GetLastError());
}

struct PathLess {
    bool operator()(const std::wstring& left, const std::wstring& right) const {
        return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }
};

struct FileCollection {
    std::set<std::wstring, PathLess> paths;

    bool add(std::wstring path) {
        std::replace(path.begin(), path.end(), L'/', L'\\');
        if (path.find_first_of(L"*?\"") != std::wstring::npos || path.find(L'\0') != std::wstring::npos) return false;
        bool drive = path.size() >= 3 && ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) && path[1] == L':' && path[2] == L'\\';
        size_t share = path.find(L'\\', 2);
        bool unc = path.starts_with(L"\\\\") && !path.starts_with(L"\\\\.\\") && share != std::wstring::npos && share > 2 && share + 1 < path.size();
        if (!drive && !unc) return false;
        while (path.size() > 3 && path.back() == L'\\') path.pop_back();
        return paths.insert(std::move(path)).second;
    }

    bool remove(const std::wstring& path) { return paths.erase(path) != 0; }
};
}
