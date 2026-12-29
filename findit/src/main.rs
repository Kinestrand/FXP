use findit::{
    build_index, default_cache_path, format_results_json, format_size, format_timestamp_local,
    load_cache, parse_query, roots_match, run_server_with_options, save_cache, search,
    IndexOptions, IndexProgress, SearchOptions, ServerOptions, SortField, SortOrder,
};
use std::env;
use std::io::{self, BufRead, IsTerminal, Write};
use std::path::PathBuf;
use std::process;

struct CliArgs {
    serve: bool,
    auto_index: bool,
    roots: Vec<PathBuf>,
    query: Option<String>,
    scope: Option<String>,
    limit: usize,
    sort: SortField,
    order: SortOrder,
    include_dirs: bool,
    threads: usize,
    json: bool,
    use_default_excludes: bool,
    excludes: Vec<String>,
    prefer_mft: bool,
    cache_path: Option<PathBuf>,
    use_cache: bool,
    force_reindex: bool,
    show_help: bool,
    show_version: bool,
    dupes: bool,
    dupes_scope: Option<String>,
    min_size: u64,
    max_groups: usize,
    use_hash_cache: bool,
    hash_cache_path: Option<PathBuf>,
}

impl Default for CliArgs {
    fn default() -> Self {
        Self {
            serve: false,
            auto_index: true,
            roots: Vec::new(),
            query: None,
            scope: None,
            limit: 50,
            sort: SortField::Relevance,
            order: SortOrder::Descending,
            include_dirs: true,
            threads: 0,
            json: false,
            use_default_excludes: true,
            excludes: Vec::new(),
            prefer_mft: true,
            cache_path: None,
            use_cache: true,
            force_reindex: false,
            show_help: false,
            show_version: false,
            dupes: false,
            dupes_scope: None,
            min_size: 1,
            max_groups: 0,
            use_hash_cache: true,
            hash_cache_path: None,
        }
    }
}

fn parse_args() -> Result<CliArgs, String> {
    let mut args = CliArgs::default();
    let mut it = env::args().skip(1);
    while let Some(arg) = it.next() {
        match arg.as_str() {
            "-h" | "--help" => args.show_help = true,
            "-V" | "--version" => args.show_version = true,
            "--serve" => args.serve = true,
            "--no-auto-index" => args.auto_index = false,
            "--files-only" => args.include_dirs = false,
            "--json" => args.json = true,
            "--no-default-excludes" => args.use_default_excludes = false,
            "--no-mft" => args.prefer_mft = false,
            "--no-cache" => args.use_cache = false,
            "--reindex" => args.force_reindex = true,
            "--dupes" | "--duplicates" => args.dupes = true,
            "--no-hash-cache" => args.use_hash_cache = false,
            "--hash-cache" => {
                let v = it.next().ok_or("--hash-cache requires a file path")?;
                args.hash_cache_path = Some(PathBuf::from(v));
            }
            "--min-size" => {
                let v = it.next().ok_or("--min-size requires a byte count")?;
                args.min_size = parse_size(&v).ok_or_else(|| format!("invalid --min-size '{}'", v))?;
            }
            "--max-groups" => {
                let v = it.next().ok_or("--max-groups requires a number")?;
                args.max_groups = v
                    .parse()
                    .map_err(|_| format!("invalid --max-groups '{}'", v))?;
            }
            "-r" | "--root" => {
                let v = it.next().ok_or("--root requires a path")?;
                args.roots.push(PathBuf::from(v));
            }
            "--exclude" => {
                let v = it.next().ok_or("--exclude requires a directory name or path suffix")?;
                args.excludes.push(v);
            }
            "--cache" => {
                let v = it.next().ok_or("--cache requires a file path")?;
                args.cache_path = Some(PathBuf::from(v));
            }
            "-q" | "--query" => {
                let v = it.next().ok_or("--query requires a query string")?;
                args.query = Some(v);
            }
            "--scope" => {
                let v = it.next().ok_or("--scope requires a folder path")?;
                args.scope = Some(v);
            }
            "-n" | "--limit" => {
                let v = it.next().ok_or("--limit requires a number")?;
                args.limit = v.parse().map_err(|_| format!("invalid --limit '{}'", v))?;
            }
            "--sort" => {
                let v = it.next().ok_or("--sort requires a field")?;
                args.sort = SortField::parse(&v)
                    .ok_or_else(|| format!("unknown --sort field '{}'", v))?;
            }
            "--order" => {
                let v = it.next().ok_or("--order requires asc or desc")?;
                args.order = SortOrder::parse(&v)
                    .ok_or_else(|| format!("unknown --order '{}'", v))?;
            }
            "--threads" => {
                let v = it.next().ok_or("--threads requires a number")?;
                args.threads = v.parse().map_err(|_| format!("invalid --threads '{}'", v))?;
            }
            other if !other.starts_with('-') && args.dupes && args.dupes_scope.is_none() => {
                args.dupes_scope = Some(other.to_string());
            }
            other if !other.starts_with('-') && args.query.is_none() => {
                args.query = Some(other.to_string());
            }
            other => return Err(format!("unknown argument '{}'", other)),
        }
    }
    Ok(args)
}

/// Parse a byte count, optionally with a K/KB, M/MB, or G/GB suffix.
fn parse_size(s: &str) -> Option<u64> {
    let t = s.trim().to_ascii_lowercase();
    let (num, mult) = if let Some(n) = t.strip_suffix("kb").or_else(|| t.strip_suffix('k')) {
        (n, 1024u64)
    } else if let Some(n) = t.strip_suffix("mb").or_else(|| t.strip_suffix('m')) {
        (n, 1024 * 1024)
    } else if let Some(n) = t.strip_suffix("gb").or_else(|| t.strip_suffix('g')) {
        (n, 1024 * 1024 * 1024)
    } else if let Some(n) = t.strip_suffix('b') {
        (n, 1)
    } else {
        (t.as_str(), 1)
    };
    num.trim().parse::<f64>().ok().filter(|v| *v >= 0.0).map(|v| (v * mult as f64) as u64)
}

fn print_help() {
    println!(
        "FindIt {} — fast Windows file search\n\
\n\
USAGE:\n\
  findit [OPTIONS] [QUERY]\n\
\n\
OPTIONS:\n\
  -r, --root <PATH>        Root directory to index (repeatable; default: all fixed drives)\n\
  -q, --query <QUERY>      Run a single query and exit\n\
      --scope <PATH>       Restrict results to paths under <PATH>\n\
  -n, --limit <N>          Maximum results to show (default: 50; 0 = unlimited)\n\
      --sort <FIELD>       relevance | name | path | size | modified | created | ext\n\
      --order <DIR>        asc | desc (default: desc)\n\
      --files-only         Exclude directories from results\n\
      --exclude <PAT>      Exclude directory name or path suffix (repeatable)\n\
      --no-default-excludes  Disable built-in exclusions (WinSxS, node_modules, .git, ...)\n\
      --no-mft             Skip NTFS MFT enumeration and force directory walk\n\
      --cache <PATH>       Override on-disk cache path (default: %LOCALAPPDATA%\\FindIt\\index.bin)\n\
      --no-cache           Disable loading and saving the on-disk index cache\n\
      --reindex            Ignore existing cache and rebuild from disk\n\
      --threads <N>        Worker thread count for directory walk (default: auto)\n\
      --json               Output one-shot query results as JSON\n\
      --serve              Run as a JSON-lines sidecar over stdin/stdout (for FXP)\n\
      --dupes [SCOPE]      Find exact duplicate files (optionally only under SCOPE)\n\
      --min-size <N>       With --dupes, ignore files smaller than N bytes (default: 1)\n\
      --max-groups <N>     With --dupes, show at most N duplicate groups (default: all)\n\
      --hash-cache <PATH>  Override duplicate hash cache (default: %LOCALAPPDATA%\\FindIt\\hashes.bin)\n\
      --no-hash-cache      Do not read or write the duplicate hash cache\n\
      --no-auto-index      With --serve, wait for an explicit \"index\" command\n\
  -V, --version            Print version and exit\n\
  -h, --help               Print this help and exit",
        env!("CARGO_PKG_VERSION")
    );
}

fn print_interactive_help() {
    println!("Commands:");
    println!("  :sort <relevance|name|path|size|modified|created|ext>");
    println!("  :order <asc|desc>");
    println!("  :limit <N>");
    println!("  :scope <PATH|none>");
    println!("  :reindex");
    println!("  :stats");
    println!("  :help");
    println!("  :quit  (or quit / exit / Ctrl+Z)");
}

fn print_results_table(res: &findit::SearchResults<'_>) {
    if res.hits.is_empty() {
        println!("No matches ({:.2} ms).", res.duration.as_secs_f64() * 1000.0);
        return;
    }
    for hit in &res.hits {
        let size_str = if hit.entry.is_dir() {
            "<DIR>".to_string()
        } else {
            format_size(hit.size)
        };
        let date_str = format_timestamp_local(hit.modified);
        println!("{:>10}  {:>16}  {}", size_str, date_str, hit.path);
    }
    let shown = res.hits.len();
    if res.truncated {
        println!(
            "Showing {} of {} matches ({:.2} ms).",
            shown,
            res.total_matched,
            res.duration.as_secs_f64() * 1000.0
        );
    } else {
        println!(
            "{} match{} ({:.2} ms).",
            shown,
            if shown == 1 { "" } else { "es" },
            res.duration.as_secs_f64() * 1000.0
        );
    }
}

fn main() {
    let args = match parse_args() {
        Ok(a) => a,
        Err(e) => {
            eprintln!("error: {}", e);
            eprintln!("Try 'findit --help' for usage.");
            process::exit(2);
        }
    };

    if args.show_help {
        print_help();
        return;
    }
    if args.show_version {
        println!("findit {}", env!("CARGO_PKG_VERSION"));
        return;
    }

    let resolved_cache = if args.use_cache {
        Some(args.cache_path.clone().unwrap_or_else(default_cache_path))
    } else {
        None
    };

    if args.serve {
        let stdin = io::stdin();
        let stdout = io::stdout();
        run_server_with_options(
            stdin.lock(),
            stdout,
            ServerOptions {
                initial_roots: args.roots,
                auto_index: args.auto_index,
                cache_path: resolved_cache,
                use_default_excludes: args.use_default_excludes,
                excludes: args.excludes,
                prefer_mft: args.prefer_mft,
            },
        );
        return;
    }

    let is_tty = io::stdin().is_terminal();

    let index_opts = IndexOptions {
        roots: args.roots.clone(),
        threads: args.threads,
        include_dirs: args.include_dirs,
        skip_reparse_points: true,
        progress_interval: if args.json { 0 } else { 50_000 },
        use_default_excludes: args.use_default_excludes,
        excludes: args.excludes.clone(),
        prefer_mft: args.prefer_mft,
    };

    if !args.json && args.query.is_none() {
        println!("FindIt {} — fast Windows file search", env!("CARGO_PKG_VERSION"));
    }

    if args.dupes {
        run_dupes_cli(&args, &resolved_cache, &index_opts);
        return;
    }

    // Try loading cache first unless --no-cache or --reindex.
    let mut index = None;
    if !args.force_reindex {
        if let Some(ref cp) = resolved_cache {
            if let Ok(cached) = load_cache(cp) {
                if roots_match(&cached.roots, &args.roots) {
                    if !args.json {
                        eprintln!(
                            "Loaded cached index: {} files and {} dirs in {:.1} ms ({}).",
                            cached.stats.files,
                            cached.stats.dirs,
                            cached.stats.duration.as_secs_f64() * 1000.0,
                            cp.display()
                        );
                    }
                    index = Some(cached);
                }
            }
        }
    }

    let mut index = match index {
        Some(idx) => idx,
        None => {
            let progress_cb = if args.json {
                None
            } else {
                Some(move |p: IndexProgress| {
                    eprint!("\rIndexing... {} files, {} dirs", p.files, p.dirs);
                    let _ = io::stderr().flush();
                })
            };
            let built = build_index(&index_opts, progress_cb, None);
            if !args.json {
                eprintln!(
                    "\rIndexed {} files and {} dirs across {} root(s) in {:.2}s [method: {}, excluded dirs: {}, errors: {}].",
                    built.stats.files,
                    built.stats.dirs,
                    built.roots.len(),
                    built.stats.duration.as_secs_f64(),
                    built.stats.method.as_str(),
                    built.stats.excluded_dirs,
                    built.stats.errors
                );
            }
            if let Some(ref cp) = resolved_cache {
                if let Ok(bytes) = save_cache(&built, cp) {
                    if !args.json {
                        eprintln!("Saved index cache ({}) to {}.", format_size(bytes), cp.display());
                    }
                }
            }
            built
        }
    };

    let mut search_opts = SearchOptions {
        scope: args.scope,
        sort: args.sort,
        order: args.order,
        limit: args.limit,
        include_dirs: args.include_dirs,
    };

    if let Some(q_str) = args.query {
        let q = parse_query(&q_str);
        let res = search(&index, &q, &search_opts);
        if args.json {
            println!("{}", format_results_json(None, &res));
        } else {
            print_results_table(&res);
        }
        return;
    }

    if is_tty {
        println!("Type a query to search, ':help' for commands, or 'quit' to exit.");
    }

    let stdin = io::stdin();
    let mut handle = stdin.lock();
    let mut stdout = io::stdout();
    let mut line = String::new();
    loop {
        if is_tty {
            let _ = write!(stdout, "findit> ");
            let _ = stdout.flush();
        }
        line.clear();
        match handle.read_line(&mut line) {
            Ok(0) => break,
            Ok(_) => {}
            Err(_) => break,
        }
        let trimmed = line.trim();
        if trimmed.is_empty() {
            continue;
        }
        match trimmed {
            "quit" | "exit" | ":quit" | ":q" => break,
            ":help" | "help" => {
                print_interactive_help();
                continue;
            }
            ":stats" => {
                println!(
                    "Method: {} | Roots: {} | Files: {} | Dirs: {} | Excluded dirs: {} | Errors: {} | Reparse skipped: {} | Build time: {:.2}s",
                    index.stats.method.as_str(),
                    index.roots.join(", "),
                    index.stats.files,
                    index.stats.dirs,
                    index.stats.excluded_dirs,
                    index.stats.errors,
                    index.stats.skipped_reparse,
                    index.stats.duration.as_secs_f64()
                );
                continue;
            }
            ":reindex" => {
                index = build_index(&index_opts, None::<fn(IndexProgress)>, None);
                if let Some(ref cp) = resolved_cache {
                    let _ = save_cache(&index, cp);
                }
                println!(
                    "Reindexed {} files and {} dirs in {:.2}s [method: {}].",
                    index.stats.files,
                    index.stats.dirs,
                    index.stats.duration.as_secs_f64(),
                    index.stats.method.as_str()
                );
                continue;
            }
            _ => {}
        }

        if let Some(rest) = trimmed.strip_prefix(":sort ") {
            match SortField::parse(rest) {
                Some(f) => {
                    search_opts.sort = f;
                    println!("Sort field: {}", f.as_str());
                }
                None => println!("Unknown sort field '{}'.", rest.trim()),
            }
            continue;
        }
        if let Some(rest) = trimmed.strip_prefix(":order ") {
            match SortOrder::parse(rest) {
                Some(o) => {
                    search_opts.order = o;
                    println!("Sort order: {}", o.as_str());
                }
                None => println!("Unknown sort order '{}' (use asc or desc).", rest.trim()),
            }
            continue;
        }
        if let Some(rest) = trimmed.strip_prefix(":limit ") {
            match rest.trim().parse::<usize>() {
                Ok(n) => {
                    search_opts.limit = n;
                    println!("Result limit: {}", n);
                }
                Err(_) => println!("Invalid limit '{}'.", rest.trim()),
            }
            continue;
        }
        if let Some(rest) = trimmed.strip_prefix(":scope ") {
            let s = rest.trim();
            if s.eq_ignore_ascii_case("none") || s.eq_ignore_ascii_case("all") {
                search_opts.scope = None;
                println!("Scope cleared.");
            } else {
                search_opts.scope = Some(s.to_string());
                println!("Scope: {}", s);
            }
            continue;
        }

        let q = parse_query(trimmed);
        let res = search(&index, &q, &search_opts);
        print_results_table(&res);
    }
}

fn run_dupes_cli(args: &CliArgs, resolved_cache: &Option<PathBuf>, index_opts: &IndexOptions) {
    use findit::duplicates::{
        default_hash_cache_path, find_duplicates, format_dupes_json, DupeOptions, DupeProgress,
    };

    let mut index = None;
    if !args.force_reindex {
        if let Some(ref cp) = resolved_cache {
            if let Ok(cached) = load_cache(cp) {
                if roots_match(&cached.roots, &args.roots) {
                    if !args.json {
                        eprintln!(
                            "Loaded cached index: {} files and {} dirs in {:.1} ms.",
                            cached.stats.files,
                            cached.stats.dirs,
                            cached.stats.duration.as_secs_f64() * 1000.0
                        );
                    }
                    index = Some(cached);
                }
            }
        }
    }
    let index = match index {
        Some(i) => i,
        None => {
            let built = build_index::<fn(IndexProgress)>(index_opts, None, None);
            if let Some(ref cp) = resolved_cache {
                let _ = save_cache(&built, cp);
            }
            built
        }
    };

    let scope = args.dupes_scope.clone().or_else(|| args.scope.clone());
    let opts = DupeOptions {
        scope: scope.clone(),
        min_size: args.min_size,
        cache_path: if args.use_hash_cache {
            Some(
                args.hash_cache_path
                    .clone()
                    .unwrap_or_else(default_hash_cache_path),
            )
        } else {
            None
        },
        max_groups: args.max_groups,
    paths: None,
    };
    let json = args.json;
    let progress = move |p: DupeProgress| {
        if !json {
            eprint!(
                "\r{:<10} {:>8}/{:<8} hashed {} files, {}, cloud skipped {}, hard links skipped {}      ",
                p.stage,
                p.stage_done,
                p.stage_total,
                p.files_hashed,
                format_size(p.bytes_hashed),
                p.cloud_skipped,
                p.hardlinks_skipped
            );
            let _ = io::stderr().flush();
        }
    };
    let res = find_duplicates(&index, &opts, Some(&progress), None);
    if json {
        println!("{}", format_dupes_json(None, &res));
        return;
    }
    eprintln!();
    for g in &res.groups {
        println!(
            "{} copies, {} each, {} wasted",
            g.files.len(),
            format_size(g.size),
            format_size(g.wasted)
        );
        for f in &g.files {
            println!("    {}  {}", format_timestamp_local(f.modified), f.path);
        }
    }
    let st = &res.stats;
    println!(
        "{} duplicate group{} ({} files), {} wasted. Scope: {}.",
        st.groups,
        if st.groups == 1 { "" } else { "s" },
        st.duplicate_files,
        format_size(st.wasted_bytes),
        scope.as_deref().unwrap_or("all indexed drives")
    );
    println!(
        "Scanned {} files in scope: {} same-size candidates, {} partial-hash candidates, {} full-hash candidates; skipped {} cloud placeholders, {} hard links; hash cache hits {} partial / {} full; {} read errors; {:.2}s.",
        st.files_in_scope,
        st.size_candidates,
        st.partial_candidates,
        st.full_candidates,
        st.cloud_skipped,
        st.hardlinks_skipped,
        st.partial_cache_hits,
        st.full_cache_hits,
        st.errors,
        st.duration_ms as f64 / 1000.0
    );
    for d in &st.drives {
        println!(
            "  {} {} ({} threads, {} files fully hashed or checked)",
            d.drive,
            match d.incurs_seek_penalty {
                Some(true) => "HDD",
                Some(false) => "SSD",
                None => "unknown",
            },
            d.threads,
            d.files
        );
    }
}
