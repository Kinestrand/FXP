#![windows_subsystem = "windows"]
// HDXP (Hard drive explorer): a modern disk space treemap.
mod export;
mod filter;
mod fxp_theme;
mod scan;
mod settings;
mod shellmenu;
mod treemap;
mod vt;

use eframe::egui::{self, Color32, Key, Rect, RichText, Sense, Vec2, vec2};
use fxp_theme::FxpAppearance;
use notify::Watcher;
use scan::{NONE, Shared, now_secs, rd, wr};
use settings::Settings;
use std::collections::HashSet;
use std::hash::{Hash, Hasher};
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, mpsc};
use treemap::{FREE, Item, UNKNOWN, fmt_size};

const HELP: &str = "HDXP command line

  hdxp scan <path>[;<path>...]     scan one or more folders or drives
  hdxp load <file.hdxp>            open a snapshot
  hdxp filter <filter>             apply a filter to the view
  hdxp export <name> <file>        export with a named export setup when the scan ends
  hdxp autoclose                   close after all exports
  hdxp --screenshot <file.png>     draw 120 frames, save a picture and exit

Filter examples:  *.jpg;>10mb    \\temp    size > 10 mb    modify < 2 months
  :tag:red    |:a    :attr:h    :class:Audio/Music    (; joins conditions, | negates)

Keys:  Ctrl+N new scan   Backspace back   Shift+Backspace forward   Ctrl+Up up
  Ctrl+Home home   Ctrl+- / Ctrl++ detail   Ctrl+T file classes   Ctrl+F free space
  Ctrl+U unknown space   Ctrl+1..4 tag (red, yellow, green, blue)   Ctrl+0 clear tags";

struct Anim {
    start: f32,
    from: Rect,
    zoom_in: bool,
}

struct View {
    tree: Shared,
    home: u32,
    root: u32,
    back: Vec<u32>,
    fwd: Vec<u32>,
    selected: u32,
    detail: u32,
    show_free: bool,
    show_unknown: bool,
    scan: Option<scan::Scan>,
    sub_scan: Option<scan::Scan>,
    watcher: Option<notify::RecommendedWatcher>,
    events: Option<mpsc::Receiver<notify::Result<notify::Event>>>,
    pending: HashSet<PathBuf>,
    last_flush: f32,
    filter_text: String,
    filter: Option<filter::Filter>,
    filter_err: Option<String>,
    vis: Option<Vec<u64>>,
    vis_gen: u64,
    vis_dirty: bool,
    last_vis: f32,
    tag_gen: u64,
    items: Vec<Item>,
    key: u64,
    ver: u64,
    last_layout: f32,
    anim: Option<Anim>,
    pending_out: Option<u32>,
    ctx_target: u32,
    was_running: bool,
    trail: Vec<(u32, f64)>,
}

impl View {
    fn new(tree: scan::Tree, s: &Settings) -> Self {
        let home = tree.home();
        View {
            tree: Arc::new(std::sync::RwLock::new(tree)),
            home,
            root: home,
            back: vec![],
            fwd: vec![],
            selected: NONE,
            detail: s.detail,
            show_free: s.show_free,
            show_unknown: s.show_unknown,
            scan: None,
            sub_scan: None,
            watcher: None,
            events: None,
            pending: HashSet::new(),
            last_flush: 0.0,
            filter_text: String::new(),
            filter: None,
            filter_err: None,
            vis: None,
            vis_gen: u64::MAX,
            vis_dirty: true,
            last_vis: -10.0,
            tag_gen: 0,
            items: vec![],
            key: 0,
            ver: u64::MAX,
            last_layout: -10.0,
            anim: None,
            pending_out: None,
            ctx_target: NONE,
            was_running: false,
            trail: vec![],
        }
    }

    fn scanning(&self) -> bool {
        self.scan.as_ref().is_some_and(|s| s.is_running()) || self.sub_scan.as_ref().is_some_and(|s| s.is_running())
    }

    fn go(&mut self, id: u32, history: bool) {
        if id == self.root {
            return;
        }
        let t = self.tree.clone();
        let t = rd(&t);
        if t.is_ancestor(self.root, id) {
            if let Some(it) = self.items.iter().find(|i| i.id == id) {
                self.anim = Some(Anim { start: now_secs(), from: it.rect, zoom_in: true });
            }
        } else if t.is_ancestor(id, self.root) {
            self.pending_out = Some(self.root);
        }
        if history {
            self.back.push(self.root);
            self.fwd.clear();
        }
        self.root = id;
        self.key = 0;
    }

    fn apply_filter(&mut self, s: &Settings) {
        match filter::parse(&self.filter_text, &s.classes) {
            Ok(f) => {
                self.filter = f;
                self.filter_err = None;
                self.vis = None;
                self.vis_dirty = true;
            }
            Err(e) => self.filter_err = Some(e),
        }
    }

    fn vis(&self) -> Option<&[u64]> {
        if self.filter.is_some() { self.vis.as_deref() } else { None }
    }
}

struct App {
    s: Settings,
    saved: Settings,
    fxp: FxpAppearance,
    fxp_mtime: Option<std::time::SystemTime>,
    fxp_check: std::time::Instant,
    view: Option<View>,
    log: scan::Log,
    log_seen: usize,
    show_log: bool,
    show_settings: bool,
    show_export: bool,
    show_help: bool,
    show_start: bool,
    start_path: String,
    drives: Vec<scan::DriveEntry>,
    export_sel: usize,
    export_design: bool,
    message: Option<String>,
    confirm_recycle: Option<PathBuf>,
    vt_job: Option<Arc<vt::Progress>>,
    title: String,
    shot: Option<PathBuf>,
    frame: u32,
    shot_done: Arc<AtomicBool>,
    auto_exports: Vec<(String, PathBuf)>,
    autoclose: bool,
    splash: Option<Splash>,
    splash_tex: Option<egui::TextureHandle>,
    splash_logo: Option<egui::TextureHandle>,
}

/// Start-up picture. `manual` = opened from About: stays until clicked.
struct Splash {
    start: std::time::Instant,
    manual: bool,
    seen: bool,
}

const SPLASH_SECS: f32 = 1.8;
const SPLASH_W: f32 = 880.0;
const SPLASH_H: f32 = 500.0;
const SPLASH_PANEL: f32 = 300.0;
const SPLASH_ART: &[u8] = include_bytes!("../assets/splash.png");

const SPLASH_LOGO: &[u8] = include_bytes!("../assets/logo.png");
const APP_ICON: &[u8] = include_bytes!("../assets/hdxp-icon.png");

fn app_icon() -> Option<egui::IconData> {
    let mut dec = png::Decoder::new(std::io::Cursor::new(APP_ICON));
    dec.set_transformations(png::Transformations::EXPAND | png::Transformations::ALPHA);
    let mut r = dec.read_info().ok()?;
    let mut buf = vec![0; r.output_buffer_size()?];
    let info = r.next_frame(&mut buf).ok()?;
    if info.color_type != png::ColorType::Rgba {
        return None;
    }
    buf.truncate(info.buffer_size());
    Some(egui::IconData { rgba: buf, width: info.width, height: info.height })
}

fn decode_splash(ctx: &egui::Context, bytes: &'static [u8], name: &str) -> Option<egui::TextureHandle> {
    let mut dec = png::Decoder::new(std::io::Cursor::new(bytes));
    dec.set_transformations(png::Transformations::EXPAND);
    let mut r = dec.read_info().ok()?;
    let mut buf = vec![0; r.output_buffer_size()?];
    let info = r.next_frame(&mut buf).ok()?;
    let ch = info.color_type.samples();
    let px: Vec<Color32> = buf[..info.buffer_size()].chunks(ch).map(|c| Color32::from_rgb(c[0], c[1], c[2])).collect();
    let img = egui::ColorImage { size: [info.width as usize, info.height as usize], source_size: vec2(info.width as f32, info.height as f32), pixels: px };
    Some(ctx.load_texture(name, img, egui::TextureOptions::LINEAR))
}

/// Splash at launch: on in Settings, and not for scripted runs (screenshot / autoclose).
fn splash_at_launch(s: &Settings) -> bool {
    s.show_splash && !std::env::args().skip(1).any(|a| a.eq_ignore_ascii_case("--screenshot") || a.eq_ignore_ascii_case("autoclose"))
}

fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(std::iter::once(0)).collect()
}

fn shell_open(path: &std::path::Path, verb: &str) {
    use windows_sys::Win32::UI::Shell::{SEE_MASK_INVOKEIDLIST, SHELLEXECUTEINFOW, ShellExecuteExW};
    let (p, v) = (wide(&path.to_string_lossy()), wide(verb));
    let mut info: SHELLEXECUTEINFOW = unsafe { std::mem::zeroed() };
    info.cbSize = std::mem::size_of::<SHELLEXECUTEINFOW>() as u32;
    info.fMask = SEE_MASK_INVOKEIDLIST;
    info.lpVerb = v.as_ptr();
    info.lpFile = p.as_ptr();
    info.nShow = 1;
    unsafe { ShellExecuteExW(&mut info) };
}

fn show_in_explorer(path: &std::path::Path) {
    use std::os::windows::process::CommandExt;
    let _ = std::process::Command::new("explorer").raw_arg(format!("/select,\"{}\"", path.display())).spawn();
}

fn recycle(path: &std::path::Path) -> bool {
    use windows_sys::Win32::UI::Shell::{FO_DELETE, FOF_ALLOWUNDO, FOF_NOCONFIRMATION, FOF_WANTNUKEWARNING, SHFILEOPSTRUCTW, SHFileOperationW};
    use windows_sys::Win32::UI::WindowsAndMessaging::GetForegroundWindow;
    let mut from: Vec<u16> = path.to_string_lossy().encode_utf16().collect();
    from.extend([0, 0]);
    let mut op: SHFILEOPSTRUCTW = unsafe { std::mem::zeroed() };
    op.hwnd = unsafe { GetForegroundWindow() };
    op.wFunc = FO_DELETE;
    op.pFrom = from.as_ptr();
    op.fFlags = (FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING) as u16;
    unsafe { SHFileOperationW(&mut op) == 0 && op.fAnyOperationsAborted == 0 }
}

fn save_png(img: &egui::ColorImage, path: &std::path::Path) -> Result<(), String> {
    let f = std::fs::File::create(path).map_err(|e| e.to_string())?;
    let mut enc = png::Encoder::new(std::io::BufWriter::new(f), img.size[0] as u32, img.size[1] as u32);
    enc.set_color(png::ColorType::Rgba);
    enc.set_depth(png::BitDepth::Eight);
    let bytes: Vec<u8> = img.pixels.iter().flat_map(|c| c.to_array()).collect();
    enc.write_header().and_then(|mut w| w.write_image_data(&bytes)).map_err(|e| e.to_string())
}

fn affine(a: Rect, b: Rect) -> impl Fn(Rect) -> Rect {
    let sx = b.width() / a.width().max(1e-3);
    let sy = b.height() / a.height().max(1e-3);
    move |r: Rect| {
        Rect::from_min_max(
            egui::pos2(b.min.x + (r.min.x - a.min.x) * sx, b.min.y + (r.min.y - a.min.y) * sy),
            egui::pos2(b.min.x + (r.max.x - a.min.x) * sx, b.min.y + (r.max.y - a.min.y) * sy),
        )
    }
}

fn lerp_rect(a: Rect, b: Rect, t: f32) -> Rect {
    Rect::from_min_max(a.min + (b.min - a.min) * t, a.max + (b.max - a.max) * t)
}

impl App {
    fn new(cc: &eframe::CreationContext) -> Self {
        let ctx = &cc.egui_ctx;
        ctx.options_mut(|o| o.zoom_with_keyboard = false);
        let fxp = fxp_theme::load();
        fxp.apply_to_egui(ctx);
        let s = Settings::load();
        let mut app = App {
            saved: s.clone(),
            s,
            fxp,
            fxp_mtime: fxp_theme::ini_mtime(),
            fxp_check: std::time::Instant::now(),
            view: None,
            log: Arc::new(Mutex::new(Vec::new())),
            log_seen: 0,
            show_log: false,
            show_settings: false,
            show_export: false,
            show_help: false,
            show_start: false,
            start_path: String::new(),
            drives: scan::list_drives(),
            export_sel: 0,
            export_design: false,
            message: None,
            confirm_recycle: None,
            vt_job: None,
            title: String::new(),
            shot: None,
            frame: 0,
            shot_done: Arc::new(AtomicBool::new(false)),
            auto_exports: vec![],
            autoclose: false,
            splash: None,
            splash_tex: None,
            splash_logo: None,
        };
        app.command_line(ctx);
        // Not with --screenshot / scripted runs, which must stay deterministic.
        if splash_at_launch(&app.s) {
            app.splash = Some(Splash { start: std::time::Instant::now(), manual: false, seen: false });
        }
        app
    }

    fn sync_fxp_appearance(&mut self, ctx: &egui::Context) {
        if self.fxp_check.elapsed() < std::time::Duration::from_millis(500) {
            return;
        }
        self.fxp_check = std::time::Instant::now();
        let mt = fxp_theme::ini_mtime();
        if mt != self.fxp_mtime {
            self.fxp_mtime = mt;
            let next = fxp_theme::load();
            if next != self.fxp {
                self.fxp = next;
                self.fxp.apply_to_egui(ctx);
            }
        }
    }

    fn command_line(&mut self, ctx: &egui::Context) {
        let args: Vec<String> = std::env::args().skip(1).collect();
        let mut i = 0;
        let (mut scans, mut load, mut filt) = (Vec::<PathBuf>::new(), None, None);
        while i < args.len() {
            let a = args[i].to_lowercase();
            let next = args.get(i + 1).cloned();
            match a.as_str() {
                "--screenshot" => {
                    self.shot = next.map(PathBuf::from);
                    i += 1;
                }
                "scan" => {
                    if let Some(n) = next {
                        if std::path::Path::new(&n).exists() {
                            scans.push(PathBuf::from(n));
                        } else {
                            scans.extend(n.split(';').filter(|p| !p.trim().is_empty()).map(|p| PathBuf::from(p.trim())));
                        }
                    }
                    i += 1;
                }
                "load" => {
                    load = next.map(PathBuf::from);
                    i += 1;
                }
                "filter" => {
                    filt = next;
                    i += 1;
                }
                "export" => {
                    if let (Some(n), Some(f)) = (next, args.get(i + 2)) {
                        self.auto_exports.push((n, PathBuf::from(f)));
                    }
                    i += 2;
                }
                "autoclose" => self.autoclose = true,
                "help" | "--help" | "/?" | "-h" => self.show_help = true,
                _ => {
                    let p = PathBuf::from(&args[i]);
                    if p.extension().is_some_and(|e| e.eq_ignore_ascii_case("hdxp")) {
                        load = Some(p);
                    } else if p.is_dir() {
                        scans.push(p);
                    }
                }
            }
            i += 1;
        }
        if let Some(f) = load {
            self.open_snapshot(&f);
        } else if !scans.is_empty() {
            self.start_scan(scans, ctx);
        }
        if let (Some(v), Some(f)) = (self.view.as_mut(), filt) {
            v.filter_text = f;
            v.apply_filter(&self.s);
        }
    }

    fn start_scan(&mut self, paths: Vec<PathBuf>, ctx: &egui::Context) {
        let mut good = Vec::new();
        for p in paths {
            let p = if p.to_string_lossy().len() == 2 && p.to_string_lossy().ends_with(':') { p.join("\\") } else { p };
            if p.is_dir() {
                good.push(std::fs::canonicalize(&p).map(|c| strip_verbatim(&c)).unwrap_or(p));
            } else {
                self.message = Some(format!("The path \"{}\" does not exist or is not a folder.", p.display()));
            }
        }
        if good.is_empty() {
            return;
        }
        let tree = scan::Tree::new(&good);
        let mut v = View::new(tree, &self.s);
        let roots = rd(&v.tree).nodes[0].children.clone();
        v.scan = Some(scan::start(v.tree.clone(), roots, self.log.clone(), ctx.clone()));
        if self.s.watch {
            let (tx, rx) = mpsc::channel();
            let c = ctx.clone();
            if let Ok(mut w) = notify::recommended_watcher(move |e| {
                let _ = tx.send(e);
                c.request_repaint();
            }) {
                for p in &good {
                    let _ = w.watch(p, notify::RecursiveMode::Recursive);
                }
                v.watcher = Some(w);
                v.events = Some(rx);
            }
        }
        if let Some(old) = &self.view {
            if let Some(s) = &old.scan {
                s.stop();
            }
            if let Some(s) = &old.sub_scan {
                s.stop();
            }
        }
        if let Some(j) = self.vt_job.take() {
            j.stop.store(true, Ordering::Relaxed);
        }
        self.view = Some(v);
        self.show_start = false;
    }

    fn open_snapshot(&mut self, path: &std::path::Path) {
        let hdxp = path.extension().is_some_and(|e| e.eq_ignore_ascii_case("hdxp"));
        match if hdxp { export::load_snapshot(path) } else { export::load_du_listing(path) } {
            Ok(t) => {
                if let Some(old) = &self.view {
                    if let Some(s) = &old.scan {
                        s.stop();
                    }
                    if let Some(s) = &old.sub_scan {
                        s.stop();
                    }
                }
                if let Some(j) = self.vt_job.take() {
                    j.stop.store(true, Ordering::Relaxed);
                }
                self.view = Some(View::new(t, &self.s));
                self.show_start = false;
            }
            Err(e) => self.message = Some(format!("Could not open the snapshot: {e}")),
        }
    }

    /// Drive cards. `cols` = cards per row, `w` = card width.
    fn drive_cards(&self, ui: &mut egui::Ui, cols: usize, w: f32) -> Option<PathBuf> {
        use egui::{Align2, FontId, StrokeKind};
        let th = &self.fxp.theme;
        let mut chosen = None;
        egui::Grid::new("drives").spacing(vec2(14.0, 14.0)).show(ui, |ui| {
            for (i, d) in self.drives.iter().enumerate() {
                let live = d.space.is_some();
                let (rect, resp) = ui.allocate_exact_size(vec2(w, 92.0), if live { Sense::click() } else { Sense::hover() });
                let hot = live && resp.hovered();
                let bg = if hot { th.selfill } else if live { th.panel } else { th.side };
                let edge = if hot { th.selline } else { th.line };
                let (ink, dim) = if live { (th.text, th.dim) } else { (th.dim, th.dim) };
                let p = ui.painter();
                p.rect_filled(rect, 10.0, bg);
                p.rect_stroke(rect, 10.0, (1.0, edge), StrokeKind::Inside);
                let letter = p.text(rect.min + vec2(16.0, 14.0), Align2::LEFT_TOP, d.root.trim_end_matches('\\'), FontId::proportional(20.0), ink);
                let name = if live { d.label.as_str() } else { "No media" };
                p.text(letter.right_top() + vec2(10.0, 5.0), Align2::LEFT_TOP, name, FontId::proportional(14.0), dim);
                if let Some(sp) = &d.space {
                    let used = (1.0 - sp.free as f32 / sp.total.max(1) as f32).clamp(0.0, 1.0);
                    let track = Rect::from_min_size(rect.left_bottom() + vec2(16.0, -36.0), vec2(w - 32.0, 6.0));
                    p.rect_filled(track, 3.0, th.line);
                    let col = if used > 0.9 { th.warn } else { th.active };
                    p.rect_filled(Rect::from_min_size(track.min, vec2(track.width() * used, 6.0)), 3.0, col);
                    p.text(rect.left_bottom() + vec2(16.0, -12.0), Align2::LEFT_BOTTOM, format!("{} free of {}", fmt_size(sp.free), fmt_size(sp.total)), FontId::proportional(12.0), dim);
                } else {
                    p.text(rect.left_bottom() + vec2(16.0, -12.0), Align2::LEFT_BOTTOM, "Not available", FontId::proportional(12.0), dim);
                }
                if live && resp.on_hover_text("Scan this drive").clicked() {
                    chosen = Some(PathBuf::from(&d.root));
                }
                if i % cols == cols - 1 {
                    ui.end_row();
                }
            }
        });
        chosen
    }

    /// Path box with Browse and Start. Returns the paths to scan when Start or Enter is used.
    fn folder_box(&mut self, ui: &mut egui::Ui, width: f32) -> Option<Vec<PathBuf>> {
        let mut go = false;
        ui.label(RichText::new("Path (separate several with ;)").size(13.0).weak());
        let te = ui.add(egui::TextEdit::singleline(&mut self.start_path).hint_text("D:\\Projects").desired_width(width).margin(vec2(10.0, 9.0)));
        ui.horizontal(|ui| {
            let half = (width - ui.spacing().item_spacing.x) / 2.0;
            if ui.add_sized(vec2(half, 38.0), egui::Button::new("Browse…")).on_hover_text("Browse for a folder").clicked() {
                if let Some(p) = rfd::FileDialog::new().pick_folder() {
                    self.start_path = p.display().to_string();
                }
            }
            let start = egui::Button::new(RichText::new("Start").strong().color(treemap::ink_on(self.fxp.theme.active))).fill(self.fxp.theme.active);
            go = ui.add_sized(vec2(half, 38.0), start).clicked();
        });
        let enter = te.lost_focus() && ui.input(|i| i.key_pressed(Key::Enter));
        if (go || enter) && !self.start_path.trim().is_empty() {
            return Some(self.start_path.split(';').filter(|s| !s.trim().is_empty()).map(|s| PathBuf::from(s.trim())).collect());
        }
        None
    }

    fn open_snapshot_dialog(&mut self) {
        if let Some(p) = rfd::FileDialog::new().add_filter("HDXP snapshot or du listing", &["hdxp", "txt", "du"]).pick_file() {
            self.open_snapshot(&p);
        }
    }

    /// Compact version, used by the "New scan" window.
    fn start_panel(&mut self, ui: &mut egui::Ui) {
        let mut paths = self.drive_cards(ui, 3, 200.0).map(|p| vec![p]);
        ui.add_space(12.0);
        if let Some(p) = self.folder_box(ui, 420.0) {
            paths = Some(p);
        }
        if ui.button("Open snapshot…").on_hover_text("Load a saved .hdxp snapshot").clicked() {
            self.open_snapshot_dialog();
        }
        if let Some(p) = paths {
            self.start_scan(p, ui.ctx());
        }
    }

    /// The opening screen: header, drive cards on the left, folder box and color key on the right.
    fn home_page(&mut self, ui: &mut egui::Ui) {
        let side = 340.0;
        let gap = 40.0;
        egui::Frame::NONE.inner_margin(egui::Margin { left: 48, right: 48, top: 28, bottom: 0 }).show(ui, |ui| {
            ui.horizontal(|ui| {
                let th = &self.fxp.theme;
                let (r, _) = ui.allocate_exact_size(Vec2::splat(44.0), Sense::hover());
                let o = r.min;
                for (x, y, w, h, col) in [
                    (0.0, 0.0, 26.0, 26.0, th.folder),
                    (29.0, 0.0, 15.0, 14.0, th.active),
                    (29.0, 17.0, 15.0, 9.0, th.warn),
                    (0.0, 29.0, 18.0, 15.0, th.ok),
                    (21.0, 29.0, 23.0, 15.0, th.selline),
                ] {
                    ui.painter().rect_filled(Rect::from_min_size(o + vec2(x, y), vec2(w, h)), 4.0, col);
                }
                ui.add_space(6.0);
                ui.vertical(|ui| {
                    ui.spacing_mut().item_spacing.y = 2.0;
                    ui.label(RichText::new("HDXP").size(28.0).strong());
                    ui.label(RichText::new("See what fills your drives").size(14.0).weak());
                });
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    if ui.add_sized(vec2(130.0, 38.0), egui::Button::new("Open snapshot…")).on_hover_text("Load a saved .hdxp snapshot").clicked() {
                        self.open_snapshot_dialog();
                    }
                });
            });
            ui.add_space(30.0);
            let mut paths: Option<Vec<PathBuf>> = None;
            let left_w = (ui.available_width() - side - gap).max(300.0);
            let card_w = ((left_w - 28.0) / 3.0).floor();
            ui.horizontal_top(|ui| {
                ui.spacing_mut().item_spacing.x = gap;
                ui.vertical(|ui| {
                    ui.set_width(left_w);
                    ui.label(RichText::new("DRIVES").size(13.0).strong().weak());
                    ui.add_space(6.0);
                    if let Some(p) = self.drive_cards(ui, 3, card_w) {
                        paths = Some(vec![p]);
                    }
                });
                ui.vertical(|ui| {
                    ui.set_width(side);
                    ui.label(RichText::new("OR A FOLDER").size(13.0).strong().weak());
                    ui.add_space(6.0);
                    if let Some(p) = self.folder_box(ui, side) {
                        paths = Some(p);
                    }
                    ui.add_space(24.0);
                    ui.label(RichText::new("COLOR KEY").size(13.0).strong().weak());
                    ui.add_space(6.0);
                    let th = &self.fxp.theme;
                    let folder_col = treemap::folder_color(th, 1, self.s.level_contrast);
                    egui::Grid::new("key").spacing(vec2(12.0, 10.0)).show(ui, |ui| {
                        for (i, (n, col)) in [
                            ("Drive", th.folder),
                            ("Folder", folder_col),
                            ("File", th.active),
                            ("Free space", th.ok),
                            ("Unknown space", th.file),
                        ]
                        .into_iter()
                        .enumerate()
                        {
                            ui.horizontal(|ui| {
                                let (r, _) = ui.allocate_exact_size(Vec2::splat(14.0), Sense::hover());
                                ui.painter().rect_filled(r, 4.0, col);
                                ui.label(RichText::new(n).size(13.0));
                            });
                            if i % 2 == 1 {
                                ui.end_row();
                            }
                        }
                    });
                });
            });
            if let Some(p) = paths {
                self.start_scan(p, ui.ctx());
            }
        });
    }

    fn toolbar(&mut self, ui: &mut egui::Ui) {
        let log_n = self.log.lock().map(|l| l.len()).unwrap_or(0);
        let s = &mut self.s;
        ui.horizontal(|ui| {
            if ui.button("➕").on_hover_text("New scan (Ctrl+N)").clicked() {
                self.show_start = true;
                self.drives = scan::list_drives();
            }
            let Some(v) = self.view.as_mut() else {
                return;
            };
            ui.separator();
            if ui.add_enabled(!v.back.is_empty(), egui::Button::new("⬅")).on_hover_text("Back (Backspace)").clicked() {
                nav_back(v);
            }
            if ui.add_enabled(!v.fwd.is_empty(), egui::Button::new("➡")).on_hover_text("Forward (Shift+Backspace)").clicked() {
                nav_fwd(v);
            }
            let parent = rd(&v.tree).nodes.get(v.root as usize).map(|n| n.parent).unwrap_or(NONE);
            let can_up = v.root != v.home && parent != NONE;
            if ui.add_enabled(can_up, egui::Button::new("⬆")).on_hover_text("Up one level (Ctrl+Up)").clicked() {
                v.go(parent, true);
            }
            if ui.add_enabled(v.root != v.home, egui::Button::new("🏠")).on_hover_text("Home (Ctrl+Home)").clicked() {
                v.go(v.home, true);
            }
            ui.separator();
            let snapshot = rd(&v.tree).snapshot.is_some();
            if v.scan.as_ref().is_some_and(|s| s.is_running()) {
                if ui.button("⏹").on_hover_text("Stop the scan").clicked() {
                    if let Some(s) = &v.scan {
                        s.stop();
                    }
                }
            } else if ui.add_enabled(!snapshot, egui::Button::new("🔄")).on_hover_text("Scan everything again").clicked() {
                let mut t = wr(&v.tree);
                let roots = t.nodes[0].children.clone();
                for &r in &roots {
                    t.clear_children(r);
                }
                drop(t);
                v.scan = Some(scan::start(v.tree.clone(), roots, self.log.clone(), ui.ctx().clone()));
            }
            let sub_running = v.sub_scan.as_ref().is_some_and(|s| s.is_running());
            if ui
                .add_enabled(!snapshot && v.root != v.home && v.root != 0, egui::Button::new(if sub_running { "⏸" } else { "🔃" }))
                .on_hover_text(if sub_running { "Stop the scan of this folder" } else { "Scan this folder again" })
                .clicked()
            {
                if sub_running {
                    if let Some(s) = &v.sub_scan {
                        s.stop();
                    }
                } else {
                    wr(&v.tree).clear_children(v.root);
                    v.sub_scan = Some(scan::start(v.tree.clone(), vec![v.root], self.log.clone(), ui.ctx().clone()));
                }
            }
            ui.separator();
            if ui.add_enabled(v.detail > 1, egui::Button::new("➖")).on_hover_text("Less detail (Ctrl+-)").clicked() {
                v.detail -= 1;
            }
            if ui.add_enabled(v.detail < 30, egui::Button::new("✚")).on_hover_text("More detail (Ctrl++)").clicked() {
                v.detail += 1;
            }
            ui.toggle_value(&mut s.classes_style, "🎨").on_hover_text("Color files by type (Ctrl+T)");
            ui.toggle_value(&mut v.show_free, "🟩").on_hover_text("Show free space (Ctrl+F)");
            ui.toggle_value(&mut v.show_unknown, "⬜").on_hover_text("Show unknown or unreadable space (Ctrl+U)");
            ui.separator();
            let te = ui.add(
                egui::TextEdit::singleline(&mut v.filter_text)
                    .hint_text("Filter, e.g. *.jpg;>10mb")
                    .desired_width(260.0),
            );
            let te = if let Some(e) = &v.filter_err { te.on_hover_text(format!("Filter contains errors:\n{e}")) } else { te.on_hover_text(HELP.split("\n\n").nth(1).unwrap_or("")) };
            if v.filter_err.is_some() {
                ui.painter().rect_stroke(te.rect, 2.0, (1.5, self.fxp.theme.warn), egui::StrokeKind::Outside);
            }
            let enter = te.lost_focus() && ui.input(|i| i.key_pressed(Key::Enter));
            if ui.button("Filter").on_hover_text("Apply the filter (Enter)").clicked() || enter {
                v.apply_filter(s);
            }
            ui.separator();
            if ui.button("💾").on_hover_text("Export or save a snapshot").clicked() {
                self.show_export = true;
            }
            if ui.button("⚙").on_hover_text("Settings").clicked() {
                self.show_settings = true;
            }
            let log_label = if log_n > self.log_seen { format!("📋 {}", log_n) } else { "📋".into() };
            if ui.button(log_label).on_hover_text("Scan log (folders that could not be read)").clicked() {
                self.show_log = !self.show_log;
                self.log_seen = log_n;
            }
            if ui.button("❓").on_hover_text("Filters, keys and command line").clicked() {
                self.show_help = !self.show_help;
            }
        });
    }

    fn status_bar(&self, ui: &mut egui::Ui) {
        let Some(v) = &self.view else {
            ui.label("Ready");
            return;
        };
        let t = rd(&v.tree);
        let h = &t.nodes[v.home as usize];
        ui.horizontal(|ui| {
            ui.label(format!("{} files, {} folders", h.files, h.dirs));
            ui.separator();
            ui.label(format!("{} on disk ({} logical)", fmt_size(h.disk), fmt_size(h.size)));
            ui.separator();
            if let Some(sc) = &v.scan {
                if sc.is_running() {
                    // Scan progress: a bar when the drive size is known, otherwise a count.
                    let used = t.drive.map(|d| d.total.saturating_sub(d.free)).unwrap_or(0);
                    let secs = sc.started.elapsed().as_secs_f32();
                    let bar = if used > 0 {
                        let f = (h.disk as f32 / used as f32).clamp(0.0, 1.0);
                        egui::ProgressBar::new(f).text(format!("Scanning {:.0}%  ·  {secs:.0} s", f * 100.0))
                    } else {
                        egui::ProgressBar::new(0.0).animate(true).text(format!("Scanning…  {secs:.0} s"))
                    };
                    ui.add(bar.desired_width(240.0).desired_height(14.0));
                } else if let Some(s) = *sc.took.lock().unwrap_or_else(|e| e.into_inner()) {
                    ui.label(if s < 1.0 { format!("Scanned in {:.0} ms", s * 1000.0) } else { format!("Scanned in {s:.1} s") });
                }
            }
            if let Some(j) = self.vt_job.as_ref().filter(|j| !j.finished.load(Ordering::Relaxed)) {
                ui.separator();
                let (d, n) = (j.done.load(Ordering::Relaxed), j.total.load(Ordering::Relaxed));
                let f = if n > 0 { d as f32 / n as f32 } else { 0.0 };
                let note = j.note.lock().unwrap_or_else(|e| e.into_inner()).clone();
                ui.add(egui::ProgressBar::new(f).text(format!("VirusTotal {d}/{n}  ·  {} flagged", j.flagged.load(Ordering::Relaxed))).desired_width(220.0).desired_height(14.0))
                    .on_hover_text(note);
                if ui.small_button("Stop").clicked() {
                    j.stop.store(true, Ordering::Relaxed);
                }
            }
            if let Some(d) = v.vis() {
                ui.separator();
                ui.label(format!("Filter shows {}", fmt_size(d.get(v.home as usize).copied().unwrap_or(0))));
            }
            if v.selected != NONE && (v.selected as usize) < t.nodes.len() {
                ui.separator();
                ui.label(t.path_of(v.selected).display().to_string());
            }
        });
    }

    fn update_view(&mut self, ctx: &egui::Context) {
        let Some(v) = self.view.as_mut() else { return };
        let now = now_secs();
        // File system changes: debounce, then re-read the folders involved.
        if let Some(rx) = &v.events {
            while let Ok(ev) = rx.try_recv() {
                if let Ok(ev) = ev {
                    for p in ev.paths {
                        if let Some(par) = p.parent() {
                            v.pending.insert(par.to_path_buf());
                        }
                        v.pending.insert(p);
                    }
                }
            }
        }
        if !v.pending.is_empty() && now - v.last_flush > 0.4 {
            v.last_flush = now;
            let paths: Vec<PathBuf> = v.pending.drain().collect();
            let mut ids = HashSet::new();
            {
                let t = rd(&v.tree);
                for p in &paths {
                    let mut q = Some(p.as_path());
                    while let Some(pp) = q {
                        if let Some(id) = t.find(pp) {
                            if t.nodes[id as usize].is_dir {
                                ids.insert(id);
                            }
                            break;
                        }
                        q = pp.parent();
                    }
                }
            }
            for id in ids {
                let (tree, log, c) = (v.tree.clone(), self.log.clone(), ctx.clone());
                std::thread::spawn(move || scan::refresh(&tree, id, &log, &c));
            }
        }
        // Filtered sizes: recompute on change, at most once a second while the tree grows.
        let ver = rd(&v.tree).ver;
        if let Some(f) = &v.filter {
            if v.vis.is_none() || v.vis_dirty || (ver != v.vis_gen && now - v.last_vis > 1.0) {
                let (vis, _) = filter::compute(&rd(&v.tree), f);
                v.vis = Some(vis);
                v.vis_gen = ver;
                v.vis_dirty = false;
                v.last_vis = now;
            }
        }
        // Scan finished: flash the taskbar if hidden, then run command line exports.
        let running = v.scanning();
        if v.was_running && !running {
            if ctx.input(|i| i.viewport().focused) == Some(false) {
                ctx.send_viewport_cmd(egui::ViewportCommand::RequestUserAttention(egui::UserAttentionType::Informational));
            }
            if !self.auto_exports.is_empty() {
                for (name, file) in std::mem::take(&mut self.auto_exports) {
                    let t = rd(&v.tree);
                    let res = if name.eq_ignore_ascii_case("snapshot") || file.extension().is_some_and(|e| e == "hdxp") {
                        export::save_snapshot(&t, v.vis(), v.root, &file).map_err(|e| e.to_string())
                    } else if let Some(cfg) = self.s.exports.iter().find(|c| c.name == name) {
                        std::fs::write(&file, export::text(&t, v.vis(), v.root, cfg, usize::MAX)).map_err(|e| e.to_string())
                    } else {
                        Err(format!("Unable to find export configuration \"{name}\""))
                    };
                    if let Err(e) = res {
                        scan::log_push(&self.log, format!("Auto export error: {e}"));
                    }
                }
                if self.autoclose {
                    ctx.send_viewport_cmd(egui::ViewportCommand::Close);
                }
            }
        }
        v.was_running = running;
        if running || v.anim.is_some() || !v.pending.is_empty() {
            ctx.request_repaint_after(std::time::Duration::from_millis(self.s.refresh_ms as u64));
        }
        // Window title: scanned path and free space.
        let t = rd(&v.tree);
        let mut title = format!("HDXP - {}", t.display_name(v.home));
        if let Some(d) = t.drive {
            title += &format!(" - {} free", fmt_size(d.free));
        }
        drop(t);
        if title != self.title {
            ctx.send_viewport_cmd(egui::ViewportCommand::Title(title.clone()));
            self.title = title;
        }
    }

    fn map_panel(&mut self, ui: &mut egui::Ui) {
        let Some(v) = self.view.as_mut() else { return };
        let full = ui.available_rect_before_wrap();
        let resp = ui.allocate_rect(full, Sense::click());
        let painter = ui.painter_at(full);
        let th = &self.fxp.theme;
        painter.rect_filled(full, 0.0, th.app);
        // Left strip: how much of the whole scan this view shows.
        let bar_w = 6.0;
        let area = Rect::from_min_max(full.min + vec2(bar_w + 4.0, 0.0), full.max);
        let tree = v.tree.clone();
        let t = rd(&tree);
        if v.root as usize >= t.nodes.len() || t.nodes[v.root as usize].dead {
            v.root = v.home;
        }
        let vis: Option<&[u64]> = if v.filter.is_some() { v.vis.as_deref() } else { None };
        let at_home = v.root == v.home;
        let free = if at_home && v.show_free { t.drive.map(|d| d.free).unwrap_or(0) } else { 0 };
        let unknown = if at_home && v.show_unknown && vis.is_none() {
            t.drive.map(|d| d.total.saturating_sub(d.free).saturating_sub(t.nodes[v.home as usize].disk)).unwrap_or(0)
        } else {
            0
        };
        let home_size = treemap::size_of(&t, vis, v.home).max(1);
        let frac = (treemap::size_of(&t, vis, v.root) as f32 / home_size as f32).clamp(0.0, 1.0);
        let strip = Rect::from_min_size(full.min + vec2(2.0, 0.0), vec2(bar_w, full.height()));
        painter.rect_filled(strip, 2.0, th.line);
        painter.rect_filled(
            Rect::from_min_max(egui::pos2(strip.min.x, strip.max.y - strip.height() * frac), strip.max),
            2.0,
            th.selline,
        );
        // Layout, redone when something visible changed (at most every refresh_ms while scanning).
        let font_px = self.fxp.treemap_font_px();
        let header = font_px + 6.0;
        let mut h = std::collections::hash_map::DefaultHasher::new();
        (v.root, v.detail, v.selected, free, unknown, v.tag_gen, v.vis_gen, vis.is_some()).hash(&mut h);
        (area.min.x.to_bits(), area.min.y.to_bits(), area.max.x.to_bits(), area.max.y.to_bits()).hash(&mut h);
        (self.s.min_px.to_bits(), self.s.sorting, self.s.proportions, font_px.to_bits()).hash(&mut h);
        let key = h.finish();
        let now = now_secs();
        if key != v.key || (t.ver != v.ver && now - v.last_layout >= self.s.refresh_ms as f32 / 1000.0) {
            let p = treemap::Params {
                min_px: self.s.min_px,
                detail: v.detail,
                header,
                sorting: self.s.sorting,
                ratio: self.s.ratio(),
                free,
                unknown,
                selected: v.selected,
                vis,
            };
            v.items = treemap::layout(&t, v.root, area, &p);
            v.key = key;
            v.ver = t.ver;
            v.last_layout = now;
            if let Some(old) = v.pending_out.take() {
                if let Some(it) = v.items.iter().find(|i| i.id == old) {
                    v.anim = Some(Anim { start: now, from: it.rect, zoom_in: false });
                }
            }
        }
        // Zoom animation: the new view grows out of the clicked box, or shrinks into place.
        let dur = self.s.zoom_secs();
        let map: Box<dyn Fn(Rect) -> Rect> = match &v.anim {
            Some(a) if dur > 0.0 && now - a.start < dur => {
                let x = ((now - a.start) / dur).clamp(0.0, 1.0);
                let e = 1.0 - (1.0 - x) * (1.0 - x);
                ui.ctx().request_repaint();
                if a.zoom_in {
                    Box::new(affine(area, lerp_rect(a.from, area, e)))
                } else {
                    Box::new(affine(lerp_rect(a.from, area, e), area))
                }
            }
            _ => {
                v.anim = None;
                Box::new(|r| r)
            }
        };
        let pointer = resp.hover_pos();
        let hovered = pointer.and_then(|p| treemap::hit(&v.items, &map, p)).map(|i| v.items[i].id).unwrap_or(NONE);
        let mut halo = vec![];
        if hovered != NONE {
            halo.push(hovered);
            let mut p = if hovered < UNKNOWN { t.nodes[hovered as usize].parent } else { v.root };
            while halo.len() <= self.s.halo_levels as usize && p != NONE && p != 0 {
                halo.push(p);
                if p == v.root {
                    break;
                }
                p = t.nodes[p as usize].parent;
            }
        }
        let look = treemap::Look { s: &self.s, theme: &self.fxp.theme, font_px, halo: &halo, selected: v.selected, now, header };
        let mp = painter.with_clip_rect(area);
        treemap::paint(&mp, &t, &v.items, &map, &look, vis, free, unknown);
        if self.s.mouse_trail {
            let tm = ui.input(|i| i.time);
            if v.trail.last().map(|x| x.0) != Some(hovered) {
                if let Some(l) = v.trail.last_mut() {
                    l.1 = tm; // time the pointer left this box
                }
                if hovered != NONE {
                    v.trail.push((hovered, f64::MAX));
                }
            }
            v.trail.retain(|x| x.1 == f64::MAX || tm - x.1 < 0.9);
            for (id, t0) in &v.trail {
                if *id == hovered {
                    continue;
                }
                if let Some(it) = v.items.iter().rev().find(|i| i.id == *id) {
                    let a = (1.0 - ((tm - t0) / 0.9) as f32).clamp(0.0, 1.0);
                    if *t0 == f64::MAX {
                        continue;
                    }
                    mp.rect_stroke(map(it.rect), 2.0, (2.0, self.fxp.theme.selline.gamma_multiply(a * 0.55)), egui::StrokeKind::Inside);
                }
            }
            if !v.trail.is_empty() {
                ui.ctx().request_repaint();
            }
        }
        // Tooltip with item details.
        if hovered != NONE && v.anim.is_none() {
            let s = &self.s;
            resp.clone().on_hover_ui_at_pointer(|ui| {
                ui.set_max_width(420.0);
                match hovered {
                    FREE => {
                        ui.strong("Free space");
                        ui.label(fmt_size(free));
                    }
                    UNKNOWN => {
                        ui.strong("Unknown space");
                        ui.label(fmt_size(unknown));
                        ui.label("Space used on the drive that the scan has not reached or could not read.");
                    }
                    id => {
                        let nd = &t.nodes[id as usize];
                        ui.strong(t.display_name(id));
                        ui.label(t.path_of(id).display().to_string());
                        if let Some(d) = vis {
                            ui.label(format!("Shown by filter: {}", fmt_size(d.get(id as usize).copied().unwrap_or(0))));
                        }
                        ui.label(format!("On disk: {}   Size: {}", fmt_size(nd.disk), fmt_size(nd.size)));
                        if nd.is_dir {
                            ui.label(format!(
                                "{} items inside, {} files and {} folders in all",
                                nd.children.len(),
                                nd.files,
                                nd.dirs
                            ));
                            if !nd.scanned {
                                ui.label("Not scanned yet");
                            }
                        } else {
                            if s.tooltip_dates {
                                let f = |ft| {
                                    let (d, tm) = export::local_datetime(ft);
                                    format!("{d} {tm}")
                                };
                                ui.label(format!("Created {}\nModified {}\nAccessed {}", f(nd.ctime), f(nd.mtime), f(nd.atime)));
                            }
                            if s.tooltip_age {
                                ui.label(format!(
                                    "Age: created {}, modified {}, accessed {}",
                                    export::age_text(nd.ctime),
                                    export::age_text(nd.mtime),
                                    export::age_text(nd.atime)
                                ));
                            }
                        }
                        if nd.tag > 0 {
                            ui.label(format!("Tag: {}", ["red", "yellow", "green", "blue"][nd.tag as usize - 1]));
                        }
                    }
                }
            });
        }
        let dbl = resp.double_clicked();
        if resp.clicked() && hovered < UNKNOWN {
            v.selected = hovered;
        }
        if resp.secondary_clicked() {
            v.ctx_target = if hovered < UNKNOWN { hovered } else { NONE };
        }
        let target = v.ctx_target;
        let target_info = (target != NONE && (target as usize) < t.nodes.len())
            .then(|| (t.path_of(target), t.nodes[target as usize].is_dir, t.nodes[target as usize].tag));
        let snap = t.snapshot.is_some();
        drop(t);
        if dbl && hovered < UNKNOWN {
            let t = rd(&tree);
            let nd = &t.nodes[hovered as usize];
            let to = if nd.is_dir { hovered } else { nd.parent };
            drop(t);
            if to != NONE && to != 0 {
                v.go(to, true);
            }
        }
        let mut action = None;
        if let Some((path, is_dir, tag)) = target_info {
            resp.context_menu(|ui| {
                ui.label(RichText::new(path.file_name().map(|f| f.to_string_lossy().to_string()).unwrap_or(path.display().to_string())).strong());
                ui.separator();
                for (label, a) in [("Open", 1), ("Show in Explorer", 2), ("Copy path", 3), ("Properties", 4)] {
                    if snap && a != 3 {
                        continue;
                    }
                    if ui.button(label).clicked() {
                        action = Some(a);
                        ui.close();
                    }
                }
                if is_dir && ui.button("Zoom here").clicked() {
                    action = Some(5);
                    ui.close();
                }
                if !snap && ui.button("More options (Explorer menu)…").clicked() {
                    action = Some(8);
                    ui.close();
                }
                if !snap && is_dir && ui.button("Open in new window").clicked() {
                    action = Some(7);
                    ui.close();
                }
                ui.menu_button("Tag", |ui| {
                    for (i, n) in ["Red", "Yellow", "Green", "Blue"].iter().enumerate() {
                        if ui.selectable_label(tag == i as u8 + 1, *n).clicked() {
                            action = Some(10 + i as u8 + 1);
                            ui.close();
                        }
                    }
                });
                if !snap && ui.button("Check with VirusTotal").on_hover_text("Sends only SHA-256 hashes, never the files").clicked() {
                    action = Some(9);
                    ui.close();
                }
                ui.separator();
                if !snap && path.parent().is_some() && ui.button("Move to Recycle Bin…").clicked() {
                    action = Some(6);
                    ui.close();
                }
            });
            match action {
                Some(1) => shell_open(&path, "open"),
                Some(2) => show_in_explorer(&path),
                Some(3) => ui.ctx().copy_text(path.display().to_string()),
                Some(4) => shell_open(&path, "properties"),
                Some(5) => v.go(target, true),
                Some(8) => {
                    if !shellmenu::show(&path) {
                        self.message = Some("Explorer could not show its menu for this item.".into());
                    }
                }
                Some(7) => {
                    if let Ok(exe) = std::env::current_exe() {
                        let _ = std::process::Command::new(exe).arg("scan").arg(&path).spawn();
                    }
                }
                Some(6) => self.confirm_recycle = Some(path),
                Some(9) => {
                    let key = if self.s.vt_key.trim().is_empty() { std::env::var("VT_API_KEY").unwrap_or_default() } else { self.s.vt_key.clone() };
                    if self.vt_job.as_ref().is_some_and(|j| !j.finished.load(Ordering::Relaxed)) {
                        self.message = Some("A VirusTotal check is already running. Stop it first (status bar).".into());
                    } else if key.trim().is_empty() {
                        self.message = Some("Add your VirusTotal API key in Settings > VirusTotal (a free key works), or set VT_API_KEY.".into());
                    } else {
                        let ctx = ui.ctx().clone();
                        self.vt_job = Some(vt::start(tree.clone(), target, key.trim().to_string(), self.s.vt_vtai, self.s.vt_all, self.s.vt_skip_system, self.s.vt_delay, self.log.clone(), ctx));
                    }
                }
                Some(n) if n > 10 => toggle_tag(v, target, n - 10),
                _ => {}
            }
        }
        // Keys stay with the map unless a text box has focus (Ctrl combinations always work).
        let typing = ui.ctx().egui_wants_keyboard_input();
        let target = if hovered < UNKNOWN { hovered } else { v.selected };
        let mut keys = vec![];
        ui.input(|i| {
            let c = i.modifiers.command;
            let k = |key| i.key_pressed(key);
            if c && k(Key::N) { keys.push("new") }
            if !typing && k(Key::Backspace) { keys.push(if i.modifiers.shift { "fwd" } else { "back" }) }
            if c && k(Key::ArrowUp) { keys.push("up") }
            if c && k(Key::Home) { keys.push("home") }
            if c && k(Key::Minus) { keys.push("less") }
            if c && (k(Key::Plus) || k(Key::Equals)) { keys.push("more") }
            if c && k(Key::T) { keys.push("classes") }
            if c && k(Key::F) { keys.push("free") }
            if c && k(Key::U) { keys.push("unknown") }
            for (n, key) in [Key::Num0, Key::Num1, Key::Num2, Key::Num3, Key::Num4].into_iter().enumerate() {
                let allowed = if n == 0 { c } else { c || !typing };
                if k(key) && allowed {
                    keys.push(["tag0", "tag1", "tag2", "tag3", "tag4"][n]);
                }
            }
            if k(Key::Escape) { keys.push("esc") }
        });
        for key in keys {
            match key {
                "new" => {
                    self.show_start = true;
                    self.drives = scan::list_drives();
                }
                "back" => nav_back(v),
                "fwd" => nav_fwd(v),
                "up" => {
                    let p = rd(&v.tree).nodes[v.root as usize].parent;
                    if v.root != v.home && p != NONE {
                        v.go(p, true);
                    }
                }
                "home" => v.go(v.home, true),
                "less" => v.detail = v.detail.saturating_sub(1).max(1),
                "more" => v.detail = (v.detail + 1).min(30),
                "classes" => self.s.classes_style = !self.s.classes_style,
                "free" => v.show_free = !v.show_free,
                "unknown" => v.show_unknown = !v.show_unknown,
                "tag0" => {
                    let mut t = wr(&v.tree);
                    let mut stack = vec![v.root];
                    while let Some(i) = stack.pop() {
                        t.nodes[i as usize].tag = 0;
                        stack.extend(t.nodes[i as usize].children.iter().copied());
                    }
                    drop(t);
                    v.tag_gen += 1;
                    v.vis_dirty = true;
                }
                "esc" => self.show_start = false,
                k if k.starts_with("tag") && target != NONE => toggle_tag(v, target, k.as_bytes()[3] - b'0'),
                _ => {}
            }
        }
    }

    fn windows(&mut self, ctx: &egui::Context) {
        if self.show_start && self.view.is_some() {
            let mut open = true;
            egui::Window::new("New scan").open(&mut open).collapsible(false).resizable(false).show(ctx, |ui| self.start_panel(ui));
            if !open {
                self.show_start = false;
            }
        }
        if let Some(m) = self.message.clone() {
            egui::Modal::new(egui::Id::unique("message")).show(ctx, |ui| {
                ui.label(m);
                if ui.button("OK").clicked() {
                    self.message = None;
                }
            });
        }
        if let Some(p) = self.confirm_recycle.clone() {
            egui::Modal::new(egui::Id::unique("recycle")).show(ctx, |ui| {
                ui.label(format!("Move this to the Recycle Bin?\n\n{}", p.display()));
                ui.label(RichText::new("A folder goes with everything in it, also what the filter hides.").weak());
                ui.horizontal(|ui| {
                    if ui.button("Move to Recycle Bin").clicked() {
                        if !recycle(&p) {
                            self.message = Some(format!("Could not move {} to the Recycle Bin.", p.display()));
                        } else if !self.s.watch {
                            if let (Some(v), Some(parent)) = (&self.view, p.parent()) {
                                let pid = rd(&v.tree).find(parent);
                                if let Some(id) = pid {
                                    let (tree, log, c) = (v.tree.clone(), self.log.clone(), ctx.clone());
                                    std::thread::spawn(move || scan::refresh(&tree, id, &log, &c));
                                }
                            }
                        }
                        self.confirm_recycle = None;
                    }
                    if ui.button("Cancel").clicked() {
                        self.confirm_recycle = None;
                    }
                });
            });
        }
        let mut open = self.show_help;
        egui::Window::new("HDXP help").open(&mut open).show(ctx, |ui| {
            ui.label(RichText::new(HELP).monospace());
        });
        self.show_help = open;
        let mut open = self.show_log;
        egui::Window::new("Scan log").open(&mut open).default_size([640.0, 320.0]).show(ctx, |ui| {
            let mut l = self.log.lock().unwrap_or_else(|e| e.into_inner());
            ui.horizontal(|ui| {
                ui.label(format!("{} messages", l.len()));
                if ui.button("Clear").clicked() {
                    l.clear();
                }
                if ui.button("Copy all").clicked() {
                    ui.ctx().copy_text(l.join("\r\n"));
                }
            });
            egui::ScrollArea::vertical().stick_to_bottom(true).show_rows(ui, 18.0, l.len(), |ui, range| {
                for line in &l[range] {
                    ui.label(line);
                }
            });
            self.log_seen = l.len();
        });
        self.show_log = open;
        self.settings_window(ctx);
        self.export_window(ctx);
    }

    fn settings_window(&mut self, ctx: &egui::Context) {
        let mut open = self.show_settings;
        let mut about = false;
        let show_about = &mut about;
        let s = &mut self.s;
        egui::Window::new("Settings").open(&mut open).default_width(420.0).show(ctx, |ui| {
            egui::ScrollArea::vertical().max_height(560.0).show(ui, |ui| {
                ui.collapsing("Layout", |ui| {
                    ui.add(egui::Slider::new(&mut s.min_px, 2.0..=40.0).text("Smallest box shown (pixels)"));
                    ui.add(egui::Slider::new(&mut s.proportions, -50..=20).text("Box proportions"))
                        .on_hover_text("Above zero favors wide boxes, below zero tall ones");
                    ui.add(egui::Slider::new(&mut s.detail, 1..=10).text("Detail level for new scans"));
                    ui.checkbox(&mut s.sorting, "Biggest items top left");
                    ui.checkbox(&mut s.show_free, "Show free space in new scans");
                    ui.checkbox(&mut s.show_unknown, "Show unknown space in new scans");
                });
                ui.collapsing("Animation", |ui| {
                    ui.add(egui::Slider::new(&mut s.zoom_steps, 0..=20).text("Zoom animation length"));
                    ui.add(egui::Slider::new(&mut s.refresh_ms, 16..=500).text("Redraw while scanning (ms)"));
                });
                ui.collapsing("Behavior", |ui| {
                    ui.checkbox(&mut s.watch, "Follow file changes live (applies to new scans)");
                    ui.checkbox(&mut s.include_streams, "Count NTFS alternate data streams (slower)");
                    ui.checkbox(&mut s.tooltip_dates, "Show file dates in tooltips");
                    ui.checkbox(&mut s.tooltip_age, "Show file age in tooltips");
                    ui.checkbox(&mut s.show_splash, "Show the splash screen at start-up")
                        .on_hover_text("When off, the splash only appears from About");
                });
                ui.collapsing("Look", |ui| {
                    ui.add(egui::Slider::new(&mut s.level_contrast, 0.0..=30.0).text("Depth shading"));
                    ui.add(egui::Slider::new(&mut s.halo_levels, 0..=10).text("Hover halo levels"));
                    ui.checkbox(&mut s.hover, "Highlight the box under the mouse");
                    ui.checkbox(&mut s.mouse_trail, "Fading trail behind the mouse");
                    ui.checkbox(&mut s.shadow, "Drop shadow under the selected box");
                });
                ui.collapsing("VirusTotal", |ui| {
                    ui.horizontal(|ui| {
                        ui.label("Service");
                        ui.radio_value(&mut s.vt_vtai, false, "VirusTotal API key");
                        ui.radio_value(&mut s.vt_vtai, true, "VTAI (free agent token)")
                            .on_hover_text("ai.virustotal.com, no VirusTotal account; register once at docs.virustotal.com/docs/vtai-overview and paste the token below");
                    });
                    ui.label(if s.vt_vtai { "VTAI token" } else { "API key" });
                    ui.add(egui::TextEdit::singleline(&mut s.vt_key).password(true).desired_width(300.0))
                        .on_hover_text("A free key from virustotal.com works (4 lookups a minute, 500 a day). The VT_API_KEY variable is used when this is empty.");
                    ui.checkbox(&mut s.vt_all, "Check every file type, not only programs, scripts and archives");
                    ui.checkbox(&mut s.vt_skip_system, "Ignore known system files")
                        .on_hover_text("Skips everything under the Windows folder and files marked System");
                    ui.add(egui::Slider::new(&mut s.vt_delay, 0.0..=60.0).text("Seconds between lookups"))
                        .on_hover_text("15.5 suits the free key; lower it only with a paid key");
                    ui.label(RichText::new("Only SHA-256 hashes are sent, never your files. Amber outline: suspicious. Red outline: 3 or more engines flag it.").weak());
                });
                ui.collapsing("File types", |ui| {
                    let mut remove = None;
                    for (i, c) in s.classes.iter_mut().enumerate() {
                        ui.horizontal(|ui| {
                            ui.color_edit_button_srgb(&mut c.color);
                            ui.add(egui::TextEdit::singleline(&mut c.name).desired_width(140.0));
                            ui.add(egui::TextEdit::singleline(&mut c.exts).desired_width(180.0)).on_hover_text("Extensions separated by ;");
                            if ui.button("🗑").on_hover_text("Remove").clicked() {
                                remove = Some(i);
                            }
                        });
                    }
                    if let Some(i) = remove {
                        s.classes.remove(i);
                    }
                    if ui.button("Add file type").clicked() {
                        s.classes.push(settings::FileClass { name: "New type".into(), exts: "".into(), color: [200, 120, 255] });
                    }
                });
                ui.add_space(6.0);
                ui.horizontal(|ui| {
                    if ui.button("Restore defaults").clicked() {
                        *s = Settings::default();
                    }
                    if ui.button("About HDXP").on_hover_text("Show the splash screen").clicked() {
                        *show_about = true;
                    }
                });
            });
        });
        self.show_settings = open;
        if about && self.splash.is_none() {
            self.splash = Some(Splash { start: std::time::Instant::now(), manual: true, seen: false });
        }
        if self.s != self.saved {
            if let Err(e) = self.s.save() {
                scan::log_push(&self.log, format!("Error saving settings: {e}"));
            }
            self.saved = self.s.clone();
        }
    }

    fn export_window(&mut self, ctx: &egui::Context) {
        if !self.show_export {
            return;
        }
        let Some(v) = self.view.as_ref() else {
            self.show_export = false;
            return;
        };
        let mut open = true;
        let names: Vec<String> = std::iter::once("HDXP snapshot (.hdxp)".to_string()).chain(self.s.exports.iter().map(|c| c.name.clone())).collect();
        self.export_sel = self.export_sel.min(names.len() - 1);
        let mut do_export = false;
        egui::Window::new("Export").open(&mut open).default_size([640.0, 460.0]).show(ctx, |ui| {
            ui.horizontal(|ui| {
                egui::ComboBox::from_id_salt("export_cfg").width(260.0).selected_text(&names[self.export_sel]).show_ui(ui, |ui| {
                    for (i, n) in names.iter().enumerate() {
                        ui.selectable_value(&mut self.export_sel, i, n);
                    }
                });
                if ui.toggle_value(&mut self.export_design, "🔧").on_hover_text("Edit this export setup").changed() && self.export_sel == 0 && self.export_design {
                    if self.s.exports.is_empty() {
                        self.s.exports.push(settings::ExportConfig { name: "New export".into(), header: String::new(), detail: "<%pathfile%>{&br}".into(), footer: String::new() });
                    }
                    self.export_sel = 1;
                }
                if ui.button("➕").on_hover_text("New export setup").clicked() {
                    self.s.exports.push(settings::ExportConfig { name: format!("Export {}", self.s.exports.len() + 1), header: String::new(), detail: "{script}<%pathfile%>{&tab}<%disksize%>{&br}".into(), footer: String::new() });
                    self.export_sel = self.s.exports.len();
                    self.export_design = true;
                }
                if self.export_sel > 0 && ui.button("🗑").on_hover_text("Delete this export setup").clicked() {
                    self.s.exports.remove(self.export_sel - 1);
                    self.export_sel -= 1;
                }
                if ui.button("Export…").clicked() {
                    do_export = true;
                }
            });
            if self.export_sel == 0 {
                ui.label("Saves the current view (filtered, from the zoomed folder) with its tags, to open again later.");
                return;
            }
            let cfg = &mut self.s.exports[self.export_sel - 1];
            if self.export_design {
                ui.horizontal(|ui| {
                    ui.label("Name");
                    ui.text_edit_singleline(&mut cfg.name);
                });
                let tip = "Values: <%pathfile%> <%path%> <%file%> <%filename%> <%fileext%> <%size%> <%sizebytes%> <%disksize%> <%disksizebytes%> <%filemodifydate%> <%filemodifytime%> <%filemodifyage%> (also create, access) <%isfile%> <%isfolder%> <%nestinglevel%> <%count%> <%filecount%> ...\nCommands: {&br} {&tab} {leftpad{text}{pad}{len}} {rightpad{...}} {nest{text}} {if{a}==|!=|<|<=|>|>={b}?{yes}:{no}} {script} at the start ignores typed tabs and line breaks.";
                for (label, text) in [("Header", &mut cfg.header), ("Each element", &mut cfg.detail), ("Footer", &mut cfg.footer)] {
                    ui.label(label).on_hover_text(tip);
                    ui.add(egui::TextEdit::multiline(text).code_editor().desired_rows(2).desired_width(f32::INFINITY));
                }
            }
            ui.label(RichText::new("Preview").strong());
            let t = rd(&v.tree);
            let preview = export::text(&t, v.vis(), v.root, cfg, 60);
            egui::ScrollArea::both().max_height(260.0).show(ui, |ui| {
                ui.label(RichText::new(preview).monospace());
            });
        });
        if do_export {
            let t = rd(&v.tree);
            if self.export_sel == 0 {
                if let Some(p) = rfd::FileDialog::new().add_filter("HDXP snapshot", &["hdxp"]).set_file_name("scan.hdxp").save_file() {
                    if let Err(e) = export::save_snapshot(&t, v.vis(), v.root, &p) {
                        self.message = Some(format!("Cannot write the file: {e}"));
                    }
                }
            } else if let Some(p) = rfd::FileDialog::new().add_filter("Text", &["txt", "csv"]).set_file_name("export.txt").save_file() {
                let cfg = &self.s.exports[self.export_sel - 1];
                if let Err(e) = std::fs::write(&p, export::text(&t, v.vis(), v.root, cfg, usize::MAX)) {
                    self.message = Some(format!("Cannot write the file: {e}"));
                }
            }
        }
        self.show_export = open;
    }
}

fn strip_verbatim(p: &std::path::Path) -> PathBuf {
    let s = p.to_string_lossy();
    if let Some(r) = s.strip_prefix(r"\\?\UNC\") {
        PathBuf::from(format!(r"\\{r}"))
    } else if let Some(r) = s.strip_prefix(r"\\?\") {
        PathBuf::from(r)
    } else {
        p.to_path_buf()
    }
}

fn nav_back(v: &mut View) {
    if let Some(b) = v.back.pop() {
        v.fwd.push(v.root);
        v.go(b, false);
    }
}

fn nav_fwd(v: &mut View) {
    if let Some(f) = v.fwd.pop() {
        v.back.push(v.root);
        v.go(f, false);
    }
}

fn toggle_tag(v: &mut View, id: u32, tag: u8) {
    let mut t = wr(&v.tree);
    if let Some(n) = t.nodes.get_mut(id as usize) {
        n.tag = if n.tag == tag || tag == 0 { 0 } else { tag };
    }
    drop(t);
    v.tag_gen += 1;
    if v.filter.as_ref().is_some_and(|f| f.uses_tags) {
        v.vis_dirty = true;
    }
}

impl App {
    /// Draws the splash in its own borderless window; the main window stays hidden until it is gone.
    fn splash_tick(&mut self, ctx: &egui::Context) {
        let theme = self.fxp.theme;
        let Some(sp) = self.splash.as_mut() else { return };
        if !sp.seen {
            sp.seen = true;
            sp.start = std::time::Instant::now(); // count from the first drawn frame, not from process start
        }
        let (t, manual) = (sp.start.elapsed().as_secs_f32(), sp.manual);
        if self.splash_tex.is_none() {
            self.splash_tex = decode_splash(ctx, SPLASH_ART, "splash");
            self.splash_logo = decode_splash(ctx, SPLASH_LOGO, "splash-logo");
        }
        let (tex, logo) = (self.splash_tex.clone(), self.splash_logo.clone());
        let pct = if manual { 100.0 } else { (t / SPLASH_SECS * 100.0).min(100.0) };
        let status = if pct >= 100.0 { "Ready" } else if pct < 50.0 { "Reading settings" } else { "Reading drives" };
        let mut close = !manual && t >= SPLASH_SECS;
        // Centered on the primary screen (physical pixels to points).
        let (sw, sh) = unsafe {
            use windows_sys::Win32::UI::WindowsAndMessaging::{GetSystemMetrics, SM_CXSCREEN, SM_CYSCREEN};
            (GetSystemMetrics(SM_CXSCREEN) as f32, GetSystemMetrics(SM_CYSCREEN) as f32)
        };
        let ppp = ctx.pixels_per_point().max(0.5);
        let pos = egui::pos2(((sw / ppp - SPLASH_W) / 2.0).max(0.0), ((sh / ppp - SPLASH_H) / 2.0).max(0.0));
        let vb = egui::ViewportBuilder::default()
            .with_title("HDXP")
            .with_inner_size([SPLASH_W, SPLASH_H])
            .with_position(pos)
            .with_decorations(false)
            .with_resizable(false)
            .with_always_on_top()
            .with_taskbar(false);
        ctx.show_viewport_immediate(egui::ViewportId::from_hash_of("hdxp-splash"), vb, |ui, _| {
            egui::CentralPanel::no_frame().show(ui, |ui| paint_splash(ui, &theme, tex.as_ref(), logo.as_ref(), pct, status));
            let c = ui.ctx();
            if c.input(|i| i.pointer.any_click() || i.key_pressed(egui::Key::Escape) || i.viewport().close_requested()) {
                close = true;
            }
        });
        if !close && !manual {
            // eframe shows the window after its first frame; keep it hidden until the startup splash is gone.
            ctx.send_viewport_cmd(egui::ViewportCommand::Visible(false));
        }
        if close {
            self.splash = None;
            ctx.send_viewport_cmd(egui::ViewportCommand::Visible(true));
            ctx.send_viewport_cmd(egui::ViewportCommand::Focus);
        } else {
            ctx.request_repaint();
        }
    }
}

fn paint_splash(ui: &mut egui::Ui, theme: &fxp_theme::FxpTheme, tex: Option<&egui::TextureHandle>, logo: Option<&egui::TextureHandle>, pct: f32, status: &str) {
    let full = ui.max_rect();
    let p = ui.painter();
    let (bg, line) = (theme.panel, theme.line);
    let (text, muted, stat) = (theme.text, theme.dim, theme.text);
    let accent = theme.active;
    p.rect_filled(full, 0.0, bg);
    // Picture fills the right side, cropped to fit (focus 0.55 keeps the towers).
    let art = Rect::from_min_max(full.min + vec2(SPLASH_PANEL, 0.0), full.max);
    p.rect_filled(art, 0.0, theme.app);
    if let Some(t) = tex {
        let ts = t.size_vec2();
        let k = (art.width() / ts.x).max(art.height() / ts.y);
        let (vw, vh) = (art.width() / (ts.x * k), art.height() / (ts.y * k));
        let (u0, v0) = ((1.0 - vw) * 0.55, (1.0 - vh) / 2.0);
        p.image(t.id(), art, Rect::from_min_max(egui::pos2(u0, v0), egui::pos2(u0 + vw, v0 + vh)), Color32::WHITE);
    }
    p.line_segment([art.left_top(), art.left_bottom()], egui::Stroke::new(1.0, line));
    let x = full.min.x + 32.0;
    let sans = |s: f32| egui::FontId::proportional(s);
    let mono = |s: f32| egui::FontId::monospace(s);
    let left = egui::Align2::LEFT_TOP;
    // Semibold look: the same text twice, half a pixel apart (egui has one weight).
    let bold = |pos: egui::Pos2, s: &str, f: egui::FontId, c: Color32| {
        p.text(pos, left, s, f.clone(), c);
        p.text(pos + vec2(0.6, 0.0), left, s, f, c);
    };
    // Logo tile: rounded, hairline edge.
    let tile = Rect::from_min_size(egui::pos2(x, full.min.y + 32.0), vec2(64.0, 64.0));
    if let Some(l) = logo {
        egui::Image::new((l.id(), tile.size())).corner_radius(3.0).paint_at(ui, tile);
    }
    p.rect_stroke(tile.shrink(0.5), 3.0, egui::Stroke::new(1.0, line), egui::StrokeKind::Inside);
    let title_y = tile.max.y + 28.0;
    bold(egui::pos2(x, title_y), "HDXP", sans(32.0), text);
    // Tagline: small spaced capitals.
    let mut tx = x;
    for ch in "DISK SPACE MAP".chars() {
        let r = p.text(egui::pos2(tx, title_y + 50.0), left, ch, mono(10.5), muted);
        tx += r.width() + 1.3;
    }
    // Bottom block, stacked upward: credit, legal line, version, loading line.
    let load_y = full.max.y - 35.0 - 16.0;
    p.text(egui::pos2(x, load_y), left, status, sans(13.0), stat);
    p.text(egui::pos2(full.min.x + SPLASH_PANEL - 32.0, load_y), egui::Align2::RIGHT_TOP, format!("{}%", pct as u32), mono(11.0), muted);
    let ver_y = load_y - 24.0 - 14.0;
    p.text(egui::pos2(x, ver_y), left, concat!("Version ", env!("CARGO_PKG_VERSION")), mono(11.0), muted);
    let legal_y = ver_y - 12.0 - 32.0;
    p.text(egui::pos2(x, legal_y), left, "PolyForm Noncommercial 1.0.0\nSee LICENSE & THIRD-PARTY-LICENSES.txt", sans(10.0), muted);
    bold(egui::pos2(x, legal_y - 12.0 - 20.0), "Created by Kinestrand LLC.", sans(12.0), text);
    p.rect_stroke(full.shrink(0.5), 0.0, egui::Stroke::new(1.0, line), egui::StrokeKind::Inside);
    // Progress strip, edge to edge.
    let bar = Rect::from_min_max(egui::pos2(full.min.x, full.max.y - 3.0), full.max);
    p.rect_filled(bar, 0.0, theme.app);
    p.rect_filled(Rect::from_min_size(bar.min, vec2(bar.width() * pct / 100.0, 3.0)), 0.0, accent);
}

impl eframe::App for App {
    fn ui(&mut self, ui: &mut egui::Ui, _frame: &mut eframe::Frame) {
        scan::set_include_streams(self.s.include_streams);
        let ctx = ui.ctx().clone();
        self.sync_fxp_appearance(&ctx);
        self.splash_tick(&ctx);
        self.update_view(&ctx);
        if let Some(j) = self.vt_job.as_ref().filter(|j| j.finished.load(Ordering::Relaxed)).cloned() {
            self.vt_job = None;
            let note = j.note.lock().unwrap_or_else(|e| e.into_inner()).clone();
            let (d, n, f) = (j.done.load(Ordering::Relaxed), j.total.load(Ordering::Relaxed), j.flagged.load(Ordering::Relaxed));
            let tail = if note.is_empty() { String::new() } else { format!("\n{note}") };
            self.message = Some(format!("VirusTotal checked {d} of {n} files; {f} flagged (outlined on the map, details in the scan log).{tail}"));
        }
        // Drag and drop: folders start a scan, a .hdxp file opens.
        let dropped: Vec<PathBuf> = ctx.input(|i| i.raw.dropped_files.iter().map(|f| f.path().to_path_buf()).collect());
        if let Some(snap) = dropped.iter().find(|p| p.extension().is_some_and(|e| e.eq_ignore_ascii_case("hdxp"))) {
            self.open_snapshot(&snap.clone());
        } else {
            let dirs: Vec<PathBuf> = dropped.into_iter().filter(|p| p.is_dir()).collect();
            if !dirs.is_empty() {
                self.start_scan(dirs, &ctx);
            }
        }
        egui::Panel::top("toolbar").show(ui, |ui| {
            ui.add_space(4.0);
            self.toolbar(ui);
            if let Some(v) = &self.view {
                let t = rd(&v.tree);
                let path = if v.root == 0 { t.display_name(0) } else { t.path_of(v.root).display().to_string() };
                let snap = t.snapshot.clone().map(|s| format!("{s}  ·  ")).unwrap_or_default();
                ui.label(RichText::new(format!("{snap}{path}")).strong().color(self.fxp.theme.text));
            }
            ui.add_space(2.0);
        });
        egui::Panel::bottom("status").show(ui, |ui| {
            ui.add_space(2.0);
            self.status_bar(ui);
        });
        egui::CentralPanel::no_frame().show(ui, |ui| {
            if self.view.is_some() {
                self.map_panel(ui);
            } else {
                let full = ui.max_rect();
                ui.painter().rect_filled(full, 0.0, self.fxp.theme.app);
                self.home_page(ui);
            }
        });
        self.windows(&ctx);
        // --screenshot: draw about 120 frames, save the window picture, exit.
        if let Some(path) = self.shot.clone() {
            self.frame += 1;
            ctx.request_repaint();
            if self.frame == 120 {
                let done = self.shot_done.clone();
                ctx.request_screenshot(move |img| {
                    let _ = save_png(&img, &path);
                    done.store(true, Ordering::SeqCst);
                });
            }
            if self.shot_done.load(Ordering::SeqCst) || self.frame > 600 {
                ctx.send_viewport_cmd(egui::ViewportCommand::Close);
            }
        }
    }
}

fn main() -> eframe::Result {
    // A crash leaves a readable note instead of vanishing silently.
    std::panic::set_hook(Box::new(|info| {
        let p = std::env::temp_dir().join("hdxp-crash.txt");
        let bt = std::backtrace::Backtrace::force_capture();
        let _ = std::fs::write(&p, format!("HDXP stopped unexpectedly:\n{info}\n\n{bt}"));
    }));
    let mut viewport = egui::ViewportBuilder::default()
        .with_title("HDXP")
        .with_inner_size([1280.0, 800.0])
        .with_min_inner_size([640.0, 400.0])
        .with_visible(!splash_at_launch(&Settings::load()))
        .with_drag_and_drop(true);
    if let Some(icon) = app_icon() {
        viewport = viewport.with_icon(icon);
    }
    let opts = eframe::NativeOptions { viewport, ..Default::default() };
    let res = eframe::run_native("HDXP", opts, Box::new(|cc| Ok(Box::new(App::new(cc)))));
    if let Err(ref e) = res {
        let msg = format!("HDXP could not start its graphics window (OpenGL 2.0 or newer is required).\n\nDetails: {e}");
        let p = std::env::temp_dir().join("hdxp-crash.txt");
        let _ = std::fs::write(&p, &msg);
        show_error_box("HDXP", &msg);
    }
    res
}

fn show_error_box(title: &str, text: &str) {
    use windows_sys::Win32::UI::WindowsAndMessaging::{MB_ICONERROR, MB_OK, MessageBoxW};
    let t: Vec<u16> = title.encode_utf16().chain(std::iter::once(0)).collect();
    let m: Vec<u16> = text.encode_utf16().chain(std::iter::once(0)).collect();
    unsafe { MessageBoxW(std::ptr::null_mut(), m.as_ptr(), t.as_ptr(), MB_OK | MB_ICONERROR) };
}

#[cfg(test)]
mod tests {
    #[test]
    fn embedded_app_icon_is_256px_rgba() {
        let icon = super::app_icon().expect("app_icon should decode");
        assert_eq!(icon.width, 256);
        assert_eq!(icon.height, 256);
        assert_eq!(icon.rgba.len(), 256 * 256 * 4);
    }
}
