//! The XMB preview geometry: one table of layout constants, the output-mode
//! table, and the pure math that places the assets for a mode.
//!
//! Every number that positions or sizes something on the preview comes from
//! [`LAYOUT`] below, each entry citing its source.  Values marked
//! "to be measured" could not be sourced from public documentation and are
//! meant to be corrected from console screenshots.
//!
//! The real XMB scales its whole interface from grid/factor tables kept in
//! `dev_flash/vsh/etc/layout_grid_table_<height>.txt` and
//! `layout_factor_table_<height>.txt` (psdevwiki "XMB Layouts"; the table
//! files were not reachable from this container).  This preview reproduces
//! the LAYOUT from public observations of the XMB with a game selected:
//! the category bar across the top, the wave column of items on the left,
//! the title beside the selected item.

/// One output mode of the preview: what the XMB shows at that resolution.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Mode {
    /// Display name shown in the GUI.
    pub name: &'static str,
    /// Real pixel width of the output signal.
    pub width: u32,
    /// Real pixel height of the output signal.
    pub height: u32,
    /// Whether the signal is 16:9 or 4:3 (SD outputs can be either).
    pub aspect: Aspect,
}

/// The picture aspect of an output mode.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Aspect {
    /// 16:9 (1920x1080, 1280x720).
    Wide,
    /// 4:3 (640x480, 720x576 stretched to 4:3 by the display).
    Standard,
    /// Anamorphic wide SD: a 720-wide frame shown stretched to 16:9.
    WideAnamorphic,
}

/// The output modes, in the order the GUI lists them.
///
/// Resolutions: the PS3 video-out modes are public knowledge (1080p/1080i
/// 1920x1080, 720p 1280x720, 576p/576i 720x576, 480p/480i 720x480);
/// the psdevwiki XMB page groups the layout tables by exactly these four
/// heights (272, 480, 720, 1080) — see the crate README for the citation.
/// The 4:3 SD modes are 720x576 / 720x480 frames; the "wide SD" anamorphic
/// case stretches a 720-wide frame to 16:9 on a 16:9 display.
pub const MODES: [Mode; 5] = [
    Mode {
        name: "1080p / 1080i (1920x1080, 16:9)",
        width: 1920,
        height: 1080,
        aspect: Aspect::Wide,
    },
    Mode {
        name: "720p (1280x720, 16:9)",
        width: 1280,
        height: 720,
        aspect: Aspect::Wide,
    },
    Mode {
        name: "576p / 576i (720x576, 4:3)",
        width: 720,
        height: 576,
        aspect: Aspect::Standard,
    },
    Mode {
        name: "480p / 480i (720x480, 4:3)",
        width: 720,
        height: 480,
        aspect: Aspect::Standard,
    },
    Mode {
        name: "wide SD anamorphic (720-wide frame stretched to 16:9)",
        width: 720,
        height: 480,
        aspect: Aspect::WideAnamorphic,
    },
];

/// The XMB category bar, in XMB order, as shown on the XMB with a game
/// selected.  Each entry is the label drawn under the icon and the simple
/// vector glyph id (see `crate::preview::glyph`).  Order and spacing follow
/// public observations of the XMB; positions are in [`LAYOUT`].
pub const CATEGORIES: [(&str, Glyph); 10] = [
    ("Users", Glyph::Users),
    ("Settings", Glyph::Settings),
    ("Photo", Glyph::Photo),
    ("Music", Glyph::Music),
    ("Video", Glyph::Video),
    ("TV / Video Service", Glyph::Tv),
    ("Game", Glyph::Game),
    ("Network", Glyph::Network),
    ("PlayStation Network", Glyph::PsNetwork),
    ("Friends", Glyph::Friends),
];

/// The simple vector glyphs the preview draws for the category bar and the
/// placeholder items.  These are this tool's own drawings: simple vector
/// shapes drawn with the egui painter, nothing imported.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Glyph {
    Users,
    Settings,
    Photo,
    Music,
    Video,
    Tv,
    Game,
    Network,
    PsNetwork,
    Friends,
    /// A generic placeholder for a non-selected item in the wave column.
    Placeholder,
}

/// The XMB layout constants, one row per value, each citing its source.
///
/// Sources:
/// - [wiki-cif] psdevwiki "Content Information Files" (archived snapshot
///   web.archive.org/web/20260706003826/https://www.psdevwiki.com/ps3/XMB
///   and its companion page): ICON0 320x176, PIC0 1000x560, PIC1
///   1920x1080, PIC2 310x250; PIC0 "only visible in 16:9 screens",
///   PIC2 "only visible in 4:3 screens".
/// - [wiki-layout] psdevwiki "XMB Layouts": the XMB scales its whole
///   interface from grid/factor tables per output height (272, 480, 720,
///   1080).  The table files were not reachable from this container; the
///   rows below are observations of public XMB screenshots, marked "to be
///   measured" where unsure.
/// - [observed] the familiar XMB look with a game selected: the category
///   bar across the top (Game selected, larger, label under it), the wave
///   column of items on the left (selected item largest, neighbours
///   smaller and dimmer, receding above and below), the title beside the
///   selected item, PIC1 as the background.
pub const LAYOUT: Layout = Layout {
    // ICON0 size, from [wiki-cif].
    icon: (320, 176),
    // PIC0 size, from [wiki-cif].
    overlay: (1000, 560),
    // PIC1 size, from [wiki-cif].
    background_hd: (1920, 1080),
    // PIC2 size, from [wiki-cif].
    background_sd: (310, 250),
    // Vertical centre of the category bar, as a fraction of the frame
    // height.  To be measured.
    category_bar_y: 0.25,
    // Height of an unselected category icon, as a fraction of the frame
    // height.  To be measured.
    category_icon_unselected: 0.06,
    // Height of the selected category icon, as a fraction of the frame
    // height.  To be measured.
    category_icon_selected: 0.09,
    // Horizontal spacing between category slots, as a fraction of the
    // frame width.  To be measured.
    category_spacing: 0.10,
    // Horizontal position of the selected (Game) category's centre, as a
    // fraction of the frame width.  To be measured.
    game_category_x: 0.22,
    // Height of the label under the selected category, as a fraction of the
    // frame height.  To be measured.
    category_label_h: 0.03,
    // Width of the label under the selected category, as a fraction of the
    // frame width.  To be measured.
    category_label_w: 0.08,
    // Gap between two rows of the column, as a fraction of the frame height.
    row_gap: 0.012,
    // Size of a placeholder row relative to the selected item.  The XMB
    // draws the receding rows smaller than the selected one.
    neighbour_scale: 0.55,
    // Placeholder rows drawn above the selected one: the whole row sits
    // above the category bar, so only one fits above it at these heights.
    neighbour_rows_above: 1,
    // Placeholder rows drawn below the selected one.
    neighbour_rows_below: 3,
    // Width of the title text area beside the icon, as a fraction of the
    // frame width.  To be measured.
    title_width: 0.29,
    // The index of the Game category in CATEGORIES.
    game_category: 6,
};

/// The layout constants as one table (see [`LAYOUT`]).
#[derive(Debug, Clone, Copy)]
pub struct Layout {
    pub icon: (u32, u32),
    pub overlay: (u32, u32),
    pub background_hd: (u32, u32),
    pub background_sd: (u32, u32),
    pub category_bar_y: f32,
    pub category_icon_unselected: f32,
    pub category_icon_selected: f32,
    pub category_spacing: f32,
    pub game_category_x: f32,
    pub category_label_h: f32,
    pub category_label_w: f32,
    pub row_gap: f32,
    pub neighbour_scale: f32,
    pub neighbour_rows_above: u32,
    pub neighbour_rows_below: u32,
    pub title_width: f32,
    pub game_category: usize,
}

/// Where one element sits inside the preview, in output pixels.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Rect {
    pub x: f32,
    pub y: f32,
    pub w: f32,
    pub h: f32,
}

/// The rectangles the preview draws for one mode, computed from the mode's
/// real pixel size and [`LAYOUT`].  Pure math: unit-tested without a window.
#[derive(Debug, Clone)]
pub struct PreviewRects {
    /// The whole preview canvas (the output signal).
    pub canvas: Rect,
    /// The background picture (PIC1, scaled to cover the frame), if any.
    pub background: Option<Rect>,
    /// The overlay picture (PIC0), 16:9 modes only.
    pub overlay: Option<Rect>,
    /// The selected row's icon (ICON0).
    pub selected_icon: Rect,
    /// The placeholder rows above the category bar, closest first.
    pub neighbour_icons: Vec<Rect>,
    /// The placeholder rows below the selected one, closest first.
    pub neighbour_below: Vec<Rect>,
    /// The title text area beside the selected icon, in frame pixels.
    pub title_area: Rect,
    /// The category bar across the top: the band the slot row sits in,
    /// from the top of the tallest unselected slot to the bottom of the
    /// selected one.
    pub category_bar: Rect,
    /// The label under the selected category's slot.
    pub category_label: Rect,
    /// The slot of each category icon in the bar, in CATEGORIES order.
    pub category_slots: Vec<Rect>,
}

/// Compute the preview rectangles for `mode`.
pub fn preview_rects(mode: &Mode, layout: &Layout) -> PreviewRects {
    let cw = mode.width as f32;
    let ch = mode.height as f32;
    // The layout constants are fractions of the frame; multiply by the
    // mode's real size so every element scales with the output frame.
    let fx = |v: f32| v * cw;
    let fy = |v: f32| v * ch;

    let canvas = Rect {
        x: 0.0,
        y: 0.0,
        w: cw,
        h: ch,
    };

    // Background: PIC1 fills the whole frame at every mode (the XMB shows
    // PIC1 as the background at all outputs; on 4:3 the XMB letterboxes
    // it, which the preview reproduces by covering the frame).
    let background = Some(Rect {
        x: 0.0,
        y: 0.0,
        w: cw,
        h: ch,
    });

    // Overlay: PIC0 (1000x560) only on 16:9 modes, drawn at its place.
    // To be measured: the exact place the XMB gives it.
    let overlay = if mode.aspect == Aspect::Wide {
        let (ow, oh) = layout.overlay;
        let w = ow as f32 * (ch / 1080.0);
        let h = oh as f32 * (ch / 1080.0);
        Some(Rect {
            x: (cw - w) / 2.0,
            y: (ch - h) / 2.0,
            w,
            h,
        })
    } else {
        None
    };

    // The game column runs vertically through the selected category: the
    // selected item (ICON0, 320x176 at 1080p) sits below the category bar
    // and its label, horizontally centred on the selected (Game) category,
    // with its title to the right and smaller placeholder items above the
    // bar and below the selected one.  Nothing overlaps: the rows step by
    // their own height plus a gap.
    let icon_w = layout.icon.0 as f32 * (ch / 1080.0);
    let icon_h = layout.icon.1 as f32 * (ch / 1080.0);
    let game_cx = fx(layout.game_category_x);
    let gap = fy(layout.row_gap);

    // The category bar: the band the slot row sits in, from the top of the
    // tallest unselected slot to the bottom of the selected one.
    let unselected_h = fy(layout.category_icon_unselected);
    let selected_cat_h = fy(layout.category_icon_selected);
    let bar_centre = fy(layout.category_bar_y);
    let category_bar = Rect {
        x: 0.0,
        y: bar_centre - selected_cat_h / 2.0,
        w: cw,
        h: selected_cat_h,
    };

    // The label under the selected category, then the selected item below
    // it, each separated by a gap.
    let category_label = Rect {
        x: game_cx - fx(layout.category_label_w) / 2.0,
        y: category_bar.y + category_bar.h + gap,
        w: fx(layout.category_label_w),
        h: fy(layout.category_label_h),
    };
    let selected_icon = Rect {
        x: game_cx - icon_w / 2.0,
        y: category_label.y + category_label.h + gap,
        w: icon_w,
        h: icon_h,
    };

    // The title text area sits to the right of the selected icon, on its
    // own row: from just after the icon to the end of title_width of the
    // frame width, vertically centred on the icon.
    let title_gap = 24.0 * (ch / 1080.0);
    let title_area = Rect {
        x: selected_icon.x + selected_icon.w + title_gap,
        y: selected_icon.y,
        w: fx(layout.title_width),
        h: selected_icon.h,
    };

    // The placeholder rows: smaller than the selected item, centred on its
    // axis, stepping by their own height plus a gap.  The row above the bar
    // sits entirely above it; the rows below start below the selected one.
    let neighbour_h = icon_h * layout.neighbour_scale;
    let neighbour_w = icon_w * layout.neighbour_scale;
    let step = neighbour_h + gap;
    let mut neighbour_icons = Vec::new();
    for i in 1..=layout.neighbour_rows_above {
        neighbour_icons.push(Rect {
            x: game_cx - neighbour_w / 2.0,
            y: category_bar.y - gap - neighbour_h * i as f32 - step * (i as f32 - 1.0),
            w: neighbour_w,
            h: neighbour_h,
        });
    }
    let mut neighbour_below = Vec::new();
    for i in 1..=layout.neighbour_rows_below {
        neighbour_below.push(Rect {
            x: game_cx - neighbour_w / 2.0,
            y: selected_icon.y + selected_icon.h + gap + step * (i as f32 - 1.0),
            w: neighbour_w,
            h: neighbour_h,
        });
    }

    // The category slots: the selected (Game) one at game_category_x of the
    // frame width, the categories before it to its left and the rest running
    // off to the right, spaced category_spacing of the frame width apart.
    let spacing_x = fx(layout.category_spacing);
    let category_slots = CATEGORIES
        .iter()
        .enumerate()
        .map(|(i, _)| {
            let centre_x = game_cx + spacing_x * (i as f32 - layout.game_category as f32);
            let h = if i == layout.game_category {
                selected_cat_h
            } else {
                unselected_h
            };
            let w = h; // square slots
            Rect {
                x: centre_x - w / 2.0,
                y: bar_centre - h / 2.0,
                w,
                h,
            }
        })
        .collect();

    PreviewRects {
        canvas,
        background,
        overlay,
        selected_icon,
        neighbour_icons,
        neighbour_below,
        title_area,
        category_bar,
        category_label,
        category_slots,
    }
}

/// The expected pixel size of one XMB asset, by name (case-insensitive,
/// extension optional): None for a name that is not an XMB asset.
pub fn asset_size(name: &str) -> Option<(u32, u32)> {
    crate::asset_rule(name).map(|(_, w, h)| (w, h))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn mode_table_has_the_five_outputs() {
        assert_eq!(MODES.len(), 5);
        assert_eq!(MODES[0].width, 1920);
        assert_eq!(MODES[0].height, 1080);
        assert_eq!(MODES[1].width, 1280);
        assert_eq!(MODES[1].height, 720);
        assert_eq!(MODES[2].width, 720);
        assert_eq!(MODES[2].height, 576);
        assert_eq!(MODES[3].width, 720);
        assert_eq!(MODES[3].height, 480);
        assert_eq!(MODES[4].aspect, Aspect::WideAnamorphic);
    }

    #[test]
    fn rects_scale_with_the_mode() {
        let layout = LAYOUT;
        let hd = preview_rects(&MODES[0], &layout);
        let sd = preview_rects(&MODES[3], &layout);
        // The canvas is the mode's real pixel size.
        assert_eq!(hd.canvas.w, 1920.0);
        assert_eq!(hd.canvas.h, 1080.0);
        assert_eq!(sd.canvas.w, 720.0);
        assert_eq!(sd.canvas.h, 480.0);
        // The icon keeps its proportion between modes.
        let ratio_hd = hd.selected_icon.w / hd.selected_icon.h;
        let ratio_sd = sd.selected_icon.w / sd.selected_icon.h;
        assert!((ratio_hd - ratio_sd).abs() < 0.01);
        // The icon is 320x176 at 1080p, scaled by height/1080 elsewhere.
        assert_eq!(hd.selected_icon.w, 320.0);
        assert_eq!(hd.selected_icon.h, 176.0);
        assert!((sd.selected_icon.w - 320.0 * 480.0 / 1080.0).abs() < 0.01);
    }

    #[test]
    fn overlay_only_on_wide_modes() {
        let layout = LAYOUT;
        assert!(preview_rects(&MODES[0], &layout).overlay.is_some());
        assert!(preview_rects(&MODES[1], &layout).overlay.is_some());
        assert!(preview_rects(&MODES[2], &layout).overlay.is_none());
        assert!(preview_rects(&MODES[3], &layout).overlay.is_none());
        assert!(preview_rects(&MODES[4], &layout).overlay.is_none());
    }

    #[test]
    fn background_covers_the_whole_frame_at_every_mode() {
        let layout = LAYOUT;
        for mode in MODES {
            let r = preview_rects(&mode, &layout);
            let bg = r.background.expect("background");
            assert_eq!(bg.x, 0.0);
            assert_eq!(bg.y, 0.0);
            assert_eq!(bg.w, r.canvas.w);
            assert_eq!(bg.h, r.canvas.h);
        }
    }

    #[test]
    fn neighbours_are_above_and_below() {
        let layout = LAYOUT;
        let r = preview_rects(&MODES[0], &layout);
        assert_eq!(
            r.neighbour_icons.len() + r.neighbour_below.len(),
            (layout.neighbour_rows_above + layout.neighbour_rows_below) as usize
        );
        let sel = r.selected_icon;
        let mut ys: Vec<f32> = r
            .neighbour_icons
            .iter()
            .chain(r.neighbour_below.iter())
            .map(|n| n.y)
            .collect();
        ys.sort_by(|a, b| a.partial_cmp(b).unwrap());
        // Two rows never overlap: they step by their own height plus a gap.
        let step = sel.h * layout.neighbour_scale + layout.row_gap * r.canvas.h;
        for pair in ys.windows(2) {
            assert!(
                (pair[1] - pair[0]) >= step - 0.01,
                "neighbour rows must step by their height plus a gap: {:?}",
                ys
            );
        }
        // Rows above the bar and below the selected item.
        let above = ys.iter().take_while(|y| **y < sel.y).count();
        let below = ys.iter().skip_while(|y| **y < sel.y).count();
        assert!(
            above == layout.neighbour_rows_above as usize
                && below == layout.neighbour_rows_below as usize,
            "rows above and below the bar: {:?}",
            ys
        );
    }

    #[test]
    fn category_bar_has_ten_slots_around_the_selected_one() {
        let layout = LAYOUT;
        for mode in MODES {
            let r = preview_rects(&mode, &layout);
            assert_eq!(r.category_slots.len(), CATEGORIES.len());
            // The selected (Game) slot is the largest.
            let sel = &r.category_slots[layout.game_category];
            for (i, slot) in r.category_slots.iter().enumerate() {
                if i != layout.game_category {
                    assert!(
                        slot.h <= sel.h + 0.01,
                        "unselected slots must not exceed the selected one"
                    );
                }
            }
            // Slots step by category_spacing of the frame width.
            let spacing = layout.category_spacing * r.canvas.w;
            let xs: Vec<f32> = r.category_slots.iter().map(|s| s.x + s.w / 2.0).collect();
            for pair in xs.windows(2) {
                assert!(
                    (pair[1] - pair[0] - spacing).abs() < 0.01,
                    "category slots must step by category_spacing: {:?}",
                    xs
                );
            }
        }
    }

    #[test]
    fn every_element_lies_inside_the_frame_at_every_mode() {
        let layout = LAYOUT;
        for mode in MODES {
            let r = preview_rects(&mode, &layout);
            let frame = r.canvas;
            let inside = |rect: &Rect| {
                rect.x >= -0.01
                    && rect.y >= -0.01
                    && rect.x + rect.w <= frame.w + 0.01
                    && rect.y + rect.h <= frame.h + 0.01
            };
            assert!(inside(&frame), "canvas");
            if let Some(bg) = r.background {
                assert!(inside(&bg), "background at {:?}", mode.name);
            }
            if let Some(ov) = r.overlay {
                assert!(inside(&ov), "overlay at {:?}", mode.name);
            }
            assert!(inside(&r.selected_icon), "selected icon at {:?}", mode.name);
            for n in r.neighbour_icons.iter().chain(r.neighbour_below.iter()) {
                // The placeholder rows stay inside the frame at every mode.
                assert!(
                    n.x >= -0.01
                        && n.x + n.w <= frame.w + 0.01
                        && n.y >= -0.01
                        && n.y + n.h <= frame.h + 0.01,
                    "placeholder row inside the frame at {:?}: {:?}",
                    mode.name,
                    n
                );
            }
            assert!(
                r.title_area.x >= -0.01
                    && r.title_area.y >= -0.01
                    && r.title_area.x + r.title_area.w <= frame.w + 0.01
                    && r.title_area.y + r.title_area.h <= frame.h + 0.01,
                "title area inside the frame at {:?}",
                mode.name
            );
            // The category row runs off the frame edges by design (ten
            // categories at category_spacing of the frame width span more
            // than the frame); only the selected (Game) slot must be
            // fully inside.
            let sel_slot = &r.category_slots[layout.game_category];
            assert!(
                sel_slot.x >= -0.01 && sel_slot.x + sel_slot.w <= frame.w + 0.01,
                "the selected category must be inside the frame at {:?}",
                mode.name
            );
        }
    }

    #[test]
    fn anamorphic_mode_is_wide_but_sd_sized() {
        let m = MODES[4];
        assert_eq!(m.aspect, Aspect::WideAnamorphic);
        assert_eq!(m.width, 720);
        assert_eq!(m.height, 480);
    }

    #[test]
    fn the_game_column_is_anchored_on_the_selected_category() {
        let layout = LAYOUT;
        for mode in MODES {
            let r = preview_rects(&mode, &layout);
            let sel = r.selected_icon;
            let sel_cx = sel.x + sel.w / 2.0;
            // The selected item is horizontally centred on the selected
            // (Game) category slot.
            let slot = &r.category_slots[layout.game_category];
            let slot_cx = slot.x + slot.w / 2.0;
            assert!(
                (sel_cx - slot_cx).abs() < 0.5,
                "game column centred on the selected category at {:?}",
                mode.name
            );
            // The title area sits to the right of the selected icon, on the
            // same row.
            assert!(
                r.title_area.x >= sel.x + sel.w - 0.01,
                "title starts after the icon at {:?}",
                mode.name
            );
            assert!(
                (r.title_area.y - sel.y).abs() < 0.01 && (r.title_area.h - sel.h).abs() < 0.01,
                "title row aligned with the selected icon at {:?}",
                mode.name
            );
            // Every placeholder row shares the column's axis: it is centred
            // on the selected item's centre (and so is narrower than it).
            for n in r.neighbour_icons.iter().chain(r.neighbour_below.iter()) {
                assert!(
                    ((n.x + n.w / 2.0) - (sel.x + sel.w / 2.0)).abs() < 0.01,
                    "placeholder rows share the column axis at {:?}",
                    mode.name
                );
                assert!(
                    n.w <= sel.w + 0.01 && n.h <= sel.h + 0.01,
                    "placeholder rows are smaller than the selected item at {:?}",
                    mode.name
                );
            }
        }
    }

    #[test]
    fn placeholder_rows_fit_inside_the_frame_at_every_mode() {
        let layout = LAYOUT;
        for mode in MODES {
            let r = preview_rects(&mode, &layout);
            let frame = r.canvas;
            for n in r.neighbour_icons.iter().chain(r.neighbour_below.iter()) {
                assert!(
                    n.y >= -0.01 && n.y + n.h <= frame.h + 0.01,
                    "placeholder row vertically inside the frame at {:?}: {:?}",
                    mode.name,
                    n
                );
            }
        }
    }

    #[test]
    fn title_area_is_beside_the_selected_icon_and_inside_the_frame() {
        let layout = LAYOUT;
        for mode in MODES {
            let r = preview_rects(&mode, &layout);
            let frame = r.canvas;
            let sel = r.selected_icon;
            let title = r.title_area;
            // To the right of the selected icon, same row height.
            assert!(
                title.x >= sel.x + sel.w - 0.01,
                "title starts after the icon at {:?}",
                mode.name
            );
            assert!(
                (title.y - sel.y).abs() < 0.01 && (title.h - sel.h).abs() < 0.01,
                "title row aligned with the selected icon at {:?}",
                mode.name
            );
            assert!(
                title.x >= -0.01
                    && title.x + title.w <= frame.w + 0.01
                    && title.y >= -0.01
                    && title.y + title.h <= frame.h + 0.01,
                "title area inside the frame at {:?}: {:?}",
                mode.name,
                title
            );
        }
    }
}
