use findit::{
    build_index, discover_fixed_drives, parse_json, parse_query, run_server, search, IndexOptions,
    IndexProgress, SearchOptions, SortField, SortOrder,
};
use std::collections::HashSet;
use std::fs;
use std::io::Cursor;
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{SystemTime, UNIX_EPOCH};

struct TempTree {
    root: PathBuf,
}

impl TempTree {
    fn new(tag: &str) -> Self {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let root = std::env::temp_dir().join(format!("findit_test_{}_{}", tag, nanos));
        fs::create_dir_all(root.join("src").join("engine")).unwrap();
        fs::create_dir_all(root.join("docs").join("archive")).unwrap();
        fs::create_dir_all(root.join("empty_dir")).unwrap();

        fs::write(root.join("README.md"), "FindIt test tree").unwrap();
        fs::write(root.join("src").join("main.rs"), "fn main() {}").unwrap();
        fs::write(root.join("src").join("engine").join("index.rs"), "pub fn index() {}").unwrap();
        fs::write(root.join("docs").join("report_2026.txt"), "a".repeat(4096)).unwrap();
        fs::write(root.join("docs").join("archive").join("old.log"), "old log").unwrap();
        fs::write(root.join("zero.tmp"), "").unwrap();

        Self { root }
    }
}

impl Drop for TempTree {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.root);
    }
}

#[test]
fn test_multithreaded_recursive_index_no_duplicates() {
    let tree = TempTree::new("recursive");
    let progress_calls = Arc::new(AtomicUsize::new(0));
    let pc = Arc::clone(&progress_calls);

    let opts = IndexOptions {
        roots: vec![tree.root.clone()],
        threads: 4,
        include_dirs: true,
        skip_reparse_points: true,
        progress_interval: 2,
        ..Default::default()
    };

    let idx = build_index(
        &opts,
        Some(move |_p: IndexProgress| {
            pc.fetch_add(1, Ordering::Relaxed);
        }),
        None,
    );

    assert_eq!(idx.stats.files, 6);
    assert_eq!(idx.stats.dirs, 5); // src, src\engine, docs, docs\archive, empty_dir
    assert_eq!(idx.stats.errors, 0);
    assert!(!idx.stats.cancelled);
    assert!(progress_calls.load(Ordering::Relaxed) >= 1);

    // Ensure zero duplicate paths across all 4 worker threads.
    let unique: HashSet<String> = idx.entries.iter().map(|e| idx.resolve_path(e)).collect();
    assert_eq!(unique.len(), idx.entries.len());

    // Query with ext:rs
    let res = search(&idx, &parse_query("ext:rs"), &SearchOptions::default());
    assert_eq!(res.total_matched, 2);

    // Query with scope
    let scoped = search(
        &idx,
        &parse_query("ext:rs"),
        &SearchOptions {
            scope: Some(tree.root.join("src").join("engine").to_string_lossy().into_owned()),
            ..Default::default()
        },
    );
    assert_eq!(scoped.total_matched, 1);
    assert_eq!(scoped.hits[0].entry.name(), "index.rs");

    // Query with negation and size filter
    let big = search(
        &idx,
        &parse_query("size:>1kb !log"),
        &SearchOptions {
            sort: SortField::Size,
            order: SortOrder::Descending,
            ..Default::default()
        },
    );
    assert_eq!(big.total_matched, 1);
    assert_eq!(big.hits[0].entry.name(), "report_2026.txt");
}

#[test]
fn test_index_cancellation() {
    let tree = TempTree::new("cancel");
    let cancel = Arc::new(AtomicBool::new(true)); // pre-cancelled
    let opts = IndexOptions {
        roots: vec![tree.root.clone()],
        threads: 2,
        ..Default::default()
    };
    let idx = build_index::<fn(IndexProgress)>(&opts, None, Some(cancel));
    assert!(idx.stats.cancelled);
}

#[test]
fn test_discover_fixed_drives_non_empty() {
    let drives = discover_fixed_drives();
    assert!(!drives.is_empty(), "expected at least one fixed drive");
    #[cfg(windows)]
    for d in &drives {
        let s = d.to_string_lossy();
        assert!(s.ends_with("\\"), "drive root should end with backslash: {}", s);
    }
}

struct SharedBuf(Arc<Mutex<Vec<u8>>>);
impl std::io::Write for SharedBuf {
    fn write(&mut self, buf: &[u8]) -> std::io::Result<usize> {
        self.0.lock().unwrap().extend_from_slice(buf);
        Ok(buf.len())
    }
    fn flush(&mut self) -> std::io::Result<()> {
        Ok(())
    }
}

#[test]
fn test_json_sidecar_server_roundtrip() {
    let tree = TempTree::new("server");
    let root_esc = findit::json_escape(&tree.root.to_string_lossy());

    // Use a pipe-like sequence: index, then query after server finishes indexing.
    // Since index runs asynchronously, use auto_index=false, send index, then wait briefly via a second run?
    // Even cleaner: use a real in-process channel reader so we wait for "ready" before sending "query".
    let (tx, rx) = std::sync::mpsc::channel::<String>();
    let out_buf = Arc::new(Mutex::new(Vec::<u8>::new()));
    let out_writer = SharedBuf(Arc::clone(&out_buf));

    struct ChannelReader {
        rx: std::sync::mpsc::Receiver<String>,
        buf: Vec<u8>,
        pos: usize,
    }
    impl std::io::Read for ChannelReader {
        fn read(&mut self, dst: &mut [u8]) -> std::io::Result<usize> {
            while self.pos >= self.buf.len() {
                match self.rx.recv() {
                    Ok(line) => {
                        self.buf = line.into_bytes();
                        self.pos = 0;
                    }
                    Err(_) => return Ok(0),
                }
            }
            let n = (self.buf.len() - self.pos).min(dst.len());
            dst[..n].copy_from_slice(&self.buf[self.pos..self.pos + n]);
            self.pos += n;
            Ok(n)
        }
    }

    let reader = std::io::BufReader::new(ChannelReader {
        rx,
        buf: Vec::new(),
        pos: 0,
    });

    let server_thread = std::thread::spawn(move || {
        run_server(reader, out_writer, Vec::new(), false);
    });

    tx.send(format!("{{\"id\":1,\"cmd\":\"index\",\"roots\":[\"{}\"]}}\n", root_esc))
        .unwrap();

    // Poll until "ready" line appears in out_buf.
    for _ in 0..200 {
        let s = String::from_utf8_lossy(&out_buf.lock().unwrap()).into_owned();
        if s.contains("\"type\":\"ready\"") {
            break;
        }
        std::thread::sleep(std::time::Duration::from_millis(10));
    }

    tx.send("{\"id\":2,\"cmd\":\"query\",\"query\":\"*.rs\",\"sort\":\"name\",\"order\":\"asc\"}\n".to_string())
        .unwrap();
    tx.send("{\"id\":3,\"cmd\":\"status\"}\n".to_string()).unwrap();
    tx.send("{\"id\":4,\"cmd\":\"shutdown\"}\n".to_string()).unwrap();
    drop(tx);

    server_thread.join().unwrap();

    let output = String::from_utf8(out_buf.lock().unwrap().clone()).unwrap();
    let lines: Vec<&str> = output.lines().collect();

    let ready_line = lines.iter().find(|l| l.contains("\"type\":\"ready\"")).expect("ready event");
    let ready_json = parse_json(ready_line).unwrap();
    assert_eq!(ready_json.as_object().unwrap().get("files").unwrap().as_u64(), Some(6));

    let res_line = lines.iter().find(|l| l.contains("\"type\":\"results\"")).expect("results event");
    let res_json = parse_json(res_line).unwrap();
    let obj = res_json.as_object().unwrap();
    assert_eq!(obj.get("id").unwrap().as_u64(), Some(2));
    assert_eq!(obj.get("total").unwrap().as_u64(), Some(2));
    let hits = obj.get("hits").unwrap().as_array().unwrap();
    assert_eq!(hits[0].as_object().unwrap().get("name").unwrap().as_str(), Some("index.rs"));
    assert_eq!(hits[1].as_object().unwrap().get("name").unwrap().as_str(), Some("main.rs"));

    assert!(lines.iter().any(|l| l.contains("\"type\":\"bye\"")));

    // Verify clean exit on immediate EOF too.
    run_server(Cursor::new(""), Vec::<u8>::new(), Vec::new(), false);
}

#[test]
fn test_default_and_custom_exclusions_on_disk() {
    let tree = TempTree::new("excludes");
    fs::create_dir_all(tree.root.join("node_modules").join("pkg")).unwrap();
    fs::create_dir_all(tree.root.join(".git").join("objects")).unwrap();
    fs::create_dir_all(tree.root.join("Windows").join("Temp")).unwrap();
    fs::create_dir_all(tree.root.join("custom_skip")).unwrap();

    fs::write(tree.root.join("node_modules").join("pkg").join("index.js"), "x").unwrap();
    fs::write(tree.root.join(".git").join("HEAD"), "ref: refs/heads/main").unwrap();
    fs::write(tree.root.join("Windows").join("Temp").join("junk.tmp"), "j").unwrap();
    fs::write(tree.root.join("custom_skip").join("skipme.txt"), "s").unwrap();

    // Default exclusions ON
    let idx_default = build_index::<fn(IndexProgress)>(
        &IndexOptions {
            roots: vec![tree.root.clone()],
            threads: 2,
            use_default_excludes: true,
            excludes: vec!["custom_skip".to_string()],
            ..Default::default()
        },
        None,
        None,
    );
    assert!(idx_default.stats.excluded_dirs >= 4);
    assert_eq!(search(&idx_default, &parse_query("index.js"), &SearchOptions::default()).total_matched, 0);
    assert_eq!(search(&idx_default, &parse_query("HEAD"), &SearchOptions::default()).total_matched, 0);
    assert_eq!(search(&idx_default, &parse_query("junk.tmp"), &SearchOptions::default()).total_matched, 0);
    assert_eq!(search(&idx_default, &parse_query("skipme.txt"), &SearchOptions::default()).total_matched, 0);
    assert_eq!(search(&idx_default, &parse_query("main.rs"), &SearchOptions::default()).total_matched, 1);

    // Default exclusions OFF
    let idx_all = build_index::<fn(IndexProgress)>(
        &IndexOptions {
            roots: vec![tree.root.clone()],
            threads: 2,
            use_default_excludes: false,
            excludes: Vec::new(),
            ..Default::default()
        },
        None,
        None,
    );
    assert_eq!(idx_all.stats.excluded_dirs, 0);
    assert_eq!(search(&idx_all, &parse_query("index.js"), &SearchOptions::default()).total_matched, 1);
    assert_eq!(search(&idx_all, &parse_query("HEAD"), &SearchOptions::default()).total_matched, 1);
    assert_eq!(search(&idx_all, &parse_query("junk.tmp"), &SearchOptions::default()).total_matched, 1);
}

#[test]
fn test_cache_roundtrip_and_version_mismatch() {
    use findit::{load_cache, save_cache, CacheError, IndexMethod, CACHE_VERSION};

    let tree = TempTree::new("cache");
    let cache_file = tree.root.join("test_index.bin");

    let built = build_index::<fn(IndexProgress)>(
        &IndexOptions {
            roots: vec![tree.root.clone()],
            threads: 2,
            ..Default::default()
        },
        None,
        None,
    );
    let bytes = save_cache(&built, &cache_file).expect("save cache");
    assert!(bytes > 32);

    let loaded = load_cache(&cache_file).expect("load cache");
    assert_eq!(loaded.stats.method, IndexMethod::Cache);
    assert_eq!(loaded.roots, built.roots);
    assert_eq!(loaded.dirs.len(), built.dirs.len());
    assert_eq!(loaded.entries.len(), built.entries.len());

    let orig_paths: HashSet<String> = built.entries.iter().map(|e| built.resolve_path(e)).collect();
    let load_paths: HashSet<String> = loaded.entries.iter().map(|e| loaded.resolve_path(e)).collect();
    assert_eq!(orig_paths, load_paths);

    // Search works identically on loaded cache
    let res = search(&loaded, &parse_query("ext:rs"), &SearchOptions::default());
    assert_eq!(res.total_matched, 2);

    // Corrupt version -> VersionMismatch
    let mut raw = fs::read(&cache_file).unwrap();
    raw[4..8].copy_from_slice(&99u32.to_le_bytes());
    let bad_ver = tree.root.join("bad_ver.bin");
    fs::write(&bad_ver, &raw).unwrap();
    match load_cache(&bad_ver) {
        Err(CacheError::VersionMismatch { found: 99, expected }) => {
            assert_eq!(expected, CACHE_VERSION);
        }
        other => panic!("expected VersionMismatch, got {:?}", other),
    }

    // Corrupt magic -> InvalidMagic
    let bad_magic = tree.root.join("bad_magic.bin");
    fs::write(&bad_magic, b"NOPE12345678").unwrap();
    assert!(matches!(load_cache(&bad_magic), Err(CacheError::InvalidMagic)));
}

#[test]
fn test_mft_fallback_and_server_cache_startup() {
    use findit::{
        run_server_with_options, save_cache, try_index_ntfs_volume, ExcludeRules, IndexMethod,
        MftError, ServerOptions,
    };

    let tree = TempTree::new("mft_srv");
    let rules = ExcludeRules::from_options(true, &[]);
    let cancel = AtomicBool::new(false);

    // Subfolder is not a drive root -> NotDriveRoot
    let mft_res = try_index_ntfs_volume(
        &tree.root,
        &IndexOptions::default(),
        &rules,
        None,
        &cancel,
    );
    assert_eq!(mft_res.unwrap_err(), MftError::NotDriveRoot);

    // build_index with prefer_mft=true seamlessly falls back to Walk
    let idx = build_index::<fn(IndexProgress)>(
        &IndexOptions {
            roots: vec![tree.root.clone()],
            prefer_mft: true,
            ..Default::default()
        },
        None,
        None,
    );
    assert_eq!(idx.stats.method, IndexMethod::Walk);
    assert_eq!(idx.stats.files, 6);

    // Save cache and verify --serve loads it immediately on startup
    let cache_file = tree.root.join("srv_cache.bin");
    save_cache(&idx, &cache_file).unwrap();

    let out_buf = Arc::new(Mutex::new(Vec::<u8>::new()));
    let out_writer = SharedBuf(Arc::clone(&out_buf));
    let input = "{\"id\":1,\"cmd\":\"query\",\"query\":\"main.rs\"}\n{\"id\":2,\"cmd\":\"shutdown\"}\n";
    run_server_with_options(
        Cursor::new(input),
        out_writer,
        ServerOptions {
            initial_roots: vec![tree.root.clone()],
            auto_index: false,
            cache_path: Some(cache_file),
            ..Default::default()
        },
    );

    let out_str = String::from_utf8(out_buf.lock().unwrap().clone()).unwrap();
    assert!(out_str.contains("\"method\":\"cache\""));
    assert!(out_str.contains("\"total\":1"));
    assert!(out_str.contains("main.rs"));
}
