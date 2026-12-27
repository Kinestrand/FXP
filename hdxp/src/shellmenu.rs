//! The real Windows Explorer right-click menu for a file or folder, shown at the pointer.
//! Hand-written COM calls (IShellFolder, IContextMenu, IContextMenu2, IContextMenu3) so no extra crate is needed.
use std::cell::Cell;
use std::ffi::c_void;
use std::path::Path;
use windows_sys::Win32::Foundation::{HWND, LPARAM, LRESULT, POINT, WPARAM};
use windows_sys::Win32::System::Com::{COINIT_APARTMENTTHREADED, CoInitializeEx, CoTaskMemFree, CoUninitialize};
use windows_sys::Win32::UI::Shell::{CMF_NORMAL, CMINVOKECOMMANDINFO, SHBindToParent, SHParseDisplayName};
use windows_sys::Win32::UI::WindowsAndMessaging::{
    CreatePopupMenu, CreateWindowExW, DefWindowProcW, DestroyMenu, DestroyWindow, GetCursorPos,
    PostMessageW, SetForegroundWindow, TPM_RETURNCMD, TPM_RIGHTBUTTON, TrackPopupMenuEx,
    WM_DRAWITEM, WM_INITMENUPOPUP, WM_MEASUREITEM, WM_MENUCHAR, WM_NULL, WS_POPUP,
};

#[repr(C)]
struct WndClassW {
    style: u32,
    lpfn_wnd_proc: Option<unsafe extern "system" fn(HWND, u32, WPARAM, LPARAM) -> LRESULT>,
    cb_cls_extra: i32,
    cb_wnd_extra: i32,
    h_instance: *mut c_void,
    h_icon: *mut c_void,
    h_cursor: *mut c_void,
    hbr_background: *mut c_void,
    lpsz_menu_name: *const u16,
    lpsz_class_name: *const u16,
}

#[link(name = "user32")]
unsafe extern "system" {
    fn RegisterClassW(lp_wnd_class: *const WndClassW) -> u16;
}

#[repr(C)]
struct Guid(u32, u16, u16, [u8; 8]);
const IID_ISHELLFOLDER: Guid = Guid(0x000214E6, 0, 0, [0xC0, 0, 0, 0, 0, 0, 0, 0x46]);
const IID_ICONTEXTMENU: Guid = Guid(0x000214E4, 0, 0, [0xC0, 0, 0, 0, 0, 0, 0, 0x46]);
const IID_ICONTEXTMENU2: Guid = Guid(0x000214F4, 0, 0, [0xC0, 0, 0, 0, 0, 0, 0, 0x46]);
const IID_ICONTEXTMENU3: Guid = Guid(0xBCFCE0A0, 0xEC17, 0x11D0, [0x8D, 0x10, 0, 0xA0, 0xC9, 0x0F, 0x27, 0x19]);

type UnkQi = unsafe extern "system" fn(*mut c_void, *const Guid, *mut *mut c_void) -> i32;
type UnkRel = unsafe extern "system" fn(*mut c_void) -> u32;

#[repr(C)]
struct FolderVtbl {
    _qi: UnkQi,
    _addref: UnkRel,
    release: UnkRel,
    _slots: [usize; 7], // ParseDisplayName .. GetAttributesOf
    get_ui_object_of: unsafe extern "system" fn(*mut c_void, *mut c_void, u32, *const *const c_void, *const Guid, *mut u32, *mut *mut c_void) -> i32,
}
#[repr(C)]
struct MenuVtbl {
    qi: UnkQi,
    _addref: UnkRel,
    release: UnkRel,
    query: unsafe extern "system" fn(*mut c_void, *mut c_void, u32, u32, u32, u32) -> i32,
    invoke: unsafe extern "system" fn(*mut c_void, *const CMINVOKECOMMANDINFO) -> i32,
}
#[repr(C)]
struct Menu2Vtbl {
    _base: MenuVtbl,
    _get_cmd_str: usize,
    handle_menu_msg: unsafe extern "system" fn(*mut c_void, u32, WPARAM, LPARAM) -> i32,
}
#[repr(C)]
struct Menu3Vtbl {
    _base: Menu2Vtbl,
    handle_menu_msg2: unsafe extern "system" fn(*mut c_void, u32, WPARAM, LPARAM, *mut LRESULT) -> i32,
}
#[repr(C)]
struct Obj<T> {
    vtbl: *const T,
}

struct ComGuard(bool);
impl Drop for ComGuard {
    fn drop(&mut self) {
        if self.0 {
            unsafe { CoUninitialize() };
        }
    }
}

thread_local! {
    static ACTIVE_CM2: Cell<*mut c_void> = const { Cell::new(std::ptr::null_mut()) };
    static ACTIVE_CM3: Cell<*mut c_void> = const { Cell::new(std::ptr::null_mut()) };
}

unsafe extern "system" fn menu_wnd_proc(hwnd: HWND, msg: u32, wparam: WPARAM, lparam: LPARAM) -> LRESULT {
    if matches!(msg, WM_INITMENUPOPUP | WM_DRAWITEM | WM_MEASUREITEM | WM_MENUCHAR) {
        let cm3 = ACTIVE_CM3.with(|c| c.get());
        if !cm3.is_null() {
            let mv3 = unsafe { &*(*(cm3 as *mut Obj<Menu3Vtbl>)).vtbl };
            let mut res: LRESULT = 0;
            if unsafe { (mv3.handle_menu_msg2)(cm3, msg, wparam, lparam, &mut res) } >= 0 {
                return res;
            }
        }
        let cm2 = ACTIVE_CM2.with(|c| c.get());
        if !cm2.is_null() && msg != WM_MENUCHAR {
            let mv2 = unsafe { &*(*(cm2 as *mut Obj<Menu2Vtbl>)).vtbl };
            if unsafe { (mv2.handle_menu_msg)(cm2, msg, wparam, lparam) } >= 0 {
                return 0;
            }
        }
    }
    unsafe { DefWindowProcW(hwnd, msg, wparam, lparam) }
}

fn create_host_window() -> HWND {
    let class_name: Vec<u16> = "HDXPMenuHost\0".encode_utf16().collect();
    unsafe {
        let mut wc: WndClassW = std::mem::zeroed();
        wc.lpfn_wnd_proc = Some(menu_wnd_proc);
        wc.lpsz_class_name = class_name.as_ptr();
        RegisterClassW(&wc);
        CreateWindowExW(0, class_name.as_ptr(), std::ptr::null(), WS_POPUP, 0, 0, 0, 0, std::ptr::null_mut(), std::ptr::null_mut(), std::ptr::null_mut(), std::ptr::null())
    }
}

/// Show Explorer's own context menu for `path` at the mouse position and run the chosen command.
/// Returns false if the menu could not be built.
pub fn show(path: &Path) -> bool {
    let wide: Vec<u16> = path.to_string_lossy().encode_utf16().chain(std::iter::once(0)).collect();
    unsafe {
        let hr_com = CoInitializeEx(std::ptr::null(), COINIT_APARTMENTTHREADED as u32);
        let _com = ComGuard(hr_com == 0 || hr_com == 1); // S_OK or S_FALSE

        let host = create_host_window();
        if host.is_null() {
            return false;
        }

        let mut pidl = std::ptr::null_mut();
        if SHParseDisplayName(wide.as_ptr(), std::ptr::null_mut(), &mut pidl, 0, std::ptr::null_mut()) != 0 {
            DestroyWindow(host);
            return false;
        }
        let mut folder: *mut c_void = std::ptr::null_mut();
        let mut child = std::ptr::null_mut();
        if SHBindToParent(pidl, &IID_ISHELLFOLDER as *const _ as *const _, &mut folder, &mut child) != 0 {
            CoTaskMemFree(pidl as *const c_void);
            DestroyWindow(host);
            return false;
        }
        let fv = &*(*(folder as *mut Obj<FolderVtbl>)).vtbl;
        let mut cm: *mut c_void = std::ptr::null_mut();
        let hr = (fv.get_ui_object_of)(folder, host as *mut c_void, 1, &child as *const _ as *const *const c_void, &IID_ICONTEXTMENU, std::ptr::null_mut(), &mut cm);
        let mut ok = false;
        if hr >= 0 && !cm.is_null() {
            let mv = &*(*(cm as *mut Obj<MenuVtbl>)).vtbl;
            let mut cm2: *mut c_void = std::ptr::null_mut();
            let mut cm3: *mut c_void = std::ptr::null_mut();
            let _ = (mv.qi)(cm, &IID_ICONTEXTMENU2, &mut cm2);
            let _ = (mv.qi)(cm, &IID_ICONTEXTMENU3, &mut cm3);

            let menu = CreatePopupMenu();
            if !menu.is_null() {
                if (mv.query)(cm, menu as *mut c_void, 0, 1, 0x7FFF, CMF_NORMAL) >= 0 {
                    let mut pt = POINT { x: 0, y: 0 };
                    GetCursorPos(&mut pt);
                    SetForegroundWindow(host);
                    ACTIVE_CM2.with(|c| c.set(cm2));
                    ACTIVE_CM3.with(|c| c.set(cm3));
                    let cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, host, std::ptr::null());
                    ACTIVE_CM2.with(|c| c.set(std::ptr::null_mut()));
                    ACTIVE_CM3.with(|c| c.set(std::ptr::null_mut()));
                    PostMessageW(host, WM_NULL, 0, 0);
                    if cmd > 0 {
                        let mut info: CMINVOKECOMMANDINFO = std::mem::zeroed();
                        info.cbSize = std::mem::size_of::<CMINVOKECOMMANDINFO>() as u32;
                        info.hwnd = host;
                        info.lpVerb = (cmd - 1) as usize as *const u8;
                        info.nShow = 1;
                        (mv.invoke)(cm, &info);
                    }
                    ok = true;
                }
                DestroyMenu(menu);
            }
            if !cm3.is_null() {
                ((&*(*(cm3 as *mut Obj<Menu3Vtbl>)).vtbl)._base._base.release)(cm3);
            }
            if !cm2.is_null() {
                ((&*(*(cm2 as *mut Obj<Menu2Vtbl>)).vtbl)._base.release)(cm2);
            }
            (mv.release)(cm);
        }
        (fv.release)(folder);
        CoTaskMemFree(pidl as *const c_void);
        DestroyWindow(host);
        ok
    }
}
