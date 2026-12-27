// Type-to-select for file lists, like Windows Explorer: typing letters jumps to the next item whose name starts
// with them. Pure logic with no UI, so tests/typeahead_test.cpp can check it without opening a window.
#pragma once
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace fxp {

struct TypeAhead {
    std::wstring prefix;        // what has been typed within the last TIMEOUT_MS
    uint64_t lastTick = 0;      // when the previous character arrived
    static constexpr uint64_t TIMEOUT_MS = 1000;

    void Reset() { prefix.clear(); lastTick = 0; }
    bool Active(uint64_t now) const { return !prefix.empty() && now - lastTick <= TIMEOUT_MS; }
};

// Lower-cases one character the way Windows does for the user's language, so "É" and "é" match.
inline wchar_t TypeAheadFold(wchar_t c) {
    wchar_t s[2] = {c, 0};
    CharLowerBuffW(s, 1);
    return s[0];
}

inline bool TypeAheadStartsWith(const std::wstring& name, const std::wstring& prefix) {
    if (prefix.size() > name.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i)
        if (TypeAheadFold(name[i]) != TypeAheadFold(prefix[i])) return false;
    return true;
}

// True for "aa", "aaa": the same single character typed again and again.
inline bool TypeAheadRepeats(const std::wstring& s) {
    if (s.size() < 2) return false;
    for (wchar_t c : s) if (TypeAheadFold(c) != TypeAheadFold(s[0])) return false;
    return true;
}

// Feeds one typed character and returns the index in `names` to select, or -1 to leave the selection alone.
//  - Characters typed within a second of each other build a prefix: "r" then "e" looks for "re...".
//  - A fresh letter starts after the current item, so pressing "r" again moves to the next "r" item and wraps.
//  - The same letter typed repeatedly keeps cycling through the items that start with it.
//  - Once different letters follow, the search starts at the current item, so "re" stays on "readme" if it matches.
// When nothing matches, the prefix is kept (so a longer word can still be typed) and -1 is returned.
inline int TypeAheadFeed(TypeAhead& ta, const std::vector<std::wstring>& names, int current, wchar_t c, uint64_t now) {
    if (names.empty()) { ta.Reset(); return -1; }
    if (!ta.Active(now)) ta.prefix.clear();
    ta.prefix += c;
    ta.lastTick = now;
    const int n = (int)names.size();
    current = current < 0 ? -1 : (current >= n ? n - 1 : current);
    const bool cycling = ta.prefix.size() == 1 || TypeAheadRepeats(ta.prefix);
    const std::wstring key = cycling ? ta.prefix.substr(0, 1) : ta.prefix;
    const int first = cycling ? current + 1 : std::max(current, 0);
    for (int k = 0; k < n; ++k) {
        int i = (first + k) % n;
        if (TypeAheadStartsWith(names[i], key)) return i;
    }
    return -1;
}

}  // namespace fxp
