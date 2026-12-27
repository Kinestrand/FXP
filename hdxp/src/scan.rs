// The in-memory tree and the parallel scanner.
use std::fs;
use std::os::windows::ffi::OsStrExt;
use std::os::windows::fs::MetadataExt;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, OnceLock, RwLock, RwLockReadGuard, RwLockWriteGuard};
use std::time::Instant;

pub const NONE: u32 = u32::MAX;

// Attributes whose on-disk size comes from GetCompressedFileSizeW, plus the two
// cloud placeholder flags (OneDrive).
const SPECIAL_SIZE_MASK: u32 = 6656; // COMPRESSED | SPARSE | OFFLINE
const COMPRESSED_LIKE: u32 = SPECIAL_SIZE_MASK | 0x40000 | 0x400000;

#[derive(Clone, Default)]
pub struct Node {
    pub name: Box<str>,
    pub parent: u32,
    pub children: Vec<u32>,
    pub size: u64,
    pub disk: u64,
    pub files: u32,
    pub dirs: u32,
    pub ctime: u64,
    pub mtime: u64,
    pub atime: u64,
    pub attrs: u32,
    pub is_dir: bool,
    pub scanned: bool,
    pub dead: bool,
    pub tag: u8,
    /// VirusTotal verdict (vt.rs: 0 not checked, 1 clean, 2 unknown, 3 suspicious, 4 malicious).
    pub vt: u8,
    pub changed: f32,
}

#[derive(Clone, Copy, Default)]
pub struct Drive {
    pub total: u64,
    pub free: u64,
}

pub struct Tree {
    pub nodes: Vec<Node>,
    pub drive: Option<Drive>,
    pub cluster: u64,
    pub ver: u64,
    pub snapshot: Option<String>,
}

pub type Shared = Arc<RwLock<Tree>>;
pub type Log = Arc<Mutex<Vec<String>>>;

pub fn rd(t: &Shared) -> RwLockReadGuard<'_, Tree> {
    t.read().unwrap_or_else(|e| e.into_inner())
}
pub fn wr(t: &Shared) -> RwLockWriteGuard<'_, Tree> {
    t.write().unwrap_or_else(|e| e.into_inner())
}

static START: OnceLock<Instant> = OnceLock::new();
pub fn now_secs() -> f32 {
    START.get_or_init(Instant::now).elapsed().as_secs_f32()
}

impl Tree {
    /// Node 0 is a hidden container; each scanned path is one of its children.
    pub fn new(roots: &[PathBuf]) -> Self {
        let mut t = Tree {
            nodes: vec![Node { is_dir: true, parent: NONE, scanned: true, ..Default::default() }],
            drive: None,
            cluster: 4096,
            ver: 0,
            snapshot: None,
        };
        let kids = roots
            .iter()
            .map(|p| Node { name: p.to_string_lossy().into(), is_dir: true, ..Default::default() })
            .collect();
        t.attach(0, kids);
        if let Some(first) = roots.first() {
            if let Some(v) = volume_root(first) {
                t.cluster = cluster_size(&v);
                if roots.len() == 1 && same_path(&v, first) {
                    t.drive = drive_space(&v);
                }
            }
        }
        t
    }

    pub fn home(&self) -> u32 {
        if self.nodes[0].children.len() == 1 { self.nodes[0].children[0] } else { 0 }
    }

    pub fn path_of(&self, id: u32) -> PathBuf {
        let mut chain = Vec::new();
        let mut i = id;
        while i != 0 && i != NONE {
            chain.push(i);
            i = self.nodes[i as usize].parent;
        }
        let mut p = PathBuf::new();
        for &c in chain.iter().rev() {
            p.push(&*self.nodes[c as usize].name);
        }
        p
    }

    pub fn display_name(&self, id: u32) -> String {
        if id == 0 {
            return self.snapshot.clone().unwrap_or_else(|| "Multiple paths".into());
        }
        self.nodes[id as usize].name.to_string()
    }

    /// Adds children and adds their totals to every ancestor. Returns the first new id.
    pub fn attach(&mut self, parent: u32, kids: Vec<Node>) -> u32 {
        let first = self.nodes.len() as u32;
        let (mut s, mut d, mut f, mut n) = (0u64, 0u64, 0u64, 0u64);
        for mut k in kids {
            k.parent = parent;
            s += k.size;
            d += k.disk;
            if k.is_dir { n += 1 + k.dirs as u64; f += k.files as u64 } else { f += 1 }
            let id = self.nodes.len() as u32;
            self.nodes.push(k);
            self.nodes[parent as usize].children.push(id);
        }
        self.add_up(parent, s as i64, d as i64, f as i64, n as i64);
        first
    }

    fn add_up(&mut self, mut i: u32, s: i64, d: i64, f: i64, n: i64) {
        while i != NONE {
            let nd = &mut self.nodes[i as usize];
            nd.size = nd.size.wrapping_add(s as u64);
            nd.disk = nd.disk.wrapping_add(d as u64);
            nd.files = (nd.files as i64 + f).max(0) as u32;
            nd.dirs = (nd.dirs as i64 + n).max(0) as u32;
            i = nd.parent;
        }
        self.ver += 1;
    }

    pub fn remove(&mut self, id: u32) {
        let nd = &self.nodes[id as usize];
        if nd.dead {
            return;
        }
        let (s, d) = (nd.size as i64, nd.disk as i64);
        let (f, n) = if nd.is_dir { (nd.files as i64, nd.dirs as i64 + 1) } else { (1, 0) };
        let p = nd.parent;
        self.nodes[id as usize].dead = true;
        self.nodes[p as usize].children.retain(|&c| c != id);
        self.add_up(p, -s, -d, -f, -n);
    }

    pub fn clear_children(&mut self, id: u32) {
        for c in self.nodes[id as usize].children.clone() {
            self.remove(c);
        }
        self.nodes[id as usize].scanned = false;
    }

    pub fn find(&self, path: &Path) -> Option<u32> {
        let ps = path.to_string_lossy().to_lowercase();
        for &r in &self.nodes[0].children {
            let rs = self.nodes[r as usize].name.to_lowercase();
            let rest = if ps == rs.trim_end_matches('\\') || ps == rs {
                ""
            } else if let Some(x) = ps.strip_prefix(&rs) {
                x
            } else {
                continue;
            };
            let mut cur = r;
            let mut ok = true;
            for comp in rest.split('\\').filter(|c| !c.is_empty()) {
                let nd = &self.nodes[cur as usize];
                match nd.children.iter().find(|&&c| self.nodes[c as usize].name.to_lowercase() == comp) {
                    Some(&c) => cur = c,
                    None => {
                        ok = false;
                        break;
                    }
                }
            }
            if ok {
                return Some(cur);
            }
        }
        None
    }

    pub fn is_ancestor(&self, a: u32, mut b: u32) -> bool {
        while b != NONE {
            if a == b {
                return true;
            }
            b = self.nodes[b as usize].parent;
        }
        false
    }
}

pub fn same_path(a: &Path, b: &Path) -> bool {
    a.to_string_lossy().trim_end_matches('\\').eq_ignore_ascii_case(b.to_string_lossy().trim_end_matches('\\'))
}

fn wide(p: &Path) -> Vec<u16> {
    let s = p.as_os_str();
    let mut v: Vec<u16> = if s.len() > 240 && !s.to_string_lossy().starts_with(r"\\?\") {
        let st = s.to_string_lossy();
        let pre = if let Some(unc) = st.strip_prefix(r"\\") { format!(r"\\?\UNC\{unc}") } else { format!(r"\\?\{st}") };
        std::ffi::OsStr::new(&pre).encode_wide().collect()
    } else {
        s.encode_wide().collect()
    };
    v.push(0);
    v
}

pub fn volume_root(p: &Path) -> Option<PathBuf> {
    use windows_sys::Win32::Storage::FileSystem::GetVolumePathNameW;
    let w = wide(p);
    let mut buf = [0u16; 1024];
    let ok = unsafe { GetVolumePathNameW(w.as_ptr(), buf.as_mut_ptr(), buf.len() as u32) };
    if ok == 0 {
        return None;
    }
    let n = buf.iter().position(|&c| c == 0).unwrap_or(0);
    Some(PathBuf::from(String::from_utf16_lossy(&buf[..n])))
}

pub fn cluster_size(root: &Path) -> u64 {
    use windows_sys::Win32::Storage::FileSystem::GetDiskFreeSpaceW;
    let w = wide(root);
    let (mut spc, mut bps, mut fc, mut tc) = (0u32, 0u32, 0u32, 0u32);
    let ok = unsafe { GetDiskFreeSpaceW(w.as_ptr(), &mut spc, &mut bps, &mut fc, &mut tc) };
    if ok == 0 || spc == 0 || bps == 0 { 4096 } else { spc as u64 * bps as u64 }
}

pub fn drive_space(root: &Path) -> Option<Drive> {
    use windows_sys::Win32::Storage::FileSystem::GetDiskFreeSpaceExW;
    let w = wide(root);
    let (mut avail, mut total, mut free) = (0u64, 0u64, 0u64);
    let ok = unsafe { GetDiskFreeSpaceExW(w.as_ptr(), &mut avail, &mut total, &mut free) };
    (ok != 0).then_some(Drive { total, free })
}

pub struct DriveEntry {
    pub root: String,
    pub label: String,
    pub space: Option<Drive>,
}

pub fn list_drives() -> Vec<DriveEntry> {
    use windows_sys::Win32::Storage::FileSystem::{GetLogicalDrives, GetVolumeInformationW};
    let mask = unsafe { GetLogicalDrives() };
    let mut out = Vec::new();
    for i in 0..26u32 {
        if mask & (1 << i) == 0 {
            continue;
        }
        let root = format!("{}:\\", (b'A' + i as u8) as char);
        let w = wide(Path::new(&root));
        let mut name = [0u16; 256];
        let ok = unsafe {
            GetVolumeInformationW(
                w.as_ptr(),
                name.as_mut_ptr(),
                name.len() as u32,
                std::ptr::null_mut(),
                std::ptr::null_mut(),
                std::ptr::null_mut(),
                std::ptr::null_mut(),
                0,
            )
        };
        let n = name.iter().position(|&c| c == 0).unwrap_or(0);
        let label = if ok != 0 { String::from_utf16_lossy(&name[..n]) } else { String::new() };
        out.push(DriveEntry { space: drive_space(Path::new(&root)), root, label });
    }
    out
}

static INCLUDE_STREAMS: AtomicBool = AtomicBool::new(false);

/// Mirrors the `include_streams` setting; the caller of `start`/`refresh` sets it before scanning.
pub fn set_include_streams(on: bool) {
    INCLUDE_STREAMS.store(on, Ordering::Relaxed);
}

/// Bytes held by the named (non-default) NTFS data streams of a file, each rounded up to a cluster.
pub fn stream_bytes(path: &Path, cluster: u64) -> u64 {
    use windows_sys::Win32::Foundation::INVALID_HANDLE_VALUE;
    use windows_sys::Win32::Storage::FileSystem::{
        FindClose, FindFirstStreamW, FindNextStreamW, FindStreamInfoStandard, WIN32_FIND_STREAM_DATA,
    };
    let w = wide(path);
    let mut d: WIN32_FIND_STREAM_DATA = unsafe { std::mem::zeroed() };
    let h = unsafe { FindFirstStreamW(w.as_ptr(), FindStreamInfoStandard, &mut d as *mut _ as *mut _, 0) };
    if h == INVALID_HANDLE_VALUE {
        return 0;
    }
    let mut total = 0u64;
    loop {
        let n = d.cStreamName.iter().position(|&c| c == 0).unwrap_or(d.cStreamName.len());
        // "::$DATA" is the file's own contents, already counted.
        if String::from_utf16_lossy(&d.cStreamName[..n]) != "::$DATA" {
            total += (d.StreamSize.max(0) as u64).div_ceil(cluster) * cluster;
        }
        if unsafe { FindNextStreamW(h, &mut d as *mut _ as *mut _) } == 0 {
            break;
        }
    }
    unsafe { FindClose(h) };
    total
}

fn disk_size(path: &Path, attrs: u32, size: u64, cluster: u64) -> u64 {
    if attrs & COMPRESSED_LIKE != 0 {
        use windows_sys::Win32::Storage::FileSystem::GetCompressedFileSizeW;
        let w = wide(path);
        let mut hi = 0u32;
        let lo = unsafe { GetCompressedFileSizeW(w.as_ptr(), &mut hi) };
        if lo != u32::MAX || std::io::Error::last_os_error().raw_os_error() == Some(0) {
            return ((hi as u64) << 32) | lo as u64;
        }
    }
    size.div_ceil(cluster) * cluster
}

fn hint(e: &std::io::Error) -> &'static str {
    match e.raw_os_error() {
        Some(5) => " (access denied: run HDXP as administrator to include it)",
        Some(32) => " (in use by another program)",
        _ => "",
    }
}

pub fn log_push(log: &Log, msg: String) {
    let mut l = log.lock().unwrap_or_else(|e| e.into_inner());
    if l.len() < 100_000 {
        l.push(msg);
    }
}

/// Reads one folder's entries without descending. Returns (node, subfolder?) pairs.
fn read_entries(path: &Path, cluster: u64, log: &Log) -> Option<Vec<(Node, bool)>> {
    let rd = match fs::read_dir(path) {
        Ok(r) => r,
        Err(e) => {
            log_push(log, format!("Unable to examine {}: {}{}", path.display(), e, hint(&e)));
            return None;
        }
    };
    let mut out = Vec::new();
    for ent in rd.flatten() {
        let Ok(md) = ent.metadata() else { continue };
        let name: Box<str> = ent.file_name().to_string_lossy().into();
        let attrs = md.file_attributes();
        let is_dir = attrs & 0x10 != 0;
        // Junctions and folder links are shown but never followed (no double counting, no loops).
        let link = md.file_type().is_symlink();
        let mut n = Node {
            name,
            ctime: md.creation_time(),
            mtime: md.last_write_time(),
            atime: md.last_access_time(),
            attrs,
            is_dir,
            scanned: link,
            ..Default::default()
        };
        if !is_dir {
            n.size = md.file_size();
            n.disk = disk_size(&ent.path(), attrs, n.size, cluster);
            if !link && INCLUDE_STREAMS.load(Ordering::Relaxed) {
                n.disk += stream_bytes(&ent.path(), cluster);
            }
        }
        out.push((n, is_dir && !link));
    }
    Some(out)
}

fn pool() -> &'static rayon::ThreadPool {
    static P: OnceLock<rayon::ThreadPool> = OnceLock::new();
    P.get_or_init(|| {
        let n = std::thread::available_parallelism().map(|n| n.get()).unwrap_or(4);
        rayon::ThreadPoolBuilder::new().num_threads((n * 2).clamp(4, 32)).build().expect("thread pool")
    })
}

struct Job {
    tree: Shared,
    cancel: Arc<AtomicBool>,
    log: Log,
    cluster: u64,
}

fn visit<'s>(s: &rayon::Scope<'s>, job: Arc<Job>, id: u32, path: PathBuf) {
    if job.cancel.load(Ordering::Relaxed) {
        return;
    }
    let entries = read_entries(&path, job.cluster, &job.log);
    let mut subdirs = Vec::new();
    {
        let mut t = wr(&job.tree);
        if t.nodes[id as usize].dead {
            return;
        }
        if let Some(entries) = entries {
            let mut kids = Vec::with_capacity(entries.len());
            let mut idx = Vec::new();
            for (i, (n, sub)) in entries.into_iter().enumerate() {
                if sub {
                    idx.push((i as u32, n.name.clone()));
                }
                kids.push(n);
            }
            let first = t.attach(id, kids);
            subdirs = idx.into_iter().map(|(i, name)| (first + i, name)).collect();
        }
        t.nodes[id as usize].scanned = true;
    }
    for (sid, name) in subdirs {
        let job = job.clone();
        let p = path.join(&*name);
        s.spawn(move |s| visit(s, job, sid, p));
    }
}

pub struct Scan {
    pub cancel: Arc<AtomicBool>,
    pub running: Arc<AtomicBool>,
    pub started: Instant,
    pub took: Arc<Mutex<Option<f32>>>,
}

impl Scan {
    pub fn is_running(&self) -> bool {
        self.running.load(Ordering::Relaxed)
    }
    pub fn stop(&self) {
        self.cancel.store(true, Ordering::Relaxed);
    }
}

/// Scans the given folders (already in the tree) in the background.
pub fn start(tree: Shared, targets: Vec<u32>, log: Log, ctx: eframe::egui::Context) -> Scan {
    let cancel = Arc::new(AtomicBool::new(false));
    let running = Arc::new(AtomicBool::new(true));
    let took = Arc::new(Mutex::new(None));
    let started = Instant::now();
    let (c, r, tk) = (cancel.clone(), running.clone(), took.clone());
    std::thread::spawn(move || {
        let (cluster, jobs) = {
            let t = rd(&tree);
            (t.cluster, targets.iter().map(|&id| (id, t.path_of(id))).collect::<Vec<_>>())
        };
        let job = Arc::new(Job { tree, cancel: c, log, cluster });
        pool().scope(|s| {
            for (id, p) in jobs {
                let job = job.clone();
                s.spawn(move |s| visit(s, job, id, p));
            }
        });
        *tk.lock().unwrap_or_else(|e| e.into_inner()) = Some(started.elapsed().as_secs_f32());
        r.store(false, Ordering::Relaxed);
        ctx.request_repaint();
    });
    Scan { cancel, running, started, took }
}

/// Re-reads one folder after a file system change and merges the difference.
pub fn refresh(tree: &Shared, id: u32, log: &Log, ctx: &eframe::egui::Context) {
    let (path, cluster) = {
        let t = rd(tree);
        if t.nodes[id as usize].dead || !t.nodes[id as usize].scanned {
            return;
        }
        (t.path_of(id), t.cluster)
    };
    let entries = read_entries(&path, cluster, log).unwrap_or_default();
    let now = now_secs();
    let mut new_dirs = Vec::new();
    {
        let mut t = wr(tree);
        if t.nodes[id as usize].dead {
            return;
        }
        let mut fresh: std::collections::HashMap<String, (Node, bool)> =
            entries.into_iter().map(|(n, s)| (n.name.to_lowercase(), (n, s))).collect();
        for c in t.nodes[id as usize].children.clone() {
            let key = t.nodes[c as usize].name.to_lowercase();
            match fresh.remove(&key) {
                None => t.remove(c),
                Some((n, _)) => {
                    let old = &t.nodes[c as usize];
                    if old.is_dir != n.is_dir {
                        let follow = n.is_dir && !n.scanned; // scanned=true marks reparse points/links
                        t.remove(c);
                        fresh.insert(key, (n, follow));
                    } else if !n.is_dir && (old.size != n.size || old.mtime != n.mtime) {
                        let (ds, dd) = (n.size as i64 - old.size as i64, n.disk as i64 - old.disk as i64);
                        let o = &mut t.nodes[c as usize];
                        o.size = n.size;
                        o.disk = n.disk;
                        o.mtime = n.mtime;
                        o.atime = n.atime;
                        o.attrs = n.attrs;
                        o.changed = now;
                        t.add_up(id, ds, dd, 0, 0);
                    }
                }
            }
        }
        if !fresh.is_empty() {
            let mut list: Vec<(Node, bool)> = fresh.into_values().collect();
            for (n, _) in &mut list {
                n.changed = now;
            }
            let subs: Vec<bool> = list.iter().map(|x| x.1).collect();
            let first = t.attach(id, list.into_iter().map(|x| x.0).collect());
            new_dirs = subs.iter().enumerate().filter(|x| *x.1).map(|(i, _)| first + i as u32).collect();
        }
    }
    if !new_dirs.is_empty() {
        let _ = start(tree.clone(), new_dirs, log.clone(), ctx.clone());
    }
    ctx.request_repaint();
}

pub fn filetime_now() -> u64 {
    let unix = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0);
    (unix + 11_644_473_600) * 10_000_000
}

#[cfg(test)]
mod stream_tests {
    use super::*;
    #[test]
    fn counts_named_stream() {
        let dir = std::env::temp_dir().join(format!("hdxp-ads-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        let f = dir.join("a.txt");
        fs::write(&f, b"x").unwrap();
        if fs::write(dir.join("a.txt:extra"), vec![1u8; 5000]).is_err() {
            fs::remove_dir_all(&dir).ok();
            return; // volume without streams
        }
        assert_eq!(stream_bytes(&f, 4096), 8192);
        assert_eq!(stream_bytes(&dir.join("nostream.txt"), 4096), 0);
        set_include_streams(true);
        let log: Log = Default::default();
        let e = read_entries(&dir, 4096, &log).unwrap();
        set_include_streams(false);
        let off = read_entries(&dir, 4096, &log).unwrap();
        fs::remove_dir_all(&dir).ok();
        assert_eq!(e[0].0.disk, 4096 + 8192);
        assert_eq!(off[0].0.disk, 4096);
    }
}
