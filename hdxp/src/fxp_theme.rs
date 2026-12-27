// Reads FXP's theme and text size from %APPDATA%\FXP\settings.ini.
use eframe::egui::{self, Color32, FontId, Stroke, TextStyle, Vec2, vec2};
use std::path::PathBuf;
use std::time::SystemTime;

pub const FONT_MIN: f32 = 8.0;
pub const FONT_MAX: f32 = 22.0;
pub const FONT_DEFAULT: f32 = 13.0;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct FxpTheme {
    pub app: Color32,
    pub side: Color32,
    pub panel: Color32,
    pub alt: Color32,
    pub active: Color32,
    pub selline: Color32,
    pub selfill: Color32,
    pub ok: Color32,
    pub warn: Color32,
    pub folder: Color32,
    pub text: Color32,
    pub dim: Color32,
    pub line: Color32,
    pub file: Color32,
}

const fn c(hex: u32) -> Color32 {
    Color32::from_rgb(((hex >> 16) & 0xFF) as u8, ((hex >> 8) & 0xFF) as u8, (hex & 0xFF) as u8)
}

const fn theme_from_hex(v: [u32; 14]) -> FxpTheme {
    FxpTheme {
        app: c(v[0]),
        side: c(v[1]),
        panel: c(v[2]),
        alt: c(v[3]),
        active: c(v[4]),
        selline: c(v[5]),
        selfill: c(v[6]),
        ok: c(v[7]),
        warn: c(v[8]),
        folder: c(v[9]),
        text: c(v[10]),
        dim: c(v[11]),
        line: c(v[12]),
        file: c(v[13]),
    }
}

pub const PRESETS: [FxpTheme; 7] = [
    // Blackmagic
    theme_from_hex([0x0C0E12, 0x0F1217, 0x13161C, 0x161921, 0x2F6FD6, 0x388BFD, 0x162C4B, 0x22C55E, 0xEF4444, 0xE3B341, 0xE6EDF3, 0x8B949E, 0x1F2430, 0x6E7681]),
    // Midnight
    theme_from_hex([0x0A0F1E, 0x0D1426, 0x111A30, 0x141F3A, 0x4C7DFF, 0x6C9BFF, 0x1B2D5C, 0x34D399, 0xF87171, 0xF2C14E, 0xE4ECFF, 0x8497C0, 0x1D2A4A, 0x5C6C94]),
    // Graphite
    theme_from_hex([0x121212, 0x181818, 0x1E1E1E, 0x222222, 0x8A8A8A, 0xB0B0B0, 0x333333, 0x4ADE80, 0xF87171, 0xD9A441, 0xEDEDED, 0x9A9A9A, 0x2C2C2C, 0x6A6A6A]),
    // Ember
    theme_from_hex([0x120C0A, 0x181010, 0x1E1512, 0x231A16, 0xD9622B, 0xFF8A4C, 0x4A2414, 0x84CC16, 0xEF4444, 0xF5B942, 0xF3E9E2, 0xA8958A, 0x2E211B, 0x7A685E]),
    // Forest
    theme_from_hex([0x090F0C, 0x0D1511, 0x111C16, 0x14211A, 0x2FA66A, 0x4CD98F, 0x14402B, 0x4ADE80, 0xF87171, 0xE3B341, 0xE3F2EA, 0x84A395, 0x1B2C23, 0x587566]),
    // Violet Night
    theme_from_hex([0x0D0B14, 0x120F1C, 0x181425, 0x1C1730, 0x8B5CF6, 0xA78BFA, 0x2E1F5C, 0x34D399, 0xF87171, 0xF0C05A, 0xEEE9FF, 0x9A90BD, 0x261F3D, 0x6B6290]),
    // Onyx
    theme_from_hex([0x000000, 0x090909, 0x171717, 0x212121, 0x3B82F6, 0x60A5FA, 0x1E3A5F, 0x22C55E, 0xEF4444, 0xE3B341, 0xF2F2F2, 0x9CA3AF, 0x333333, 0x6B7280]),
];

pub const DEFAULT_CC: [u32; 5] = [0x0C0E12, 0x13161C, 0x2F6FD6, 0xE6EDF3, 0x1F2430];

fn mix_u32(a: u32, b: u32, t: f32) -> u32 {
    let mut o = 0u32;
    for s in [16, 8, 0] {
        let ca = ((a >> s) & 0xFF) as f32;
        let cb = ((b >> s) & 0xFF) as f32;
        let ch = (ca * (1.0 - t) + cb * t + 0.5) as u32;
        o |= (ch & 0xFF) << s;
    }
    o
}

pub fn build_custom(cc: [u32; 5]) -> FxpTheme {
    let [bg, pn, ac, tx, ln] = cc;
    theme_from_hex([
        bg,
        mix_u32(bg, pn, 0.5),
        pn,
        mix_u32(pn, tx, 0.05),
        ac,
        mix_u32(ac, 0xFFFFFF, 0.25),
        mix_u32(pn, ac, 0.35),
        0x22C55E,
        0xEF4444,
        0xE3B341,
        tx,
        mix_u32(tx, bg, 0.45),
        ln,
        mix_u32(tx, bg, 0.6),
    ])
}

#[derive(Clone, Copy, PartialEq, Debug)]
pub struct FxpAppearance {
    pub theme: FxpTheme,
    pub font_px: f32,
}

impl Default for FxpAppearance {
    fn default() -> Self {
        Self { theme: PRESETS[0], font_px: FONT_DEFAULT }
    }
}

pub fn ini_path() -> Option<PathBuf> {
    std::env::var_os("APPDATA").map(|a| PathBuf::from(a).join("FXP").join("settings.ini"))
}

pub fn ini_mtime() -> Option<SystemTime> {
    ini_path().and_then(|p| std::fs::metadata(p).ok()).and_then(|m| m.modified().ok())
}

fn decode_ini_text(bytes: &[u8]) -> String {
    if bytes.starts_with(&[0xFF, 0xFE]) {
        let units: Vec<u16> = bytes[2..].chunks_exact(2).map(|c| u16::from_le_bytes([c[0], c[1]])).collect();
        String::from_utf16_lossy(&units)
    } else if bytes.starts_with(&[0xFE, 0xFF]) {
        let units: Vec<u16> = bytes[2..].chunks_exact(2).map(|c| u16::from_be_bytes([c[0], c[1]])).collect();
        String::from_utf16_lossy(&units)
    } else {
        let s = String::from_utf8_lossy(bytes);
        s.strip_prefix('\u{feff}').unwrap_or(&s).to_string()
    }
}

pub fn parse_ini(bytes: &[u8]) -> FxpAppearance {
    let text = decode_ini_text(bytes);
    let mut in_fxp = false;
    let mut theme_idx: usize = 0;
    let mut cc = DEFAULT_CC;
    let mut font_px = FONT_DEFAULT;

    for raw in text.lines() {
        let line = raw.trim();
        if line.is_empty() || line.starts_with(';') || line.starts_with('#') {
            continue;
        }
        if line.starts_with('[') && line.ends_with(']') {
            in_fxp = line[1..line.len() - 1].trim().eq_ignore_ascii_case("fxp");
            continue;
        }
        if !in_fxp {
            continue;
        }
        let Some((k, v)) = line.split_once('=') else { continue };
        let key = k.trim();
        let val = v.trim();
        if key.eq_ignore_ascii_case("theme") {
            if let Ok(n) = val.parse::<i64>() {
                theme_idx = n.clamp(0, PRESETS.len() as i64) as usize;
            }
        } else if key.eq_ignore_ascii_case("font") {
            if let Ok(f) = val.parse::<f32>() {
                if f.is_finite() {
                    font_px = f.clamp(FONT_MIN, FONT_MAX);
                }
            }
        } else {
            for (i, ck) in ["cc_bg", "cc_panel", "cc_accent", "cc_text", "cc_line"].iter().enumerate() {
                if key.eq_ignore_ascii_case(ck) {
                    if let Ok(n) = val.parse::<i64>() {
                        cc[i] = (n as u32) & 0xFFFFFF;
                    }
                    break;
                }
            }
        }
    }

    let theme = if theme_idx < PRESETS.len() { PRESETS[theme_idx] } else { build_custom(cc) };
    FxpAppearance { theme, font_px }
}

pub fn load() -> FxpAppearance {
    ini_path().and_then(|p| std::fs::read(p).ok()).map(|b| parse_ini(&b)).unwrap_or_default()
}

fn luminance(col: Color32) -> f32 {
    0.299 * col.r() as f32 + 0.587 * col.g() as f32 + 0.114 * col.b() as f32
}

fn contrast_ink(col: Color32) -> Color32 {
    if luminance(col) > 150.0 { Color32::from_rgb(18, 20, 24) } else { Color32::from_rgb(240, 242, 246) }
}

impl FxpAppearance {
    pub fn treemap_font_px(&self) -> f32 {
        (self.font_px * 0.85).clamp(7.0, 22.0)
    }

    pub fn apply_to_egui(&self, ctx: &egui::Context) {
        let th = &self.theme;
        let mut v = if luminance(th.app) > 150.0 { egui::Visuals::light() } else { egui::Visuals::dark() };
        v.panel_fill = th.side;
        v.window_fill = th.panel;
        v.extreme_bg_color = th.app;
        v.faint_bg_color = th.alt;
        v.window_stroke = Stroke::new(1.0, th.line);
        v.weak_text_color = Some(th.dim);
        v.override_text_color = Some(th.text);
        v.selection.bg_fill = th.selfill;
        v.selection.stroke = Stroke::new(1.0, th.selline);

        v.widgets.noninteractive.bg_fill = th.panel;
        v.widgets.noninteractive.weak_bg_fill = th.side;
        v.widgets.noninteractive.bg_stroke = Stroke::new(1.0, th.line);
        v.widgets.noninteractive.fg_stroke = Stroke::new(1.0, th.dim);

        v.widgets.inactive.bg_fill = th.alt;
        v.widgets.inactive.weak_bg_fill = th.panel;
        v.widgets.inactive.bg_stroke = Stroke::new(1.0, th.line);
        v.widgets.inactive.fg_stroke = Stroke::new(1.0, th.text);

        v.widgets.hovered.bg_fill = th.selfill;
        v.widgets.hovered.weak_bg_fill = th.selfill;
        v.widgets.hovered.bg_stroke = Stroke::new(1.0, th.selline);
        v.widgets.hovered.fg_stroke = Stroke::new(1.5, th.text);

        v.widgets.active.bg_fill = th.active;
        v.widgets.active.weak_bg_fill = th.active;
        v.widgets.active.bg_stroke = Stroke::new(1.0, th.selline);
        v.widgets.active.fg_stroke = Stroke::new(1.5, contrast_ink(th.active));

        v.widgets.open.bg_fill = th.selfill;
        v.widgets.open.weak_bg_fill = th.panel;
        v.widgets.open.bg_stroke = Stroke::new(1.0, th.selline);
        v.widgets.open.fg_stroke = Stroke::new(1.0, th.text);

        ctx.set_visuals(v);
        let body = self.font_px.clamp(FONT_MIN, FONT_MAX);
        let small = (body * 0.85).max(8.0);
        let heading = (body * 1.35).max(body + 4.0);
        let mono = (body - 1.0).max(8.0);
        ctx.all_styles_mut(|st| {
            st.spacing.item_spacing = vec2(6.0, 6.0);
            st.spacing.button_padding = Vec2::new(8.0, 4.0);
            st.text_styles.insert(TextStyle::Body, FontId::proportional(body));
            st.text_styles.insert(TextStyle::Button, FontId::proportional(body));
            st.text_styles.insert(TextStyle::Small, FontId::proportional(small));
            st.text_styles.insert(TextStyle::Heading, FontId::proportional(heading));
            st.text_styles.insert(TextStyle::Monospace, FontId::monospace(mono));
        });
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn empty_ini_defaults_to_blackmagic_13px() {
        let a = parse_ini(b"");
        assert_eq!(a.theme, PRESETS[0]);
        assert_eq!(a.font_px, 13.0);
    }

    #[test]
    fn presets_load_by_index() {
        for (i, preset) in PRESETS.iter().enumerate() {
            let ini = format!("[FXP]\ntheme={i}\nfont=15\n");
            let a = parse_ini(ini.as_bytes());
            assert_eq!(a.theme, *preset);
            assert_eq!(a.font_px, 15.0);
        }
    }

    #[test]
    fn custom_theme_matches_fxp_build_custom() {
        let ini = "[FXP]\ntheme=7\ncc_bg=790034\ncc_panel=1250844\ncc_accent=3108822\ncc_text=15134195\ncc_line=2040880\n";
        let a = parse_ini(ini.as_bytes());
        assert_eq!(a.theme, build_custom([790034, 1250844, 3108822, 15134195, 2040880]));
        assert_eq!(a.theme.app, Color32::from_rgb(0x0C, 0x0E, 0x12));
        assert_eq!(a.theme.panel, Color32::from_rgb(0x13, 0x16, 0x1C));
        assert_eq!(a.theme.active, Color32::from_rgb(0x2F, 0x6F, 0xD6));
    }

    #[test]
    fn utf16_le_bom_ini_decodes() {
        let text = "[FXP]\r\ntheme=3\r\nfont=17\r\n";
        let mut bytes = vec![0xFF, 0xFE];
        for u in text.encode_utf16() {
            bytes.extend_from_slice(&u.to_le_bytes());
        }
        let a = parse_ini(&bytes);
        assert_eq!(a.theme, PRESETS[3]);
        assert_eq!(a.font_px, 17.0);
    }

    #[test]
    fn font_is_clamped() {
        assert_eq!(parse_ini(b"[FXP]\nfont=4\n").font_px, FONT_MIN);
        assert_eq!(parse_ini(b"[FXP]\nfont=14\n").font_px, 14.0);
        assert_eq!(parse_ini(b"[FXP]\nfont=99\n").font_px, FONT_MAX);
    }
}
