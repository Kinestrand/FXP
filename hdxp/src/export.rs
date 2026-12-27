// Text export template language and the HDXP snapshot file format.
use crate::scan::{Drive, NONE, Node, Tree};
use crate::settings::ExportConfig;
use crate::treemap::fmt_size;
use std::io::{self, Read, Write};

pub fn local_datetime(ft: u64) -> (String, String) {
    use windows_sys::Win32::Foundation::FILETIME;
    use windows_sys::Win32::Storage::FileSystem::FileTimeToLocalFileTime;
    let src = FILETIME { dwLowDateTime: ft as u32, dwHighDateTime: (ft >> 32) as u32 };
    let mut loc = FILETIME { dwLowDateTime: 0, dwHighDateTime: 0 };
    let ft = if unsafe { FileTimeToLocalFileTime(&src, &mut loc) } != 0 {
        ((loc.dwHighDateTime as u64) << 32) | loc.dwLowDateTime as u64
    } else {
        ft
    };
    let secs = (ft / 10_000_000) as i64 - 11_644_473_600;
    let (days, rem) = (secs.div_euclid(86_400), secs.rem_euclid(86_400));
    // Civil-from-days (Howard Hinnant).
    let z = days + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z - era * 146_097;
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let y = yoe + era * 400 + if m <= 2 { 1 } else { 0 };
    (format!("{y:04}-{m:02}-{d:02}"), format!("{:02}:{:02}:{:02}", rem / 3600, rem % 3600 / 60, rem % 60))
}

pub fn age_text(ft: u64) -> String {
    let s = crate::scan::filetime_now().saturating_sub(ft) / 10_000_000;
    let units = [(31_536_000, "year"), (2_592_000, "month"), (86_400, "day"), (3600, "hour"), (60, "minute"), (1, "second")];
    let mut parts = Vec::new();
    let mut r = s;
    for (u, n) in units {
        if r >= u && parts.len() < 2 {
            let k = r / u;
            r %= u;
            parts.push(format!("{k} {n}{}", if k == 1 { "" } else { "s" }));
        } else if !parts.is_empty() {
            break;
        }
    }
    if parts.is_empty() { "now".into() } else { parts.join(" ") }
}

struct Ctx<'a> {
    t: &'a Tree,
    id: u32,
    nest: usize,
    counts: [usize; 4], // element, file, folder, container
    local: [usize; 4],
}

fn tag_value(c: &Ctx, tag: &str) -> String {
    let t = c.t;
    let nd = &t.nodes[c.id as usize];
    let path = t.path_of(c.id);
    let name = if c.id == 0 { t.display_name(0) } else { nd.name.to_string() };
    let (stem, ext) = match (nd.is_dir, name.rsplit_once('.')) {
        (false, Some((a, b))) => (a.to_string(), b.to_string()),
        _ => (name.clone(), String::new()),
    };
    let date = |ft: u64, i: usize| if i == 0 { local_datetime(ft).0 } else { local_datetime(ft).1 };
    let b = |x: bool| if x { "true" } else { "false" }.to_string();
    let kids = || nd.children.iter().map(|&k| &t.nodes[k as usize]);
    match tag {
        "pathfile" => path.display().to_string(),
        "path" => path.parent().map(|p| p.display().to_string()).unwrap_or_default(),
        "file" => stem,
        "filename" => name,
        "fileext" => ext,
        "size" => fmt_size(nd.size),
        "sizebytes" => nd.size.to_string(),
        "disksize" => fmt_size(nd.disk),
        "disksizebytes" => nd.disk.to_string(),
        "filecreatedate" => date(nd.ctime, 0),
        "filemodifydate" => date(nd.mtime, 0),
        "fileaccessdate" => date(nd.atime, 0),
        "filecreatetime" => date(nd.ctime, 1),
        "filemodifytime" => date(nd.mtime, 1),
        "fileaccesstime" => date(nd.atime, 1),
        "filecreateage" => age_text(nd.ctime),
        "filemodifyage" => age_text(nd.mtime),
        "fileaccessage" => age_text(nd.atime),
        "isfile" => b(!nd.is_dir),
        "isfolder" => b(nd.is_dir && nd.parent != 0 && c.id != 0),
        "iscontainer" => b(nd.is_dir),
        "containsfiles" => b(kids().any(|k| !k.dead && !k.is_dir)),
        "containsfolders" | "containscontainers" => b(kids().any(|k| !k.dead && k.is_dir)),
        "nestinglevel" => c.nest.to_string(),
        "count" => c.counts[0].to_string(),
        "filecount" => c.counts[1].to_string(),
        "foldercount" => c.counts[2].to_string(),
        "containercount" => c.counts[3].to_string(),
        "localcount" => c.local[0].to_string(),
        "localfilecount" => c.local[1].to_string(),
        "localfoldercount" => c.local[2].to_string(),
        "localcontainercount" => c.local[3].to_string(),
        _ => format!("<%{tag}%>"),
    }
}

/// Reads a balanced `{...}` group starting at s[i] == '{'; returns (inner, index after it).
fn group(s: &[char], i: usize) -> Option<(String, usize)> {
    if s.get(i) != Some(&'{') {
        return None;
    }
    let mut depth = 0;
    for j in i..s.len() {
        match s[j] {
            '{' => depth += 1,
            '}' => {
                depth -= 1;
                if depth == 0 {
                    return Some((s[i + 1..j].iter().collect(), j + 1));
                }
            }
            _ => {}
        }
    }
    None
}

fn compare(a: &str, op: &str, b: &str) -> bool {
    let ord = match (a.trim().parse::<f64>(), b.trim().parse::<f64>()) {
        (Ok(x), Ok(y)) => x.partial_cmp(&y).unwrap_or(std::cmp::Ordering::Equal),
        _ => a.cmp(b),
    };
    use std::cmp::Ordering::*;
    match op {
        "==" => ord == Equal,
        "!=" => ord != Equal,
        "<" => ord == Less,
        "<=" => ord != Greater,
        ">" => ord == Greater,
        ">=" => ord != Less,
        _ => false,
    }
}

fn pad(text: String, with: &str, len: usize, left: bool) -> String {
    let chars: Vec<char> = text.chars().collect();
    if chars.len() >= len {
        return if left { chars[chars.len() - len..].iter().collect() } else { chars[..len].iter().collect() };
    }
    let fill: Vec<char> = if with.is_empty() { vec![' '] } else { with.chars().collect() };
    let extra: String = (0..len - chars.len()).map(|i| fill[i % fill.len()]).collect();
    if left { extra + &text } else { text + &extra }
}

fn render(src: &str, c: &Ctx, script: bool) -> String {
    let s: Vec<char> = src.chars().collect();
    let mut out = String::new();
    let mut i = 0;
    while i < s.len() {
        if s[i] == '<' && s.get(i + 1) == Some(&'%') {
            if let Some(end) = src_find(&s, i + 2, "%>") {
                let tag: String = s[i + 2..end].iter().collect();
                out += &tag_value(c, tag.trim().to_lowercase().as_str());
                i = end + 2;
                continue;
            }
        }
        if s[i] == '{' {
            let mut j = i + 1;
            while j < s.len() && s[j] != '{' && s[j] != '}' {
                j += 1;
            }
            let name: String = s[i + 1..j].iter().collect();
            if s.get(j) == Some(&'}') {
                out += match name.as_str() {
                    "&br" => "\r\n",
                    "&tab" => "\t",
                    "&curlyop" => "{",
                    "&curlycl" => "}",
                    "&angleop" => "<",
                    "&anglecl" => ">",
                    _ => "",
                };
                i = j + 1;
                continue;
            }
            match name.as_str() {
                "leftpad" | "rightpad" => {
                    if let Some((a, k)) = group(&s, j) {
                        if let Some((b, k2)) = group(&s, k) {
                            if let Some((n, k3)) = group(&s, k2) {
                                let len = render(&n, c, true).trim().parse().unwrap_or(0);
                                out += &pad(render(&a, c, script), &render(&b, c, script), len, name == "leftpad");
                                i = k3 + 1;
                                continue;
                            }
                        }
                    }
                }
                "nest" => {
                    if let Some((a, k)) = group(&s, j) {
                        out += &render(&a, c, script).repeat(c.nest);
                        i = k + 1;
                        continue;
                    }
                }
                "if" => {
                    if let Some((a, k)) = group(&s, j) {
                        let mut k2 = k;
                        while k2 < s.len() && s[k2] != '{' {
                            k2 += 1;
                        }
                        let op: String = s[k..k2].iter().collect::<String>().trim().to_string();
                        if let Some((b, k3)) = group(&s, k2) {
                            let mut k4 = k3;
                            let (mut yes, mut no) = (String::new(), String::new());
                            if s.get(k4) == Some(&'?') {
                                if let Some((y, k5)) = group(&s, k4 + 1) {
                                    yes = y;
                                    k4 = k5;
                                    if s.get(k4) == Some(&':') {
                                        if let Some((n, k6)) = group(&s, k4 + 1) {
                                            no = n;
                                            k4 = k6;
                                        }
                                    }
                                }
                            }
                            let (va, vb) = (render(&a, c, script), render(&b, c, script));
                            out += &render(if compare(&va, &op, &vb) { &yes } else { &no }, c, script);
                            i = k4 + 1;
                            continue;
                        }
                    }
                }
                _ => {}
            }
        }
        if !(script && matches!(s[i], '\r' | '\n' | '\t')) {
            out.push(s[i]);
        }
        i += 1;
    }
    out
}

fn src_find(s: &[char], from: usize, pat: &str) -> Option<usize> {
    let p: Vec<char> = pat.chars().collect();
    (from..s.len().saturating_sub(p.len() - 1)).find(|&i| s[i..i + p.len()] == p[..])
}

fn run(src: &str, c: &Ctx) -> String {
    match src.strip_prefix("{script}") {
        Some(rest) => render(rest, c, true),
        None => render(src, c, false),
    }
}

/// Live children in display order, keeping only what the filter shows.
fn shown_children(t: &Tree, vis: Option<&[u64]>, id: u32) -> Vec<u32> {
    let mut v: Vec<u32> = t.nodes[id as usize]
        .children
        .iter()
        .copied()
        .filter(|&k| !t.nodes[k as usize].dead && vis.is_none_or(|v| v.get(k as usize).is_some_and(|&x| x > 0)))
        .collect();
    v.sort_by_key(|&k| std::cmp::Reverse(crate::treemap::size_of(t, vis, k)));
    v
}

/// Renders the export; `limit` caps the number of elements (for the preview).
pub fn text(t: &Tree, vis: Option<&[u64]>, root: u32, cfg: &ExportConfig, limit: usize) -> String {
    let mut c = Ctx { t, id: root, nest: 0, counts: [0; 4], local: [0; 4] };
    let mut out = run(&cfg.header, &c);
    let mut stack: Vec<(u32, usize, [usize; 4])> = vec![(root, 0, [0; 4])];
    let mut n = 0;
    // Depth-first, children after their folder; each container keeps its own local counters.
    let mut locals: Vec<[usize; 4]> = vec![[0; 4]];
    while let Some((id, nest, _)) = stack.pop() {
        if n >= limit {
            break;
        }
        while locals.len() > nest + 1 {
            locals.pop();
        }
        let nd = &t.nodes[id as usize];
        c.id = id;
        c.nest = nest;
        c.local = locals[nest];
        out += &run(&cfg.detail, &c);
        n += 1;
        let kind = if nd.is_dir { 2 } else { 1 };
        c.counts[0] += 1;
        c.counts[kind] += 1;
        locals[nest][0] += 1;
        locals[nest][kind] += 1;
        if nd.is_dir {
            c.counts[3] += 1;
            locals[nest][3] += 1;
            locals.push([0; 4]);
            for k in shown_children(t, vis, id).into_iter().rev() {
                stack.push((k, nest + 1, [0; 4]));
            }
        }
    }
    c.id = root;
    c.nest = 0;
    out += &run(&cfg.footer, &c);
    out
}

// ---- Snapshot file: "HDXPSNAP", version, header, then the tree depth first. ----

const MAGIC: &[u8; 8] = b"HDXPSNAP";

fn w64(w: &mut impl Write, v: u64) -> io::Result<()> {
    w.write_all(&v.to_le_bytes())
}
fn wstr(w: &mut impl Write, s: &str) -> io::Result<()> {
    w64(w, s.len() as u64)?;
    w.write_all(s.as_bytes())
}

pub fn save_snapshot(t: &Tree, vis: Option<&[u64]>, root: u32, path: &std::path::Path) -> io::Result<()> {
    let mut w = io::BufWriter::new(std::fs::File::create(path)?);
    w.write_all(MAGIC)?;
    w64(&mut w, 1)?;
    let d = t.drive.unwrap_or_default();
    w64(&mut w, d.total)?;
    w64(&mut w, d.free)?;
    w64(&mut w, t.cluster)?;
    let mut stack = vec![root];
    while let Some(id) = stack.pop() {
        let nd = &t.nodes[id as usize];
        let name = if id == root { t.path_of(id).display().to_string() } else { nd.name.to_string() };
        wstr(&mut w, &name)?;
        let kids = if nd.is_dir { shown_children(t, vis, id) } else { vec![] };
        w.write_all(&[nd.is_dir as u8, nd.tag])?;
        w64(&mut w, nd.attrs as u64)?;
        for v in [nd.size, nd.disk, nd.ctime, nd.mtime, nd.atime, kids.len() as u64] {
            w64(&mut w, v)?;
        }
        stack.extend(kids.into_iter().rev());
    }
    w.flush()
}

fn r64(r: &mut impl Read) -> io::Result<u64> {
    let mut b = [0u8; 8];
    r.read_exact(&mut b)?;
    Ok(u64::from_le_bytes(b))
}

fn bad(m: &str) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, m.to_string())
}

pub fn load_snapshot(path: &std::path::Path) -> io::Result<Tree> {
    let mut r = io::BufReader::new(std::fs::File::open(path)?);
    let mut m = [0u8; 8];
    r.read_exact(&mut m)?;
    if &m != MAGIC {
        return Err(bad("not an HDXP snapshot"));
    }
    if r64(&mut r)? != 1 {
        return Err(bad("unsupported snapshot version"));
    }
    let (total, free, cluster) = (r64(&mut r)?, r64(&mut r)?, r64(&mut r)?);
    let mut t = Tree::new(&[]);
    t.drive = (total > 0).then_some(Drive { total, free });
    t.cluster = cluster.max(1);
    t.snapshot = Some(format!("Snapshot: {}", path.file_name().map(|f| f.to_string_lossy()).unwrap_or_default()));
    // (parent id, children still to read)
    let mut pending: Vec<(u32, u64)> = vec![(0, 1)];
    while let Some(top) = pending.last_mut() {
        if top.1 == 0 {
            pending.pop();
            continue;
        }
        top.1 -= 1;
        let parent = top.0;
        let len = r64(&mut r)?;
        if len > 65_536 {
            return Err(bad("damaged snapshot (name too long)"));
        }
        let mut nb = vec![0u8; len as usize];
        r.read_exact(&mut nb)?;
        let mut fl = [0u8; 2];
        r.read_exact(&mut fl)?;
        let attrs = r64(&mut r)? as u32;
        let mut v = [0u64; 6];
        for x in &mut v {
            *x = r64(&mut r)?;
        }
        if t.nodes.len() > 20_000_000 {
            return Err(bad("damaged snapshot (too many elements)"));
        }
        let is_dir = fl[0] != 0;
        let node = Node {
            name: String::from_utf8_lossy(&nb).into(),
            parent: NONE,
            is_dir,
            tag: fl[1].min(4),
            attrs,
            size: if is_dir { 0 } else { v[0] },
            disk: if is_dir { 0 } else { v[1] },
            ctime: v[2],
            mtime: v[3],
            atime: v[4],
            scanned: true,
            ..Default::default()
        };
        let id = t.attach(parent, vec![node]);
        if is_dir && v[5] > 0 {
            pending.push((id, v[5]));
        }
    }
    Ok(t)
}

/// Loads a plain-text `du` listing (size, TAB or spaces, path per line) into a tree.
/// Legacy binary snapshot formats are NOT supported. Sizes are bytes; `\` and `/` both separate parts.
pub fn load_du_listing(path: &std::path::Path) -> io::Result<Tree> {
    if std::fs::metadata(path)?.len() > 512 << 20 {
        return Err(bad("listing is larger than 512 MB"));
    }
    let raw = std::fs::read(path)?;
    if raw.starts_with(b"HDXPSNAP") {
        return load_snapshot(path);
    }
    let text = String::from_utf8_lossy(&raw);
    let mut rows: Vec<(u64, Vec<&str>)> = Vec::new();
    for line in text.lines() {
        let line = line.trim_start_matches('\u{feff}').trim_end();
        let Some((sz, p)) = line.split_once(|c: char| c.is_whitespace()) else { continue };
        let Ok(sz) = sz.parse::<u64>() else { continue };
        let parts: Vec<&str> = p.trim_start().split(['\\', '/']).filter(|s| !s.is_empty() && *s != ".").collect();
        // Never trust ".." or a drive colon past the first part: such rows could point outside the listing.
        if !parts.is_empty() && !parts.contains(&"..") && !parts[1..].iter().any(|s| s.contains(':')) {
            rows.push((sz, parts));
        }
    }
    if rows.is_empty() {
        return Err(bad("not a du listing (expected size<TAB>path lines; legacy binary snapshots are not supported)"));
    }
    // A path that prefixes another path is a folder; its own du total is ignored.
    let dirs: std::collections::HashSet<Vec<&str>> =
        rows.iter().flat_map(|(_, p)| (1..p.len()).map(|i| p[..i].to_vec())).collect();
    let mut t = Tree::new(&[]);
    t.cluster = 4096;
    t.snapshot = Some(format!("Snapshot: {}", path.file_name().map(|f| f.to_string_lossy()).unwrap_or_default()));
    let mut ids: std::collections::HashMap<Vec<&str>, u32> = std::collections::HashMap::new();
    for (sz, parts) in &rows {
        if dirs.contains(parts) {
            continue;
        }
        let mut parent = 0u32;
        for i in 1..parts.len() {
            let key = parts[..i].to_vec();
            parent = match ids.get(&key) {
                Some(&id) => id,
                None => {
                    let d = Node { name: parts[i - 1].into(), is_dir: true, scanned: true, ..Default::default() };
                    let id = t.attach(parent, vec![d]);
                    ids.insert(key, id);
                    id
                }
            };
        }
        let f = Node {
            name: parts[parts.len() - 1].into(),
            size: *sz,
            disk: sz.saturating_add(4095) / 4096 * 4096,
            scanned: true,
            ..Default::default()
        };
        t.attach(parent, vec![f]);
    }
    Ok(t)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn du_listing_loads() {
        let p = std::env::temp_dir().join(format!("hdxp-du-{}.txt", std::process::id()));
        std::fs::write(&p, "100\tC:\\a\\b.txt\n50\tC:\\a\n7\tC:\\c.bin\n").unwrap();
        let t = load_du_listing(&p).unwrap();
        std::fs::remove_file(&p).ok();
        assert_eq!(t.nodes[0].size, 107);
        assert!(load_du_listing(std::path::Path::new("nope")).is_err());
    }
    #[test]
    fn template_commands() {
        let mut t = Tree::new(&[]);
        let f = Node { name: "a.txt".into(), size: 5, disk: 4096, ..Default::default() };
        t.attach(0, vec![f]);
        let c = Ctx { t: &t, id: 1, nest: 2, counts: [0; 4], local: [0; 4] };
        assert_eq!(run("{script}<%file%>.<%fileext%>{&tab}\n<%sizebytes%>", &c), "a.txt\t5");
        assert_eq!(run("{leftpad{7}{0}{3}}", &c), "007");
        assert_eq!(run("{nest{-}}x", &c), "--x");
        assert_eq!(run("{if{<%sizebytes%>}>{3}?{big}:{small}}", &c), "big");
        assert_eq!(run("{if{<%isfile%>}=={false}?{dir}}", &c), "");
        assert_eq!(run("{if{<%isfile%>}=={true}?{yes}:{no}}", &c), "yes");
        let cfg = crate::settings::Settings::default().exports[1].clone();
        assert!(text(&t, None, 0, &cfg, 100).contains("\"a.txt\",5,4096,"));
    }
}
