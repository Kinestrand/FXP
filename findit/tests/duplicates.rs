use findit::duplicates::{
    find_duplicates, format_dupes_json, hardlink_replace, is_cloud_placeholder, recycle_paths,
    DupeOptions, HashCache,
};
use findit::{build_index, parse_json, run_server_with_options, save_cache, IndexOptions, IndexProgress, ServerOptions};
use std::fs;
use std::io::Cursor;
use std::path::{Path, PathBuf};
use std::sync::atomic::AtomicBool;
use std::sync::{Arc, Mutex};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

struct TempDir {
    root: PathBuf,
}

impl TempDir {
    fn new(tag: &str) -> Self {
        let nanos = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_nanos();
        let root = std::env::temp_dir().join(format!("findit_dupes_{}_{}", tag, nanos));
        fs::create_dir_all(&root).unwrap();
        Self { root }
    }
    fn path(&self, rel: &str) -> PathBuf {
        self.root.join(rel)
    }
    fn write(&self, rel: &str, data: &[u8]) -> PathBuf {
        let p = self.path(rel);
        if let Some(parent) = p.parent() {
            fs::create_dir_all(parent).unwrap();
        }
        fs::write(&p, data).unwrap();
        p
    }
    fn index(&self) -> findit::FileIndex {
        build_index::<fn(IndexProgress)>(
            &IndexOptions {
                roots: vec![self.root.clone()],
                prefer_mft: false,
                ..Default::default()
            },
            None,
            None,
        )
    }
    fn opts(&self) -> DupeOptions {
        DupeOptions {
            scope: None,
            min_size: 1,
            cache_path: Some(self.root.join("_cache").join("hashes.bin")),
            max_groups: 0,
            paths: None,
        }
    }
}

impl Drop for TempDir {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.root);
    }
}

fn pattern(len: usize, seed: u8) -> Vec<u8> {
    (0..len).map(|i| (i as u8).wrapping_mul(31).wrapping_add(seed)).collect()
}

fn names(group: &findit::duplicates::DupeGroup) -> Vec<String> {
    let mut v: Vec<String> = group
        .files
        .iter()
        .map(|f| Path::new(&f.path).file_name().unwrap().to_string_lossy().into_owned())
        .collect();
    v.sort();
    v
}

#[test]
fn detects_exact_duplicates_and_sorts_by_wasted_space() {
    let t = TempDir::new("exact");
    let big = pattern(200_000, 1);
    t.write("a/big1.bin", &big);
    t.write("b/big2.bin", &big);
    t.write("c/big3.bin", &big);
    let small = pattern(5_000, 2);
    t.write("s1.txt", &small);
    t.write("d/s2.txt", &small);
    t.write("unique.txt", &pattern(5_000, 9));
    t.write("other.bin", &pattern(77_777, 3));
    t.write("empty1", b"");
    t.write("empty2", b"");

    let idx = t.index();
    let res = find_duplicates(&idx, &t.opts(), None, None);
    assert!(!res.stats.cancelled);
    assert_eq!(res.groups.len(), 2, "{:?}", res.stats);
    assert_eq!(res.groups[0].wasted, 400_000);
    assert_eq!(names(&res.groups[0]), vec!["big1.bin", "big2.bin", "big3.bin"]);
    assert_eq!(res.groups[1].wasted, 5_000);
    assert_eq!(res.stats.wasted_bytes, 405_000);
    assert_eq!(res.stats.duplicate_files, 5);
    // 0-byte files are skipped by default.
    assert!(res.groups.iter().all(|g| g.size > 0));
}

#[test]
fn min_size_filters_small_files() {
    let t = TempDir::new("minsize");
    let small = pattern(100, 4);
    t.write("x", &small);
    t.write("y", &small);
    let idx = t.index();
    let mut o = t.opts();
    o.min_size = 1000;
    assert!(find_duplicates(&idx, &o, None, None).groups.is_empty());
    o.min_size = 1;
    assert_eq!(find_duplicates(&idx, &o, None, None).groups.len(), 1);
}

#[test]
fn scope_restricts_to_folder() {
    let t = TempDir::new("scope");
    let data = pattern(3_000, 5);
    t.write("in/a", &data);
    t.write("in/sub/b", &data);
    t.write("out/c", &data);
    let idx = t.index();
    let mut o = t.opts();
    o.scope = Some(t.path("in").to_string_lossy().into_owned());
    let res = find_duplicates(&idx, &o, None, None);
    assert_eq!(res.groups.len(), 1);
    assert_eq!(res.groups[0].files.len(), 2);
}

#[test]
fn stage3_separates_same_size_different_tail() {
    let t = TempDir::new("tail");
    // Same size, identical first 16 KB, different last 16 KB.
    let mut a = pattern(100_000, 6);
    let mut b = a.clone();
    a[99_990] ^= 0xFF;
    b[99_000] ^= 0x0F;
    let c = a.clone();
    t.write("a.bin", &a);
    t.write("b.bin", &b);
    t.write("c.bin", &c);
    // Same size, different head.
    t.write("d.bin", &pattern(100_000, 7));
    t.write("e.bin", &pattern(100_000, 8));

    let idx = t.index();
    let res = find_duplicates(&idx, &t.opts(), None, None);
    assert_eq!(res.groups.len(), 1);
    assert_eq!(names(&res.groups[0]), vec!["a.bin", "c.bin"]);
    // a, b, c share size and head; b is eliminated by the tail hash, so only a and c are fully hashed.
    assert_eq!(res.stats.partial_candidates, 5);
    assert_eq!(res.stats.full_candidates, 2);
}

#[test]
fn stage2_skips_ntfs_hard_links() {
    let t = TempDir::new("hardlink");
    let data = pattern(50_000, 11);
    let orig = t.write("orig.bin", &data);
    fs::create_dir_all(t.path("links")).unwrap();
    fs::hard_link(&orig, t.path("links/alias.bin")).unwrap();

    let idx = t.index();
    let res = find_duplicates(&idx, &t.opts(), None, None);
    assert!(res.groups.is_empty(), "hard links must not be reported as duplicates");
    assert_eq!(res.stats.hardlinks_skipped, 1);

    // A real copy alongside the hard link is still found, once.
    t.write("copy.bin", &data);
    let idx = t.index();
    let res = find_duplicates(&idx, &t.opts(), None, None);
    assert_eq!(res.groups.len(), 1);
    assert_eq!(res.groups[0].files.len(), 2);
    assert_eq!(res.stats.hardlinks_skipped, 1);
}

#[test]
fn cloud_placeholder_attributes_are_recognized() {
    assert!(is_cloud_placeholder(0x0040_0000));
    assert!(is_cloud_placeholder(0x0000_1000));
    assert!(is_cloud_placeholder(0x0004_0000));
    assert!(!is_cloud_placeholder(0x20));
    assert!(!is_cloud_placeholder(0x80));
}

#[cfg(windows)]
#[test]
fn cloud_placeholders_are_skipped_without_opening() {
    use std::os::windows::ffi::OsStrExt;
    #[link(name = "kernel32")]
    extern "system" {
        fn SetFileAttributesW(name: *const u16, attrs: u32) -> i32;
        fn GetFileAttributesW(name: *const u16) -> u32;
    }
    let t = TempDir::new("cloud");
    let data = pattern(40_000, 12);
    t.write("local1.bin", &data);
    let cloud = t.write("cloud.bin", &data);
    t.write("local2.bin", &data);
    let w: Vec<u16> = cloud.as_os_str().encode_wide().chain(std::iter::once(0)).collect();
    let ok = unsafe { SetFileAttributesW(w.as_ptr(), 0x0000_1000) }; // FILE_ATTRIBUTE_OFFLINE
    assert_ne!(ok, 0);
    assert_ne!(unsafe { GetFileAttributesW(w.as_ptr()) } & 0x1000, 0);

    let idx = t.index();
    let res = find_duplicates(&idx, &t.opts(), None, None);
    assert_eq!(res.stats.cloud_skipped, 1);
    assert_eq!(res.groups.len(), 1);
    assert_eq!(names(&res.groups[0]), vec!["local1.bin", "local2.bin"]);
    unsafe { SetFileAttributesW(w.as_ptr(), 0x80) };
}

#[test]
fn hash_cache_hits_and_invalidates_on_change() {
    let t = TempDir::new("cache");
    let data = pattern(150_000, 13);
    t.write("one.bin", &data);
    let two = t.write("two.bin", &data);
    t.write("three.bin", &pattern(150_000, 14));
    let idx = t.index();
    let o = t.opts();

    let first = find_duplicates(&idx, &o, None, None);
    assert_eq!(first.groups.len(), 1);
    assert_eq!(first.stats.full_cache_hits, 0);
    assert!(first.stats.bytes_hashed >= 300_000);
    let cache_file = o.cache_path.clone().unwrap();
    assert!(cache_file.exists());
    let loaded = HashCache::load(&cache_file);
    assert!(loaded.len() >= 2);

    let second = find_duplicates(&idx, &o, None, None);
    assert_eq!(second.groups.len(), 1);
    assert_eq!(second.stats.partial_cache_hits, 2);
    assert_eq!(second.stats.full_cache_hits, 2);
    assert_eq!(second.stats.bytes_hashed, 0, "cached rescan must not read file contents");

    // Change content but keep size: mtime changes -> cache entry invalid.
    std::thread::sleep(Duration::from_millis(50));
    let mut changed = data.clone();
    changed[70_000] ^= 0x55;
    fs::write(&two, &changed).unwrap();
    let f = fs::OpenOptions::new().write(true).open(&two).unwrap();
    f.set_modified(SystemTime::now() + Duration::from_secs(5)).unwrap();
    drop(f);
    let third = find_duplicates(&idx, &o, None, None);
    assert!(third.groups.is_empty(), "modified file is no longer a duplicate");
    assert!(third.stats.full_cache_hits < 2);
}

#[test]
fn corrupt_hash_cache_is_ignored() {
    let t = TempDir::new("corrupt");
    let data = pattern(20_000, 15);
    t.write("p", &data);
    t.write("q", &data);
    let o = t.opts();
    let cf = o.cache_path.clone().unwrap();
    fs::create_dir_all(cf.parent().unwrap()).unwrap();
    fs::write(&cf, b"NOPEnonsense").unwrap();
    let res = find_duplicates(&t.index(), &o, None, None);
    assert_eq!(res.groups.len(), 1);
    assert_eq!(&fs::read(&cf).unwrap()[..4], b"FHSH");
}

#[test]
fn cancellation_stops_scan() {
    let t = TempDir::new("cancel");
    let data = pattern(10_000, 16);
    t.write("a", &data);
    t.write("b", &data);
    let cancel = AtomicBool::new(true);
    let res = find_duplicates(&t.index(), &t.opts(), None, Some(&cancel));
    assert!(res.stats.cancelled);
    assert!(res.groups.is_empty());
}

#[test]
fn hardlink_replace_is_safe() {
    let t = TempDir::new("linkaction");
    let data = pattern(30_000, 17);
    let keep = t.write("keep.bin", &data);
    let dup = t.write("sub/dup.bin", &data);
    let diff = t.write("diff.bin", &pattern(30_000, 18));

    let r = hardlink_replace(
        &keep.to_string_lossy(),
        &[dup.to_string_lossy().into_owned(), diff.to_string_lossy().into_owned()],
    );
    assert!(r[0].ok, "{}", r[0].message);
    assert!(!r[1].ok, "different content must be refused");
    assert_eq!(fs::read(&dup).unwrap(), data);
    assert_eq!(fs::read(&diff).unwrap(), pattern(30_000, 18));

    // Now the dup is a hard link to keep: writing through one is visible in the other.
    fs::write(&keep, b"changed").unwrap();
    assert_eq!(fs::read(&dup).unwrap(), b"changed");
    // No temp leftovers.
    let leftovers: Vec<_> = fs::read_dir(t.path("sub"))
        .unwrap()
        .filter_map(|e| e.ok())
        .filter(|e| e.file_name().to_string_lossy().contains("findit-dedup"))
        .collect();
    assert!(leftovers.is_empty());

    let idx = t.index();
    let res = find_duplicates(&idx, &t.opts(), None, None);
    assert!(res.groups.is_empty());
    assert_eq!(res.stats.hardlinks_skipped, 1);
}

#[cfg(windows)]
#[test]
fn recycle_moves_file_out_of_folder() {
    let t = TempDir::new("recycle");
    let p = t.write("gone.bin", &pattern(1_000, 19));
    let r = recycle_paths(&[p.to_string_lossy().into_owned(), t.path("missing").to_string_lossy().into_owned()]);
    assert!(r[0].ok, "{}", r[0].message);
    assert!(!p.exists());
    assert!(!r[1].ok);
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
fn sidecar_duplicates_protocol() {
    let t = TempDir::new("sidecar");
    let data = pattern(64_000, 20);
    t.write("a.bin", &data);
    t.write("x/b.bin", &data);
    t.write("c.bin", &pattern(10, 21));
    let cache_file = t.root.join("_cache").join("index.bin");
    save_cache(&t.index(), &cache_file).unwrap();
    let scope = t.root.to_string_lossy().replace('\\', "\\\\");
    let input = format!(
        "{{\"id\":7,\"cmd\":\"duplicates\",\"scope\":\"{}\",\"use_hash_cache\":false}}\n{{\"id\":9,\"cmd\":\"status\"}}\n{{\"id\":10,\"cmd\":\"shutdown\"}}\n",
        scope
    );
    let out = Arc::new(Mutex::new(Vec::<u8>::new()));
    run_server_with_options(
        Cursor::new(input),
        SharedBuf(Arc::clone(&out)),
        ServerOptions {
            initial_roots: vec![t.root.clone()],
            auto_index: false,
            cache_path: Some(cache_file.clone()),
            ..Default::default()
        },
    );
    let text = String::from_utf8(out.lock().unwrap().clone()).unwrap();
    assert!(text.contains("\"type\":\"duplicates_started\""), "{}", text);
    let result_line = text
        .lines()
        .find(|l| l.contains("\"type\":\"duplicates\""))
        .unwrap_or_else(|| panic!("no duplicates result in {}", text));
    let v = parse_json(result_line).unwrap();
    let obj = v.as_object().unwrap();
    assert_eq!(obj.get("id").and_then(|x| x.as_u64()), Some(7));
    let groups = obj.get("groups").and_then(|g| g.as_array()).unwrap();
    assert_eq!(groups.len(), 1);
    let g = groups[0].as_object().unwrap();
    assert_eq!(g.get("count").and_then(|x| x.as_u64()), Some(2));
    assert_eq!(g.get("wasted").and_then(|x| x.as_u64()), Some(64_000));
    assert!(text.contains("\"event\":\"dupes_progress\""));

    let out2 = Arc::new(Mutex::new(Vec::<u8>::new()));
    run_server_with_options(
        Cursor::new("{\"id\":20,\"cmd\":\"duplicates_cancel\"}\n{\"id\":21,\"cmd\":\"shutdown\"}\n"),
        SharedBuf(Arc::clone(&out2)),
        ServerOptions {
            initial_roots: vec![t.root.clone()],
            auto_index: false,
            cache_path: Some(cache_file.clone()),
            ..Default::default()
        },
    );
    let text2 = String::from_utf8(out2.lock().unwrap().clone()).unwrap();
    assert!(text2.contains("\"id\":20,\"type\":\"duplicates_cancelled\",\"was_running\":false"), "{}", text2);
    assert!(text.contains("\"id\":9"));
}

#[test]
fn result_json_is_well_formed() {
    let t = TempDir::new("json");
    let data = pattern(2_000, 22);
    t.write("a_quoted.txt", &data);
    t.write("b.txt", &data);
    let res = find_duplicates(&t.index(), &t.opts(), None, None);
    let js = format_dupes_json(Some(3), &res);
    let v = parse_json(&js).unwrap();
    assert_eq!(v.as_object().unwrap().get("ok").and_then(|x| x.as_bool()), Some(true));
}

#[test]
fn explicit_paths_compare_only_within_the_list() {
    let t = TempDir::new("paths");
    let data = pattern(40_000, 30);
    let a = t.write("a/same.bin", &data);
    let b = t.write("b/same_copy.bin", &data);
    let c = t.write("c/same_third.bin", &data);
    let other = pattern(9_000, 31);
    let d = t.write("d/pair.txt", &other);
    let _e = t.write("e/pair_copy.txt", &other);
    let idx = t.index();

    // Only a, b and d listed: the third copy c is outside the list and must not appear.
    let mut o = t.opts();
    o.paths = Some(vec![
        a.to_string_lossy().into_owned(),
        b.to_string_lossy().into_owned(),
        d.to_string_lossy().into_owned(),
        // Listed twice (different case / slash) counts once, never as its own duplicate.
        a.to_string_lossy().replace('\\', "/").to_uppercase(),
    ]);
    let res = find_duplicates(&idx, &o, None, None);
    assert_eq!(res.stats.files_in_scope, 3, "{:?}", res.stats);
    assert_eq!(res.groups.len(), 1);
    assert_eq!(names(&res.groups[0]), vec!["same.bin", "same_copy.bin"]);

    // A single listed copy of a duplicated file is not a duplicate within the list.
    let mut o = t.opts();
    o.paths = Some(vec![c.to_string_lossy().into_owned(), d.to_string_lossy().into_owned()]);
    let res = find_duplicates(&idx, &o, None, None);
    assert!(res.groups.is_empty());

    // Empty list: nothing to compare.
    let mut o = t.opts();
    o.paths = Some(vec![]);
    let res = find_duplicates(&idx, &o, None, None);
    assert!(res.groups.is_empty());
    assert_eq!(res.stats.files_in_scope, 0);
}

#[test]
fn sidecar_duplicates_scoped_to_paths_and_query() {
    let t = TempDir::new("sidecar_scoped");
    let data = pattern(30_000, 40);
    t.write("one/pic_a.dat", &data);
    t.write("two/pic_b.dat", &data);
    t.write("three/pic_c.dat", &data);
    let txt = pattern(12_000, 41);
    t.write("one/note_a.txt", &txt);
    t.write("two/note_b.txt", &txt);
    let cache_file = t.root.join("_cache").join("index.bin");
    save_cache(&t.index(), &cache_file).unwrap();
    let scope = t.root.to_string_lossy().replace('\\', "\\\\");
    let p1 = t.path("one/pic_a.dat").to_string_lossy().replace('\\', "\\\\");
    let p2 = t.path("two/pic_b.dat").to_string_lossy().replace('\\', "\\\\");
    // One scan per server run: a new "duplicates" command supersedes (cancels) the previous one.
    let run = |cmd: String| -> (usize, u64, u64) {
        let input = format!("{}\n{{\"id\":99,\"cmd\":\"status\"}}\n", cmd);
        let out = Arc::new(Mutex::new(Vec::<u8>::new()));
        run_server_with_options(
            Cursor::new(input),
            SharedBuf(Arc::clone(&out)),
            ServerOptions {
                initial_roots: vec![t.root.clone()],
                auto_index: false,
                cache_path: Some(cache_file.clone()),
                ..Default::default()
            },
        );
        let text = String::from_utf8(out.lock().unwrap().clone()).unwrap();
        let line = text
            .lines()
            .find(|l| l.contains("\"type\":\"duplicates\""))
            .unwrap_or_else(|| panic!("no duplicates result in {}", text));
        let v = parse_json(line).unwrap();
        let obj = v.as_object().unwrap();
        assert_eq!(obj.get("cancelled").and_then(|x| x.as_bool()), Some(false), "{}", text);
        let groups = obj.get("groups").and_then(|g| g.as_array()).unwrap();
        let stats = obj.get("stats").and_then(|g| g.as_object()).unwrap();
        let in_scope = stats.get("files_in_scope").and_then(|x| x.as_u64()).unwrap();
        let files: u64 = groups
            .iter()
            .map(|g| g.as_object().unwrap().get("count").and_then(|x| x.as_u64()).unwrap())
            .sum();
        (groups.len(), files, in_scope)
    };
    let paths_cmd = format!(
        "{{\"id\":1,\"cmd\":\"duplicates\",\"paths\":[\"{}\",\"{}\"],\"use_hash_cache\":false}}",
        p1, p2
    );
    assert_eq!(run(paths_cmd), (1, 2, 2), "paths: only the two listed copies");
    let dat = format!(
        "{{\"id\":2,\"cmd\":\"duplicates\",\"query\":\"*.dat\",\"scope\":\"{}\",\"use_hash_cache\":false}}",
        scope
    );
    assert_eq!(run(dat), (1, 3, 3), "query *.dat: all three .dat copies");
    let txt_cmd = format!(
        "{{\"id\":3,\"cmd\":\"duplicates\",\"query\":\"*.txt\",\"scope\":\"{}\",\"use_hash_cache\":false}}",
        scope
    );
    assert_eq!(run(txt_cmd), (1, 2, 2), "query *.txt");
    let none = format!(
        "{{\"id\":4,\"cmd\":\"duplicates\",\"query\":\"nomatch_zzz\",\"scope\":\"{}\",\"use_hash_cache\":false}}",
        scope
    );
    assert_eq!(run(none).0, 0, "query with no matches");
}
