//! The Timeline page: draws `timeline::layout` output and turns input into
//! `View` changes. All placement and hit testing lives in the tested model.

use crate::foreign::Labels;
use crate::model::{format_ms, TimeBase, ZoneKey};
use crate::timeline_foreign::{self as tf, FDrawKind, FTimeline, QueryCaps};
use std::sync::Arc;
use crate::timeline::{
    bar_details, color_slot, frame_marks, hit, layout, ruler, DrawKind, Timeline, View,
};
use eframe::egui::{self, Align2, Color32, FontId, Pos2, Rect, Sense, Shape, Stroke, Vec2};
use ps3dk_prof::Analysis;
use ps3dk_ui as ui;

const LABEL_W: f32 = 180.0;
/// Height of one depth row of bars.
pub const ROW_H: f32 = 20.0;
/// Space above the first depth row inside a track.
pub const TRACK_PAD: f32 = 4.0;
const RULER_H: f32 = 22.0;

/// Zone colours: 16 categorical colours that read on both the dark and light theme.
/// Every colour has white label text at >= 4.5:1 (WCAG 2.1) and is >= 3:1 against the
/// dark page/track and the light page; the smallest pairwise CIEDE2000 distance is 15.57.
/// Ordered so that neighbours in the list are far apart. The contrast and colour-distance
/// properties are checked by the unit test `zone_colors_meet_the_targets` below.
const ZONE_COLORS: [Color32; 16] = [
    Color32::from_rgb(0x0f, 0x87, 0x1e),
    Color32::from_rgb(0xc3, 0x00, 0xf0),
    Color32::from_rgb(0x5a, 0x69, 0x00),
    Color32::from_rgb(0x00, 0x4b, 0xff),
    Color32::from_rgb(0x96, 0x69, 0x00),
    Color32::from_rgb(0xe1, 0x00, 0x96),
    Color32::from_rgb(0x00, 0x78, 0xb4),
    Color32::from_rgb(0xe1, 0x0f, 0x0f),
    Color32::from_rgb(0x00, 0x78, 0x78),
    Color32::from_rgb(0xd2, 0x00, 0x4b),
    Color32::from_rgb(0x5a, 0x69, 0x5a),
    Color32::from_rgb(0x96, 0x69, 0x78),
    Color32::from_rgb(0xa5, 0x4b, 0x00),
    Color32::from_rgb(0x78, 0x69, 0xb4),
    Color32::from_rgb(0x78, 0x69, 0x5a),
    Color32::from_rgb(0x69, 0x69, 0x78),
];

/// Per-page state that survives between frames.
pub struct TimelineState {
    pub tl: Timeline,
    pub view: View,
    /// The capture window the bars are scoped to (None = all frames); kept across live snapshots.
    pub window: Option<ps3dk_prof::CaptureWindow>,
    box_from: Option<f32>,
    /// Where each track's bar area was drawn last frame, by track index.
    pub track_areas: Vec<Rect>,
    /// The capture is still arriving (a live session): offers Follow.
    pub live: bool,
    /// Keep the window on the newest data as snapshots arrive. Any zoom or
    /// pan by the user turns it off.
    pub follow: bool,
    /// The window shows the whole capture; a newer snapshot of a growing
    /// capture is fitted again rather than keeping the old width.
    pub fit_all: bool,
    /// SPU premise for the SPU/RSX rows: assume no decrementer wrap (W32) instead of R64.
    pub w32: bool,
    pub show_extrapolated: bool,
    /// Collapsed groups: PPU, SPU, RSX domains, AUTO verdict, busy, aggregates, flip-wait.
    pub collapsed: [bool; 7],
    pub auto_drawn: crate::timeline_auto::Layout,
    pub auto_areas: [Option<Rect>; 3],
    auto_extent: Option<(u64, u64)>,
    last_axis_all: bool,
    /// The SPU/RSX rows drawn this frame (from the Document's cache, for the current W32).
    pub foreign: Option<Arc<FTimeline>>,
    /// The axis also covers the finite interpolated SPU/RSX bounds ("Fit all"), not only the PPU data.
    pub axis_all: bool,
    /// SPU ticks tooltips: append the conditional isolation-slope figure (formatting only; no rebuild).
    pub spu_iso: bool,
    /// The last tooltip conversion (the hovered pair only).
    pub spu_conv: crate::timeline_spu::ConvCache,
    /// The SPU zone a click picked: its details panel is drawn under its lane while the rows it came from are shown.
    pub spu_pick: Option<SpuPick>,
}

/// A clicked SPU bar: the rows it belongs to (by identity), its track and bar, and its details lines (built once,
/// at the click).
#[derive(Debug, Clone)]
pub struct SpuPick {
    pub view: Arc<FTimeline>,
    pub track: usize,
    pub bar: usize,
    pub lines: Vec<String>,
}

impl SpuPick {
    /// The pick belongs to `fv` (the rows drawn this frame) and to `track`.
    pub fn is_for(&self, fv: &FTimeline, track: usize) -> bool {
        self.track == track && std::ptr::eq(Arc::as_ptr(&self.view), fv)
    }
}

impl TimelineState {
    pub fn new(a: &Analysis) -> TimelineState {
        let tl = crate::timeline::timeline(a);
        let view = View::fit(&tl);
        TimelineState {
            tl,
            view,
            window: None,
            box_from: None,
            track_areas: Vec::new(),
            live: false,
            follow: false,
            fit_all: true,
            w32: false,
            show_extrapolated: true,
            collapsed: [false; 7],
            auto_drawn: Default::default(),
            auto_areas: [None; 3],
            auto_extent: None,
            last_axis_all: false,
            foreign: None,
            axis_all: false,
            spu_iso: false,
            spu_conv: crate::timeline_spu::ConvCache::default(),
            spu_pick: None,
        }
    }

    /// Takes the Document's SPU/RSX rows for the current W32 (dropping any rows built under the other premise
    /// first), and for a capture with no PPU data adopts their extent as the axis.
    pub fn sync_foreign(&mut self, slot: &tf::ForeignTimelineSlot, a: &Analysis) {
        if self.foreign.as_ref().is_some_and(|f| f.w32 != self.w32) {
            self.foreign = None;
        }
        let v = slot.view(a, &self.tl, self.w32);
        if !self.tl.has_data {
            let (s, e) = match (v.extent, self.auto_extent) {
                (Some((a, b)), Some((c, d))) => (a.min(c), b.max(d)),
                (Some(x), None) | (None, Some(x)) => x,
                (None, None) => (0, 0),
            };
            if (self.tl.start, self.tl.end) != (s, e) {
                self.tl.start = s;
                self.tl.end = e;
                self.view = View::fit(&self.tl);
                self.fit_all = true;
            }
        }
        // The widened axis: the interpolated SPU/RSX bounds only (never an unbounded or extrapolated extent).
        let foreign = if self.axis_all { v.interp_extent } else { None };
        let automatic = self.auto_extent.map(|(lo, hi)| (self.tl.rel(lo), self.tl.rel(hi)));
        let extra = match (foreign, automatic) {
            (Some((a, b)), Some((c, d))) => Some((a.min(c), b.max(d))),
            (a, b) => a.or(b),
        };
        let axis_changed = self.axis_all != self.last_axis_all;
        self.last_axis_all = self.axis_all;
        if self.tl.extra != extra {
            self.tl.extra = extra;
            if self.fit_all || axis_changed {
                self.view = View::fit(&self.tl);
                self.fit_all = true;
            } else {
                if self.follow { self.view.t0 = self.tl.axis().1 - self.view.dt; }
                self.view.clamp(&self.tl);
            }
            self.box_from = None;
        }
        if self.spu_pick.as_ref().is_some_and(|k| !Arc::ptr_eq(&k.view, &v)) {
            self.spu_pick = None;
        }
        self.foreign = Some(v);
    }

    /// Rebuilds the tracks from a newer snapshot of the same capture,
    /// keeping the window, or moving it to the newest data under Follow, or
    /// refitting a whole-capture view. A shift-drag box in progress is kept
    /// when the window stays put, and cancelled when the window moves under
    /// it (its pixels would no longer mean the same times).
    pub fn refresh(&mut self, a: &Analysis) {
        // A newer snapshot keeps the picked capture window (and the user's view): only the picker refits.
        self.tl = match &self.window {
            Some(w) => crate::timeline::timeline_window(a, w),
            None => crate::timeline::timeline(a),
        };
        self.foreign = None; // the next frame takes the new snapshot's rows
        self.spu_pick = None; // its pair belongs to the old snapshot
        let before = self.view;
        if self.follow {
            self.view.t0 = self.tl.length() - self.view.dt;
        } else if self.fit_all {
            self.view = View::fit(&self.tl);
        }
        self.view.clamp(&self.tl);
        if self.view != before {
            self.box_from = None;
        }
    }

    /// A shift-drag box is being dragged.
    pub fn box_active(&self) -> bool {
        self.box_from.is_some()
    }

    /// Switches the state's timeline to capture window `w` (rebuilding its
    /// tracks from `a.span_in_window`, keeping no user zoom or selection,
    /// and re-deriving the visible window from the new bar set).  The next
    /// frame's `sync_foreign` picks up the window's SPU/RSX rows; we clear
    /// any pick that belonged to a different window.
    pub fn refresh_windowed(&mut self, a: &Analysis, w: &ps3dk_prof::CaptureWindow) {
        self.window = Some(w.clone());
        self.tl = crate::timeline::timeline_window(a, w);
        self.view = View::fit(&self.tl);
        self.fit_all = true;
        self.follow = false;
        self.foreign = None;
        self.spu_pick = None;
        self.box_from = None;
    }

    /// Switches the state's timeline to the unscoped capture (clearing the
    /// window-scoped bars, and any SPU/RSX row or zoom that belonged to a
    /// narrower window).
    pub fn refresh_unscoped(&mut self, a: &Analysis) {
        self.window = None;
        self.tl = crate::timeline::timeline(a);
        self.view = View::fit(&self.tl);
        self.fit_all = true;
        self.follow = false;
        self.foreign = None;
        self.spu_pick = None;
        self.box_from = None;
    }
}

pub fn draw(
    ctx: &egui::Context,
    slot: &tf::ForeignTimelineSlot,
    a: &Analysis,
    st: &mut TimelineState,
    selected: &mut Option<ZoneKey>,
) {
    draw_with_auto(ctx, slot, a, None, st, selected);
}

pub fn draw_with_auto(
    ctx: &egui::Context,
    slot: &tf::ForeignTimelineSlot,
    a: &Analysis,
    auto: Option<&crate::auto::AutoView>,
    st: &mut TimelineState,
    selected: &mut Option<ZoneKey>,
) {
    let pal = ui::Palette::of_ctx(ctx);
    let tb = TimeBase::of(a);
    let auto = auto.filter(|v| v.has_auto());
    st.auto_extent = auto.and_then(crate::timeline_auto::extent);
    st.auto_drawn = Default::default();
    st.auto_areas = [None; 3];
    st.sync_foreign(slot, a);
    let labels = Labels::build(a);
    egui::CentralPanel::default()
        .frame(
            egui::Frame::none()
                .fill(pal.bg)
                .inner_margin(egui::Margin::symmetric(ui::SPACE_XL, ui::SPACE_LG)),
        )
        .show(ctx, |p| {
            ui::page_header(
                p,
                "Timeline",
                "Every lane's spans by depth, with frame markers. Hatched lanes are not MEASUREMENT VALID.",
            );
            if tb.freq_hz.is_none() {
                ui::field_message(
                    p,
                    ui::Tone::Warning,
                    "No usable clock: the ruler and durations are in timebase ticks.",
                );
            }
            if st.tl.tracks.is_empty() {
                ui::field_message(p, ui::Tone::Neutral, "No PPU timeline lanes: no thread records are present in this capture.");
            } else if a.capture.spans.is_empty() {
                ui::field_message(p, ui::Tone::Neutral, "No PPU zones recorded: only the available frame markers can be shown.");
            }
            st.track_areas.clear();
            toolbar(p, st, tb, &*selected);
            let before = st.view;
            p.add_space(ui::SPACE_SM);
            let width = (p.available_width() - LABEL_W).max(100.0);
            draw_ruler(p, st, tb, width, &pal);
            p.spacing_mut().scroll = egui::style::ScrollStyle::solid();
            let w = &mut p.visuals_mut().widgets;
            w.inactive.bg_fill = pal.text_faint;
            w.hovered.bg_fill = pal.text_muted;
            w.active.bg_fill = pal.text_muted;
            // Drag belongs to the timeline (pan and box zoom), not to the
            // lane list; the list scrolls with its bar.
            egui::ScrollArea::vertical()
                .drag_to_scroll(false)
                .auto_shrink([false, false])
                .scroll_bar_visibility(egui::scroll_area::ScrollBarVisibility::AlwaysVisible)
                .show(p, |p| {
                    let fv = st.foreign.clone().unwrap_or_default();
                    let spu = fv.tracks.iter().filter(|t| matches!(t.source, ps3dk_prof::ext::SourceKey::Lane(_))).count();
                    let rsx = fv.tracks.len() - spu;
                    if group_header(p, st, 0, &format!("PPU threads ({})", st.tl.tracks.len()), &pal) {
                        for i in 0..st.tl.tracks.len() {
                            draw_track(p, a, st, i, width, tb, selected, &pal);
                            p.add_space(ui::SPACE_XS);
                        }
                    }
                    if let Some(v) = auto {
                        draw_auto_lanes(p, v, st, width, &pal);
                    }
                    if a.capture.ext.is_some() {
                        if let Some(n) = &fv.notice {
                            ui::field_message(p, ui::Tone::Warning, n);
                        }
                        p.add(egui::Label::new(egui::RichText::new(&fv.caption).small().color(pal.text_muted)).wrap());
                        for (g, title, want_gpu) in [(1usize, format!("SPU lanes ({spu})"), false), (2, format!("RSX domains ({rsx})"), true)] {
                            if group_header(p, st, g, &title, &pal) {
                                for (i, t) in fv.tracks.iter().enumerate() {
                                    if matches!(t.source, ps3dk_prof::ext::SourceKey::Gpu(_)) == want_gpu {
                                        draw_foreign_track(p, a, st, &labels, &fv, i, width, tb, &pal);
                                        p.add_space(ui::SPACE_XS);
                                    }
                                }
                            }
                        }
                    }
                });
            // Any change the user made to the window on the tracks ends Follow;
            // whether it now shows everything decides refitting.
            if st.view != before {
                st.follow = false;
                st.fit_all = st.view == View::fit(&st.tl);
            }
        });
}

fn draw_auto_lanes(p: &mut egui::Ui, v: &crate::auto::AutoView, st: &mut TimelineState, width: f32, pal: &ui::Palette) {
    use crate::timeline_auto as ta;
    let mut layout = ta::layout(v, &st.tl, &st.view, width as f64);
    let titles = [format!("AUTO verdicts ({} frames)", v.report.frames.len()),
        format!("AUTO RSX busy ({} merged intervals)", v.busy.bars.len()),
        format!("AUTO flip-wait ({} recorded scopes)", v.report.frames.iter().filter_map(|f| f.flip_wait_at.as_ref()).map(Vec::len).sum::<usize>())];
    for lane in 0..3 {
        if !group_header(p, st, [3,4,6][lane], &titles[lane], pal) {
            match lane { 0 => layout.verdict.clear(), 1 => layout.busy.clear(), _ => layout.flip_wait.clear() }
            layout.omitted[lane] = 0;
            continue;
        }
        if lane == 0 && layout.unplaced_frames != 0 {
            ui::field_message(p, ui::Tone::Neutral, &format!("{} frame row(s) have no associated valid PPU interval.", layout.unplaced_frames));
        }
        if lane == 1 {
            if let Some(notice) = v.busy.notice {
                ui::field_message(p, ui::Tone::Neutral, notice);
                continue;
            }
            p.add(egui::Label::new(egui::RichText::new("RSX reached-marker intervals, including RSX waits. Solid cores and uncertainty whiskers; no extrapolation.").small().color(pal.text_muted)).wrap());
            if v.busy.omitted != 0 {
                ui::field_message(p, ui::Tone::Neutral, &format!("{} retained operation(s) unavailable or outside clock-map support; not placed.", v.busy.omitted));
            }
            if v.ops_dropped() != 0 {
                ui::field_message(p, ui::Tone::Neutral, &format!("{} operation(s) dropped by reader retention; this lane is partial.", v.ops_dropped()));
            }
        }
        if lane == 2 {
            p.add(egui::Label::new(egui::RichText::new("Completed PPU flip-wait scopes, including scheduling and polling. Only recorded positions are drawn; additional or frame-spanning scopes remain aggregate counts.").small().color(pal.text_muted)).wrap());
        }
        if layout.omitted[lane] != 0 {
            ui::field_message(p, ui::Tone::Neutral, &format!("Showing the first {} visible bars; {} later visible bars are not painted. Zoom in to inspect them.", ta::PAINT_CAP, layout.omitted[lane]));
        }
        let bars = match lane { 0 => &layout.verdict, 1 => &layout.busy, _ => &layout.flip_wait };
        if bars.is_empty() {
            let why = if lane == 0 {
                if v.report.frames.is_empty() { "No AUTO coverage rows retained." }
                else if layout.unplaced_frames == v.report.frames.len() { "No AUTO frame has a valid placement token and interval." }
                else { "No AUTO frame intervals in the visible window." }
            } else if lane == 2 {
                if !v.report.tagged { "No flip-wait positions in this capture format; see frame aggregates below." }
                else if !v.report.frames.iter().any(|f| f.flip_wait_at.as_ref().is_some_and(|a| !a.is_empty())) { "No completed flip-wait positions recorded." }
                else { "No recorded flip-wait intervals in the visible window." }
            } else if v.busy.bars.is_empty() { "No mapped timed intervals retained." }
            else { "No mapped RSX intervals in the visible window." };
            ui::field_message(p, ui::Tone::Neutral, why);
        }
        let (rect, _) = p.allocate_exact_size(Vec2::new(LABEL_W + width, 38.0), Sense::hover());
        let area = Rect::from_min_max(Pos2::new(rect.left() + LABEL_W, rect.top()), rect.max);
        st.auto_areas[lane] = Some(area);
        let resp = p.interact(area, p.id().with(("auto-lane", lane)), Sense::click_and_drag());
        p.painter().text(rect.left_top() + Vec2::new(0.0, 10.0), Align2::LEFT_TOP,
            ["Frame verdict", "Mapped RSX intervals", "PPU flip-wait scopes"][lane], FontId::proportional(12.0), pal.text_muted);
        let painter = p.painter_at(area);
        painter.rect_filled(area, 2.0, pal.surface_alt);
        for b in bars {
            let left = area.left() + b.left as f32;
            let right = area.left() + b.right as f32;
            let color = match lane { 0 => crate::auto_ui::verdict_color(v.report.frames[b.index].verdict, pal), 1 => pal.accent, _ => pal.warning };
            if lane != 1 {
                let r = Rect::from_min_max(Pos2::new(left, area.top() + 6.0), Pos2::new(right.max(left + 1.0), area.bottom() - 6.0));
                painter.rect_filled(r, 1.0, color);
                if r.width() > 36.0 {
                    p.painter_at(r.intersect(area)).text(r.center(), Align2::CENTER_CENTER,
                        v.report.frames[b.index].frame.to_string(), FontId::proportional(11.0), pal.bg);
                }
            } else {
                let mid = area.center().y;
                painter.line_segment([Pos2::new(left, mid), Pos2::new(right.max(left + 1.0), mid)], Stroke::new(1.0_f32, color));
                for x in [left, right] {
                    painter.line_segment([Pos2::new(x, mid - 5.0), Pos2::new(x, mid + 5.0)], Stroke::new(1.0_f32, color));
                }
                if let Some((lo, hi)) = b.core {
                    painter.rect_filled(Rect::from_min_max(Pos2::new(area.left() + lo as f32, mid - 9.0),
                        Pos2::new(area.left() + hi as f32, mid + 9.0)), 1.0, color);
                }
            }
        }
        if let Some(pos) = resp.hover_pos() {
            let x = f64::from(pos.x - area.left());
            if let Some(b) = bars.iter().rev().find(|b| x >= b.left && x <= b.right.max(b.left + 1.0)) {
                let text = if lane == 0 {
                    let f = &v.report.frames[b.index];
                    format!("Frame {} (owner {}) | {}\n{}\n{}\nInterval: {}\nPPU interval: {}..{} ticks", f.frame, f.owner, f.verdict.key(), f.verdict.explanation(), f.reason,
                        v.format_ms(f.tb_end.saturating_sub(f.tb_begin)), f.tb_begin, f.tb_end)
                } else if lane == 2 {
                    let f = &v.report.frames[b.index];
                    let scope = b.scope.expect("recorded scope index");
                    let (begin,end) = f.flip_wait_at.as_ref().expect("recorded scopes")[scope];
                    format!("Frame {} (owner {}), scope {}\nDuration: {}\nPPU interval: {begin}..{end} ticks ({} ticks)\nFlip-wait scope elapsed time, including scheduling and polling; not an RSX busy interval.",
                        f.frame, f.owner, scope+1, v.format_ms(end-begin), end-begin)
                } else {
                    let b = &v.busy.bars[b.index];
                    format!("Frame {} (owner {}) | {} operation(s)\nRSX raw interval: {}..{}\nPPU begin: {}..{} ticks\nPPU end: {}..{} ticks\nConditional on the capture clock map; includes RSX waits.",
                        b.frame, b.owner, b.operations, b.raw_begin, b.raw_end, b.begin.0, b.begin.1, b.end.0, b.end.1)
                };
                resp.clone().on_hover_text(text);
            }
        }
        if let (Some(from), Some(pos)) = (st.box_from, resp.interact_pointer_pos()) {
            if resp.dragged() {
                let x = (pos.x - area.left()).clamp(0.0, width);
                let r = Rect::from_min_max(Pos2::new(area.left() + from.min(x), area.top()), Pos2::new(area.left() + from.max(x), area.bottom()));
                painter.rect_filled(r, 0.0, pal.accent.gamma_multiply(0.2));
            }
        }
        navigate(p, st, &resp, area, width);
        p.add_space(ui::SPACE_XS);
    }
    if group_header(p, st, 5, "AUTO presentation (frame aggregates)", pal) {
        p.add(egui::Label::new(egui::RichText::new(ta::presentation_notice(v)).small().color(pal.text_muted)).wrap());
        let observed = v.report.frames.iter().filter(|f| ta::has_observations(f)).count();
        if observed == 0 {
            p.label("No presentation observations in any frame");
        } else {
            p.label(format!("observations in {observed} of {} frames", v.report.frames.len()));
        }
        // Aggregate rows follow the same visible frames; there are no fabricated
        // time positions or widths. The summary counts the whole capture, and
        // an explicit zero-valued observation is retained alongside nonzero data.
        let visible: Vec<_> = v.report.frames.iter().filter(|f|
            ta::has_observations(f) && st.tl.rel(f.tb_end) >= st.view.t0
                && st.tl.rel(f.tb_begin) <= st.view.t0 + st.view.dt).collect();
        if observed != 0 && visible.is_empty() {
            p.label("No presentation observations in the visible window");
        }
        for f in visible.iter().take(128) {
            p.horizontal_top(|p| {
                p.add_sized([LABEL_W - ui::SPACE_SM, 20.0], egui::Label::new(format!("Frame {} / owner {}", f.frame, f.owner)));
                p.add(egui::Label::new(ta::presentation_short(f, TimeBase { freq_hz: Some(v.tb_freq) })).wrap())
                    .on_hover_text(ta::presentation_text(f));
            });
        }
        if visible.len() > 128 {
            ui::field_message(p, ui::Tone::Neutral, &format!("Showing the first 128 of {} visible frame aggregates. Zoom in to inspect later frames.", visible.len()));
        }
    }
    st.auto_drawn = layout;
}

fn toolbar(p: &mut egui::Ui, st: &mut TimelineState, tb: TimeBase, selected: &Option<ZoneKey>) {
    p.horizontal_wrapped(|p| {
        if ui::quiet_button(p, "Fit").clicked() {
            st.view = View::fit(&st.tl);
            st.follow = false;
            st.fit_all = true;
        }
        if ui::quiet_button(p, "Zoom in").clicked() {
            st.view.zoom(&st.tl, 0.5, 0.5);
            st.follow = false;
            st.fit_all = st.view == View::fit(&st.tl);
        }
        if ui::quiet_button(p, "Zoom out").clicked() {
            st.view.zoom(&st.tl, 0.5, 2.0);
            st.follow = false;
            st.fit_all = st.view == View::fit(&st.tl);
        }
        p.add_space(ui::SPACE_SM);
        p.checkbox(&mut st.w32, "SPU: assume no decrementer wrap (W32)");
        p.checkbox(&mut st.show_extrapolated, "Show extrapolated SPU/RSX bars");
        p.checkbox(&mut st.axis_all, "Fit all: axis includes SPU/RSX bounds");
        p.checkbox(&mut st.spu_iso, "SPU ticks: show the conditional isolation-slope figure in tooltips");
        if st.live {
            p.add_space(ui::SPACE_SM);
            let mut follow = st.follow;
            if p.checkbox(&mut follow, "Follow newest data").changed() {
                st.follow = follow;
                if follow {
                    st.fit_all = false;
                    st.view.t0 = st.tl.length() - st.view.dt;
                    st.view.clamp(&st.tl);
                }
            }
        }
        p.add_space(ui::SPACE_LG);
        let span = match tb.ms(st.view.dt) {
            Some(ms) => format_ms(ms),
            None => format!("{:.0} ticks", st.view.dt),
        };
        p.label(egui::RichText::new(format!("Window {span}")).strong()).on_hover_text(tb.ticks_f(st.view.dt));
        if let Some((name, tag)) = selected {
            p.add_space(ui::SPACE_LG);
            let label = if tag.is_empty() {
                name.clone()
            } else {
                format!("{name} [{tag}]")
            };
            p.label(format!("Highlighted: {label}"));
        }
    });
    let faint = ui::Palette::of(p).text_faint;
    p.label(
        egui::RichText::new(
            "Wheel: zoom at the pointer. Drag: pan. Shift+drag: zoom to the box. Double-click: fit. Click a span: highlight its zone.",
        )
        .small()
        .color(faint),
    );
}

fn draw_ruler(p: &mut egui::Ui, st: &TimelineState, tb: TimeBase, width: f32, pal: &ui::Palette) {
    let (rect, response) = p.allocate_exact_size(Vec2::new(LABEL_W + width, RULER_H), Sense::hover());
    response.on_hover_text(format!("Offsets from capture start {} PPU ticks; shown offset {}..{} ticks", st.tl.start, st.view.t0, st.view.t0 + st.view.dt));
    let painter = p.painter_at(rect);
    let x0 = rect.left() + LABEL_W;
    painter.line_segment(
        [
            Pos2::new(x0, rect.bottom()),
            Pos2::new(rect.right(), rect.bottom()),
        ],
        Stroke::new(1.0_f32, pal.border),
    );
    for (x, label) in ruler(&st.view, tb, width as f64, 90.0) {
        let x = x0 + x as f32;
        painter.line_segment(
            [
                Pos2::new(x, rect.bottom() - 6.0),
                Pos2::new(x, rect.bottom()),
            ],
            Stroke::new(1.0_f32, pal.text_faint),
        );
        let galley = painter.layout_no_wrap(
            label,
            FontId::proportional(11.0),
            pal.text_muted,
        );
        // Keep the final tick, but never clip the unit off its label at the viewport edge.
        if x + 3.0 + galley.size().x <= rect.right() {
            painter.galley(Pos2::new(x + 3.0, rect.top() + 2.0), galley, pal.text_muted);
        }
    }
}

#[allow(clippy::too_many_arguments)]
fn draw_track(
    p: &mut egui::Ui,
    a: &Analysis,
    st: &mut TimelineState,
    index: usize,
    width: f32,
    tb: TimeBase,
    selected: &mut Option<ZoneKey>,
    pal: &ui::Palette,
) {
    let track = &st.tl.tracks[index];
    // An invalid lane's reasons wrap under its name; the row grows to fit.
    let reasons = (!track.valid && !track.reasons.is_empty()).then(|| {
        p.fonts(|f| {
            f.layout(
                track.reasons.clone(),
                FontId::proportional(11.0),
                pal.text_muted,
                LABEL_W - ui::SPACE_SM,
            )
        })
    });
    let label_h = 34.0 + reasons.as_ref().map_or(0.0, |g| g.size().y + 4.0);
    let height = ((track.max_depth as f32 + 1.0) * ROW_H + 2.0 * TRACK_PAD)
        .max(44.0)
        .max(label_h);
    let (rect, _) = p.allocate_exact_size(Vec2::new(LABEL_W + width, height), Sense::hover());
    let label_rect =
        Rect::from_min_size(rect.min, Vec2::new(LABEL_W - ui::SPACE_SM, rect.height()));
    let area = Rect::from_min_max(Pos2::new(rect.left() + LABEL_W, rect.top()), rect.max);
    st.track_areas.push(area);
    let id = p.id().with(("track", track.incarnation));
    let resp = p.interact(area, id, Sense::click_and_drag());

    // Lane header.
    let painter = p.painter();
    let name = if track.name.is_empty() {
        format!("lane {}", track.incarnation)
    } else {
        format!("{} ({})", track.name, track.incarnation)
    };
    painter.text(
        label_rect.left_top() + Vec2::new(0.0, 2.0),
        Align2::LEFT_TOP,
        name,
        FontId::proportional(13.0),
        pal.text,
    );
    let (status, color) = if track.valid {
        ("VALID", pal.success)
    } else {
        ("NOT VALID", pal.warning)
    };
    painter.text(
        label_rect.left_top() + Vec2::new(0.0, 20.0),
        Align2::LEFT_TOP,
        status,
        FontId::proportional(11.0),
        color,
    );
    if let Some(galley) = reasons {
        let at = label_rect.left_top() + Vec2::new(0.0, 34.0);
        p.painter_at(label_rect).galley(at, galley, pal.text_muted);
    }

    // Track background, hatched when the lane is not valid.
    let painter = p.painter_at(area);
    painter.rect_filled(area, 2.0, pal.surface_alt);
    if !track.valid {
        let step = 8.0;
        let mut x = area.left() - area.height();
        while x < area.right() {
            painter.line_segment(
                [
                    Pos2::new(x, area.bottom()),
                    Pos2::new(x + area.height(), area.top()),
                ],
                Stroke::new(1.0_f32, pal.warning.gamma_multiply(0.25)),
            );
            x += step;
        }
    }
    for fx in frame_marks(&st.tl, track, &st.view, width as f64, 3.0) {
        let x = area.left() + fx as f32;
        painter.line_segment(
            [Pos2::new(x, area.top()), Pos2::new(x, area.bottom())],
            Stroke::new(1.0_f32, pal.border_strong),
        );
    }

    let draws = layout(&st.tl, track, &st.view, width as f64);
    for d in &draws {
        let top = area.top() + TRACK_PAD + d.depth as f32 * ROW_H;
        let x0 = area.left() + d.x0 as f32;
        let x1 = area.left() + d.x1 as f32;
        match d.kind {
            DrawKind::Dense { .. } => {
                let r = Rect::from_min_max(
                    Pos2::new(x0, top + 1.0),
                    Pos2::new(x1.max(x0 + 1.0), top + ROW_H - 1.0),
                );
                painter.rect_filled(r, 0.0, pal.text_faint);
            }
            DrawKind::Bar(i) => {
                let bar = &track.bars[i];
                let mut color = ZONE_COLORS[color_slot(&bar.key, ZONE_COLORS.len())];
                if selected.as_ref().is_some_and(|k| *k != bar.key) {
                    color = color.gamma_multiply(0.3);
                }
                if d.unavailable {
                    let c = Pos2::new(x0, top + ROW_H / 2.0);
                    painter.add(Shape::convex_polygon(
                        vec![
                            c + Vec2::new(0.0, -6.0),
                            c + Vec2::new(4.0, 0.0),
                            c + Vec2::new(0.0, 6.0),
                            c + Vec2::new(-4.0, 0.0),
                        ],
                        pal.warning,
                        Stroke::NONE,
                    ));
                    continue;
                }
                let r = Rect::from_min_max(
                    Pos2::new(x0, top + 1.0),
                    Pos2::new(x1.max(x0 + 1.0), top + ROW_H - 1.0),
                );
                painter.rect_filled(r, 2.0, color);
                if selected.as_ref() == Some(&bar.key) {
                    painter.rect_stroke(r, 2.0, Stroke::new(1.5_f32, pal.text));
                }
                if d.open_end {
                    // Open cap: a chevron at the data edge, not an end.
                    let ex = r.right();
                    let mid = r.center().y;
                    painter.add(Shape::line(
                        vec![
                            Pos2::new(ex - 6.0, r.top()),
                            Pos2::new(ex, mid),
                            Pos2::new(ex - 6.0, r.bottom()),
                        ],
                        Stroke::new(2.5_f32, pal.warning),
                    ));
                }
                if r.width() > 40.0 {
                    let text_clip = r.shrink2(Vec2::new(4.0, 0.0)).intersect(area);
                    p.painter_at(text_clip).text(
                        Pos2::new(text_clip.left(), r.center().y),
                        Align2::LEFT_CENTER,
                        &bar.key.0,
                        FontId::proportional(11.0),
                        Color32::WHITE,
                    );
                }
            }
        }
    }

    // Box being dragged.
    if let (Some(from), Some(pos)) = (st.box_from, resp.interact_pointer_pos()) {
        if resp.dragged() {
            let r = Rect::from_x_y_ranges(
                (area.left() + from).min(pos.x)..=(area.left() + from).max(pos.x),
                area.y_range(),
            );
            painter.rect_filled(r, 0.0, pal.accent.gamma_multiply(0.2));
        }
    }

    handle_input(p, st, index, &resp, area, width, &draws, a, tb, selected);
}

/// Shared wheel, pan and box-zoom behavior for PPU and AUTO lanes.
fn navigate(p: &mut egui::Ui, st: &mut TimelineState, resp: &egui::Response, area: Rect, width: f32) -> bool {
    let w = width as f64;
    // Wheel zooms here; the lane list's own scrolling must not also take it.
    if let Some(pos) = resp.hover_pos() {
        let (dy, dx) = p.input(|i| (i.smooth_scroll_delta.y, i.smooth_scroll_delta.x));
        if dy != 0.0 || dx != 0.0 {
            let anchor = f64::from(pos.x - area.left()) / w;
            if dy != 0.0 {
                st.view.zoom(&st.tl, anchor, (-f64::from(dy) * 0.002).exp());
            }
            if dx != 0.0 {
                st.view.pan(&st.tl, -f64::from(dx) / w);
            }
            p.ctx().input_mut(|i| i.smooth_scroll_delta = Vec2::ZERO);
        }
    }
    let shift = p.input(|i| i.modifiers.shift);
    if resp.drag_started() && shift {
        // The box starts where the button went down, not where egui
        // recognised the drag (a few pixels later).
        if let Some(pos) = p.input(|i| i.pointer.press_origin()) {
            st.box_from = Some(pos.x - area.left());
        }
    }
    // A shift-drag is a box (or a box cancelled by a refresh), never a pan.
    if resp.dragged() && st.box_from.is_none() && !shift {
        // On the first drag frame, pan by everything since the press, so the
        // pixels moved before egui recognised the drag are not lost.
        let dx = match (resp.drag_started(), p.input(|i| i.pointer.press_origin())) {
            (true, Some(origin)) => resp.interact_pointer_pos().map_or(0.0, |q| q.x - origin.x),
            _ => resp.drag_delta().x,
        };
        st.view.pan(&st.tl, -f64::from(dx) / w);
    }
    if resp.drag_stopped() {
        if let (Some(from), Some(pos)) = (st.box_from.take(), resp.interact_pointer_pos()) {
            let to = pos.x - area.left();
            if (to - from).abs() > 3.0 {
                st.view
                    .select(&st.tl, f64::from(from) / w, f64::from(to) / w);
            }
        }
    }
    if resp.double_clicked() {
        st.view = View::fit(&st.tl);
        return true;
    }

    false
}

#[allow(clippy::too_many_arguments)]
fn handle_input(
    p: &mut egui::Ui,
    st: &mut TimelineState,
    index: usize,
    resp: &egui::Response,
    area: Rect,
    width: f32,
    draws: &[crate::timeline::Draw],
    a: &Analysis,
    tb: TimeBase,
    selected: &mut Option<ZoneKey>,
) {
    if navigate(p, st, resp, area, width) { return; }
    let shift = p.input(|i| i.modifiers.shift);

    let Some(pos) = resp.hover_pos() else { return };
    let rel = pos.y - area.top() - TRACK_PAD;
    if rel < 0.0 {
        return;
    }
    let depth = (rel / ROW_H) as u8;
    let x = f64::from(pos.x - area.left());
    let track = &st.tl.tracks[index];
    if let Some(i) = hit(draws, depth, x) {
        let bar = track.bars[i].clone();
        let lines = bar_details(a, &bar, tb);
        resp.clone().on_hover_ui_at_pointer(|t| {
            for (n, l) in lines.iter().enumerate() {
                if n == 0 {
                    t.label(egui::RichText::new(l).strong());
                } else {
                    t.label(l);
                }
            }
        });
        if resp.clicked() {
            *selected = if selected.as_ref() == Some(&bar.key) {
                None
            } else {
                Some(bar.key)
            };
        }
    } else if let Some(n) = draws.iter().find_map(|d| match d.kind {
        DrawKind::Dense { count } if d.depth == depth && x >= d.x0 - 1.0 && x <= d.x1 + 1.0 => {
            Some(count)
        }
        _ => None,
    }) {
        resp.clone().on_hover_ui_at_pointer(|t| {
            t.label(format!(
                "{n} spans narrower than a pixel: zoom in to see them"
            ));
        });
    } else if resp.clicked() && !shift {
        *selected = None;
    }
}

/// A collapsible group title; true when the group is expanded.
fn group_header(p: &mut egui::Ui, st: &mut TimelineState, g: usize, title: &str, pal: &ui::Palette) -> bool {
    let mark = if st.collapsed[g] { "+" } else { "-" };
    let r = p.add(
        egui::Label::new(egui::RichText::new(format!("{mark} {title}")).strong().color(pal.text)).sense(Sense::click()),
    );
    if r.clicked() {
        st.collapsed[g] = !st.collapsed[g];
    }
    !st.collapsed[g]
}

#[allow(clippy::too_many_arguments)]
fn draw_foreign_track(
    p: &mut egui::Ui,
    a: &Analysis,
    st: &mut TimelineState,
    labels: &Labels,
    fv: &FTimeline,
    index: usize,
    width: f32,
    tb: TimeBase,
    pal: &ui::Palette,
) {
    let t = &fv.tracks[index];
    let text = track_text(t, tb);
    let galley = p.fonts(|f| f.layout(text.join("\n"), FontId::proportional(11.0), pal.text_muted, LABEL_W - ui::SPACE_SM));
    let label_h = 20.0 + galley.size().y + 4.0;
    let rows = if t.bars.is_empty() { 0.0 } else { t.max_depth as f32 + 1.0 };
    let height = (rows * ROW_H + 2.0 * TRACK_PAD).max(44.0).max(label_h);
    let (rect, _) = p.allocate_exact_size(Vec2::new(LABEL_W + width, height), Sense::hover());
    let label_rect = Rect::from_min_size(rect.min, Vec2::new(LABEL_W - ui::SPACE_SM, rect.height()));
    let area = Rect::from_min_max(Pos2::new(rect.left() + LABEL_W, rect.top()), rect.max);
    let id = p.id().with(("ftrack", index));
    let resp = p.interact(area, id, Sense::click_and_drag());
    let painter = p.painter();
    painter.text(label_rect.left_top() + Vec2::new(0.0, 2.0), Align2::LEFT_TOP, &t.label, FontId::proportional(13.0), pal.text);
    p.painter_at(label_rect).galley(label_rect.left_top() + Vec2::new(0.0, 20.0), galley, pal.text_muted);

    let painter = p.painter_at(area);
    painter.rect_filled(area, 2.0, pal.surface_alt);
    let w = width as f64;
    // Stretches with no placed pair: marked and labelled, never left blank (an unmapped epoch is a coverage line).
    for &(g0, g1) in &t.gaps {
        let x0 = area.left() + ((g0 - st.view.t0) / st.view.dt * w) as f32;
        let x1 = area.left() + ((g1 - st.view.t0) / st.view.dt * w) as f32;
        if x1 < area.left() || x0 > area.right() {
            continue;
        }
        let r = Rect::from_min_max(Pos2::new(x0.max(area.left()), area.top() + 1.0), Pos2::new(x1.min(area.right()), area.bottom() - 1.0));
        p.painter_at(r).rect_filled(r, 0.0, pal.text_faint.gamma_multiply(0.12));
        if r.width() > 90.0 {
            let at = Pos2::new(r.center().x, area.top() + TRACK_PAD + ROW_H / 2.0);
            p.painter_at(r).text(at, Align2::CENTER_CENTER, tf::GAP_LABEL, FontId::proportional(12.0), pal.text_muted);
        }
    }
    let l = tf::layout(t, &st.view, w, QueryCaps::default(), st.show_extrapolated);
    for d in &l.draws {
        let top = area.top() + TRACK_PAD + d.depth as f32 * ROW_H;
        let mid = top + ROW_H / 2.0;
        let (w0, w1) = (area.left() + d.w0 as f32, area.left() + d.w1 as f32);
        match d.kind {
            FDrawKind::Dense { .. } => {
                let r = Rect::from_min_max(Pos2::new(w0, top + 1.0), Pos2::new(w1.max(w0 + 1.0), top + ROW_H - 1.0));
                if d.extrapolated {
                    // An extrapolated run: outlined and hatched, never filled like interpolated bounds.
                    painter.rect_stroke(r, 0.0, Stroke::new(1.0_f32, pal.warning));
                    hatch(&p.painter_at(r), r, pal.warning);
                } else {
                    painter.rect_filled(r, 0.0, pal.text_faint);
                }
            }
            FDrawKind::Bar(i) => {
                let b = &t.bars[i];
                let key: ZoneKey = (labels.zone(a, b.bar.image, b.bar.desc), String::new());
                let color = ZONE_COLORS[color_slot(&key, ZONE_COLORS.len())];
                if d.tick {
                    // Under a pixel: a tick with its own hover (dashed when extrapolated).
                    let x = w0.max(area.left());
                    if d.extrapolated {
                        dashed(&painter, Pos2::new(x, top + 1.0), Pos2::new(x, top + ROW_H - 1.0), color);
                    } else {
                        painter.line_segment([Pos2::new(x, top + 1.0), Pos2::new(x, top + ROW_H - 1.0)], Stroke::new(1.5_f32, color));
                    }
                    continue;
                }
                // Whiskers: where it may have started or ended (dashed when extrapolated: a prediction).
                if d.extrapolated {
                    dashed(&painter, Pos2::new(w0, mid), Pos2::new(w1, mid), color);
                } else {
                    painter.line_segment([Pos2::new(w0, mid), Pos2::new(w1, mid)], Stroke::new(1.0_f32, color));
                }
                for (x, on) in [(w0, !d.arrow_left), (w1, !d.arrow_right)] {
                    if on {
                        painter.line_segment([Pos2::new(x, mid - 4.0), Pos2::new(x, mid + 4.0)], Stroke::new(1.0_f32, color));
                    }
                }
                if d.arrow_left {
                    let pts = vec![Pos2::new(w0 + 6.0, mid - 4.0), Pos2::new(w0, mid), Pos2::new(w0 + 6.0, mid + 4.0)];
                    painter.add(Shape::line(pts, Stroke::new(1.5_f32, color)));
                }
                if d.arrow_right {
                    let pts = vec![Pos2::new(w1 - 6.0, mid - 4.0), Pos2::new(w1, mid), Pos2::new(w1 - 6.0, mid + 4.0)];
                    painter.add(Shape::line(pts, Stroke::new(1.5_f32, color)));
                }
                if st.spu_pick.as_ref().is_some_and(|k| k.is_for(fv, index) && k.bar == i) {
                    let r = Rect::from_min_max(Pos2::new(w0 - 2.0, top), Pos2::new(w1 + 2.0, top + ROW_H));
                    painter.rect_stroke(r, 2.0, Stroke::new(1.5_f32, pal.text));
                }
                // Core: where it surely ran.
                if let Some((c0, c1)) = d.core {
                    let r = Rect::from_min_max(
                        Pos2::new(area.left() + c0 as f32, top + 2.0),
                        Pos2::new(area.left() + c1 as f32, top + ROW_H - 2.0),
                    );
                    if d.extrapolated {
                        // Hatched outline: a conditional prediction, never styled like an interpolated bound.
                        painter.rect_stroke(r, 2.0, Stroke::new(1.0_f32, color));
                        hatch(&p.painter_at(r), r, color);
                    } else {
                        painter.rect_filled(r, 2.0, color);
                        if r.width() > 40.0 {
                            let clip = r.shrink2(Vec2::new(4.0, 0.0)).intersect(area);
                            // an SPU ticks bar is labelled with its tick count, never with a length
                            let text = match &t.spu {
                                Some(info) => format!("{} {}", key.0, crate::timeline_spu::tick_label(info.pair(i))),
                                None => key.0.clone(),
                            };
                            p.painter_at(clip).text(
                                Pos2::new(clip.left(), r.center().y),
                                Align2::LEFT_CENTER,
                                &text,
                                FontId::proportional(11.0),
                                Color32::WHITE,
                            );
                        }
                    }
                }
            }
        }
    }
    if let Some(o) = l.omitted {
        let msg = tf::omission_text(o);
        painter.text(area.right_bottom() - Vec2::new(4.0, 2.0), Align2::RIGHT_BOTTOM, msg, FontId::proportional(11.0), pal.warning);
    }
    // Wheel and drag act on the shared window, as on a PPU track.
    let wf = width as f64;
    if let Some(pos) = resp.hover_pos() {
        let (dy, dx) = p.input(|i| (i.smooth_scroll_delta.y, i.smooth_scroll_delta.x));
        if dy != 0.0 || dx != 0.0 {
            let anchor = f64::from(pos.x - area.left()) / wf;
            if dy != 0.0 {
                st.view.zoom(&st.tl, anchor, (-f64::from(dy) * 0.002).exp());
            }
            if dx != 0.0 {
                st.view.pan(&st.tl, -f64::from(dx) / wf);
            }
            p.ctx().input_mut(|i| i.smooth_scroll_delta = Vec2::ZERO);
        }
        let rel = pos.y - area.top() - TRACK_PAD;
        if rel >= 0.0 {
            let depth = (rel / ROW_H) as u8;
            let x = f64::from(pos.x - area.left());
            // One reverse paint-order test for bars and dense runs alike: the topmost primitive answers.
            let topmost = tf::hit_any(&l, depth, x);
            // A click on an SPU bar opens its details panel; a click elsewhere on the lane closes it.
            if resp.clicked() && t.spu.is_some() {
                st.spu_pick = match (topmost, &t.spu, &st.foreign) {
                    (Some(tf::FHit::Bar(i)), Some(info), Some(view)) => {
                        let b = &t.bars[i];
                        let lines = crate::timeline_spu::details(info, &labels.zone(a, b.bar.image, b.bar.desc), i, tb.freq_hz);
                        Some(SpuPick { view: Arc::clone(view), track: index, bar: i, lines })
                    }
                    _ => None,
                };
            }
            if let Some(tf::FHit::Bar(i)) = topmost {
                let lines = match &t.spu {
                    Some(info) => {
                        let b = &t.bars[i];
                        let mut v = crate::timeline_spu::details(info, &labels.zone(a, b.bar.image, b.bar.desc), i, tb.freq_hz);
                        if let Some(c) = crate::timeline_spu::conversion_for(&mut st.spu_conv, index, info, i, st.spu_iso) {
                            v.push(c);
                        }
                        v
                    }
                    None => tf::details(a, labels, t, i, tb.freq_hz),
                };
                resp.clone().on_hover_ui_at_pointer(|tt| {
                    for (n, line) in lines.iter().enumerate() {
                        if n == 0 {
                            tt.label(egui::RichText::new(line).strong());
                        } else {
                            tt.label(line);
                        }
                    }
                });
            } else if let Some(tf::FHit::Dense { count, extrapolated }) = topmost {
                let line = tf::dense_text(count, extrapolated);
                resp.clone().on_hover_ui_at_pointer(|tt| {
                    tt.label(line);
                });
            }
        }
    }
    if resp.dragged() {
        st.view.pan(&st.tl, -f64::from(resp.drag_delta().x) / wf);
    }
    // The picked SPU zone's details panel, under its lane (UNPLACED zones are counted in the status line only).
    if let Some(k) = st.spu_pick.as_ref().filter(|k| k.is_for(fv, index)) {
        let lines = k.lines.clone();
        let mut close = false;
        egui::Frame::group(p.style()).fill(pal.surface).show(p, |p| {
            p.set_max_width(LABEL_W + width - 2.0 * ui::SPACE_SM);
            p.horizontal(|p| {
                p.label(egui::RichText::new(format!("{}: zone details", t.label)).strong());
                if ui::quiet_button(p, "Close").clicked() {
                    close = true;
                }
            });
            for line in &lines {
                p.label(egui::RichText::new(line).small());
            }
        });
        if close {
            st.spu_pick = None;
        }
    }
}

/// The label column text of a foreign track.  An SPU lane with order records shows its one status line (and a
/// refusal when it says something else); every other track its header, coverage, gaps and refusal lines.
pub fn track_text(t: &tf::FTrack, tb: TimeBase) -> Vec<String> {
    let mut text = vec![t.header.clone()];
    if t.spu.is_some() {
        if let Some(r) = t.refusal.as_ref().filter(|r| **r != t.header) {
            text.push(r.clone());
        }
        return text;
    }
    text.extend(t.coverage.iter().cloned());
    if let Some(line) = tf::gaps_line(t, tb) {
        text.push(line);
    }
    if let Some(r) = &t.refusal {
        text.push(r.clone());
    }
    text
}

/// Diagonal hatching inside `r` (clipped by the painter).
fn hatch(painter: &egui::Painter, r: Rect, color: Color32) {
    let mut x = r.left() - r.height();
    while x < r.right() {
        painter.line_segment([Pos2::new(x, r.bottom()), Pos2::new(x + r.height(), r.top())], Stroke::new(1.0_f32, color));
        x += 6.0;
    }
}

/// A dashed segment from `a` to `b` (4 px on, 3 px off).
fn dashed(painter: &egui::Painter, a: Pos2, b: Pos2, color: Color32) {
    let len = a.distance(b);
    if len < 1.0 {
        painter.circle_filled(a, 1.0, color);
        return;
    }
    let dir = (b - a) / len;
    let mut t = 0.0;
    while t < len {
        let e = (t + 4.0).min(len);
        painter.line_segment([a + dir * t, a + dir * e], Stroke::new(1.0_f32, color));
        t += 7.0;
    }
}

#[cfg(test)]
mod tests {
    use super::ZONE_COLORS;
    use eframe::egui::Color32;

    /// WCAG 2.1 relative luminance of an sRGB colour.
    fn rel_lum(c: Color32) -> f64 {
        let lin = |v: u8| {
            let v = v as f64 / 255.0;
            if v <= 0.04045 {
                v / 12.92
            } else {
                ((v + 0.055) / 1.055).powf(2.4)
            }
        };
        0.2126 * lin(c.r()) + 0.7152 * lin(c.g()) + 0.0722 * lin(c.b())
    }

    /// WCAG 2.1 contrast ratio between two colours.
    fn contrast(a: Color32, b: Color32) -> f64 {
        let (la, lb) = (rel_lum(a), rel_lum(b));
        let (hi, lo) = if la > lb { (la, lb) } else { (lb, la) };
        (hi + 0.05) / (lo + 0.05)
    }

    /// sRGB -> CIE Lab (D65), then CIEDE2000. The sRGB->Lab inverse gamma is
    /// ((v+0.055)/1.055)^2.4; getting that wrong is what made an earlier search
    /// believe a target was unreachable.
    fn to_lab(c: Color32) -> (f64, f64, f64) {
        let inv = |v: u8| {
            let v = v as f64 / 255.0;
            if v <= 0.04045 {
                v / 12.92
            } else {
                ((v + 0.055) / 1.055).powf(2.4)
            }
        };
        let (r, g, b) = (inv(c.r()), inv(c.g()), inv(c.b()));
        let x = r * 0.4124564 + g * 0.3575761 + b * 0.1804375;
        let y = r * 0.2126729 + g * 0.7151522 + b * 0.0721750;
        let z = r * 0.0193339 + g * 0.1191920 + b * 0.9503041;
        let (xn, yn, zn) = (0.95047_f64, 1.0, 1.08883);
        let f = |t: f64| {
            if t > 0.008856 {
                t.powf(1.0 / 3.0)
            } else {
                7.787 * t + 16.0 / 116.0
            }
        };
        let (fx, fy, fz) = (f(x / xn), f(y / yn), f(z / zn));
        (116.0 * fy - 16.0, 500.0 * (fx - fy), 200.0 * (fy - fz))
    }

    /// CIEDE2000 (Sharma, Gween & Bui 2005).
    fn ciede2000(c1: Color32, c2: Color32) -> f64 {
        let (l1, a1, b1) = to_lab(c1);
        let (l2, a2, b2) = to_lab(c2);
        let c1c = (a1 * a1 + b1 * b1).sqrt();
        let c2c = (a2 * a2 + b2 * b2).sqrt();
        let cbar = (c1c + c2c) / 2.0;
        let g = 0.5 * (1.0 - (cbar.powi(7) / (cbar.powi(7) + 25.0_f64.powi(7))).sqrt());
        let a1p = a1 * (1.0 + g);
        let a2p = a2 * (1.0 + g);
        let c1p = (a1p * a1p + b1 * b1).sqrt();
        let c2p = (a2p * a2p + b2 * b2).sqrt();
        if c1p == 0.0 && c2p == 0.0 {
            return 0.0;
        }
        let h1p = (b1.atan2(a1p).to_degrees() + 360.0) % 360.0;
        let h2p = (b2.atan2(a2p).to_degrees() + 360.0) % 360.0;
        let dlp = l2 - l1;
        let dcp = c2p - c1p;
        let dhp = if c1p * c2p == 0.0 {
            0.0
        } else {
            let mut d = h2p - h1p;
            if d > 180.0 {
                d -= 360.0;
            } else if d < -180.0 {
                d += 360.0;
            }
            d
        };
        let dhp = 2.0 * (c1p * c2p).sqrt() * (dhp.to_radians() / 2.0).sin();
        let lbarp = (l1 + l2) / 2.0;
        let cbarp = (c1p + c2p) / 2.0;
        let hbarp = if c1p * c2p == 0.0 {
            h1p + h2p
        } else if (h1p - h2p).abs() <= 180.0 {
            (h1p + h2p) / 2.0
        } else if h1p + h2p < 360.0 {
            (h1p + h2p + 360.0) / 2.0
        } else {
            (h1p + h2p - 360.0) / 2.0
        };
        let t = 1.0 - 0.17 * (hbarp - 30.0).to_radians().cos()
            + 0.24 * (2.0 * hbarp).to_radians().cos()
            + 0.32 * (3.0 * hbarp + 6.0).to_radians().cos()
            - 0.20 * (4.0 * hbarp - 63.0).to_radians().cos();
        let sl = 1.0 + 0.015 * (lbarp - 50.0).powi(2) / ((20.0 + (lbarp - 50.0).powi(2)).sqrt());
        let sc = 1.0 + 0.045 * cbarp;
        let sh = 1.0 + 0.015 * cbarp * t;
        let d_theta = 30.0 * (-(((hbarp - 275.0) / 25.0).powi(2))).exp();
        let rc = 2.0 * (cbarp.powi(7) / (cbarp.powi(7) + 25.0_f64.powi(7))).sqrt();
        let rt = (-((2.0 * d_theta).to_radians()).sin()) * rc;
        let dl = dlp / sl;
        let dc = dcp / sc;
        let dh = dhp / sh;
        (dl * dl + dc * dc + dh * dh + rt * dc * dh).sqrt()
    }

    /// Known values: pure red must be Lab 53.24 80.09 67.20 and contrast 1.0 with
    /// itself; white must be luminance 1.0. These pin the sRGB->Lab step.
    #[test]
    fn srgb_to_lab_known_values() {
        let red = Color32::from_rgb(0xff, 0x00, 0x00);
        let (l, a, b) = to_lab(red);
        assert!((l - 53.24).abs() < 0.01, "L* {l}");
        assert!((a - 80.09).abs() < 0.01, "a* {a}");
        assert!((b - 67.20).abs() < 0.01, "b* {b}");
        let white = Color32::from_rgb(0xff, 0xff, 0xff);
        assert!((rel_lum(white) - 1.0).abs() < 1e-9);
        assert!((contrast(red, red) - 1.0).abs() < 1e-9);
    }

    /// The 16 zone colours meet every target on the card.
    #[test]
    fn zone_colors_meet_the_targets() {
        let dark_page = Color32::from_rgb(0x0e, 0x11, 0x16);
        let dark_track = Color32::from_rgb(0x10, 0x14, 0x1a);
        let light_page = Color32::from_rgb(0xf4, 0xf6, 0xf9);
        let white = Color32::from_rgb(0xff, 0xff, 0xff);
        assert_eq!(ZONE_COLORS.len(), 16);
        for c in ZONE_COLORS {
            assert!(contrast(white, c) >= 4.5, "white text on {:06X}", ((c.r() as u32)<<16 | (c.g() as u32)<<8 | c.b() as u32));
            assert!(contrast(c, dark_page) >= 3.0, "dark page {:06X}", ((c.r() as u32)<<16 | (c.g() as u32)<<8 | c.b() as u32));
            assert!(contrast(c, dark_track) >= 3.0, "dark track {:06X}", ((c.r() as u32)<<16 | (c.g() as u32)<<8 | c.b() as u32));
            assert!(contrast(c, light_page) >= 3.0, "light page {:06X}", ((c.r() as u32)<<16 | (c.g() as u32)<<8 | c.b() as u32));
        }
        let mut min = f64::MAX;
        for i in 0..ZONE_COLORS.len() {
            for j in i + 1..ZONE_COLORS.len() {
                min = min.min(ciede2000(ZONE_COLORS[i], ZONE_COLORS[j]));
            }
        }
        assert!(min >= 15.0, "min CIEDE2000 {min}");
    }
}
