//! The XMB preview geometry: one table of layout constants, the output-mode
//! table, and the pure math that places the assets for a mode.
//!
//! Every number that positions or sizes something on the preview comes from
//! [`LAYOUT`] below, each entry citing its source.  Values marked
//! "to be measured" could not be sourced from public documentation and are
//! meant to be corrected from console screenshots.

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
    /// Which background picture the XMB uses at this mode.
    pub background: Background,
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

/// Which background the XMB shows behind the column at a mode.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Background {
    /// PIC1.PNG (1920x1080) — the 16:9 modes.
    Pic1,
    /// PIC2.PNG (310x250) — the 4:3 modes, where the XMB shows PIC2's
    /// place instead of PIC0/PIC1 (psdevwiki: "Only visible in 4:3
    /// screens (PIC0.PNG is ignored)").
    Pic2,
    /// No background picture; the XMB's default gradient.
    None,
}

/// The output modes, in the order the GUI lists them.
///
/// Resolutions: the PS3 video-out modes are public knowledge (1080p/1080i
/// 1920x1080, 720p 1280x720, 576p/576i 720x576, 480p/480i 720x480);
/// the psdevwiki XMB page groups the layout tables by exactly these four
/// heights (272, 480, 720, 1080) — see the crate README for the citation.
/// The 4:3 SD modes are 640x480/720x576 frames; the "wide SD" anamorphic
/// case stretches a 720-wide frame to 16:9 on a 16:9 display.
pub const MODES: [Mode; 5] = [
    Mode {
        name: "1080p / 1080i (1920x1080, 16:9)",
        width: 1920,
        height: 1080,
        aspect: Aspect::Wide,
        background: Background::Pic1,
    },
    Mode {
        name: "720p (1280x720, 16:9)",
        width: 1280,
        height: 720,
        aspect: Aspect::Wide,
        background: Background::Pic1,
    },
    Mode {
        name: "576p / 576i (720x576, 4:3)",
        width: 720,
        height: 576,
        aspect: Aspect::Standard,
        background: Background::Pic2,
    },
    Mode {
        name: "480p / 480i (720x480, 4:3)",
        width: 720,
        height: 480,
        aspect: Aspect::Standard,
        background: Background::Pic2,
    },
    Mode {
        name: "wide SD anamorphic (720-wide frame stretched to 16:9)",
        width: 720,
        height: 480,
        aspect: Aspect::WideAnamorphic,
        background: Background::Pic2,
    },
];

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
///   1080).  The table values themselves were not reachable from this
///   container; the rows below are estimates marked "to be measured".
/// - [observed] the familiar XMB look (wave column, category bar at the
///   bottom, icon left of the title) — a description, not a measurement.
pub const LAYOUT: Layout = Layout {
    // ICON0 size, from [wiki-cif].
    icon: (320, 176),
    // PIC0 size, from [wiki-cif].
    overlay: (1000, 560),
    // PIC1 size, from [wiki-cif].
    background_hd: (1920, 1080),
    // PIC2 size, from [wiki-cif].
    background_sd: (310, 250),
    // Height of the category bar (the row of category icons at the
    // bottom of the XMB), in 1080p pixels.  To be measured.
    category_bar_height: 96,
    // Left margin of the icon column, in 1080p pixels.  To be measured.
    column_left: 96,
    // Vertical centre of the selected row, as a fraction of the output
    // height.  To be measured.
    selected_row_y: 0.42,
    // Distance between neighbouring rows, in 1080p pixels.  To be
    // measured.
    row_spacing: 120,
    // Number of placeholder rows drawn above and below the selected one.
    neighbour_rows: 3,
    // Width of the title text area beside the icon, in 1080p pixels.
    // To be measured.
    title_width: 560,
};

/// The layout constants as one table (see [`LAYOUT`]).
#[derive(Debug, Clone, Copy)]
pub struct Layout {
    pub icon: (u32, u32),
    pub overlay: (u32, u32),
    pub background_hd: (u32, u32),
    pub background_sd: (u32, u32),
    pub category_bar_height: u32,
    pub column_left: u32,
    pub selected_row_y: f32,
    pub row_spacing: u32,
    pub neighbour_rows: u32,
    pub title_width: u32,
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
    /// The background picture (PIC1 on 16:9, PIC2's place on 4:3), if any.
    pub background: Option<Rect>,
    /// The overlay picture (PIC0), 16:9 modes only.
    pub overlay: Option<Rect>,
    /// The selected row's icon (ICON0).
    pub selected_icon: Rect,
    /// The neighbouring placeholder rows, above then below the selected one.
    pub neighbour_icons: Vec<Rect>,
    /// The category bar at the bottom.
    pub category_bar: Rect,
}

/// Compute the preview rectangles for `mode`.
pub fn preview_rects(mode: &Mode, layout: &Layout) -> PreviewRects {
    let cw = mode.width as f32;
    let ch = mode.height as f32;
    // The layout constants are stated in 1080p pixels; scale them to the
    // mode's height so a 720p preview shows the same proportions.
    let scale = ch / 1080.0;
    let s = |v: u32| v as f32 * scale;

    let canvas = Rect {
        x: 0.0,
        y: 0.0,
        w: cw,
        h: ch,
    };

    // Background: PIC1 fills the frame on 16:9; on 4:3 the XMB shows
    // PIC2's place (psdevwiki: PIC0 ignored on 4:3 screens).  The wide
    // anamorphic case stretches a 720-wide frame to the full width.
    let background = match mode.background {
        Background::Pic1 => Some(Rect {
            x: 0.0,
            y: 0.0,
            w: cw,
            h: ch,
        }),
        Background::Pic2 => {
            // PIC2 is 310x250, a 4:3-ish picture; on a 4:3 output it is
            // shown at its place, centred.  To be measured against the
            // real XMB.
            let (pw, ph) = layout.background_sd;
            let w = (pw as f32) * scale;
            let h = (ph as f32) * scale;
            Some(Rect {
                x: (cw - w) / 2.0,
                y: (ch - h) / 2.0,
                w,
                h,
            })
        }
        Background::None => None,
    };

    // Overlay: PIC0 (1000x560) only on 16:9 modes, drawn at its place.
    // To be measured: the exact place the XMB gives it.
    let overlay = if mode.aspect == Aspect::Wide {
        let (ow, oh) = layout.overlay;
        let w = (ow as f32) * scale;
        let h = (oh as f32) * scale;
        Some(Rect {
            x: (cw - w) / 2.0,
            y: (ch - h) / 2.0,
            w,
            h,
        })
    } else {
        None
    };

    // The icon column: left margin from the table, selected row at
    // selected_row_y of the height, neighbours above and below.
    let icon_w = s(layout.icon.0);
    let icon_h = s(layout.icon.1);
    let selected_cx = s(layout.column_left) + icon_w / 2.0;
    let selected_cy = ch * layout.selected_row_y;
    let selected_icon = Rect {
        x: selected_cx - icon_w / 2.0,
        y: selected_cy - icon_h / 2.0,
        w: icon_w,
        h: icon_h,
    };

    let spacing = s(layout.row_spacing);
    let mut neighbour_icons = Vec::new();
    for i in 1..=layout.neighbour_rows {
        let dy = spacing * i as f32;
        // Above: rows shrink and fade as they recede (the XMB wave).
        neighbour_icons.push(Rect {
            x: selected_icon.x,
            y: selected_icon.y - dy,
            w: icon_w,
            h: icon_h,
        });
        neighbour_icons.push(Rect {
            x: selected_icon.x,
            y: selected_icon.y + dy,
            w: icon_w,
            h: icon_h,
        });
    }

    let bar_h = s(layout.category_bar_height);
    let category_bar = Rect {
        x: 0.0,
        y: ch - bar_h,
        w: cw,
        h: bar_h,
    };

    PreviewRects {
        canvas,
        background,
        overlay,
        selected_icon,
        neighbour_icons,
        category_bar,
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
    fn sd_modes_use_pic2_wide_uses_pic1() {
        assert_eq!(MODES[0].background, Background::Pic1);
        assert_eq!(MODES[1].background, Background::Pic1);
        assert_eq!(MODES[2].background, Background::Pic2);
        assert_eq!(MODES[3].background, Background::Pic2);
        assert_eq!(MODES[4].background, Background::Pic2);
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
    fn neighbours_are_above_and_below() {
        let layout = LAYOUT;
        let r = preview_rects(&MODES[0], &layout);
        assert_eq!(r.neighbour_icons.len(), 2 * layout.neighbour_rows as usize);
        let sel = r.selected_icon;
        let mut ys: Vec<f32> = r.neighbour_icons.iter().map(|n| n.y).collect();
        ys.sort_by(|a, b| a.partial_cmp(b).unwrap());
        for pair in ys.windows(2) {
            assert!(
                (pair[1] - pair[0]) >= layout.row_spacing as f32 - 0.01,
                "neighbour rows must step by row_spacing: {:?}",
                ys
            );
        }
        // The first neighbour below starts at selected + row_spacing, the
        // first above at selected - row_spacing.
        let above = ys.iter().take_while(|y| **y < sel.y).count();
        let below = ys.iter().skip_while(|y| **y < sel.y).count();
        assert!(above >= 1 && below >= 1, "rows on both sides: {:?}", ys);
    }

    #[test]
    fn category_bar_sits_at_the_bottom() {
        let layout = LAYOUT;
        for mode in MODES {
            let r = preview_rects(&mode, &layout);
            assert!((r.category_bar.y + r.category_bar.h - r.canvas.h).abs() < 0.01);
            assert!(r.category_bar.h > 0.0);
        }
    }

    #[test]
    fn anamorphic_mode_is_wide_but_sd_sized() {
        let m = MODES[4];
        assert_eq!(m.aspect, Aspect::WideAnamorphic);
        assert_eq!(m.width, 720);
        assert_eq!(m.height, 480);
        // The anamorphic case shows PIC2's place, not PIC1's.
        assert_eq!(m.background, Background::Pic2);
    }
}
