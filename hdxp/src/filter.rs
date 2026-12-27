// The filter language syntax and parser.
use crate::scan::{NONE, Tree};
use crate::settings::FileClass;

#[derive(Clone)]
enum Cond {
    Mask(String),
    Tag { any: bool, inc: u8, exc: u8 },
    Class(Vec<String>),
}

#[derive(Clone)]
enum Other {
    Size { disk: bool, gt: bool, v: u64 },
    Age { kind: u8, gt: bool, secs: u64 },
    Attr { inc: u32, exc: u32 },
}

#[derive(Clone, Default)]
pub struct Filter {
    includes: Vec<Cond>,
    excludes: Vec<Cond>,
    folder_inc: Vec<String>,
    folder_exc: Vec<String>,
    others: Vec<(bool, Other)>,
    pub uses_tags: bool,
}

/// Case-insensitive `*` / `?` match; both sides already lower case.
pub fn glob(p: &[u8], s: &[u8]) -> bool {
    let (mut pi, mut si, mut star, mut mark) = (0, 0, usize::MAX, 0);
    while si < s.len() {
        if pi < p.len() && (p[pi] == b'?' || p[pi] == s[si]) {
            pi += 1;
            si += 1;
        } else if pi < p.len() && p[pi] == b'*' {
            star = pi;
            pi += 1;
            mark = si;
        } else if star != usize::MAX {
            pi = star + 1;
            mark += 1;
            si = mark;
        } else {
            return false;
        }
    }
    p[pi..].iter().all(|&c| c == b'*')
}

pub fn tag_bit(t: &str) -> Option<u8> {
    Some(match t {
        "1" | "r" | "red" => 1,
        "2" | "y" | "yellow" => 2,
        "3" | "g" | "green" => 4,
        "4" | "b" | "blu" | "blue" => 8,
        _ => return None,
    })
}

fn attr_bit(t: &str) -> Option<u32> {
    let table: [(&[&str], u32); 10] = [
        (&["archive", "archi", "arch", "arc", "ar", "a"], 0x20),
        (&["system", "sys", "s"], 0x4),
        (&["readonly", "rdonly", "ronly", "rdo", "ro", "r"], 0x1),
        (&["hidden", "hidn", "hid", "h"], 0x2),
        (&["compressed", "comprsd", "compr", "cpr", "c"], 0x800),
        (&["encrypted", "encrptd", "encptd", "enc", "e", "crypted", "crypt", "cptd"], 0x4000),
        (&["offline", "off", "ol", "o"], 0x1000),
        (&["temporary", "temp", "tmp", "t"], 0x100),
        (&["notindexed", "notindx", "notidx", "noidx", "nidx", "ni"], 0x2000),
        (&["sparse", "sp"], 0x200),
    ];
    table.iter().find(|(names, _)| names.contains(&t)).map(|x| x.1)
}

/// Splits "red+green-b" or "1,3,-red" into (included?, token) pairs.
fn signed_tokens(spec: &str) -> Vec<(bool, String)> {
    let mut out = Vec::new();
    let mut cur = String::new();
    let mut plus = true;
    for ch in spec.chars() {
        if matches!(ch, '+' | '-' | ',') {
            if !cur.trim().is_empty() {
                out.push((plus, cur.trim().to_string()));
            }
            cur.clear();
            plus = ch != '-';
        } else {
            cur.push(ch);
        }
    }
    if !cur.trim().is_empty() {
        out.push((plus, cur.trim().to_string()));
    }
    out
}

fn parse_tags(spec: &str) -> Result<Cond, String> {
    let (mut any, mut inc, mut exc) = (false, 0u8, 0u8);
    for (plus, t) in signed_tokens(spec) {
        if t == "a" || t == "all" {
            any = true;
            continue;
        }
        let b = tag_bit(&t).ok_or(format!("unknown tag '{t}'"))?;
        if plus { inc |= b } else { exc |= b }
    }
    Ok(Cond::Tag { any, inc, exc })
}

fn size_unit(u: &str) -> Option<u64> {
    Some(match u {
        "" | "b" | "byte" | "bytes" => 1,
        "k" | "kb" => 1 << 10,
        "mb" => 1 << 20,
        "g" | "gb" => 1 << 30,
        "t" | "tb" => 1 << 40,
        _ => return None,
    })
}

fn age_unit(u: &str) -> Option<u64> {
    Some(match u {
        "s" | "sec" | "secs" | "second" | "seconds" => 1,
        "m" | "min" | "mins" | "minute" | "minutes" => 60,
        "h" | "hour" | "hours" => 3600,
        "" | "d" | "day" | "days" => 86_400,
        "w" | "week" | "weeks" => 604_800,
        "mo" | "month" | "months" => 2_592_000,
        "y" | "year" | "years" => 31_536_000,
        _ => return None,
    })
}

fn parse_compare(s: &str) -> Result<Other, String> {
    let at = s.find(['<', '>']).ok_or("expected < or >")?;
    let key = s[..at].trim();
    let gt = &s[at..at + 1] == ">";
    let rest = s[at + 1..].trim_start_matches('=').trim();
    let num_end = rest.find(|c: char| !(c.is_ascii_digit() || c == '.')).unwrap_or(rest.len());
    let num: f64 = rest[..num_end].parse().map_err(|_| format!("bad number in '{s}'"))?;
    let unit = rest[num_end..].trim();
    // Fuzzy keyword match: disk/cluster -> disk size, file/logical/size -> logical size,
    // create/access/modify -> dates. With no keyword the unit decides.
    let k = key.chars().next();
    let size_key = key.starts_with('d') || key.starts_with("cl") || matches!(k, Some('f' | 'l' | 's'));
    let date_key = key.starts_with("cr") || key.starts_with('m') || key.starts_with('a') || (k == Some('c') && !key.starts_with("cl"));
    if size_key || (!date_key && size_unit(unit).is_some()) {
        let mul = size_unit(unit).ok_or(format!("unknown size unit '{unit}'"))?;
        let disk = key.is_empty() || key.starts_with('d') || key.starts_with("cl");
        return Ok(Other::Size { disk, gt, v: (num * mul as f64) as u64 });
    }
    let mul = age_unit(unit).ok_or(format!("unknown unit '{unit}'"))?;
    let kind = match k {
        Some('c') => 0,
        Some('a') => 2,
        _ => 1,
    };
    Ok(Other::Age { kind, gt, secs: (num * mul as f64) as u64 })
}

pub fn parse(text: &str, classes: &[FileClass]) -> Result<Option<Filter>, String> {
    let mut f = Filter::default();
    let mut errors = Vec::new();
    for raw in text.split(';') {
        let mut s = raw.trim().to_lowercase();
        if s.is_empty() {
            continue;
        }
        let neg = s.starts_with('|');
        if neg {
            s = s[1..].trim().to_string();
        }
        let res: Result<(), String> = (|| {
            if let Some(m) = s.strip_prefix('\\') {
                if neg { f.folder_exc.push(m.into()) } else { f.folder_inc.push(m.into()) }
            } else if let Some(r) = s.strip_prefix(':') {
                let cond_or_other = if let Some(x) = r.strip_prefix("tags:").or(r.strip_prefix("tag:")) {
                    Ok(parse_tags(x)?)
                } else if let Some(x) = r.strip_prefix("attrs:").or(r.strip_prefix("attr:")) {
                    let (mut inc, mut exc) = (0, 0);
                    for (plus, t) in signed_tokens(x) {
                        let b = attr_bit(&t).ok_or(format!("unknown attribute '{t}'"))?;
                        if plus { inc |= b } else { exc |= b }
                    }
                    Err(Other::Attr { inc, exc })
                } else if let Some(x) = r.strip_prefix("class:") {
                    let c = classes
                        .iter()
                        .find(|c| c.name.eq_ignore_ascii_case(x.trim()))
                        .ok_or(format!("unknown file class '{x}'"))?;
                    Ok(Cond::Class(c.exts.split(';').map(|e| e.trim().to_lowercase()).filter(|e| !e.is_empty()).collect()))
                } else {
                    Ok(parse_tags(r)?)
                };
                match cond_or_other {
                    Ok(c) => {
                        if matches!(c, Cond::Tag { .. }) {
                            f.uses_tags = true;
                        }
                        if neg { f.excludes.push(c) } else { f.includes.push(c) }
                    }
                    Err(o) => f.others.push((neg, o)),
                }
            } else if s.contains(['<', '>']) {
                f.others.push((neg, parse_compare(&s)?));
            } else if neg {
                f.excludes.push(Cond::Mask(s.clone()));
            } else {
                f.includes.push(Cond::Mask(s.clone()));
            }
            Ok(())
        })();
        if let Err(e) = res {
            errors.push(format!("{}: {e}", raw.trim()));
        }
    }
    if !errors.is_empty() {
        return Err(errors.join("\n"));
    }
    let empty = f.includes.is_empty()
        && f.excludes.is_empty()
        && f.folder_inc.is_empty()
        && f.folder_exc.is_empty()
        && f.others.is_empty();
    Ok((!empty).then_some(f))
}

fn cond_hit(c: &Cond, name: &str, ext: &str, tags: u8) -> bool {
    match c {
        Cond::Mask(m) => glob(m.as_bytes(), name.as_bytes()),
        Cond::Tag { any, inc, exc } => {
            let ok = if *any { tags != 0 } else if *inc == 0 { true } else { tags & inc != 0 };
            ok && tags & exc == 0
        }
        Cond::Class(exts) => exts.iter().any(|e| e == ext),
    }
}

/// Visible (filtered) disk size per node, and whether each folder matched a folder mask.
pub fn compute(t: &Tree, f: &Filter) -> (Vec<u64>, Vec<bool>) {
    let n = t.nodes.len();
    let mut tags = vec![0u8; n];
    let mut fin = vec![false; n];
    let mut fex = vec![false; n];
    let mut hit = vec![false; n];
    let now = crate::scan::filetime_now();
    for i in 0..n {
        let nd = &t.nodes[i];
        let (pt, pi, pe) = if nd.parent == NONE {
            (0, false, false)
        } else {
            let p = nd.parent as usize;
            (tags[p], fin[p], fex[p])
        };
        tags[i] = pt | if nd.tag > 0 { 1 << (nd.tag - 1) } else { 0 };
        if nd.is_dir && i != 0 {
            let name = nd.name.to_lowercase();
            hit[i] = f.folder_inc.iter().any(|m| glob(m.as_bytes(), name.as_bytes()));
            fin[i] = pi || hit[i];
            fex[i] = pe || f.folder_exc.iter().any(|m| glob(m.as_bytes(), name.as_bytes()));
        } else {
            fin[i] = pi;
            fex[i] = pe;
        }
    }
    let mut vis = vec![0u64; n];
    for i in (1..n).rev() {
        let nd = &t.nodes[i];
        if nd.dead {
            continue;
        }
        if !nd.is_dir && file_passes(f, nd, tags[i], fin[i], fex[i], now) {
            vis[i] = nd.disk;
        }
        if vis[i] > 0 {
            vis[nd.parent as usize] += vis[i];
        }
    }
    (vis, hit)
}

fn file_passes(f: &Filter, nd: &crate::scan::Node, tags: u8, fin: bool, fex: bool, now: u64) -> bool {
    if fex || (!f.folder_inc.is_empty() && !fin) {
        return false;
    }
    let name = nd.name.to_lowercase();
    let ext = name.rsplit_once('.').map(|x| x.1).unwrap_or("");
    if !f.includes.is_empty() && !f.includes.iter().any(|c| cond_hit(c, &name, ext, tags)) {
        return false;
    }
    if f.excludes.iter().any(|c| cond_hit(c, &name, ext, tags)) {
        return false;
    }
    f.others.iter().all(|(neg, o)| {
        let r = match o {
            Other::Size { disk, gt, v } => {
                let s = if *disk { nd.disk } else { nd.size };
                if *gt { s > *v } else { s < *v }
            }
            Other::Age { kind, gt, secs } => {
                let ft = [nd.ctime, nd.mtime, nd.atime][*kind as usize];
                let age = now.saturating_sub(ft) / 10_000_000;
                if *gt { age > *secs } else { age < *secs }
            }
            Other::Attr { inc, exc } => (*inc == 0 || nd.attrs & inc != 0) && nd.attrs & exc == 0,
        };
        r != *neg
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn globbing_and_parsing() {
        assert!(glob(b"*.jpg", b"photo.jpg"));
        assert!(!glob(b"*.jpg", b"photo.jpeg"));
        assert!(glob(b"a?c*", b"abcdef"));
        let c = crate::settings::Settings::default().classes;
        assert!(parse("*.jpg;*.gif;>100kb;<6months", &c).unwrap().is_some());
        assert!(parse("|:tag:1,3,-red;:attr:+a-ro,h;\\temp;:class:audio/music", &c).unwrap().is_some());
        assert!(parse(":class:nope", &c).is_err());
        assert!(parse("", &c).unwrap().is_none());
        match parse_compare("size > 10 mb").unwrap() {
            Other::Size { disk, gt, v } => assert!(!disk && gt && v == 10 << 20),
            _ => panic!(),
        }
        match parse_compare("a>1year").unwrap() {
            Other::Age { kind, gt, secs } => assert!(kind == 2 && gt && secs == 31_536_000),
            _ => panic!(),
        }
    }
}
