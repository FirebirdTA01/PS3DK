//! Tests of the window itself: they run its code without a screen, look for
//! texts where they are drawn, and click and type there.

use std::fs;
use std::path::Path;
use std::sync::Arc;
use std::time::{Duration, Instant};

use eframe::egui::{self, Event, Key, Modifiers, PointerButton, Pos2, Rect, Shape, ViewportCommand, ViewportEvent, ViewportId};
use vag_gui::audio::{Output, Playing, Progress, Renderer, Source};
use vag_gui::gui::App;
use vag_gui::model::{Format, Level, Model};
use vagconv::{decode_vag, encode_vag_channel, vag_info, write_wav};

struct NoDevice;
impl Output for NoDevice {
    fn start(&self, _: Source, _: u32) -> Result<Playing, String> {
        Err("no sound device".into())
    }
}

struct Window {
    ctx: egui::Context,
    app: App,
    texts: Vec<(String, Rect)>,
    /// What was put into the clipboard last.
    copied: String,
    /// The system asks the window to close in the next frame.
    closing: bool,
    /// What the window has told the system since then.
    commands: Vec<ViewportCommand>,
    /// The waveforms that are drawn.
    lanes: usize,
    /// The first of them.
    wave: Rect,
    height: f32,
    modifiers: Modifiers,
    time: f64,
}

fn collect(shape: &Shape, clip: Rect, texts: &mut Vec<(String, Rect)>) {
    match shape {
        Shape::Text(t) => {
            let rect = t.galley.rect.translate(t.pos.to_vec2());
            // Only what the user can see counts.
            if clip.contains(rect.center()) {
                texts.push((t.galley.text().to_owned(), rect));
            }
        }
        Shape::Vec(shapes) => shapes.iter().for_each(|s| collect(s, clip, texts)),
        _ => {}
    }
}

impl Window {
    fn open(path: &Path) -> Window {
        Window::open_with(path, NoDevice)
    }

    fn open_with(path: &Path, output: impl Output + 'static) -> Window {
        let ctx = egui::Context::default();
        ps3dk_ui::install(&ctx);
        let mut model = Model::new(Box::new(output));
        model.open(path);
        let mut window = Window { ctx, app: App::new(model), texts: vec![], copied: String::new(), closing: false, commands: vec![], lanes: 0, wave: Rect::NOTHING, height: 1700.0, modifiers: Modifiers::NONE, time: 0.0 };
        window.frame(vec![]);
        window.frame(vec![]);
        window
    }

    fn frame(&mut self, events: Vec<Event>) {
        self.frame_with(events, vec![]);
    }

    fn drop_file(&mut self, path: &Path) {
        self.frame_with(vec![], vec![egui::DroppedFile { path: Some(path.to_owned()), ..Default::default() }]);
        self.frame(vec![]);
    }

    fn frame_with(&mut self, events: Vec<Event>, dropped_files: Vec<egui::DroppedFile>) {
        self.time += 0.1;
        let size = egui::vec2(960.0, self.height);
        let mut input = egui::RawInput { screen_rect: Some(Rect::from_min_size(Pos2::ZERO, size)), time: Some(self.time), events, dropped_files, modifiers: self.modifiers, ..Default::default() };
        if std::mem::take(&mut self.closing) {
            input.viewports.entry(ViewportId::ROOT).or_default().events.push(ViewportEvent::Close);
        }
        let out = self.ctx.run(input, |ctx| self.app.show(ctx));
        if let Some(window) = out.viewport_output.get(&ViewportId::ROOT) {
            self.commands.extend(window.commands.iter().cloned());
        }
        if !out.platform_output.copied_text.is_empty() {
            self.copied = out.platform_output.copied_text.clone();
        }
        self.texts.clear();
        let lanes: Vec<Rect> = out.shapes.iter().filter_map(|s| match &s.shape {
            Shape::Rect(r) if [72.0, 110.0].contains(&r.rect.height()) && r.rect.width() > 500.0 => Some(r.rect),
            _ => None,
        }).collect();
        self.lanes = lanes.len();
        self.wave = lanes.first().copied().unwrap_or(Rect::NOTHING);
        out.shapes.iter().for_each(|s| collect(&s.shape, s.clip_rect, &mut self.texts));
    }

    fn sees(&self, text: &str) -> bool {
        self.texts.iter().any(|(t, _)| t.contains(text))
    }

    fn at(&self, text: &str) -> Pos2 {
        let found = self.texts.iter().find(|(t, _)| t == text);
        found.unwrap_or_else(|| panic!("no {text:?} in {:?}", self.texts.iter().map(|t| &t.0).collect::<Vec<_>>())).1.center()
    }

    /// The user closes the window.  Gives whether it closes: eframe does that
    /// unless it is told not to in the same frame.
    fn close(&mut self) -> bool {
        self.closing = true;
        self.commands.clear();
        self.frame(vec![]);
        let closes = !self.commands.contains(&ViewportCommand::CancelClose);
        self.frame(vec![]);
        closes
    }

    fn click(&mut self, pos: Pos2) {
        let button = |pressed| Event::PointerButton { pos, button: PointerButton::Primary, pressed, modifiers: Modifiers::NONE };
        self.frame(vec![Event::PointerMoved(pos)]);
        self.frame(vec![button(true)]);
        self.frame(vec![button(false)]);
        self.frame(vec![]);
    }

    /// Select in the waveform with the mouse, from one sample to another.
    fn drag(&mut self, from: usize, to: usize) {
        let (wave, len) = (self.wave, self.app.model.sound.as_ref().unwrap().len());
        let pos = |sample: usize| egui::pos2(wave.left() + sample as f32 / len as f32 * wave.width(), wave.center().y);
        let button = |at, pressed| Event::PointerButton { pos: pos(at), button: PointerButton::Primary, pressed, modifiers: Modifiers::NONE };
        self.frame(vec![Event::PointerMoved(pos(from))]);
        self.frame(vec![button(from, true)]);
        self.frame(vec![Event::PointerMoved(pos((from + to) / 2))]);
        self.frame(vec![Event::PointerMoved(pos(to))]);
        self.frame(vec![button(to, false)]);
        self.frame(vec![]);
    }

    fn press(&mut self, text: &str) {
        self.click(self.at(text));
    }

    fn key(&mut self, key: Key, modifiers: Modifiers) {
        self.frame(vec![Event::Key { key, physical_key: None, pressed: true, repeat: false, modifiers }]);
        self.frame(vec![]);
    }

    /// Click the field that shows `old`, and type over it.
    fn type_over(&mut self, old: &str, new: &str) {
        self.press(old);
        self.key(Key::A, Modifiers::COMMAND);
        self.frame(vec![Event::Text(new.into())]);
        self.frame(vec![]);
    }

    fn wait(&mut self) {
        let start = Instant::now();
        while self.app.model.is_busy() {
            assert!(start.elapsed() < Duration::from_secs(20));
            std::thread::sleep(Duration::from_millis(2));
            self.frame(vec![]);
        }
        self.frame(vec![]);
    }
}

fn stereo(dir: &Path) -> std::path::PathBuf {
    let samples: Vec<i16> = (0..2 * 2810).map(|i| (i * 37 % 9000) as i16).collect();
    let path = dir.join("bell.wav");
    fs::write(&path, write_wav(&samples, 2, 22_050).unwrap()).unwrap();
    path
}

#[test]
fn a_wrong_loop_is_corrected_and_exported() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    assert!(w.sees("Stereo") && w.sees("22050 Hz") && w.sees("2810 samples"));
    assert!(w.sees("bell_L.vag") && w.sees("bell_R.vag") && !w.sees("exists"));

    // The switch is left of its label.
    w.click(w.at("The sound repeats") - egui::vec2(75.0, 0.0));
    assert!(w.app.model.loop_on);
    assert!(w.sees("The 10 samples behind the end are not written."));
    // The selection shows "0" too, above the loop.
    let start = w.texts.iter().filter(|(t, _)| t == "0").map(|t| t.1.center()).max_by(|a, b| a.y.total_cmp(&b.y)).unwrap();
    w.click(start);
    w.key(Key::A, Modifiers::COMMAND);
    w.frame(vec![Event::Text("30".into())]);
    w.frame(vec![]);
    assert!(w.sees("30 is not a multiple of 28 samples") && w.sees("Use 28") && w.sees("Use 56"));
    w.press("Export");
    assert!(!w.app.model.is_busy() && fs::read_dir(dir.path()).unwrap().count() == 1, "a wrong loop is not exported");

    w.press("Use 56");
    assert!(!w.sees("not a multiple"));
    w.press("Export");
    w.wait();
    assert!(w.sees("Wrote"));
    for name in ["bell_L.vag", "bell_R.vag"] {
        let info = vag_info(&fs::read(dir.path().join(name)).unwrap()).unwrap();
        assert_eq!((info.name.as_str(), info.loop_range), ("bell", Some((56, 2800))));
    }
}

#[test]
fn the_window_asks_before_it_replaces() {
    let dir = tempfile::tempdir().unwrap();
    let old = dir.path().join("bell_R.vag");
    fs::write(&old, b"old").unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    assert!(w.sees("exists"));
    w.press("Export");
    assert!(w.sees("Replace this file?"));
    // Nothing behind the question can be used.
    let texts = w.texts.clone();
    let play = texts.iter().find(|(t, _)| t == "Play source").unwrap().1.center();
    w.click(play);
    assert_ne!(w.app.model.status.0, Level::Bad, "the click went through");
    let other = dir.path().join("other.wav");
    fs::copy(dir.path().join("bell.wav"), &other).unwrap();
    w.drop_file(&other);
    assert!(w.sees("Replace this file?") && w.app.model.stem() == "bell");
    w.press("Cancel");
    assert!(!w.sees("Replace this file?") && fs::read(&old).unwrap() == b"old");
    w.key(Key::S, Modifiers::COMMAND);
    w.key(Key::Escape, Modifiers::NONE);
    assert!(!w.sees("Replace this file?") && fs::read(&old).unwrap() == b"old");
    w.press("Export");
    w.press("Replace");
    w.wait();
    assert!(w.sees("Wrote") && fs::read(&old).unwrap() != b"old");
    w.drop_file(&other);
    assert_eq!(w.app.model.stem(), "other");
}

#[test]
fn the_same_path_with_a_new_sound_is_drawn_again() {
    let dir = tempfile::tempdir().unwrap();
    let path = dir.path().join("bell.wav");
    fs::write(&path, write_wav(&[500; 2810], 1, 22_050).unwrap()).unwrap();
    let mut w = Window::open(&path);
    assert!(w.sees("Mono") && w.lanes == 1);
    stereo(dir.path());
    w.drop_file(&path);
    assert!(w.sees("Stereo"));
    assert_eq!(w.lanes, 2);
}

#[test]
fn a_waiting_preview_can_be_stopped() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    // A sound of a minute, so that the encoder is still at work.
    fs::write(dir.path().join("long.wav"), write_wav(&vec![700; 2_600_000], 1, 44_100).unwrap()).unwrap();
    w.drop_file(&dir.path().join("long.wav"));
    w.press("Play encoded");
    assert!(w.app.model.is_busy());
    w.press("Stop");
    assert!(!w.app.model.is_busy() && w.sees("Stopped"));
}

#[test]
fn a_failed_export_stays_until_it_is_dismissed() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    let right = dir.path().join("bell_R.vag");
    fs::write(&right, b"old").unwrap();
    w.press("Export");
    fs::remove_file(&right).unwrap();
    fs::create_dir(&right).unwrap();
    w.press("Replace");
    w.wait();
    assert!(w.sees("The export failed") && w.sees("not a regular file"));
    w.app.model.status = (Level::Info, String::new());
    w.frame(vec![]);
    assert!(w.sees("not a regular file"));
    w.press("Dismiss");
    assert!(!w.sees("The export failed"));
    // The folder is there before the question now; that is as visible.
    w.press("Export");
    w.app.model.status = (Level::Info, String::new());
    w.frame(vec![]);
    assert!(w.sees("The export failed") && w.sees("not a regular file") && !w.sees("Replace this file?"));
}

#[test]
fn escape_puts_a_field_back() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    w.click(w.at("The sound repeats") - egui::vec2(75.0, 0.0));
    w.type_over("2800", "5");
    assert_eq!(w.app.model.loop_end, "5");
    w.key(Key::Escape, Modifiers::NONE);
    assert_eq!(w.app.model.loop_end, "2800");
    w.type_over("2800", "56");
    w.key(Key::Enter, Modifiers::NONE);
    assert_eq!(w.app.model.loop_end, "56");
}

#[test]
fn a_missing_device_is_said_and_the_window_goes_on() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    w.press("Play source");
    assert!(w.sees("no sound device"));
    // The loop button is off without a loop.
    w.app.model.status = (Level::Info, String::new());
    w.press("Play loop join");
    assert!(w.app.model.status == (Level::Info, String::new()) && !w.app.model.is_busy());
    w.press("Export");
    w.wait();
    assert!(w.sees("Wrote"));
}

#[test]
fn samples_are_selected_with_keys_and_numbers() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    assert!(w.sees("cursor at 0.0000 s") && w.sees("Play from cursor"));
    w.key(Key::A, Modifiers::COMMAND);
    assert_eq!(w.app.model.selection, 0..2810);
    assert!(w.sees("2810 samples selected") && w.sees("Play selection"));
    w.key(Key::End, Modifiers::NONE);
    assert_eq!(w.app.model.selection, 2810..2810);
    w.key(Key::Home, Modifiers::NONE);
    assert_eq!(w.app.model.selection, 0..0);
    // Close up, the view goes to the cursor.
    w.app.model.selection = 1000..1100;
    w.key(Key::E, Modifiers::COMMAND);
    w.key(Key::End, Modifiers::NONE);
    assert_eq!(w.app.shown().unwrap().end, 2810.0);
    w.key(Key::Home, Modifiers::NONE);
    assert_eq!(w.app.shown().unwrap().start, 0.0);
    w.key(Key::F, Modifiers::COMMAND);
    w.key(Key::A, Modifiers::COMMAND);
    w.type_over("2810", "1000");
    w.key(Key::Enter, Modifiers::NONE);
    assert_eq!(w.app.model.selection, 0..1000);
    assert!(w.sees("1000 samples selected, 0.0454 s"));
}

#[test]
fn keys_in_a_field_stay_there() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    // The first "bell" is the name in the file.
    w.press("bell");
    w.key(Key::A, Modifiers::COMMAND);
    w.key(Key::End, Modifiers::NONE);
    w.key(Key::Space, Modifiers::NONE);
    assert_eq!(w.app.model.selection, 0..0);
    assert!(!w.sees("no sound device"), "the space bar played");
    w.key(Key::Escape, Modifiers::NONE);
    w.key(Key::Space, Modifiers::NONE);
    assert!(w.sees("no sound device"));
}

#[test]
fn a_new_sound_is_shown_from_its_start() {
    let dir = tempfile::tempdir().unwrap();
    let path = stereo(dir.path());
    let mut w = Window::open(&path);
    w.key(Key::A, Modifiers::COMMAND);
    w.press("Taller");
    assert!(w.sees("2.0 x"));
    w.drop_file(&path);
    assert!(w.app.model.selection == (0..0) && !w.sees("2.0 x"));
}

#[test]
fn a_click_on_the_way_does_not_throw_the_page() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    w.height = 600.0;
    w.frame(vec![]);
    let at = w.at("In");
    let button = |pressed| Event::PointerButton { pos: at, button: PointerButton::Primary, pressed, modifiers: Modifiers::NONE };
    let moved = |y: f32| Event::PointerMoved(at + egui::vec2(0.0, y));
    // The pointer comes from below and clicks without a stop: in frames of their
    // own, moving on while the button is down, and all at once.
    let ways = [
        vec![vec![moved(200.0)], vec![moved(100.0)], vec![moved(0.0)], vec![button(true)], vec![button(false)]],
        vec![vec![moved(200.0)], vec![moved(100.0)], vec![moved(2.0), button(true)], vec![moved(0.0)], vec![moved(-2.0)], vec![button(false)]],
        vec![vec![moved(300.0)], vec![moved(0.0), button(true)], vec![button(false)]],
        vec![vec![moved(300.0)], vec![moved(0.0), button(true), button(false)]],
    ];
    for (n, way) in ways.into_iter().enumerate() {
        for events in way {
            w.time -= 0.09;
            w.frame(events);
        }
        (0..5).for_each(|_| w.frame(vec![]));
        assert_eq!(w.at("In"), at, "way {n}");
    }
    // The wheel still scrolls it.
    w.frame(vec![Event::MouseWheel { unit: egui::MouseWheelUnit::Point, delta: egui::vec2(0.0, -40.0), modifiers: Modifiers::NONE }]);
    (0..20).for_each(|_| w.frame(vec![]));
    assert!(w.at("In").y < at.y - 30.0);
}

#[test]
fn the_waveform_moves_the_loop_and_keeps_the_page() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    w.app.model.loop_on = true;
    w.frame(vec![]);
    let wave = w.wave;
    let x = |sample: f32| wave.left() + sample / 2810.0 * wave.width();
    let pos = |sample: f32| egui::pos2(x(sample), wave.center().y);
    let button = |sample, pressed| Event::PointerButton { pos: pos(sample), button: PointerButton::Primary, pressed, modifiers: Modifiers::NONE };
    w.frame(vec![Event::PointerMoved(pos(2800.0))]);
    w.frame(vec![button(2800.0, true)]);
    w.frame(vec![Event::PointerMoved(pos(2000.0))]);
    w.frame(vec![Event::PointerMoved(pos(1401.0))]);
    w.frame(vec![button(1401.0, false)]);
    assert_eq!((w.app.model.loop_end.as_str(), w.app.model.selection.clone()), ("1400", 0..0));

    // Alt with the wheel makes the wave taller and does not scroll the page.
    w.height = 600.0;
    w.frame(vec![]);
    let at = w.at("Taller");
    w.modifiers = Modifiers::ALT;
    w.frame(vec![Event::MouseWheel { unit: egui::MouseWheelUnit::Point, delta: egui::vec2(0.0, 60.0), modifiers: Modifiers::ALT }]);
    (0..20).for_each(|_| w.frame(vec![]));
    assert!(w.sees("1.3 x") || w.sees("1.4 x"));
    w.frame(vec![Event::MouseWheel { unit: egui::MouseWheelUnit::Point, delta: egui::vec2(0.0, -60.0), modifiers: Modifiers::ALT }]);
    (0..20).for_each(|_| w.frame(vec![]));
    assert_eq!(w.at("Taller"), at);
}

#[test]
fn the_zoom_keys_change_what_is_visible() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    let whole = 0.0..2810.0;
    let size = |w: &Window| w.app.shown().map(|s| s.end - s.start).unwrap();
    assert_eq!(w.app.shown(), Some(whole.clone()));
    w.app.model.selection = 1000..1000;
    w.key(Key::Num1, Modifiers::COMMAND);
    w.key(Key::Num1, Modifiers::COMMAND);
    assert_eq!(size(&w), 702.5);
    assert!(w.app.shown().unwrap().contains(&1000.0), "at the cursor");
    w.key(Key::Num3, Modifiers::COMMAND);
    assert_eq!(size(&w), 1405.0);
    // A cursor is no range to zoom to.
    let before = w.app.shown();
    w.key(Key::E, Modifiers::COMMAND);
    assert_eq!(w.app.shown(), before);
    w.app.model.selection = 100..200;
    w.key(Key::E, Modifiers::COMMAND);
    let shown = w.app.shown().unwrap();
    assert!((shown.start - 95.0).abs() < 1e-6 && (shown.end - 205.0).abs() < 1e-6, "{shown:?}");
    w.key(Key::F, Modifiers::COMMAND);
    assert_eq!(w.app.shown(), Some(whole.clone()));
    // They do nothing while the user types in a field.
    w.press("bell");
    for key in [Key::Num1, Key::Num3, Key::E, Key::F] {
        w.key(key, Modifiers::COMMAND);
        assert_eq!(w.app.shown(), Some(whole.clone()), "{key:?}");
    }
    w.key(Key::Escape, Modifiers::NONE);
    w.key(Key::E, Modifiers::COMMAND);
    w.press("bell");
    let before = w.app.shown();
    w.key(Key::F, Modifiers::COMMAND);
    w.key(Key::Num3, Modifiers::COMMAND);
    assert!(before != Some(whole) && w.app.shown() == before);
}

/// Plays the first 514 frames at once, before the window is drawn again.
struct Eager;
impl Output for Eager {
    fn start(&self, source: Source, rate: u32) -> Result<Playing, String> {
        let progress = Arc::new(Progress::default());
        Renderer::new(source, rate, rate, progress.clone())?.render(&mut [0.0; 2 * 514], 2);
        Ok(Playing::silent(progress))
    }
}

#[test]
fn the_view_follows_a_new_preview_from_its_start() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open_with(&stereo(dir.path()), Eager);
    w.app.model.selection = 1000..1016;
    w.key(Key::E, Modifiers::COMMAND);
    w.app.model.selection = 1000..1000;
    w.key(Key::Space, Modifiers::NONE);
    assert_eq!(w.app.shown().unwrap().start, 1516.0);
    // A new one in its place, from a part that is not visible.
    w.app.model.selection = 100..2000;
    w.frame(vec![]);
    w.press("Play selection");
    assert_eq!(w.app.shown().unwrap().start, 1516.0);
}

#[test]
fn the_end_key_knows_a_file_that_was_dropped_now() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    let short = dir.path().join("short.wav");
    fs::write(&short, write_wav(&[500; 300], 1, 22_050).unwrap()).unwrap();
    let end = Event::Key { key: Key::End, physical_key: None, pressed: true, repeat: false, modifiers: Modifiers::NONE };
    w.frame_with(vec![end], vec![egui::DroppedFile { path: Some(short), ..Default::default() }]);
    assert_eq!(w.app.model.selection, 300..300);
}

#[test]
fn the_edit_keys_and_buttons_work() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    let len = |w: &Window| w.app.model.sound.as_ref().unwrap().len();
    let shift = Modifiers::COMMAND | Modifiers::SHIFT;
    w.app.model.selection = 100..300;
    w.frame(vec![Event::Copy]);
    assert!(w.copied.contains("200 samples"), "Ctrl+V needs a text in the clipboard");
    w.frame(vec![Event::Cut]);
    w.frame(vec![]);
    assert_eq!((len(&w), w.app.model.selection.clone()), (2610, 100..100));
    assert!(w.sees("bell.wav (edited)") && w.sees("2610 samples"));
    w.frame(vec![Event::Paste("anything".into())]);
    assert_eq!(len(&w), 2810);
    w.key(Key::Delete, Modifiers::NONE);
    assert_eq!(len(&w), 2610);
    w.key(Key::Z, Modifiers::COMMAND);
    w.key(Key::Z, Modifiers::COMMAND);
    assert_eq!(len(&w), 2610, "before the paste");
    w.key(Key::Z, shift);
    // One more undo would give the same length.
    assert_eq!((len(&w), w.app.model.undo_name()), (2810, Some("Paste")));
    w.key(Key::Y, Modifiers::COMMAND);
    assert_eq!(len(&w), 2610);
    w.app.model.selection = 0..500;
    w.key(Key::T, Modifiers::COMMAND);
    assert_eq!(len(&w), 500);
    for (button, expected) in [("Undo", 2610), ("Redo", 500), ("Insert silence", 1000), ("Copy", 1000), ("Paste", 1000), ("Cut", 0), ("Undo", 1000)] {
        if expected == 0 {
            // All of it cannot be cut.
            w.press(button);
            assert!(w.sees("no samples would be left"));
            continue;
        }
        w.press(button);
        assert_eq!(len(&w), expected, "{button}");
    }
    while w.app.model.undo_name().is_some() {
        w.press("Undo");
    }
    assert!(!w.sees("(edited)") && len(&w) == 2810);
}

#[test]
fn the_edit_keys_belong_to_a_field_with_the_focus() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    w.app.model.selection = 100..300;
    w.frame(vec![Event::Copy]);
    w.press("bell");
    w.key(Key::A, Modifiers::COMMAND);
    w.frame(vec![Event::Copy]);
    assert_eq!(w.copied, "bell");
    w.frame(vec![Event::Cut]);
    w.frame(vec![Event::Paste("horn".into())]);
    w.key(Key::Backspace, Modifiers::NONE);
    w.key(Key::Delete, Modifiers::NONE);
    w.key(Key::Z, Modifiers::COMMAND);
    w.key(Key::T, Modifiers::COMMAND);
    assert!(!w.app.model.is_edited() && w.app.model.undo_name().is_none());
}

#[test]
fn an_edit_keeps_the_view() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    w.app.model.selection = 1000..1100;
    w.key(Key::E, Modifiers::COMMAND);
    let shown = w.app.shown();
    w.app.model.selection = 1020..1030;
    w.key(Key::Delete, Modifiers::NONE);
    assert_eq!(w.app.shown(), shown);
    // An undo goes to its place.
    w.key(Key::Home, Modifiers::NONE);
    w.key(Key::Z, Modifiers::COMMAND);
    assert!(w.app.shown().unwrap().contains(&1020.0));
    // One that shows everything still does.
    w.key(Key::F, Modifiers::COMMAND);
    w.key(Key::Delete, Modifiers::NONE);
    assert_eq!(w.app.shown(), Some(0.0..2800.0));
    w.key(Key::Z, Modifiers::COMMAND);
    assert_eq!(w.app.shown(), Some(0.0..2810.0));
}

#[test]
fn an_edit_ends_a_drag() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    let wave = w.wave;
    let pos = |sample: f32| egui::pos2(wave.left() + sample / 2810.0 * wave.width(), wave.center().y);
    let button = |pressed| Event::PointerButton { pos: pos(1000.0), button: PointerButton::Primary, pressed, modifiers: Modifiers::NONE };
    w.frame(vec![Event::PointerMoved(pos(2700.0))]);
    w.frame(vec![Event::PointerButton { pos: pos(2700.0), button: PointerButton::Primary, pressed: true, modifiers: Modifiers::NONE }]);
    w.frame(vec![Event::PointerMoved(pos(1000.0))]);
    let selected = w.app.model.selection.clone();
    assert!(selected.len() > 1600, "{selected:?}");
    // The button is still down.
    w.key(Key::Delete, Modifiers::NONE);
    w.frame(vec![Event::PointerMoved(pos(900.0))]);
    assert_eq!(w.app.model.sound.as_ref().unwrap().len(), 2810 - selected.len());
    assert_eq!(w.app.model.selection, selected.start..selected.start, "not from a place that is gone");
    w.frame(vec![button(false)]);
    assert_eq!(w.app.model.selection, selected.start..selected.start);
}

#[test]
fn an_edited_vag_warns_about_its_quality() {
    let dir = tempfile::tempdir().unwrap();
    let path = dir.path().join("bell.vag");
    let samples: Vec<i16> = (0..2800).map(|i| (i * 37 % 9000) as i16).collect();
    fs::write(&path, encode_vag_channel(&samples, 22_050, "bell", None).unwrap()).unwrap();
    let mut w = Window::open(&path);
    // The badge, and the warning.
    let seen = |w: &Window| {
        // Above the edit buttons: the export has buttons with the same texts.
        let badge = |text: &str| w.texts.iter().any(|(t, at)| t == text && at.top() < w.at("Cut").y);
        (badge("VAG"), badge("WAV"), w.sees("Whole blocks keep later samples aligned"))
    };
    assert_eq!(seen(&w), (true, false, false));
    w.app.model.selection = 0..28;
    w.key(Key::Delete, Modifiers::NONE);
    assert_eq!(seen(&w), (true, false, true));
    w.key(Key::Z, Modifiers::COMMAND);
    assert_eq!(seen(&w), (true, false, false), "the file as it was");
    w.key(Key::Y, Modifiers::COMMAND);
    assert_eq!(seen(&w), (true, false, true));
    // A WAV is encoded only once, edited or not.
    w.drop_file(&stereo(dir.path()));
    w.frame(vec![]);
    w.press("Discard and open");
    w.app.model.selection = 0..28;
    w.key(Key::Delete, Modifiers::NONE);
    assert!(w.app.model.is_edited());
    assert_eq!(seen(&w), (false, true, false));
}

#[test]
fn closing_with_edits_asks_first() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    assert!(w.close(), "nothing was edited");
    w.app.model.selection = 100..300;
    w.key(Key::Delete, Modifiers::NONE);
    assert!(w.app.model.is_edited());
    assert!(!w.close(), "the window closes and the edits are lost");
}

#[test]
fn a_close_request_does_not_pass_the_replace_question() {
    let dir = tempfile::tempdir().unwrap();
    fs::write(dir.path().join("bell_L.vag"), b"old").unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    w.app.model.selection = 100..300;
    w.key(Key::Delete, Modifiers::NONE);
    w.press("Export");
    assert!(w.sees("Replace this file?"));
    assert!(!w.close(), "the window closes behind the question");
    assert!(w.sees("Close the window?") && !w.sees("Replace this file?"), "one question at a time");
    w.press("Cancel");
    assert!(w.sees("Replace this file?") && !w.sees("Close the window?"));
    assert!(!w.commands.contains(&ViewportCommand::Close));
}

#[test]
fn the_window_closes_after_discard_or_an_export() {
    let dir = tempfile::tempdir().unwrap();
    let path = stereo(dir.path());
    let mut w = Window::open(&path);
    // The switch is left of its label.
    w.click(w.at("The sound repeats") - egui::vec2(75.0, 0.0));
    assert!(!w.close() && w.sees("lost when you go on: the loop."));
    w.key(Key::Escape, Modifiers::NONE);
    assert!(!w.sees("Close the window?") && w.app.model.loop_on);
    w.press("Export");
    w.wait();
    assert!(w.close(), "exported");
    w.app.model.selection = 0..28;
    w.key(Key::Delete, Modifiers::NONE);
    assert!(!w.close() && w.sees("lost when you go on: the edits."));
    w.press("Discard and close");
    assert!(w.commands.contains(&ViewportCommand::Close));
    assert!(w.close(), "it does not ask twice");
}

#[test]
fn another_file_is_opened_only_after_the_question() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    let (other, wrong) = (dir.path().join("other.wav"), dir.path().join("wrong.wav"));
    fs::write(&other, write_wav(&[500; 300], 1, 22_050).unwrap()).unwrap();
    fs::write(&wrong, b"no sound").unwrap();
    let len = |w: &Window| w.app.model.sound.as_ref().unwrap().len();
    w.app.model.selection = 100..300;
    w.key(Key::Delete, Modifiers::NONE);
    w.drop_file(&other);
    w.frame(vec![]);
    assert!(w.sees("Open another sound?") && len(&w) == 2610);
    // The keys do not reach the sound behind the question.
    w.key(Key::Z, Modifiers::COMMAND);
    assert_eq!(len(&w), 2610);
    w.press("Cancel");
    assert!(!w.sees("Open another sound?") && len(&w) == 2610);
    // A file that cannot be read costs nothing.
    w.drop_file(&wrong);
    w.frame(vec![]);
    w.press("Discard and open");
    assert!(w.app.model.status.0 == Level::Bad && len(&w) == 2610 && w.app.model.undo_name().is_some());
    w.drop_file(&other);
    w.frame(vec![]);
    w.press("Discard and open");
    assert_eq!(len(&w), 300);
    // Nothing is lost now.
    w.drop_file(&dir.path().join("bell.wav"));
    assert_eq!(len(&w), 2810);
}

#[test]
fn the_question_goes_away_when_the_export_ends() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    w.app.model.selection = 100..300;
    w.key(Key::Delete, Modifiers::NONE);
    // The model takes the result only in a frame, so the export is still open here.
    w.app.model.export();
    assert!(w.app.model.is_exporting());
    let before = w.app.model.unsaved();
    assert_eq!(before, Some("the edits"));
    w.wait();
    assert!(w.app.model.unsaved().is_none() && w.close());
    w.app.model.selection = 0..28;
    w.key(Key::Delete, Modifiers::NONE);
    assert!(!w.close() && w.sees("Close the window?"));
    w.app.model.export();
    w.app.model.answer(true);
    w.wait();
    assert!(!w.sees("Close the window?") && !w.commands.contains(&ViewportCommand::Close), "the window stays");
}

#[test]
fn closing_names_the_sound_behind_the_loop_end() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    // The switch is left of its label.
    w.click(w.at("The sound repeats") - egui::vec2(75.0, 0.0));
    w.app.model.selection = 0..28;
    w.frame(vec![Event::Copy]);
    w.key(Key::End, Modifiers::NONE);
    w.frame(vec![Event::Paste("anything".into())]);
    w.press("Export");
    w.wait();
    assert!(w.sees("The 38 samples behind the end are not written.") && w.sees("Wrote"));
    assert!(!w.close() && w.sees("the sound behind the loop end, which was not exported"));
}

#[test]
fn a_clean_window_does_not_close_behind_the_replace_question() {
    let dir = tempfile::tempdir().unwrap();
    fs::write(dir.path().join("bell_L.vag"), b"old").unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    w.press("Export");
    assert!(!w.close(), "the window closes behind the question");
    assert!(w.sees("Replace this file?") && !w.sees("Close the window?"));
    w.press("Cancel");
    assert!(w.close(), "nothing is lost");
}

#[test]
fn a_key_with_a_drop_does_not_change_the_sound_behind_the_question() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    let other = dir.path().join("other.wav");
    fs::write(&other, write_wav(&[500; 300], 1, 22_050).unwrap()).unwrap();
    w.app.model.selection = 100..300;
    w.key(Key::Delete, Modifiers::NONE);
    let undo = Event::Key { key: Key::Z, physical_key: None, pressed: true, repeat: false, modifiers: Modifiers::COMMAND };
    w.frame_with(vec![undo], vec![egui::DroppedFile { path: Some(other), ..Default::default() }]);
    w.frame(vec![]);
    assert!(w.app.model.is_edited() && w.sees("Open another sound?"));
    w.press("Discard and open");
    assert_eq!(w.app.model.sound.as_ref().unwrap().len(), 300);
}

/// An opened VAG file of 500 blocks.  This sound is the same again soon after a
/// whole-block cut; not every sound is.
fn vag_window(dir: &Path) -> Window {
    let sound: Vec<i16> = (0..14_000).map(|i| f64::from(i)).map(|i| (9000.0 * (i * 0.05).sin() + 4000.0 * (i * i * 0.00001).sin()) as i16).collect();
    let path = dir.join("bell.vag");
    fs::write(&path, encode_vag_channel(&sound, 22_050, "bell", None).unwrap()).unwrap();
    let mut w = Window::open(&path);
    w.app.model.set_stem("new".into());
    w
}

#[test]
fn saving_an_opened_vag_keeps_blocks_after_the_end_flag_without_a_warning() {
    for range in [None, Some((280, 1400))] {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("original.vag");
        let mut original = encode_vag_channel(&[900; 1400], 22_050, "bell", range).unwrap();
        // Count an extra block in the header, beyond the player's end flag.
        original.extend_from_slice(&[0x11; vagconv::VAG_BLOCK_SIZE]);
        let size = (original.len() - vagconv::VAG_HEADER_SIZE) as u32;
        original[12..16].copy_from_slice(&size.to_be_bytes());
        fs::write(&path, &original).unwrap();
        let mut w = Window::open(&path);
        w.app.model.set_format(Format::Vag);
        w.app.model.set_stem("saved".into());
        w.frame(vec![]);
        assert!(!w.sees("samples behind the end are not written"));
        assert!(!w.sees("A new loop can change the sound"));
        w.press("Export");
        w.wait();
        assert_eq!(fs::read(dir.path().join("saved.vag")).unwrap(), original);

        w.app.model.loop_on = true;
        w.app.model.loop_end = "1120".into();
        w.frame(vec![]);
        assert!(w.sees("280 samples behind the end are not written"));
    }
}

#[test]
fn the_new_loop_notice_is_for_vag_export_only() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = vag_window(dir.path());
    let notice = "A new loop can change the sound";
    w.app.model.set_format(Format::Vag);
    w.frame(vec![]);
    assert!(!w.sees(notice));
    w.app.model.loop_on = true;
    w.frame(vec![]);
    assert!(w.sees(notice));
    w.app.model.set_format(Format::Wav);
    w.frame(vec![]);
    assert!(!w.sees(notice));
}

#[test]
fn a_cut_by_mouse_keeps_the_blocks_of_a_vag() {
    let dir = tempfile::tempdir().unwrap();
    for whole in [true, false] {
        let mut w = vag_window(dir.path());
        if !whole {
            w.press("Whole blocks");
        }
        w.drag(5005, 5290);
        let cut = w.app.model.selection.clone();
        assert!(cut.start.abs_diff(5005) < 30 && cut.end.abs_diff(5290) < 30, "{cut:?}");
        assert_eq!((cut.start % 28 == 0, cut.len() % 28 == 0), (whole, whole), "{cut:?}");
        w.key(Key::Delete, Modifiers::NONE);
        assert_eq!((w.app.model.is_shifted(), w.sees("compressed a second time"), w.sees("Whole blocks keep later samples aligned")), (!whole, !whole, whole));
        w.press("Export");
        w.app.model.answer(true);
        w.wait();
        let old = w.app.model.sound.as_ref().unwrap().channels[0].clone();
        let new = decode_vag(&fs::read(dir.path().join("new.vag")).unwrap()).unwrap().0;
        assert!(new[..cut.start / 28 * 28] == old[..cut.start / 28 * 28], "before the cut");
        assert_eq!(new[cut.start + 3000..old.len()] == old[cut.start + 3000..], whole, "behind it");
        w.key(Key::Z, Modifiers::COMMAND);
        assert!(!w.sees("compressed a second time") && !w.sees("Whole blocks keep later samples aligned"));
        w.key(Key::Y, Modifiers::COMMAND);
        assert_eq!(w.sees("compressed a second time"), !whole);
    }
}

#[test]
fn numbers_and_silence_are_whole_blocks_of_a_vag() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = vag_window(dir.path());
    w.type_over("0", "285");
    w.key(Key::Enter, Modifiers::NONE);
    assert_eq!(w.app.model.selection, 280..280);
    w.press("280");
    w.key(Key::ArrowUp, Modifiers::NONE);
    w.key(Key::Enter, Modifiers::NONE);
    assert_eq!(w.app.model.selection.start, 308, "an arrow key goes to the next block");
    w.app.model.selection = 28..99;
    w.frame(vec![]);
    w.type_over("99", "285");
    w.key(Key::Enter, Modifiers::NONE);
    assert_eq!(w.app.model.selection, 28..280);
    w.type_over("1008 samples", "285");
    w.key(Key::Enter, Modifiers::NONE);
    assert!(w.sees("280 samples"));
    w.press("Whole blocks");
    assert!(w.sees("285 samples"), "the number that was typed");
    w.key(Key::Home, Modifiers::NONE);
    w.type_over("0", "285");
    w.key(Key::Enter, Modifiers::NONE);
    assert_eq!(w.app.model.selection.start, 285);
    w.press("Whole blocks");
    assert_eq!(w.app.model.selection.start, 280);
    // An undo brings back the uneven selection; a new number makes both ends even.
    for (old, new, expected) in [("570", "840", 280..840), ("285", "100", 112..560)] {
        w.press("Whole blocks");
        w.app.model.selection = 285..570;
        w.key(Key::Delete, Modifiers::NONE);
        w.press("Whole blocks");
        w.key(Key::Z, Modifiers::COMMAND);
        assert_eq!(w.app.model.selection, 285..570);
        w.type_over(old, new);
        w.key(Key::Enter, Modifiers::NONE);
        assert_eq!(w.app.model.selection, expected);
    }
    // All of the sound, and a loop end with its own rule.
    w.key(Key::End, Modifiers::NONE);
    assert_eq!(w.app.model.selection, 14_000..14_000);
    w.key(Key::A, Modifiers::COMMAND);
    assert_eq!(w.app.model.selection, 0..14_000);
    w.drag(0, 2800);
    w.key(Key::Delete, Modifiers::NONE);
    (w.app.model.loop_on, w.app.model.loop_start, w.app.model.loop_end) = (true, "2800".into(), "5600".into());
    w.frame(vec![]);
    let selection = w.app.model.selection.clone();
    w.drag(5600, 8000);
    assert!(w.app.model.loop_range().unwrap().is_some_and(|(start, end)| start == 2800 && end.abs_diff(8000) <= 28));
    assert_eq!(w.app.model.selection, selection);
    // A WAV has no such switch.
    w.app.model.open(&stereo(dir.path()));
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(!w.sees("Whole blocks") && w.sees("285 samples"));
    w.type_over("0", "285");
    w.key(Key::Enter, Modifiers::NONE);
    assert_eq!(w.app.model.selection.start, 285);
}

#[test]
fn the_grey_export_button_says_why() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = vag_window(dir.path());
    let hover = |w: &mut Window| {
        let pos = w.texts.iter().filter(|(t, _)| t == "Export").map(|t| t.1.center()).min_by(|a, b| a.y.total_cmp(&b.y)).unwrap();
        w.frame(vec![Event::PointerMoved(pos)]);
        (0..12).for_each(|_| w.frame(vec![]));
        w.sees("Not possible now")
    };
    assert!(!hover(&mut w));
    // The proposed name, which the edit changes.
    w.app.model.set_stem("bell".into());
    w.app.model.selection = 0..28;
    w.key(Key::Delete, Modifiers::NONE);
    assert!(!hover(&mut w) && w.app.model.stem() == "bell_edited");
    // The user types the name of the opened file.
    w.app.model.set_stem("bell".into());
    assert!(hover(&mut w) && w.sees("bell.vag is the opened file itself"));
    w.app.model.set_stem("bell_edited".into());
    w.frame(vec![Event::PointerMoved(egui::pos2(5.0, 5.0))]);
    assert!(!hover(&mut w));
    w.press("Export");
    w.wait();
    assert!(dir.path().join("bell_edited.vag").exists());
}

#[test]
fn a_name_typed_in_the_field_is_the_users() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = vag_window(dir.path());
    w.app.model.set_stem("bell".into());
    w.type_over("bell", "horn");
    w.key(Key::Enter, Modifiers::NONE);
    w.app.model.selection = 0..28;
    // By key: two frames, because the fields move to the right with the name row.
    w.key(Key::Delete, Modifiers::NONE);
    assert_eq!(w.app.model.stem(), "horn");
    w.type_over("horn", "bell_edited");
    w.key(Key::Enter, Modifiers::NONE);
    w.app.model.undo();
    w.frame(vec![]);
    assert_eq!(w.app.model.stem(), "bell");
}

#[test]
fn escape_gives_the_name_back_to_its_owner() {
    let (dir, other) = (tempfile::tempdir().unwrap(), tempfile::tempdir().unwrap());
    let mut w = vag_window(dir.path());
    w.app.model.set_stem("bell".into());
    w.app.model.selection = 0..28;
    // By key: two frames, because the fields move to the right with the name row.
    w.key(Key::Delete, Modifiers::NONE);
    // An automatic name follows the undo.
    w.type_over("bell_edited", "horn");
    assert_eq!(w.app.model.stem(), "horn");
    w.key(Key::Escape, Modifiers::NONE);
    assert_eq!(w.app.model.stem(), "bell_edited");
    w.app.model.undo();
    assert_eq!(w.app.model.stem(), "bell");
    // The same name typed in another folder is the user's, also back in this one.
    w.app.model.redo();
    w.app.model.set_folder(other.path().into());
    w.app.model.set_stem("bell_edited".into());
    w.app.model.set_folder(dir.path().into());
    w.frame(vec![]);
    w.frame(vec![]);
    w.type_over("bell_edited", "horn");
    w.key(Key::Escape, Modifiers::NONE);
    w.app.model.undo();
    assert_eq!(w.app.model.stem(), "bell_edited");
}

#[test]
fn a_blocked_export_by_key_asks_nothing() {
    let dir = tempfile::tempdir().unwrap();
    let (path, old) = (dir.path().join("a.wav"), dir.path().join("a.vag"));
    fs::write(&path, write_wav(&[100; 2800], 1, 22_050).unwrap()).unwrap();
    fs::write(&old, b"old").unwrap();
    let mut w = Window::open(&path);
    let mut blocked = |act: &dyn Fn(&mut Model), why: &str| {
        act(&mut w.app.model);
        w.key(Key::S, Modifiers::COMMAND);
        w.frame(vec![]);
        assert!(!w.sees("Replace this file?") && w.app.model.confirm.is_none() && !w.app.model.is_busy());
        assert!(w.app.model.status.1.starts_with("Not possible now: ") && w.app.model.status.1.contains(why), "{}", w.app.model.status.1);
        assert!(w.sees("Not possible now: "));
        assert_eq!(fs::read(&old).unwrap(), b"old");
    };
    blocked(&|m| (m.loop_on, m.loop_start) = (true, "5".into()), "loop: 5 is not a multiple");
    blocked(&|m| (m.loop_on, m.name) = (false, "seventeen letters".into()), "the header holds 16");
    w.app.model.name = "a".into();
    w.key(Key::S, Modifiers::COMMAND);
    w.frame(vec![]);
    assert!(w.sees("Replace this file?"));
}

/// A window with a clean `a.wav`, and `b.wav` to drop on it.
fn two_files(dir: &Path) -> (Window, std::path::PathBuf) {
    for name in ["a.wav", "b.wav"] {
        fs::write(dir.join(name), write_wav(&[100; 2800], 1, 22_050).unwrap()).unwrap();
    }
    (Window::open(&dir.join("a.wav")), dir.join("b.wav"))
}

#[test]
fn a_file_name_does_not_reach_the_next_file() {
    let dir = tempfile::tempdir().unwrap();
    let (mut w, next) = two_files(dir.path());
    w.app.model.set_stem("mine".into());
    w.frame(vec![]);
    w.type_over("mine", "temp");
    w.drop_file(&next);
    assert_eq!((w.app.model.opened, w.app.model.stem()), (2, "b"));
    w.key(Key::Escape, Modifiers::NONE);
    assert_eq!(w.app.model.stem(), "b");
    // The field is closed too.
    w.frame(vec![Event::Text("x".into())]);
    w.frame(vec![]);
    assert_eq!(w.app.model.stem(), "b");
}

#[test]
fn a_header_name_does_not_reach_the_next_file() {
    let dir = tempfile::tempdir().unwrap();
    let (mut w, next) = two_files(dir.path());
    w.app.model.name = "mine".into();
    w.frame(vec![]);
    w.type_over("mine", "temp");
    w.drop_file(&next);
    w.key(Key::Escape, Modifiers::NONE);
    assert_eq!((w.app.model.opened, w.app.model.name.as_str()), (2, "b"));
}

#[test]
fn a_selection_number_does_not_reach_the_next_file() {
    let dir = tempfile::tempdir().unwrap();
    for (old, new) in [("285", "100"), ("570", "840")] {
        let (mut w, next) = two_files(dir.path());
        w.app.model.selection = 285..570;
        w.frame(vec![]);
        w.type_over(old, new);
        w.drop_file(&next);
        w.key(Key::Enter, Modifiers::NONE);
        assert_eq!((w.app.model.opened, w.app.model.selection.clone()), (2, 0..0), "{old}");
    }
}

#[test]
fn a_silence_length_does_not_reach_the_next_file() {
    let dir = tempfile::tempdir().unwrap();
    let (mut w, next) = two_files(dir.path());
    w.type_over("1000 samples", "20");
    w.drop_file(&next);
    w.key(Key::Enter, Modifiers::NONE);
    assert_eq!((w.app.model.opened, w.app.model.silence), (2, 1000));
}

#[test]
fn typing_the_proposal_makes_the_name_automatic() {
    let (dir, other) = (tempfile::tempdir().unwrap(), tempfile::tempdir().unwrap());
    let mut w = vag_window(dir.path());
    w.app.model.selection = 0..28;
    w.key(Key::Delete, Modifiers::NONE);
    w.app.model.set_folder(other.path().into());
    w.app.model.set_stem("bell_edited".into());
    w.app.model.set_folder(dir.path().into());
    w.frame(vec![]);
    w.frame(vec![]);
    // The same text, but the user has typed it now.
    w.type_over("bell_edited", "bell_edited");
    w.key(Key::Enter, Modifiers::NONE);
    w.app.model.undo();
    assert_eq!(w.app.model.stem(), "bell");
}

#[test]
fn the_format_is_chosen_in_the_export_card() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    assert!(w.sees("bell_L.vag") && w.sees("Name in the file"));
    w.app.model.loop_on = true;
    w.frame(vec![]);
    assert!(!w.sees("The loop is not written into a WAV") && w.sees("samples behind the end are not written"));
    // The badge of the sound has the same text, further up.
    let format = |w: &mut Window, name: &str| {
        let pos = w.texts.iter().filter(|(t, _)| t == name).map(|t| t.1.center()).max_by(|a, b| a.y.total_cmp(&b.y)).unwrap();
        w.click(pos);
    };
    format(&mut w, "WAV");
    w.frame(vec![]);
    assert!(w.sees("bell_edited.wav") && !w.sees("bell_L.vag") && !w.sees("Name in the file"));
    assert!(w.sees("The loop is not written into a WAV") && !w.sees("samples behind the end are not written"));
    w.press("Export");
    assert!(dir.path().join("bell_edited.wav").exists());
    format(&mut w, "VAG");
    w.frame(vec![]);
    assert!(w.sees("bell_L.vag") && w.sees("bell_R.vag"));
}

#[test]
fn a_wav_has_no_warning_about_quality() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = vag_window(dir.path());
    let seen = |w: &mut Window, format| {
        w.app.model.set_format(format);
        w.frame(vec![]);
        w.frame(vec![]);
        (w.sees("Whole blocks keep later samples aligned"), w.sees("compressed a second time"))
    };
    w.app.model.selection = 0..28;
    w.key(Key::Delete, Modifiers::NONE);
    assert_eq!(seen(&mut w, Format::Wav), (false, false));
    assert_eq!(seen(&mut w, Format::Vag), (true, false));
    w.app.model.set_whole_blocks(false);
    w.app.model.selection = 0..5;
    assert!(w.app.model.copy());
    w.app.model.selection = 100..100;
    w.app.model.paste();
    // The status says the same for both, also when the format is chosen afterwards.
    for (format, warned) in [(Format::Vag, true), (Format::Wav, false), (Format::Vag, true)] {
        assert_eq!(seen(&mut w, format), (false, warned));
        assert_eq!(w.app.model.status.1, "Pasted 5 samples");
    }
}

#[test]
fn the_effects_say_what_they_change_and_how_loud_it_gets() {
    let dir = tempfile::tempdir().unwrap();
    let path = dir.path().join("a.wav");
    fs::write(&path, write_wav(&[16_384, -8192, 0, 5].repeat(1000), 1, 22_050).unwrap()).unwrap();
    let mut w = Window::open(&path);
    assert!(w.sees("On the whole sound") && w.sees("Loudest now -6.0 dB, with this volume -6.0 dB"));
    w.type_over("0.0 dB", "12");
    w.key(Key::Enter, Modifiers::NONE);
    assert!(w.sees("with this volume +6.0 dB: too loud"));
    // Grey: nothing happens.
    w.press("Change volume");
    assert_eq!(w.app.model.undo_name(), None);
    w.press("Loudest without clipping");
    assert_eq!((w.app.model.volume, w.app.model.undo_name()), (6.0, None), "only the value");
    w.press("Change volume");
    assert_eq!((w.app.model.undo_name(), w.sees("too loud")), (Some("Volume"), true), "the same again would be too much");
    w.press("Allow clipping");
    w.press("Change volume");
    assert!(w.app.model.status.1.contains("cut off"), "{}", w.app.model.status.1);
    w.app.model.selection = 0..1008;
    w.frame(vec![]);
    assert!(w.sees("On 1008 selected samples"));
    w.press("Mute");
    w.frame(vec![]);
    assert!(w.texts.iter().any(|(text, _)| text == "Silence"), "not only a hint");
    let volume = w.app.model.volume;
    w.press("Loudest without clipping");
    assert_eq!(w.app.model.volume, volume, "off for silence");
    assert!(w.app.model.sound.as_ref().unwrap().channels[0][..1008].iter().all(|&s| s == 0));
}

#[test]
fn an_effect_on_a_vag_warns_until_it_is_undone() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = vag_window(dir.path());
    let text = "An effect has changed samples of this VAG";
    w.press("Fade in");
    w.frame(vec![]);
    assert!(w.sees(text));
    w.app.model.set_format(Format::Wav);
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(!w.sees(text), "a WAV is not encoded");
    w.app.model.set_format(Format::Vag);
    w.key(Key::Z, Modifiers::COMMAND);
    w.frame(vec![]);
    assert!(!w.sees(text) && w.app.model.is_vag());
}

#[test]
fn silence_in_a_vag_is_not_compressed_twice() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = vag_window(dir.path());
    w.app.model.selection = 280..560;
    w.frame(vec![]);
    w.press("Mute");
    w.frame(vec![]);
    assert!(w.sees("Whole blocks keep later samples aligned") && !w.sees("compressed a second time"));
    // Only what is beside the silence.
    w.app.model.selection = 252..588;
    w.frame(vec![]);
    w.press("Invert");
    w.frame(vec![]);
    assert!(w.sees("compressed a second time"));
    w.press("Mute");
    w.frame(vec![]);
    assert!(!w.sees("compressed a second time"));
}

#[test]
fn moved_blocks_are_named_before_an_effect() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = vag_window(dir.path());
    w.app.model.set_whole_blocks(false);
    w.app.model.selection = 100..105;
    w.key(Key::Delete, Modifiers::NONE);
    w.app.model.selection = 1000..2000;
    w.frame(vec![]);
    w.press("Invert");
    w.frame(vec![]);
    assert!(w.app.model.is_treated());
    assert!(w.sees("An edit has moved the sound off the blocks") && !w.sees("An effect has changed samples"));
}

#[test]
fn a_muted_fade_is_not_compressed_twice() {
    for fade in ["Fade in", "Fade out"] {
        let dir = tempfile::tempdir().unwrap();
        let mut w = vag_window(dir.path());
        let text = "compressed a second time";
        w.press(fade);
        w.frame(vec![]);
        assert!(w.sees(text));
        w.press("Mute");
        w.frame(vec![]);
        assert!(!w.sees(text) && w.app.model.undo_name() == Some("Mute"), "{fade}");
        w.key(Key::Z, Modifiers::COMMAND);
        w.frame(vec![]);
        assert!(w.sees(text), "{fade}: undone");
        w.key(Key::Y, Modifiers::COMMAND);
        w.frame(vec![]);
        assert!(!w.sees(text), "{fade}: done again");
    }
}

#[test]
fn the_crossfade_says_why_it_is_off() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::open(&stereo(dir.path()));
    let model = &mut w.app.model;
    (model.loop_on, model.loop_start, model.loop_end) = (true, "0".into(), "2800".into());
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(w.sees("needs samples before the loop start"));
    let status = w.app.model.status.clone();
    w.press("Crossfade the join");
    assert_eq!((&w.app.model.status, w.app.model.undo_name()), (&status, None), "grey, not refused after the click");
    w.app.model.loop_start = "28".into();
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(w.sees("at most 28 samples"));
    w.app.model.set_crossfade(28);
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(!w.sees("at most 28 samples"));
    w.press("Crossfade the join");
    assert_eq!(w.app.model.undo_name(), Some("Crossfade"));
    // Two waveforms become one, and the button goes.  A loop is drawn as wide.
    w.app.model.loop_on = false;
    w.frame(vec![]);
    w.frame(vec![]);
    assert_eq!(w.lanes, 2);
    w.app.model.selection = 0..28;
    w.frame(vec![]);
    assert!(w.sees("On 28 selected samples") && w.sees("Always the whole sound"));
    w.press("Stereo to mono");
    w.frame(vec![]);
    assert_eq!((w.lanes, w.app.model.undo_name(), w.sees("Stereo to mono (")), (1, Some("Stereo to mono"), false));
    assert_eq!(w.app.model.sound.as_ref().unwrap().channels.iter().map(Vec::len).collect::<Vec<_>>(), [2810]);
    assert!(!w.sees("Always the whole sound"));
    assert!(!w.texts.iter().any(|(text, rect)| text == "Stereo to mono" && rect.top() < w.height - 60.0), "only in the status");
}

#[test]
fn a_mono_sound_has_no_button_for_mono() {
    let dir = tempfile::tempdir().unwrap();
    let w = vag_window(dir.path());
    assert!(w.sees("Remove DC offset") && !w.sees("Stereo to mono") && !w.sees("Always the whole sound"));
}

#[test]
fn the_sample_rate_has_its_own_row() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = vag_window(dir.path());
    let status = w.app.model.status.clone();
    w.press("Change sample rate");
    assert_eq!(w.app.model.status, status, "grey at the same rate");
    w.app.model.new_rate = 11_025;
    w.app.model.selection = 0..28;
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(w.sees("Tones above 5512 Hz get lost") && w.sees("The whole sound, whatever is selected"));
    w.press("Change sample rate");
    w.wait();
    w.frame(vec![]);
    let sound = w.app.model.sound.as_ref().unwrap();
    assert_eq!((sound.rate, sound.len(), w.sees("get lost")), (11_025, 7000, false));
}

#[test]
fn another_rate_warns_about_the_loop_before_the_click() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = vag_window(dir.path());
    let model = &mut w.app.model;
    (model.loop_on, model.loop_start, model.loop_end) = (true, "280".into(), "14000".into());
    for (rate, text) in [(22_050, ""), (11_025, "The loop 280 to 14000 becomes 140 to 7000, exactly the same place"), (24_000, "The loop 280 to 14000 becomes 308 to 15232, the nearest blocks"), (1000, "The loop 280 to 14000 becomes 0 to 616")] {
        w.app.model.new_rate = rate;
        w.frame(vec![]);
        w.frame(vec![]);
        assert_eq!((w.sees("The loop 280"), w.sees(text)), (!text.is_empty(), true), "{rate}");
        assert_eq!(w.sees("the join can click"), [24_000, 1000].contains(&rate), "{rate}");
    }
    (w.app.model.loop_start, w.app.model.loop_end) = ("280".into(), "308".into());
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(w.sees("The loop 280 to 308 goes off: both ends would land on the same block"));
}

#[test]
fn closing_while_the_rate_changes() {
    let dir = tempfile::tempdir().unwrap();
    let path = stereo(dir.path());
    let mut w = Window::open(&path);
    let start = |w: &mut Window| {
        // The model takes the result only in a frame, so it still runs after this.
        w.app.model.new_rate = 11_025;
        w.app.model.change_rate();
        assert!(w.app.model.is_converting());
    };
    start(&mut w);
    // A file that is dropped is not opened, and there is no question about it.
    let opened = w.app.model.opened;
    w.app.model.open(&path);
    assert_eq!(w.app.model.opened, opened);
    w.wait();
    assert!(!w.close() && w.sees("Close the window?"), "the new sound is in no file");
    w.app.model.undo();
    w.frame(vec![]);
    w.frame(vec![]);
    // Nothing is lost but the change that is not there yet.
    let mut w = Window::open(&path);
    start(&mut w);
    assert!(w.app.model.unsaved().is_none());
    w.wait();
    // With an edit the question is there while it runs, and after it.
    let mut w = Window::open(&path);
    w.app.model.selection = 100..300;
    w.key(Key::Delete, Modifiers::NONE);
    start(&mut w);
    assert_eq!(w.app.model.unsaved(), Some("the edits"));
    assert!(!w.close() && w.sees("Close the window?"));
    w.wait();
    assert!(w.sees("Close the window?") && !w.commands.contains(&ViewportCommand::Close));
}

#[test]
fn a_rate_that_is_too_far_away_is_refused_before_the_click() {
    let dir = tempfile::tempdir().unwrap();
    let path = dir.path().join("slow.wav");
    fs::write(&path, write_wav(&[5; 100], 1, 1).unwrap()).unwrap();
    let mut w = Window::open(&path);
    assert_eq!(w.app.model.new_rate, 1, "the field does not change it");
    assert!(!w.sees("Not possible"));
    w.app.model.new_rate = 1000;
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(w.sees("Not possible: 1 Hz and 1000 Hz are too far apart; one can be at most 400 times the other."));
    let status = w.app.model.status.clone();
    w.press("Change sample rate");
    assert!(w.app.model.status == status && !w.app.model.is_converting());
    w.app.model.change_rate();
    assert!(w.app.model.status.0 == Level::Bad && !w.app.model.is_converting());
}

/// The rate in a project changes what is heard. Editing its settings needs
/// the same guard on drop and close as a change to the samples.
#[test]
fn open_drop_save_and_reopen_a_project() {
    let dir = tempfile::tempdir().unwrap();
    let root = dir.path();
    let source = stereo(root);
    let file = root.join("song.vagproj");
    fs::write(&file, r#"{"project":"vag","version":1,"input":"bell.wav","output":"out.vag","name":"project","rate":32000}"#).unwrap();
    let mut w = Window::open(&source);
    w.drop_file(&file);
    assert_eq!(w.app.model.project_path(), Some(file.as_path()));
    assert!(w.sees("22050 Hz") && w.sees("32000 Hz"));
    assert!(w.sees("Save project") && w.sees("Save as..."));
    w.press("In");
    w.app.model.selection = 56..84;
    assert!(!w.app.model.project_changed());
    w.app.model.name = "changed".into();
    w.frame(vec![]);
    let next = root.join("another.vagproj");
    fs::copy(&file, &next).unwrap();
    w.drop_file(&next);
    assert!(w.sees("Open another project?"));
    assert!(w.sees("project settings"));
    w.press("Cancel");
    assert_eq!(w.app.model.name, "changed");
    assert!(!w.close());
    w.press("Cancel");
    // A byte change alone, even whitespace, calls for confirmation.
    let mut external = fs::read(&file).unwrap();
    external.push(b' ');
    fs::write(&file, &external).unwrap();
    w.press("Save project");
    assert!(w.sees("Replace") && w.sees("song.vagproj"));
    assert!(w.sees("has changed on the disk since you opened it"));
    w.press("Cancel");
    assert_eq!(fs::read(&file).unwrap(), external);
    assert_eq!(project_file::VagProject::read(&file).unwrap().name.as_deref(), Some("project"));
    w.press("Save project");
    w.press("Replace");
    assert!(!w.app.model.project_changed(), "{:?}", w.app.model.status);
    w.drop_file(&source);
    assert!(w.app.model.project_path().is_none());
    w.drop_file(&file);
    assert_eq!(w.app.model.name, "changed");
}

#[test]
fn saving_a_project_rechecks_the_file_the_user_saw() {
    let dir = tempfile::tempdir().unwrap();
    let root = dir.path();
    stereo(root);
    let file = root.join("song.vagproj");
    fs::write(&file, r#"{"project":"vag","version":1,"input":"bell.wav","output":"out.vag"}"#).unwrap();
    let mut w = Window::open(&file);
    w.app.model.name = "changed".into();
    fs::write(&file, "changed before saving").unwrap();
    w.press("Save project");
    fs::rename(&file, root.join("original")).unwrap();
    fs::write(&file, "another file").unwrap();
    w.press("Replace");
    assert_eq!(fs::read(&file).unwrap(), b"another file");
    assert!(w.app.model.project_changed());
    assert_eq!(w.app.model.status.0, vag_gui::model::Level::Bad);
}

#[test]
fn saving_an_unchanged_or_missing_project_needs_no_question() {
    let dir = tempfile::tempdir().unwrap();
    let root = dir.path();
    stereo(root);
    let file = root.join("song.vagproj");
    fs::write(&file, "\u{feff}{ \"project\":\"vag\",\"version\":1,\"input\":\"bell.wav\",\"output\":\"out.vag\" }").unwrap();
    let mut w = Window::open(&file);
    for name in ["first", "second", "recreated"] {
        if name == "recreated" {
            fs::rename(&file, root.join("earlier.vagproj")).unwrap();
        }
        w.app.model.name = name.into();
        w.press("Save project");
        assert!(!w.sees("Replace this project?"), "{name}");
        assert!(!w.app.model.project_changed(), "{:?}", w.app.model.status);
        assert_eq!(project_file::VagProject::read(&file).unwrap().name.as_deref(), Some(name));
    }
    fs::write(&file, "someone else").unwrap();
    w.press("Save project");
    assert!(w.sees("has changed on the disk"));
    w.press("Cancel");
    assert_eq!(fs::read(&file).unwrap(), b"someone else");
}

#[test]
fn saving_a_sample_edit_refuses_before_replacement() {
    let dir = tempfile::tempdir().unwrap();
    let root = dir.path();
    stereo(root);
    let file = root.join("song.vagproj");
    let data = r#"{"project":"vag","version":1,"input":"bell.wav","output":"out.vag"}"#;
    fs::write(&file, data).unwrap();
    let mut w = Window::open(&file);
    w.app.model.to_mono();
    w.frame(vec![]);
    w.frame(vec![]);
    w.press("Save project");
    assert!(w.sees("changed samples") && !w.sees("Replace this project?"));
    assert_eq!(fs::read_to_string(&file).unwrap(), data);
}
