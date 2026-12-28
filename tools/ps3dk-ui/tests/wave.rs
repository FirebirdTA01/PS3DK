//! The waveform view: its numbers without a window, and the pointer in one.

use std::ops::Range;
use std::sync::Arc;

use egui::{pos2, vec2, Context, Event, Modifiers, MouseWheelUnit, PointerButton, Pos2, RawInput, Rect};
use ps3dk_ui::wave::{snap, LoopEdge, Marks, Peaks, Play, Ruler, WaveView};

fn noise(len: usize) -> Vec<i16> {
    let mut x = 1u32;
    (0..len)
        .map(|_| {
            x = x.wrapping_mul(1_103_515_245).wrapping_add(12_345);
            (x >> 16) as i16
        })
        .collect()
}

#[test]
fn the_overview_gives_the_same_peaks_as_the_samples() {
    let samples = noise(1500);
    let peaks = Peaks::new(Arc::new(vec![vec![0; 1500], samples.clone()]));
    assert_eq!((peaks.len(), peaks.channels()), (1500, 2));
    for a in (0..1500).step_by(7) {
        for b in [a + 1, a + 2, a + 255, a + 256, a + 257, a + 700, 1500] {
            let part = &samples[a..b.min(1500)];
            let expected = (*part.iter().min().unwrap(), *part.iter().max().unwrap());
            assert_eq!(peaks.range(1, a..b.min(1500)), expected, "{a}..{b}");
        }
    }
    assert_eq!(peaks.range(0, 3..900), (0, 0));
}

#[test]
fn zoom_keeps_the_place_under_the_pointer() {
    let mut view = WaveView::new(100_000);
    assert_eq!(view.shown(), 0.0..100_000.0);
    for fraction in [0.25, 0.7, 0.5] {
        let place = |v: &WaveView| v.shown().start + (v.shown().end - v.shown().start) * fraction;
        let before = place(&view);
        view.zoom(3.0, fraction);
        assert!((place(&view) - before).abs() < 1e-6);
    }
    view.zoom(1e9, 0.5);
    assert!((view.shown().end - view.shown().start - 16.0).abs() < 1e-9, "16 samples are the closest");
    view.scroll(1e9);
    assert_eq!(view.shown().end, 100_000.0);
    view.zoom(1e-9, 0.1);
    assert_eq!(view.shown(), 0.0..100_000.0);
    view.scroll(-5.0);
    assert_eq!(view.shown().start, 0.0);
}

#[test]
fn a_range_is_shown_whole() {
    let mut view = WaveView::new(100_000);
    for range in [500..900, 0..50, 99_990..100_000, 0..100_000, 700..700] {
        view.show_range(&range);
        let shown = view.shown();
        assert!(shown.start <= range.start as f64 && shown.end >= range.end as f64, "{range:?} in {shown:?}");
        assert!(shown.end - shown.start <= (range.len() as f64 * 1.1).max(16.0) + 1e-6);
    }
    // At the selection when it is visible, else in the middle.
    view.show_range(&(1000..2000));
    view.zoom_at(4.0, &(1900..1900));
    assert!(view.sees(1900) && !view.sees(1500));
    view.show_range(&(1000..2000));
    view.zoom_at(4.0, &(9000..9000));
    assert!(view.sees(1500) && !view.sees(1900));
}

#[test]
fn short_and_empty_sounds_have_a_view() {
    for len in [0, 1, 5] {
        let mut view = WaveView::new(len);
        view.zoom(100.0, 0.3);
        view.show_range(&(0..len));
        view.scroll(3.0);
        view.show_all();
        assert_eq!(view.shown(), 0.0..len.max(1) as f64);
    }
}

#[test]
fn the_height_has_limits() {
    let mut view = WaveView::new(100);
    view.zoom_height(0.5);
    assert_eq!(view.gain(), 1.0);
    view.zoom_height(1e6);
    assert_eq!(view.gain(), 64.0);
}

#[test]
fn the_ruler_has_round_steps() {
    let labels = |least: f64, rate, n: &[u64]| {
        let ruler = Ruler::new(least, rate);
        assert!(ruler.step >= least * 0.999, "{} for {least}", ruler.step);
        n.iter().map(|&n| ruler.label(n)).collect::<Vec<_>>()
    };
    assert_eq!(labels(30_000.0, 44_100, &[0, 1, 60, 61]), ["0 s", "1 s", "1:00", "1:01"]);
    assert_eq!(labels(4000.0, 44_100, &[1, 10, 601]), ["0.1 s", "1.0 s", "1:00.1"]);
    assert_eq!(labels(1500.0, 44_100, &[1, 3]), ["0.05 s", "0.15 s"]);
    assert_eq!(labels(12.0 * 48_000.0, 48_000, &[1, 5]), ["15 s", "1:15"]);
    assert_eq!(labels(3000.0 * 48_000.0, 48_000, &[1]), ["60:00"]);
    // A full minute is never 0:60, also at rates that only a header can claim.
    for (step, per_minute) in [(0.001, 60_000), (0.002, 30_000), (0.005, 12_000), (0.01, 6000), (0.02, 3000), (0.05, 1200), (0.1, 600), (0.2, 300), (0.000_005, 12_000_000)] {
        let ruler = Ruler::new(step * 192e6, 192_000_000);
        for minute in 1..500 {
            let label = ruler.label(minute * per_minute);
            assert!(label.starts_with(&format!("{minute}:00")), "{label} for {minute} min in steps of {step} s");
        }
    }
    // Close up it counts samples.
    assert_eq!(labels(3.0, 44_100, &[2, 40]), ["10", "200"]);
    assert_eq!(labels(0.4, 44_100, &[7]), ["7"]);
    // Nothing that a file can claim stops it.
    for rate in [0, 1, u32::MAX] {
        for least in [0.01, 1.0, 1e9] {
            assert!(Ruler::new(least, rate).step.is_finite());
        }
    }
}

/// A window with only the view: 1000 points wide, one channel.
struct Window {
    ctx: Context,
    peaks: Peaks,
    view: WaveView,
    selection: Range<usize>,
    marks: Marks,
    moved: Option<(LoopEdge, usize)>,
    modifiers: Modifiers,
    width: f32,
    /// The lines of the last frame.
    lines: Vec<[Pos2; 2]>,
    /// The part of the scroll bar that moves.
    thumb: Rect,
    time: f64,
}

impl Window {
    fn new(len: usize) -> Window {
        let ctx = Context::default();
        ps3dk_ui::install(&ctx);
        let marks = Marks { rate: 1000, ..Default::default() };
        let peaks = Peaks::new(Arc::new(vec![noise(len)]));
        let mut w = Window { ctx, peaks, view: WaveView::new(len), selection: 0..0, marks, moved: None, modifiers: Modifiers::NONE, width: 1000.0, lines: vec![], thumb: Rect::NOTHING, time: 0.0 };
        w.frame(vec![]);
        w.frame(vec![]);
        w
    }

    fn frame(&mut self, events: Vec<Event>) {
        self.time += 0.1;
        let screen_rect = Some(Rect::from_min_size(Pos2::ZERO, vec2(self.width, 300.0)));
        let input = RawInput { screen_rect, time: Some(self.time), events, modifiers: self.modifiers, ..Default::default() };
        let ctx = self.ctx.clone();
        let out = ctx.run(input, |ctx| {
            egui::CentralPanel::default().frame(egui::Frame::none()).show(ctx, |ui| {
                assert_eq!(ui.available_width(), self.width);
                let moved = self.view.show(ui, &self.peaks, 100.0, &mut self.selection, &self.marks);
                self.moved = moved.or(self.moved);
            });
        });
        self.thumb = out.shapes.iter().filter_map(|s| match &s.shape {
            egui::Shape::Rect(r) if r.rect.height() == 10.0 => Some(r.rect),
            _ => None,
        }).last().unwrap();
        self.lines = out.shapes.iter().filter_map(|s| match s.shape {
            egui::Shape::LineSegment { points, .. } => Some(points),
            _ => None,
        }).collect();
    }

    fn button(&self, x: f32, pressed: bool) -> Event {
        Event::PointerButton { pos: pos2(x, 60.0), button: PointerButton::Primary, pressed, modifiers: self.modifiers }
    }

    fn click_at(&mut self, pos: Pos2) {
        self.time += 1.0;
        let button = |pressed| Event::PointerButton { pos, button: PointerButton::Primary, pressed, modifiers: Modifiers::NONE };
        self.frame(vec![Event::PointerMoved(pos)]);
        self.frame(vec![button(true)]);
        self.frame(vec![button(false)]);
    }

    fn click(&mut self, x: f32) {
        self.time += 1.0;
        self.frame(vec![Event::PointerMoved(pos2(x, 60.0))]);
        self.frame(vec![self.button(x, true)]);
        self.frame(vec![self.button(x, false)]);
    }

    fn drag(&mut self, from: f32, to: f32) {
        self.time += 1.0;
        self.frame(vec![Event::PointerMoved(pos2(from, 60.0))]);
        self.frame(vec![self.button(from, true)]);
        self.frame(vec![Event::PointerMoved(pos2((from + to) / 2.0, 60.0))]);
        self.frame(vec![Event::PointerMoved(pos2(to, 60.0))]);
        self.frame(vec![self.button(to, false)]);
        self.frame(vec![]);
    }

    fn wheel(&mut self, x: f32, delta: f32, modifiers: Modifiers) {
        self.modifiers = modifiers;
        self.frame(vec![Event::PointerMoved(pos2(x, 60.0))]);
        self.frame(vec![Event::MouseWheel { unit: MouseWheelUnit::Point, delta: vec2(0.0, delta), modifiers }]);
        // The wheel is smoothed over some frames.
        (0..20).for_each(|_| self.frame(vec![]));
        self.modifiers = Modifiers::NONE;
    }
}

#[test]
fn the_pointer_sets_the_cursor_and_selects() {
    let mut w = Window::new(10_000);
    w.click(300.0);
    assert_eq!(w.selection, 3000..3000);
    w.drag(200.0, 450.0);
    assert_eq!(w.selection, 2000..4500);
    w.drag(450.0, 200.0);
    assert_eq!(w.selection, 2000..4500, "backwards too");
    // With Shift the nearer end moves.
    w.modifiers = Modifiers::SHIFT;
    w.click(600.0);
    assert_eq!(w.selection, 2000..6000);
    w.click(100.0);
    assert_eq!(w.selection, 1000..6000);
    w.drag(500.0, 800.0);
    assert_eq!(w.selection, 1000..8000);
    w.modifiers = Modifiers::NONE;
    w.click(999.9);
    assert_eq!(w.selection, 9999..9999);
}

#[test]
fn a_selection_is_exact_when_single_samples_are_shown() {
    let mut w = Window::new(10_000);
    w.view.show_range(&(5000..5100));
    let shown = w.view.shown();
    let x = |sample: f64| ((sample - shown.start) / (shown.end - shown.start) * 1000.0) as f32;
    w.drag(x(5010.2), x(5019.8));
    assert_eq!(w.selection, 5010..5020);
    w.frame(vec![Event::PointerMoved(pos2(x(5010.2), 60.0))]);
    assert_eq!(w.view.pointer(), Some(5010));
    w.frame(vec![Event::PointerMoved(pos2(x(5010.9), 60.0))]);
    assert_eq!(w.view.pointer(), Some(5010), "the pointer is on this sample until the next begins");
}

#[test]
fn a_drag_past_the_edge_scrolls_on() {
    let mut w = Window::new(10_000);
    w.view.show_range(&(1000..2000));
    let end = w.view.shown().end;
    w.frame(vec![Event::PointerMoved(pos2(500.0, 60.0))]);
    w.frame(vec![w.button(500.0, true)]);
    for _ in 0..10 {
        w.frame(vec![Event::PointerMoved(pos2(1100.0, 60.0))]);
    }
    assert!(w.view.shown().end > end + 100.0);
    assert_eq!((w.selection.start, w.selection.end), (1500, w.view.shown().end.round() as usize));
}

#[test]
fn a_loop_end_is_dragged_and_the_selection_stays() {
    let mut w = Window::new(10_000);
    w.selection = 10..20;
    w.marks.loop_range = Some(2000..6000);
    w.drag(602.0, 700.0);
    assert_eq!((w.moved, w.selection.clone()), (None, 6020..7000), "a loop that cannot move does not catch the pointer");
    w.marks.loop_movable = true;
    w.selection = 10..20;
    w.drag(602.0, 700.0);
    assert_eq!((w.moved, w.selection.clone()), (Some((LoopEdge::End, 7000)), 10..20));
    w.drag(198.0, 100.0);
    assert_eq!((w.moved, w.selection.clone()), (Some((LoopEdge::Start, 1000)), 10..20));
    w.moved = None;
    w.drag(400.0, 300.0);
    assert_eq!((w.moved, w.selection.clone()), (None, 3000..4000));
}

#[test]
fn the_wheel_zooms_scrolls_and_changes_the_height() {
    let mut w = Window::new(10_000);
    w.wheel(250.0, 120.0, Modifiers::COMMAND | Modifiers::CTRL);
    let shown = w.view.shown();
    let size = shown.end - shown.start;
    assert!(size < 9000.0, "{shown:?}");
    assert!((shown.start + size * 0.25 - 2500.0).abs() < 1.0, "around the pointer: {shown:?}");
    w.wheel(250.0, -50.0, Modifiers::SHIFT);
    assert!(w.view.shown().start > shown.start + 1.0 && w.view.gain() == 1.0);
    let shown = w.view.shown();
    w.wheel(250.0, 120.0, Modifiers::ALT);
    assert!(w.view.gain() > 1.5 && w.view.shown() == shown);
    w.wheel(250.0, 120.0, Modifiers::NONE);
    assert!(w.view.shown() == shown, "the plain wheel is for the page");
}

#[test]
fn the_view_follows_what_plays() {
    let mut w = Window::new(10_000);
    let play = |run, start, at| Some(Play { run, start, at });
    w.view.show_range(&(1000..2000));
    let shown = w.view.shown();
    for at in [1500, 2000] {
        w.marks.play = play(1, 1500, at);
        w.frame(vec![]);
        assert_eq!(w.view.shown(), shown);
    }
    w.marks.play = play(1, 1500, 2100);
    w.frame(vec![]);
    assert_eq!(w.view.shown().start, 2100.0);
    // The user looks at another place: the view stays there.
    w.view.show_range(&(7000..8000));
    let shown = w.view.shown();
    for at in [2200, 9900] {
        w.marks.play = play(1, 1500, at);
        w.frame(vec![]);
        assert_eq!(w.view.shown(), shown);
    }
}

#[test]
fn a_start_is_followed_when_its_first_buffer_is_over() {
    let play = |run, start, at| Some(Play { run, start, at });
    let mut w = Window::new(10_000);
    let close = |w: &mut Window, from| {
        w.view.show_range(&(from..from + 16));
        w.frame(vec![]);
    };
    close(&mut w, 5000);
    w.marks.play = play(1, 5000, 5514);
    w.frame(vec![]);
    assert_eq!(w.view.shown().start, 5514.0);
    // Another start in the place of the first, without a frame between them.
    close(&mut w, 5000);
    w.marks.play = play(2, 5002, 5300);
    w.frame(vec![]);
    assert_eq!(w.view.shown().start, 5300.0);
    // A start elsewhere does not pull the user away, also when the one before
    // it was visible.
    w.marks.play = play(3, 100, 700);
    w.frame(vec![]);
    assert_eq!(w.view.shown().start, 5300.0);
}

#[test]
fn the_last_sample_is_drawn_at_every_width() {
    for width in [800.0, 800.5, 799.99, 1000.25] {
        let mut samples = vec![0; 48_000];
        samples[47_999] = i16::MAX;
        let mut w = Window::new(48_000);
        w.peaks = Peaks::new(Arc::new(vec![samples]));
        // Away from the end of the wave, where the cursor would be a line too.
        w.selection = 5..6;
        w.width = width;
        w.frame(vec![]);
        let tall: Vec<_> = w.lines.iter().filter(|l| l[1].y - l[0].y > 40.0).collect();
        assert_eq!(tall.len(), 1, "width {width}: {tall:?}");
        assert!((width - 2.0..width).contains(&tall[0][0].x), "width {width}: {tall:?}");
    }
}

#[test]
fn the_scroll_bar_goes_from_end_to_end() {
    let mut w = Window::new(48_000);
    for visible in [16, 24_000] {
        w.view.show_range(&(0..visible));
        w.view.scroll(-1e9);
        w.frame(vec![]);
        let (thumb, size) = (w.thumb, w.view.shown().end - w.view.shown().start);
        assert!(thumb.left() == 0.0 && thumb.width() >= 20.0);
        let way = 1000.0 - thumb.width();
        let at = |x: f32| pos2(thumb.center().x + x, thumb.center().y);
        let button = |x, pressed| Event::PointerButton { pos: at(x), button: PointerButton::Primary, pressed, modifiers: Modifiers::NONE };
        w.time += 1.0;
        w.frame(vec![Event::PointerMoved(at(0.0))]);
        w.frame(vec![button(0.0, true)]);
        w.frame(vec![Event::PointerMoved(at(way / 2.0))]);
        assert!((w.view.shown().start - (48_000.0 - size) / 2.0).abs() < 1.0, "{:?}", w.view.shown());
        w.frame(vec![Event::PointerMoved(at(way))]);
        w.frame(vec![]);
        assert!((w.view.shown().end - 48_000.0).abs() < 1.0, "{:?}", w.view.shown());
        assert!((w.thumb.right() - 1000.0).abs() < 0.1);
        // Past the end and back: the bar stays under the pointer.
        w.frame(vec![Event::PointerMoved(at(way + 200.0))]);
        w.frame(vec![Event::PointerMoved(at(0.0))]);
        w.frame(vec![button(0.0, false)]);
        w.frame(vec![]);
        assert!(w.view.shown().start.abs() < 1.0 && (w.view.shown().end - size).abs() < 1.0, "{:?}", w.view.shown());
    }
    // A click beside the bar goes there.
    w.click_at(pos2(600.0, w.thumb.center().y));
    assert!((w.view.shown().start + w.view.shown().end - 57_600.0).abs() < 100.0, "{:?}", w.view.shown());
}

#[test]
fn a_step_moves_the_selection_and_not_the_loop() {
    assert_eq!([0, 13, 14, 28, 41, 42].map(|n| snap(n, 28, 2800)), [0, 0, 28, 28, 28, 56]);
    // The end can be reached, also when it is no multiple.
    assert_eq!([2790, 2804, 2805, 2810, 9999].map(|n| snap(n, 28, 2810)), [2800, 2800, 2810, 2810, 2810]);
    assert_eq!([0, 1].map(|step| snap(285, step, 2810)), [285, 285]);
    let mut w = Window::new(10_000);
    w.marks.step = 28;
    w.click(300.0);
    assert_eq!(w.selection, 2996..2996);
    w.drag(200.0, 450.0);
    assert_eq!(w.selection, 1988..4508);
    w.drag(450.0, 200.0);
    assert_eq!(w.selection, 1988..4508);
    w.drag(450.0, 999.9);
    assert_eq!(w.selection, 4508..10_000);
    // The end that stays goes there as well.
    w.modifiers = Modifiers::SHIFT;
    w.selection = 1000..5000;
    w.click(450.0);
    assert_eq!(w.selection, 1008..4508);
    w.selection = 1000..5000;
    w.drag(480.0, 450.0);
    assert_eq!(w.selection, 1008..4508);
    w.modifiers = Modifiers::NONE;
    (w.marks.loop_range, w.marks.loop_movable) = (Some(2000..6000), true);
    w.drag(602.0, 705.0);
    assert_eq!((w.moved, w.selection.clone()), (Some((LoopEdge::End, 7050)), 1008..4508));
}
