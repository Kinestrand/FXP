#include "../src/batchrename.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace fxp_rename;

// Drive the actual modal dialog without sending input to any other process.
static HWND ownerWindow;
static bool applyDialog;
static void CALLBACK DriveDialog(HWND, UINT, UINT_PTR timer, DWORD) {
    HWND dlg=GetLastActivePopup(ownerWindow);
    if(!dlg || dlg==ownerWindow || !GetDlgItem(dlg,ui::PreviewButton)) return;
    KillTimer(nullptr,timer);
    auto click=[&](int id) { SendDlgItemMessageW(dlg,id,BM_CLICK,0,0); };
    click(ui::PreviewButton);  // empty find string leaves both names unchanged
    assert(!IsWindowEnabled(GetDlgItem(dlg,IDOK)));
    SendDlgItemMessageW(dlg,ui::Mode,CB_SETCURSEL,1,0);
    SendMessageW(dlg,WM_COMMAND,MAKEWPARAM(ui::Mode,CBN_SELCHANGE),reinterpret_cast<LPARAM>(GetDlgItem(dlg,ui::Mode)));
    SetDlgItemTextW(dlg,ui::First,L"Trip-");
    click(ui::PreviewButton);
    assert(IsWindowEnabled(GetDlgItem(dlg,IDOK)));
    wchar_t name[40]{}; LVITEMW cell{}; cell.iSubItem=1; cell.pszText=name; cell.cchTextMax=40;
    SendDlgItemMessageW(dlg,ui::List,LVM_GETITEMTEXTW,0,reinterpret_cast<LPARAM>(&cell));
    assert(Name(name)==L"Trip-001.txt");
    click(applyDialog ? IDOK : IDCANCEL);
}
int main() {
    fs::path root = fs::temp_directory_path() / (L"FXP-rename-test-" + UniqueName());
    fs::create_directory(root);
    const auto folder = root.wstring();
    auto put = [&](const Name& n, char v) { std::ofstream(root / n) << v; };
    auto get = [&](const Name& n) { return std::ifstream(root / n).get(); };
    put(L"A.txt", 'A'); put(L"B.txt", 'B'); put(L"旅.report.jpg", 'C'); put(L"README", 'D');
    Rules r;
    r.sequence = true; r.prefix = L"Trip-"; r.start = 9; r.width = 3;
    assert(Propose(L"旅.report.jpg", r, 0) == L"Trip-009.jpg");
    assert(Propose(L"README", r, 1) == L"Trip-010");
    r.sequence = false; r.find = L"report"; r.replace = L"旅";
    assert(Propose(L"旅.report.jpg", r, 0) == L"旅.旅.jpg");
    for (Name bad : {L"NUL.txt", L"com¹.txt", L"aux .log", L"a.", L"a ", L"a:b", L"..", L"a/b", L"CONOUT$"}) assert(!ValidLeaf(bad));
    auto plan = [&](Names from, Names to) { return Preview(folder, from, to); };
    auto swap = plan({L"A.txt",L"B.txt"},{L"B.txt",L"A.txt"});
    assert(swap.ready && get(L"A.txt") == 'A' && get(L"B.txt") == 'B');
    auto result = Apply(swap);
    assert(result.success && result.touched && get(L"A.txt")=='B' && get(L"B.txt")=='A');
    assert(!plan({L"A.txt",L"B.txt"},{L"same",L"SAME"}).ready);
    assert(!plan({L"A.txt"},{L"B.txt"}).ready);
    auto single = plan({L"旅.report.jpg"},{L"旅.REPORT.JPG"});
    assert(Apply(single).success);
    bool exact = false; for (auto& f : fs::directory_iterator(root)) exact |= f.path().filename() == L"旅.REPORT.JPG";
    assert(exact);
    auto raced = plan({L"A.txt"},{L"late.txt"}); put(L"late.txt",'x');
    assert(!Apply(raced).success && get(L"late.txt")=='x' && get(L"A.txt")=='B');
    auto changed = plan({L"README"},{L"renamed"}); fs::rename(root/L"README", root/L"old"); put(L"README",'y');
    assert(!Apply(changed).success && get(L"README")=='y');
    auto locked = plan({L"A.txt",L"B.txt"},{L"newA",L"newB"});
    HANDLE lock = CreateFileW((root/L"B.txt").c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr);
    assert(lock!=INVALID_HANDLE_VALUE);
    auto failed = Apply(locked); CloseHandle(lock);
    assert(!failed.success && failed.touched && failed.restored && get(L"A.txt")=='B' && get(L"B.txt")=='A');
    assert(!fs::exists(root/L"newA") && !fs::exists(root/L"newB"));
    for(auto& f : fs::directory_iterator(root)) assert(f.path().filename().wstring().find(L".fxp-rename-")!=0);
    ownerWindow=CreateWindowExW(0,L"STATIC",L"FXP batch rename fixture",WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,CW_USEDEFAULT,300,150,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    assert(ownerWindow);
    for(bool apply : {false,true}) {
        applyDialog=apply;
        auto timer=SetTimer(nullptr,0,50,DriveDialog); assert(timer);
        const bool changed=Show(ownerWindow,folder,{L"B.txt",L"A.txt"});
        assert(changed==apply);
        if(!apply) assert(get(L"B.txt")=='A' && get(L"A.txt")=='B' && !fs::exists(root/L"Trip-001.txt"));
    }
    assert(get(L"Trip-001.txt")=='A' && get(L"Trip-002.txt")=='B');
    DestroyWindow(ownerWindow);
    fs::remove_all(root);
    std::cout << "Batch rename tests passed\n";
}
