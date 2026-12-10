//! The XMB preview: loads the asset files from a folder and draws the
//! XMB mock (background, overlay, icon column, category bar) for the
//! selected output mode.  Pure geometry lives in [`crate::layout`]; this
//! module turns it into egui painting.
//!
//! Images are loaded once per folder change into egui textures
//! ([`egui::Context::load_texture`]) and painted with the painter's
//! texture path, so the preview shows the real pixels of each asset.
//! The category glyphs are this tool's own simple vector drawings
//! ([`glyph`]), drawn with the egui painter and nothing imported.

use std::path::{Path, PathBuf};

use eframe::egui;

use crate::layout::{self, Aspect, Glyph, CATEGORIES, MODES};

/// The asset files found in a folder, by XMB name, loaded as egui textures.
#[derive(Default, Clone)]
pub struct Assets {
    pub dir: Option<PathBuf>,
    pub icon0: Option<egui::TextureHandle>,
    pub pic0: Option<egui::TextureHandle>,
    pub pic1: Option<egui::TextureHandle>,
    pub pic2: Option<egui::TextureHandle>,
    /// Problems reading the folder's files, for the check panel.
    pub problems: Vec<String>,
}

impl Assets {
    /// Load every XMB asset file present in `dir` as an egui texture.
    /// A file that is not a readable PNG is reported in `problems` and
    /// skipped.
    pub fn load(ctx: &egui::Context, dir: &Path) -> Assets {
        let mut assets = Assets {
            dir: Some(dir.to_path_buf()),
            ..Default::default()
        };
        for (name, slot) in [
            ("ICON0.PNG", &mut assets.icon0),
            ("PIC0.PNG", &mut assets.pic0),
            ("PIC1.PNG", &mut assets.pic1),
            ("PIC2.PNG", &mut assets.pic2),
        ] {
            let path = dir.join(name);
            if !path.exists() {
                continue;
            }
            match load_png(ctx, name, &path) {
                Ok(handle) => *slot = Some(handle),
                Err(err) => assets.problems.push(format!("{}: {}", name, err)),
            }
        }
        assets
    }

    /// The live check result for each asset, using the same library code
    /// as the CLI: the exact-size rule from [`crate::layout`].
    pub fn check_rows(&self) -> Vec<(String, String, bool)> {
        let mut rows = Vec::new();
        for (name, handle) in [
            ("ICON0.PNG", &self.icon0),
            ("PIC0.PNG", &self.pic0),
            ("PIC1.PNG", &self.pic1),
            ("PIC2.PNG", &self.pic2),
        ] {
            match handle {
                Some(handle) => {
                    let size = handle.size();
                    let (w, h) = (size[0] as u32, size[1] as u32);
                    let expected = layout::asset_size(name);
                    let ok = expected == Some((w, h));
                    rows.push((name.to_string(), format!("{}x{}", w, h), ok));
                }
                None => rows.push((name.to_string(), "missing".to_string(), false)),
            }
        }
        rows
    }
}

/// True if `dir` contains at least one recognisable XMB asset file.
pub fn looks_like_assets(dir: &Path) -> bool {
    dir.join("ICON0.PNG").exists()
        || dir.join("PIC0.PNG").exists()
        || dir.join("PIC1.PNG").exists()
        || dir.join("PIC2.PNG").exists()
}

fn load_png(ctx: &egui::Context, name: &str, path: &Path) -> Result<egui::TextureHandle, String> {
    let img = image::open(path).map_err(|e| e.to_string())?;
    let rgba = img.to_rgba8();
    let (w, h) = rgba.dimensions();
    let color = egui::ColorImage::from_rgba_unmultiplied([w as usize, h as usize], rgba.as_raw());
    Ok(ctx.load_texture(name, color, egui::TextureOptions::LINEAR))
}

/// Which mode the preview shows, and how the SD frames are displayed.
#[derive(Debug, Clone, Copy, Default)]
pub struct PreviewState {
    pub mode_index: usize,
    /// nearest = show the real pixels (soft when scaled up); linear = smooth.
    pub smooth: bool,
}

/// Draw the XMB mock for `state` into `ui`, inside the available space.
pub fn draw_xmb(ui: &mut egui::Ui, assets: &Assets, state: &PreviewState) {
    let mode = &MODES[state.mode_index.min(MODES.len() - 1)];
    let rects = layout::preview_rects(mode, &layout::LAYOUT);

    // Fit the mode's real pixel size into the available space, keeping the
    // mode's aspect; the user sees the real resolution and softness.
    let avail = ui.available_size();
    let scale = (avail.x / rects.canvas.w)
        .min(avail.y / rects.canvas.h)
        .clamp(0.05, 1.0);
    let (cw, ch) = (rects.canvas.w * scale, rects.canvas.h * scale);
    let (rect, _resp) = ui.allocate_exact_size(egui::vec2(cw, ch), egui::Sense::hover());
    let painter = ui.painter_at(rect);

    // Background: PIC1 fills the whole frame (scaled to cover).
    paint_texture(
        &painter,
        &rect,
        scale,
        &rects.background,
        assets.pic1.as_ref(),
        state.smooth,
    );

    // Overlay: PIC0 (16:9 modes only), at its place.
    if mode.aspect == Aspect::Wide {
        paint_texture(
            &painter,
            &rect,
            scale,
            &rects.overlay,
            assets.pic0.as_ref(),
            state.smooth,
        );
    }

    // The wave column: placeholder items above and below the selected one
    // (smaller and dimmer as they recede), then the selected item.
    for (i, n) in rects.neighbour_icons.iter().enumerate() {
        // The first above and below are the closest; fade with distance.
        let distance = (i as f32 / rects.neighbour_icons.len() as f32).max(0.0);
        let alpha = (1.0 - distance * 0.7).clamp(0.15, 1.0);
        paint_placeholder(&painter, to_screen(&rect, scale, n), alpha);
    }
    match assets.icon0.as_ref() {
        Some(handle) => paint_texture_handle(
            &painter,
            to_screen(&rect, scale, &rects.selected_icon),
            handle,
            state.smooth,
        ),
        None => paint_placeholder(&painter, to_screen(&rect, scale, &rects.selected_icon), 1.0),
    }

    // The title beside the selected item.
    let title_rect = egui::Rect::from_min_size(
        egui::pos2(
            rect.min.x + (rects.selected_icon.x + rects.selected_icon.w + 24.0) * scale,
            rect.min.y + rects.selected_icon.y * scale,
        ),
        egui::vec2(rects.canvas.w * 0.3 * scale, rects.selected_icon.h * scale),
    );
    painter.text(
        title_rect.center_top(),
        egui::Align2::LEFT_CENTER,
        "Game Title",
        egui::FontId::proportional(28.0 * scale.max(0.5)),
        egui::Color32::WHITE,
    );

    // The category bar across the top: a row of category glyphs, Game
    // selected (larger, highlighted, label under it).
    paint_category_bar(
        &painter,
        to_screen(&rect, scale, &rects.category_bar),
        &rects.category_slots,
    );
}

fn to_screen(canvas: &egui::Rect, scale: f32, r: &layout::Rect) -> egui::Rect {
    egui::Rect::from_min_size(canvas.min, egui::vec2(r.w * scale, r.h * scale))
}

fn paint_texture(
    painter: &egui::Painter,
    canvas: &egui::Rect,
    scale: f32,
    rect: &Option<layout::Rect>,
    handle: Option<&egui::TextureHandle>,
    _smooth: bool,
) {
    let Some(rect) = rect else { return };
    let screen = to_screen(canvas, scale, rect);
    match handle {
        Some(handle) => paint_texture_handle(painter, screen, handle, _smooth),
        None => {
            painter.rect_filled(screen, 0.0, egui::Color32::from_gray(40));
        }
    }
}

fn paint_texture_handle(
    painter: &egui::Painter,
    screen: egui::Rect,
    handle: &egui::TextureHandle,
    _smooth: bool,
) {
    let uv = egui::Rect::from_min_max(egui::pos2(0.0, 0.0), egui::pos2(1.0, 1.0));
    painter.image(handle.id(), screen, uv, egui::Color32::WHITE);
}

fn paint_placeholder(painter: &egui::Painter, screen: egui::Rect, alpha: f32) {
    let gray = (90.0 * alpha) as u8;
    painter.rect_filled(screen, 4.0, egui::Color32::from_gray(gray));
    painter.rect_stroke(
        screen,
        4.0,
        egui::Stroke::new(1.0_f32, egui::Color32::from_gray((140.0 * alpha) as u8)),
    );
    // A generic circular-arrow placeholder, as the XMB uses for items.
    let center = screen.center();
    let radius = screen.height() * 0.3;
    painter.circle_stroke(
        center,
        radius,
        egui::Stroke::new(2.0_f32, egui::Color32::from_gray((160.0 * alpha) as u8)),
    );
}

fn paint_category_bar(painter: &egui::Painter, bar: egui::Rect, slots: &[layout::Rect]) {
    painter.rect_filled(bar, 0.0, egui::Color32::from_gray(24));
    for (i, slot) in slots.iter().enumerate() {
        let screen = egui::Rect::from_min_size(
            egui::pos2(bar.min.x + slot.x, bar.min.y + slot.y),
            egui::vec2(slot.w, slot.h),
        );
        let selected = i == layout::LAYOUT.game_category;
        paint_glyph(painter, screen, CATEGORIES[i].1, selected);
        // The label under the selected category.
        if selected {
            painter.text(
                egui::pos2(screen.center().x, screen.max.y + 8.0),
                egui::Align2::CENTER_TOP,
                CATEGORIES[i].0,
                egui::FontId::proportional(14.0),
                egui::Color32::WHITE,
            );
        }
    }
}

/// Draw one of the tool's own simple vector glyphs for a category.
fn paint_glyph(painter: &egui::Painter, screen: egui::Rect, glyph: Glyph, selected: bool) {
    let color = if selected {
        egui::Color32::WHITE
    } else {
        egui::Color32::from_gray(120)
    };
    let center = screen.center();
    let r = screen.height() * 0.4_f32;
    match glyph {
        Glyph::Users => {
            // Two heads over a shoulder arc.
            painter.circle_stroke(
                egui::pos2(center.x - r * 0.35_f32, center.y - r * 0.2_f32),
                r * 0.28_f32,
                egui::Stroke::new(2.0_f32, color),
            );
            painter.circle_stroke(
                egui::pos2(center.x + r * 0.35_f32, center.y - r * 0.2_f32),
                r * 0.28_f32,
                egui::Stroke::new(2.0_f32, color),
            );
            painter.circle_stroke(
                egui::pos2(center.x, center.y + r * 0.5_f32),
                r * 0.55_f32,
                egui::Stroke::new(2.0_f32, color),
            );
        }
        Glyph::Settings => {
            // A gear: a circle with teeth.
            painter.circle_stroke(center, r * 0.5_f32, egui::Stroke::new(2.0_f32, color));
            for k in 0..8 {
                let a = k as f32 * std::f32::consts::TAU / 8.0_f32;
                let p1 = egui::pos2(
                    center.x + a.cos() * r * 0.5_f32,
                    center.y + a.sin() * r * 0.5_f32,
                );
                let p2 = egui::pos2(
                    center.x + a.cos() * r * 0.75_f32,
                    center.y + a.sin() * r * 0.75_f32,
                );
                painter.line_segment([p1, p2], egui::Stroke::new(2.0_f32, color));
            }
        }
        Glyph::Photo => {
            // A mountain-and-sun picture frame.
            painter.rect_stroke(screen, 2.0_f32, egui::Stroke::new(2.0_f32, color));
            painter.circle_filled(
                egui::pos2(
                    screen.min.x + screen.width() * 0.3_f32,
                    screen.min.y + screen.height() * 0.3_f32,
                ),
                r * 0.18_f32,
                color,
            );
            painter.add(egui::Shape::line(
                vec![
                    egui::pos2(
                        screen.min.x + screen.width() * 0.2_f32,
                        screen.max.y - screen.height() * 0.2_f32,
                    ),
                    egui::pos2(screen.center().x, screen.min.y + screen.height() * 0.4_f32),
                    egui::pos2(
                        screen.max.x - screen.width() * 0.2_f32,
                        screen.max.y - screen.height() * 0.2_f32,
                    ),
                ],
                egui::Stroke::new(2.0_f32, color),
            ));
        }
        Glyph::Music => {
            // Two notes joined by a beam.
            painter.circle_filled(
                egui::pos2(center.x - r * 0.3_f32, center.y + r * 0.3_f32),
                r * 0.22_f32,
                color,
            );
            painter.circle_filled(
                egui::pos2(center.x + r * 0.3_f32, center.y + r * 0.1_f32),
                r * 0.22_f32,
                color,
            );
            painter.add(egui::Shape::line(
                vec![
                    egui::pos2(center.x - r * 0.3_f32, center.y + r * 0.3_f32),
                    egui::pos2(center.x - r * 0.3_f32, center.y - r * 0.5_f32),
                    egui::pos2(center.x + r * 0.3_f32, center.y - r * 0.7_f32),
                    egui::pos2(center.x + r * 0.3_f32, center.y + r * 0.1_f32),
                ],
                egui::Stroke::new(2.0_f32, color),
            ));
        }
        Glyph::Video => {
            // A play triangle in a rounded frame.
            painter.rect_stroke(screen, 4.0_f32, egui::Stroke::new(2.0_f32, color));
            painter.add(egui::Shape::convex_polygon(
                vec![
                    egui::pos2(center.x - r * 0.2_f32, center.y - r * 0.3_f32),
                    egui::pos2(center.x - r * 0.2_f32, center.y + r * 0.3_f32),
                    egui::pos2(center.x + r * 0.35_f32, center.y),
                ],
                color,
                egui::Stroke::new(2.0_f32, color),
            ));
        }
        Glyph::Tv => {
            // A screen with an antenna.
            painter.rect_stroke(screen, 2.0_f32, egui::Stroke::new(2.0_f32, color));
            painter.add(egui::Shape::line(
                vec![
                    egui::pos2(center.x - r * 0.3_f32, screen.min.y),
                    egui::pos2(center.x, screen.min.y - r * 0.4_f32),
                    egui::pos2(center.x + r * 0.3_f32, screen.min.y),
                ],
                egui::Stroke::new(2.0_f32, color),
            ));
        }
        Glyph::Game => {
            // A gamepad: a rounded body with two grips.
            painter.rect_stroke(screen, r * 0.5_f32, egui::Stroke::new(2.0_f32, color));
            painter.circle_filled(
                egui::pos2(center.x - r * 0.35_f32, center.y),
                r * 0.14_f32,
                color,
            );
            painter.circle_filled(
                egui::pos2(center.x + r * 0.35_f32, center.y),
                r * 0.14_f32,
                color,
            );
        }
        Glyph::Network => {
            // Three arcs (a wifi-ish signal).
            for k in 0..3 {
                painter.circle_stroke(
                    center,
                    r * (0.3_f32 + k as f32 * 0.25_f32),
                    egui::Stroke::new(2.0_f32, color),
                );
            }
        }
        Glyph::PsNetwork => {
            // The PS logo-ish: a rounded square with a dot.
            painter.rect_stroke(screen, r * 0.4_f32, egui::Stroke::new(2.0_f32, color));
            painter.circle_filled(center, r * 0.2_f32, color);
        }
        Glyph::Friends => {
            // Three heads in a row.
            for k in 0..3 {
                painter.circle_stroke(
                    egui::pos2(center.x + (k as f32 - 1.0_f32) * r * 0.5_f32, center.y),
                    r * 0.22_f32,
                    egui::Stroke::new(2.0_f32, color),
                );
            }
        }
        Glyph::Placeholder => {
            painter.circle_stroke(center, r * 0.5_f32, egui::Stroke::new(2.0_f32, color));
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn assets_load_from_a_folder() {
        let dir = std::env::temp_dir().join(format!("xmb-gui-assets-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let img = image::DynamicImage::ImageRgba8(image::RgbaImage::from_pixel(
            320,
            176,
            image::Rgba([1, 2, 3, 255]),
        ));
        img.save(dir.join("ICON0.PNG")).unwrap();
        // A headless context is enough to allocate a texture.
        let ctx = egui::Context::default();
        let assets = Assets::load(&ctx, &dir);
        assert!(assets.problems.is_empty(), "{:?}", assets.problems);
        assert!(assets.icon0.is_some());
        assert!(assets.pic0.is_none());
        let rows = assets.check_rows();
        assert_eq!(rows.len(), 4);
        assert_eq!(rows[0].0, "ICON0.PNG");
        assert!(rows[0].2, "ICON0 should pass");
        assert!(!rows[1].2, "PIC0 is missing");
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn preview_state_defaults_to_1080p() {
        let s = PreviewState::default();
        assert_eq!(s.mode_index, 0);
        assert!(!s.smooth);
    }
}
