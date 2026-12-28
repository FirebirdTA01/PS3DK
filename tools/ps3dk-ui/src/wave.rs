//! A waveform that can be zoomed down to single samples, scrolled and selected.
//!
//! [`WaveView`] holds what is visible; its methods need no window.  Positions
//! are borders between samples: 0 is before the first sample and the length is
//! behind the last one.  A selection is a range of them, and an empty range is
//! the cursor.

use std::ops::Range;
use std::sync::Arc;

use egui::{pos2, vec2, Align2, CursorIcon, FontId, Rect, Rounding, Sense, Shape, Ui};

use crate::{stroke, Palette, RADIUS_SM};

/// Samples per entry of the overview.
const BLOCK: usize = 256;
/// The view never shows fewer samples than this.
const CLOSEST: f64 = 16.0;
const MAX_GAIN: f32 = 64.0;
const RULER: f32 = 20.0;
/// How close the pointer must be to a loop marker to take it.
const GRAB: f32 = 5.0;

/// The samples, with the lowest and highest value of every block, so that a
/// long sound is drawn quickly.
pub struct Peaks {
    channels: Arc<Vec<Vec<i16>>>,
    blocks: Vec<Vec<(i16, i16)>>,
}

fn extremes(samples: &[i16]) -> (i16, i16) {
    samples.iter().fold((i16::MAX, i16::MIN), |(lo, hi), &s| (lo.min(s), hi.max(s)))
}

impl Peaks {
    /// All channels have the same length.
    pub fn new(channels: Arc<Vec<Vec<i16>>>) -> Peaks {
        let blocks = channels.iter().map(|c| c.chunks(BLOCK).map(extremes).collect()).collect();
        Peaks { channels, blocks }
    }

    /// Whether these are the peaks of exactly this sound in memory.
    pub fn is_of(&self, channels: &Arc<Vec<Vec<i16>>>) -> bool {
        Arc::ptr_eq(&self.channels, channels)
    }

    pub fn channels(&self) -> usize {
        self.channels.len()
    }

    /// Samples per channel.
    pub fn len(&self) -> usize {
        self.channels.first().map_or(0, Vec::len)
    }

    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }

    /// The lowest and highest sample of a range that is not empty.
    pub fn range(&self, channel: usize, range: Range<usize>) -> (i16, i16) {
        let samples = &self.channels[channel];
        let (first, last) = (range.start.div_ceil(BLOCK), range.end / BLOCK);
        if first >= last {
            return extremes(&samples[range]);
        }
        let parts = [extremes(&samples[range.start..first * BLOCK]), extremes(&samples[last * BLOCK..range.end])];
        let inside = self.blocks[channel][first..last].iter();
        inside.chain(&parts).fold((i16::MAX, i16::MIN), |(lo, hi), &(l, h)| (lo.min(l), hi.max(h)))
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum LoopEdge {
    Start,
    End,
}

/// Something that plays.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Play {
    /// Another number for every start.
    pub run: u64,
    /// The sample it started with.  The first buffer can be over before the view
    /// is drawn for the first time.
    pub start: usize,
    /// The sample that plays now.
    pub at: usize,
}

/// The multiple of `step` next to a place.  The end of the sound can always be
/// reached, also when it is none.
pub fn snap(place: usize, step: usize, len: usize) -> usize {
    let (place, step) = (place.min(len), step.max(1));
    let below = place / step * step;
    let above = (below + step).min(len);
    if place - below < above - place { below } else { above }
}

/// What is drawn over the waveform.
#[derive(Debug, Clone, Default)]
pub struct Marks {
    pub loop_range: Option<Range<usize>>,
    /// The user can drag the ends of the loop.
    pub loop_movable: bool,
    pub play: Option<Play>,
    pub rate: u32,
    /// The pointer selects whole multiples of this; 0 and 1 are every sample.
    pub step: usize,
}

#[derive(Debug, Clone, Copy)]
enum Drag {
    /// Select from here to the pointer.
    Select(usize),
    Loop(LoopEdge),
}

/// The visible part of a sound.
#[derive(Debug, Clone)]
pub struct WaveView {
    len: usize,
    start: f64,
    visible: f64,
    gain: f32,
    drag: Option<Drag>,
    /// Where the scroll bar was taken, and the start of the view then.
    bar: Option<(f32, f64)>,
    /// What played in the last frame.
    played: Option<Play>,
    pointer: Option<usize>,
}

impl WaveView {
    /// Show all of a sound of `len` samples.
    pub fn new(len: usize) -> WaveView {
        WaveView { len, start: 0.0, visible: len.max(1) as f64, gain: 1.0, drag: None, bar: None, played: None, pointer: None }
    }

    /// The sound has another length now.  The view keeps its place and its zoom,
    /// and one that showed everything still does.  A drag ends, because the place
    /// where it began belongs to the old samples.
    pub fn resize(&mut self, len: usize) {
        let all = self.visible >= self.len.max(1) as f64;
        self.len = len;
        self.played = None;
        self.drag = None;
        self.set(self.start, if all { f64::INFINITY } else { self.visible });
    }

    /// The visible borders, from the left to the right edge.
    pub fn shown(&self) -> Range<f64> {
        self.start..self.start + self.visible
    }

    /// How much taller than its true height the wave is drawn.
    pub fn gain(&self) -> f32 {
        self.gain
    }

    /// The sample under the pointer in the last frame.
    pub fn pointer(&self) -> Option<usize> {
        self.pointer
    }

    pub fn sees(&self, sample: usize) -> bool {
        self.shown().contains(&(sample as f64))
    }

    fn set(&mut self, start: f64, visible: f64) {
        let len = self.len.max(1) as f64;
        self.visible = visible.clamp(CLOSEST.min(len), len);
        self.start = start.clamp(0.0, len - self.visible);
    }

    /// Show `factor` times fewer samples.  The place at `fraction` of the width
    /// stays where it is.
    pub fn zoom(&mut self, factor: f64, fraction: f64) {
        let fixed = self.start + self.visible * fraction;
        let len = self.len.max(1) as f64;
        let visible = (self.visible / factor).clamp(CLOSEST.min(len), len);
        self.set(fixed - visible * fraction, visible);
    }

    /// Zoom at the selection or the cursor when it is visible, else in the middle.
    pub fn zoom_at(&mut self, factor: f64, selection: &Range<usize>) {
        let middle = (selection.start + selection.end) as f64 / 2.0;
        let fraction = (middle - self.start) / self.visible;
        self.zoom(factor, if (0.0..=1.0).contains(&fraction) { fraction } else { 0.5 });
    }

    pub fn scroll(&mut self, samples: f64) {
        self.set(self.start + samples, self.visible);
    }

    /// Scroll only when a place is not visible, and then to the middle.
    pub fn reveal(&mut self, place: usize) {
        let (place, shown) = (place as f64, self.shown());
        if place < shown.start || place > shown.end {
            self.set(place - self.visible / 2.0, self.visible);
        }
    }

    pub fn show_all(&mut self) {
        self.set(0.0, f64::INFINITY);
    }

    /// Fill the width with a range, with a little space on both sides.
    pub fn show_range(&mut self, range: &Range<usize>) {
        let size = range.len() as f64;
        let visible = (size * 1.1).max(CLOSEST);
        self.set(range.start as f64 - (visible - size) / 2.0, visible);
    }

    /// Draw the wave taller or flatter.
    pub fn zoom_height(&mut self, factor: f32) {
        self.gain = (self.gain * factor).clamp(1.0, MAX_GAIN);
    }

    /// Move on when the sample that plays leaves the view.  A user who has
    /// scrolled away from it is left alone.
    fn follow(&mut self, play: Option<Play>) {
        if let (Some(now), None) = (play, self.drag) {
            let old = self.played.filter(|old| old.run == now.run).map_or(now.start, |old| old.at);
            if self.sees(old) && !self.sees(now.at) {
                self.set(now.at as f64, self.visible);
            }
        }
        self.played = play;
    }

    /// Draw the ruler, one lane for each channel and the scroll bar, and act on
    /// the pointer.  Gives a loop end that the user drags, as a place that is
    /// not aligned to anything, whatever the step of the marks is.
    ///
    /// Drag selects, a click sets the cursor, Shift with a click extends the
    /// selection.  The wheel zooms with Ctrl, scrolls with Shift and changes the
    /// height with Alt.
    pub fn show(
        &mut self,
        ui: &mut Ui,
        peaks: &Peaks,
        lane_height: f32,
        selection: &mut Range<usize>,
        marks: &Marks,
    ) -> Option<(LoopEdge, usize)> {
        self.follow(marks.play);
        let lanes = peaks.channels.len();
        let gap = 4.0;
        let height = RULER + lanes as f32 * (lane_height + gap);
        let (rect, response) = ui.allocate_exact_size(vec2(ui.available_width(), height), Sense::click_and_drag());
        self.wheel(ui, rect, response.contains_pointer());
        let moved = self.act(ui, rect, &response, selection, marks);

        let p = Palette::of(ui);
        let painter = ui.painter_at(rect);
        let x = |place: f64| rect.left() + ((place - self.start) / self.visible) as f32 * rect.width();
        self.ruler(ui, rect, marks.rate);
        for lane in 0..lanes {
            let top = rect.top() + RULER + lane as f32 * (lane_height + gap);
            let area = Rect::from_min_size(pos2(rect.left(), top), vec2(rect.width(), lane_height));
            painter.rect_filled(area, Rounding::same(RADIUS_SM), p.surface_alt);
            let band = |range: &Range<usize>| Rect::from_x_y_ranges(x(range.start as f64)..=x(range.end as f64), area.y_range()).intersect(area);
            if let Some(range) = &marks.loop_range {
                painter.rect_filled(band(range), Rounding::ZERO, p.accent_soft);
            }
            if !Range::is_empty(selection) {
                painter.rect_filled(band(selection), Rounding::ZERO, p.accent.gamma_multiply(0.45));
            }
            self.lane(ui, area, peaks, lane);
            if let Some(range) = &marks.loop_range {
                for edge in [range.start, range.end] {
                    painter.vline(x(edge as f64), area.y_range(), stroke(2.0, p.accent));
                }
            }
            if Range::is_empty(selection) {
                painter.vline(x(selection.start as f64), area.y_range(), stroke(1.0, p.text));
            }
            if let Some(play) = marks.play {
                painter.vline(x(play.at as f64), area.y_range(), stroke(1.5, p.warning));
            }
        }
        self.scroll_bar(ui);
        moved
    }

    fn wheel(&mut self, ui: &Ui, rect: Rect, over: bool) {
        self.pointer = None;
        let Some(pos) = ui.input(|i| i.pointer.hover_pos()).filter(|_| over) else { return };
        let fraction = f64::from((pos.x - rect.left()) / rect.width()).clamp(0.0, 1.0);
        let (zoom, sideways, taller) = ui.input_mut(|i| {
            // The page must not scroll when the wheel changes the height.
            let taller = if i.modifiers.alt { std::mem::take(&mut i.smooth_scroll_delta.y) } else { 0.0 };
            (i.zoom_delta(), i.smooth_scroll_delta.x, taller)
        });
        if zoom != 1.0 {
            self.zoom(zoom.into(), fraction);
        }
        if sideways != 0.0 {
            self.scroll(-f64::from(sideways / rect.width()) * self.visible);
        }
        if taller != 0.0 {
            self.zoom_height((taller / 200.0).exp());
        }
        let sample = (self.start + fraction * self.visible) as usize;
        self.pointer = (sample < self.len).then_some(sample);
    }

    fn act(
        &mut self,
        ui: &Ui,
        rect: Rect,
        response: &egui::Response,
        selection: &mut Range<usize>,
        marks: &Marks,
    ) -> Option<(LoopEdge, usize)> {
        let edge_at = |view: &WaveView, x: f32| {
            let range = marks.loop_range.as_ref().filter(|_| marks.loop_movable)?;
            let place = |s: usize| rect.left() + ((s as f64 - view.start) / view.visible) as f32 * rect.width();
            let (start, end) = (place(range.start), place(range.end));
            let edge = if (x - start).abs() < (x - end).abs() || x <= start { (LoopEdge::Start, start) } else { (LoopEdge::End, end) };
            ((x - edge.1).abs() <= GRAB).then_some(edge.0)
        };
        let border = |view: &WaveView, x: f32| {
            let place = view.start + f64::from((x - rect.left()) / rect.width()) * view.visible;
            (place.round().max(0.0) as usize).min(view.len)
        };
        let snapped = |view: &WaveView, place: usize| snap(place, marks.step, view.len);
        if response.drag_started() {
            // Where the button went down, not where the drag was noticed.
            let from = ui.input(|i| i.pointer.press_origin()).unwrap_or(rect.min).x;
            self.drag = Some(match edge_at(self, from) {
                Some(edge) => Drag::Loop(edge),
                None if ui.input(|i| i.modifiers.shift) => Drag::Select(snapped(self, far_end(selection, border(self, from)))),
                None => Drag::Select(snapped(self, border(self, from))),
            });
        }
        let pointer = response.interact_pointer_pos();
        let mut moved = None;
        if let (Some(drag), Some(pos)) = (self.drag, pointer) {
            // Past an edge the view scrolls on, faster with more distance.
            let past = (pos.x - rect.right()).max(0.0) + (pos.x - rect.left()).min(0.0);
            if past != 0.0 && response.dragged() {
                self.scroll(f64::from(past / rect.width()) * self.visible * 0.2);
                ui.ctx().request_repaint();
            }
            let to = border(self, pos.x.clamp(rect.left(), rect.right()));
            match drag {
                Drag::Select(anchor) => {
                    let to = snapped(self, to);
                    *selection = anchor.min(to)..anchor.max(to);
                }
                Drag::Loop(edge) => moved = Some((edge, to)),
            }
        } else if let (true, Some(pos)) = (response.clicked(), pointer) {
            let to = border(self, pos.x);
            let anchor = snapped(self, if ui.input(|i| i.modifiers.shift) { far_end(selection, to) } else { to });
            let to = snapped(self, to);
            *selection = anchor.min(to)..anchor.max(to);
        }
        if !response.dragged() {
            self.drag = None;
        }
        let over_edge = response.hover_pos().is_some_and(|pos| edge_at(self, pos.x).is_some());
        if matches!(self.drag, Some(Drag::Loop(_))) || (self.drag.is_none() && over_edge) {
            ui.ctx().set_cursor_icon(CursorIcon::ResizeHorizontal);
        } else if response.hovered() {
            ui.ctx().set_cursor_icon(CursorIcon::Text);
        }
        moved
    }

    fn lane(&self, ui: &Ui, area: Rect, peaks: &Peaks, lane: usize) {
        let p = Palette::of(ui);
        let painter = ui.painter_at(area);
        let y = |s: i16| area.center().y - f32::from(s) / 32768.0 * self.gain * (area.height() / 2.0 - 3.0);
        painter.hline(area.x_range(), area.center().y, stroke(1.0, p.border));
        let wave = stroke(1.0, p.text_muted);
        let width = f64::from(area.width());
        if self.visible > width {
            // Whole columns over the whole width, so that the last sample is drawn.
            let columns = width.floor().max(1.0);
            let (step, wide) = (self.visible / columns, area.width() / columns as f32);
            for column in 0..columns as usize {
                let from = self.start + column as f64 * step;
                // One sample more on the left joins a column to the one before it.
                let (a, b) = ((from as usize).saturating_sub(1), ((from + step).ceil() as usize).min(self.len));
                if a >= b {
                    break;
                }
                let (lo, hi) = peaks.range(lane, a..b);
                let x = area.left() + (column as f32 + 0.5) * wide;
                painter.line_segment([pos2(x, y(hi) - 0.5), pos2(x, y(lo) + 0.5)], wave);
            }
            return;
        }
        // Few samples: a line through the middle of each.
        let wide = area.width() / self.visible as f32;
        let first = (self.start as usize).saturating_sub(1);
        let last = (self.shown().end.ceil() as usize + 1).min(self.len);
        let points: Vec<_> = (first..last)
            .map(|n| pos2(area.left() + ((n as f64 + 0.5 - self.start) as f32) * wide, y(peaks.channels[lane][n])))
            .collect();
        if wide >= 6.0 {
            for &point in &points {
                painter.circle_filled(point, 2.0, p.text);
            }
        }
        painter.add(Shape::line(points, wave));
    }

    fn ruler(&self, ui: &Ui, rect: Rect, rate: u32) {
        let p = Palette::of(ui);
        let painter = ui.painter_at(rect);
        let ruler = Ruler::new(self.visible / f64::from(rect.width()) * 90.0, rate);
        let first = (self.start / ruler.step).ceil() as u64;
        for n in first.. {
            let place = n as f64 * ruler.step;
            if place > self.shown().end {
                break;
            }
            let x = rect.left() + ((place - self.start) / self.visible) as f32 * rect.width();
            painter.vline(x, rect.top() + RULER - 5.0..=rect.top() + RULER, stroke(1.0, p.border_strong));
            painter.text(pos2(x + 3.0, rect.top() + 1.0), Align2::LEFT_TOP, ruler.label(n), FontId::proportional(11.0), p.text_faint);
        }
    }

    fn scroll_bar(&mut self, ui: &mut Ui) {
        let (rect, response) = ui.allocate_exact_size(vec2(ui.available_width(), 10.0), Sense::click_and_drag());
        let len = self.len.max(1) as f64;
        let per_point = len / f64::from(rect.width());
        let width = ((self.visible / per_point) as f32).max(rect.height() * 2.0).min(rect.width());
        // The bar has a least width, so its way is not the way of the samples.
        let (way, hidden) = (rect.width() - width, len - self.visible);
        let pointer = response.interact_pointer_pos();
        if response.drag_started() {
            self.bar = ui.input(|i| i.pointer.press_origin()).map(|from| (from.x, self.start));
        }
        if let (Some((from, start)), Some(pos), true) = (self.bar, pointer, way > 0.0) {
            self.set(start + f64::from((pos.x - from) / way) * hidden, self.visible);
        } else if let (true, Some(pos)) = (response.clicked(), pointer) {
            self.set(f64::from(pos.x - rect.left()) * per_point - self.visible / 2.0, self.visible);
        }
        if !response.dragged() {
            self.bar = None;
        }
        let p = Palette::of(ui);
        let round = Rounding::same(rect.height() / 2.0);
        ui.painter().rect_filled(rect, round, p.surface_alt);
        let left = if hidden > 0.0 { (self.start / hidden) as f32 * way } else { 0.0 };
        let bar = Rect::from_min_size(rect.min + vec2(left, 0.0), vec2(width, rect.height()));
        let color = if response.hovered() || response.dragged() { p.text_faint } else { p.border_strong };
        ui.painter().rect_filled(bar, round, color);
    }
}

/// The end of the selection that is farther away; it stays when the other moves.
fn far_end(selection: &Range<usize>, from: usize) -> usize {
    if from.abs_diff(selection.start) < from.abs_diff(selection.end) {
        selection.end
    } else {
        selection.start
    }
}

/// The distance of the marks of a ruler and their texts.
#[derive(Debug, Clone, PartialEq)]
pub struct Ruler {
    /// In samples.
    pub step: f64,
    /// Seconds per mark and the digits behind the point; `None` counts samples.
    time: Option<(f64, usize)>,
}

impl Ruler {
    /// Marks that are at least `least` samples apart: seconds, or samples when
    /// the marks are fewer than 20 samples apart.
    pub fn new(least: f64, rate: u32) -> Ruler {
        let nice = |least: f64| {
            let ten = 10f64.powf(least.log10().floor());
            // The last one is for a `least` that rounding has put below its power of ten.
            [1.0, 2.0, 5.0, 10.0].map(|m| m * ten).into_iter().find(|&s| s >= least * 0.999_999).unwrap_or(10.0 * ten)
        };
        let rate = f64::from(rate.max(1));
        let mut seconds = nice(least / rate);
        if seconds > 5.0 {
            // Parts and multiples of a minute.
            let steps = [10.0, 15.0, 30.0, 60.0, 120.0, 300.0, 600.0, 1800.0];
            seconds = steps.into_iter().find(|&s| s >= least / rate).unwrap_or_else(|| (least / rate / 3600.0).ceil() * 3600.0);
        }
        if seconds * rate < 20.0 {
            return Ruler { step: nice(least.max(1.0)).round(), time: None };
        }
        let digits = (-seconds.log10().floor()).max(0.0) as usize;
        Ruler { step: seconds * rate, time: Some((seconds, digits)) }
    }

    pub fn label(&self, n: u64) -> String {
        let Some((seconds, digits)) = self.time else { return (n as f64 * self.step).to_string() };
        // Rounded first: 59.9999 must become 1:00 and not 0:60.
        let scale = 10f64.powi(digits as i32);
        let time = (n as f64 * seconds * scale).round() / scale;
        if time < 60.0 {
            return format!("{time:.digits$} s");
        }
        let width = if digits > 0 { digits + 3 } else { 2 };
        format!("{}:{:0width$.digits$}", (time / 60.0) as u64, time % 60.0)
    }
}
