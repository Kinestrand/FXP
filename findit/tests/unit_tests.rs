use findit::format::{format_size, format_timestamp_utc, unix_to_ymd_hms, ymd_to_unix};
use findit::query::parse_size_bytes;
use findit::{
    json_escape, normalize_root, parse_json, parse_query, parse_query_at, score_entry, search,
    wildcard_match, FileEntry, FileIndex, SearchOptions, SortField, SortOrder,
};
use std::path::Path;

fn sample_index() -> FileIndex {
    let d2026_01 = ymd_to_unix(2026, 1, 15).unwrap() + 3600;
    let d2026_06 = ymd_to_unix(2026, 6, 10).unwrap() + 3600;
    let d2026_12 = ymd_to_unix(2026, 12, 20).unwrap() + 3600;

    let mut idx = FileIndex {
        roots: vec!["C:\\Proj".to_string()],
        ..Default::default()
    };
    idx.insert_full_path("C:\\Proj\\src\\main.rs", 2048, d2026_12, d2026_12, false);
    idx.insert_full_path("C:\\Proj\\src\\lib.rs", 4096, d2026_06, d2026_06, false);
    idx.insert_full_path("C:\\Proj\\Cargo.toml", 512, d2026_01, d2026_01, false);
    idx.insert_full_path("C:\\Proj\\empty.txt", 0, d2026_01, d2026_01, false);
    idx.insert_full_path("C:\\Proj\\docs\\report 2026.pdf", 5_000_000, d2026_12, d2026_12, false);
    idx.insert_full_path("C:\\Proj\\target\\debug\\main.exe", 12_000_000, d2026_12, d2026_12, false);
    idx.insert_full_path("C:\\Proj\\src", 0, d2026_12, d2026_12, true);
    idx.insert_full_path("C:\\ProjExtra\\main.rs", 100, d2026_01, d2026_01, false);
    idx
}

#[test]
fn test_wildcard_matching() {
    assert!(wildcard_match("*.rs", "main.rs"));
    assert!(!wildcard_match("*.rs", "main.rs.bak"));
    assert!(wildcard_match("m?in.*", "main.rs"));
    assert!(!wildcard_match("m?in.*", "maain.rs"));
    assert!(wildcard_match("*report*2026*", "final_report_2026_v2.pdf"));
    assert!(wildcard_match("***", "anything"));
    assert!(wildcard_match("", ""));
    assert!(!wildcard_match("", "x"));
    assert!(wildcard_match("a*b*c", "axxxbyyyc"));
    assert!(!wildcard_match("a*b*c", "axxxbyyyd"));
}

#[test]
fn test_boolean_operators_and_precedence() {
    let idx = sample_index();
    let opts = SearchOptions {
        limit: 100,
        ..Default::default()
    };

    // Pipe '|' must be OR, not AND.
    let q_or = parse_query("*.toml | *.pdf");
    let res = search(&idx, &q_or, &opts);
    assert_eq!(res.total_matched, 2);

    // Explicit OR and ||
    let q_or2 = parse_query("empty OR Cargo");
    assert_eq!(search(&idx, &q_or2, &opts).total_matched, 2);

    // Implicit AND + negation (! and -)
    let q_not = parse_query("main !exe -path:ProjExtra");
    let res_not = search(&idx, &q_not, &opts);
    assert_eq!(res_not.total_matched, 1);
    assert_eq!(res_not.hits[0].path, "C:\\Proj\\src\\main.rs");

    // Precedence: (ext:rs OR ext:toml) NOT lib
    let q_group = parse_query("(ext:rs OR ext:toml) NOT lib");
    let res_g = search(&idx, &q_group, &opts);
    assert_eq!(res_g.total_matched, 3); // main.rs (2) + Cargo.toml

    // Quoted phrase with space
    let q_phrase = parse_query("\"report 2026\"");
    let res_p = search(&idx, &q_phrase, &opts);
    assert_eq!(res_p.total_matched, 1);
    assert_eq!(res_p.hits[0].entry.name(), "report 2026.pdf");
}

#[test]
fn test_filters_ext_size_date_path_type() {
    let idx = sample_index();
    let now = ymd_to_unix(2026, 12, 27).unwrap() + 43_200;
    let opts = SearchOptions {
        limit: 100,
        ..Default::default()
    };

    // ext: multiple values and leading dot
    let q_ext = parse_query_at("ext:.rs,toml", now);
    assert_eq!(search(&idx, &q_ext, &opts).total_matched, 4);

    // size: exact 0 (files only, not dirs)
    let q_zero = parse_query_at("size:0", now);
    let r_zero = search(&idx, &q_zero, &opts);
    assert_eq!(r_zero.total_matched, 1);
    assert_eq!(r_zero.hits[0].entry.name(), "empty.txt");

    // size: >1mb
    let q_big = parse_query_at("size:>1mb", now);
    assert_eq!(search(&idx, &q_big, &opts).total_matched, 2);

    // size: range
    let q_range = parse_query_at("size:500..3000", now);
    assert_eq!(search(&idx, &q_range, &opts).total_matched, 2); // Cargo.toml (512) + main.rs (2048)

    // date: >= 2026-06-01
    let q_date = parse_query_at("date:>=2026-06-01", now);
    assert_eq!(search(&idx, &q_date, &opts).total_matched, 5);

    // date: relative 10d (from 2026-12-27 -> >= 2026-12-17)
    let q_rel = parse_query_at("date:10d", now);
    assert_eq!(search(&idx, &q_rel, &opts).total_matched, 4);

    // path: filter
    let q_path = parse_query_at("path:target", now);
    assert_eq!(search(&idx, &q_path, &opts).total_matched, 1);

    // type:dir and type:file
    let q_dir = parse_query_at("type:dir", now);
    assert_eq!(search(&idx, &q_dir, &opts).total_matched, 1);
    assert!(search(&idx, &q_dir, &opts).hits[0].entry.is_dir());
}

#[test]
fn test_scope_boundary() {
    let idx = sample_index();
    let q = parse_query("main.rs");
    let opts = SearchOptions {
        scope: Some("C:\\Proj".to_string()),
        ..Default::default()
    };
    let res = search(&idx, &q, &opts);
    // Must match C:\Proj\src\main.rs, must NOT match C:\ProjExtra\main.rs
    assert_eq!(res.total_matched, 1);
    assert_eq!(res.hits[0].path, "C:\\Proj\\src\\main.rs");
}

#[test]
fn test_sort_ascending_and_descending() {
    let idx = sample_index();
    let q = parse_query("type:file");

    let asc_size = search(
        &idx,
        &q,
        &SearchOptions {
            sort: SortField::Size,
            order: SortOrder::Ascending,
            limit: 100,
            ..Default::default()
        },
    );
    let desc_size = search(
        &idx,
        &q,
        &SearchOptions {
            sort: SortField::Size,
            order: SortOrder::Descending,
            limit: 100,
            ..Default::default()
        },
    );
    assert_eq!(asc_size.hits.first().unwrap().entry.size, 0);
    assert_eq!(asc_size.hits.last().unwrap().entry.size, 12_000_000);
    assert_eq!(desc_size.hits.first().unwrap().entry.size, 12_000_000);
    assert_eq!(desc_size.hits.last().unwrap().entry.size, 0);

    let asc_name = search(
        &idx,
        &q,
        &SearchOptions {
            sort: SortField::Name,
            order: SortOrder::Ascending,
            limit: 100,
            ..Default::default()
        },
    );
    let desc_name = search(
        &idx,
        &q,
        &SearchOptions {
            sort: SortField::Name,
            order: SortOrder::Descending,
            limit: 100,
            ..Default::default()
        },
    );
    assert_eq!(asc_name.hits.first().unwrap().entry.name(), "Cargo.toml");
    assert_eq!(desc_name.hits.first().unwrap().entry.name(), "report 2026.pdf");
}

#[test]
fn test_relevance_scoring_and_zero_byte_safety() {
    let now = ymd_to_unix(2026, 12, 27).unwrap();
    let exact = FileEntry::new(0, "config.toml".to_string(), 0, now, now, false, true);
    let prefix = FileEntry::new(0, "config_dev.toml".to_string(), 500, now, now, false, true);
    let substr = FileEntry::new(0, "myconfig.toml".to_string(), 500, now, now, false, true);
    let path_only = FileEntry::new(0, "readme.md".to_string(), 500, now, now, false, true);

    let terms = vec!["config.toml".to_string()];
    let s_exact = score_entry(&exact, 3, &terms, now);
    assert!(s_exact.is_finite());

    let terms2 = vec!["config".to_string()];
    let sc_stem = score_entry(&exact, 3, &terms2, now);
    let sc_prefix = score_entry(&prefix, 2, &terms2, now);
    let sc_substr = score_entry(&substr, 2, &terms2, now);
    let sc_path = score_entry(&path_only, 2, &terms2, now);

    assert!(sc_stem > sc_prefix, "stem match should beat prefix match");
    assert!(sc_prefix > sc_substr, "prefix match should beat substring match");
    assert!(sc_substr > sc_path, "name match should beat path-only match");
}

#[test]
fn test_format_and_date_roundtrip() {
    assert_eq!(format_size(0), "0 B");
    assert_eq!(format_size(512), "512 B");
    assert_eq!(format_size(1024), "1.00 KB");
    assert_eq!(format_size(1024 * 1024), "1.00 MB");

    let ts = ymd_to_unix(2026, 12, 27).unwrap() + 14 * 3600 + 35 * 60 + 9;
    assert_eq!(unix_to_ymd_hms(ts), (2026, 12, 27, 14, 35, 9));
    assert_eq!(format_timestamp_utc(ts), "2026-12-27 14:35:09");
    assert_eq!(format_timestamp_utc(0), "-");
    assert_eq!(parse_size_bytes("1.5mb"), Some(1_572_864));
    assert_eq!(normalize_root(Path::new("C:")).to_string_lossy(), "C:\\");
}

#[test]
fn test_json_parser_and_escaping() {
    let raw = r#"{"id":42,"cmd":"query","query":"C:\\Proj\\*.rs","limit":100,"include_dirs":false,"roots":["C:\\","C:\\Projects\\App"]}"#;
    let val = parse_json(raw).expect("valid JSON");
    let obj = val.as_object().unwrap();
    assert_eq!(obj.get("id").unwrap().as_u64(), Some(42));
    assert_eq!(obj.get("cmd").unwrap().as_str(), Some("query"));
    assert_eq!(obj.get("query").unwrap().as_str(), Some(r"C:\Proj\*.rs"));
    assert_eq!(obj.get("include_dirs").unwrap().as_bool(), Some(false));
    assert_eq!(obj.get("roots").unwrap().as_array().unwrap().len(), 2);

    assert_eq!(json_escape("a\\b\"c\nd"), "a\\\\b\\\"c\\nd");
    assert!(parse_json("{bad}").is_err());
}

#[test]
fn test_parent_path_interning() {
    let mut idx = FileIndex::default();
    idx.insert_full_path("C:\\Proj\\src\\a.rs", 10, 100, 100, false);
    idx.insert_full_path("C:\\Proj\\src\\b.rs", 20, 100, 100, false);
    idx.insert_full_path("C:\\Proj\\src\\c.rs", 30, 100, 100, false);
    idx.insert_full_path("C:\\Proj\\src\\sub\\D.RS", 40, 100, 100, false);

    // Only 4 dir nodes: C:\, Proj, src, sub (shared by all 4 files!)
    assert_eq!(idx.dirs.len(), 4);
    assert_eq!(idx.entries.len(), 4);
    assert_eq!(idx.resolve_path(&idx.entries[0]), "C:\\Proj\\src\\a.rs");
    assert_eq!(idx.resolve_path(&idx.entries[3]), "C:\\Proj\\src\\sub\\D.RS");
    assert_eq!(idx.entries[0].name_lower(), "a.rs");
    assert_eq!(idx.entries[3].name_lower(), "d.rs");
    assert_eq!(idx.entry_depth(&idx.entries[0]), 4);
    assert_eq!(idx.entry_depth(&idx.entries[3]), 5);
}

#[test]
fn test_exclude_rules_matching() {
    use findit::ExcludeRules;

    let rules = ExcludeRules::from_options(true, &["custom_cache".to_string()]);
    assert!(rules.is_excluded("node_modules", "C:\\app\\node_modules"));
    assert!(rules.is_excluded(".git", "C:\\Projects\\App\\.git"));
    assert!(rules.is_excluded("winsxs", "C:\\Windows\\WinSxS"));
    assert!(rules.is_excluded("custom_cache", "D:\\work\\custom_cache"));
    assert!(rules.is_excluded("temp", "C:\\Windows\\Temp"));
    assert!(rules.is_excluded("temp", "C:\\Users\\example\\AppData\\Local\\Temp"));
    // Boundary check: "MyWindows\Temp" must NOT match "Windows\Temp"
    assert!(!rules.is_excluded("temp", "C:\\MyWindows\\Temp"));
    assert!(!rules.is_excluded("src", "C:\\FindIt\\src"));

    let no_defaults = ExcludeRules::from_options(false, &["only_this".to_string()]);
    assert!(!no_defaults.is_excluded("node_modules", "C:\\app\\node_modules"));
    assert!(no_defaults.is_excluded("only_this", "C:\\app\\only_this"));
}

#[test]
fn test_mft_drive_letter_helper() {
    use findit::drive_letter_from_root;
    assert_eq!(drive_letter_from_root(Path::new("C:\\")), Some('C'));
    assert_eq!(drive_letter_from_root(Path::new("h:")), Some('H'));
    assert_eq!(drive_letter_from_root(Path::new("C:\\FindIt")), None);
}
