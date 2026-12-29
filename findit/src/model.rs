use std::time::Duration;

/// Sentinel parent ID indicating a root directory (no parent).
pub const ROOT_PARENT: u32 = u32::MAX;

/// Bit flags stored on each `FileEntry`.
pub const FLAG_IS_DIR: u8 = 0x01;
pub const FLAG_HAS_META: u8 = 0x02;

/// A node in the interned directory tree.
/// Full directory paths are reconstructed lazily by walking `parent` up to `ROOT_PARENT`.
#[derive(Debug, Clone)]
pub struct DirNode {
    pub parent: u32,
    pub name: Box<str>,
}

/// A compact indexed file or directory entry.
/// Stores only its filename and `parent` directory ID rather than repeating the full path prefix.
#[derive(Debug, Clone)]
pub struct FileEntry {
    pub parent: u32,
    pub name: Box<str>,
    /// Populated only when `name` contains uppercase or non-ASCII chars; otherwise `name` is already lowercase.
    name_lower_override: Option<Box<str>>,
    pub size: u64,
    pub modified: i64,
    pub created: i64,
    pub flags: u8,
}

impl FileEntry {
    /// Construct a new compact entry with its parent directory ID and filename.
    pub fn new(
        parent: u32,
        name: String,
        size: u64,
        modified: i64,
        created: i64,
        is_dir: bool,
        has_meta: bool,
    ) -> Self {
        let needs_lower = !name.is_ascii() || name.bytes().any(|b| b.is_ascii_uppercase());
        let name_lower_override = if needs_lower {
            Some(name.to_lowercase().into_boxed_str())
        } else {
            None
        };
        let mut flags = 0u8;
        if is_dir {
            flags |= FLAG_IS_DIR;
        }
        if has_meta {
            flags |= FLAG_HAS_META;
        }
        Self {
            parent,
            name: name.into_boxed_str(),
            name_lower_override,
            size,
            modified,
            created,
            flags,
        }
    }

    /// The file or directory name (final path component).
    #[inline]
    pub fn name(&self) -> &str {
        &self.name
    }

    /// Pre-lowercased filename for fast case-insensitive matching.
    #[inline]
    pub fn name_lower(&self) -> &str {
        match &self.name_lower_override {
            Some(s) => s,
            None => &self.name,
        }
    }

    #[inline]
    pub fn is_dir(&self) -> bool {
        (self.flags & FLAG_IS_DIR) != 0
    }

    /// True if size/modified/created metadata was populated during indexing (false for fast MFT entries).
    #[inline]
    pub fn has_meta(&self) -> bool {
        (self.flags & FLAG_HAS_META) != 0
    }

    /// Lowercase file extension without leading dot, if any.
    pub fn ext_lower(&self) -> &str {
        if self.is_dir() {
            return "";
        }
        let nl = self.name_lower();
        match nl.rfind('.') {
            Some(pos) if pos > 0 && pos + 1 < nl.len() => &nl[pos + 1..],
            _ => "",
        }
    }
}

/// How an index was built.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum IndexMethod {
    #[default]
    Walk,
    Mft,
    Mixed,
    Cache,
}

impl IndexMethod {
    pub fn as_str(&self) -> &'static str {
        match self {
            Self::Walk => "walk",
            Self::Mft => "mft",
            Self::Mixed => "mixed",
            Self::Cache => "cache",
        }
    }

    pub fn to_u8(self) -> u8 {
        match self {
            Self::Walk => 0,
            Self::Mft => 1,
            Self::Mixed => 2,
            Self::Cache => 3,
        }
    }

    pub fn from_u8(v: u8) -> Self {
        match v {
            1 => Self::Mft,
            2 => Self::Mixed,
            3 => Self::Cache,
            _ => Self::Walk,
        }
    }
}

/// Statistics collected while building an index.
#[derive(Debug, Clone, Default)]
pub struct IndexStats {
    pub files: usize,
    pub dirs: usize,
    pub errors: usize,
    pub skipped_reparse: usize,
    pub excluded_dirs: usize,
    pub duration: Duration,
    pub cancelled: bool,
    pub method: IndexMethod,
}

/// Progress snapshot emitted during indexing.
#[derive(Debug, Clone)]
pub struct IndexProgress {
    pub files: usize,
    pub dirs: usize,
    pub errors: usize,
}

/// Compact in-memory file index with parent-path interning.
#[derive(Debug, Default)]
pub struct FileIndex {
    pub dirs: Vec<DirNode>,
    pub entries: Vec<FileEntry>,
    pub roots: Vec<String>,
    pub stats: IndexStats,
}

impl FileIndex {
    pub fn len(&self) -> usize {
        self.entries.len()
    }

    pub fn is_empty(&self) -> bool {
        self.entries.is_empty()
    }

    /// Intern a directory node and return its ID.
    pub fn push_dir(&mut self, parent: u32, name: String) -> u32 {
        let id = self.dirs.len() as u32;
        self.dirs.push(DirNode {
            parent,
            name: name.into_boxed_str(),
        });
        id
    }

    /// Helper to add a standalone entry by full path (interning parent segments on the fly).
    /// Convenient for tests and small manual indexes.
    pub fn insert_full_path(
        &mut self,
        full_path: &str,
        size: u64,
        modified: i64,
        created: i64,
        is_dir: bool,
    ) {
        let trimmed = full_path.trim_end_matches(['\\', '/']);
        let (parent_str, name_str) = match trimmed.rfind(['\\', '/']) {
            Some(pos) => (&trimmed[..pos], &trimmed[pos + 1..]),
            None => ("", trimmed),
        };
        let parent_id = if parent_str.is_empty() {
            ROOT_PARENT
        } else {
            self.intern_dir_path(parent_str)
        };
        self.entries.push(FileEntry::new(
            parent_id,
            name_str.to_string(),
            size,
            modified,
            created,
            is_dir,
            true,
        ));
    }

    fn intern_dir_path(&mut self, dir_path: &str) -> u32 {
        // Normalize drive root like "C:" -> "C:\\"
        let normalized = if dir_path.len() == 2
            && dir_path.as_bytes()[1] == b':'
            && dir_path.as_bytes()[0].is_ascii_alphabetic()
        {
            format!("{}\\", dir_path)
        } else {
            dir_path.to_string()
        };

        // Split into root + segments
        let mut segments: Vec<&str> = Vec::new();
        let bytes = normalized.as_bytes();
        let mut rest = normalized.as_str();
        if bytes.len() >= 3 && bytes[1] == b':' && (bytes[2] == b'\\' || bytes[2] == b'/') {
            segments.push(&normalized[..3]);
            rest = &normalized[3..];
        }
        for part in rest.split(['\\', '/']) {
            if !part.is_empty() {
                segments.push(part);
            }
        }

        let mut parent = ROOT_PARENT;
        for seg in segments {
            let existing = self
                .dirs
                .iter()
                .position(|d| d.parent == parent && d.name.eq_ignore_ascii_case(seg));
            parent = match existing {
                Some(idx) => idx as u32,
                None => self.push_dir(parent, seg.to_string()),
            };
        }
        parent
    }

    /// Reconstruct the full path of an interned directory node.
    pub fn resolve_dir_path(&self, dir_id: u32) -> String {
        if dir_id == ROOT_PARENT || (dir_id as usize) >= self.dirs.len() {
            return String::new();
        }
        let mut parts: Vec<&str> = Vec::with_capacity(8);
        let mut cur = dir_id;
        let mut guard = 0usize;
        while cur != ROOT_PARENT && (cur as usize) < self.dirs.len() && guard < 128 {
            let node = &self.dirs[cur as usize];
            parts.push(&node.name);
            cur = node.parent;
            guard += 1;
        }
        parts.reverse();
        join_parts(&parts)
    }

    /// Reconstruct the full path of an indexed entry lazily.
    pub fn resolve_path(&self, entry: &FileEntry) -> String {
        let dir = self.resolve_dir_path(entry.parent);
        if dir.is_empty() {
            return entry.name.to_string();
        }
        if dir.ends_with('\\') || dir.ends_with('/') {
            let mut s = String::with_capacity(dir.len() + entry.name.len());
            s.push_str(&dir);
            s.push_str(&entry.name);
            s
        } else {
            let mut s = String::with_capacity(dir.len() + 1 + entry.name.len());
            s.push_str(&dir);
            s.push('\\');
            s.push_str(&entry.name);
            s
        }
    }

    /// Directory depth (zero allocations).
    pub fn entry_depth(&self, entry: &FileEntry) -> usize {
        let mut depth = 1usize;
        let mut cur = entry.parent;
        let mut guard = 0usize;
        while cur != ROOT_PARENT && (cur as usize) < self.dirs.len() && guard < 128 {
            depth += 1;
            cur = self.dirs[cur as usize].parent;
            guard += 1;
        }
        depth
    }

    /// Precompute a boolean mask over `self.dirs` indicating which directories fall inside `scope_lower`.
    pub fn compute_scope_mask(&self, scope_lower: &str) -> Vec<bool> {
        let mut mask = vec![false; self.dirs.len()];
        for (i, _) in self.dirs.iter().enumerate() {
            let p = self.resolve_dir_path(i as u32).replace('/', "\\").to_lowercase();
            if p.starts_with(scope_lower)
                && (p.len() == scope_lower.len()
                    || scope_lower.ends_with('\\')
                    || matches!(p.as_bytes().get(scope_lower.len()), Some(b'\\')))
            {
                mask[i] = true;
            }
        }
        mask
    }
}

fn join_parts(parts: &[&str]) -> String {
    if parts.is_empty() {
        return String::new();
    }
    let total_len: usize = parts.iter().map(|p| p.len() + 1).sum();
    let mut out = String::with_capacity(total_len);
    for (i, part) in parts.iter().enumerate() {
        if i > 0 && !out.ends_with('\\') && !out.ends_with('/') {
            out.push('\\');
        }
        out.push_str(part);
    }
    out
}

/// Field used to sort search results.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum SortField {
    #[default]
    Relevance,
    Name,
    Path,
    Size,
    Modified,
    Created,
    Extension,
}

impl SortField {
    pub fn parse(s: &str) -> Option<Self> {
        match s.trim().to_ascii_lowercase().as_str() {
            "relevance" | "rel" | "score" => Some(Self::Relevance),
            "name" => Some(Self::Name),
            "path" => Some(Self::Path),
            "size" => Some(Self::Size),
            "modified" | "date" | "dm" => Some(Self::Modified),
            "created" | "dc" => Some(Self::Created),
            "ext" | "extension" | "type" => Some(Self::Extension),
            _ => None,
        }
    }

    pub fn as_str(&self) -> &'static str {
        match self {
            Self::Relevance => "relevance",
            Self::Name => "name",
            Self::Path => "path",
            Self::Size => "size",
            Self::Modified => "modified",
            Self::Created => "created",
            Self::Extension => "extension",
        }
    }
}

/// Sort direction.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum SortOrder {
    Ascending,
    #[default]
    Descending,
}

impl SortOrder {
    pub fn parse(s: &str) -> Option<Self> {
        match s.trim().to_ascii_lowercase().as_str() {
            "asc" | "ascending" | "up" => Some(Self::Ascending),
            "desc" | "descending" | "down" => Some(Self::Descending),
            _ => None,
        }
    }

    pub fn as_str(&self) -> &'static str {
        match self {
            Self::Ascending => "asc",
            Self::Descending => "desc",
        }
    }
}
