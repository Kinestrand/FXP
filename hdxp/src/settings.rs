// Settings with default configuration.
use serde::{Deserialize, Serialize};
use std::path::PathBuf;

#[derive(Serialize, Deserialize, Clone, PartialEq)]
pub struct FileClass {
    pub name: String,
    pub exts: String,
    pub color: [u8; 3],
}

#[derive(Serialize, Deserialize, Clone, PartialEq)]
pub struct ExportConfig {
    pub name: String,
    pub header: String,
    pub detail: String,
    pub footer: String,
}

#[derive(Serialize, Deserialize, Clone, PartialEq)]
#[serde(default)]
pub struct Settings {
    pub refresh_ms: u32,
    pub zoom_steps: u32,
    pub min_px: f32,
    pub detail: u32,
    pub proportions: i32,
    pub sorting: bool,
    pub level_contrast: f32,
    pub halo_levels: u32,
    pub hover: bool,
    pub shadow: bool,
    pub show_free: bool,
    pub show_unknown: bool,
    pub watch: bool,
    pub tooltip_dates: bool,
    pub tooltip_age: bool,
    pub classes_style: bool,
    /// Count named NTFS alternate data streams toward size on disk (off: faster).
    pub include_streams: bool,
    /// Fading outline behind the pointer (mouse trail).
    pub mouse_trail: bool,
    /// Splash screen while HDXP starts (About in Settings still shows it).
    pub show_splash: bool,
    /// VirusTotal API key (the VT_API_KEY environment variable works too).
    pub vt_key: String,
    /// Check every file type, not only programs, scripts and archives.
    pub vt_all: bool,
    /// Use VTAI (ai.virustotal.com, free agent token) instead of a classic VirusTotal API key.
    pub vt_vtai: bool,
    /// Skip Windows' own files: anything under the Windows folder or marked System.
    pub vt_skip_system: bool,
    /// Seconds between lookups; the free key allows 4 a minute.
    pub vt_delay: f32,
    pub classes: Vec<FileClass>,
    pub exports: Vec<ExportConfig>,
}

// Milliseconds per zoom trackbar step.
pub const ZOOM_STEP_MS: f32 = 50.0;

fn class(name: &str, exts: &str, color: [u8; 3]) -> FileClass {
    FileClass { name: name.into(), exts: exts.into(), color }
}

fn export(name: &str, header: &str, detail: &str, footer: &str) -> ExportConfig {
    ExportConfig { name: name.into(), header: header.into(), detail: detail.into(), footer: footer.into() }
}

impl Default for Settings {
    fn default() -> Self {
        Self {
            refresh_ms: 50,
            zoom_steps: 5,
            min_px: 10.0,
            detail: 3,
            proportions: 0,
            sorting: true,
            level_contrast: 10.0,
            halo_levels: 3,
            hover: true,
            mouse_trail: true,
            shadow: true,
            show_free: false,
            show_unknown: false,
            watch: true,
            tooltip_dates: false,
            tooltip_age: true,
            classes_style: false,
            include_streams: false,
            show_splash: true,
            vt_key: String::new(),
            vt_all: false,
            vt_vtai: false,
            vt_skip_system: false,
            vt_delay: 15.5,
            classes: vec![
                class("Video/Movies", "qt;mov;mpeg;mpg;mpe;m1s;mp4;avi;mts;vob;wmv;rm;3gp;mkv", [0xFF, 0x00, 0x00]),
                class("Executables/System files", "exe;dll;sys;ini;msi;log", [0xFF, 0xFF, 0x00]),
                class("Archives/Disk images", "zip;7z;rar;iso", [0x00, 0x00, 0xFF]),
                class("Pictures/Images", "jpg;jpeg;gif;png;tif;tiff;nef;raw;rw2;cr2;bmp;psd", [0x00, 0xFF, 0x00]),
                class(
                    "Audio/Music",
                    "mp2;mp3;wav;ogg;aif;alp;au;3gp;ac3;amr;aac;m4a;wma;aiff;flac;voc",
                    [0xFF, 0x80, 0xC0],
                ),
            ],
            exports: vec![
                export(
                    "Grouped by folder",
                    "{script}Report for <%pathfile%> (<%disksize%>){&br}",
                    "{script}{if{<%isfolder%>}=={true}?{{&br}<%pathfile%>  <%disksize%>{&br}}:{{&tab}<%filename%>{&tab}<%disksize%>{&br}}}",
                    "",
                ),
                export(
                    "CSV (files)",
                    "{script}Path,Name,Logical bytes,Disk bytes,Modified{&br}",
                    "{script}{if{<%isfile%>}=={true}?{\"<%pathfile%>\",\"<%filename%>\",<%sizebytes%>,<%disksizebytes%>,<%filemodifydate%> <%filemodifytime%>{&br}}}",
                    "",
                ),
                export("Indented tree", "", "{script}{nest{    }}<%filename%>  <%disksize%>{&br}", ""),
                export("Plain file list", "", "{script}{if{<%isfile%>}=={true}?{<%pathfile%>{&br}}}", ""),
            ],
        }
    }
}

impl Settings {
    pub fn zoom_secs(&self) -> f32 {
        self.zoom_steps as f32 * ZOOM_STEP_MS / 1000.0
    }
    // Aspect ratio factor from the proportions slider (>= 0 widens, < 0 narrows).
    pub fn ratio(&self) -> f32 {
        let p = self.proportions as f32;
        if p >= 0.0 { 1.0 + 0.1 * p } else { (1.0 + 0.01 * p).max(0.05) }
    }

    // Portable: a hdxp.json beside the program wins; otherwise %APPDATA%\HDXP.
    fn path() -> Option<PathBuf> {
        if let Ok(exe) = std::env::current_exe() {
            let p = exe.with_file_name("hdxp.json");
            if p.exists() {
                return Some(p);
            }
        }
        std::env::var_os("APPDATA").map(|a| PathBuf::from(a).join("HDXP").join("hdxp.json"))
    }

    pub fn load() -> Self {
        Self::path()
            .and_then(|p| std::fs::read(p).ok())
            .and_then(|b| serde_json::from_slice(&b).ok())
            .unwrap_or_default()
    }

    pub fn save(&self) -> Result<(), String> {
        let p = Self::path().ok_or("no settings folder")?;
        if let Some(d) = p.parent() {
            std::fs::create_dir_all(d).map_err(|e| e.to_string())?;
        }
        let s = serde_json::to_vec_pretty(self).map_err(|e| e.to_string())?;
        std::fs::write(&p, s).map_err(|e| e.to_string())
    }

    pub fn class_of(&self, name: &str) -> Option<usize> {
        let ext = name.rsplit_once('.')?.1;
        self.classes
            .iter()
            .position(|c| c.exts.split(';').any(|e| e.trim().eq_ignore_ascii_case(ext)))
    }
}

#[cfg(test)]
mod tests {
    use super::Settings;

    #[test]
    fn old_settings_json_with_removed_fields_loads_cleanly() {
        let old = r#"{
            "refresh_ms": 80,
            "font_pt": 9.5,
            "border_contrast": 40.0,
            "classic_look": true,
            "colors": {
                "drive": [255, 153, 0],
                "folder": [255, 204, 153],
                "file": [153, 204, 255],
                "free": [0, 128, 0],
                "unknown": [128, 128, 128]
            }
        }"#;
        let s: Settings = serde_json::from_str(old).expect("legacy JSON should deserialize");
        assert_eq!(s.refresh_ms, 80);
    }
}
