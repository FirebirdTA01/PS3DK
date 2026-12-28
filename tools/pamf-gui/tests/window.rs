//! Tests of the window itself: they run its code without a screen, look for
//! texts where they are drawn, and click there.

#[path = "../../pamftool/tests/h264/mod.rs"]
mod h264;

use std::fs;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use eframe::egui::{self, Event, Key, Modifiers, PointerButton, Pos2, Rect, Shape};
use h264::*;
use pamf_gui::gui::{App, Tab, CHECKED_WITH, NOT_PLAYED, NOT_WRITTEN, NO_MARK, ONE_PAMF};
use pamf_gui::rebuild::SAME_SIZE_NOTE;
use pamftool::{create_pamf, CreateOptions, FrameRate};

struct Window {
    ctx: egui::Context,
    app: App,
    texts: Vec<(String, Rect)>,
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
    fn new() -> Window {
        let ctx = egui::Context::default();
        ps3dk_ui::install(&ctx);
        let mut window = Window { ctx, app: App::default(), texts: vec![], time: 0.0 };
        window.frame(vec![]);
        window.frame(vec![]);
        window
    }

    fn frame(&mut self, events: Vec<Event>) {
        self.frame_with(events, vec![]);
    }

    fn frame_with(&mut self, events: Vec<Event>, dropped_files: Vec<egui::DroppedFile>) {
        self.time += 0.1;
        let screen_rect = Some(Rect::from_min_size(Pos2::ZERO, egui::vec2(960.0, 1700.0)));
        let input = egui::RawInput { screen_rect, time: Some(self.time), events, dropped_files, ..Default::default() };
        let out = self.ctx.run(input, |ctx| self.app.show(ctx));
        self.texts.clear();
        out.shapes.iter().for_each(|s| collect(&s.shape, s.clip_rect, &mut self.texts));
    }

    /// Drop files and draw the one frame in which that happens.
    fn drop_now(&mut self, paths: &[&Path]) {
        let file = |path: &&Path| egui::DroppedFile { path: Some(path.to_path_buf()), ..Default::default() };
        self.frame_with(vec![], paths.iter().map(file).collect());
    }

    fn drop_files(&mut self, paths: &[&Path]) {
        self.drop_now(paths);
        let start = Instant::now();
        while self.app.is_busy() {
            assert!(start.elapsed() < Duration::from_secs(20));
            std::thread::sleep(Duration::from_millis(2));
            self.frame(vec![]);
        }
        self.frame(vec![]);
    }

    fn count(&self, text: &str) -> usize {
        self.texts.iter().filter(|(t, _)| t.contains(text)).count()
    }

    fn sees(&self, text: &str) -> bool {
        self.count(text) > 0
    }

    /// How far down the first text is that contains this.
    fn y(&self, text: &str) -> f32 {
        let found = self.texts.iter().filter(|(t, _)| t.contains(text)).map(|(_, rect)| rect.top());
        found.reduce(f32::min).unwrap_or_else(|| panic!("no {text:?} in {:?}", self.all()))
    }

    fn all(&self) -> Vec<&str> {
        self.texts.iter().map(|t| &*t.0).collect()
    }

    /// Click the `n`th place that shows exactly this text.
    fn press_nth(&mut self, text: &str, n: usize) {
        let found = self.texts.iter().filter(|(t, _)| t == text).nth(n);
        let pos = found.unwrap_or_else(|| panic!("no {text:?} number {n} in {:?}", self.all())).1.center();
        let button = |pressed| Event::PointerButton { pos, button: PointerButton::Primary, pressed, modifiers: Modifiers::NONE };
        self.frame(vec![Event::PointerMoved(pos)]);
        self.frame(vec![button(true)]);
        self.frame(vec![button(false)]);
        self.frame(vec![]);
    }

    fn press(&mut self, text: &str) {
        self.press_nth(text, 0);
    }
}

fn file(dir: &Path, name: &str, data: &[u8]) -> PathBuf {
    let path = dir.join(name);
    fs::write(&path, data).unwrap();
    path
}

fn pcm(units: usize) -> Vec<u8> {
    (0..units * 960).map(|i| (i * 7 + i / 960) as u8).collect()
}

fn video() -> Vec<u8> {
    Video::default().stream(&pictures(2, 15, false, |_| 3000))
}

fn pamf() -> Vec<u8> {
    create_pamf(&video(), Some(&pcm(200)), &CreateOptions::default()).unwrap()
}

#[test]
fn create_shows_the_files_and_what_is_wrong_at_its_place() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::new();
    assert!(w.sees("Choose or drop an H.264 file.") && w.count("No file") == 3, "{:?}", w.all());
    w.drop_files(&[&file(dir.path(), "film.h264", &video()), &file(dir.path(), "voice.pcm", &pcm(200))]);
    for text in ["film.h264", "640 x 480", "29.97", "15 pictures, from picture 0 (the most is 492)", "voice.pcm", "48000", "1.000 s", "6000000 bytes per second", "The inputs can be used."] {
        assert!(w.sees(text), "{text} in {:?}", w.all());
    }
    w.press("From the video");
    w.press("25");
    assert_eq!(w.app.create.frame_rate(), FrameRate::from_name("25"));
    // In the card and in the status bar.
    assert_eq!(w.count("The video states 29.97 pictures per second, not 25."), 2, "{:?}", w.all());
    // The second one belongs to the sound.
    w.press_nth("Remove", 1);
    assert!(!w.sees("voice.pcm") && w.sees("film.h264"));
    w.press("Remove");
    assert!(w.app.create.video().path().is_none() && !w.sees("film.h264"));
}

#[test]
fn nothing_can_be_written_and_the_window_says_so() {
    let dir = tempfile::tempdir().unwrap();
    let (film, sound, old) = (file(dir.path(), "v.h264", &video()), file(dir.path(), "a.pcm", &pcm(200)), file(dir.path(), "o.pam", &pamf()));
    let mut w = Window::new();
    w.drop_files(&[&film]);
    let check = |w: &mut Window, button: &str| {
        assert_eq!(w.count(NOT_WRITTEN), 1, "{button}");
        w.press(button);
        assert!(!w.app.is_busy() && w.count(NOT_WRITTEN) == 1, "the button is grey");
        w.frame(vec![Event::Key { key: Key::S, physical_key: None, pressed: true, repeat: false, modifiers: Modifiers::COMMAND }]);
        w.frame(vec![]);
        assert!(!w.app.is_busy() && w.count(NOT_WRITTEN) == 2, "the status bar says it too");
    };
    check(&mut w, "Create PAMF");
    assert!(w.sees(NOT_PLAYED));
    w.press("Inspect and extract");
    w.drop_files(&[&old]);
    check(&mut w, "Extract");
    assert!(w.sees(CHECKED_WITH));
    w.press("Rebuild");
    w.drop_files(&[&old]);
    w.drop_files(&[&film, &sound]);
    assert!(w.app.rebuild.is_ready());
    check(&mut w, "Rebuild PAMF");
    assert_eq!(fs::read_dir(dir.path()).unwrap().count(), 3);
    assert!(fs::read(old).unwrap() == pamf());
}

#[test]
fn a_pamf_is_shown_with_what_is_not_known() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::new();
    // Dropped on Create, it is opened where it belongs.
    w.drop_files(&[&file(dir.path(), "film.PAM", &pamf())]);
    assert_eq!(w.app.tab, Tab::Inspect);
    for text in ["film.PAM", "0041", "AVC (H.264)", "640 x 480", "LPCM", "48000 Hz", "2 streams, all packs read."] {
        assert!(w.sees(text), "{text} in {:?}", w.all());
    }
    let unknown = w.app.inspect.pamf().ready().unwrap().streams.iter().flat_map(|s| &s.facts).filter(|f| !f.known).count();
    assert!(unknown > 3);
    assert_eq!(w.count("not known"), unknown);
    assert!(!w.sees("at byte 2048"));
    w.press("Entry points (2)");
    // The header opens over a few frames.
    (0..10).for_each(|_| w.frame(vec![]));
    assert!(w.sees("0.000 s  at byte 2048"), "{:?}", w.all());
    // The name is in the card of the stream and in the list of files.
    assert_eq!((w.count("stream-0.h264"), w.count("stream-1.pcm")), (2, 2));
    w.press("stream-0.h264");
    assert_eq!((w.count("stream-0.h264"), w.count("stream-1.pcm")), (1, 2));
    w.press("stream-1.pcm");
    assert!(w.sees("No stream is chosen."));
    w.drop_files(&[&file(dir.path(), "text.pam", b"text")]);
    assert!(w.count("PAMF") > 1 && !w.sees("stream-0.h264") && w.app.inspect.pamf().refusal().is_some());
}

#[test]
fn rebuild_moves_the_files_and_names_its_limits() {
    let dir = tempfile::tempdir().unwrap();
    let (film, sound) = (file(dir.path(), "v.h264", &video()), file(dir.path(), "a.pcm", &pcm(200)));
    let mut w = Window::new();
    w.press("Rebuild");
    w.drop_files(&[&film]);
    assert!(w.sees("Open a template first"));
    w.drop_files(&[&file(dir.path(), "old.pam", &pamf())]);
    assert!(w.sees("2 streams need a file.") && w.sees(&format!("needs {} bytes", video().len())), "{:?}", w.all());
    for text in [SAME_SIZE_NOTE, NO_MARK, CHECKED_WITH] {
        assert!(w.sees(text), "{text}");
    }
    // They fill the rows in the order in which they come.
    w.drop_files(&[&sound, &film]);
    assert!(w.sees("but a.pcm cannot be read as one.") && w.sees("but v.h264 is AVC (H.264)."), "{:?}", w.all());
    // Each refusal is in its row.
    let places = ["stream-0.h264", "but a.pcm cannot be read as one.", "stream-1.pcm", "but v.h264 is AVC (H.264)."].map(|text| w.y(text));
    assert!(places.is_sorted_by(|a, b| a < b), "{places:?}");
    w.drop_files(&[&film]);
    assert!(w.sees("Every stream has a file already."));
    w.press("Down");
    assert!(w.app.rebuild.is_ready() && w.sees("Every file has the size that the template needs."), "{:?}", w.all());
    w.press_nth("Up", 1);
    assert!(!w.app.rebuild.is_ready());
    w.press_nth("Up", 1);
    assert!(w.app.rebuild.is_ready());
    // The first is the one of the template, the last the one of the sound.
    w.press_nth("Remove", 2);
    assert!(w.app.rebuild.missing() == [1] && w.sees("One stream needs a file."));
    w.press("Remove");
    assert!(w.app.rebuild.template().path().is_none() && w.sees("Open or drop a PAMF as the template."));
}

/// The frame in which a file comes already shows that it is read, and does not wait.
#[test]
fn reading_is_shown_and_goes_on_in_another_tab() {
    let dir = tempfile::tempdir().unwrap();
    let film = file(dir.path(), "film.h264", &video());
    let mut w = Window::new();
    w.drop_now(&[&film]);
    assert!(w.sees("Reading film.h264...") && w.sees("Cancel"), "{:?}", w.all());
    w.app.tab = Tab::Inspect;
    w.drop_files(&[]);
    assert!(w.app.create.video().ready().is_some() && !w.sees("Cancel"));
    // What Cancel does while it is read.
    w.app.tab = Tab::Create;
    w.drop_now(&[&film]);
    w.app.create.remove_video();
    w.frame(vec![]);
    assert!(!w.app.is_busy() && w.app.create.video().ready().is_none() && !w.sees("film.h264"));
}

/// A message gives way to the state as soon as something is changed.
#[test]
fn a_message_goes_with_the_next_change() {
    const FULL: &str = "Every stream has a file already.";
    let dir = tempfile::tempdir().unwrap();
    let (film, sound, old) = (file(dir.path(), "v.h264", &video()), file(dir.path(), "a.pcm", &pcm(200)), file(dir.path(), "o.pam", &pamf()));
    let mut w = Window::new();
    let save = |w: &mut Window| {
        w.frame(vec![Event::Key { key: Key::S, physical_key: None, pressed: true, repeat: false, modifiers: Modifiers::COMMAND }]);
        w.frame(vec![]);
        assert_eq!(w.count(NOT_WRITTEN), 2);
    };
    w.press("Rebuild");
    w.drop_files(&[&old]);
    // The third button belongs to the sound, the first to the template.
    for (button, state) in [(2, "One stream needs a file."), (0, "Open or drop a PAMF as the template.")] {
        w.drop_files(&[&film, &sound]);
        w.drop_files(&[&film]);
        assert!(w.sees(FULL), "{:?}", w.all());
        w.press_nth("Remove", button);
        assert!(!w.sees(FULL) && w.sees(state), "{:?}", w.all());
        w.app.rebuild.remove(0);
    }
    w.press("Create");
    w.drop_files(&[&film]);
    save(&mut w);
    w.press("From the video");
    w.press("25");
    assert_eq!((w.count(NOT_WRITTEN), w.count("The video states 29.97")), (1, 2), "{:?}", w.all());
    save(&mut w);
    w.press("Remove");
    assert!(w.count(NOT_WRITTEN) == 1 && w.sees("Choose or drop an H.264 file."));
    w.press("Inspect and extract");
    w.drop_files(&[&old]);
    save(&mut w);
    w.press("stream-0.h264");
    assert!(w.count(NOT_WRITTEN) == 1 && w.sees("2 streams, all packs read."));
    save(&mut w);
    w.press("Remove");
    assert!(w.count(NOT_WRITTEN) == 0 && w.sees("Open or drop a PAMF."));
}

/// Whether files that come together can be used is decided before anything changes.
#[test]
fn files_dropped_together_are_all_taken_or_none() {
    let dir = tempfile::tempdir().unwrap();
    let at = |name: &str, data: &[u8]| file(dir.path(), name, data);
    let (film, sound, old) = (at("v.h264", &video()), at("a.pcm", &pcm(200)), at("o.pam", &pamf()));
    let (film2, sound2, old2) = (at("v2.h264", &video()), at("a2.pcm", &pcm(200)), at("o2.pamf", &pamf()));
    let mut w = Window::new();
    for both in [[&*film, &*sound], [&*sound, &*film]] {
        w.app.create.remove_video();
        w.app.create.remove_sound();
        w.drop_files(&both);
        assert!(w.app.create.is_ready() && w.sees("v.h264") && w.sees("a.pcm"), "{:?}", w.all());
    }
    let refused = |w: &mut Window, tab: Tab, files: &[&Path], why: &str| {
        let paths = |w: &Window| {
            let rows: Vec<_> = w.app.rebuild.files().iter().map(|f| f.path().map(Path::to_owned)).collect();
            let one = [w.app.create.video().path(), w.app.create.sound().path(), w.app.inspect.pamf().path(), w.app.rebuild.template().path()];
            (one.map(|p| p.map(Path::to_owned)), rows)
        };
        let before = paths(w);
        w.drop_now(files);
        assert!(!w.app.is_busy() && w.app.tab == tab && paths(w) == before, "{files:?}");
        assert!(w.sees(why), "{files:?}: {:?}", w.all());
    };
    for files in [[&*old2, &*sound2], [&*sound2, &*old2], [&*old, &*old2]] {
        refused(&mut w, Tab::Create, &files, ONE_PAMF);
    }
    refused(&mut w, Tab::Create, &[&film2, &film], "at most one video and one sound");
    refused(&mut w, Tab::Create, &[&sound2, &film2, &sound], "at most one video and one sound");

    w.press("Rebuild");
    refused(&mut w, Tab::Rebuild, &[&old, &film, &sound], ONE_PAMF);
    w.drop_files(&[&old]);
    refused(&mut w, Tab::Rebuild, &[&film, &sound, &film2], "3 files were dropped, but only 2 can be taken.");
    w.drop_files(&[&film, &sound]);
    assert!(w.app.rebuild.is_ready());
    for files in [[&*old2, &*film2, &*sound2], [&*film2, &*sound2, &*old2]] {
        refused(&mut w, Tab::Rebuild, &files, ONE_PAMF);
    }
    w.press("Inspect and extract");
    w.drop_files(&[&old]);
    refused(&mut w, Tab::Inspect, &[&old2, &sound], ONE_PAMF);

    // While the template is read, there are no rows yet; afterwards that is not said any more.
    w.press("Rebuild");
    w.app.rebuild.open(old2);
    w.app.take(vec![film]);
    w.drop_files(&[]);
    assert!(!w.sees("Open a template first") && w.sees("2 streams need a file."), "{:?}", w.all());
}
