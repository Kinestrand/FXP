use crate::model::{
    DirNode, FileEntry, FileIndex, IndexMethod, IndexProgress, IndexStats, ROOT_PARENT,
};
use std::collections::VecDeque;
use std::fs;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::thread;
use std::time::{Instant, SystemTime, UNIX_EPOCH};

#[cfg(windows)]
use std::os::windows::fs::MetadataExt;

#[cfg(windows)]
const FILE_ATTRIBUTE_REPARSE_POINT: u32 = 0x0400;

/// Default noisy/system directories excluded unless `use_default_excludes` is false.
pub const DEFAULT_EXCLUDES: &[&str] = &[
    "WinSxS",
    "$Recycle.Bin",
    "System Volume Information",
    "node_modules",
    ".git",
    r"Windows\SoftwareDistribution",
    r"Windows\Temp",
    r"AppData\Local\Temp",
];

/// Compiled directory exclusion rules (single-segment names and relative path suffixes).
#[derive(Debug, Clone, Default)]
pub struct ExcludeRules {
    /// Lowercase single-segment directory names (e.g. "node_modules", ".git").
    pub names: Vec<String>,
    /// Lowercase backslash-separated path suffixes (e.g. "windows\temp").
    pub suffixes: Vec<String>,
}

impl ExcludeRules {
    pub fn from_options(use_defaults: bool, extra: &[String]) -> Self {
        let mut rules = Self::default();
        if use_defaults {
            for &pat in DEFAULT_EXCLUDES {
                rules.add_pattern(pat);
            }
        }
        for pat in extra {
            rules.add_pattern(pat);
        }
        rules
    }

    pub fn add_pattern(&mut self, pattern: &str) {
        let norm = pattern
            .trim()
            .replace('/', "\\")
            .trim_matches('\\')
            .to_lowercase();
        if norm.is_empty() {
            return;
        }
        if norm.contains('\\') {
            if !self.suffixes.contains(&norm) {
                self.suffixes.push(norm);
            }
        } else if !self.names.contains(&norm) {
            self.names.push(norm);
        }
    }

    pub fn is_empty(&self) -> bool {
        self.names.is_empty() && self.suffixes.is_empty()
    }

    /// Check if a directory with lowercase `name_lower` and full `path_str` should be skipped.
    pub fn is_excluded(&self, name_lower: &str, path_str: &str) -> bool {
        if self.names.iter().any(|n| n == name_lower) {
            return true;
        }
        if self.suffixes.is_empty() {
            return false;
        }
        let path_lower = path_str
            .replace('/', "\\")
            .trim_end_matches('\\')
            .to_lowercase();
        for suf in &self.suffixes {
            if path_lower.ends_with(suf.as_str()) {
                let prefix_len = path_lower.len() - suf.len();
                if prefix_len == 0 || path_lower.as_bytes()[prefix_len - 1] == b'\\' {
                    return true;
                }
            }
        }
        false
    }
}

/// Options controlling how an index is built.
#[derive(Debug, Clone)]
pub struct IndexOptions {
    /// Root directories to index. If empty, all ready fixed drives are discovered.
    pub roots: Vec<PathBuf>,
    /// Number of worker threads (0 = auto based on available parallelism).
    pub threads: usize,
    /// Whether to include directories themselves as searchable entries.
    pub include_dirs: bool,
    /// Skip symlinks and Windows reparse points (junctions, mount points) to avoid loops.
    pub skip_reparse_points: bool,
    /// Emit a progress callback roughly every N indexed entries (0 = no periodic callback).
    pub progress_interval: usize,
    /// Apply `DEFAULT_EXCLUDES` to skip noisy system/dependency directories.
    pub use_default_excludes: bool,
    /// Additional user-configured directory exclusion patterns.
    pub excludes: Vec<String>,
    /// Attempt fast NTFS MFT enumeration (`FSCTL_ENUM_USN_DATA`) on local NTFS roots before falling back to walk.
    pub prefer_mft: bool,
}

impl Default for IndexOptions {
    fn default() -> Self {
        Self {
            roots: Vec::new(),
            threads: 0,
            include_dirs: true,
            skip_reparse_points: true,
            progress_interval: 25_000,
            use_default_excludes: true,
            excludes: Vec::new(),
            prefer_mft: true,
        }
    }
}

/// Discover all ready fixed drives on Windows (e.g., `C:\\`, `D:\\`, `P:\\`, `V:\\`).
#[cfg(windows)]
pub fn discover_fixed_drives() -> Vec<PathBuf> {
    const DRIVE_FIXED: u32 = 3;
    extern "system" {
        fn GetLogicalDrives() -> u32;
        fn GetDriveTypeW(lpRootPathName: *const u16) -> u32;
    }

    let mask = unsafe { GetLogicalDrives() };
    let mut drives = Vec::new();
    for i in 0..26u32 {
        if (mask & (1 << i)) == 0 {
            continue;
        }
        let letter = (b'A' + i as u8) as char;
        let root_str = format!("{}:\\", letter);
        let wide: Vec<u16> = root_str.encode_utf16().chain(std::iter::once(0)).collect();
        let dtype = unsafe { GetDriveTypeW(wide.as_ptr()) };
        if dtype == DRIVE_FIXED {
            let p = PathBuf::from(&root_str);
            if p.exists() {
                drives.push(p);
            }
        }
    }
    drives
}

#[cfg(not(windows))]
pub fn discover_fixed_drives() -> Vec<PathBuf> {
    vec![PathBuf::from("/")]
}

/// Normalize a root path (e.g. "C:" -> "C:\\" on Windows).
pub fn normalize_root(p: &Path) -> PathBuf {
    let s = p.to_string_lossy();
    if s.len() == 2 && s.as_bytes()[1] == b':' && s.as_bytes()[0].is_ascii_alphabetic() {
        return PathBuf::from(format!("{}\\", s));
    }
    p.to_path_buf()
}

pub(crate) fn system_time_to_unix(t: std::io::Result<SystemTime>) -> i64 {
    match t {
        Ok(st) => match st.duration_since(UNIX_EPOCH) {
            Ok(d) => d.as_secs() as i64,
            Err(_) => 0,
        },
        Err(_) => 0,
    }
}

fn is_reparse_or_symlink(ft: &fs::FileType, meta: &fs::Metadata) -> bool {
    if ft.is_symlink() {
        return true;
    }
    #[cfg(windows)]
    {
        if (meta.file_attributes() & FILE_ATTRIBUTE_REPARSE_POINT) != 0 {
            return true;
        }
    }
    let _ = meta;
    false
}

struct WorkQueue {
    dirs: VecDeque<(u32, PathBuf)>,
    dir_nodes: Vec<DirNode>,
    active: usize,
    done: bool,
}

/// Merge `src` into `dst`, remapping interned directory IDs cleanly.
pub(crate) fn merge_index(dst: &mut FileIndex, mut src: FileIndex) {
    let dir_offset = dst.dirs.len() as u32;
    dst.dirs.reserve(src.dirs.len());
    for mut node in src.dirs.drain(..) {
        if node.parent != ROOT_PARENT {
            node.parent += dir_offset;
        }
        dst.dirs.push(node);
    }
    dst.entries.reserve(src.entries.len());
    for mut entry in src.entries.drain(..) {
        if entry.parent != ROOT_PARENT {
            entry.parent += dir_offset;
        }
        dst.entries.push(entry);
    }
    dst.stats.files += src.stats.files;
    dst.stats.dirs += src.stats.dirs;
    dst.stats.errors += src.stats.errors;
    dst.stats.skipped_reparse += src.stats.skipped_reparse;
    dst.stats.excluded_dirs += src.stats.excluded_dirs;
    dst.stats.cancelled |= src.stats.cancelled;
}

/// Build a compact, parent-interned `FileIndex` across `options.roots` (or all fixed drives if empty).
///
/// When `options.prefer_mft` is true, attempts direct NTFS MFT enumeration (`FSCTL_ENUM_USN_DATA`)
/// for local NTFS drive roots and falls back gracefully to the multithreaded directory walker
/// when access is denied (non-admin) or the root is not a bare NTFS volume.
pub fn build_index<F>(
    options: &IndexOptions,
    progress_cb: Option<F>,
    cancel: Option<Arc<AtomicBool>>,
) -> FileIndex
where
    F: Fn(IndexProgress) + Send + Sync + 'static,
{
    let start = Instant::now();
    let cancel = cancel.unwrap_or_else(|| Arc::new(AtomicBool::new(false)));
    let rules = Arc::new(ExcludeRules::from_options(
        options.use_default_excludes,
        &options.excludes,
    ));

    let roots: Vec<PathBuf> = if options.roots.is_empty() {
        discover_fixed_drives()
    } else {
        options.roots.iter().map(|p| normalize_root(p)).collect()
    };

    let root_strings: Vec<String> = roots
        .iter()
        .map(|p| p.to_string_lossy().into_owned())
        .collect();

    let cb_arc: Option<Arc<F>> = progress_cb.map(Arc::new);
    let mut combined = FileIndex {
        roots: root_strings,
        ..Default::default()
    };
    let mut walk_fallback: Vec<PathBuf> = Vec::new();
    let mut used_mft = false;
    let mut used_walk = false;

    for r in &roots {
        if cancel.load(Ordering::Relaxed) {
            combined.stats.cancelled = true;
            break;
        }
        if options.prefer_mft {
            let cb_ref: Option<&(dyn Fn(IndexProgress) + Send + Sync)> =
                cb_arc.as_deref().map(|f| f as &(dyn Fn(IndexProgress) + Send + Sync));
            match crate::mft::try_index_ntfs_volume(r, options, &rules, cb_ref, &cancel) {
                Ok(mft_idx) => {
                    used_mft = true;
                    merge_index(&mut combined, mft_idx);
                    continue;
                }
                Err(crate::mft::MftError::Cancelled) => {
                    combined.stats.cancelled = true;
                    break;
                }
                Err(_) => {
                    // Graceful fallback to multithreaded directory walk.
                }
            }
        }
        walk_fallback.push(r.clone());
    }

    if !walk_fallback.is_empty() && !cancel.load(Ordering::Relaxed) {
        used_walk = true;
        let walk_cb = cb_arc.map(|f| move |p: IndexProgress| f(p));
        let walked = walk_roots(&walk_fallback, options, &rules, walk_cb, Arc::clone(&cancel));
        merge_index(&mut combined, walked);
    }

    combined.stats.duration = start.elapsed();
    combined.stats.method = match (used_mft, used_walk) {
        (true, true) => IndexMethod::Mixed,
        (true, false) => IndexMethod::Mft,
        _ => IndexMethod::Walk,
    };
    combined
}

pub(crate) fn walk_roots<F>(
    roots: &[PathBuf],
    options: &IndexOptions,
    rules: &Arc<ExcludeRules>,
    progress_cb: Option<F>,
    cancel: Arc<AtomicBool>,
) -> FileIndex
where
    F: Fn(IndexProgress) + Send + Sync + 'static,
{
    let start = Instant::now();
    let num_threads = if options.threads > 0 {
        options.threads
    } else {
        thread::available_parallelism()
            .map(|n| n.get().clamp(2, 16))
            .unwrap_or(4)
    };

    let mut initial_dirs = VecDeque::new();
    let mut initial_nodes = Vec::new();
    for r in roots {
        if r.exists() {
            let id = initial_nodes.len() as u32;
            let root_name = r.to_string_lossy().into_owned();
            initial_nodes.push(DirNode {
                parent: ROOT_PARENT,
                name: root_name.into_boxed_str(),
            });
            initial_dirs.push_back((id, r.clone()));
        }
    }

    if initial_dirs.is_empty() {
        return FileIndex {
            dirs: initial_nodes,
            entries: Vec::new(),
            roots: Vec::new(),
            stats: IndexStats {
                duration: start.elapsed(),
                ..Default::default()
            },
        };
    }

    let queue = Arc::new((
        Mutex::new(WorkQueue {
            dirs: initial_dirs,
            dir_nodes: initial_nodes,
            active: 0,
            done: false,
        }),
        Condvar::new(),
    ));

    let files_count = Arc::new(AtomicUsize::new(0));
    let dirs_count = Arc::new(AtomicUsize::new(0));
    let errors_count = Arc::new(AtomicUsize::new(0));
    let skipped_reparse = Arc::new(AtomicUsize::new(0));
    let excluded_dirs = Arc::new(AtomicUsize::new(0));
    let last_reported = Arc::new(AtomicUsize::new(0));
    let progress_cb = progress_cb.map(Arc::new);

    let include_dirs = options.include_dirs;
    let skip_reparse = options.skip_reparse_points;
    let progress_interval = options.progress_interval;

    let mut handles = Vec::with_capacity(num_threads);

    for _ in 0..num_threads {
        let queue = Arc::clone(&queue);
        let cancel = Arc::clone(&cancel);
        let rules = Arc::clone(rules);
        let files_count = Arc::clone(&files_count);
        let dirs_count = Arc::clone(&dirs_count);
        let errors_count = Arc::clone(&errors_count);
        let skipped_reparse = Arc::clone(&skipped_reparse);
        let excluded_dirs = Arc::clone(&excluded_dirs);
        let last_reported = Arc::clone(&last_reported);
        let progress_cb = progress_cb.clone();

        let handle = thread::spawn(move || {
            let mut local_entries: Vec<FileEntry> = Vec::with_capacity(4096);
            let mut new_dirs: Vec<(String, PathBuf)> = Vec::with_capacity(64);

            loop {
                if cancel.load(Ordering::Relaxed) {
                    let (lock, cvar) = &*queue;
                    let mut q = lock.lock().unwrap();
                    q.done = true;
                    cvar.notify_all();
                    break;
                }

                let (dir_id, dir_path) = {
                    let (lock, cvar) = &*queue;
                    let mut q = lock.lock().unwrap();
                    loop {
                        if q.done || cancel.load(Ordering::Relaxed) {
                            q.done = true;
                            cvar.notify_all();
                            return local_entries;
                        }
                        if let Some(d) = q.dirs.pop_front() {
                            q.active += 1;
                            break d;
                        }
                        if q.active == 0 {
                            q.done = true;
                            cvar.notify_all();
                            return local_entries;
                        }
                        q = cvar.wait(q).unwrap();
                    }
                };

                new_dirs.clear();
                let mut local_files = 0usize;
                let mut local_dirs = 0usize;
                let mut local_errors = 0usize;
                let mut local_reparse = 0usize;
                let mut local_excluded = 0usize;

                match fs::read_dir(&dir_path) {
                    Ok(read_dir) => {
                        for entry_res in read_dir {
                            if cancel.load(Ordering::Relaxed) {
                                break;
                            }
                            let entry = match entry_res {
                                Ok(e) => e,
                                Err(_) => {
                                    local_errors += 1;
                                    continue;
                                }
                            };
                            let ft = match entry.file_type() {
                                Ok(ft) => ft,
                                Err(_) => {
                                    local_errors += 1;
                                    continue;
                                }
                            };
                            let meta = match entry.metadata() {
                                Ok(m) => m,
                                Err(_) => {
                                    local_errors += 1;
                                    continue;
                                }
                            };

                            if skip_reparse && is_reparse_or_symlink(&ft, &meta) {
                                local_reparse += 1;
                                continue;
                            }

                            let file_name = entry.file_name().to_string_lossy().into_owned();
                            let is_dir = ft.is_dir();

                            if is_dir {
                                let path = entry.path();
                                if !rules.is_empty() {
                                    let name_lower = file_name.to_lowercase();
                                    let path_str = path.to_string_lossy();
                                    if rules.is_excluded(&name_lower, &path_str) {
                                        local_excluded += 1;
                                        continue;
                                    }
                                }
                                let modified = system_time_to_unix(meta.modified());
                                let created = system_time_to_unix(meta.created());
                                local_dirs += 1;
                                new_dirs.push((file_name.clone(), path));
                                if include_dirs {
                                    local_entries.push(FileEntry::new(
                                        dir_id, file_name, 0, modified, created, true, true,
                                    ));
                                }
                            } else {
                                let modified = system_time_to_unix(meta.modified());
                                let created = system_time_to_unix(meta.created());
                                let size = meta.len();
                                local_files += 1;
                                local_entries.push(FileEntry::new(
                                    dir_id, file_name, size, modified, created, false, true,
                                ));
                            }
                        }
                    }
                    Err(_) => {
                        local_errors += 1;
                    }
                }

                let total_files =
                    files_count.fetch_add(local_files, Ordering::Relaxed) + local_files;
                let total_dirs = dirs_count.fetch_add(local_dirs, Ordering::Relaxed) + local_dirs;
                let total_errors =
                    errors_count.fetch_add(local_errors, Ordering::Relaxed) + local_errors;
                if local_reparse > 0 {
                    skipped_reparse.fetch_add(local_reparse, Ordering::Relaxed);
                }
                if local_excluded > 0 {
                    excluded_dirs.fetch_add(local_excluded, Ordering::Relaxed);
                }

                if progress_interval > 0 {
                    if let Some(ref cb) = progress_cb {
                        let total = total_files + total_dirs;
                        let prev = last_reported.load(Ordering::Relaxed);
                        if total >= prev + progress_interval
                            && last_reported
                                .compare_exchange(prev, total, Ordering::Relaxed, Ordering::Relaxed)
                                .is_ok()
                        {
                            cb(IndexProgress {
                                files: total_files,
                                dirs: total_dirs,
                                errors: total_errors,
                            });
                        }
                    }
                }

                {
                    let (lock, cvar) = &*queue;
                    let mut q = lock.lock().unwrap();
                    q.active -= 1;
                    let pushed = !new_dirs.is_empty();
                    for (sub_name, sub_path) in new_dirs.drain(..) {
                        let sub_id = q.dir_nodes.len() as u32;
                        q.dir_nodes.push(DirNode {
                            parent: dir_id,
                            name: sub_name.into_boxed_str(),
                        });
                        q.dirs.push_back((sub_id, sub_path));
                    }
                    if pushed {
                        cvar.notify_all();
                    } else if q.dirs.is_empty() && q.active == 0 {
                        q.done = true;
                        cvar.notify_all();
                    }
                }
            }

            local_entries
        });

        handles.push(handle);
    }

    let mut all_entries = Vec::new();
    for h in handles {
        if let Ok(mut chunk) = h.join() {
            all_entries.append(&mut chunk);
        }
    }

    let dir_nodes = {
        let (lock, _) = &*queue;
        let mut q = lock.lock().unwrap();
        std::mem::take(&mut q.dir_nodes)
    };

    let stats = IndexStats {
        files: files_count.load(Ordering::Relaxed),
        dirs: dirs_count.load(Ordering::Relaxed),
        errors: errors_count.load(Ordering::Relaxed),
        skipped_reparse: skipped_reparse.load(Ordering::Relaxed),
        excluded_dirs: excluded_dirs.load(Ordering::Relaxed),
        duration: start.elapsed(),
        cancelled: cancel.load(Ordering::Relaxed),
        method: IndexMethod::Walk,
    };

    FileIndex {
        dirs: dir_nodes,
        entries: all_entries,
        roots: Vec::new(),
        stats,
    }
}

