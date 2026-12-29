//! Exact duplicate-file detection: a 5-stage funnel over FindIt's in-memory index.
//!
//! 1. Size grouping from the index (MFT entries without metadata are stat'ed in parallel).
//! 2. Cloud-placeholder guard (never hydrate OneDrive files) + NTFS file-ID dedup (hard links).
//! 3. Partial BLAKE3 pre-hash of the first 16 KB (+ last 16 KB for files > 32 KB).
//! 4. Full BLAKE3 hash, parallel per physical drive (few threads on HDDs, many on SSDs).
//! 5. Persistent hash cache (`%LOCALAPPDATA%\\FindIt\\hashes.bin`) keyed by (volume, file id).
//!
//! All content reads use plain buffered I/O (never memory mapping) so a USB/SMB disconnect
//! surfaces as an ordinary error instead of a structured exception.

use crate::model::{FileIndex, ROOT_PARENT};
use std::collections::HashMap;
use std::fs::{self, File};
use std::io::{self, BufReader, BufWriter, Read, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU64, AtomicUsize, Ordering};
use std::sync::Mutex;
use std::time::Instant;

pub const PARTIAL_CHUNK: u64 = 16 * 1024;
pub const TAIL_THRESHOLD: u64 = 32 * 1024;
pub const READ_BUF: usize = 128 * 1024;
pub const HASH_CACHE_MAGIC: &[u8; 4] = b"FHSH";
pub const HASH_CACHE_VERSION: u32 = 1;

const FILE_ATTRIBUTE_DIRECTORY: u32 = 0x0000_0010;
const FILE_ATTRIBUTE_OFFLINE: u32 = 0x0000_1000;
const FILE_ATTRIBUTE_REPARSE_POINT: u32 = 0x0000_0400;
const FILE_ATTRIBUTE_RECALL_ON_OPEN: u32 = 0x0004_0000;
const FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS: u32 = 0x0040_0000;
const INVALID_FILE_ATTRIBUTES: u32 = 0xFFFF_FFFF;

/// True if the attributes mark a cloud placeholder whose content is not local.
pub fn is_cloud_placeholder(attrs: u32) -> bool {
    attrs
        & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS)
        != 0
}

/// Options for a duplicate scan.
#[derive(Debug, Clone)]
pub struct DupeOptions {
    /// Restrict to files under this folder / drive (e.g. `C:\\Projects\\App` or `C:\\`). `None` = all indexed roots.
    pub scope: Option<String>,
    /// Ignore files smaller than this (default 1 = skip 0-byte files).
    pub min_size: u64,
    /// Hash cache file. `None` disables the persistent cache.
    pub cache_path: Option<PathBuf>,
    /// Maximum groups returned (0 = unlimited). Groups are sorted by wasted bytes descending.
    pub max_groups: usize,
    /// If set, only these exact file paths are compared with each other (e.g. the files a search
    /// returned). Copies outside this list are never considered, and `scope` is ignored.
    pub paths: Option<Vec<String>>,
}

impl Default for DupeOptions {
    fn default() -> Self {
        Self {
            scope: None,
            min_size: 1,
            cache_path: Some(default_hash_cache_path()),
            max_groups: 0,
            paths: None,
        }
    }
}

/// Default hash cache path: `%LOCALAPPDATA%\\FindIt\\hashes.bin`.
pub fn default_hash_cache_path() -> PathBuf {
    if let Ok(local) = std::env::var("LOCALAPPDATA") {
        if !local.trim().is_empty() {
            return PathBuf::from(local).join("FindIt").join("hashes.bin");
        }
    }
    std::env::temp_dir().join("FindIt").join("hashes.bin")
}

/// One file inside a duplicate group.
#[derive(Debug, Clone)]
pub struct DupeFile {
    pub path: String,
    /// Last-modified time, Unix seconds.
    pub modified: i64,
    pub volume: u32,
    pub file_id: u64,
    /// Number of directory entries (hard links) this file has on its volume.
    pub links: u32,
}

/// A set of files with identical content.
#[derive(Debug, Clone)]
pub struct DupeGroup {
    pub size: u64,
    /// BLAKE3 full-content hash, lowercase hex.
    pub hash: String,
    /// `(count - 1) * size`.
    pub wasted: u64,
    pub files: Vec<DupeFile>,
}

/// Per-drive parallelism chosen for stage 4.
#[derive(Debug, Clone)]
pub struct DrivePlan {
    pub drive: String,
    /// `Some(true)` = HDD (seek penalty), `Some(false)` = SSD, `None` = unknown.
    pub incurs_seek_penalty: Option<bool>,
    pub threads: usize,
    pub files: usize,
}

/// Progress snapshot emitted during a scan.
#[derive(Debug, Clone, Default)]
pub struct DupeProgress {
    pub stage: &'static str,
    pub stage_done: u64,
    pub stage_total: u64,
    pub files_hashed: u64,
    pub bytes_hashed: u64,
    pub cloud_skipped: u64,
    pub hardlinks_skipped: u64,
    pub groups: u64,
    pub wasted_bytes: u64,
}

/// Scan statistics.
#[derive(Debug, Clone, Default)]
pub struct DupeStats {
    pub files_in_scope: usize,
    pub size_candidates: usize,
    pub cloud_skipped: usize,
    pub hardlinks_skipped: usize,
    pub partial_candidates: usize,
    pub full_candidates: usize,
    pub files_read: usize,
    pub bytes_hashed: u64,
    pub partial_cache_hits: usize,
    pub full_cache_hits: usize,
    pub errors: usize,
    pub groups: usize,
    pub duplicate_files: usize,
    pub wasted_bytes: u64,
    pub cancelled: bool,
    pub duration_ms: u128,
    pub drives: Vec<DrivePlan>,
}

/// Result of a duplicate scan.
#[derive(Debug, Clone, Default)]
pub struct DupeResults {
    pub groups: Vec<DupeGroup>,
    pub stats: DupeStats,
}

#[derive(Debug, Clone)]
struct Cand {
    path: String,
    size: u64,
    modified: i64,
    volume: u32,
    file_id: u64,
    links: u32,
    mtime_key: u64,
    partial: Option<[u8; 32]>,
    full: Option<[u8; 32]>,
}

// ---------------------------------------------------------------------------
// Windows helpers
// ---------------------------------------------------------------------------

#[cfg(windows)]
mod win {
    use std::ffi::c_void;

    pub const GENERIC_READ: u32 = 0x8000_0000;
    pub const FILE_SHARE_ALL: u32 = 0x1 | 0x2 | 0x4;
    pub const OPEN_EXISTING: u32 = 3;
    pub const FILE_FLAG_OPEN_REPARSE_POINT: u32 = 0x0020_0000;
    pub const FILE_FLAG_SEQUENTIAL_SCAN: u32 = 0x0800_0000;
    pub const INVALID_HANDLE_VALUE: *mut c_void = (-1isize) as *mut c_void;

    #[repr(C)]
    #[derive(Default, Clone, Copy)]
    pub struct FileTime {
        pub low: u32,
        pub high: u32,
    }

    #[repr(C)]
    #[derive(Default)]
    pub struct ByHandleFileInformation {
        pub attributes: u32,
        pub creation: FileTime,
        pub access: FileTime,
        pub write: FileTime,
        pub volume_serial: u32,
        pub size_high: u32,
        pub size_low: u32,
        pub number_of_links: u32,
        pub index_high: u32,
        pub index_low: u32,
    }

    #[repr(C)]
    #[derive(Default)]
    pub struct Win32FileAttributeData {
        pub attributes: u32,
        pub creation: FileTime,
        pub access: FileTime,
        pub write: FileTime,
        pub size_high: u32,
        pub size_low: u32,
    }

    extern "system" {
        pub fn CreateFileW(
            name: *const u16,
            access: u32,
            share: u32,
            sec: *const c_void,
            disposition: u32,
            flags: u32,
            template: *mut c_void,
        ) -> *mut c_void;
        pub fn GetFileInformationByHandle(h: *mut c_void, info: *mut ByHandleFileInformation) -> i32;
        pub fn GetFileAttributesW(name: *const u16) -> u32;
        pub fn GetFileAttributesExW(name: *const u16, level: u32, info: *mut Win32FileAttributeData) -> i32;
        pub fn ReadFile(h: *mut c_void, buf: *mut u8, len: u32, read: *mut u32, ov: *mut c_void) -> i32;
        pub fn SetFilePointerEx(h: *mut c_void, dist: i64, new: *mut i64, method: u32) -> i32;
        pub fn CloseHandle(h: *mut c_void) -> i32;
        pub fn DeviceIoControl(
            h: *mut c_void,
            code: u32,
            in_buf: *const c_void,
            in_len: u32,
            out_buf: *mut c_void,
            out_len: u32,
            returned: *mut u32,
            ov: *mut c_void,
        ) -> i32;
        pub fn GetDriveTypeW(root: *const u16) -> u32;
    }

    pub struct Handle(pub *mut c_void);
    impl Drop for Handle {
        fn drop(&mut self) {
            unsafe {
                CloseHandle(self.0);
            }
        }
    }

    /// Wide, NUL-terminated path using the `\\\\?\\` prefix for long-path safety.
    pub fn wide(path: &str) -> Vec<u16> {
        let p = path.replace('/', "\\");
        let prefixed = if p.starts_with("\\\\?\\") {
            p
        } else if let Some(rest) = p.strip_prefix("\\\\") {
            format!("\\\\?\\UNC\\{}", rest)
        } else if p.len() >= 3 && p.as_bytes()[1] == b':' {
            format!("\\\\?\\{}", p)
        } else {
            match std::path::absolute(&p) {
                Ok(abs) => format!("\\\\?\\{}", abs.to_string_lossy()),
                Err(_) => p,
            }
        };
        prefixed.encode_utf16().chain(std::iter::once(0)).collect()
    }

    pub fn ft_u64(ft: FileTime) -> u64 {
        ((ft.high as u64) << 32) | ft.low as u64
    }

    pub fn ft_to_unix(ft: FileTime) -> i64 {
        let v = ft_u64(ft);
        if v == 0 {
            0
        } else {
            (v / 10_000_000) as i64 - 11_644_473_600
        }
    }
}

/// Attributes + size without opening (and therefore without hydrating) the file.
#[cfg(windows)]
fn stat_attrs(path: &str) -> Option<(u32, u64)> {
    let w = win::wide(path);
    let mut data = win::Win32FileAttributeData::default();
    let ok = unsafe { win::GetFileAttributesExW(w.as_ptr(), 0, &mut data) };
    if ok == 0 {
        return None;
    }
    Some((data.attributes, ((data.size_high as u64) << 32) | data.size_low as u64))
}

#[cfg(not(windows))]
fn stat_attrs(path: &str) -> Option<(u32, u64)> {
    let m = fs::metadata(path).ok()?;
    Some((0, m.len()))
}

#[cfg(windows)]
fn file_attributes(path: &str) -> Option<u32> {
    let w = win::wide(path);
    let a = unsafe { win::GetFileAttributesW(w.as_ptr()) };
    if a == INVALID_FILE_ATTRIBUTES {
        None
    } else {
        Some(a)
    }
}

#[cfg(not(windows))]
fn file_attributes(_path: &str) -> Option<u32> {
    Some(0)
}

struct OpenInfo {
    volume: u32,
    file_id: u64,
    links: u32,
    size: u64,
    mtime_key: u64,
    modified: i64,
}

/// Open read-only with full sharing. The caller must already have checked cloud attributes.
#[cfg(windows)]
fn open_readonly(path: &str) -> Option<win::Handle> {
    let w = win::wide(path);
    let h = unsafe {
        win::CreateFileW(
            w.as_ptr(),
            win::GENERIC_READ,
            win::FILE_SHARE_ALL,
            std::ptr::null(),
            win::OPEN_EXISTING,
            win::FILE_FLAG_OPEN_REPARSE_POINT | win::FILE_FLAG_SEQUENTIAL_SCAN,
            std::ptr::null_mut(),
        )
    };
    if h == win::INVALID_HANDLE_VALUE || h.is_null() {
        None
    } else {
        Some(win::Handle(h))
    }
}

#[cfg(windows)]
fn identify(path: &str) -> Option<OpenInfo> {
    let h = open_readonly(path)?;
    let mut info = win::ByHandleFileInformation::default();
    let ok = unsafe { win::GetFileInformationByHandle(h.0, &mut info) };
    if ok == 0 {
        return None;
    }
    if info.attributes & FILE_ATTRIBUTE_DIRECTORY != 0 {
        return None;
    }
    Some(OpenInfo {
        volume: info.volume_serial,
        file_id: ((info.index_high as u64) << 32) | info.index_low as u64,
        links: info.number_of_links,
        size: ((info.size_high as u64) << 32) | info.size_low as u64,
        mtime_key: win::ft_u64(info.write),
        modified: win::ft_to_unix(info.write),
    })
}

#[cfg(not(windows))]
fn identify(path: &str) -> Option<OpenInfo> {
    use std::os::unix::fs::MetadataExt;
    let m = fs::metadata(path).ok()?;
    if !m.is_file() {
        return None;
    }
    Some(OpenInfo {
        volume: m.dev() as u32,
        file_id: m.ino(),
        links: m.nlink() as u32,
        size: m.len(),
        mtime_key: m.mtime() as u64,
        modified: m.mtime(),
    })
}

/// Sequential buffered reader over a Win32 handle (no memory mapping).
struct SeqReader {
    #[cfg(windows)]
    h: win::Handle,
    #[cfg(not(windows))]
    f: File,
}

impl SeqReader {
    fn open(path: &str) -> Option<Self> {
        #[cfg(windows)]
        {
            open_readonly(path).map(|h| SeqReader { h })
        }
        #[cfg(not(windows))]
        {
            File::open(path).ok().map(|f| SeqReader { f })
        }
    }

    fn seek(&mut self, pos: u64) -> io::Result<()> {
        #[cfg(windows)]
        {
            let ok = unsafe { win::SetFilePointerEx(self.h.0, pos as i64, std::ptr::null_mut(), 0) };
            if ok == 0 {
                return Err(io::Error::last_os_error());
            }
            Ok(())
        }
        #[cfg(not(windows))]
        {
            self.f.seek(SeekFrom::Start(pos)).map(|_| ())
        }
    }

    fn read_some(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        #[cfg(windows)]
        {
            let mut n: u32 = 0;
            let ok = unsafe {
                win::ReadFile(
                    self.h.0,
                    buf.as_mut_ptr(),
                    buf.len().min(u32::MAX as usize) as u32,
                    &mut n,
                    std::ptr::null_mut(),
                )
            };
            if ok == 0 {
                return Err(io::Error::last_os_error());
            }
            Ok(n as usize)
        }
        #[cfg(not(windows))]
        {
            self.f.read(buf)
        }
    }

    fn read_exact_upto(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        let mut filled = 0;
        while filled < buf.len() {
            let n = self.read_some(&mut buf[filled..])?;
            if n == 0 {
                break;
            }
            filled += n;
        }
        Ok(filled)
    }
}

/// Drive root (`C:\\`) for a path, uppercased; UNC paths use `\\\\server\\share`.
pub fn drive_of(path: &str) -> String {
    let p = path.replace('/', "\\");
    let b = p.as_bytes();
    if b.len() >= 2 && b[1] == b':' && b[0].is_ascii_alphabetic() {
        return format!("{}:\\", (b[0] as char).to_ascii_uppercase());
    }
    if let Some(rest) = p.strip_prefix("\\\\") {
        let parts: Vec<&str> = rest.split('\\').take(2).collect();
        return format!("\\\\{}", parts.join("\\"));
    }
    String::from("?")
}

/// Detect whether the physical disk behind `drive` (`C:\\`) incurs a seek penalty (HDD).
#[cfg(windows)]
pub fn drive_seek_penalty(drive: &str) -> Option<bool> {
    let b = drive.as_bytes();
    if b.len() < 2 || b[1] != b':' {
        return None;
    }
    let root: Vec<u16> = drive.encode_utf16().chain(std::iter::once(0)).collect();
    // DRIVE_REMOTE = 4: treat network shares like spinning media (low concurrency).
    if unsafe { win::GetDriveTypeW(root.as_ptr()) } == 4 {
        return Some(true);
    }
    let dev = format!("\\\\.\\{}:", (b[0] as char).to_ascii_uppercase());
    let w: Vec<u16> = dev.encode_utf16().chain(std::iter::once(0)).collect();
    let h = unsafe {
        win::CreateFileW(
            w.as_ptr(),
            0,
            win::FILE_SHARE_ALL,
            std::ptr::null(),
            win::OPEN_EXISTING,
            0,
            std::ptr::null_mut(),
        )
    };
    if h == win::INVALID_HANDLE_VALUE || h.is_null() {
        return None;
    }
    let h = win::Handle(h);
    // STORAGE_PROPERTY_QUERY { PropertyId = StorageDeviceSeekPenaltyProperty (7), QueryType = PropertyStandardQuery (0) }
    let query: [u32; 3] = [7, 0, 0];
    let mut out = [0u8; 12];
    let mut returned: u32 = 0;
    const IOCTL_STORAGE_QUERY_PROPERTY: u32 = 0x002D_1400;
    let ok = unsafe {
        win::DeviceIoControl(
            h.0,
            IOCTL_STORAGE_QUERY_PROPERTY,
            query.as_ptr() as *const _,
            12,
            out.as_mut_ptr() as *mut _,
            out.len() as u32,
            &mut returned,
            std::ptr::null_mut(),
        )
    };
    if ok == 0 || returned < 9 {
        return None;
    }
    Some(out[8] != 0)
}

#[cfg(not(windows))]
pub fn drive_seek_penalty(_drive: &str) -> Option<bool> {
    None
}

fn threads_for(penalty: Option<bool>) -> usize {
    let cores = std::thread::available_parallelism().map(|n| n.get()).unwrap_or(4);
    match penalty {
        Some(true) => 2,
        Some(false) => cores.clamp(4, 8),
        None => 4,
    }
}

// ---------------------------------------------------------------------------
// Hash cache (FHSH v1)
// ---------------------------------------------------------------------------

#[derive(Debug, Clone, Copy, Default)]
struct CacheRec {
    size: u64,
    mtime_key: u64,
    partial: Option<[u8; 32]>,
    full: Option<[u8; 32]>,
}

type CacheKey = (u32, u64);

/// In-memory view of the persistent hash cache.
#[derive(Debug, Default)]
pub struct HashCache {
    map: HashMap<CacheKey, CacheRec>,
}

impl HashCache {
    pub fn len(&self) -> usize {
        self.map.len()
    }

    pub fn is_empty(&self) -> bool {
        self.map.is_empty()
    }

    /// Load a cache file; a missing or corrupt file yields an empty cache.
    pub fn load(path: &Path) -> Self {
        let mut cache = HashCache::default();
        let file = match File::open(path) {
            Ok(f) => f,
            Err(_) => return cache,
        };
        let mut r = BufReader::with_capacity(256 * 1024, file);
        let mut hdr = [0u8; 16];
        if r.read_exact(&mut hdr).is_err() {
            return cache;
        }
        if &hdr[..4] != HASH_CACHE_MAGIC || u32::from_le_bytes(hdr[4..8].try_into().unwrap()) != HASH_CACHE_VERSION {
            return cache;
        }
        let count = u64::from_le_bytes(hdr[8..16].try_into().unwrap());
        // volume u32, file_id u64, size u64, mtime u64, flags u8, partial 32, full 32 = 93
        let mut rec = [0u8; 93];
        for _ in 0..count {
            if r.read_exact(&mut rec).is_err() {
                break;
            }
            let volume = u32::from_le_bytes(rec[0..4].try_into().unwrap());
            let file_id = u64::from_le_bytes(rec[4..12].try_into().unwrap());
            let size = u64::from_le_bytes(rec[12..20].try_into().unwrap());
            let mtime_key = u64::from_le_bytes(rec[20..28].try_into().unwrap());
            let flags = rec[28];
            let mut partial = [0u8; 32];
            partial.copy_from_slice(&rec[29..61]);
            let mut full = [0u8; 32];
            full.copy_from_slice(&rec[61..93]);
            cache.map.insert(
                (volume, file_id),
                CacheRec {
                    size,
                    mtime_key,
                    partial: (flags & 1 != 0).then_some(partial),
                    full: (flags & 2 != 0).then_some(full),
                },
            );
        }
        cache
    }

    /// Save atomically (temp file + rename).
    pub fn save(&self, path: &Path) -> io::Result<u64> {
        if let Some(parent) = path.parent() {
            if !parent.as_os_str().is_empty() {
                fs::create_dir_all(parent)?;
            }
        }
        let tmp = path.with_extension("bin.tmp");
        {
            let mut w = BufWriter::with_capacity(256 * 1024, File::create(&tmp)?);
            w.write_all(HASH_CACHE_MAGIC)?;
            w.write_all(&HASH_CACHE_VERSION.to_le_bytes())?;
            w.write_all(&(self.map.len() as u64).to_le_bytes())?;
            for ((volume, file_id), rec) in &self.map {
                w.write_all(&volume.to_le_bytes())?;
                w.write_all(&file_id.to_le_bytes())?;
                w.write_all(&rec.size.to_le_bytes())?;
                w.write_all(&rec.mtime_key.to_le_bytes())?;
                let flags = (rec.partial.is_some() as u8) | ((rec.full.is_some() as u8) << 1);
                w.write_all(&[flags])?;
                w.write_all(&rec.partial.unwrap_or([0; 32]))?;
                w.write_all(&rec.full.unwrap_or([0; 32]))?;
            }
            w.flush()?;
        }
        if fs::rename(&tmp, path).is_err() {
            let _ = fs::remove_file(path);
            fs::rename(&tmp, path)?;
        }
        Ok(fs::metadata(path).map(|m| m.len()).unwrap_or(0))
    }

    fn lookup(&self, c: &Cand) -> Option<CacheRec> {
        let rec = self.map.get(&(c.volume, c.file_id))?;
        if rec.size == c.size && rec.mtime_key == c.mtime_key {
            Some(*rec)
        } else {
            None
        }
    }
}

// ---------------------------------------------------------------------------
// Hashing
// ---------------------------------------------------------------------------

fn partial_hash(path: &str, size: u64, buf: &mut [u8]) -> io::Result<[u8; 32]> {
    let mut r = SeqReader::open(path).ok_or_else(io::Error::last_os_error)?;
    let mut hasher = blake3::Hasher::new();
    let head = size.min(PARTIAL_CHUNK) as usize;
    let n = r.read_exact_upto(&mut buf[..head])?;
    hasher.update(&buf[..n]);
    if size > TAIL_THRESHOLD {
        r.seek(size - PARTIAL_CHUNK)?;
        let n = r.read_exact_upto(&mut buf[..PARTIAL_CHUNK as usize])?;
        hasher.update(&buf[..n]);
    }
    Ok(*hasher.finalize().as_bytes())
}

fn full_hash(path: &str, buf: &mut [u8], cancel: &AtomicBool, bytes: &AtomicU64) -> io::Result<Option<[u8; 32]>> {
    let mut r = SeqReader::open(path).ok_or_else(io::Error::last_os_error)?;
    let mut hasher = blake3::Hasher::new();
    loop {
        if cancel.load(Ordering::Relaxed) {
            return Ok(None);
        }
        let n = r.read_some(buf)?;
        if n == 0 {
            break;
        }
        hasher.update(&buf[..n]);
        bytes.fetch_add(n as u64, Ordering::Relaxed);
    }
    Ok(Some(*hasher.finalize().as_bytes()))
}

fn hex(h: &[u8; 32]) -> String {
    let mut s = String::with_capacity(64);
    for b in h {
        s.push_str(&format!("{:02x}", b));
    }
    s
}

// ---------------------------------------------------------------------------
// Parallel helpers
// ---------------------------------------------------------------------------

fn cancelled(cancel: Option<&AtomicBool>) -> bool {
    cancel.map(|c| c.load(Ordering::Relaxed)).unwrap_or(false)
}

/// Run `f` over `items` indices using `threads` workers pulling from a shared cursor.
fn parallel_for<F: Fn(usize) + Sync>(len: usize, threads: usize, f: F) {
    if len == 0 {
        return;
    }
    let threads = threads.max(1).min(len);
    let cursor = AtomicUsize::new(0);
    std::thread::scope(|s| {
        for _ in 0..threads {
            s.spawn(|| loop {
                let i = cursor.fetch_add(1, Ordering::Relaxed);
                if i >= len {
                    break;
                }
                f(i);
            });
        }
    });
}

fn normalize_scope(scope: &str) -> Option<String> {
    let s = scope.trim();
    if s.is_empty() {
        return None;
    }
    let mut lower = s.replace('/', "\\").to_lowercase();
    while lower.len() > 3 && lower.ends_with('\\') {
        lower.pop();
    }
    Some(lower)
}

// ---------------------------------------------------------------------------
// The scan
// ---------------------------------------------------------------------------

/// Find exact duplicate files in `index` using the 5-stage funnel.
pub fn find_duplicates(
    index: &FileIndex,
    opts: &DupeOptions,
    progress: Option<&(dyn Fn(DupeProgress) + Sync)>,
    cancel: Option<&AtomicBool>,
) -> DupeResults {
    let start = Instant::now();
    let never = AtomicBool::new(false);
    let cancel_flag = cancel.unwrap_or(&never);
    let mut stats = DupeStats::default();
    let cloud_skipped = AtomicUsize::new(0);
    let errors = AtomicUsize::new(0);
    let bytes_hashed = AtomicU64::new(0);
    let files_hashed = AtomicU64::new(0);

    let emit = |stage: &'static str, done: u64, total: u64, stats: &DupeStats| {
        if let Some(p) = progress {
            p(DupeProgress {
                stage,
                stage_done: done,
                stage_total: total,
                files_hashed: files_hashed.load(Ordering::Relaxed),
                bytes_hashed: bytes_hashed.load(Ordering::Relaxed),
                cloud_skipped: cloud_skipped.load(Ordering::Relaxed) as u64,
                hardlinks_skipped: stats.hardlinks_skipped as u64,
                groups: stats.groups as u64,
                wasted_bytes: stats.wasted_bytes,
            });
        }
    };

    let finish = |mut stats: DupeStats, groups: Vec<DupeGroup>| -> DupeResults {
        stats.cloud_skipped = cloud_skipped.load(Ordering::Relaxed);
        stats.errors += errors.load(Ordering::Relaxed);
        stats.bytes_hashed = bytes_hashed.load(Ordering::Relaxed);
        stats.duration_ms = start.elapsed().as_millis();
        DupeResults { groups, stats }
    };

    // ---- Stage 1: enumeration & size grouping -------------------------------
    emit("enumerate", 0, index.entries.len() as u64, &stats);
    let scope_mask = opts
        .scope
        .as_deref()
        .and_then(normalize_scope)
        .map(|s| index.compute_scope_mask(&s));

    let mut paths: Vec<String> = Vec::new();
    let mut known_sizes: Vec<Option<u64>> = Vec::new();
    if let Some(ref only) = opts.paths {
        // Explicit list: compare only these files with each other.
        let mut seen: std::collections::HashSet<String> = std::collections::HashSet::new();
        for p in only {
            let p = p.trim();
            if p.is_empty() {
                continue;
            }
            let key = p.replace('/', "\\").to_lowercase();
            if seen.insert(key) {
                paths.push(p.to_string());
                known_sizes.push(None);
            }
        }
    }
    for entry in &index.entries {
        if opts.paths.is_some() {
            break;
        }
        if entry.is_dir() {
            continue;
        }
        if let Some(ref mask) = scope_mask {
            let inside = entry.parent != ROOT_PARENT
                && (entry.parent as usize) < mask.len()
                && mask[entry.parent as usize];
            if !inside {
                continue;
            }
        }
        if entry.has_meta() && entry.size < opts.min_size {
            continue;
        }
        paths.push(index.resolve_path(entry));
        known_sizes.push(if entry.has_meta() { Some(entry.size) } else { None });
    }
    stats.files_in_scope = paths.len();

    // Resolve sizes (MFT-indexed entries carry no metadata) and drop cloud placeholders early.
    let sizes: Vec<Option<u64>> = {
        let out: Vec<Mutex<Option<u64>>> = (0..paths.len()).map(|_| Mutex::new(None)).collect();
        let cores = std::thread::available_parallelism().map(|n| n.get()).unwrap_or(4);
        let done = AtomicUsize::new(0);
        parallel_for(paths.len(), cores, |i| {
            if cancelled(cancel) {
                return;
            }
            let size = match known_sizes[i] {
                Some(s) => {
                    // Still check attributes so placeholders never reach stage 2.
                    match file_attributes(&paths[i]) {
                        Some(a) if is_cloud_placeholder(a) => {
                            cloud_skipped.fetch_add(1, Ordering::Relaxed);
                            None
                        }
                        Some(a) if a & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT) != 0 => None,
                        Some(_) => Some(s),
                        None => {
                            errors.fetch_add(1, Ordering::Relaxed);
                            None
                        }
                    }
                }
                None => match stat_attrs(&paths[i]) {
                    Some((a, _)) if is_cloud_placeholder(a) => {
                        cloud_skipped.fetch_add(1, Ordering::Relaxed);
                        None
                    }
                    Some((a, _)) if a & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT) != 0 => None,
                    Some((_, s)) => Some(s),
                    None => {
                        errors.fetch_add(1, Ordering::Relaxed);
                        None
                    }
                },
            };
            if let Some(s) = size {
                if s >= opts.min_size.max(1) {
                    *out[i].lock().unwrap() = Some(s);
                }
            }
            let d = done.fetch_add(1, Ordering::Relaxed) + 1;
            if d.is_multiple_of(20_000) {
                emit("enumerate", d as u64, paths.len() as u64, &stats);
            }
        });
        out.into_iter().map(|m| m.into_inner().unwrap()).collect()
    };
    if cancelled(cancel) {
        stats.cancelled = true;
        return finish(stats, Vec::new());
    }

    let mut by_size: HashMap<u64, Vec<usize>> = HashMap::new();
    for (i, s) in sizes.iter().enumerate() {
        if let Some(s) = s {
            by_size.entry(*s).or_default().push(i);
        }
    }
    by_size.retain(|_, v| v.len() >= 2);
    let stage1: Vec<(usize, u64)> = by_size
        .iter()
        .flat_map(|(s, v)| v.iter().map(move |i| (*i, *s)))
        .collect();
    stats.size_candidates = stage1.len();
    emit("identity", 0, stage1.len() as u64, &stats);

    // ---- Stage 2: cloud guard + NTFS file-ID dedup ---------------------------
    let ident: Vec<Mutex<Option<OpenInfo>>> = (0..stage1.len()).map(|_| Mutex::new(None)).collect();
    {
        let cores = std::thread::available_parallelism().map(|n| n.get()).unwrap_or(4);
        parallel_for(stage1.len(), cores, |k| {
            if cancelled(cancel) {
                return;
            }
            let path = &paths[stage1[k].0];
            match file_attributes(path) {
                Some(a) if is_cloud_placeholder(a) => {
                    cloud_skipped.fetch_add(1, Ordering::Relaxed);
                    return;
                }
                Some(_) => {}
                None => {
                    errors.fetch_add(1, Ordering::Relaxed);
                    return;
                }
            }
            match identify(path) {
                Some(info) => *ident[k].lock().unwrap() = Some(info),
                None => {
                    errors.fetch_add(1, Ordering::Relaxed);
                }
            }
        });
    }
    if cancelled(cancel) {
        stats.cancelled = true;
        return finish(stats, Vec::new());
    }

    let mut buckets: HashMap<u64, Vec<Cand>> = HashMap::new();
    for (k, slot) in ident.into_iter().enumerate() {
        if let Some(info) = slot.into_inner().unwrap() {
            let idx = stage1[k].0;
            // Size may have changed since indexing; regroup by the live size.
            buckets.entry(info.size).or_default().push(Cand {
                path: paths[idx].clone(),
                size: info.size,
                modified: info.modified,
                volume: info.volume,
                file_id: info.file_id,
                links: info.links,
                mtime_key: info.mtime_key,
                partial: None,
                full: None,
            });
        }
    }
    let mut cands: Vec<Cand> = Vec::new();
    for (size, mut v) in buckets {
        if size < opts.min_size.max(1) || v.len() < 2 {
            continue;
        }
        v.sort_by(|a, b| a.path.len().cmp(&b.path.len()).then_with(|| a.path.cmp(&b.path)));
        let mut seen: HashMap<CacheKey, ()> = HashMap::new();
        let before = v.len();
        v.retain(|c| seen.insert((c.volume, c.file_id), ()).is_none());
        stats.hardlinks_skipped += before - v.len();
        if v.len() >= 2 {
            cands.extend(v);
        }
    }
    drop(paths);

    // ---- Stage 5 (load): persistent hash cache -------------------------------
    let mut cache = match opts.cache_path {
        Some(ref p) => HashCache::load(p),
        None => HashCache::default(),
    };
    for c in &mut cands {
        if let Some(rec) = cache.lookup(c) {
            if rec.partial.is_some() {
                c.partial = rec.partial;
                stats.partial_cache_hits += 1;
            }
            if rec.full.is_some() {
                c.full = rec.full;
            }
        }
    }

    // ---- Stage 3: partial pre-hash (head + tail 16 KB) -----------------------
    stats.partial_candidates = cands.len();
    emit("partial", 0, cands.len() as u64, &stats);
    run_drive_aware(&mut cands, cancel_flag, |c, buf| {
        if c.partial.is_some() {
            return;
        }
        match partial_hash(&c.path, c.size, buf) {
            Ok(h) => {
                c.partial = Some(h);
                files_hashed.fetch_add(1, Ordering::Relaxed);
            }
            Err(_) => {
                errors.fetch_add(1, Ordering::Relaxed);
            }
        }
    }, &mut stats, false);
    if cancelled(cancel) {
        stats.cancelled = true;
        save_cache_updates(&mut cache, &cands, opts);
        return finish(stats, Vec::new());
    }

    let mut by_partial: HashMap<(u64, [u8; 32]), Vec<Cand>> = HashMap::new();
    for c in cands {
        if let Some(p) = c.partial {
            by_partial.entry((c.size, p)).or_default().push(c);
        }
    }
    let mut cands: Vec<Cand> = by_partial
        .into_values()
        .filter(|v| v.len() >= 2)
        .flatten()
        .collect();

    // ---- Stage 4: full content hash ------------------------------------------
    stats.full_candidates = cands.len();
    emit("full", 0, cands.len() as u64, &stats);
    for c in &cands {
        if c.full.is_some() {
            stats.full_cache_hits += 1;
        }
    }
    run_drive_aware(&mut cands, cancel_flag, |c, buf| {
        if c.full.is_some() {
            return;
        }
        match full_hash(&c.path, buf, cancel_flag, &bytes_hashed) {
            Ok(Some(h)) => {
                c.full = Some(h);
                files_hashed.fetch_add(1, Ordering::Relaxed);
            }
            Ok(None) => {}
            Err(_) => {
                errors.fetch_add(1, Ordering::Relaxed);
            }
        }
    }, &mut stats, true);
    save_cache_updates(&mut cache, &cands, opts);
    if cancelled(cancel) {
        stats.cancelled = true;
        return finish(stats, Vec::new());
    }

    let mut by_full: HashMap<(u64, [u8; 32]), Vec<Cand>> = HashMap::new();
    for c in cands {
        if let Some(f) = c.full {
            by_full.entry((c.size, f)).or_default().push(c);
        }
    }
    let mut groups: Vec<DupeGroup> = Vec::new();
    for ((size, hash), mut v) in by_full {
        if v.len() < 2 {
            continue;
        }
        v.sort_by_key(|a| a.path.to_lowercase());
        let wasted = (v.len() as u64 - 1) * size;
        stats.duplicate_files += v.len();
        stats.wasted_bytes += wasted;
        groups.push(DupeGroup {
            size,
            hash: hex(&hash),
            wasted,
            files: v
                .into_iter()
                .map(|c| DupeFile {
                    path: c.path,
                    modified: c.modified,
                    volume: c.volume,
                    file_id: c.file_id,
                    links: c.links,
                })
                .collect(),
        });
    }
    groups.sort_by(|a, b| b.wasted.cmp(&a.wasted).then_with(|| b.size.cmp(&a.size)));
    stats.groups = groups.len();
    if opts.max_groups > 0 && groups.len() > opts.max_groups {
        groups.truncate(opts.max_groups);
    }
    emit("done", stats.groups as u64, stats.groups as u64, &stats);
    finish(stats, groups)
}

/// Apply `f` to candidates grouped by drive, with drive-aware thread counts.
fn run_drive_aware<F>(
    cands: &mut [Cand],
    cancel: &AtomicBool,
    f: F,
    stats: &mut DupeStats,
    record_plan: bool,
) where
    F: Fn(&mut Cand, &mut [u8]) + Sync,
{
    let mut by_drive: HashMap<String, Vec<usize>> = HashMap::new();
    for (i, c) in cands.iter().enumerate() {
        by_drive.entry(drive_of(&c.path)).or_default().push(i);
    }
    // Split into disjoint mutable slices per drive via raw pointers is unnecessary: process
    // each drive's items by moving them out, working, and putting them back.
    for (drive, idxs) in by_drive {
        if cancel.load(Ordering::Relaxed) {
            break;
        }
        let penalty = drive_seek_penalty(&drive);
        let threads = threads_for(penalty);
        if record_plan {
            stats.drives.push(DrivePlan {
                drive: drive.clone(),
                incurs_seek_penalty: penalty,
                threads,
                files: idxs.len(),
            });
        }
        let mut items: Vec<Cand> = Vec::with_capacity(idxs.len());
        // Take items out by swapping with placeholders.
        for &i in &idxs {
            items.push(std::mem::replace(
                &mut cands[i],
                Cand {
                    path: String::new(),
                    size: 0,
                    modified: 0,
                    volume: 0,
                    file_id: 0,
                    links: 0,
                    mtime_key: 0,
                    partial: None,
                    full: None,
                },
            ));
        }
        let slots: Vec<Mutex<&mut Cand>> = items.iter_mut().map(Mutex::new).collect();
        let n = slots.len();
        let cursor = AtomicUsize::new(0);
        let t = threads.max(1).min(n.max(1));
        std::thread::scope(|s| {
            for _ in 0..t {
                s.spawn(|| {
                    let mut buf = vec![0u8; READ_BUF];
                    loop {
                        if cancel.load(Ordering::Relaxed) {
                            break;
                        }
                        let i = cursor.fetch_add(1, Ordering::Relaxed);
                        if i >= n {
                            break;
                        }
                        let mut c = slots[i].lock().unwrap();
                        f(&mut c, &mut buf);
                    }
                });
            }
        });
        drop(slots);
        for (k, &i) in idxs.iter().enumerate() {
            cands[i] = std::mem::replace(
                &mut items[k],
                Cand {
                    path: String::new(),
                    size: 0,
                    modified: 0,
                    volume: 0,
                    file_id: 0,
                    links: 0,
                    mtime_key: 0,
                    partial: None,
                    full: None,
                },
            );
        }
    }
}

fn save_cache_updates(cache: &mut HashCache, cands: &[Cand], opts: &DupeOptions) {
    let Some(ref path) = opts.cache_path else {
        return;
    };
    for c in cands {
        if c.partial.is_none() && c.full.is_none() {
            continue;
        }
        let key = (c.volume, c.file_id);
        let entry = cache.map.entry(key).or_default();
        if entry.size != c.size || entry.mtime_key != c.mtime_key {
            *entry = CacheRec::default();
        }
        entry.size = c.size;
        entry.mtime_key = c.mtime_key;
        if c.partial.is_some() {
            entry.partial = c.partial;
        }
        if c.full.is_some() {
            entry.full = c.full;
        }
    }
    let _ = cache.save(path);
}

// ---------------------------------------------------------------------------
// Safe actions: Recycle Bin and hard-link replacement
// ---------------------------------------------------------------------------

/// Outcome for one path in a dedup action.
#[derive(Debug, Clone)]
pub struct ActionResult {
    pub path: String,
    pub ok: bool,
    pub message: String,
}

#[cfg(windows)]
mod shell {
    use std::ffi::c_void;

    #[repr(C)]
    pub struct ShFileOpStructW {
        pub hwnd: *mut c_void,
        pub func: u32,
        pub from: *const u16,
        pub to: *const u16,
        pub flags: u16,
        pub any_aborted: i32,
        pub name_mappings: *mut c_void,
        pub progress_title: *const u16,
    }

    #[link(name = "shell32")]
    extern "system" {
        pub fn SHFileOperationW(op: *mut ShFileOpStructW) -> i32;
    }

    extern "system" {
        pub fn CreateHardLinkW(new_link: *const u16, existing: *const u16, sec: *mut c_void) -> i32;
        pub fn MoveFileExW(from: *const u16, to: *const u16, flags: u32) -> i32;
        pub fn DeleteFileW(name: *const u16) -> i32;
    }
}

/// Move files to the Windows Recycle Bin (`FOF_ALLOWUNDO`). Never deletes permanently.
#[cfg(windows)]
pub fn recycle_paths(paths: &[String]) -> Vec<ActionResult> {
    const FO_DELETE: u32 = 3;
    const FOF_SILENT: u16 = 0x0004;
    const FOF_NOCONFIRMATION: u16 = 0x0010;
    const FOF_ALLOWUNDO: u16 = 0x0040;
    const FOF_NOERRORUI: u16 = 0x0400;

    let mut results = Vec::with_capacity(paths.len());
    // Recycle one at a time so a failure on one file is reported precisely.
    for p in paths {
        if !Path::new(p).is_file() {
            results.push(ActionResult {
                path: p.clone(),
                ok: false,
                message: "not a file".into(),
            });
            continue;
        }
        let abs = std::path::absolute(p)
            .map(|a| a.to_string_lossy().into_owned())
            .unwrap_or_else(|_| p.clone());
        let mut from: Vec<u16> = abs.encode_utf16().collect();
        from.push(0);
        from.push(0);
        let mut op = shell::ShFileOpStructW {
            hwnd: std::ptr::null_mut(),
            func: FO_DELETE,
            from: from.as_ptr(),
            to: std::ptr::null(),
            flags: FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI,
            any_aborted: 0,
            name_mappings: std::ptr::null_mut(),
            progress_title: std::ptr::null(),
        };
        let rc = unsafe { shell::SHFileOperationW(&mut op) };
        let gone = !Path::new(&abs).exists();
        let ok = rc == 0 && op.any_aborted == 0 && gone;
        results.push(ActionResult {
            path: p.clone(),
            ok,
            message: if ok {
                "recycled".into()
            } else {
                format!("recycle failed (code {}, aborted {})", rc, op.any_aborted)
            },
        });
    }
    results
}

#[cfg(not(windows))]
pub fn recycle_paths(paths: &[String]) -> Vec<ActionResult> {
    paths
        .iter()
        .map(|p| ActionResult {
            path: p.clone(),
            ok: false,
            message: "recycle bin is only supported on Windows".into(),
        })
        .collect()
}

/// Replace each path in `dups` with an NTFS hard link to `keep`.
///
/// Safety: same volume only; the duplicate is first renamed to a temporary name in its own
/// folder, the hard link is created at the original path, and only then is the temporary
/// removed. If link creation fails the temporary is renamed back, so the duplicate is never lost.
#[cfg(windows)]
pub fn hardlink_replace(keep: &str, dups: &[String]) -> Vec<ActionResult> {
    let mut results = Vec::with_capacity(dups.len());
    let keep_info = match identify(keep) {
        Some(i) => i,
        None => {
            return dups
                .iter()
                .map(|p| ActionResult {
                    path: p.clone(),
                    ok: false,
                    message: "kept file cannot be opened".into(),
                })
                .collect();
        }
    };
    let keep_w = win::wide(keep);
    for d in dups {
        let fail = |msg: String| ActionResult {
            path: d.clone(),
            ok: false,
            message: msg,
        };
        let Some(info) = identify(d) else {
            results.push(fail("duplicate cannot be opened".into()));
            continue;
        };
        if info.volume == keep_info.volume && info.file_id == keep_info.file_id {
            results.push(ActionResult {
                path: d.clone(),
                ok: true,
                message: "already hard-linked to the kept file".into(),
            });
            continue;
        }
        if info.volume != keep_info.volume {
            results.push(fail("different volume; hard links must stay on one volume".into()));
            continue;
        }
        if info.size != keep_info.size {
            results.push(fail("size differs from the kept file".into()));
            continue;
        }
        if let Some(a) = file_attributes(d) {
            if is_cloud_placeholder(a) {
                results.push(fail("cloud placeholder skipped".into()));
                continue;
            }
        }
        // Content check: never replace a file whose bytes differ from the kept file.
        let never = AtomicBool::new(false);
        let bytes = AtomicU64::new(0);
        let mut buf = vec![0u8; READ_BUF];
        let same = match (
            full_hash(keep, &mut buf, &never, &bytes),
            full_hash(d, &mut buf, &never, &bytes),
        ) {
            (Ok(Some(a)), Ok(Some(b))) => a == b,
            _ => false,
        };
        if !same {
            results.push(fail("content differs from the kept file".into()));
            continue;
        }

        let dp = Path::new(d);
        let dir = dp.parent().map(|p| p.to_path_buf()).unwrap_or_default();
        let name = dp
            .file_name()
            .map(|n| n.to_string_lossy().into_owned())
            .unwrap_or_default();
        let stamp = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|t| t.as_nanos())
            .unwrap_or(0);
        let mut tmp = dir.join(format!(".{}.findit-dedup-{}.tmp", name, stamp));
        let mut n = 0;
        while tmp.exists() {
            n += 1;
            tmp = dir.join(format!(".{}.findit-dedup-{}-{}.tmp", name, stamp, n));
        }
        let tmp_s = tmp.to_string_lossy().into_owned();
        let d_w = win::wide(d);
        let tmp_w = win::wide(&tmp_s);
        if unsafe { shell::MoveFileExW(d_w.as_ptr(), tmp_w.as_ptr(), 0) } == 0 {
            results.push(fail(format!("could not rename duplicate: {}", io::Error::last_os_error())));
            continue;
        }
        if unsafe { shell::CreateHardLinkW(d_w.as_ptr(), keep_w.as_ptr(), std::ptr::null_mut()) } == 0 {
            let err = io::Error::last_os_error();
            let restored = unsafe { shell::MoveFileExW(tmp_w.as_ptr(), d_w.as_ptr(), 0) } != 0;
            results.push(fail(format!(
                "hard link failed: {} ({})",
                err,
                if restored {
                    "original restored".to_string()
                } else {
                    format!("original kept as {}", tmp_s)
                }
            )));
            continue;
        }
        let removed = unsafe { shell::DeleteFileW(tmp_w.as_ptr()) } != 0;
        results.push(ActionResult {
            path: d.clone(),
            ok: true,
            message: if removed {
                "replaced with hard link".into()
            } else {
                format!("replaced with hard link; leftover copy {}", tmp_s)
            },
        });
    }
    results
}

#[cfg(not(windows))]
pub fn hardlink_replace(_keep: &str, dups: &[String]) -> Vec<ActionResult> {
    dups.iter()
        .map(|p| ActionResult {
            path: p.clone(),
            ok: false,
            message: "hard links are only supported on Windows".into(),
        })
        .collect()
}

// ---------------------------------------------------------------------------
// JSON formatting for the sidecar / CLI
// ---------------------------------------------------------------------------

fn action_results_json(results: &[ActionResult]) -> String {
    let mut s = String::from("[");
    for (i, r) in results.iter().enumerate() {
        if i > 0 {
            s.push(',');
        }
        s.push_str(&format!(
            "{{\"path\":\"{}\",\"ok\":{},\"message\":\"{}\"}}",
            crate::server::json_escape(&r.path),
            r.ok,
            crate::server::json_escape(&r.message)
        ));
    }
    s.push(']');
    s
}

fn id_prefix(id: Option<u64>) -> String {
    id.map(|n| format!("\"id\":{},", n)).unwrap_or_default()
}

pub fn format_action_json(id: Option<u64>, kind: &str, results: &[ActionResult]) -> String {
    let ok_count = results.iter().filter(|r| r.ok).count();
    format!(
        "{{{}\"type\":\"{}\",\"ok\":{},\"succeeded\":{},\"failed\":{},\"results\":{}}}",
        id_prefix(id),
        kind,
        ok_count == results.len(),
        ok_count,
        results.len() - ok_count,
        action_results_json(results)
    )
}

pub fn format_dupes_progress_json(id: Option<u64>, p: &DupeProgress) -> String {
    format!(
        "{{{}\"event\":\"dupes_progress\",\"stage\":\"{}\",\"stage_done\":{},\"stage_total\":{},\"files_hashed\":{},\"bytes_hashed\":{},\"cloud_skipped\":{},\"hardlinks_skipped\":{},\"groups\":{},\"wasted_bytes\":{}}}",
        id_prefix(id),
        p.stage,
        p.stage_done,
        p.stage_total,
        p.files_hashed,
        p.bytes_hashed,
        p.cloud_skipped,
        p.hardlinks_skipped,
        p.groups,
        p.wasted_bytes
    )
}

pub fn format_dupes_json(id: Option<u64>, res: &DupeResults) -> String {
    let mut s = String::with_capacity(512 + res.groups.len() * 256);
    s.push('{');
    if let Some(n) = id {
        s.push_str(&format!("\"id\":{},", n));
    }
    let st = &res.stats;
    s.push_str(&format!(
        "\"type\":\"duplicates\",\"ok\":{},\"cancelled\":{},\"groups\":[",
        !st.cancelled, st.cancelled
    ));
    for (gi, g) in res.groups.iter().enumerate() {
        if gi > 0 {
            s.push(',');
        }
        s.push_str(&format!(
            "{{\"size\":{},\"count\":{},\"wasted\":{},\"hash\":\"{}\",\"files\":[",
            g.size,
            g.files.len(),
            g.wasted,
            g.hash
        ));
        for (fi, f) in g.files.iter().enumerate() {
            if fi > 0 {
                s.push(',');
            }
            let name = Path::new(&f.path)
                .file_name()
                .map(|n| n.to_string_lossy().into_owned())
                .unwrap_or_default();
            s.push_str(&format!(
                "{{\"path\":\"{}\",\"name\":\"{}\",\"modified\":{},\"volume\":{},\"file_id\":\"{:x}\",\"links\":{}}}",
                crate::server::json_escape(&f.path),
                crate::server::json_escape(&name),
                f.modified,
                f.volume,
                f.file_id,
                f.links
            ));
        }
        s.push_str("]}");
    }
    s.push_str("],\"stats\":{");
    s.push_str(&format!(
        "\"files_in_scope\":{},\"size_candidates\":{},\"cloud_skipped\":{},\"hardlinks_skipped\":{},\"partial_candidates\":{},\"full_candidates\":{},\"partial_cache_hits\":{},\"full_cache_hits\":{},\"bytes_hashed\":{},\"errors\":{},\"groups\":{},\"duplicate_files\":{},\"wasted_bytes\":{},\"duration_ms\":{},\"drives\":[",
        st.files_in_scope,
        st.size_candidates,
        st.cloud_skipped,
        st.hardlinks_skipped,
        st.partial_candidates,
        st.full_candidates,
        st.partial_cache_hits,
        st.full_cache_hits,
        st.bytes_hashed,
        st.errors,
        st.groups,
        st.duplicate_files,
        st.wasted_bytes,
        st.duration_ms
    ));
    for (i, d) in st.drives.iter().enumerate() {
        if i > 0 {
            s.push(',');
        }
        let kind = match d.incurs_seek_penalty {
            Some(true) => "hdd",
            Some(false) => "ssd",
            None => "unknown",
        };
        s.push_str(&format!(
            "{{\"drive\":\"{}\",\"kind\":\"{}\",\"threads\":{},\"files\":{}}}",
            crate::server::json_escape(&d.drive),
            kind,
            d.threads,
            d.files
        ));
    }
    s.push_str("]}}");
    s
}
