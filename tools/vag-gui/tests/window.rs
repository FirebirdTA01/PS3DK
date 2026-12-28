//! Tests of the window itself: they run its code without a screen, look for
//! texts where they are drawn, and click and type there.

use std::fs;
use std::path::Path;
use std::time::{Duration, Instant};

use eframe::egui::{self, Event, Key, Modifiers, PointerButton, Pos2, Rect, Shape};
use vag_gui::audio::{Output, Playing, Source};
use vag_gui::gui::App;
use vag_gui::model::{Level, Model};
use vagconv::{vag_info, write_wav};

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
    /// The waveforms that are drawn.
    lanes: usize,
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
        let ctx = egui::Context::default();
        ps3dk_ui::install(&ctx);
        let mut model = Model::new(Box::new(NoDevice));
        model.open(path);
        let mut window = Window { ctx, app: App::new(model), texts: vec![], lanes: 0, time: 0.0 };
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
        let size = egui::vec2(900.0, 1100.0);
        let input = egui::RawInput { screen_rect: Some(Rect::from_min_size(Pos2::ZERO, size)), time: Some(self.time), events, dropped_files, ..Default::default() };
        let out = self.ctx.run(input, |ctx| self.app.show(ctx));
        self.texts.clear();
        self.lanes = out.shapes.iter().filter(|s| matches!(&s.shape, Shape::Rect(r) if r.rect.height() == 60.0 && r.rect.width() > 500.0)).count();
        out.shapes.iter().for_each(|s| collect(&s.shape, s.clip_rect, &mut self.texts));
    }

    fn sees(&self, text: &str) -> bool {
        self.texts.iter().any(|(t, _)| t.contains(text))
    }

    fn at(&self, text: &str) -> Pos2 {
        let found = self.texts.iter().find(|(t, _)| t == text);
        found.unwrap_or_else(|| panic!("no {text:?} in {:?}", self.texts.iter().map(|t| &t.0).collect::<Vec<_>>())).1.center()
    }

    fn click(&mut self, pos: Pos2) {
        let button = |pressed| Event::PointerButton { pos, button: PointerButton::Primary, pressed, modifiers: Modifiers::NONE };
        self.frame(vec![Event::PointerMoved(pos)]);
        self.frame(vec![button(true)]);
        self.frame(vec![button(false)]);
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
    w.type_over("0", "30");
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
    assert!(w.sees("Replace this file?") && w.app.model.stem == "bell");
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
    assert_eq!(w.app.model.stem, "other");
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
