use crate::indexer::system_time_to_unix;
use crate::model::{FileEntry, FileIndex, SortField, SortOrder, ROOT_PARENT};
use crate::query::Query;
use std::cmp::Ordering;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

/// Options controlling a search execution.
#[derive(Debug, Clone)]
pub struct SearchOptions {
    /// Optional root folder scope (e.g. `C:\\Projects\\App`). Only entries inside this path match.
    pub scope: Option<String>,
    /// Field to sort by.
    pub sort: SortField,
    /// Ascending or descending.
    pub order: SortOrder,
    /// Maximum number of hits to return (0 = unlimited).
    pub limit: usize,
    /// Whether directories may appear in results.
    pub include_dirs: bool,
}

impl Default for SearchOptions {
    fn default() -> Self {
        Self {
            scope: None,
            sort: SortField::Relevance,
            order: SortOrder::Descending,
            limit: 200,
            include_dirs: true,
        }
    }
}

/// A single search hit with its lazily resolved full path and metadata.
#[derive(Debug, Clone)]
pub struct SearchHit<'a> {
    pub entry: &'a FileEntry,
    pub path: String,
    pub size: u64,
    pub modified: i64,
    pub created: i64,
    pub score: f64,
}

/// Output of executing a search against a `FileIndex`.
#[derive(Debug)]
pub struct SearchResults<'a> {
    pub hits: Vec<SearchHit<'a>>,
    pub total_matched: usize,
    pub truncated: bool,
    pub duration: Duration,
}

/// Execute `query` against `index` with `opts`.
pub fn search<'a>(
    index: &'a FileIndex,
    query: &Query,
    opts: &SearchOptions,
) -> SearchResults<'a> {
    let start = Instant::now();
    let now_unix = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs() as i64)
        .unwrap_or(0);

    // Precompute O(dirs) scope bitmask so per-entry scope check is an O(1) lookup.
    let scope_mask: Option<Vec<bool>> = opts
        .scope
        .as_deref()
        .and_then(normalize_scope)
        .map(|s| index.compute_scope_mask(&s));

    // Match without allocating full path strings yet.
    let mut matched: Vec<(&'a FileEntry, f64)> = Vec::new();
    for entry in &index.entries {
        if !opts.include_dirs && entry.is_dir() {
            continue;
        }
        if let Some(ref mask) = scope_mask {
            if entry.parent == ROOT_PARENT
                || !mask.get(entry.parent as usize).copied().unwrap_or(false)
            {
                continue;
            }
        }
        if query.matches(index, entry) {
            let depth = index.entry_depth(entry);
            let score = score_entry(entry, depth, &query.positive_terms, now_unix);
            matched.push((entry, score));
        }
    }

    let total_matched = matched.len();

    // Sort before reconstructing full paths (unless sorting by Path).
    if opts.sort != SortField::Path {
        sort_raw(&mut matched, opts.sort, opts.order);
    }

    let truncated = opts.limit > 0 && matched.len() > opts.limit;

    // If sorting by Path, we need paths before truncating; otherwise truncate first to avoid wasted work!
    if opts.sort != SortField::Path && truncated {
        matched.truncate(opts.limit);
    }

    let mut hits: Vec<SearchHit<'a>> = matched
        .into_iter()
        .map(|(entry, score)| {
            let path = index.resolve_path(entry);
            let (size, modified, created) = if entry.has_meta() {
                (entry.size, entry.modified, entry.created)
            } else {
                // Lazy metadata fetch for MFT entries on the final result set.
                match std::fs::metadata(&path) {
                    Ok(m) => (
                        if entry.is_dir() { 0 } else { m.len() },
                        system_time_to_unix(m.modified()),
                        system_time_to_unix(m.created()),
                    ),
                    Err(_) => (0, 0, 0),
                }
            };
            SearchHit {
                entry,
                path,
                size,
                modified,
                created,
                score,
            }
        })
        .collect();

    if opts.sort == SortField::Path {
        hits.sort_by(|a, b| {
            let primary = a.path.to_lowercase().cmp(&b.path.to_lowercase());
            let ordered = match opts.order {
                SortOrder::Ascending => primary,
                SortOrder::Descending => primary.reverse(),
            };
            ordered.then_with(|| a.entry.name_lower().cmp(b.entry.name_lower()))
        });
        if truncated {
            hits.truncate(opts.limit);
        }
    }

    SearchResults {
        hits,
        total_matched,
        truncated,
        duration: start.elapsed(),
    }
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

/// Compute a finite, well-behaved relevance score.
/// Name matches always outrank path-only matches; 0-byte files never produce -inf or NaN.
pub fn score_entry(entry: &FileEntry, depth: usize, terms: &[String], now_unix: i64) -> f64 {
    let mut score = 0.0f64;

    if terms.is_empty() {
        score += 10.0;
    } else {
        let name = entry.name_lower();
        let stem = match name.rfind('.') {
            Some(pos) if pos > 0 && !entry.is_dir() => &name[..pos],
            _ => name,
        };

        for term in terms {
            if term.is_empty() {
                continue;
            }
            if name == term {
                score += 1000.0;
            } else if stem == term {
                score += 850.0;
            } else if name.starts_with(term.as_str()) {
                score += 500.0;
            } else if let Some(pos) = name.find(term.as_str()) {
                let boundary = pos == 0
                    || matches!(
                        name.as_bytes()[pos - 1],
                        b'_' | b'-' | b'.' | b' ' | b'(' | b'['
                    );
                score += if boundary { 300.0 } else { 150.0 };
            } else {
                score += 40.0;
            }
        }
    }

    let name_len = entry.name_lower().len().min(200) as f64;
    score += (200.0 - name_len) * 0.1;

    let d = depth.min(20) as f64;
    score += (20.0 - d) * 0.5;

    if entry.modified > 0 && now_unix > 0 {
        let age_days = ((now_unix - entry.modified).max(0) as f64) / 86_400.0;
        score += 15.0 / (1.0 + age_days / 30.0);
    }

    debug_assert!(score.is_finite());
    score
}

fn sort_raw(matched: &mut [(&FileEntry, f64)], field: SortField, order: SortOrder) {
    matched.sort_by(|a, b| {
        let primary = match field {
            SortField::Relevance => a.1.partial_cmp(&b.1).unwrap_or(Ordering::Equal),
            SortField::Name => a.0.name_lower().cmp(b.0.name_lower()),
            SortField::Path => Ordering::Equal, // handled after path resolution
            SortField::Size => a.0.size.cmp(&b.0.size),
            SortField::Modified => a.0.modified.cmp(&b.0.modified),
            SortField::Created => a.0.created.cmp(&b.0.created),
            SortField::Extension => a.0.ext_lower().cmp(b.0.ext_lower()),
        };

        let ordered = match order {
            SortOrder::Ascending => primary,
            SortOrder::Descending => primary.reverse(),
        };

        ordered
            .then_with(|| a.0.name_lower().cmp(b.0.name_lower()))
            .then_with(|| a.0.parent.cmp(&b.0.parent))
    });
}
