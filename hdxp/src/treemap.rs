// Squarified treemap layout and painting.
use crate::fxp_theme::FxpTheme;
use crate::scan::{NONE, Tree};
use crate::settings::Settings;
use eframe::egui::{Align2, Color32, FontId, Painter, Pos2, Rect, Shape, StrokeKind, pos2, vec2};

pub const FREE: u32 = u32::MAX - 1;
pub const UNKNOWN: u32 = u32::MAX - 2;
const REST: u32 = u32::MAX - 3;

#[derive(Clone, Copy)]
pub struct Item {
    pub id: u32,
    pub rect: Rect,
    pub depth: u16,
    pub open: bool, // folder whose children are drawn (shows a title band)
}

pub struct Params<'a> {
    pub min_px: f32,
    pub detail: u32,
    pub header: f32,
    pub sorting: bool,
    pub ratio: f32,
    pub free: u64,
    pub unknown: u64,
    pub selected: u32,
    pub vis: Option<&'a [u64]>,
}

pub fn size_of(t: &Tree, vis: Option<&[u64]>, id: u32) -> u64 {
    match vis {
        // Nodes added since the last filter pass are not shown until the next one.
        Some(v) => v.get(id as usize).copied().unwrap_or(0),
        None => t.nodes[id as usize].disk,
    }
}

/// Lays out `sizes` (already in the wanted order) inside `r`.
fn squarify(sizes: &[f64], r: Rect, ratio: f32) -> Vec<Rect> {
    let total: f64 = sizes.iter().sum();
    let mut out = Vec::with_capacity(sizes.len());
    if total <= 0.0 || r.width() <= 0.0 || r.height() <= 0.0 {
        return vec![Rect::NOTHING; sizes.len()];
    }
    // Proportions: lay out in a stretched space, then squeeze back (ratio > 1 favors wide boxes).
    let ratio = ratio as f64;
    let (mut x, mut y, mut w, mut h) = (0.0f64, 0.0f64, r.width() as f64 / ratio, r.height() as f64);
    let scale = w * h / total;
    let worst = |sum: f64, mn: f64, mx: f64, side: f64| {
        let s2 = side * side;
        let q = sum * sum;
        (s2 * mx / q).max(q / (s2 * mn))
    };
    let mut i = 0;
    while i < sizes.len() {
        let side = w.min(h).max(1e-9);
        let a0 = sizes[i] * scale;
        let (mut sum, mut mn, mut mx) = (a0, a0, a0);
        let mut cur = worst(sum, mn, mx, side);
        let mut j = i + 1;
        while j < sizes.len() {
            let a = sizes[j] * scale;
            let (s2, mn2, mx2) = (sum + a, mn.min(a), mx.max(a));
            let nw = worst(s2, mn2, mx2, side);
            if nw > cur {
                break;
            }
            (sum, mn, mx, cur) = (s2, mn2, mx2, nw);
            j += 1;
        }
        if w >= h {
            let cw = if h > 0.0 { sum / h } else { 0.0 };
            let mut yy = y;
            for k in i..j {
                let hh = if cw > 0.0 { sizes[k] * scale / cw } else { 0.0 };
                out.push((x, yy, cw, hh));
                yy += hh;
            }
            x += cw;
            w -= cw;
        } else {
            let rh = if w > 0.0 { sum / w } else { 0.0 };
            let mut xx = x;
            for k in i..j {
                let ww = if rh > 0.0 { sizes[k] * scale / rh } else { 0.0 };
                out.push((xx, y, ww, rh));
                xx += ww;
            }
            y += rh;
            h -= rh;
        }
        i = j;
    }
    out.into_iter()
        .map(|(x, y, w, h)| {
            Rect::from_min_size(
                pos2(r.min.x + (x * ratio) as f32, r.min.y + y as f32),
                vec2((w * ratio) as f32, h as f32),
            )
        })
        .collect()
}

pub fn layout(t: &Tree, root: u32, rect: Rect, p: &Params) -> Vec<Item> {
    let mut out = Vec::new();
    place(t, root, rect, 0, p, &mut out, true);
    out
}

fn place(t: &Tree, id: u32, rect: Rect, depth: u16, p: &Params, out: &mut Vec<Item>, is_root: bool) {
    let idx = out.len();
    out.push(Item { id, rect, depth, open: false });
    if id >= REST || !t.nodes[id as usize].is_dir {
        return;
    }
    // The selected element always shows its children, so a click "digs" one level deeper.
    let on_path = p.selected != NONE && t.is_ancestor(id, p.selected);
    if depth as u32 >= p.detail && !on_path {
        return;
    }
    let pad = 2.0;
    if rect.width() < p.min_px * 2.0 || rect.height() < p.header + p.min_px + pad {
        return;
    }
    let content = Rect::from_min_max(rect.min + vec2(pad, p.header), rect.max - vec2(pad, pad));
    let mut kids: Vec<(u64, u32)> = t.nodes[id as usize]
        .children
        .iter()
        .map(|&c| (size_of(t, p.vis, c), c))
        .filter(|x| x.0 > 0)
        .collect();
    if is_root {
        if p.free > 0 {
            kids.push((p.free, FREE));
        }
        if p.unknown > 0 {
            kids.push((p.unknown, UNKNOWN));
        }
    }
    if kids.is_empty() {
        return;
    }
    if p.sorting {
        kids.sort_unstable_by(|a, b| b.0.cmp(&a.0));
        // Fold the long tail of too-small elements into one undrawn block.
        let total: u64 = kids.iter().map(|k| k.0).sum();
        let per_byte = content.area() as f64 / total as f64;
        let tiny = (p.min_px * p.min_px * 0.5) as f64;
        if let Some(cut) = kids.iter().position(|k| k.0 as f64 * per_byte < tiny) {
            let rest: u64 = kids[cut..].iter().map(|k| k.0).sum();
            kids.truncate(cut);
            kids.push((rest, REST));
        }
    }
    out[idx].open = true;
    let sizes: Vec<f64> = kids.iter().map(|k| k.0 as f64).collect();
    let rects = squarify(&sizes, content, p.ratio);
    for ((_, c), r) in kids.into_iter().zip(rects) {
        if c == REST || r.width() < p.min_px || r.height() < p.min_px {
            continue;
        }
        place(t, c, r, depth + 1, p, out, false);
    }
}

pub fn fmt_size(b: u64) -> String {
    const U: [&str; 5] = ["bytes", "KB", "MB", "GB", "TB"];
    let mut v = b as f64;
    let mut i = 0;
    while v >= 1024.0 && i < 4 {
        v /= 1024.0;
        i += 1;
    }
    if i == 0 { format!("{b} bytes") } else { format!("{v:.1} {}", U[i]) }
}

fn rgb(c: [u8; 3]) -> Color32 {
    Color32::from_rgb(c[0], c[1], c[2])
}

fn mix(a: Color32, b: Color32, t: f32) -> Color32 {
    let l = |x: u8, y: u8| (x as f32 + (y as f32 - x as f32) * t) as u8;
    Color32::from_rgb(l(a.r(), b.r()), l(a.g(), b.g()), l(a.b(), b.b()))
}

pub const TAG_COLORS: [Color32; 4] = [
    Color32::from_rgb(230, 40, 40),
    Color32::from_rgb(250, 210, 0),
    Color32::from_rgb(40, 190, 60),
    Color32::from_rgb(40, 110, 240),
];

pub struct Look<'a> {
    pub s: &'a Settings,
    pub theme: &'a FxpTheme,
    pub font_px: f32,
    pub halo: &'a [u32],
    pub selected: u32,
    pub now: f32,
    pub header: f32,
}

/// Outline color for a VirusTotal verdict: amber suspicious, red malicious.
fn vt_color(vt: u8) -> Color32 {
    if vt >= crate::vt::MALICIOUS { Color32::from_rgb(235, 40, 50) } else { Color32::from_rgb(255, 200, 0) }
}

pub fn folder_color(theme: &FxpTheme, depth: u16, level_contrast: f32) -> Color32 {
    let base = mix(theme.panel, theme.line, 0.45);
    let t = (depth.min(8) as f32 * level_contrast * 0.004).clamp(0.0, 0.45);
    mix(base, theme.text, t)
}

fn box_color(t: &Tree, it: &Item, look: &Look) -> Color32 {
    match it.id {
        FREE => look.theme.ok,
        UNKNOWN => look.theme.file,
        id => {
            let nd = &t.nodes[id as usize];
            if nd.is_dir {
                folder_color(look.theme, it.depth, look.s.level_contrast)
            } else if look.s.classes_style {
                let c = look.s.class_of(&nd.name).map(|i| rgb(look.s.classes[i].color));
                c.map(|c| mix(c, look.theme.panel, 0.25)).unwrap_or(look.theme.active)
            } else {
                look.theme.active
            }
        }
    }
}

pub fn ink_on(c: Color32) -> Color32 {
    let lum = 0.299 * c.r() as f32 + 0.587 * c.g() as f32 + 0.114 * c.b() as f32;
    if lum > 150.0 { Color32::from_rgb(18, 20, 24) } else { Color32::from_rgb(240, 242, 246) }
}

fn radius(r: Rect) -> f32 {
    if r.width().min(r.height()) > 24.0 { 4.0 } else { 2.0 }
}

fn fill(shapes: &mut Vec<Shape>, t: &Tree, it: &Item, r: Rect, look: &Look) {
    let halo = if look.s.hover { look.halo.iter().position(|&h| h == it.id) } else { None };
    let r = r.shrink(1.0);
    if r.width() <= 0.0 || r.height() <= 0.0 {
        return;
    }
    let mut c = box_color(t, it, look);
    match halo {
        Some(0) => c = mix(c, look.theme.text, 0.18),
        Some(k) => c = mix(c, look.theme.text, 0.06 / k as f32),
        None => {}
    }
    shapes.push(Shape::rect_filled(r, radius(r), c));
    if halo == Some(0) {
        shapes.push(Shape::rect_stroke(r, radius(r), (1.0, look.theme.selline.gamma_multiply(0.7)), StrokeKind::Inside));
    }
    if it.id < REST {
        let nd = &t.nodes[it.id as usize];
        if nd.changed > 0.0 && look.now - nd.changed < 3.0 {
            let a = ((look.now - nd.changed) * 6.0).sin().abs() * 0.5;
            shapes.push(Shape::rect_filled(r, radius(r), look.theme.folder.gamma_multiply(a)));
        }
        if nd.vt >= crate::vt::SUSPICIOUS {
            shapes.push(Shape::rect_stroke(r, radius(r), (2.5, vt_color(nd.vt)), StrokeKind::Inside));
        }
        if nd.tag > 0 && r.width() > 10.0 && r.height() > 10.0 {
            let rad = (look.header * 0.22).clamp(2.5, 5.0);
            let at = pos2(r.max.x - rad - 3.0, r.min.y + rad + 3.0);
            shapes.push(Shape::circle_filled(at, rad, TAG_COLORS[nd.tag as usize - 1]));
        }
    }
}

#[allow(clippy::too_many_arguments)]
fn label(p: &Painter, t: &Tree, it: &Item, r: Rect, font: &FontId, look: &Look, vis: Option<&[u64]>, free: u64, unknown: u64) {
    let (name, size) = match it.id {
        FREE => ("Free space".to_string(), free),
        UNKNOWN => ("Unknown space".to_string(), unknown),
        id => (t.display_name(id), size_of(t, vis, id)),
    };
    let ink = ink_on(box_color(t, it, look));
    let dim = ink.gamma_multiply(0.62);
    let clip = p.with_clip_rect(r.shrink(2.0).intersect(p.clip_rect()));
    let line = font.size + 2.0;
    if it.open {
        let root = it.id < REST && t.nodes[it.id as usize].parent == 0;
        let head = if root { look.theme.folder } else { ink };
        let at = r.min + vec2(7.0, 2.0);
        let nr = clip.text(at, Align2::LEFT_TOP, &name, font.clone(), head);
        clip.text(pos2(nr.max.x + 8.0, at.y), Align2::LEFT_TOP, fmt_size(size), font.clone(), dim);
    } else if r.height() >= line * 2.0 + 2.0 && r.width() > 30.0 {
        let c = r.center();
        clip.text(c - vec2(0.0, line * 0.5), Align2::CENTER_CENTER, name, font.clone(), ink);
        clip.text(c + vec2(0.0, line * 0.5), Align2::CENTER_CENTER, fmt_size(size), font.clone(), dim);
    } else if r.height() >= line && r.width() > 30.0 {
        clip.text(r.center(), Align2::CENTER_CENTER, name, font.clone(), ink);
    }
}

/// Paints the items mapped through `map` (used for the zoom animation).
#[allow(clippy::too_many_arguments)]
pub fn paint(
    p: &Painter,
    t: &Tree,
    items: &[Item],
    map: impl Fn(Rect) -> Rect,
    look: &Look,
    vis: Option<&[u64]>,
    free: u64,
    unknown: u64,
) {
    let font = FontId::proportional(look.font_px);
    let clip = p.clip_rect();
    let visible = |r: Rect| r.intersects(clip) && r.width() >= 1.0 && r.height() >= 1.0;
    let mut shapes = Vec::with_capacity(items.len());
    for it in items {
        let r = map(it.rect);
        if visible(r) {
            fill(&mut shapes, t, it, r, look);
        }
    }
    p.extend(shapes);
    for it in items {
        let r = map(it.rect);
        if visible(r) {
            label(p, t, it, r, &font, look, vis, free, unknown);
        }
    }
    // Selected element: drop shadow, then the element and everything inside it again on top.
    if let Some(si) = items.iter().position(|i| i.id == look.selected) {
        let d = items[si].depth;
        let end = items[si + 1..].iter().position(|i| i.depth <= d).map(|e| si + 1 + e).unwrap_or(items.len());
        let r = map(items[si].rect);
        if look.s.shadow && visible(r) {
            let mut shapes = Vec::with_capacity(4 + (end - si));
            // A soft glow-like shadow made of a few widening translucent layers.
            for k in 1..=4 {
                let e = k as f32 * 2.0;
                shapes.push(Shape::rect_filled(r.translate(vec2(0.0, 2.0)).expand(e), 4.0 + e, Color32::from_black_alpha(34)));
            }
            for it in &items[si..end] {
                let rr = map(it.rect);
                if visible(rr) {
                    fill(&mut shapes, t, it, rr, look);
                }
            }
            p.extend(shapes);
            for it in &items[si..end] {
                let rr = map(it.rect);
                if visible(rr) {
                    label(p, t, it, rr, &font, look, vis, free, unknown);
                }
            }
        }
        if visible(r) {
            let r = r.shrink(1.0);
            p.rect_stroke(r, radius(r), (2.0, look.theme.folder), StrokeKind::Outside);
        }
    }
}

pub fn hit(items: &[Item], map: impl Fn(Rect) -> Rect, pos: Pos2) -> Option<usize> {
    items.iter().rposition(|i| map(i.rect).contains(pos))
}

#[cfg(test)]
mod tests {
    #[test]
    fn squarify_fills_area() {
        let r = eframe::egui::Rect::from_min_size(eframe::egui::pos2(0.0, 0.0), eframe::egui::vec2(600.0, 400.0));
        let rs = super::squarify(&[6.0, 6.0, 4.0, 3.0, 2.0, 2.0, 1.0], r, 1.0);
        let area: f32 = rs.iter().map(|r| r.area()).sum();
        assert!((area - 240_000.0).abs() < 1.0);
        assert!(rs.iter().all(|x| r.expand(0.01).contains_rect(*x)));
    }
}
