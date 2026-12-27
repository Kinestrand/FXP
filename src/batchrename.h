#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <algorithm>
#include <cstddef>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <vector>
#pragma comment(lib,"comctl32.lib")
#pragma comment(lib,"user32.lib")
#pragma comment(lib,"ole32.lib")

namespace fxp_rename {
using Name = std::wstring;
using Names = std::vector<Name>;
struct Rules {
    bool sequence = false, keepExtension = true;
    Name find, replace, prefix;
    unsigned start = 1, width = 3;
};
inline Name Propose(const Name& file, const Rules& r, size_t index) {
    size_t dot = file.rfind(L'.');
    if (!r.keepExtension || dot == 0) dot = Name::npos;
    Name base = file.substr(0, dot);
    if (r.sequence) {
        Name n = std::to_wstring(static_cast<unsigned long long>(r.start) + index);
        base = r.prefix + Name(r.width > n.size() ? r.width - n.size() : 0, L'0') + n;
    } else if (!r.find.empty()) {
        size_t pos = 0;
        while ((pos = base.find(r.find, pos)) != Name::npos) {
            base.replace(pos, r.find.size(), r.replace); pos += r.replace.size();
        }
    }
    return base + (dot == Name::npos ? L"" : file.substr(dot));
}
struct NameLess {
    bool operator()(const Name& a, const Name& b) const {
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }
};
inline bool ValidLeaf(const Name& n) {
    if (n.empty() || n.size() > 255 || n.back() == L' ' || n.back() == L'.') return false;
    for (wchar_t c : n) if (c < 32 || wcschr(L"\\/:*?\"<>|", c)) return false;
    Name stem = n.substr(0, n.find(L'.'));
    while (!stem.empty() && stem.back()==L' ') stem.pop_back();
    for (auto dev : {L"CON",L"PRN",L"AUX",L"NUL",L"CONIN$",L"CONOUT$"})
        if (!_wcsicmp(stem.c_str(), dev)) return false;
    return !(stem.size() == 4 && (!_wcsnicmp(stem.c_str(),L"COM",3) || !_wcsnicmp(stem.c_str(),L"LPT",3)) && wcschr(L"123456789¹²³",stem[3]));
}
inline Name Join(const Name& folder, const Name& leaf) {
    return folder + (folder.empty() || folder.back() != L'\\' ? L"\\" : L"") + leaf;
}
inline Name Native(const Name& p) {
    if (p.starts_with(L"\\\\?\\")) return p;
    if (p.starts_with(L"\\\\")) return L"\\\\?\\UNC\\" + p.substr(2);
    return L"\\\\?\\" + p;
}
inline Name UniqueName() {
    GUID id; wchar_t buf[40];
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id,buf,40)) return {};
    return buf;
}
struct FileHandle {
    HANDLE h = INVALID_HANDLE_VALUE;
    FileHandle() = default;
    FileHandle(const FileHandle&) = delete;
    FileHandle& operator=(const FileHandle&) = delete;
    ~FileHandle() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};
struct Identity { DWORD volume=0, high=0, low=0; bool operator==(const Identity&) const = default; };
inline DWORD Inspect(const Name& path, bool changing, FileHandle& file, Identity& id) {
    file.h = CreateFileW(Native(path).c_str(), FILE_READ_ATTRIBUTES | (changing ? DELETE : 0),
        FILE_SHARE_READ | FILE_SHARE_WRITE | (changing ? 0 : FILE_SHARE_DELETE), nullptr,
        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file.h == INVALID_HANDLE_VALUE) return GetLastError();
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file.h,&info)) return GetLastError();
    if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return ERROR_DIRECTORY;
    id = {info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow};
    return ERROR_SUCCESS;
}
inline Name ErrorText(DWORD code) {
    wchar_t msg[512]{};
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0, msg, 512, nullptr);
    Name text(msg); while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n')) text.pop_back();
    return text.empty() ? L"Windows error " + std::to_wstring(code) : text;
}
struct Row { Name from, to, status; Identity id; };
struct Plan { Name folder; std::vector<Row> rows; bool ready = false; };
inline Plan Preview(const Name& folder, const Names& from, const Names& to) {
    Plan p{folder};
    if (from.size()!=to.size() || from.empty()) return p;
    std::map<Name,size_t,NameLess> sources, targets;
    for (size_t i=0; i<from.size(); ++i) { ++sources[from[i]]; ++targets[to[i]]; }
    bool valid=true, changed=false;
    for (size_t i=0; i<from.size(); ++i) {
        Row row{from[i],to[i]};
        if (!ValidLeaf(row.from) || !ValidLeaf(row.to)) row.status=L"Invalid filename";
        else if (sources[row.from]>1 || targets[row.to]>1) row.status=L"Duplicate filename";
        else {
            FileHandle file;
            DWORD err=Inspect(Join(folder,row.from),false,file,row.id);
            if (err) row.status=ErrorText(err);
            else if (!sources.count(row.to)) {
                if (GetFileAttributesW(Native(Join(folder,row.to)).c_str())!=INVALID_FILE_ATTRIBUTES) row.status=L"Destination exists";
                else if (DWORD e=GetLastError(); e!=ERROR_FILE_NOT_FOUND) row.status=ErrorText(e);
            }
        }
        if (!row.status.empty()) valid=false;
        else if (row.from==row.to) row.status=L"Unchanged";
        else { changed=true; row.status=L"Ready"; }
        p.rows.push_back(std::move(row));
    }
    p.ready=valid && changed;
    return p;
}
inline DWORD MoveOpened(HANDLE file, const Name& path) {
    Name dest=Native(path);
    const auto bytes=dest.size()*sizeof(wchar_t);
    std::vector<BYTE> data(sizeof(FILE_RENAME_INFO)+bytes, 0);
    auto* info=reinterpret_cast<FILE_RENAME_INFO*>(data.data());
    info->FileNameLength=static_cast<DWORD>(bytes);
    memcpy(info->FileName,dest.c_str(),bytes);
    if (!SetFileInformationByHandle(file,FileRenameInfo,info,static_cast<DWORD>(data.size()))) return GetLastError();
    return 0;
}
struct Outcome { bool success=false, touched=false, restored=true; Name error; Names finalPaths; };
inline Outcome Apply(const Plan& p) {
    Outcome result;
    if (!p.ready) { result.error=L"Preview the names before applying."; return result; }
    Names from,to;
    for (const auto& row:p.rows) { from.push_back(row.from); to.push_back(row.to); result.finalPaths.push_back(Join(p.folder,row.from)); }
    const Plan now=Preview(p.folder,from,to);
    for (size_t i=0; i<p.rows.size(); ++i) {
        if (now.rows[i].status!=p.rows[i].status || now.rows[i].id!=p.rows[i].id) {
            result.error=L"Preview again. " + from[i] + L": " + (now.rows[i].status!=p.rows[i].status ? now.rows[i].status : L"Source changed");
            return result;
        }
    }
    struct Move { FileHandle file; Name temp; bool staged=false, final=false; };
    std::vector<Move> moves(p.rows.size());
    std::map<Name,bool,NameLess> reserved;
    for (const auto& row:p.rows) { reserved.emplace(row.from,true); reserved.emplace(row.to,true); }
    auto rename=[&](size_t i,const Name& leaf) {
        Name dest=Join(p.folder,leaf);
        DWORD code=MoveOpened(moves[i].file.h,dest);
        if (!code) { result.touched=true; result.finalPaths[i]=dest; }
        return code;
    };
    size_t index=0; DWORD error=0;
    for (;index<moves.size();++index) {
        if (from[index]==to[index]) continue;
        auto& m=moves[index]; Identity current;
        error=Inspect(result.finalPaths[index],true,m.file,current);
        if (!error && current!=p.rows[index].id) error=ERROR_FILE_INVALID;
        if (error) break;
        for (;;) {
            Name id=UniqueName(); if (id.empty()) { error=ERROR_GEN_FAILURE; break; }
            m.temp=L".fxp-rename-"+id;
            if (reserved.count(m.temp)) continue;
            error=rename(index,m.temp);
            if (error!=ERROR_ALREADY_EXISTS && error!=ERROR_FILE_EXISTS) break;
        }
        if (error) break;
        m.staged=true;
    }
    if (!error) for (index=0;index<moves.size();++index) {
        if (!moves[index].staged) continue;
        error=rename(index,to[index]); if (error) break;
        moves[index].final=true;
    }
    if (!error) { result.success=true; return result; }
    result.error=from[index]+L": "+ErrorText(error);
    // Undo committed destinations first to free every original name in a cycle.
    for (size_t i=moves.size();i-- > 0;) if (moves[i].final) {
        if (!rename(i,moves[i].temp)) moves[i].final=false;
    }
    for (size_t i=moves.size();i-- > 0;) if (moves[i].staged && !moves[i].final) rename(i,from[i]);
    for (size_t i=0;i<moves.size();++i) if (result.finalPaths[i]!=Join(p.folder,from[i])) result.restored=false;
    return result;
}

namespace ui {
enum { Mode=100, FirstLabel, SecondLabel, First, Second, WidthLabel, Width, Keep, List, Status, PreviewButton };
struct State {
    Name folder; Names files; Plan plan; bool touched=false, initializing=true;
    HFONT font=nullptr;
};
inline Name Text(HWND dlg,int id) {
    HWND ctl=GetDlgItem(dlg,id); int len=GetWindowTextLengthW(ctl);
    Name value(len+1,L'\0'); GetWindowTextW(ctl,value.data(),len+1); value.resize(len); return value;
}
inline HWND Control(HWND dlg,int id,LPCWSTR cls,LPCWSTR text,DWORD style,int x,int y,int w,int h) {
    RECT r{x,y,x+w,y+h}; MapDialogRect(dlg,&r);
    HWND ctl=CreateWindowExW(wcscmp(cls,L"EDIT")==0?WS_EX_CLIENTEDGE:0,cls,text,WS_CHILD|WS_VISIBLE|style,
        r.left,r.top,r.right-r.left,r.bottom-r.top,dlg,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
    auto* state=reinterpret_cast<State*>(GetWindowLongPtrW(dlg,DWLP_USER));
    SendMessageW(ctl,WM_SETFONT,reinterpret_cast<WPARAM>(state->font),FALSE);
    return ctl;
}
inline void Cell(HWND list,int row,int col,const Name& text) {
    LVITEMW cell{}; cell.mask=LVIF_TEXT; cell.iItem=row; cell.iSubItem=col; cell.pszText=const_cast<wchar_t*>(text.c_str());
    SendMessageW(list,col?LVM_SETITEMTEXTW:LVM_INSERTITEMW,row,reinterpret_cast<LPARAM>(&cell));
}
inline void Display(HWND dlg,const State& s,const Names* actual=nullptr) {
    HWND list=GetDlgItem(dlg,List);
    SendMessageW(list,WM_SETREDRAW,FALSE,0); SendMessageW(list,LVM_DELETEALLITEMS,0,0);
    for(size_t i=0;i<s.files.size();++i) {
        int row=static_cast<int>(i); Cell(list,row,0,s.files[i]);
        if(i<s.plan.rows.size()) {
            Cell(list,row,1,s.plan.rows[i].to);
            Cell(list,row,2,actual?(*actual)[i]:s.plan.rows[i].status);
        }
    }
    SendMessageW(list,LVM_SETCOLUMNWIDTH,2,actual ? LVSCW_AUTOSIZE : LVSCW_AUTOSIZE_USEHEADER);
    SendMessageW(list,WM_SETREDRAW,TRUE,0); InvalidateRect(list,nullptr,TRUE);
}
inline bool Number(const Name& val,unsigned& out) {
    if(val.empty()) return false;
    unsigned num=0;
    for(wchar_t c:val) {
        if(c<L'0'||c>L'9') return false;
        const unsigned digit=c-L'0';
        if(num>(std::numeric_limits<unsigned>::max()-digit)/10) return false;
        num=num*10+digit;
    }
    out=num; return true;
}
inline void MakePreview(HWND dlg,State& s) {
    Rules r;
    r.sequence=SendDlgItemMessageW(dlg,Mode,CB_GETCURSEL,0,0)==1;
    r.keepExtension=IsDlgButtonChecked(dlg,Keep)==BST_CHECKED;
    if(r.sequence) {
        r.prefix=Text(dlg,First);
        if(!Number(Text(dlg,Second),r.start)||!Number(Text(dlg,Width),r.width)||r.width<1||r.width>20) {
            SetDlgItemTextW(dlg,Status,L"Enter a starting number and 1 to 20 digits."); return;
        }
    } else { r.find=Text(dlg,First); r.replace=Text(dlg,Second); }
    Names names; names.reserve(s.files.size());
    for(size_t i=0;i<s.files.size();++i) names.push_back(Propose(s.files[i],r,i));
    s.plan=Preview(s.folder,s.files,names); Display(dlg,s);
    EnableWindow(GetDlgItem(dlg,IDOK),s.plan.ready);
    SetDlgItemTextW(dlg,Status,s.plan.ready?L"":L"Review the filenames and status before applying.");
}
inline INT_PTR CALLBACK Dialog(HWND dlg,UINT msg,WPARAM w,LPARAM l) {
    auto* s=reinterpret_cast<State*>(GetWindowLongPtrW(dlg,DWLP_USER));
    if(msg==WM_INITDIALOG) {
        s=reinterpret_cast<State*>(l); SetWindowLongPtrW(dlg,DWLP_USER,reinterpret_cast<LONG_PTR>(s));
        SetWindowTextW(dlg,L"Batch rename");
        NONCLIENTMETRICSW ncm{sizeof(ncm)};
        if(SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS,sizeof(ncm),&ncm,0,GetDpiForWindow(dlg))) s->font=CreateFontIndirectW(&ncm.lfMessageFont);
        HWND mode=Control(dlg,Mode,L"COMBOBOX",L"",CBS_DROPDOWNLIST|WS_TABSTOP,8,7,106,65);
        for(auto name:{L"Find and replace",L"Number sequence"}) SendMessageW(mode,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(name));
        SendMessageW(mode,CB_SETCURSEL,0,0);
        Control(dlg,Keep,L"BUTTON",L"Keep extensions",BS_AUTOCHECKBOX|WS_TABSTOP,123,8,94,13);
        CheckDlgButton(dlg,Keep,BST_CHECKED);
        Control(dlg,FirstLabel,L"STATIC",L"Find",0,8,30,114,11);
        Control(dlg,SecondLabel,L"STATIC",L"Replace with",0,132,30,102,11);
        Control(dlg,WidthLabel,L"STATIC",L"Digits",0,246,30,42,11);
        Control(dlg,First,L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,8,42,117,16);
        Control(dlg,Second,L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,132,42,106,16);
        Control(dlg,Width,L"EDIT",L"3",WS_TABSTOP|ES_NUMBER,246,42,39,16);
        ShowWindow(GetDlgItem(dlg,Width),SW_HIDE); ShowWindow(GetDlgItem(dlg,WidthLabel),SW_HIDE);
        Control(dlg,PreviewButton,L"BUTTON",L"Preview",BS_DEFPUSHBUTTON|WS_TABSTOP,295,42,58,16);
        SendMessageW(dlg,DM_SETDEFID,PreviewButton,0);
        HWND list=Control(dlg,List,WC_LISTVIEWW,L"",WS_BORDER|WS_TABSTOP|LVS_REPORT|LVS_SHOWSELALWAYS,8,66,345,135);
        SendMessageW(list,LVM_SETEXTENDEDLISTVIEWSTYLE,0,LVS_EX_FULLROWSELECT|LVS_EX_LABELTIP|LVS_EX_DOUBLEBUFFER);
        int k=0; for(auto title:{L"Original name",L"Proposed name",L"Status / final path"}) {
            RECT rect{0,0,k==2?106:113,0}; MapDialogRect(dlg,&rect);
            LVCOLUMNW col{}; col.mask=LVCF_TEXT|LVCF_WIDTH; col.pszText=const_cast<wchar_t*>(title); col.cx=rect.right;
            SendMessageW(list,LVM_INSERTCOLUMNW,k++,reinterpret_cast<LPARAM>(&col));
        }
        Control(dlg,Status,L"STATIC",L"",SS_LEFT,8,209,229,30);
        Control(dlg,IDOK,L"BUTTON",L"Apply",WS_TABSTOP,237,208,54,17);
        Control(dlg,IDCANCEL,L"BUTTON",L"Cancel",WS_TABSTOP,299,208,54,17);
        Display(dlg,*s); EnableWindow(GetDlgItem(dlg,IDOK),FALSE); s->initializing=false;
        return TRUE;
    }
    if(!s) return FALSE;
    if(msg==WM_CLOSE) { EndDialog(dlg,IDCANCEL); return TRUE; }
    if(msg!=WM_COMMAND) return FALSE;
    const int id=LOWORD(w), notification=HIWORD(w);
    if(id==IDCANCEL) { EndDialog(dlg,IDCANCEL); return TRUE; }
    if(s->initializing) return FALSE;
    if(id==PreviewButton && notification==BN_CLICKED) { MakePreview(dlg,*s); return TRUE; }
    if(id==IDOK && notification==BN_CLICKED && s->plan.ready) {
        Outcome out=Apply(s->plan); s->touched |= out.touched;
        if(out.success) { EndDialog(dlg,IDOK); return TRUE; }
        s->plan.ready=false; EnableWindow(GetDlgItem(dlg,IDOK),FALSE);
        if(!out.restored) {
            for(int ctl:{Mode,First,Second,Keep,Width,PreviewButton}) EnableWindow(GetDlgItem(dlg,ctl),FALSE);
            SetDlgItemTextW(dlg,IDCANCEL,L"Close");
        }
        Display(dlg,*s,&out.finalPaths);
        Name message=out.error;
        if(out.touched) message+=out.restored?L"\n\nThe previous names were restored.":L"\n\nSome files could not be restored. Their final paths appear in the list.";
        MessageBoxW(dlg,message.c_str(),L"Batch rename",MB_OK|MB_ICONERROR);
        return TRUE;
    }
    if(id==Mode && notification==CBN_SELCHANGE) {
        bool sequence=SendDlgItemMessageW(dlg,Mode,CB_GETCURSEL,0,0)==1;
        s->initializing=true;
        SetDlgItemTextW(dlg,FirstLabel,sequence?L"Prefix":L"Find"); SetDlgItemTextW(dlg,SecondLabel,sequence?L"Start at":L"Replace with");
        SetDlgItemTextW(dlg,First,L""); SetDlgItemTextW(dlg,Second,sequence?L"1":L"");
        ShowWindow(GetDlgItem(dlg,Width),sequence?SW_SHOW:SW_HIDE); ShowWindow(GetDlgItem(dlg,WidthLabel),sequence?SW_SHOW:SW_HIDE);
        s->initializing=false;
    } else if (!((id==First||id==Second||id==Width)&&notification==EN_CHANGE) && !(id==Keep&&notification==BN_CLICKED)) return FALSE;
    if(!s->plan.rows.empty()) { s->plan=Plan{}; Display(dlg,*s); }
    EnableWindow(GetDlgItem(dlg,IDOK),FALSE); SetDlgItemTextW(dlg,Status,L"");
    return TRUE;
}
} // namespace ui
inline bool Show(HWND owner,const Name& folder,const Names& orderedLeafNames) {
    if(orderedLeafNames.empty()) return false;
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_LISTVIEW_CLASSES}; InitCommonControlsEx(&controls);
    struct Template { DLGTEMPLATE dialog; WORD menu,cls,title; };
    alignas(DWORD) Template tpl{};
    tpl.dialog.style=WS_POPUP|WS_CAPTION|WS_SYSMENU|DS_MODALFRAME|DS_CENTER;
    tpl.dialog.cx=361; tpl.dialog.cy=240;
    ui::State s{folder,orderedLeafNames};
    if(DialogBoxIndirectParamW(GetModuleHandleW(nullptr),&tpl.dialog,owner,ui::Dialog,reinterpret_cast<LPARAM>(&s))==-1)
        MessageBoxW(owner,L"FXP could not open Batch rename.",L"Batch rename",MB_OK|MB_ICONERROR);
    if(s.font) DeleteObject(s.font);
    return s.touched;
}
} // namespace fxp_rename
#pragma comment(lib,"gdi32.lib")
