use crate::model::{
    DirNode, FileEntry, FileIndex, IndexMethod, IndexStats, FLAG_HAS_META, FLAG_IS_DIR,
};
use std::fmt;
use std::fs::{self, File};
use std::io::{self, BufReader, BufWriter, Read, Write};
use std::path::{Path, PathBuf};
use std::time::{Instant, SystemTime, UNIX_EPOCH};

pub const CACHE_MAGIC: &[u8; 4] = b"FNDX";
pub const CACHE_VERSION: u32 = 1;

#[derive(Debug)]
pub enum CacheError {
    InvalidMagic,
    VersionMismatch { found: u32, expected: u32 },
    Corrupt(&'static str),
    Io(io::Error),
}

impl fmt::Display for CacheError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::InvalidMagic => write!(f, "invalid cache magic header"),
            Self::VersionMismatch { found, expected } => {
                write!(f, "cache version mismatch (found {}, expected {})", found, expected)
            }
            Self::Corrupt(msg) => write!(f, "corrupt cache: {}", msg),
            Self::Io(e) => write!(f, "cache I/O error: {}", e),
        }
    }
}

impl std::error::Error for CacheError {}

impl From<io::Error> for CacheError {
    fn from(e: io::Error) -> Self {
        Self::Io(e)
    }
}

/// Default on-disk cache path: `%LOCALAPPDATA%\FindIt\index.bin`.
pub fn default_cache_path() -> PathBuf {
    if let Ok(local) = std::env::var("LOCALAPPDATA") {
        if !local.trim().is_empty() {
            return PathBuf::from(local).join("FindIt").join("index.bin");
        }
    }
    std::env::temp_dir().join("FindIt").join("index.bin")
}

/// Save a `FileIndex` atomically to `path` (writes to `.tmp` then renames).
/// Returns the cache file size in bytes.
pub fn save_cache(index: &FileIndex, path: &Path) -> Result<u64, CacheError> {
    if let Some(parent) = path.parent() {
        if !parent.as_os_str().is_empty() {
            fs::create_dir_all(parent)?;
        }
    }

    let tmp_path = path.with_extension("bin.tmp");
    {
        let file = File::create(&tmp_path)?;
        let mut w = BufWriter::with_capacity(256 * 1024, file);

        w.write_all(CACHE_MAGIC)?;
        w.write_all(&CACHE_VERSION.to_le_bytes())?;

        let saved_at = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map(|d| d.as_secs() as i64)
            .unwrap_or(0);
        w.write_all(&saved_at.to_le_bytes())?;

        // Stats
        w.write_all(&(index.stats.files as u64).to_le_bytes())?;
        w.write_all(&(index.stats.dirs as u64).to_le_bytes())?;
        w.write_all(&(index.stats.errors as u64).to_le_bytes())?;
        w.write_all(&(index.stats.skipped_reparse as u64).to_le_bytes())?;
        w.write_all(&(index.stats.excluded_dirs as u64).to_le_bytes())?;
        w.write_all(&[index.stats.method.to_u8()])?;

        // Roots
        w.write_all(&(index.roots.len() as u32).to_le_bytes())?;
        for r in &index.roots {
            let b = r.as_bytes();
            w.write_all(&(b.len() as u32).to_le_bytes())?;
            w.write_all(b)?;
        }

        // DirNodes
        w.write_all(&(index.dirs.len() as u32).to_le_bytes())?;
        for d in &index.dirs {
            w.write_all(&d.parent.to_le_bytes())?;
            let b = d.name.as_bytes();
            let len = b.len().min(u16::MAX as usize) as u16;
            w.write_all(&len.to_le_bytes())?;
            w.write_all(&b[..len as usize])?;
        }

        // Entries
        w.write_all(&(index.entries.len() as u32).to_le_bytes())?;
        for e in &index.entries {
            w.write_all(&e.parent.to_le_bytes())?;
            let b = e.name.as_bytes();
            let len = b.len().min(u16::MAX as usize) as u16;
            w.write_all(&len.to_le_bytes())?;
            w.write_all(&b[..len as usize])?;
            w.write_all(&e.size.to_le_bytes())?;
            w.write_all(&e.modified.to_le_bytes())?;
            w.write_all(&e.created.to_le_bytes())?;
            w.write_all(&[e.flags])?;
        }

        w.flush()?;
    }

    // Atomic-style replace on Windows: rename directly, falling back to remove + rename.
    if fs::rename(&tmp_path, path).is_err() {
        let _ = fs::remove_file(path);
        fs::rename(&tmp_path, path)?;
    }

    let bytes = fs::metadata(path).map(|m| m.len()).unwrap_or(0);
    Ok(bytes)
}

fn read_exact_u8<R: Read>(r: &mut R) -> Result<u8, CacheError> {
    let mut b = [0u8; 1];
    r.read_exact(&mut b)?;
    Ok(b[0])
}

fn read_exact_u16<R: Read>(r: &mut R) -> Result<u16, CacheError> {
    let mut b = [0u8; 2];
    r.read_exact(&mut b)?;
    Ok(u16::from_le_bytes(b))
}

fn read_exact_u32<R: Read>(r: &mut R) -> Result<u32, CacheError> {
    let mut b = [0u8; 4];
    r.read_exact(&mut b)?;
    Ok(u32::from_le_bytes(b))
}

fn read_exact_u64<R: Read>(r: &mut R) -> Result<u64, CacheError> {
    let mut b = [0u8; 8];
    r.read_exact(&mut b)?;
    Ok(u64::from_le_bytes(b))
}

fn read_exact_i64<R: Read>(r: &mut R) -> Result<i64, CacheError> {
    let mut b = [0u8; 8];
    r.read_exact(&mut b)?;
    Ok(i64::from_le_bytes(b))
}

/// Load a `FileIndex` from an on-disk binary cache file.
pub fn load_cache(path: &Path) -> Result<FileIndex, CacheError> {
    let start = Instant::now();
    let file = File::open(path)?;
    let mut r = BufReader::with_capacity(256 * 1024, file);

    let mut magic = [0u8; 4];
    r.read_exact(&mut magic)?;
    if &magic != CACHE_MAGIC {
        return Err(CacheError::InvalidMagic);
    }

    let version = read_exact_u32(&mut r)?;
    if version != CACHE_VERSION {
        return Err(CacheError::VersionMismatch {
            found: version,
            expected: CACHE_VERSION,
        });
    }

    let _saved_at = read_exact_i64(&mut r)?;

    let files = read_exact_u64(&mut r)? as usize;
    let dirs_stat = read_exact_u64(&mut r)? as usize;
    let errors = read_exact_u64(&mut r)? as usize;
    let skipped_reparse = read_exact_u64(&mut r)? as usize;
    let excluded_dirs = read_exact_u64(&mut r)? as usize;
    let _orig_method = IndexMethod::from_u8(read_exact_u8(&mut r)?);

    let roots_len = read_exact_u32(&mut r)? as usize;
    if roots_len > 1024 {
        return Err(CacheError::Corrupt("unreasonable roots count"));
    }
    let mut roots = Vec::with_capacity(roots_len);
    for _ in 0..roots_len {
        let len = read_exact_u32(&mut r)? as usize;
        if len > 65_536 {
            return Err(CacheError::Corrupt("unreasonable root path length"));
        }
        let mut buf = vec![0u8; len];
        r.read_exact(&mut buf)?;
        let s = String::from_utf8(buf).map_err(|_| CacheError::Corrupt("invalid utf8 in root"))?;
        roots.push(s);
    }

    let dirs_len = read_exact_u32(&mut r)? as usize;
    let mut dirs = Vec::with_capacity(dirs_len);
    let mut str_buf: Vec<u8> = Vec::with_capacity(256);
    for _ in 0..dirs_len {
        let parent = read_exact_u32(&mut r)?;
        let name_len = read_exact_u16(&mut r)? as usize;
        str_buf.resize(name_len, 0);
        r.read_exact(&mut str_buf)?;
        let name = std::str::from_utf8(&str_buf)
            .map_err(|_| CacheError::Corrupt("invalid utf8 in dir name"))?
            .to_string();
        dirs.push(DirNode {
            parent,
            name: name.into_boxed_str(),
        });
    }

    let entries_len = read_exact_u32(&mut r)? as usize;
    let mut entries = Vec::with_capacity(entries_len);
    for _ in 0..entries_len {
        let parent = read_exact_u32(&mut r)?;
        let name_len = read_exact_u16(&mut r)? as usize;
        str_buf.resize(name_len, 0);
        r.read_exact(&mut str_buf)?;
        let name = std::str::from_utf8(&str_buf)
            .map_err(|_| CacheError::Corrupt("invalid utf8 in entry name"))?
            .to_string();
        let size = read_exact_u64(&mut r)?;
        let modified = read_exact_i64(&mut r)?;
        let created = read_exact_i64(&mut r)?;
        let flags = read_exact_u8(&mut r)?;
        let is_dir = (flags & FLAG_IS_DIR) != 0;
        let has_meta = (flags & FLAG_HAS_META) != 0;
        entries.push(FileEntry::new(
            parent, name, size, modified, created, is_dir, has_meta,
        ));
    }

    Ok(FileIndex {
        dirs,
        entries,
        roots,
        stats: IndexStats {
            files,
            dirs: dirs_stat,
            errors,
            skipped_reparse,
            excluded_dirs,
            duration: start.elapsed(),
            cancelled: false,
            method: IndexMethod::Cache,
        },
    })
}

/// Check whether a cached index's roots match the requested `roots`.
pub fn roots_match(cached_roots: &[String], requested_roots: &[PathBuf]) -> bool {
    if requested_roots.is_empty() {
        return !cached_roots.is_empty();
    }
    if cached_roots.len() != requested_roots.len() {
        return false;
    }
    let norm = |s: &str| {
        s.trim()
            .replace('/', "\\")
            .trim_end_matches('\\')
            .to_lowercase()
    };
    let mut a: Vec<String> = cached_roots.iter().map(|s| norm(s)).collect();
    let mut b: Vec<String> = requested_roots
        .iter()
        .map(|p| norm(&p.to_string_lossy()))
        .collect();
    a.sort();
    b.sort();
    a == b
}
