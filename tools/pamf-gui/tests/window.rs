//! Tests of the window itself: they run its code without a screen, look for
//! texts where they are drawn, and click there.

#[path = "../../pamftool/tests/h264/mod.rs"]
mod h264;

use std::fs;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use eframe::egui::{self, Event, Key, Modifiers, PointerButton, Pos2, Rect, Shape, ViewportCommand, ViewportEvent, ViewportId};
use h264::*;
use pamf_gui::gui::{App, Tab, CHECKED_WITH, NOT_PLAYED, NO_MARK, ONE_PAMF};
use pamf_gui::rebuild::SAME_SIZE_NOTE;
use pamftool::{create_pamf, extract_streams, mux_pamf, parse_pamf, CreateOptions, FrameRate};

struct Window {
    ctx: egui::Context,
    app: App,
    texts: Vec<(String, Rect)>,
    size: egui::Vec2,
    closing: bool,
    commands: Vec<ViewportCommand>,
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
        Self::with_size(egui::vec2(960.0, 1700.0))
    }

    fn with_size(size: egui::Vec2) -> Window {
        let ctx = egui::Context::default();
        ps3dk_ui::install(&ctx);
        let mut window = Window {
            ctx,
            app: App::default(),
            texts: vec![],
            size,
            closing: false,
            commands: vec![],
            time: 0.0,
        };
        window.frame(vec![]);
        window.frame(vec![]);
        window
    }

    fn frame(&mut self, events: Vec<Event>) {
        self.frame_with(events, vec![]);
    }

    fn frame_with(&mut self, events: Vec<Event>, dropped_files: Vec<egui::DroppedFile>) {
        self.time += 0.1;
        let screen_rect = Some(Rect::from_min_size(Pos2::ZERO, self.size));
        let mut input = egui::RawInput { screen_rect, time: Some(self.time), events, dropped_files, ..Default::default() };
        if std::mem::take(&mut self.closing) {
            input.viewports.entry(ViewportId::ROOT).or_default().events.push(ViewportEvent::Close);
        }
        let out = self.ctx.run(input, |ctx| self.app.show(ctx));
        if let Some(window) = out.viewport_output.get(&ViewportId::ROOT) {
            self.commands.extend(window.commands.iter().cloned());
        }
        self.texts.clear();
        out.shapes.iter().for_each(|s| collect(&s.shape, s.clip_rect, &mut self.texts));
    }

    fn close(&mut self) -> bool {
        self.closing = true;
        self.commands.clear();
        self.frame(vec![]);
        let closes = !self.commands.contains(&ViewportCommand::CancelClose);
        self.frame(vec![]);
        closes
    }

    fn key(&mut self, key: Key) {
        let ev = |pressed| Event::Key { key, physical_key: None, pressed, repeat: false, modifiers: Modifiers::NONE };
        self.frame(vec![ev(true)]);
        self.frame(vec![ev(false)]);
        self.frame(vec![]);
    }

    fn rect_of(&self, text: &str) -> Option<Rect> {
        self.texts.iter().find(|(t, _)| t == text).map(|(_, r)| *r)
    }

    /// Drop files and draw the one frame in which that happens.
    fn drop_now(&mut self, paths: &[&Path]) {
        let file = |path: &&Path| egui::DroppedFile { path: Some(path.to_path_buf()), ..Default::default() };
        self.frame_with(vec![], paths.iter().map(file).collect());
    }

    fn wait_idle(&mut self) {
        let start = Instant::now();
        while self.app.is_busy() {
            assert!(start.elapsed() < Duration::from_secs(20));
            std::thread::sleep(Duration::from_millis(2));
            self.frame(vec![]);
        }
        self.frame(vec![]);
    }

    fn drop_files(&mut self, paths: &[&Path]) {
        self.drop_now(paths);
        self.wait_idle();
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
fn create_extract_and_rebuild_write_the_bytes_of_pamftool() {
    let dir = tempfile::tempdir().unwrap();
    let v = video();
    let a = pcm(200);
    let expected_pamf = create_pamf(&v, Some(&a), &CreateOptions::default()).unwrap();
    let film = file(dir.path(), "v.h264", &v);
    let sound = file(dir.path(), "a.pcm", &a);

    // 1. Create writes exact bytes of pamftool::create_pamf.
    let mut w = Window::new();
    w.drop_files(&[&film, &sound]);
    assert!(w.sees(NOT_PLAYED));
    let created = dir.path().join("created.pam");
    w.app.export_create(created.clone());
    w.wait_idle();
    assert!(w.app.error().is_none(), "{:?}", w.app.error());
    assert_eq!(fs::read(&created).unwrap(), expected_pamf);
    assert!(w.sees("Wrote created.pam"), "{:?}", w.all());

    // 2. Inspect & Extract writes exact bytes of pamftool::extract_streams.
    w.press("Inspect and extract");
    w.drop_files(&[&created]);
    assert!(w.sees(CHECKED_WITH));
    let out_dir = dir.path().join("extracted");
    fs::create_dir(&out_dir).unwrap();
    w.app.export_extract(out_dir.clone());
    w.wait_idle();
    assert!(w.app.error().is_none(), "{:?}", w.app.error());
    let expected_streams = extract_streams(&parse_pamf(&expected_pamf).unwrap()).unwrap();
    assert_eq!(fs::read(out_dir.join("stream-0.h264")).unwrap(), expected_streams[0]);
    assert_eq!(fs::read(out_dir.join("stream-1.pcm")).unwrap(), expected_streams[1]);
    assert!(w.sees("Extracted 2 streams"), "{:?}", w.all());

    // Single chosen stream keeps its own stream number.
    let single_dir = dir.path().join("single");
    fs::create_dir(&single_dir).unwrap();
    w.press("stream-0.h264");
    w.app.export_extract(single_dir.clone());
    w.wait_idle();
    assert!(w.app.error().is_none(), "{:?}", w.app.error());
    assert!(!single_dir.join("stream-0.h264").exists());
    assert_eq!(fs::read(single_dir.join("stream-1.pcm")).unwrap(), expected_streams[1]);

    // 3. Rebuild writes exact bytes of pamftool::mux_pamf.
    w.press("Rebuild");
    w.drop_files(&[&created]);
    w.drop_files(&[&film, &sound]);
    assert!(w.app.rebuild.is_ready());
    let rebuilt = dir.path().join("rebuilt.pam");
    w.app.export_rebuild(rebuilt.clone());
    w.wait_idle();
    assert!(w.app.error().is_none(), "{:?}", w.app.error());
    let expected_mux = mux_pamf(&expected_pamf, &[&v[..], &a[..]]).unwrap();
    assert_eq!(fs::read(&rebuilt).unwrap(), expected_mux);
    assert!(w.sees("Wrote rebuilt.pam"), "{:?}", w.all());
}

#[test]
fn replace_question_names_every_file_and_rechecks_before_writing() {
    let dir = tempfile::tempdir().unwrap();
    let v = video();
    let a = pcm(200);
    let p = pamf();
    let film = file(dir.path(), "v.h264", &v);
    let sound = file(dir.path(), "a.pcm", &a);

    // Create over an existing file: asks, Cancel keeps old file, Replace replaces without touching hard link.
    let out = file(dir.path(), "out.pam", b"old-pam");
    let link = dir.path().join("out-hardlink.pam");
    fs::hard_link(&out, &link).unwrap();
    let mut w = Window::new();
    w.drop_files(&[&film, &sound]);
    w.app.export_create(out.clone());
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(w.app.has_replace_dialog() && w.sees("Replace existing file?") && w.sees("out.pam"), "{:?}", w.all());
    w.press("Cancel");
    assert!(!w.app.has_replace_dialog() && fs::read(&out).unwrap() == b"old-pam");

    w.app.export_create(out.clone());
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(w.app.has_replace_dialog());
    w.press("Replace");
    w.wait_idle();
    assert!(w.app.error().is_none(), "{:?}", w.app.error());
    assert_eq!(fs::read(&out).unwrap(), p);
    assert_eq!(fs::read(&link).unwrap(), b"old-pam", "hard link to old file must keep old content");

    // Extract over 2 existing files: dialog names BOTH files.
    let src_pam = file(dir.path(), "src.pam", &p);
    let ex_dir = dir.path().join("ex");
    fs::create_dir(&ex_dir).unwrap();
    let s0 = file(&ex_dir, "stream-0.h264", b"old0");
    let s1 = file(&ex_dir, "stream-1.pcm", b"old1");
    w.press("Inspect and extract");
    w.drop_files(&[&src_pam]);
    w.app.export_extract(ex_dir.clone());
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(
        w.app.has_replace_dialog() && w.sees("Replace 2 existing files?") && w.sees("stream-0.h264") && w.sees("stream-1.pcm"),
        "{:?}",
        w.all()
    );
    w.press("Cancel");
    assert_eq!(fs::read(&s0).unwrap(), b"old0");
    assert_eq!(fs::read(&s1).unwrap(), b"old1");

    // Recheck between question and writing (case 1): stream-1.pcm appears AFTER question naming only stream-0.h264.
    fs::remove_file(&s1).unwrap();
    w.app.export_extract(ex_dir.clone());
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(w.app.has_replace_dialog() && w.sees("stream-0.h264"), "{:?}", w.all());
    fs::write(&s1, b"appeared-late").unwrap();
    w.press("Replace");
    w.wait_idle();
    assert!(w.app.error().is_some_and(|e| e.contains("stream-1.pcm") && e.contains("exists already")), "{:?}", w.app.error());
    assert_eq!(fs::read(&s0).unwrap(), b"old0", "first file must stay untouched");
    assert_eq!(fs::read(&s1).unwrap(), b"appeared-late", "unconfirmed second file must stay untouched");

    // Recheck between question and writing (case 2): target replaced by hard link to input between question and Replace.
    w.press("Dismiss");
    assert!(w.app.error().is_none());
    let target = file(dir.path(), "swap.pam", b"old-swap");
    w.press("Create");
    w.app.export_create(target.clone());
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(w.app.has_replace_dialog());
    fs::remove_file(&target).unwrap();
    fs::hard_link(&film, &target).unwrap();
    w.press("Replace");
    w.wait_idle();
    assert!(w.app.error().is_some_and(|e| e.contains("is an input and the output")), "{:?}", w.app.error());
    assert_eq!(fs::read(&film).unwrap(), v);
}

#[test]
fn extract_writes_nothing_when_one_stream_is_refused() {
    let dir = tempfile::tempdir().unwrap();
    let src_pam = file(dir.path(), "movie.pam", &pamf());
    let ex_dir = dir.path().join("blocked");
    fs::create_dir(&ex_dir).unwrap();
    // stream-0.h264 is free, stream-1.pcm is a directory -> refused, nothing written!
    fs::create_dir(ex_dir.join("stream-1.pcm")).unwrap();

    let mut w = Window::new();
    w.drop_files(&[&src_pam]);
    assert_eq!(w.app.tab, Tab::Inspect);
    w.app.export_extract(ex_dir.clone());
    w.wait_idle();
    assert!(w.app.error().is_some_and(|e| e.contains("not a regular file")), "{:?}", w.app.error());
    assert!(!ex_dir.join("stream-0.h264").exists(), "stream-0.h264 must not be created when stream-1.pcm is refused");
    assert_eq!(fs::read_dir(&ex_dir).unwrap().count(), 1);
}

#[test]
fn inputs_are_never_replaced_through_links_and_errors_stay_visible() {
    let dir = tempfile::tempdir().unwrap();
    let v = video();
    let a = pcm(200);
    let p = pamf();
    let film = file(dir.path(), "v.h264", &v);
    let sound = file(dir.path(), "a.pcm", &a);
    let film_link = dir.path().join("v_link.pam");
    fs::hard_link(&film, &film_link).unwrap();

    // Create refuses overwriting video directly and through a hard link.
    let mut w = Window::new();
    w.drop_files(&[&film, &sound]);
    for target in [&film, &film_link] {
        w.app.export_create(target.clone());
        w.wait_idle();
        assert!(!w.app.has_replace_dialog());
        assert!(w.app.error().is_some_and(|e| e.contains("is an input and the output")), "{target:?}: {:?}", w.app.error());
        assert_eq!(fs::read(&film).unwrap(), v);
    }

    // Error stays visible across subsequent frames and tab switches until Dismiss.
    for _ in 0..5 {
        w.frame(vec![]);
    }
    assert!(w.sees("Could not write") && w.sees("is an input and the output"), "{:?}", w.all());
    w.press("Inspect and extract");
    assert!(w.sees("Could not write") && w.sees("is an input and the output"), "{:?}", w.all());
    w.press("Dismiss");
    assert!(w.app.error().is_none() && !w.sees("Could not write"));

    // Inspect refuses extracting over the input PAMF (named stream-0.h264) and creates no stream-1.pcm.
    let ex_same = dir.path().join("same");
    fs::create_dir(&ex_same).unwrap();
    let pam_as_s0 = file(&ex_same, "stream-0.h264", &p);
    w.drop_files(&[&pam_as_s0]);
    w.app.export_extract(ex_same.clone());
    w.wait_idle();
    assert!(w.app.error().is_some_and(|e| e.contains("is an input and the output")), "{:?}", w.app.error());
    assert_eq!(fs::read(&pam_as_s0).unwrap(), p);
    assert!(!ex_same.join("stream-1.pcm").exists());
    w.press("Dismiss");

    // Rebuild refuses overwriting template or a stream hard link.
    let tmpl = file(dir.path(), "tmpl.pam", &p);
    let sound_link = dir.path().join("sound_link.pam");
    fs::hard_link(&sound, &sound_link).unwrap();
    w.press("Rebuild");
    w.drop_files(&[&tmpl]);
    w.drop_files(&[&film, &sound]);
    for target in [&tmpl, &sound_link] {
        w.app.export_rebuild(target.clone());
        w.wait_idle();
        assert!(w.app.error().is_some_and(|e| e.contains("is an input and the output")), "{target:?}: {:?}", w.app.error());
    }
    assert_eq!(fs::read(&tmpl).unwrap(), p);
    assert_eq!(fs::read(&sound).unwrap(), a);

    // Symlink target is refused on Unix.
    #[cfg(unix)]
    {
        let sym = dir.path().join("sym.pam");
        std::os::unix::fs::symlink(&film, &sym).unwrap();
        w.press("Dismiss");
        w.press("Create");
        w.app.export_create(sym.clone());
        w.wait_idle();
        assert!(w.app.error().is_some_and(|e| e.contains("not a regular file")), "{:?}", w.app.error());
        assert_eq!(fs::read(&film).unwrap(), v);
    }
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
    const TWO_VIDEOS: &str = "Drop at most one video and one sound.";
    let dir = tempfile::tempdir().unwrap();
    let (film, sound, old) = (file(dir.path(), "v.h264", &video()), file(dir.path(), "a.pcm", &pcm(200)), file(dir.path(), "o.pam", &pamf()));
    let film2 = file(dir.path(), "v2.h264", &video());
    let mut w = Window::new();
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
    w.drop_now(&[&film, &film2]);
    assert!(w.sees(TWO_VIDEOS), "{:?}", w.all());
    w.press("From the video");
    w.press("25");
    assert!(!w.sees(TWO_VIDEOS) && w.count("The video states 29.97") == 2, "{:?}", w.all());
    w.drop_now(&[&film, &film2]);
    assert!(w.sees(TWO_VIDEOS));
    w.press("Remove");
    assert!(!w.sees(TWO_VIDEOS) && w.sees("Choose or drop an H.264 file."));
    w.press("Inspect and extract");
    w.drop_files(&[&old]);
    w.drop_now(&[&old, &sound]);
    assert!(w.sees(ONE_PAMF));
    w.press("stream-0.h264");
    assert!(!w.sees(ONE_PAMF) && w.sees("2 streams, all packs read."));
    w.drop_now(&[&old, &sound]);
    assert!(w.sees(ONE_PAMF));
    w.press("Remove");
    assert!(!w.sees(ONE_PAMF) && w.sees("Open or drop a PAMF."));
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

/// Build a valid synthetic PAMF with `n` streams (1 AVC + `n - 1` LPCM) so tests
/// can exercise many-stream UI layouts at 680x480.
fn multi_stream_pamf(n: usize) -> Vec<u8> {
    assert!((2..=20).contains(&n));
    let mut data = pamf();
    let extra = n - 2;
    let old_ep_off = u32::from_be_bytes(data[0x88 + 8..0x88 + 12].try_into().unwrap()) as usize;
    let ep_count = u32::from_be_bytes(data[0x88 + 12..0x88 + 16].try_into().unwrap()) as usize;
    let ep_bytes = data[old_ep_off..old_ep_off + ep_count * 12].to_vec();
    let new_ep_off = 0x88 + 48 * n;
    let group_size = (2 + 48 * n) as u32;
    let period_size = (0x88 - 0x74 + 48 * n) as u32;
    let seq_size = (0x88 - 0x54 + 48 * n) as u32;
    data[0x50..0x54].copy_from_slice(&seq_size.to_be_bytes());
    data[0x6A..0x6E].copy_from_slice(&(n as u32).to_be_bytes());
    data[0x70..0x74].copy_from_slice(&period_size.to_be_bytes());
    data[0x82..0x86].copy_from_slice(&group_size.to_be_bytes());
    data[0x87] = n as u8;
    // Clone the existing LPCM stream entry with distinct private IDs.
    let lpcm_entry = data[0x88 + 48..0x88 + 96].to_vec();
    for i in 0..extra {
        let off = 0x88 + (2 + i) * 48;
        data[off..off + 48].copy_from_slice(&lpcm_entry);
        data[off + 5] = 0x41 + i as u8;
    }
    data[0x88 + 8..0x88 + 12].copy_from_slice(&(new_ep_off as u32).to_be_bytes());
    data[new_ep_off..new_ep_off + ep_bytes.len()].copy_from_slice(&ep_bytes);
    parse_pamf(&data).expect("valid multi-stream PAMF");
    data
}

#[test]
fn page_is_locked_while_confirming_or_writing() {
    let dir = tempfile::tempdir().unwrap();
    let film = file(dir.path(), "v.h264", &video());
    let sound = file(dir.path(), "a.pcm", &pcm(200));
    let existing = file(dir.path(), "out.pam", b"old");

    let mut w = Window::new();
    w.drop_files(&[&film, &sound]);
    // 1. Page is locked while replace dialog is open.
    w.app.export_create(existing.clone());
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(w.app.has_replace_dialog());
    w.press("From the video");
    assert!(w.rect_of("25").is_none(), "rate combo must stay locked while replace dialog is open");
    assert_eq!(w.app.create.frame_rate(), None);
    w.press("Cancel");
    assert!(!w.app.has_replace_dialog());

    // 2. Hold the background write job on a channel until the click finishes, so the lock
    //    is proven deterministically regardless of CPU speed.
    let fresh = dir.path().join("fresh.pam");
    let (started_tx, started_rx) = std::sync::mpsc::channel();
    let (release_tx, release_rx) = std::sync::mpsc::channel();
    w.app.hold_next_write(move || {
        started_tx.send(()).unwrap();
        release_rx.recv_timeout(Duration::from_secs(10)).unwrap();
    });
    w.app.export_create(fresh.clone());
    started_rx.recv_timeout(Duration::from_secs(10)).unwrap();
    assert!(w.app.is_writing());
    w.press("From the video");
    assert!(w.rect_of("25").is_none(), "rate combo must stay locked while write is in flight");
    assert_eq!(w.app.create.frame_rate(), None, "rate must not change during an active write");
    assert!(w.app.is_writing());
    release_tx.send(()).unwrap();
    w.wait_idle();
    assert_eq!(w.app.create.frame_rate(), None, "rate must remain unchanged after write finishes");
    assert!(w.app.error().is_none(), "{:?}", w.app.error());
    assert!(fresh.is_file(), "output file must be written, never dropped silently");
}

#[test]
fn replace_refuses_file_swapped_while_question_is_open() {
    let dir = tempfile::tempdir().unwrap();
    let film = file(dir.path(), "v.h264", &video());
    let out = file(dir.path(), "out.pam", b"original-old");

    let mut w = Window::new();
    w.drop_files(&[&film]);
    w.app.export_create(out.clone());
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(w.app.has_replace_dialog());

    // Swap out.pam with a brand-new file while the question is open.
    let swapped = file(dir.path(), "swapped.tmp", b"someone-elses-new-file");
    fs::rename(&swapped, &out).unwrap();

    w.press("Replace");
    w.wait_idle();
    assert!(
        w.app.error().is_some_and(|e| e.contains("not the file any more")),
        "must refuse swapped file by identity, got: {:?}",
        w.app.error()
    );
    assert_eq!(fs::read(&out).unwrap(), b"someone-elses-new-file");
}

#[test]
fn pending_write_rejects_input_changed_while_question_is_open() {
    let dir = tempfile::tempdir().unwrap();
    let v1 = video();
    let v2 = Video::default().stream(&pictures(3, 15, false, |_| 3000));
    let f1 = file(dir.path(), "v1.h264", &v1);
    let f2 = file(dir.path(), "v2.h264", &v2);

    let mut w = Window::new();
    w.drop_files(&[&f1]);
    // Open a replace dialog targeting an existing valid H.264 file v2.h264.
    w.app.export_create(f2.clone());
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(w.app.has_replace_dialog());

    // Simulate a background read finishing with v2.h264 becoming the new video input
    // before the user confirms Replace.
    w.app.create.choose_video(f2.clone());
    let start = Instant::now();
    while w.app.create.video().is_reading() {
        assert!(start.elapsed() < Duration::from_secs(10));
        std::thread::sleep(Duration::from_millis(2));
        w.frame(vec![]);
    }
    assert_eq!(w.app.create.video().path(), Some(f2.as_path()));
    assert!(w.app.create.video().ready().is_some());

    w.app.answer_replace(true);
    w.wait_idle();
    assert!(
        w.app.error().is_some_and(|e| e.contains("changed") || e.contains("input")),
        "must refuse when inputs changed while question was open, got: {:?}",
        w.app.error()
    );
    assert_eq!(fs::read(&f2).unwrap(), v2, "new video input v2.h264 must not be overwritten");

    // Same-path reload while a replace dialog is open must also be rejected (Arc::ptr_eq, no ABA).
    w.press("Dismiss");
    let out = file(dir.path(), "same_path_out.pam", b"old-out");
    w.app.export_create(out.clone());
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(w.app.has_replace_dialog());
    w.app.create.choose_video(f2.clone());
    let start = Instant::now();
    while w.app.create.video().is_reading() {
        assert!(start.elapsed() < Duration::from_secs(10));
        std::thread::sleep(Duration::from_millis(2));
        w.frame(vec![]);
    }
    w.app.answer_replace(true);
    w.wait_idle();
    assert!(
        w.app.error().is_some_and(|e| e.contains("changed")),
        "must refuse same-path reload via Arc::ptr_eq, got: {:?}",
        w.app.error()
    );
    assert_eq!(fs::read(&out).unwrap(), b"old-out");
}

#[test]
fn close_on_result_ready_frame_is_cancelled_and_shows_error() {
    let dir = tempfile::tempdir().unwrap();
    let v = video();
    let film = file(dir.path(), "v.h264", &v);
    let target = file(dir.path(), "out.pam", b"old-target");

    let mut w = Window::new();
    w.drop_files(&[&film]);
    w.app.export_create(target.clone());
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(w.app.has_replace_dialog());
    // Swap target with a different regular file so begin_write launches the background job
    // and the worker fails during write_checked (identity mismatch).
    let swapped = file(dir.path(), "swapped-close.bin", b"new-content");
    fs::rename(&swapped, &target).unwrap();
    // Answer Replace directly so we do NOT poll the frame before the worker finishes.
    w.app.answer_replace(true);
    assert!(w.app.is_writing(), "write must run on the background thread");
    // Wait until the worker has finished (result is ready in the channel, unpolled).
    let start = Instant::now();
    while !w.app.has_write_result() {
        assert!(start.elapsed() < Duration::from_secs(10));
        std::thread::sleep(Duration::from_millis(2));
    }
    assert!(w.app.is_writing(), "result must still be unpolled before Close");
    // Now request Close on the very frame the failure result is polled!
    let closes = w.close();
    assert!(!closes, "window must cancel close on the frame a write result arrives");
    assert!(w.app.error().is_some_and(|e| e.contains("not the file any more")), "{:?}", w.app.error());
    assert!(w.sees("Could not write"), "failure banner must be visible: {:?}", w.all());
    assert_eq!(fs::read(&target).unwrap(), b"new-content");
    assert_eq!(fs::read(&film).unwrap(), v);
}

#[test]
fn replace_dialog_scrolls_and_keeps_buttons_visible_at_680x480() {
    let dir = tempfile::tempdir().unwrap();
    let big_pamf = file(dir.path(), "many.pam", &multi_stream_pamf(14));
    let deep_dir = dir
        .path()
        .join("very-long-directory-segment-one")
        .join("very-long-directory-segment-two")
        .join("extracted-streams-output");
    fs::create_dir_all(&deep_dir).unwrap();
    file(&deep_dir, "stream-0.h264", b"old0");
    for i in 1..14 {
        file(&deep_dir, &format!("stream-{i}.pcm"), b"old");
    }

    let bounds = Rect::from_min_size(Pos2::ZERO, egui::vec2(680.0, 480.0));
    let mut w = Window::with_size(egui::vec2(680.0, 480.0));
    w.drop_files(&[&big_pamf]);
    assert_eq!(w.app.tab, Tab::Inspect);
    w.app.export_extract(deep_dir);
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(w.app.has_replace_dialog());
    assert!(w.sees("Replace 14 existing files?"), "dialog title must state count: {:?}", w.all());

    let replace_rect = w.rect_of("Replace").unwrap_or_else(|| panic!("Replace button not visible at 680x480: {:?}", w.all()));
    let cancel_rect = w.rect_of("Cancel").unwrap_or_else(|| panic!("Cancel button not visible at 680x480: {:?}", w.all()));
    assert!(bounds.contains_rect(replace_rect), "Replace rect {replace_rect:?} outside 680x480");
    assert!(bounds.contains_rect(cancel_rect), "Cancel rect {cancel_rect:?} outside 680x480");
    w.press("Cancel");
    assert!(!w.app.has_replace_dialog());
}

#[test]
fn escape_cancels_replace_dialog_and_default_pam_extension() {
    let dir = tempfile::tempdir().unwrap();
    let film = file(dir.path(), "v.h264", &video());
    let existing = file(dir.path(), "clip.pam", b"old-clip");

    let mut w = Window::new();
    w.drop_files(&[&film]);
    // Name without extension gets .pam before checking -> asks to replace clip.pam!
    w.app.export_create(dir.path().join("clip"));
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(w.app.has_replace_dialog() && w.sees("clip.pam"), "{:?}", w.all());

    // Escape cancels the replace dialog and leaves the file untouched.
    w.key(Key::Escape);
    assert!(!w.app.has_replace_dialog(), "Escape must cancel the replace dialog");
    assert_eq!(fs::read(&existing).unwrap(), b"old-clip");

    // Fresh name without extension writes fresh.pam, not fresh.
    w.app.export_create(dir.path().join("fresh"));
    w.wait_idle();
    assert!(w.app.error().is_none(), "{:?}", w.app.error());
    assert!(dir.path().join("fresh.pam").is_file());
    assert!(!dir.path().join("fresh").exists());

    // Folder spelling is still refused as a folder, not turned into new/.pam.
    w.app.export_create(dir.path().join("new/"));
    w.wait_idle();
    assert!(w.app.error().is_some_and(|e| e.contains("names a folder")), "{:?}", w.app.error());
}

#[test]
fn new_write_try_clears_previous_error_in_status_bar() {
    let dir = tempfile::tempdir().unwrap();
    let film = file(dir.path(), "v.h264", &video());

    let mut w = Window::new();
    w.drop_files(&[&film]);
    // First try fails (target is the input).
    w.app.export_create(film.clone());
    w.wait_idle();
    assert!(w.app.error().is_some());
    assert!(w.sees("Could not write"), "{:?}", w.all());

    // Starting a new try clears the old error immediately so status shows Making/Writing
    // while the job is held in flight.
    let fresh = dir.path().join("fresh.pam");
    let (started_tx, started_rx) = std::sync::mpsc::channel();
    let (release_tx, release_rx) = std::sync::mpsc::channel();
    w.app.hold_next_write(move || {
        started_tx.send(()).unwrap();
        release_rx.recv_timeout(Duration::from_secs(10)).unwrap();
    });
    w.app.export_create(fresh.clone());
    started_rx.recv_timeout(Duration::from_secs(10)).unwrap();
    assert!(w.app.error().is_none(), "new try must clear previous error immediately");
    assert!(w.app.is_writing());
    w.frame(vec![]);
    assert!(!w.sees("Could not write"), "old error banner must not stay while next try runs");
    assert!(w.sees("Making fresh.pam..."), "status bar must show Making while job runs: {:?}", w.all());
    release_tx.send(()).unwrap();
    w.wait_idle();
    assert!(w.app.error().is_none(), "{:?}", w.app.error());
    assert!(fresh.is_file());
}

fn project_file_in(dir: &Path, name: &str, settings: &str) -> PathBuf {
    let text = format!(r#"{{ "project":"pamf", "version":1, "video":"film.h264", "output":"out/clip.pam"{settings} }}"#);
    file(dir, name, text.as_bytes())
}

#[test]
fn a_project_opens_from_another_tab_and_clean_save_preserves_the_document() {
    let dir = tempfile::tempdir().unwrap();
    let film = file(dir.path(), "film.h264", &video());
    let project = project_file_in(dir.path(), "movie.PAMFPROJ", r#", "frame_rate":"30000/1001", "mux_rate":120000"#);
    let old = fs::read(&project).unwrap();
    let mut w = Window::new();
    w.app.tab = Tab::Inspect;
    w.drop_files(&[&project]);
    assert_eq!(w.app.tab, Tab::Create);
    assert_eq!(w.app.create.video().path(), Some(film.as_path()));
    assert!(w.sees("movie.PAMFPROJ") && !w.sees("(unsaved)"), "{:?}", w.all());
    w.press("Save project");
    assert!(!w.sees("Replace this project?"));
    assert_eq!(fs::read(project).unwrap(), old);
    w.press("Create PAMF");
    w.wait_idle();
    assert_eq!(fs::read(dir.path().join("out/clip.pam")).unwrap(),
               create_pamf(&video(), None, &CreateOptions::default()).unwrap());
}

#[test]
fn an_unknown_rate_is_visible_and_cannot_be_silently_dropped() {
    let dir = tempfile::tempdir().unwrap();
    file(dir.path(), "film.h264", &video());
    let project = project_file_in(dir.path(), "later.pamfproj", r#", "frame_rate":"future", "mux_rate":4294967295"#);
    let mut w = Window::new();
    w.drop_files(&[&project]);
    assert!(w.sees("future") && w.sees("4294967295"), "{:?}", w.all());
    assert!(!w.app.create.is_ready());
    w.drop_files(&[&file(dir.path(), "voice.pcm", &pcm(200))]);
    w.press("Save project");
    let saved = project_file::PamfProject::read(&project).unwrap();
    assert_eq!(saved.frame_rate.as_deref(), Some("future"));
    assert_eq!(saved.mux_rate, Some(u32::MAX));
    assert_eq!(saved.sound.as_deref(), Some("voice.pcm"));
    w.press("Use default");
    w.press("future");
    w.press("From the video");
    w.press("Save project");
    let saved = project_file::PamfProject::read(&project).unwrap();
    assert_eq!((saved.frame_rate, saved.mux_rate), (None, None));
    assert!(w.app.create.is_ready());
}

#[test]
fn unsaved_project_asks_before_open_and_close_and_keeps_work_on_bad_input() {
    let dir = tempfile::tempdir().unwrap();
    let film = file(dir.path(), "film.h264", &video());
    let first = project_file_in(dir.path(), "first.pamfproj", "");
    let second = project_file_in(dir.path(), "second.pamfproj", "");
    let mut w = Window::new();
    w.drop_files(&[&first]);
    w.app.create.set_mux_rate(pamftool::DEFAULT_MUX_RATE);
    w.drop_files(&[&second]);
    assert!(w.sees("Open another project?"));
    w.key(Key::Escape);
    assert!(w.sees("first.pamfproj") && w.sees("(unsaved)"));
    assert!(!w.close());
    w.press("Cancel");
    let broken = file(dir.path(), "missing.pamfproj", &fs::read(&second).unwrap());
    fs::rename(&film, dir.path().join("away")).unwrap();
    w.drop_files(&[&broken]);
    w.press("Discard and open");
    w.wait_idle();
    assert!(w.sees("first.pamfproj") && w.sees("(unsaved)") && w.sees("film.h264"), "{:?}", w.all());
    fs::rename(dir.path().join("away"), &film).unwrap();
    w.drop_files(&[&second]);
    w.press("Discard and open");
    w.wait_idle();
    assert!(w.sees("second.pamfproj") && !w.sees("(unsaved)"));
}

#[test]
fn save_distinguishes_a_changed_project_and_rechecks_the_answer() {
    let dir = tempfile::tempdir().unwrap();
    file(dir.path(), "film.h264", &video());
    let path = project_file_in(dir.path(), "demo.pamfproj", "");
    let mut w = Window::new();
    w.drop_files(&[&path]);
    w.app.create.set_mux_rate(90_000);
    w.press("Save project");
    assert!(!w.sees("Replace this project?"));
    assert_eq!(project_file::PamfProject::read(&path).unwrap().mux_rate, Some(90_000));
    fs::write(&path, b"changed").unwrap();
    w.app.create.set_mux_rate(70_000);
    w.press("Save project");
    assert!(w.sees("has changed on the disk since you opened it."));
    assert!(!w.close());
    w.press("Cancel");
    assert_eq!(fs::read(&path).unwrap(), b"changed");
    w.press("Save project");
    fs::rename(&path, dir.path().join("away")).unwrap();
    fs::write(&path, b"third").unwrap();
    w.press("Replace");
    assert_eq!(fs::read(&path).unwrap(), b"third");
    assert!(w.app.error().is_some());
    w.press("Save project");
    w.press("Replace");
    assert_eq!(project_file::PamfProject::read(&path).unwrap().mux_rate, Some(70_000));
    fs::remove_file(&path).unwrap();
    w.press("Save project");
    assert_eq!(project_file::PamfProject::read(&path).unwrap().mux_rate, Some(70_000));
}

#[test]
fn project_inputs_and_document_are_protected_when_creating() {
    let dir = tempfile::tempdir().unwrap();
    let video = file(dir.path(), "film.h264", &video());
    let project = project_file_in(dir.path(), "movie.pamfproj", "");
    let old = fs::read(&project).unwrap();
    let mut w = Window::new();
    w.drop_files(&[&project]);
    assert!(w.app.create.is_ready());
    for path in [&project, &video] {
        let alias = path.with_extension("pam");
        fs::hard_link(path, &alias).unwrap();
        w.app.export_create(alias);
        w.wait_idle();
        assert!(w.app.error().is_some() && !w.app.has_replace_dialog());
    }
    assert_eq!(fs::read(project).unwrap(), old);
}

#[test]
fn saved_project_build_matches_create() {
    let program = std::env::var_os("PS3DK_TEST_PROGRAM_DIR").map(|dir| {
        assert!(!dir.is_empty());
        let path = PathBuf::from(dir).join(format!("pamftool{}", std::env::consts::EXE_SUFFIX));
        assert!(path.is_file(), "missing {}", path.display());
        path
    });
    if program.is_none() {
        eprintln!("PS3DK_TEST_PROGRAM_DIR is unset. Comparing with the library only. The program was not run.");
    }
    for bits in 0..8 {
        let dir = tempfile::tempdir().unwrap();
        let folder = dir.path().join("my projects");
        fs::create_dir(&folder).unwrap();
        let data = video();
        file(&folder, "film.h264", &data);
        let next = file(dir.path(), "my film ä.h264", &data);
        let audio = pcm(200);
        let sound = file(dir.path(), "voice.pcm", &audio);
        let path = project_file_in(&folder, "clip.pamfproj", "");
        let mut w = Window::new();
        w.drop_files(&[&path]);
        w.drop_files(&[&next]);
        if bits & 1 != 0 {
            w.drop_files(&[&sound]);
        }
        let fps = (bits & 2 != 0).then_some("29.97");
        let mux = (bits & 4 != 0).then_some(80_000);
        if let Some(name) = fps {
            w.app.create.set_frame_rate(FrameRate::from_name(name));
        }
        if let Some(value) = mux {
            w.app.create.set_mux_rate(value);
        }
        w.press("Save project");
        w.wait_idle();
        assert!(!w.sees("(unsaved)") && !w.app.has_replace_dialog(), "{:?}", w.all());
        let saved = project_file::PamfProject::read(&path).unwrap();
        assert_eq!(saved.video, "../my film ä.h264");
        assert_eq!(saved.sound.as_deref(), (bits & 1 != 0).then_some("../voice.pcm"));
        assert_eq!((saved.frame_rate.as_deref(), saved.mux_rate), (fps, mux));
        let bytes = fs::read(&path).unwrap();
        w.drop_files(&[&path]);
        w.press("Save project");
        assert_eq!(fs::read(&path).unwrap(), bytes);
        w.press("Create PAMF");
        w.wait_idle();
        assert_eq!(w.app.error(), None);
        let actual = fs::read(folder.join("out/clip.pam")).unwrap();
        let options = CreateOptions { frame_rate: fps.and_then(FrameRate::from_name), mux_rate: mux.unwrap_or(pamftool::DEFAULT_MUX_RATE) };
        assert_eq!(actual, create_pamf(&data, (bits & 1 != 0).then_some(audio.as_slice()), &options).unwrap());
        if let Some(program) = &program {
            let result = std::process::Command::new(program).current_dir(dir.path())
                .args(["build", "--out-dir", "control"]).arg(&path).output().unwrap();
            assert!(result.status.success(), "case {bits}: {}", String::from_utf8_lossy(&result.stderr));
            assert_eq!(fs::read(dir.path().join("control/out/clip.pam")).unwrap(), actual, "case {bits}");
        }
    }
}

#[test]
fn saving_as_protects_the_project_the_media_and_their_links() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::new();
    let film = file(dir.path(), "film.h264", &video());
    let voice = file(dir.path(), "voice.pcm", &pcm(200));
    w.drop_files(&[&film, &voice]);
    let first = dir.path().join("first.pamfproj");
    w.app.save_project_as(dir.path().join("first"));
    assert_eq!(w.app.project_path(), Some(first.as_path()));
    assert!(!w.app.project_changed());
    assert_eq!(project_file::PamfProject::read(&first).unwrap().output, "film.pam");
    for (i, source) in [&first, &film, &voice].into_iter().enumerate() {
        let old = fs::read(source).unwrap();
        let link = dir.path().join(format!("link{i}.pamfproj"));
        fs::hard_link(source, &link).unwrap();
        w.app.save_project_as(link.clone());
        assert!(w.app.error().is_some());
        assert_eq!(fs::read(source).unwrap(), old);
        assert_eq!(fs::read(link).unwrap(), old);
    }
    let other = file(dir.path(), "old.PAMFPROJ", b"someone else's project");
    w.app.save_project_as(other.clone());
    w.frame(vec![]);
    w.frame(vec![]);
    assert!(w.sees("Replace this project?"));
    w.key(Key::Escape);
    assert_eq!(fs::read(&other).unwrap(), b"someone else's project");
    assert_eq!(w.app.project_path(), Some(first.as_path()));
    w.app.save_project_as(other.clone());
    w.frame(vec![]);
    w.frame(vec![]);
    w.press("Replace");
    assert_eq!(w.app.project_path(), Some(other.as_path()));
    assert_eq!(project_file::PamfProject::read(&first).unwrap(), project_file::PamfProject::read(&other).unwrap());
}

#[test]
fn explicit_default_is_saved_until_the_user_clears_it() {
    let dir = tempfile::tempdir().unwrap();
    let mut w = Window::new();
    file(dir.path(), "film.h264", &video());
    let path = project_file_in(dir.path(), "rate.pamfproj", r#", "frame_rate":"30000/1001""#);
    w.drop_files(&[&path]);
    w.press(&pamftool::DEFAULT_MUX_RATE.to_string());
    w.frame(vec![Event::Text(pamftool::DEFAULT_MUX_RATE.to_string())]);
    w.key(Key::Enter);
    assert!(w.app.project_changed(), "{:?}", w.all());
    w.press("Save project");
    let saved = project_file::PamfProject::read(&path).unwrap();
    assert_eq!(saved.mux_rate, Some(pamftool::DEFAULT_MUX_RATE));
    assert_eq!(saved.frame_rate.as_deref(), Some("30000/1001"));
    w.press("Use default");
    w.press("Save project");
    assert_eq!(project_file::PamfProject::read(&path).unwrap().mux_rate, None);
}

#[test]
fn removing_the_sound_keeps_the_original_input_safe_until_the_project_is_saved() {
    let dir = tempfile::tempdir().unwrap();
    file(dir.path(), "film.h264", &video());
    let sound = file(dir.path(), "voice.pcm", &pcm(200));
    let path = project_file_in(dir.path(), "movie.pamfproj", r#", "sound":"voice.pcm", "mux_rate":120000"#);
    let mut w = Window::new();
    w.drop_files(&[&path]);
    w.press_nth("Remove", 1);
    assert!(w.app.project_changed());
    let alias = dir.path().join("sound.pam");
    fs::hard_link(&sound, &alias).unwrap();
    w.app.export_create(alias);
    w.wait_idle();
    assert!(w.app.error().is_some() && !w.app.has_replace_dialog());
    assert_eq!(fs::read(&sound).unwrap(), pcm(200));
    w.press("Save project");
    let saved = project_file::PamfProject::read(&path).unwrap();
    assert_eq!(saved.sound, None);
    assert_eq!(saved.mux_rate, Some(120_000));
    assert!(!w.app.project_changed());
}

#[test]
fn a_project_drop_is_atomic_and_a_folder_cannot_be_a_save_name() {
    let dir = tempfile::tempdir().unwrap();
    let film = file(dir.path(), "film.h264", &video());
    let path = project_file_in(dir.path(), "movie.pamfproj", "");
    let mut w = Window::new();
    w.drop_files(&[&path, &film]);
    assert!(w.app.project_path().is_none() && w.app.create.video().path().is_none());
    w.drop_files(&[&film]);
    let folder = dir.path().join("sub");
    fs::create_dir(&folder).unwrap();
    w.app.save_project_as(folder.join(""));
    assert!(w.app.error().is_some());
    assert!(w.app.project_path().is_none());
    assert!(fs::read_dir(folder).unwrap().next().is_none());
}

#[test]
fn changing_only_the_rate_keeps_the_project_path_spellings() {
    let dir = tempfile::tempdir().unwrap();
    file(dir.path(), "film.h264", &video());
    file(dir.path(), "voice.pcm", &pcm(200));
    let project = file(dir.path(), "same.pamfproj", br#"{
        "project":"pamf","version":1,"video":"./film.h264","sound":"./voice.pcm","output":"./out/clip.pam"
    }"#);
    let mut w = Window::new();
    w.drop_files(&[&project]);
    w.app.create.set_mux_rate(90_000);
    w.press("Save project");
    assert_eq!(w.app.error(), None);
    let saved = project_file::PamfProject::read(&project).unwrap();
    assert_eq!(saved.mux_rate, Some(90_000));
    assert_eq!(saved.video, "./film.h264");
    assert_eq!(saved.sound.as_deref(), Some("./voice.pcm"));
    assert_eq!(saved.output, "./out/clip.pam");
    assert!(!w.app.project_changed());
}

#[test]
fn creating_cannot_take_the_name_of_a_missing_open_project() {
    let dir = tempfile::tempdir().unwrap();
    file(dir.path(), "film.h264", &video());
    let project = project_file_in(dir.path(), "movie.pamfproj", "");
    let mut w = Window::new();
    w.drop_files(&[&project]);
    fs::remove_file(&project).unwrap();
    w.app.export_create(project.clone());
    w.wait_idle();
    assert!(w.app.error().is_some());
    assert!(!project.exists());
}

#[test]
fn escape_cancels_a_typed_mux_rate_without_adding_an_entry() {
    let dir = tempfile::tempdir().unwrap();
    file(dir.path(), "film.h264", &video());
    let path = project_file_in(dir.path(), "rate.pamfproj", "");
    let before = fs::read(&path).unwrap();
    let mut w = Window::new();
    w.drop_files(&[&path]);
    for typed in [pamftool::DEFAULT_MUX_RATE.to_string(), "70000".into()] {
        w.press(&pamftool::DEFAULT_MUX_RATE.to_string());
        w.frame(vec![Event::Text(typed)]);
        assert!(!w.app.project_changed());
        w.key(Key::Escape);
        assert!(!w.app.project_changed(), "{:?}", w.all());
        assert_eq!(w.app.create.mux_rate(), pamftool::DEFAULT_MUX_RATE);
        w.press("Save project");
        assert_eq!(fs::read(&path).unwrap(), before);
    }
    // Enter alone or with a value the widget cannot parse also leaves it absent.
    for text in ["", "not a number"] {
        w.press(&pamftool::DEFAULT_MUX_RATE.to_string());
        if !text.is_empty() {
            w.frame(vec![Event::Text(text.into())]);
        }
        w.key(Key::Enter);
        assert!(!w.app.project_changed(), "{:?}", w.all());
    }
}
