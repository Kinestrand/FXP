use crate::cache::{load_cache, save_cache};
use crate::indexer::{build_index, IndexOptions};
use crate::model::{FileIndex, IndexProgress, SortField, SortOrder};
use crate::query::parse_query;
use crate::search::{search, SearchOptions};
use std::collections::HashMap;
use std::io::{BufRead, Write};
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, RwLock};
use std::thread;

/// Options for running the JSON-lines sidecar server.
#[derive(Debug, Clone)]
pub struct ServerOptions {
    pub initial_roots: Vec<PathBuf>,
    pub auto_index: bool,
    pub cache_path: Option<PathBuf>,
    pub use_default_excludes: bool,
    pub excludes: Vec<String>,
    pub prefer_mft: bool,
}

impl Default for ServerOptions {
    fn default() -> Self {
        Self {
            initial_roots: Vec::new(),
            auto_index: true,
            cache_path: None,
            use_default_excludes: true,
            excludes: Vec::new(),
            prefer_mft: true,
        }
    }
}

/// Escape a string for JSON output (without surrounding quotes).
pub fn json_escape(s: &str) -> String {
    let mut out = String::with_capacity(s.len() + 8);
    for c in s.chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\x08' => out.push_str("\\b"),
            '\x0c' => out.push_str("\\f"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => {
                out.push_str(&format!("\\u{:04x}", c as u32));
            }
            c => out.push(c),
        }
    }
    out
}

/// Minimal std-only JSON value for parsing sidecar requests.
#[derive(Debug, Clone, PartialEq)]
pub enum JsonValue {
    Null,
    Bool(bool),
    Number(f64),
    Str(String),
    Array(Vec<JsonValue>),
    Object(HashMap<String, JsonValue>),
}

impl JsonValue {
    pub fn as_str(&self) -> Option<&str> {
        match self {
            JsonValue::Str(s) => Some(s.as_str()),
            _ => None,
        }
    }

    pub fn as_u64(&self) -> Option<u64> {
        match self {
            JsonValue::Number(n) if *n >= 0.0 && n.is_finite() => Some(*n as u64),
            _ => None,
        }
    }

    pub fn as_bool(&self) -> Option<bool> {
        match self {
            JsonValue::Bool(b) => Some(*b),
            _ => None,
        }
    }

    pub fn as_array(&self) -> Option<&[JsonValue]> {
        match self {
            JsonValue::Array(a) => Some(a.as_slice()),
            _ => None,
        }
    }

    pub fn as_object(&self) -> Option<&HashMap<String, JsonValue>> {
        match self {
            JsonValue::Object(m) => Some(m),
            _ => None,
        }
    }
}

struct JsonParser<'a> {
    bytes: &'a [u8],
    pos: usize,
}

impl<'a> JsonParser<'a> {
    fn new(input: &'a str) -> Self {
        Self {
            bytes: input.as_bytes(),
            pos: 0,
        }
    }

    fn skip_ws(&mut self) {
        while self.pos < self.bytes.len() && self.bytes[self.pos].is_ascii_whitespace() {
            self.pos += 1;
        }
    }

    fn peek(&mut self) -> Option<u8> {
        self.skip_ws();
        self.bytes.get(self.pos).copied()
    }

    fn parse_value(&mut self) -> Result<JsonValue, String> {
        match self.peek() {
            Some(b'{') => self.parse_object(),
            Some(b'[') => self.parse_array(),
            Some(b'"') => self.parse_string().map(JsonValue::Str),
            Some(b't') => self.parse_literal(b"true", JsonValue::Bool(true)),
            Some(b'f') => self.parse_literal(b"false", JsonValue::Bool(false)),
            Some(b'n') => self.parse_literal(b"null", JsonValue::Null),
            Some(b'-') | Some(b'0'..=b'9') => self.parse_number(),
            Some(c) => Err(format!("unexpected byte '{}' at {}", c as char, self.pos)),
            None => Err("unexpected end of JSON".to_string()),
        }
    }

    fn parse_literal(&mut self, lit: &[u8], val: JsonValue) -> Result<JsonValue, String> {
        self.skip_ws();
        if self.bytes[self.pos..].starts_with(lit) {
            self.pos += lit.len();
            Ok(val)
        } else {
            Err(format!("invalid literal at {}", self.pos))
        }
    }

    fn parse_string(&mut self) -> Result<String, String> {
        self.skip_ws();
        if self.bytes.get(self.pos) != Some(&b'"') {
            return Err(format!("expected double-quote at {}", self.pos));
        }
        self.pos += 1;
        let mut out = String::new();
        while self.pos < self.bytes.len() {
            let b = self.bytes[self.pos];
            if b == b'"' {
                self.pos += 1;
                return Ok(out);
            }
            if b == b'\\' {
                self.pos += 1;
                if self.pos >= self.bytes.len() {
                    return Err("unterminated escape".to_string());
                }
                let esc = self.bytes[self.pos];
                self.pos += 1;
                match esc {
                    b'"' => out.push('"'),
                    b'\\' => out.push('\\'),
                    b'/' => out.push('/'),
                    b'b' => out.push('\x08'),
                    b'f' => out.push('\x0c'),
                    b'n' => out.push('\n'),
                    b'r' => out.push('\r'),
                    b't' => out.push('\t'),
                    b'u' => {
                        if self.pos + 4 > self.bytes.len() {
                            return Err("short \\u escape".to_string());
                        }
                        let hex = std::str::from_utf8(&self.bytes[self.pos..self.pos + 4])
                            .map_err(|_| "invalid utf8 in \\u".to_string())?;
                        let code = u32::from_str_radix(hex, 16)
                            .map_err(|_| "invalid hex in \\u".to_string())?;
                        self.pos += 4;
                        if let Some(ch) = char::from_u32(code) {
                            out.push(ch);
                        }
                    }
                    other => return Err(format!("invalid escape \\{}", other as char)),
                }
            } else {
                let rest = std::str::from_utf8(&self.bytes[self.pos..])
                    .map_err(|_| "invalid UTF-8".to_string())?;
                let ch = rest.chars().next().ok_or_else(|| "eof".to_string())?;
                out.push(ch);
                self.pos += ch.len_utf8();
            }
        }
        Err("unterminated string".to_string())
    }

    fn parse_number(&mut self) -> Result<JsonValue, String> {
        self.skip_ws();
        let start = self.pos;
        if self.bytes.get(self.pos) == Some(&b'-') {
            self.pos += 1;
        }
        while self.pos < self.bytes.len()
            && matches!(
                self.bytes[self.pos],
                b'0'..=b'9' | b'.' | b'e' | b'E' | b'+' | b'-'
            )
        {
            self.pos += 1;
        }
        let s = std::str::from_utf8(&self.bytes[start..self.pos])
            .map_err(|_| "invalid number utf8".to_string())?;
        let num: f64 = s.parse().map_err(|_| format!("invalid number '{}'", s))?;
        Ok(JsonValue::Number(num))
    }

    fn parse_array(&mut self) -> Result<JsonValue, String> {
        self.skip_ws();
        self.pos += 1;
        let mut arr = Vec::new();
        if self.peek() == Some(b']') {
            self.pos += 1;
            return Ok(JsonValue::Array(arr));
        }
        loop {
            arr.push(self.parse_value()?);
            match self.peek() {
                Some(b',') => self.pos += 1,
                Some(b']') => {
                    self.pos += 1;
                    return Ok(JsonValue::Array(arr));
                }
                _ => return Err(format!("expected ',' or ']' at {}", self.pos)),
            }
        }
    }

    fn parse_object(&mut self) -> Result<JsonValue, String> {
        self.skip_ws();
        self.pos += 1;
        let mut map = HashMap::new();
        if self.peek() == Some(b'}') {
            self.pos += 1;
            return Ok(JsonValue::Object(map));
        }
        loop {
            let key = self.parse_string()?;
            if self.peek() != Some(b':') {
                return Err(format!("expected ':' at {}", self.pos));
            }
            self.pos += 1;
            let val = self.parse_value()?;
            map.insert(key, val);
            match self.peek() {
                Some(b',') => self.pos += 1,
                Some(b'}') => {
                    self.pos += 1;
                    return Ok(JsonValue::Object(map));
                }
                _ => return Err(format!("expected ',' or '}}' at {}", self.pos)),
            }
        }
    }
}

/// Parse a JSON string into a `JsonValue`.
pub fn parse_json(input: &str) -> Result<JsonValue, String> {
    let mut p = JsonParser::new(input);
    let val = p.parse_value()?;
    p.skip_ws();
    if p.pos != p.bytes.len() {
        return Err(format!("trailing characters at {}", p.pos));
    }
    Ok(val)
}

fn emit_line<W: Write>(out: &Arc<Mutex<W>>, line: &str) {
    if let Ok(mut w) = out.lock() {
        let _ = writeln!(w, "{}", line);
        let _ = w.flush();
    }
}

fn id_field(id: Option<u64>) -> String {
    match id {
        Some(n) => format!("\"id\":{},", n),
        None => String::new(),
    }
}

/// Format search hits as a JSON-lines response object.
pub fn format_results_json(
    id: Option<u64>,
    results: &crate::search::SearchResults<'_>,
) -> String {
    let mut buf = String::with_capacity(256 + results.hits.len() * 140);
    buf.push('{');
    buf.push_str(&id_field(id));
    buf.push_str(&format!(
        "\"type\":\"results\",\"total\":{},\"truncated\":{},\"duration_ms\":{},\"hits\":[",
        results.total_matched,
        results.truncated,
        results.duration.as_millis()
    ));
    for (i, hit) in results.hits.iter().enumerate() {
        if i > 0 {
            buf.push(',');
        }
        buf.push_str(&format!(
            "{{\"path\":\"{}\",\"name\":\"{}\",\"size\":{},\"modified\":{},\"created\":{},\"is_dir\":{},\"score\":{:.2}}}",
            json_escape(&hit.path),
            json_escape(hit.entry.name()),
            hit.size,
            hit.modified,
            hit.created,
            hit.entry.is_dir(),
            hit.score
        ));
    }
    buf.push_str("]}");
    buf
}

/// Convenience wrapper for running the JSON-lines sidecar server with default exclude/MFT settings.
pub fn run_server<R, W>(
    reader: R,
    writer: W,
    initial_roots: Vec<PathBuf>,
    auto_index: bool,
) where
    R: BufRead,
    W: Write + Send + 'static,
{
    run_server_with_options(
        reader,
        writer,
        ServerOptions {
            initial_roots,
            auto_index,
            ..Default::default()
        },
    );
}

/// Run the JSON-lines sidecar server loop with full `ServerOptions` (cache, excludes, MFT).
pub fn run_server_with_options<R, W>(reader: R, writer: W, srv_opts: ServerOptions)
where
    R: BufRead,
    W: Write + Send + 'static,
{
    let index = Arc::new(RwLock::new(FileIndex::default()));
    let indexing = Arc::new(AtomicBool::new(false));
    let cancel_flag: Arc<Mutex<Option<Arc<AtomicBool>>>> = Arc::new(Mutex::new(None));
    let out = Arc::new(Mutex::new(writer));
    let worker_handle: Arc<Mutex<Option<thread::JoinHandle<()>>>> = Arc::new(Mutex::new(None));
    let dup_cancel: Arc<Mutex<Option<Arc<AtomicBool>>>> = Arc::new(Mutex::new(None));
    let dup_handle: Arc<Mutex<Option<thread::JoinHandle<()>>>> = Arc::new(Mutex::new(None));
    let dup_running = Arc::new(AtomicBool::new(false));

    // If an on-disk cache exists, load it immediately so queries are instant on startup.
    if let Some(ref cp) = srv_opts.cache_path {
        if let Ok(cached) = load_cache(cp) {
            let stats = cached.stats.clone();
            if let Ok(mut guard) = index.write() {
                *guard = cached;
            }
            emit_line(
                &out,
                &format!(
                    "{{\"type\":\"ready\",\"method\":\"cache\",\"files\":{},\"dirs\":{},\"errors\":{},\"excluded_dirs\":{},\"cancelled\":false,\"duration_ms\":{}}}",
                    stats.files,
                    stats.dirs,
                    stats.errors,
                    stats.excluded_dirs,
                    stats.duration.as_millis()
                ),
            );
        }
    }

    let start_index = |req_id: Option<u64>,
                       opts: IndexOptions,
                       cache_path: Option<PathBuf>,
                       index: &Arc<RwLock<FileIndex>>,
                       indexing: &Arc<AtomicBool>,
                       cancel_flag: &Arc<Mutex<Option<Arc<AtomicBool>>>>,
                       out: &Arc<Mutex<W>>,
                       worker_handle: &Arc<Mutex<Option<thread::JoinHandle<()>>>>| {
        if let Ok(mut cf) = cancel_flag.lock() {
            if let Some(prev) = cf.take() {
                prev.store(true, Ordering::Relaxed);
            }
        }
        let prev_h = worker_handle.lock().ok().and_then(|mut wh| wh.take());
        if let Some(h) = prev_h {
            let _ = h.join();
        }

        let token = Arc::new(AtomicBool::new(false));
        if let Ok(mut cf) = cancel_flag.lock() {
            *cf = Some(Arc::clone(&token));
        }
        indexing.store(true, Ordering::Relaxed);

        let index_c = Arc::clone(index);
        let indexing_c = Arc::clone(indexing);
        let out_c = Arc::clone(out);
        let out_prog = Arc::clone(out);

        let h = thread::spawn(move || {
            let built = build_index(
                &opts,
                Some(move |p: IndexProgress| {
                    emit_line(
                        &out_prog,
                        &format!(
                            "{{\"type\":\"progress\",\"files\":{},\"dirs\":{},\"errors\":{}}}",
                            p.files, p.dirs, p.errors
                        ),
                    );
                }),
                Some(token),
            );
            let stats = built.stats.clone();
            if !stats.cancelled {
                if let Some(ref cp) = cache_path {
                    let _ = save_cache(&built, cp);
                }
                if let Ok(mut guard) = index_c.write() {
                    *guard = built;
                }
            }
            indexing_c.store(false, Ordering::Relaxed);
            emit_line(
                &out_c,
                &format!(
                    "{{{}\"type\":\"ready\",\"method\":\"{}\",\"files\":{},\"dirs\":{},\"errors\":{},\"excluded_dirs\":{},\"cancelled\":{},\"duration_ms\":{}}}",
                    id_field(req_id),
                    stats.method.as_str(),
                    stats.files,
                    stats.dirs,
                    stats.errors,
                    stats.excluded_dirs,
                    stats.cancelled,
                    stats.duration.as_millis()
                ),
            );
        });

        if let Ok(mut wh) = worker_handle.lock() {
            *wh = Some(h);
        }
    };

    if srv_opts.auto_index {
        let opts = IndexOptions {
            roots: srv_opts.initial_roots.clone(),
            use_default_excludes: srv_opts.use_default_excludes,
            excludes: srv_opts.excludes.clone(),
            prefer_mft: srv_opts.prefer_mft,
            ..Default::default()
        };
        start_index(
            None,
            opts,
            srv_opts.cache_path.clone(),
            &index,
            &indexing,
            &cancel_flag,
            &out,
            &worker_handle,
        );
    }

    for line_res in reader.lines() {
        let line = match line_res {
            Ok(l) => l,
            Err(_) => break,
        };
        let trimmed = line.trim();
        if trimmed.is_empty() {
            continue;
        }
        let val = match parse_json(trimmed) {
            Ok(v) => v,
            Err(e) => {
                emit_line(
                    &out,
                    &format!("{{\"type\":\"error\",\"message\":\"{}\"}}", json_escape(&e)),
                );
                continue;
            }
        };
        let obj = match val.as_object() {
            Some(m) => m,
            None => {
                emit_line(
                    &out,
                    "{\"type\":\"error\",\"message\":\"request must be a JSON object\"}",
                );
                continue;
            }
        };
        let req_id = obj.get("id").and_then(JsonValue::as_u64);
        let cmd = match obj.get("cmd").and_then(JsonValue::as_str) {
            Some(c) => c,
            None => {
                emit_line(
                    &out,
                    &format!(
                        "{{{}\"type\":\"error\",\"message\":\"missing cmd field\"}}",
                        id_field(req_id)
                    ),
                );
                continue;
            }
        };

        match cmd {
            "index" => {
                let roots: Vec<PathBuf> = obj
                    .get("roots")
                    .and_then(JsonValue::as_array)
                    .map(|arr| {
                        arr.iter()
                            .filter_map(JsonValue::as_str)
                            .map(PathBuf::from)
                            .collect()
                    })
                    .unwrap_or_else(|| srv_opts.initial_roots.clone());
                let include_dirs = obj
                    .get("include_dirs")
                    .and_then(JsonValue::as_bool)
                    .unwrap_or(true);
                let threads = obj
                    .get("threads")
                    .and_then(JsonValue::as_u64)
                    .unwrap_or(0) as usize;
                let use_default_excludes = obj
                    .get("use_default_excludes")
                    .and_then(JsonValue::as_bool)
                    .unwrap_or(srv_opts.use_default_excludes);
                let excludes: Vec<String> = obj
                    .get("excludes")
                    .and_then(JsonValue::as_array)
                    .map(|arr| {
                        arr.iter()
                            .filter_map(JsonValue::as_str)
                            .map(|s| s.to_string())
                            .collect()
                    })
                    .unwrap_or_else(|| srv_opts.excludes.clone());
                let prefer_mft = obj
                    .get("prefer_mft")
                    .and_then(JsonValue::as_bool)
                    .unwrap_or(srv_opts.prefer_mft);

                let opts = IndexOptions {
                    roots,
                    threads,
                    include_dirs,
                    skip_reparse_points: true,
                    progress_interval: 25_000,
                    use_default_excludes,
                    excludes,
                    prefer_mft,
                };
                start_index(
                    req_id,
                    opts,
                    srv_opts.cache_path.clone(),
                    &index,
                    &indexing,
                    &cancel_flag,
                    &out,
                    &worker_handle,
                );
            }
            "query" => {
                let q_str = obj
                    .get("query")
                    .and_then(JsonValue::as_str)
                    .unwrap_or("");
                let scope = obj
                    .get("scope")
                    .and_then(JsonValue::as_str)
                    .map(|s| s.to_string());
                let limit = obj
                    .get("limit")
                    .and_then(JsonValue::as_u64)
                    .unwrap_or(200) as usize;
                let sort = obj
                    .get("sort")
                    .and_then(JsonValue::as_str)
                    .and_then(SortField::parse)
                    .unwrap_or(SortField::Relevance);
                let order = obj
                    .get("order")
                    .and_then(JsonValue::as_str)
                    .and_then(SortOrder::parse)
                    .unwrap_or(SortOrder::Descending);
                let include_dirs = obj
                    .get("include_dirs")
                    .and_then(JsonValue::as_bool)
                    .unwrap_or(true);

                let q = parse_query(q_str);
                let opts = SearchOptions {
                    scope,
                    sort,
                    order,
                    limit,
                    include_dirs,
                };
                if let Ok(guard) = index.read() {
                    let res = search(&guard, &q, &opts);
                    emit_line(&out, &format_results_json(req_id, &res));
                }
            }
            "status" => {
                let state = if indexing.load(Ordering::Relaxed) {
                    "indexing"
                } else {
                    "ready"
                };
                let (files, dirs, method, excluded) = index
                    .read()
                    .map(|g| {
                        (
                            g.stats.files,
                            g.stats.dirs,
                            g.stats.method.as_str(),
                            g.stats.excluded_dirs,
                        )
                    })
                    .unwrap_or((0, 0, "walk", 0));
                emit_line(
                    &out,
                    &format!(
                        "{{{}\"type\":\"status\",\"state\":\"{}\",\"method\":\"{}\",\"files\":{},\"dirs\":{},\"excluded_dirs\":{}}}",
                        id_field(req_id),
                        state,
                        method,
                        files,
                        dirs,
                        excluded
                    ),
                );
            }
            "cancel" => {
                if let Ok(cf) = cancel_flag.lock() {
                    if let Some(ref tok) = *cf {
                        tok.store(true, Ordering::Relaxed);
                    }
                }
                emit_line(
                    &out,
                    &format!("{{{}\"type\":\"cancelled\"}}", id_field(req_id)),
                );
            }
            "duplicates" => {
                let scope = obj
                    .get("scope")
                    .and_then(JsonValue::as_str)
                    .map(|s| s.trim().to_string())
                    .filter(|s| !s.is_empty() && !s.eq_ignore_ascii_case("all"));
                let min_size = obj.get("min_size").and_then(JsonValue::as_u64).unwrap_or(1);
                let max_groups = obj
                    .get("max_groups")
                    .and_then(JsonValue::as_u64)
                    .unwrap_or(0) as usize;
                let use_cache = obj
                    .get("use_hash_cache")
                    .and_then(JsonValue::as_bool)
                    .unwrap_or(true);
                // Optional explicit file list: compare only these files with each other.
                let paths: Option<Vec<String>> = obj.get("paths").and_then(JsonValue::as_array).map(|arr| {
                    arr.iter()
                        .filter_map(JsonValue::as_str)
                        .map(|s| s.to_string())
                        .collect()
                });
                // Optional search query: re-run it without a result cap and compare only the
                // files it matches (the full matched set, even when the UI showed a capped page).
                let dup_query = obj
                    .get("query")
                    .and_then(JsonValue::as_str)
                    .map(|s| s.to_string());
                let dup_sort = obj
                    .get("sort")
                    .and_then(JsonValue::as_str)
                    .and_then(SortField::parse)
                    .unwrap_or(SortField::Relevance);
                let dup_order = obj
                    .get("order")
                    .and_then(JsonValue::as_str)
                    .and_then(SortOrder::parse)
                    .unwrap_or(SortOrder::Descending);
                let opts = crate::duplicates::DupeOptions {
                    scope,
                    min_size,
                    cache_path: if use_cache {
                        Some(crate::duplicates::default_hash_cache_path())
                    } else {
                        None
                    },
                    max_groups,
                    paths,
                };

                // Supersede any scan still running.
                if let Ok(dc) = dup_cancel.lock() {
                    if let Some(ref tok) = *dc {
                        tok.store(true, Ordering::Relaxed);
                    }
                }
                let prev = dup_handle.lock().ok().and_then(|mut h| h.take());
                let token = Arc::new(AtomicBool::new(false));
                if let Ok(mut dc) = dup_cancel.lock() {
                    *dc = Some(Arc::clone(&token));
                }
                dup_running.store(true, Ordering::Relaxed);

                let index_c = Arc::clone(&index);
                let out_c = Arc::clone(&out);
                let out_p = Arc::clone(&out);
                let running_c = Arc::clone(&dup_running);
                let tok_c = Arc::clone(&token);
                let h = thread::spawn(move || {
                    if let Some(p) = prev {
                        let _ = p.join();
                    }
                    let prog = move |pr: crate::duplicates::DupeProgress| {
                        emit_line(
                            &out_p,
                            &crate::duplicates::format_dupes_progress_json(req_id, &pr),
                        );
                    };
                    let res = match index_c.read() {
                        Ok(guard) => {
                            let mut opts = opts;
                            if opts.paths.is_none() {
                                if let Some(ref q_str) = dup_query {
                                    let q = parse_query(q_str);
                                    let sopts = SearchOptions {
                                        scope: opts.scope.clone(),
                                        sort: dup_sort,
                                        order: dup_order,
                                        limit: 0,
                                        include_dirs: false,
                                    };
                                    let found = search(&guard, &q, &sopts);
                                    opts.paths = Some(
                                        found
                                            .hits
                                            .into_iter()
                                            .filter(|h| !h.entry.is_dir())
                                            .map(|h| h.path)
                                            .collect(),
                                    );
                                    opts.scope = None;
                                }
                            }
                            crate::duplicates::find_duplicates(
                                &guard,
                                &opts,
                                Some(&prog),
                                Some(&tok_c),
                            )
                        }
                        Err(_) => crate::duplicates::DupeResults::default(),
                    };
                    if !token.load(Ordering::Relaxed) || res.stats.cancelled {
                        running_c.store(false, Ordering::Relaxed);
                    }
                    emit_line(&out_c, &crate::duplicates::format_dupes_json(req_id, &res));
                });
                if let Ok(mut dh) = dup_handle.lock() {
                    *dh = Some(h);
                }
                emit_line(
                    &out,
                    &format!(
                        "{{{}\"type\":\"duplicates_started\"}}",
                        id_field(req_id)
                    ),
                );
            }
            "duplicates_cancel" => {
                let was_running = dup_running.load(Ordering::Relaxed);
                if let Ok(dc) = dup_cancel.lock() {
                    if let Some(ref tok) = *dc {
                        tok.store(true, Ordering::Relaxed);
                    }
                }
                emit_line(
                    &out,
                    &format!(
                        "{{{}\"type\":\"duplicates_cancelled\",\"was_running\":{}}}",
                        id_field(req_id),
                        was_running
                    ),
                );
            }
            "duplicates_recycle" => {
                let paths: Vec<String> = obj
                    .get("paths")
                    .and_then(JsonValue::as_array)
                    .map(|a| {
                        a.iter()
                            .filter_map(JsonValue::as_str)
                            .map(|s| s.to_string())
                            .collect()
                    })
                    .unwrap_or_default();
                let results = crate::duplicates::recycle_paths(&paths);
                emit_line(
                    &out,
                    &crate::duplicates::format_action_json(req_id, "duplicates_recycle", &results),
                );
            }
            "duplicates_hardlink" => {
                let keep = obj
                    .get("keep")
                    .and_then(JsonValue::as_str)
                    .unwrap_or("")
                    .to_string();
                let paths: Vec<String> = obj
                    .get("paths")
                    .and_then(JsonValue::as_array)
                    .map(|a| {
                        a.iter()
                            .filter_map(JsonValue::as_str)
                            .map(|s| s.to_string())
                            .collect()
                    })
                    .unwrap_or_default();
                let results = if keep.is_empty() {
                    Vec::new()
                } else {
                    crate::duplicates::hardlink_replace(&keep, &paths)
                };
                emit_line(
                    &out,
                    &crate::duplicates::format_action_json(req_id, "duplicates_hardlink", &results),
                );
            }
            "shutdown" => {
                if let Ok(cf) = cancel_flag.lock() {
                    if let Some(ref tok) = *cf {
                        tok.store(true, Ordering::Relaxed);
                    }
                }
                emit_line(
                    &out,
                    &format!("{{{}\"type\":\"bye\"}}", id_field(req_id)),
                );
                break;
            }
            other => {
                emit_line(
                    &out,
                    &format!(
                        "{{{}\"type\":\"error\",\"message\":\"unknown cmd '{}'\"}}",
                        id_field(req_id),
                        json_escape(other)
                    ),
                );
            }
        }
    }

    if let Ok(cf) = cancel_flag.lock() {
        if let Some(ref tok) = *cf {
            tok.store(true, Ordering::Relaxed);
        }
    }
    let handle = worker_handle.lock().ok().and_then(|mut wh| wh.take());
    if let Some(h) = handle {
        let _ = h.join();
    }
    let dh = dup_handle.lock().ok().and_then(|mut h| h.take());
    if let Some(h) = dh {
        let _ = h.join();
    }
}
