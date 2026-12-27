// VirusTotal check by SHA-256 hash. Only hashes leave the computer, never file contents.
// HTTP goes through curl.exe (ships with Windows 10+), so there is no extra crate.
use crate::scan::{Log, NONE, Shared, log_push, rd, wr};
use serde::{Deserialize, Serialize};
use std::collections::HashMap;
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

pub const CLEAN: u8 = 1;
pub const UNKNOWN: u8 = 2; // VirusTotal has never seen this hash
pub const SUSPICIOUS: u8 = 3;
pub const MALICIOUS: u8 = 4;

const MAX_BYTES: u64 = 1 << 30; // hashing a file bigger than this is not worth the wait
const RISKY: &str = "exe;dll;sys;scr;msi;com;bat;cmd;ps1;vbs;vbe;js;jse;wsf;hta;jar;lnk;cpl;docm;xlsm;pptm;dotm;ocx;drv;apk;iso;img;7z;zip;rar";

#[derive(Default)]
pub struct Progress {
    pub total: AtomicU32,
    pub done: AtomicU32,
    pub flagged: AtomicU32,
    pub stop: AtomicBool,
    pub finished: AtomicBool,
    pub note: Mutex<String>,
}

#[derive(Serialize, Deserialize, Clone, Copy)]
struct Entry {
    state: u8,
    mal: u32,
    sus: u32,
}

fn cache_path() -> Option<PathBuf> {
    if let Ok(exe) = std::env::current_exe() {
        let cfg = exe.with_file_name("hdxp.json");
        if cfg.exists() {
            return Some(exe.with_file_name("vt-cache.json"));
        }
    }
    std::env::var_os("APPDATA").map(|a| PathBuf::from(a).join("HDXP").join("vt-cache.json"))
}

fn load_cache() -> HashMap<String, Entry> {
    cache_path().and_then(|p| std::fs::read(p).ok()).and_then(|b| serde_json::from_slice(&b).ok()).unwrap_or_default()
}

fn save_cache(c: &HashMap<String, Entry>) {
    if let Some(p) = cache_path() {
        if let Some(d) = p.parent() {
            let _ = std::fs::create_dir_all(d);
        }
        if let Ok(b) = serde_json::to_vec(c) {
            let _ = std::fs::write(p, b);
        }
    }
}

pub fn sha256_file(path: &Path) -> std::io::Result<String> {
    let mut f = std::fs::File::open(path)?;
    let mut h = Sha256::new();
    let mut buf = vec![0u8; 1 << 20];
    loop {
        let n = f.read(&mut buf)?;
        if n == 0 {
            break;
        }
        h.update(&buf[..n]);
    }
    Ok(h.finish())
}

struct Sha256 {
    s: [u32; 8],
    buf: Vec<u8>,
    len: u64,
}

const K: [u32; 64] = [
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
    0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
    0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
    0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
    0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
];

impl Sha256 {
    fn new() -> Self {
        Self {
            s: [0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19],
            buf: Vec::with_capacity(64),
            len: 0,
        }
    }

    fn block(&mut self, b: &[u8]) {
        let mut w = [0u32; 64];
        for i in 0..16 {
            w[i] = u32::from_be_bytes([b[4 * i], b[4 * i + 1], b[4 * i + 2], b[4 * i + 3]]);
        }
        for i in 16..64 {
            let s0 = w[i - 15].rotate_right(7) ^ w[i - 15].rotate_right(18) ^ (w[i - 15] >> 3);
            let s1 = w[i - 2].rotate_right(17) ^ w[i - 2].rotate_right(19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16].wrapping_add(s0).wrapping_add(w[i - 7]).wrapping_add(s1);
        }
        let mut v = self.s;
        for i in 0..64 {
            let s1 = v[4].rotate_right(6) ^ v[4].rotate_right(11) ^ v[4].rotate_right(25);
            let ch = (v[4] & v[5]) ^ (!v[4] & v[6]);
            let t1 = v[7].wrapping_add(s1).wrapping_add(ch).wrapping_add(K[i]).wrapping_add(w[i]);
            let s0 = v[0].rotate_right(2) ^ v[0].rotate_right(13) ^ v[0].rotate_right(22);
            let maj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
            let t2 = s0.wrapping_add(maj);
            v = [t1.wrapping_add(t2), v[0], v[1], v[2], v[3].wrapping_add(t1), v[4], v[5], v[6]];
        }
        for i in 0..8 {
            self.s[i] = self.s[i].wrapping_add(v[i]);
        }
    }

    fn update(&mut self, mut d: &[u8]) {
        self.len += d.len() as u64;
        if !self.buf.is_empty() {
            let take = (64 - self.buf.len()).min(d.len());
            self.buf.extend_from_slice(&d[..take]);
            d = &d[take..];
            if self.buf.len() < 64 {
                return;
            }
            let b = std::mem::take(&mut self.buf);
            self.block(&b);
        }
        while d.len() >= 64 {
            self.block(&d[..64]);
            d = &d[64..];
        }
        self.buf.extend_from_slice(d);
    }

    fn finish(mut self) -> String {
        let bits = self.len * 8;
        let mut pad = vec![0x80u8];
        while (self.buf.len() + pad.len()) % 64 != 56 {
            pad.push(0);
        }
        pad.extend_from_slice(&bits.to_be_bytes());
        self.update(&pad);
        self.s.iter().map(|x| format!("{x:08x}")).collect()
    }
}

enum Reply {
    Found(Entry),
    Unknown,
    Quota,
    BadKey,
    Failed(String),
}

fn curl_path() -> PathBuf {
    if let Some(sr) = std::env::var_os("SystemRoot") {
        let p = PathBuf::from(sr).join("System32").join("curl.exe");
        if p.exists() {
            return p;
        }
    }
    PathBuf::from("curl.exe")
}

fn lookup(key: &str, hash: &str, vtai: bool) -> Reply {
    // The key goes in through stdin so it never shows on a command line.
    // VTAI (ai.virustotal.com) has the same file endpoint but takes a Bearer agent token.
    let (host, head) = if vtai { ("ai.virustotal.com", "Authorization: Bearer") } else { ("www.virustotal.com", "x-apikey:") };
    let mut cmd = Command::new(curl_path());
    cmd.args(["-s", "-m", "30", "-K", "-", "-w", "\n%{http_code}", &format!("https://{host}/api/v3/files/{hash}")])
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::null());
    #[cfg(windows)]
    std::os::windows::process::CommandExt::creation_flags(&mut cmd, 0x0800_0000); // no console window
    let Ok(mut child) = cmd.spawn() else { return Reply::Failed("curl.exe is not available".into()) };
    if let Some(mut si) = child.stdin.take() {
        let _ = writeln!(si, "header = \"{head} {}\"", key.replace(['"', '\\', '\r', '\n'], ""));
    }
    let Ok(out) = child.wait_with_output() else { return Reply::Failed("curl.exe failed".into()) };
    let text = String::from_utf8_lossy(&out.stdout);
    let (body, code) = text.rsplit_once('\n').unwrap_or(("", ""));
    match code.trim() {
        "200" => {
            let v: serde_json::Value = serde_json::from_str(body).unwrap_or_default();
            let st = &v["data"]["attributes"]["last_analysis_stats"];
            let (mal, sus) = (st["malicious"].as_u64().unwrap_or(0) as u32, st["suspicious"].as_u64().unwrap_or(0) as u32);
            let state = if mal >= 3 { MALICIOUS } else if mal > 0 || sus > 0 { SUSPICIOUS } else { CLEAN };
            Reply::Found(Entry { state, mal, sus })
        }
        "404" => Reply::Unknown,
        "401" | "403" => Reply::BadKey,
        "429" => Reply::Quota,
        "" | "000" => Reply::Failed("no answer (offline?)".into()),
        c => Reply::Failed(format!("HTTP {c}")),
    }
}

fn is_risky(name: &str) -> bool {
    name.rsplit_once('.').is_some_and(|(_, e)| RISKY.split(';').any(|r| r.eq_ignore_ascii_case(e)))
}

/// Files under `id` worth checking (a file itself, or a folder's files).
fn candidates(tree: &Shared, id: u32, all: bool, skip_system: bool) -> Vec<(u32, PathBuf)> {
    let t = rd(tree);
    let win = std::env::var("SystemRoot").ok().map(|w| w.to_lowercase().trim_end_matches('\\').to_string() + "\\");
    let mut out = vec![];
    let mut stack = vec![id];
    while let Some(i) = stack.pop() {
        let n = &t.nodes[i as usize];
        if n.dead {
            continue;
        }
        if skip_system && (n.attrs & 0x4 != 0 || win.as_ref().is_some_and(|w| t.path_of(i).to_string_lossy().to_lowercase().starts_with(w.as_str()))) {
            continue; // FILE_ATTRIBUTE_SYSTEM, or inside the Windows folder
        }
        if n.is_dir {
            stack.extend(n.children.iter().copied());
        } else if n.size > 0 && n.size <= MAX_BYTES && (all || is_risky(&n.name)) {
            out.push((i, t.path_of(i)));
        }
    }
    out
}

/// Sets a file's verdict and raises its folders to at least that level, so a tiny box is findable from above.
fn mark(tree: &Shared, id: u32, state: u8) {
    let mut t = wr(tree);
    t.nodes[id as usize].vt = state;
    if state < SUSPICIOUS {
        return;
    }
    let mut i = t.nodes[id as usize].parent;
    while i != NONE && i != 0 {
        let n = &mut t.nodes[i as usize];
        n.vt = n.vt.max(state);
        i = n.parent;
    }
}

pub fn start(tree: Shared, id: u32, key: String, vtai: bool, all: bool, skip_system: bool, delay: f32, log: Log, ctx: eframe::egui::Context) -> Arc<Progress> {
    let prog = Arc::new(Progress::default());
    let p = prog.clone();
    std::thread::spawn(move || {
        let files = candidates(&tree, id, all, skip_system);
        p.total.store(files.len() as u32, Ordering::Relaxed);
        if files.is_empty() {
            *p.note.lock().unwrap() = if all {
                "no files to check".into()
            } else {
                "no program, script or archive files here (turn on all files in Settings to check others)".into()
            };
        }
        let delay = Duration::from_secs_f32(delay.max(0.0));
        let mut cache = load_cache();
        let mut last: Option<Instant> = None;
        'files: for (n, path) in files {
            if p.stop.load(Ordering::Relaxed) {
                break;
            }
            let Ok(hash) = sha256_file(&path) else {
                p.done.fetch_add(1, Ordering::Relaxed);
                continue; // locked or unreadable: skip quietly
            };
            let entry = match cache.get(&hash) {
                Some(e) => *e,
                None => {
                    let mut retried = false;
                    loop {
                        if let Some(prev) = last {
                            let end = prev + delay;
                            while Instant::now() < end && !p.stop.load(Ordering::Relaxed) {
                                std::thread::sleep(Duration::from_millis(100));
                            }
                        }
                        if p.stop.load(Ordering::Relaxed) {
                            break 'files;
                        }
                        let name = path.file_name().map(|f| f.to_string_lossy().to_string()).unwrap_or_default();
                        *p.note.lock().unwrap() = format!("asking VirusTotal about {name}");
                        last = Some(Instant::now());
                        match lookup(&key, &hash, vtai) {
                            Reply::Found(e) => break e,
                            Reply::Unknown => break Entry { state: UNKNOWN, mal: 0, sus: 0 },
                            Reply::Quota if !retried => {
                                // Per-minute limit: wait a minute once before giving up.
                                retried = true;
                                *p.note.lock().unwrap() = "VirusTotal rate limit reached; waiting 60s to retry...".into();
                                last = Some(Instant::now() + Duration::from_secs(60).saturating_sub(delay));
                            }
                            Reply::Quota => {
                                *p.note.lock().unwrap() = "VirusTotal request limit reached; try again later".into();
                                break 'files;
                            }
                            Reply::BadKey => {
                                *p.note.lock().unwrap() = "VirusTotal rejected the API key".into();
                                break 'files;
                            }
                            Reply::Failed(m) => {
                                *p.note.lock().unwrap() = m;
                                break 'files;
                            }
                        }
                    }
                }
            };
            cache.insert(hash, entry);
            if entry.state >= SUSPICIOUS {
                p.flagged.fetch_add(1, Ordering::Relaxed);
                log_push(&log, format!("VirusTotal: {} flagged by {} engines ({} suspicious)", path.display(), entry.mal, entry.sus));
            }
            mark(&tree, n, entry.state);
            p.done.fetch_add(1, Ordering::Relaxed);
            ctx.request_repaint();
        }
        save_cache(&cache);
        p.finished.store(true, Ordering::Relaxed);
        ctx.request_repaint();
    });
    prog
}

#[cfg(test)]
mod tests {
    use super::*;

    fn hex(d: &[u8]) -> String {
        let mut h = Sha256::new();
        h.update(d);
        h.finish()
    }

    #[test]
    fn sha256_known_vectors() {
        assert_eq!(hex(b""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
        assert_eq!(hex(b"abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        let long = vec![b'a'; 1000];
        let mut h = Sha256::new();
        for c in long.chunks(7) {
            h.update(c);
        }
        assert_eq!(h.finish(), hex(&long)); // chunked == one shot
    }

    #[test]
    fn risky_names() {
        assert!(is_risky("Setup.EXE") && !is_risky("photo.jpg") && !is_risky("noext"));
    }

    #[test]
    fn curl_path_exists_on_windows() {
        let p = curl_path();
        assert!(p.to_string_lossy().to_lowercase().ends_with("curl.exe"));
    }
}
