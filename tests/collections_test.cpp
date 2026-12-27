#include "../src/main.cpp"
#include <cassert>
#include <cstdio>

int main() {
    Panel restored;
    restored.tabs.resize(4);
    restored.tabs[1].collection = true;
    restored.cur = 2; assert(SavedTabIndex(restored) == 1);
    restored.cur = 1; assert(SavedTabIndex(restored) == 0);
    restored.cur = 3; assert(SavedTabIndex(restored) == 2);
    restored.tabs[0].collection = true;
    restored.cur = 0; assert(SavedTabIndex(restored) == 0);
    fxp::FileCollection files;
    assert(files.add(L"C:\\one\\cover.jpg"));
    assert(files.add(L"D:\\two\\cover.jpg"));
    assert(!files.add(L"c:/one/cover.jpg"));
    assert(!files.add(L"relative.txt"));
    assert(!files.add(L"C:drive-relative"));
    assert(!files.add(L"\\\\.\\PhysicalDrive0"));
    assert(files.add(L"\\\\offline\\share\\doc.txt"));
    assert(fxp::collectionErrorStatus(ERROR_BAD_NETPATH) == fxp::ReferenceStatus::Unavailable);
    assert(fxp::collectionErrorStatus(ERROR_ACCESS_DENIED) == fxp::ReferenceStatus::Unavailable);
    assert(fxp::collectionErrorStatus(ERROR_PATH_NOT_FOUND) == fxp::ReferenceStatus::Missing);
    assert(files.paths.size() == 3);
    assert(files.remove(L"D:\\two\\cover.jpg"));
    assert(files.paths.size() == 2);
    wchar_t temp[MAX_PATH], source[MAX_PATH];
    assert(GetTempPathW(MAX_PATH, temp));
    assert(GetTempFileNameW(temp,L"fxc",0,source));
    assert(files.add(source));
    WIN32_FILE_ATTRIBUTE_DATA data{};
    assert(fxp::collectionStatus(source, data) == fxp::ReferenceStatus::Available);
    std::wstring renamed = std::wstring(source) + L".renamed";
    assert(MoveFileW(source, renamed.c_str()));
    assert(fxp::collectionStatus(source, data) == fxp::ReferenceStatus::Missing);
    assert(files.remove(source));
    assert(files.add(renamed) && files.remove(renamed));
    assert(GetFileAttributesW(renamed.c_str()) != INVALID_FILE_ATTRIBUTES);
    // A selected nested search result is collected by its real source path.
    P[0].tabs.emplace_back(); P[1].tabs.emplace_back();
    g_hwnd = CreateWindowW(L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    assert(g_hwnd);
    Tab& search = T(0);
    search.path = Parent(Parent(renamed)); search.sq = L"rename";
    Entry result; result.name = renamed.substr(search.path.size() + (search.path.back() != L'\\'));
    search.e.push_back(result); Resort(search, L"");
    AddToCollection(0);
    assert(T(1).collection && g_collection.paths.size() == 1 && SelPath(1) == renamed);
    AddToCollection(0);
    assert(P[1].tabs.size() == 2 && g_collection.paths.size() == 1);
    ULONGLONG deadline = GetTickCount64() + 5000;
    while (T(1).loading && GetTickCount64() < deadline) {
        MSG msg{};
        if (PeekMessageW(&msg, g_hwnd, WM_APP + 4, WM_APP + 4, PM_REMOVE)) ApplyEnum(reinterpret_cast<EnumMsg*>(msg.lParam));
        else MsgWaitForMultipleObjects(0, nullptr, FALSE, 100, QS_POSTMESSAGE);
    }
    assert(CollectionSelectionAvailable(1));
    Entry duplicate; duplicate.name = L"X:\\different\\" + std::wstring(PathFindFileNameW(renamed.c_str()));
    T(1).e.push_back(duplicate); Resort(T(1), renamed);
    SelectRange(T(1), 0, 1, false);
    auto selected = SelPaths(1); assert(selected.size() == 2 && selected[0] != selected[1]);
    HGLOBAL drop = CollectionDropFiles(selected); assert(drop);
    assert(DragQueryFileW((HDROP)drop, 0xffffffff, nullptr, 0) == 2);
    for (int i = 0; i < 2; ++i) { wchar_t path[MAX_PATH]; DragQueryFileW((HDROP)drop, i, path, MAX_PATH); assert(path == selected[i]); }
    GlobalFree(drop);
    g_act = 1;
    assert(OnKey(VK_DELETE));
    assert(g_collection.paths.empty() && T(1).vis.empty());
    assert(GetFileAttributesW(renamed.c_str()) != INVALID_FILE_ATTRIBUTES);
    DestroyWindow(g_hwnd);
    assert(DeleteFileW(renamed.c_str()));
    puts("Collection path, missing reference, duplicate and removal checks passed");
}
