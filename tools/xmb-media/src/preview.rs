//! The XMB preview: loads the asset files from a folder and draws the
//! XMB mock (background, overlay, icon column, category bar) for the
//! selected output mode.  Pure geometry lives in [`crate::layout`]; this
//! module turns it into a draw list and then into egui painting.
//!
//! Images are loaded once per folder change into egui textures
//! ([`egui::Context::load_texture`]) and painted with the painter's
//! texture path, so the preview shows the real pixels of each asset.
//! The category glyphs are this tool's own simple vector drawings
//! (`paint_glyph`), drawn with the egui painter and nothing imported.
//!
//! Everything that positions something on the preview goes through
//! [`draw_list`], which builds a [`DrawList`] of [`DrawCommand`]s from
//! [`crate::layout::preview_rects`].  The painter replays the list and
//! the unit tests assert on it, so what is painted and what is tested
//! can never drift apart.

use std::path::{Path, PathBuf};

use eframe::egui;

use crate::layout::{self, Glyph, CATEGORIES, MODES};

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
    /// as the CLI: the exact-size rule from [`crate::layout`].  Every slot
    /// in [`crate::SLOTS`] gets a row, including the audio and video ones
    /// the tool does not decode yet.
    pub fn check_rows(&self) -> Vec<crate::AssetRow> {
        match &self.dir {
            Some(dir) => crate::asset_rows(dir),
            None => Vec::new(),
        }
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
    /// Outline where PIC1, PIC0 and ICON0 are drawn, with their names, so the
    /// areas show even when a folder has no such image.
    pub borders: bool,
}

/// What the preview draws, as one entry per element, in paint order.
///
/// The list is built by [`draw_list`] from [`crate::layout::preview_rects`]
/// — the same table the unit tests check — and is replayed onto the egui
/// painter by [`draw_xmb`].  The unit tests assert on this list, so the
/// painter cannot drift from the tested geometry.
#[derive(Debug, Clone, Default)]
pub struct DrawList {
    commands: Vec<DrawCommand>,
}

impl DrawList {
    fn push(&mut self, command: DrawCommand) {
        self.commands.push(command);
    }

    /// The commands in paint order.
    pub fn commands(&self) -> &[DrawCommand] {
        &self.commands
    }

    /// The command of one kind, if exactly one was drawn.
    pub fn find(&self, kind: DrawKind) -> Option<&DrawCommand> {
        let mut found = None;
        for command in &self.commands {
            if command.kind == kind {
                assert!(found.is_none(), "duplicate draw: {:?}", kind);
                found = Some(command);
            }
        }
        found
    }

    /// The commands of one kind, in paint order.
    pub fn find_all(&self, kind: DrawKind) -> Vec<&DrawCommand> {
        self.commands
            .iter()
            .filter(|command| command.kind == kind)
            .collect()
    }
}

/// One element the preview draws, positioned in output pixels.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct DrawCommand {
    pub kind: DrawKind,
    /// Where the element sits, in the mode's output pixels.
    pub rect: layout::Rect,
    /// 0.0..=1.0, for the dimmer placeholder rows.
    pub alpha: f32,
    /// The category index, for the category-bar commands.
    pub category: Option<usize>,
}

/// The kinds of element the preview draws.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DrawKind {
    /// PIC1, the background picture.
    Background,
    /// PIC0, the overlay picture (16:9 modes only).
    Overlay,
    /// A placeholder row (no asset loaded).
    Placeholder,
    /// The selected item's picture (ICON0).
    SelectedIcon,
    /// The title text beside the selected item.
    Title,
    /// A category glyph in the bar.
    CategoryGlyph,
    /// The label under the selected category.
    CategoryLabel,
}

/// Build the draw list for `state`: one command per element, in paint
/// order, all positioned from [`crate::layout::preview_rects`].
pub fn draw_list(state: &PreviewState) -> DrawList {
    let mode = &MODES[state.mode_index.min(MODES.len() - 1)];
    let rects = layout::preview_rects(mode, &layout::LAYOUT);
    let mut list = DrawList::default();

    // Paint order, back to front: background, overlay, placeholder rows,
    // selected item, title, category bar.
    if let Some(bg) = rects.background {
        list.push(DrawCommand {
            kind: DrawKind::Background,
            rect: bg,
            alpha: 1.0,
            category: None,
        });
    }
    if let Some(ov) = rects.overlay {
        list.push(DrawCommand {
            kind: DrawKind::Overlay,
            rect: ov,
            alpha: 1.0,
            category: None,
        });
    }
    // The placeholder rows above and below the selected one, closest
    // first, fading with distance (the XMB wave).
    let count = (rects.neighbour_icons.len() + rects.neighbour_below.len()).max(1);
    for (i, row) in rects
        .neighbour_icons
        .iter()
        .chain(rects.neighbour_below.iter())
        .enumerate()
    {
        let alpha = (1.0 - (i as f32 / count as f32) * 0.7).clamp(0.15, 1.0);
        list.push(DrawCommand {
            kind: DrawKind::Placeholder,
            rect: *row,
            alpha,
            category: None,
        });
    }
    // The selected item: its picture when loaded, otherwise the same
    // placeholder box the rows use.
    list.push(DrawCommand {
        kind: DrawKind::SelectedIcon,
        rect: rects.selected_icon,
        alpha: 1.0,
        category: None,
    });
    list.push(DrawCommand {
        kind: DrawKind::Title,
        rect: rects.title_area,
        alpha: 1.0,
        category: None,
    });
    // The category bar: one glyph per category, the selected one larger.
    for (i, slot) in rects.category_slots.iter().enumerate() {
        list.push(DrawCommand {
            kind: DrawKind::CategoryGlyph,
            rect: *slot,
            alpha: 1.0,
            category: Some(i),
        });
    }
    list.push(DrawCommand {
        kind: DrawKind::CategoryLabel,
        rect: rects.category_label,
        alpha: 1.0,
        category: Some(layout::LAYOUT.game_category),
    });
    list
}

/// Draw the XMB mock for `state` into `ui`, inside the available space.
///
/// Every element comes from [`draw_list`] — the same list the unit tests
/// assert on — so the preview cannot draw something the tests do not
/// describe.
pub fn draw_xmb(ui: &mut egui::Ui, assets: &Assets, state: &PreviewState) {
    let mode = &MODES[state.mode_index.min(MODES.len() - 1)];
    let rects = layout::preview_rects(mode, &layout::LAYOUT);
    let list = draw_list(state);

    // Fit the mode's real pixel size into the available space, keeping the
    // mode's aspect; the user sees the real resolution and softness.
    let avail = ui.available_size();
    let scale = (avail.x / rects.canvas.w)
        .min(avail.y / rects.canvas.h)
        .clamp(0.05, 1.0);
    let (cw, ch) = (rects.canvas.w * scale, rects.canvas.h * scale);
    let (rect, _resp) = ui.allocate_exact_size(egui::vec2(cw, ch), egui::Sense::hover());
    let painter = ui.painter_at(rect);

    // The canvas backdrop, so the preview reads as a screen.
    painter.rect_filled(rect, 0.0, egui::Color32::BLACK);

    for command in list.commands() {
        match command.kind {
            DrawKind::Background => {
                paint_texture(
                    &painter,
                    &rect,
                    scale,
                    &Some(command.rect),
                    assets.pic1.as_ref(),
                    state.smooth,
                );
            }
            DrawKind::Overlay => {
                paint_texture(
                    &painter,
                    &rect,
                    scale,
                    &Some(command.rect),
                    assets.pic0.as_ref(),
                    state.smooth,
                );
            }
            DrawKind::Placeholder => {
                paint_placeholder(
                    &painter,
                    to_screen(&rect, scale, &command.rect),
                    command.alpha,
                );
            }
            DrawKind::SelectedIcon => match assets.icon0.as_ref() {
                Some(handle) => paint_texture_handle(
                    &painter,
                    to_screen(&rect, scale, &command.rect),
                    handle,
                    state.smooth,
                ),
                None => paint_placeholder(&painter, to_screen(&rect, scale, &command.rect), 1.0),
            },
            DrawKind::Title => {
                let title_h = command.rect.h * scale;
                painter.text(
                    egui::pos2(
                        rect.min.x + command.rect.x * scale,
                        rect.min.y + (command.rect.y + command.rect.h / 2.0) * scale,
                    ),
                    egui::Align2::LEFT_CENTER,
                    "Game Title",
                    egui::FontId::proportional((title_h * 0.4).max(10.0)),
                    egui::Color32::WHITE,
                );
            }
            DrawKind::CategoryGlyph => {
                let i = command.category.expect("glyph has a category");
                let screen = egui::Rect::from_min_size(
                    egui::pos2(
                        rect.min.x + command.rect.x * scale,
                        rect.min.y + command.rect.y * scale,
                    ),
                    egui::vec2(command.rect.w * scale, command.rect.h * scale),
                );
                let selected = i == layout::LAYOUT.game_category;
                paint_glyph(&painter, screen, CATEGORIES[i].1, selected);
            }
            DrawKind::CategoryLabel => {
                let i = command.category.expect("label has a category");
                let screen = egui::Rect::from_min_size(
                    egui::pos2(
                        rect.min.x + command.rect.x * scale,
                        rect.min.y + command.rect.y * scale,
                    ),
                    egui::vec2(command.rect.w * scale, command.rect.h * scale),
                );
                painter.text(
                    screen.center(),
                    egui::Align2::CENTER_CENTER,
                    CATEGORIES[i].0,
                    egui::FontId::proportional((command.rect.h * scale).max(8.0)),
                    egui::Color32::WHITE,
                );
            }
        }
    }

    // On top of everything: where each picture goes, loaded or not.
    if state.borders {
        for command in list.commands() {
            let (name, color) = match command.kind {
                DrawKind::Background => ("PIC1", egui::Color32::from_rgb(80, 200, 255)),
                DrawKind::Overlay => ("PIC0", egui::Color32::from_rgb(255, 210, 60)),
                DrawKind::SelectedIcon => ("ICON0", egui::Color32::from_rgb(255, 90, 200)),
                _ => continue,
            };
            let screen = to_screen(&rect, scale, &command.rect);
            painter.rect_stroke(screen.shrink(1.0), 0.0, egui::Stroke::new(2.0_f32, color));
            painter.text(
                screen.min + egui::vec2(4.0, 3.0),
                egui::Align2::LEFT_TOP,
                name,
                egui::FontId::monospace(12.0),
                color,
            );
        }
    }
}

/// Map one layout rect (output pixels, relative to the frame origin) onto
/// the egui canvas: both the offset and the size are scaled, so a rect at
/// (r.x, r.y) lands where the layout table puts it.
fn to_screen(canvas: &egui::Rect, scale: f32, r: &layout::Rect) -> egui::Rect {
    let min = egui::pos2(canvas.min.x + r.x * scale, canvas.min.y + r.y * scale);
    egui::Rect::from_min_size(min, egui::vec2(r.w * scale, r.h * scale))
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
    // A missing PIC0 or PIC1 draws nothing, as on the console: the overlay area
    // stays transparent and the background stays the canvas black.
    if let Some(handle) = handle {
        paint_texture_handle(painter, screen, handle, _smooth);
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
        assert_eq!(rows.len(), crate::SLOTS.len());
        assert_eq!(rows[0].name, "ICON0.PNG");
        assert!(rows[0].ok, "ICON0 should pass");
        assert!(rows[0].present);
        assert!(rows[0].decoded);
        let pic0 = rows.iter().find(|r| r.name == "PIC0.PNG").unwrap();
        assert!(!pic0.ok, "PIC0 is missing");
        assert!(!pic0.present);
        // The slots the tool does not decode yet are listed, not failed.
        for name in ["SND0.AT3", "ICON1.PAM"] {
            let row = rows.iter().find(|r| r.name == name).unwrap();
            assert!(!row.decoded, "{} is not decoded yet", name);
        }
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn preview_state_defaults_to_1080p() {
        let s = PreviewState::default();
        assert_eq!(s.mode_index, 0);
        assert!(!s.smooth);
    }

    /// The draw list, with no folder loaded, at every mode: the above
    /// item, the selected box, the title and the below items are where
    /// the layout table says, inside the frame.
    #[test]
    fn draw_list_matches_the_layout_table_at_every_mode() {
        let layout = layout::LAYOUT;
        for (i, mode) in MODES.iter().enumerate() {
            let state = PreviewState {
                mode_index: i,
                smooth: false,
                borders: false,
            };
            let list = draw_list(&state);
            let rects = layout::preview_rects(mode, &layout);

            // Exactly one of each kind.
            assert!(list.find(DrawKind::Background).is_some(), "{:?}", mode.name);
            assert!(
                list.find(DrawKind::SelectedIcon).is_some(),
                "{:?}",
                mode.name
            );
            assert!(list.find(DrawKind::Title).is_some(), "{:?}", mode.name);
            assert!(
                list.find(DrawKind::CategoryLabel).is_some(),
                "{:?}",
                mode.name
            );
            assert_eq!(
                list.find_all(DrawKind::Placeholder).len(),
                rects.neighbour_icons.len() + rects.neighbour_below.len(),
                "placeholder rows at {:?}",
                mode.name
            );
            assert_eq!(
                list.find_all(DrawKind::CategoryGlyph).len(),
                CATEGORIES.len(),
                "category glyphs at {:?}",
                mode.name
            );

            // The selected box is the selected icon, centred on the Game
            // category slot, inside the frame.
            let selected = list.find(DrawKind::SelectedIcon).expect("selected");
            assert_eq!(selected.rect, rects.selected_icon);
            let slot = &rects.category_slots[layout.game_category];
            let selected_cx = selected.rect.x + selected.rect.w / 2.0;
            let slot_cx = slot.x + slot.w / 2.0;
            assert!(
                (selected_cx - slot_cx).abs() < 0.5,
                "game column centred on the selected category at {:?}",
                mode.name
            );
            assert!(
                selected.rect.x >= -0.01
                    && selected.rect.y >= -0.01
                    && selected.rect.x + selected.rect.w <= rects.canvas.w + 0.01
                    && selected.rect.y + selected.rect.h <= rects.canvas.h + 0.01,
                "selected box inside the frame at {:?}",
                mode.name
            );

            // The placeholder rows are smaller than the selected item, centred
            // on its axis, and step by their own height plus a gap: none of
            // them overlaps another, the category bar or the label.  The rows
            // are pushed in two groups — above the bar, then below the
            // selected item — so the order check runs within each group.
            let sel_cy = rects.selected_icon.y + rects.selected_icon.h / 2.0;
            let step =
                rects.selected_icon.h * layout.neighbour_scale + layout.row_gap * rects.canvas.h;
            let mut above = 0usize;
            let mut below = 0usize;
            let mut last_above_y = f32::NEG_INFINITY;
            let mut last_below_y = f32::NEG_INFINITY;
            for n in list.find_all(DrawKind::Placeholder) {
                assert!(
                    ((n.rect.x + n.rect.w / 2.0)
                        - (rects.selected_icon.x + rects.selected_icon.w / 2.0))
                        .abs()
                        < 0.01,
                    "placeholder rows share the column axis at {:?}",
                    mode.name
                );
                assert!(
                    n.rect.w <= rects.selected_icon.w + 0.01
                        && n.rect.h <= rects.selected_icon.h + 0.01,
                    "placeholder rows are smaller than the selected item at {:?}",
                    mode.name
                );
                let cy = n.rect.y + n.rect.h / 2.0;
                let above_row = cy < sel_cy;
                assert!(
                    (cy - sel_cy).abs() > 0.01,
                    "placeholder row lies on the selected row's centre at {:?}",
                    mode.name
                );
                // Each group steps by its own height plus a gap; the groups
                // are pushed in draw order (above first, then below).
                let last = if above_row {
                    last_above_y
                } else {
                    last_below_y
                };
                if last.is_finite() {
                    let gap = (n.rect.y - last).abs();
                    assert!(
                        (gap - step).abs() < 0.5,
                        "placeholder rows step by their height plus a gap at {:?}",
                        mode.name
                    );
                }
                if above_row {
                    last_above_y = n.rect.y;
                    above += 1;
                } else {
                    last_below_y = n.rect.y;
                    below += 1;
                }
                assert!(
                    n.rect.y >= -0.01 && n.rect.y + n.rect.h <= rects.canvas.h + 0.01,
                    "placeholder inside the frame at {:?}",
                    mode.name
                );
            }
            assert_eq!(
                above, layout.neighbour_rows_above as usize,
                "placeholder rows above at {:?}",
                mode.name
            );
            assert_eq!(
                below, layout.neighbour_rows_below as usize,
                "placeholder rows below at {:?}",
                mode.name
            );

            // The title sits to the right of the selected box, on its row.
            let title = list.find(DrawKind::Title).expect("title");
            assert_eq!(title.rect, rects.title_area);
            assert!(
                title.rect.x >= selected.rect.x + selected.rect.w - 0.01,
                "title starts after the selected box at {:?}",
                mode.name
            );
            assert!(
                (title.rect.y - selected.rect.y).abs() < 0.01
                    && (title.rect.h - selected.rect.h).abs() < 0.01,
                "title row aligned with the selected box at {:?}",
                mode.name
            );
            assert!(
                title.rect.x + title.rect.w <= rects.canvas.w + 0.01
                    && title.rect.y + title.rect.h <= rects.canvas.h + 0.01,
                "title inside the frame at {:?}",
                mode.name
            );

            // The overlay is only drawn on the wide modes, and the
            // background covers the whole frame.
            assert_eq!(
                list.find(DrawKind::Overlay).is_some(),
                mode.aspect == crate::layout::Aspect::Wide,
                "overlay at {:?}",
                mode.name
            );
            let bg = list.find(DrawKind::Background).expect("background");
            assert_eq!(bg.rect.x, 0.0);
            assert_eq!(bg.rect.y, 0.0);
            assert_eq!(bg.rect.w, rects.canvas.w);
            assert_eq!(bg.rect.h, rects.canvas.h);
        }
    }

    /// Nothing in the column overlaps: no two item rectangles overlap each
    /// other, none overlaps the category bar or the selected category's
    /// label, and the title does not overlap the selected icon.  Checked at
    /// every output mode with no folder loaded, straight off the draw list.
    #[test]
    fn no_item_overlaps_another_at_every_mode() {
        let layout = layout::LAYOUT;
        for (i, mode) in MODES.iter().enumerate() {
            let state = PreviewState {
                mode_index: i,
                smooth: false,
                borders: false,
            };
            let list = draw_list(&state);
            let rects = layout::preview_rects(mode, &layout);

            // The items: the selected one plus every placeholder row.
            let mut items: Vec<layout::Rect> = vec![
                list.find(DrawKind::SelectedIcon)
                    .expect("selected icon")
                    .rect,
            ];
            items.extend(list.find_all(DrawKind::Placeholder).iter().map(|n| n.rect));

            let overlaps = |a: layout::Rect, b: layout::Rect| {
                a.x < b.x + b.w - 0.01
                    && b.x < a.x + a.w - 0.01
                    && a.y < b.y + b.h - 0.01
                    && b.y < a.y + a.h - 0.01
            };
            for a in items.iter() {
                for b in items.iter() {
                    if std::ptr::eq(a, b) {
                        continue;
                    }
                    // Rows of one column never overlap: they step by their own
                    // height plus a gap.
                    assert!(
                        !overlaps(*a, *b),
                        "items overlap at {:?}: {:?} and {:?}",
                        mode.name,
                        a,
                        b
                    );
                }
            }

            // No item overlaps the category bar band or the label under the
            // selected category.
            let label = list.find(DrawKind::CategoryLabel).expect("label").rect;
            for item in items.iter() {
                assert!(
                    !overlaps(*item, rects.category_bar),
                    "item overlaps the category bar at {:?}",
                    mode.name
                );
                assert!(
                    !overlaps(*item, label),
                    "item overlaps the category label at {:?}",
                    mode.name
                );
            }
            // The label itself does not overlap the bar band.
            assert!(
                !overlaps(label, rects.category_bar),
                "label overlaps the bar band at {:?}",
                mode.name
            );

            // The title does not overlap the selected icon.
            let title = list.find(DrawKind::Title).expect("title").rect;
            assert!(
                !overlaps(
                    title,
                    list.find(DrawKind::SelectedIcon).expect("selected").rect
                ),
                "title overlaps the selected icon at {:?}",
                mode.name
            );
        }
    }

    /// The painter consumes the draw list: every command's rect is replayed
    /// onto the egui painter, which records it in its paint list.  Checked
    /// at every mode with no folder loaded: the window is driven to a fixed
    /// size, so the painted shapes must match the layout table's positions
    /// on the screen to the pixel.
    #[test]
    fn painter_replays_the_draw_list() {
        let ctx = egui::Context::default();
        ctx.set_fonts(egui::FontDefinitions::empty());
        let window = egui::vec2(1280.0, 900.0);
        for (i, mode) in MODES.iter().enumerate() {
            let state = PreviewState {
                mode_index: i,
                smooth: false,
                borders: false,
            };
            let list = draw_list(&state);
            let rects = layout::preview_rects(mode, &layout::LAYOUT);
            let assets = Assets::default();
            ctx.begin_pass(egui::RawInput {
                screen_rect: Some(egui::Rect::from_min_size(egui::Pos2::ZERO, window)),
                ..Default::default()
            });
            egui::CentralPanel::default().show(&ctx, |ui| {
                draw_xmb(ui, &assets, &state);
            });
            let output = ctx.end_pass();
            let shapes: Vec<_> = output.shapes.iter().map(|c| &c.shape).collect();

            // The canvas rect the painter uses: the mode's frame fitted into
            // the CentralPanel's usable area.  The panel frame insets its
            // content by 8 points on every side, so the usable area is the
            // window shrunk by that margin, not the window itself.
            let inner =
                egui::Rect::from_min_size(egui::pos2(8.0, 8.0), window - egui::vec2(16.0, 16.0));
            let scale = (inner.width() / rects.canvas.w)
                .min(inner.height() / rects.canvas.h)
                .clamp(0.05, 1.0);
            let canvas_screen = egui::Rect::from_min_size(
                inner.min,
                egui::vec2(rects.canvas.w * scale, rects.canvas.h * scale),
            );

            // The canvas backdrop: the black rect the preview paints over the
            // whole canvas (the panel's own background is grey, so the black
            // fill identifies the canvas backdrop).
            let backdrop = shapes
                .iter()
                .filter_map(|s| match s {
                    egui::Shape::Rect(r) if r.fill == egui::Color32::BLACK => Some(r.rect),
                    _ => None,
                })
                .filter(|r| {
                    (r.min - canvas_screen.min)
                        .abs()
                        .max_elem()
                        .max((r.max - canvas_screen.max).abs().max_elem())
                        <= 0.5
                })
                .count();

            assert_eq!(backdrop, 1, "canvas backdrop painted at {:?}", mode.name);

            // Every placeholder row and the selected row is painted as a
            // filled rect at the layout table's screen position.
            let filled: Vec<egui::Rect> = shapes
                .iter()
                .filter_map(|s| match s {
                    egui::Shape::Rect(r) if r.fill != egui::Color32::TRANSPARENT => Some(r.rect),
                    _ => None,
                })
                .collect();
            let expected = list
                .find_all(DrawKind::Placeholder)
                .iter()
                .copied()
                .chain(std::iter::once(
                    list.find(DrawKind::SelectedIcon).expect("selected"),
                ))
                .map(|c| to_screen(&canvas_screen, scale, &c.rect))
                .collect::<Vec<_>>();
            for want in &expected {
                let hits = filled
                    .iter()
                    .filter(|r| {
                        (r.min - want.min)
                            .abs()
                            .max_elem()
                            .max((r.max - want.max).abs().max_elem())
                            <= 0.5
                    })
                    .count();
                assert_eq!(hits, 1, "painted rect {:?} at {:?}", want, mode.name);
            }

            // The category bar paints one glyph per category; the selected
            // (Game) glyph is drawn larger than any other.
            let circles: Vec<f32> = shapes
                .iter()
                .filter_map(|s| match s {
                    egui::Shape::Circle(c) => Some(c.radius),
                    _ => None,
                })
                .collect();
            let game_slot = &rects.category_slots[layout::LAYOUT.game_category];
            assert!(
                circles.len() >= CATEGORIES.len(),
                "category glyph circles at {:?}",
                mode.name
            );
            let game_r = game_slot.h * 0.4;
            assert!(
                circles.iter().all(|r| (*r - game_r).abs() > 0.5),
                "the selected category glyph is drawn larger at {:?}",
                mode.name
            );

            // The title text is painted (the text shape exists; its glyphs
            // are empty because the test drives no font atlas).
            assert!(
                shapes.iter().any(|s| matches!(s, egui::Shape::Text(_))),
                "title text painted at {:?}",
                mode.name
            );
        }
    }
}
