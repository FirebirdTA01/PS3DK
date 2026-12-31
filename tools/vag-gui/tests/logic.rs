//! Tests of everything behind the window, on generated sounds and without a
//! sound device.

use std::cell::RefCell;
use std::fs;
use std::io;
use std::path::{Path, PathBuf};
use std::rc::Rc;
use std::sync::Arc;
use std::time::{Duration, Instant};

use ps3dk_ui::wave::LoopEdge;
use sound_edit::Effect;
use vag_gui::audio::{Output, Playing, Progress, Renderer, Source};
use vag_gui::audio::MAX_RATE;
use vag_gui::export::{check_wav, existing, output_paths, write_files, write_files_with, write_synced};
use vag_gui::model::{Format, Level, Mode, Model};
use vag_gui::sound::{check_loop, check_name, LoopField, Sound};
use vagconv::{decode_vag, encode_vag_channel, vag_info, write_wav, VagPlayer};

fn tone(len: usize, step: f64) -> Vec<i16> {
    (0..len).map(|i| (12_000.0 * (i as f64 * step).sin()) as i16).collect()
}

/// A WAV file: 100 blocks and 10 samples.
fn wav(channels: usize) -> Vec<u8> {
    let sides = [tone(2810, 0.11), tone(2810, 0.17)];
    let samples: Vec<i16> = (0..2810).flat_map(|i| (0..channels).map(|c| sides[c][i]).collect::<Vec<_>>()).collect();
    write_wav(&samples, channels as u16, 22_050).unwrap()
}

struct NoDevice;
impl Output for NoDevice {
    fn start(&self, _: Source, _: u32) -> Result<Playing, String> {
        Err("no sound device".into())
    }
}

/// Keeps the first samples of everything that is played.
#[derive(Clone, Default)]
struct Recorder(Rc<RefCell<Vec<Vec<i16>>>>);
impl Output for Recorder {
    fn start(&self, source: Source, rate: u32) -> Result<Playing, String> {
        let progress = Arc::new(Progress::default());
        let mut buffer = vec![0.0; 2 * 6000];
        Renderer::new(source, rate, rate, progress.clone())?.render(&mut buffer, 2);
        self.0.borrow_mut().push(buffer.iter().map(|s| (s * 32768.0) as i16).collect());
        Ok(Playing::silent(progress))
    }
}

fn open(dir: &Path, name: &str, bytes: &[u8], output: impl Output + 'static) -> Model {
    let path = dir.join(name);
    fs::write(&path, bytes).unwrap();
    let mut model = Model::new(Box::new(output));
    model.open(&path);
    assert_eq!(model.status.0, Level::Good, "{}", model.status.1);
    model
}

fn wait(model: &mut Model) {
    let start = Instant::now();
    while model.is_busy() {
        assert!(start.elapsed() < Duration::from_secs(20));
        std::thread::sleep(Duration::from_millis(2));
        model.poll();
    }
}

fn names(dir: &Path) -> Vec<String> {
    let mut names: Vec<String> = fs::read_dir(dir).unwrap().map(|e| e.unwrap().file_name().into_string().unwrap()).collect();
    names.sort();
    names
}

// ---- opening ---------------------------------------------------------------

#[test]
fn files_are_known_by_their_content() {
    let s = Sound::from_bytes(Path::new("x.vag"), wav(2)).unwrap();
    assert_eq!((s.channels.len(), s.len(), s.rate, s.vag.is_none()), (2, 2810, 22_050, true));
    assert_eq!(s.channels[1], tone(2810, 0.17));
    let vag = encode_vag_channel(&tone(2800, 0.11), 32_000, "bell", Some((280, 2800))).unwrap();
    let s = Sound::from_bytes(Path::new("x.wav"), vag).unwrap();
    assert_eq!((s.channels.len(), s.len(), s.rate), (1, 2800, 32_000));
    let vag = s.vag.unwrap();
    assert_eq!((vag.name.as_str(), vag.loop_range), ("bell", Some((280, 2800))));
    for (bytes, want) in [
        (b"OggS".to_vec(), "neither"),
        (vec![], "neither"),
        (write_wav(&[], 1, 44_100).unwrap(), "no samples"),
        (wav(1)[..100].to_vec(), ""),
        (b"VAGp".to_vec(), "truncated"),
    ] {
        let e = Sound::from_bytes(Path::new("x"), bytes).unwrap_err();
        assert!(e.contains(want), "{e}");
    }
}

#[test]
fn a_file_that_cannot_be_opened_leaves_the_open_one() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(1), NoDevice);
    model.loop_on = true;
    fs::write(dir.path().join("bad.wav"), b"nothing").unwrap();
    model.open(&dir.path().join("bad.wav"));
    assert_eq!(model.status.0, Level::Bad);
    assert!(model.loop_on && model.sound.as_ref().unwrap().path.ends_with("a.wav"));
}

// ---- checks ----------------------------------------------------------------

#[test]
fn wrong_loops_name_the_valid_values_beside_them() {
    use LoopField::{End, Start};
    // 2810 samples: 100 blocks, the last possible end is 2800.
    assert_eq!(check_loop("0", "2800", 2810), Ok((0, 2800)));
    assert_eq!(check_loop(" 28 ", "56", 2810), Ok((28, 56)));
    let cases: [(&str, &str, LoopField, &[u64]); 17] = [
        // A start goes with the typed end.
        ("27", "28", Start, &[0]),
        ("100", "56", Start, &[28]),
        ("99999", "56", Start, &[28]),
        // With a wrong end, it only has to be in the sound.
        ("27", "29", Start, &[0, 28]),
        ("30", "2800", Start, &[28, 56]),
        ("1", "2800", Start, &[0, 28]),
        ("2799", "2800", Start, &[2772]),
        ("99999", "2800", Start, &[2772]),
        ("2800", "2800", Start, &[2772]),
        ("0", "100", End, &[84, 112]),
        ("56", "60", End, &[84]),
        ("0", "2810", End, &[2800]),
        ("0", "2828", End, &[2800]),
        ("56", "56", End, &[84]),
        ("56", "28", End, &[84]),
        ("", "28", Start, &[]),
        ("0", "-28", End, &[]),
    ];
    for (start, end, field, near) in cases {
        let e = check_loop(start, end, 2810).unwrap_err();
        assert_eq!((e.field, e.nearest.as_slice()), (field, near), "{start}:{end} {}", e.message);
        // What is offered is accepted.
        for n in near.iter().map(u64::to_string) {
            let fixed = if field == Start { check_loop(&n, end, 2810) } else { check_loop(start, &n, 2810) };
            // A second field that is wrong by itself is named next.
            let good = fixed.as_ref().map_or_else(|e| e.field == End && end == "29", |_| true);
            assert!(good, "{n} for {start}:{end}: {fixed:?}");
        }
    }
    let huge = u64::MAX.to_string();
    assert!(check_loop(&huge, "28", 2810).is_err() && check_loop("0", &huge, 2810).is_err());
    assert!(check_loop("0", "28", 27).unwrap_err().message.contains("at least one block"));
}

#[test]
fn a_name_is_refused_and_not_cut() {
    assert!(check_name("sixteen_letters_").is_ok() && check_name("").is_ok());
    assert!(check_name("seventeen_letters").unwrap_err().contains("17 bytes"));
    // Nine characters of two bytes each.
    assert!(check_name("äääääääää").is_err());
    assert!(check_name("a\nb").is_err());
}

#[test]
fn output_names() {
    let p = |stem, channels| output_paths(Path::new("d"), stem, "vag", channels);
    assert_eq!(p("a.b", 1).unwrap(), [Path::new("d").join("a.b.vag")]);
    assert_eq!(p("a.b", 2).unwrap(), [Path::new("d").join("a.b_L.vag"), Path::new("d").join("a.b_R.vag")]);
    for bad in ["", "  ", "a/b", "..\\a", "a:b", "a*"] {
        assert!(p(bad, 1).is_err(), "{bad:?}");
    }
}

// ---- preview ---------------------------------------------------------------

fn render(source: Source, rate: u32, device: u32, frames: usize, width: usize) -> (Vec<f32>, Arc<Progress>) {
    let progress = Arc::new(Progress::default());
    let mut out = vec![9.0; frames * width];
    Renderer::new(source, rate, device, progress.clone()).unwrap().render(&mut out, width);
    (out, progress)
}

#[test]
fn the_same_rate_gives_every_sample_unchanged() {
    let (left, right) = (tone(500, 0.1), tone(500, 0.3));
    let (out, progress) = render(Source::pcm(Arc::new(vec![left.clone(), right.clone()])), 44_100, 44_100, 500, 3);
    for (i, f) in out.chunks(3).enumerate() {
        assert_eq!((f[0] * 32768.0, f[1] * 32768.0, f[2]), (f32::from(left[i]), f32::from(right[i]), 0.0));
    }
    assert!(progress.is_finished());
    // Mono goes to both sides; a device with one channel gets the middle.
    let (out, _) = render(Source::pcm(Arc::new(vec![left.clone()])), 8000, 8000, 10, 2);
    assert!(out.chunks(2).all(|f| f[0] == f[1]));
    let (out, _) = render(Source::pcm(Arc::new(vec![vec![100; 9], vec![300; 9]])), 8000, 8000, 5, 1);
    assert!(out.iter().all(|&s| s == 200.0 / 32768.0));
}

#[test]
fn another_device_rate_keeps_the_length_and_the_line() {
    let ramp: Vec<i16> = (0..1000).map(|i| i * 30).collect();
    let (out, progress) = render(Source::pcm(Arc::new(vec![ramp.clone()])), 22_050, 48_000, 2100, 2);
    for (i, f) in out.chunks(2).enumerate() {
        let want = i as f64 * 22_050.0 / 48_000.0 * 30.0;
        assert!((f64::from(f[0]) * 32768.0 - want).abs() < 0.1, "frame {i}");
    }
    assert!(!progress.is_finished());
    let (out, progress) = render(Source::pcm(Arc::new(vec![ramp])), 22_050, 48_000, 2300, 2);
    assert!(progress.is_finished() && out[2 * 2200..].iter().all(|&s| s == 0.0));
}

#[test]
fn the_loop_preview_starts_late_but_with_the_right_history() {
    let file = encode_vag_channel(&tone(2810, 0.11), 22_050, "", Some((280, 2800))).unwrap();
    let whole: Vec<i16> = VagPlayer::new(&file).unwrap().take(300).flatten().collect();
    let (out, progress) = render(Source::vag(&[file], 2000).unwrap(), 22_050, 22_050, 4000, 2);
    let played: Vec<i16> = out.chunks(2).map(|f| (f[0] * 32768.0) as i16).collect();
    // Sample 2000 is in block 71, which starts at 1988.
    assert_eq!(played, whole[1988..5988]);
    assert!(!progress.is_finished());
    // 4000 frames on: 812 to the end, once around (2520), 668 into the loop;
    // two more are already read.
    assert_eq!(progress.position(), 280 + 668 + 2);
    assert_eq!(progress.start(), 1988);
}

#[test]
fn a_preview_knows_its_place_before_the_first_buffer() {
    let sound = Arc::new(vec![tone(2810, 0.11)]);
    let progress = Arc::new(Progress::default());
    let mut renderer = Renderer::new(Source::pcm_part(sound, 1000..2000), 22_050, 22_050, progress.clone()).unwrap();
    assert_eq!((progress.start(), progress.position()), (1000, 1000));
    renderer.render(&mut [0.0; 2 * 514], 2);
    assert_eq!((progress.start(), progress.position()), (1000, 1516));
}

#[test]
fn the_model_plays_what_it_would_export() {
    let dir = tempfile::tempdir().unwrap();
    let recorder = Recorder::default();
    let mut model = open(dir.path(), "a.wav", &wav(2), recorder.clone());
    model.play(Mode::Source);
    model.loop_on = true;
    model.loop_start = "280".into();
    model.play(Mode::Encoded);
    wait(&mut model);
    assert_eq!(model.playing().unwrap().0, Mode::Encoded);
    model.export();
    wait(&mut model);
    let files = ["a_L.vag", "a_R.vag"].map(|n| fs::read(dir.path().join(n)).unwrap());
    let sides = files.map(|f| VagPlayer::new(&f).unwrap().take(300).flatten().collect::<Vec<i16>>());
    let want: Vec<i16> = (0..6000).flat_map(|i| [sides[0][i], sides[1][i]]).collect();
    let played = recorder.0.borrow();
    assert_eq!(played[1], want);
    assert_eq!(played[0][..200], (0..100).flat_map(|i| [tone(100, 0.11)[i], tone(100, 0.17)[i]]).collect::<Vec<_>>());
}

#[test]
fn the_selection_plays_sample_by_sample() {
    let dir = tempfile::tempdir().unwrap();
    let recorder = Recorder::default();
    let mut model = open(dir.path(), "a.wav", &wav(2), recorder.clone());
    model.selection = 100..1300;
    model.play(Mode::Selection);
    assert_eq!(model.status.1, "Playing samples 100 to 1300");
    model.selection = 2000..2000;
    model.play(Mode::Selection);
    assert_eq!(model.status.1, "Playing from sample 2000");
    model.selection = 2810..2810;
    model.play(Mode::Selection);
    assert!(model.status.0 == Level::Bad && model.playing().is_none());
    let (left, right) = (tone(2810, 0.11), tone(2810, 0.17));
    let played = recorder.0.borrow();
    assert_eq!(played.len(), 2);
    for (played, part) in played.iter().zip([100..1300, 2000..2810]) {
        let want: Vec<i16> = part.flat_map(|i| [left[i], right[i]]).collect();
        assert_eq!(played[..want.len()], want);
        assert!(played[want.len()..].iter().all(|&s| s == 0), "nothing behind the selection");
    }
}

#[test]
fn a_part_of_a_vag_file_plays_decoded() {
    let dir = tempfile::tempdir().unwrap();
    let file = encode_vag_channel(&tone(2810, 0.11), 22_050, "", Some((280, 2800))).unwrap();
    let decoded = decode_vag(&file).unwrap().0;
    let recorder = Recorder::default();
    let mut model = open(dir.path(), "a.vag", &file, recorder.clone());
    model.selection = 50..90;
    model.play(Mode::Selection);
    let want: Vec<i16> = decoded[50..90].iter().flat_map(|&s| [s, s]).collect();
    assert_eq!(recorder.0.borrow()[0][..80], want);
}

#[test]
fn one_key_plays_and_stops() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(1), Recorder::default());
    model.play_or_stop();
    assert_eq!(model.playing().unwrap().0, Mode::Selection);
    model.play_or_stop();
    assert!(model.playing().is_none());
    // An export is not a preview: the key leaves it and its message alone.
    model.export();
    assert!(model.is_exporting());
    let status = model.status.clone();
    model.play_or_stop();
    assert!(model.is_exporting() && model.status == status);
    wait(&mut model);
    assert!(dir.path().join("a.vag").exists());
}

#[test]
fn a_dragged_loop_end_goes_to_the_next_block() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(1), NoDevice);
    model.move_loop(LoopEdge::End, 280);
    assert_eq!(model.loop_end, "2800", "the loop is off");
    model.loop_on = true;
    let mut drag = |edge, to| {
        model.move_loop(edge, to);
        model.loop_range().unwrap().unwrap()
    };
    assert_eq!(drag(LoopEdge::Start, 293), (280, 2800));
    assert_eq!(drag(LoopEdge::Start, 294), (308, 2800));
    assert_eq!(drag(LoopEdge::End, 1000), (308, 1008));
    assert_eq!(drag(LoopEdge::End, 0), (308, 336));
    assert_eq!(drag(LoopEdge::Start, 2810), (308, 336));
    assert_eq!(drag(LoopEdge::End, 2810), (308, 2800));
    assert_eq!(drag(LoopEdge::Start, 0), (0, 2800));
    // The nearest border can be behind the last whole block.
    let mut longer = open(dir.path(), "c.wav", &write_wav(&tone(2820, 0.1), 1, 22_050).unwrap(), NoDevice);
    longer.loop_on = true;
    longer.move_loop(LoopEdge::End, 2820);
    assert_eq!(longer.loop_range().unwrap(), Some((0, 2800)));
    // The loop of an unedited VAG file moves too.
    let file = encode_vag_channel(&tone(2810, 0.11), 22_050, "", Some((280, 2800))).unwrap();
    let mut model = open(dir.path(), "b.vag", &file, NoDevice);
    model.move_loop(LoopEdge::Start, 0);
    assert_eq!(model.loop_range().unwrap(), Some((0, 2800)));
}

#[test]
fn a_new_play_request_replaces_a_waiting_one() {
    let dir = tempfile::tempdir().unwrap();
    let recorder = Recorder::default();
    let mut model = open(dir.path(), "a.wav", &wav(1), recorder.clone());
    model.play(Mode::Encoded);
    model.play(Mode::Source);
    assert!(!model.is_busy());
    std::thread::sleep(Duration::from_millis(200));
    model.poll();
    assert_eq!((model.playing().unwrap().0, recorder.0.borrow().len()), (Mode::Source, 1));
    model.play(Mode::Encoded);
    model.stop();
    assert!(!model.is_busy() && model.playing().is_none());
}

#[test]
fn the_preview_has_bounds() {
    let progress = || Arc::new(Progress::default());
    let file = |rate| encode_vag_channel(&tone(28, 0.1), rate, "", Some((0, 28))).unwrap();
    // The decoder reads every rate; only the preview has a limit.
    assert_eq!(decode_vag(&file(u32::MAX)).unwrap().1, u32::MAX);
    let start = |rate| Renderer::new(Source::vag(&[file(rate)], 0).unwrap(), rate, 48_000, progress()).map(|_| ());
    assert!(start(MAX_RATE).is_ok());
    assert!(start(MAX_RATE + 1).unwrap_err().contains("too high") && start(u32::MAX).is_err());
    assert!(Source::vag(&[file(8000)], 28).is_ok());
    assert!(Source::vag(&[file(8000)], 29).err().unwrap().contains("behind the end"));
    assert!(Source::vag(&[file(8000)], usize::MAX).is_err());
}

#[test]
fn a_loop_preview_needs_a_valid_loop() {
    let dir = tempfile::tempdir().unwrap();
    let recorder = Recorder::default();
    let mut model = open(dir.path(), "a.wav", &wav(1), recorder.clone());
    model.play(Mode::Loop);
    wait(&mut model);
    assert_eq!(model.status, (Level::Bad, "the sound has no loop".into()));
    model.loop_on = true;
    model.loop_end = "2801".into();
    model.play(Mode::Loop);
    assert!(!model.is_busy() && model.status.0 == Level::Bad && model.status.1.contains("2801"));
    assert!(recorder.0.borrow().is_empty());
}

#[test]
fn without_a_device_editing_and_export_work() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(1), NoDevice);
    model.play(Mode::Source);
    assert!(model.status.0 == Level::Bad && model.status.1.contains("no sound device"), "{}", model.status.1);
    assert!(model.playing().is_none());
    model.loop_on = true;
    (model.loop_start, model.loop_end) = ("56".into(), "560".into());
    model.name = "bell".into();
    model.export();
    wait(&mut model);
    assert_eq!(model.status.0, Level::Good, "{}", model.status.1);
    let info = vag_info(&fs::read(dir.path().join("a.vag")).unwrap()).unwrap();
    assert_eq!((info.name.as_str(), info.sample_rate, info.loop_range), ("bell", 22_050, Some((56, 560))));
}

// ---- editing -----------------------------------------------------------------

fn looped(dir: &Path, start: &str, end: &str) -> Model {
    let mut model = open(dir, "a.wav", &wav(2), Recorder::default());
    model.loop_on = true;
    (model.loop_start, model.loop_end) = (start.into(), end.into());
    model
}

type Seen = (Arc<Vec<Vec<i16>>>, u32, bool, String, String, std::ops::Range<usize>);
fn seen(model: &Model) -> Seen {
    let sound = model.sound.as_ref().unwrap();
    (sound.channels.clone(), sound.rate, model.loop_on, model.loop_start.clone(), model.loop_end.clone(), model.selection.clone())
}

#[test]
fn undo_goes_back_to_what_the_user_saw() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = looped(dir.path(), "280", "2800");
    let mut before = Vec::new();
    let steps: [fn(&mut Model); 5] = [
        |m| assert!(m.cut()),
        |m| m.paste(),
        |m| m.insert_silence(),
        |m| m.delete(),
        |m| m.trim(),
    ];
    for (step, part) in steps.iter().zip([100..156, 700..700, 0..28, 300..400, 100..1500]) {
        // The user also changes the loop between two steps.
        model.loop_end = (2520 - 28 * before.len()).to_string();
        model.selection = part;
        before.push(seen(&model));
        step(&mut model);
        assert_eq!(model.status.0, Level::Good, "{}", model.status.1);
        assert!(model.is_edited());
    }
    // What is set after the last step comes back with the redo.
    model.loop_end = (model.loop_start.parse::<usize>().unwrap() + 28).to_string();
    model.selection = 3..9;
    let last = seen(&model);
    for old in before.iter().rev() {
        model.undo();
        assert_eq!(seen(&model), *old, "{}", model.status.1);
    }
    assert!(!model.is_edited() && model.undo_name().is_none());
    for _ in &before {
        model.redo();
    }
    assert_eq!((seen(&model), model.redo_name()), (last, None));
}

#[test]
fn the_loop_moves_with_an_edit_and_is_corrected_before_the_export() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = looped(dir.path(), "280", "2800");
    model.selection = 100..156;
    model.delete();
    assert_eq!((model.loop_range(), model.status.1.as_str()), (Ok(Some((224, 2744))), "Deleted 56 samples"));
    // Not whole blocks: the loop still holds its samples, and nothing is rounded.
    model.selection = 0..10;
    model.delete();
    assert_eq!((model.loop_start.as_str(), model.loop_end.as_str()), ("214", "2734"));
    assert!(model.loop_range().unwrap_err().nearest == [196, 224] && model.export_blocked().is_some());
    // More edits are possible meanwhile.
    model.selection = 1000..1100;
    model.delete();
    assert!(model.status.1.contains("The loop has changed"), "{}", model.status.1);
    model.selection = 200..2700;
    model.delete();
    assert!(!model.loop_on && model.status.1.contains("Nothing of the loop is left"), "{}", model.status.1);
    model.undo();
    assert!(model.loop_on && model.loop_start == "214");
}

#[test]
fn a_loop_that_makes_no_sense_stops_an_edit_but_not_undo() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = looped(dir.path(), "280", "2800");
    model.selection = 0..28;
    model.delete();
    for bad in ["x", "", "9999", "10"] {
        model.loop_end = bad.into();
        let before = seen(&model);
        model.delete();
        model.selection = 0..5;
        model.delete();
        assert!(model.status.0 == Level::Bad && model.status.1.contains("loop"), "{bad:?}: {}", model.status.1);
        assert_eq!(seen(&model).0, before.0);
    }
    model.undo();
    assert_eq!((model.loop_range(), model.is_edited()), (Ok(Some((280, 2800))), false));
}

#[test]
fn an_edited_sound_is_what_is_played_and_exported() {
    let dir = tempfile::tempdir().unwrap();
    let source = wav(1);
    let recorder = Recorder::default();
    let mut model = open(dir.path(), "a.wav", &source, recorder.clone());
    // The encoded sound is kept for the next use; an edit must end that.
    model.play(Mode::Encoded);
    wait(&mut model);
    model.selection = 0..1400;
    model.delete();
    assert!(model.playing().is_none(), "the old sound stops");
    let left = tone(2810, 0.11)[1400..].to_vec();
    model.play(Mode::Source);
    assert_eq!(recorder.0.borrow()[1][..2 * left.len()], left.iter().flat_map(|&s| [s, s]).collect::<Vec<_>>());
    model.export();
    wait(&mut model);
    let file = fs::read(dir.path().join("a.vag")).unwrap();
    assert_eq!(file, encode_vag_channel(&left, 22_050, "a", None).unwrap());
    assert_eq!(fs::read(dir.path().join("a.wav")).unwrap(), source, "the opened file is not changed");
}

#[test]
fn an_edited_vag_is_encoded_again_and_undo_gives_the_file_back() {
    let dir = tempfile::tempdir().unwrap();
    let file = encode_vag_channel(&tone(2810, 0.11), 22_050, "bell", Some((280, 2800))).unwrap();
    let mut model = open(dir.path(), "a.vag", &file, NoDevice);
    model.selection = 0..28;
    model.delete();
    assert!(!model.is_vag() && model.loop_range() == Ok(Some((252, 2772))));
    assert_eq!(model.outputs().unwrap(), [dir.path().join("a_edited.vag")]);
    model.set_stem("b".into());
    model.export();
    wait(&mut model);
    let info = vag_info(&fs::read(dir.path().join("b.vag")).unwrap()).unwrap();
    assert_eq!((info.name.as_str(), info.loop_range), ("bell", Some((252, 2772))));
    assert_eq!(fs::read(dir.path().join("a.vag")).unwrap(), file);
    model.undo();
    assert!(model.is_vag() && !model.is_edited());
    assert_eq!(model.sound.as_ref().unwrap().vag.as_ref().unwrap().bytes, file);
}

#[test]
fn trimming_a_whole_vag_leaves_it_as_it_is() {
    let dir = tempfile::tempdir().unwrap();
    let file = encode_vag_channel(&tone(2800, 0.11), 22_050, "bell", Some((280, 2800))).unwrap();
    let mut model = open(dir.path(), "a.vag", &file, Recorder::default());
    model.selection = 0..28;
    model.delete();
    model.undo();
    model.play(Mode::Encoded);
    model.select_all();
    model.trim();
    assert!(model.is_vag() && !model.is_edited() && model.playing().is_some());
    assert_eq!((model.undo_name(), model.redo_name()), (None, Some("Delete")));
    assert_eq!(model.outputs().unwrap(), [dir.path().join("a.wav")]);
    assert_eq!(model.loop_range(), Ok(Some((280, 2800))));
}

#[test]
fn copied_samples_go_to_another_file() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(1), NoDevice);
    model.paste();
    assert!(model.status.0 == Level::Bad && !model.copy() && !model.cut() && !model.has_clip());
    model.selection = 5..8;
    assert!(model.copy() && !model.is_edited());
    let path = dir.path().join("b.wav");
    fs::write(&path, write_wav(&[1, 2], 1, 22_050).unwrap()).unwrap();
    model.open(&path);
    model.selection = 1..1;
    model.paste();
    let t = tone(8, 0.11);
    assert_eq!(model.sound.as_ref().unwrap().channels[0], [1, t[5], t[6], t[7], 2]);
    assert_eq!(model.selection, 1..4);
    // Another rate would change the pitch.
    fs::write(&path, write_wav(&[1, 2], 1, 8000).unwrap()).unwrap();
    model.open(&path);
    model.paste();
    assert!(model.status.0 == Level::Bad && model.status.1.contains("22050 Hz") && model.has_clip());
    // Everything cannot be cut, and the clip stays.
    model.select_all();
    assert!(!model.cut() && model.status.0 == Level::Bad);
    assert!(model.undo_name().is_none(), "a new file has no old steps");
}

#[test]
fn nothing_changes_during_an_export() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(1), NoDevice);
    model.selection = 0..28;
    model.delete();
    model.export();
    assert!(model.is_exporting());
    let before = seen(&model);
    for act in [Model::delete, Model::undo, Model::insert_silence] as [fn(&mut Model); 3] {
        act(&mut model);
        assert!(model.is_exporting() && seen(&model) == before && model.status.1.contains("exporting"));
    }
    wait(&mut model);
    assert!(dir.path().join("a.vag").exists());
}

#[test]
fn unsaved_names_what_would_be_lost() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(1), NoDevice);
    let export = |model: &mut Model| {
        model.export();
        model.answer(true);
        wait(model);
        assert!(model.status.1.starts_with("Wrote"), "{}", model.status.1);
    };
    model.name = "other".into();
    model.selection = 5..50;
    assert_eq!(model.unsaved(), None, "a name and a selection are no work that is lost");
    // The loop, set by the user, and put back.
    model.loop_on = true;
    assert_eq!(model.unsaved(), Some("the loop"));
    model.loop_on = false;
    assert_eq!(model.unsaved(), None);
    model.loop_on = true;
    (model.loop_start, model.loop_end) = ("280".into(), "x".into());
    assert_eq!(model.unsaved(), Some("the loop"), "typed, but no loop yet");
    model.loop_end = "2800".into();
    export(&mut model);
    assert_eq!(model.unsaved(), None);
    model.loop_on = false;
    assert_eq!(model.unsaved(), None, "this is the opened file");
    model.loop_on = true;
    assert_eq!(model.unsaved(), None, "this is the export");
    // It moves with an edit, and that is no change of the loop.
    model.selection = 0..28;
    model.delete();
    assert_eq!((model.loop_start.as_str(), model.unsaved()), ("252", Some("the edits")));
    model.loop_end = "2744".into();
    assert_eq!(model.unsaved(), Some("the edits and the loop"));
    model.undo();
    assert_eq!((model.loop_end.as_str(), model.unsaved()), ("2800", None), "as it was exported");
    model.redo();
    assert_eq!(model.unsaved(), Some("the edits and the loop"));
    export(&mut model);
    assert_eq!(model.unsaved(), None);
    // The second export has replaced the first, and its loop is in no file now.
    model.undo();
    assert_eq!(model.unsaved(), Some("the loop"));
    model.loop_on = false;
    assert_eq!(model.unsaved(), None, "the opened file still has these samples");
}

#[test]
fn samples_behind_the_loop_end_are_not_exported() {
    let dir = tempfile::tempdir().unwrap();
    let export = |model: &mut Model| {
        model.export();
        model.answer(true);
        wait(model);
        assert!(model.status.1.starts_with("Wrote"), "{}", model.status.1);
    };
    let edited = |loop_on: bool| {
        let bytes = write_wav(&tone(2800, 0.11), 1, 22_050).unwrap();
        let mut model = open(dir.path(), "a.wav", &bytes, NoDevice);
        (model.loop_on, model.loop_start, model.loop_end) = (loop_on, "28".into(), "2800".into());
        model.selection = 0..28;
        assert!(model.copy());
        model.selection = 2800..2800;
        model.paste();
        model
    };
    let behind = Some("the sound behind the loop end, which was not exported");
    let mut model = edited(true);
    export(&mut model);
    assert_eq!(vag_info(&fs::read(dir.path().join("a.vag")).unwrap()).unwrap().samples, 2800);
    assert_eq!(model.unsaved(), behind);
    model.loop_end = "1400".into();
    assert_eq!(model.unsaved(), Some("the loop, and the sound behind the exported loop end"));
    model.loop_end = "2800".into();
    // Without them, everything is in the file.
    model.undo();
    assert_eq!(model.unsaved(), None);
    model.redo();
    assert_eq!(model.unsaved(), behind);
    // The same after an edit in front, where the samples are not those of the file.
    model.undo();
    model.selection = 100..156;
    model.delete();
    model.selection = 2744..2744;
    model.paste();
    export(&mut model);
    assert_eq!((model.loop_end.as_str(), model.unsaved()), ("2744", behind));
    model.undo();
    assert!(model.is_edited());
    assert_eq!(model.unsaved(), None);
    // Without a loop all samples are written.
    let mut model = edited(false);
    export(&mut model);
    assert_eq!(model.unsaved(), None);
    // More than that is an edit, also when the file holds how it begins.
    model.selection = 2828..2828;
    model.paste();
    assert_eq!(model.sound.as_ref().unwrap().len(), 2856);
    model.selection = 2828..2856;
    model.delete();
    export(&mut model);
    model.undo();
    assert_eq!(model.unsaved(), Some("the edits"));
}

#[test]
fn a_copy_of_the_end_after_an_export_is_in_no_file() {
    let dir = tempfile::tempdir().unwrap();
    let mut silent = tone(2800, 0.11);
    silent[2700..].fill(0);
    let sounds = [tone(2800, 0.11), silent, vec![0; 2800]];
    for (n, loop_on) in (0..6).map(|i| (i, i % 2 == 1)) {
        let bytes = write_wav(&sounds[n / 2], 1, 22_050).unwrap();
        let mut model = open(dir.path(), &format!("{n}.wav"), &bytes, NoDevice);
        (model.loop_on, model.loop_start, model.loop_end) = (loop_on, "28".into(), "2800".into());
        model.export();
        wait(&mut model);
        assert!(model.status.1.starts_with("Wrote"), "{}", model.status.1);
        assert_eq!(model.unsaved(), None);
        // The new end is the end of the opened file, but no file is that long.
        model.selection = 2772..2800;
        assert!(model.copy());
        for step in [Model::paste, Model::insert_silence] as [fn(&mut Model); 2] {
            model.silence = 28;
            model.selection = 2800..2800;
            step(&mut model);
            let lost = Some(if loop_on { "the sound behind the loop end, which was not exported" } else { "the edits" });
            assert!(model.sound.as_ref().unwrap().len() == 2828 && model.unsaved() == lost);
            model.undo();
            assert_eq!(model.unsaved(), None);
            model.redo();
            assert_eq!(model.unsaved(), lost);
            model.undo();
        }
    }
}

#[test]
fn an_end_that_the_opened_file_has_is_not_lost() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = looped(dir.path(), "280", "1400");
    model.selection = 0..28;
    model.delete();
    model.export();
    wait(&mut model);
    assert!(model.status.1.starts_with("Wrote") && model.loop_end == "1372", "{}", model.status.1);
    assert_eq!(model.unsaved(), None);
    // One sample of the end is changed: now it is in no file.
    model.selection = 2000..2001;
    model.delete();
    assert_eq!(model.unsaved(), Some("the sound behind the loop end, which was not exported"));
}

#[test]
fn an_export_that_writes_nothing_saves_nothing() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(1), NoDevice);
    model.selection = 0..28;
    model.delete();
    fs::write(dir.path().join("a.vag"), b"old").unwrap();
    model.export();
    model.answer(false);
    assert_eq!(model.unsaved(), Some("the edits"));
    model.folder = dir.path().join("missing");
    model.export();
    wait(&mut model);
    assert!(!model.export_errors.is_empty() && model.unsaved() == Some("the edits"));
    // A loop that is set while the encoder works is not in the file.
    model.folder = dir.path().to_owned();
    model.set_stem("b".into());
    // Another name, or the sound that is encoded already is written at once.
    model.name = "b".into();
    model.export();
    assert!(model.is_exporting() && model.unsaved() == Some("the edits"));
    model.loop_on = true;
    wait(&mut model);
    assert!(dir.path().join("b.vag").exists());
    assert_eq!(model.unsaved(), Some("the loop"));
}

#[test]
fn the_loop_of_an_opened_vag_is_no_change() {
    let dir = tempfile::tempdir().unwrap();
    let file = encode_vag_channel(&tone(2810, 0.11), 22_050, "bell", Some((280, 2800))).unwrap();
    let mut model = open(dir.path(), "a.vag", &file, NoDevice);
    assert_eq!(model.unsaved(), None);
    model.selection = 0..28;
    model.delete();
    assert_eq!(model.unsaved(), Some("the edits"));
    model.loop_on = false;
    assert_eq!(model.unsaved(), Some("the edits and the loop"));
    model.undo();
    assert_eq!(model.unsaved(), None);
}

/// Plays a very quiet tone on the real device; run it with `--ignored`.
#[test]
#[ignore = "needs a sound device"]
fn the_default_device_plays() {
    let quiet: Vec<i16> = tone(22_050, 0.1).iter().map(|s| s / 200).collect();
    let file = encode_vag_channel(&quiet, 22_050, "", Some((0, 22_036))).unwrap();
    let source = Source::vag(&[file], 22_000).unwrap();
    let playing = vag_gui::audio::Device.start(source, 22_050).unwrap();
    std::thread::sleep(Duration::from_millis(700));
    let at = playing.progress.position();
    // It started 36 samples before the loop end and is in the second pass.
    assert!((5_000..22_000).contains(&at), "at sample {at}");
    assert!(!playing.progress.has_failed() && !playing.progress.is_finished());
}

/// Cross-built test programs need the path on the host running the tests.
#[test]
fn the_command_line_needs_no_screen() {
    let program: std::path::PathBuf = match std::env::var_os("PS3DK_TEST_PROGRAM_DIR").filter(|dir| !dir.is_empty()) {
        Some(dir) => std::env::current_dir().unwrap().join(dir).join(format!("vag-gui{}", std::env::consts::EXE_SUFFIX)),
        None => env!("CARGO_BIN_EXE_vag-gui").into(),
    };
    let run = |arg: &str| {
        let mut command = std::process::Command::new(&program);
        command.arg(arg).env_remove("DISPLAY").env_remove("WAYLAND_DISPLAY").output().unwrap()
    };
    for arg in ["--version", "-v"] {
        let out = run(arg);
        assert!(out.status.success() && out.stdout.starts_with(b"vag-gui "), "{out:?}");
    }
    assert_eq!(run("--nonsense").status.code(), Some(2));
}

// ---- export ----------------------------------------------------------------

#[test]
fn changed_settings_are_encoded_again() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(1), NoDevice);
    model.export();
    wait(&mut model);
    model.set_stem("b".into());
    (model.name, model.loop_on) = ("other".into(), true);
    model.export();
    wait(&mut model);
    let info = |name: &str| vag_info(&fs::read(dir.path().join(name)).unwrap()).unwrap();
    assert_eq!((info("a.vag").name.as_str(), info("a.vag").loop_range), ("a", None));
    assert_eq!((info("b.vag").name.as_str(), info("b.vag").loop_range), ("other", Some((0, 2800))));
}

#[test]
fn an_invalid_loop_writes_nothing() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(2), NoDevice);
    model.loop_on = true;
    assert!(model.export_blocked().is_none());
    model.loop_start = "29".into();
    assert!(model.export_blocked().is_some());
    model.export();
    assert!(!model.is_busy() && model.status.0 == Level::Bad);
    model.loop_start = "28".into();
    model.name = "far_too_long_for_it".into();
    assert!(model.export_blocked().is_some());
    model.export();
    assert!(!model.is_busy() && model.status.0 == Level::Bad);
    assert_eq!(names(dir.path()), ["a.wav"]);
}

#[test]
fn existing_files_are_named_and_kept_until_the_answer() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(2), NoDevice);
    fs::write(dir.path().join("a_R.vag"), b"old").unwrap();
    model.export();
    // Only one of the pair exists.
    assert_eq!(model.confirm.as_ref().unwrap().iter().map(|e| e.path.clone()).collect::<Vec<_>>(), [dir.path().join("a_R.vag")]);
    model.answer(false);
    wait(&mut model);
    assert_eq!(names(dir.path()), ["a.wav", "a_R.vag"]);
    assert_eq!(fs::read(dir.path().join("a_R.vag")).unwrap(), b"old");
    model.export();
    model.answer(true);
    wait(&mut model);
    assert_eq!(names(dir.path()), ["a.wav", "a_L.vag", "a_R.vag"]);
    let right = decode_vag(&fs::read(dir.path().join("a_R.vag")).unwrap()).unwrap().0;
    assert_eq!(right, decode_vag(&encode_vag_channel(&tone(2810, 0.17), 22_050, "a", None).unwrap()).unwrap().0);
}

#[test]
fn a_file_that_appears_after_the_question_is_not_replaced() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(2), NoDevice);
    fs::write(dir.path().join("a_R.vag"), b"old").unwrap();
    model.export();
    fs::write(dir.path().join("a_L.vag"), b"new neighbour").unwrap();
    model.answer(true);
    wait(&mut model);
    assert!(model.status.0 == Level::Bad && model.status.1.contains("a_L.vag exists already"), "{}", model.status.1);
    assert_eq!(fs::read(dir.path().join("a_R.vag")).unwrap(), b"old");
    assert_eq!(fs::read(dir.path().join("a_L.vag")).unwrap(), b"new neighbour");
}

#[test]
fn a_running_export_is_not_dropped() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(1), Recorder::default());
    let source = dir.path().join("a.wav");
    model.export();
    assert!(model.is_exporting());
    model.play(Mode::Encoded);
    model.stop();
    model.open(&source);
    assert_eq!(model.status.0, Level::Bad);
    wait(&mut model);
    assert_eq!(names(dir.path()), ["a.vag", "a.wav"]);
}

#[test]
fn a_vag_is_exported_as_wav_and_never_over_itself() {
    let dir = tempfile::tempdir().unwrap();
    let vag = encode_vag_channel(&tone(2800, 0.11), 32_000, "bell", Some((280, 2800))).unwrap();
    let mut model = open(dir.path(), "b.vag", &vag, NoDevice);
    assert!(model.loop_on);
    model.export();
    let (samples, rate, channels) = vagconv::parse_wav(&fs::read(dir.path().join("b.wav")).unwrap()).unwrap();
    assert_eq!((samples, rate, channels), (decode_vag(&vag).unwrap().0, 32_000, 1));
    // A VAG file with the name of a WAV.
    let mut model = open(dir.path(), "c.wav", &vag, NoDevice);
    assert_eq!(model.outputs().unwrap(), [dir.path().join("c_edited.wav")]);
    model.set_stem("c".into());
    assert!(model.outputs().unwrap_err().contains("opened file itself"));
    model.export();
    assert_eq!(fs::read(dir.path().join("c.wav")).unwrap(), vag);
}

/// Fail every rename of a paired export in turn: the first replaced file must
/// come back when the second cannot be put in place.
#[test]
fn a_failed_pair_restores_both_files() {
    for both_exist in [true, false] {
        let mut failures = 0;
        for fail_at in 0.. {
            let dir = tempfile::tempdir().unwrap();
            let [left, right] = ["a_L.vag", "a_R.vag"].map(|n| dir.path().join(n));
            fs::write(&left, b"old left").unwrap();
            if both_exist {
                fs::write(&right, b"old right").unwrap();
            }
            let before = names(dir.path());
            let files = [(left.clone(), b"new left".to_vec()), (right.clone(), b"new right".to_vec())];
            let mut count = 0;
            let result = write_files_with(&files, &existing(&[left.clone(), right.clone()]).unwrap(), &mut write_synced, &mut |from, to| {
                count += 1;
                if count == fail_at + 1 { Err(io::Error::other("made to fail")) } else { fs::rename(from, to) }
            });
            if result.is_ok() {
                assert_eq!((fs::read(&left).unwrap(), fs::read(&right).unwrap()), (b"new left".to_vec(), b"new right".to_vec()));
                assert_eq!(names(dir.path()), ["a_L.vag", "a_R.vag"], "no side files stay");
                break;
            }
            failures += 1;
            assert_eq!(names(dir.path()), before, "rename {fail_at}");
            assert_eq!(fs::read(&left).unwrap(), b"old left", "rename {fail_at}");
            if both_exist {
                assert_eq!(fs::read(&right).unwrap(), b"old right", "rename {fail_at}");
            }
        }
        assert_eq!(failures, if both_exist { 4 } else { 3 });
    }
}

/// Both files of a pair exist; `act` runs before rename number `at`, and may
/// make it fail.
fn pair_with(dir: &Path, at: usize, act: impl Fn(&Path, &Path) -> io::Result<()>) -> Result<(), String> {
    let [left, right] = ["a_L.vag", "a_R.vag"].map(|n| dir.join(n));
    fs::write(&left, b"old left").unwrap();
    fs::write(&right, b"old right").unwrap();
    let old = existing(&[left.clone(), right.clone()]).unwrap();
    let files = [(left.clone(), b"new left".to_vec()), (right.clone(), b"new right".to_vec())];
    let mut count = 0;
    write_files_with(&files, &old, &mut write_synced, &mut |from, to| {
        count += 1;
        if count == at {
            act(&left, &right)?;
        }
        fs::rename(from, to)
    })
}

#[test]
fn a_foreign_file_is_left_alone_when_an_export_is_undone() {
    // The left file is swapped before the last rename, which then fails or
    // succeeds.  Either way the pair is not complete.
    for last_rename_works in [false, true] {
        let dir = tempfile::tempdir().unwrap();
        let message = pair_with(dir.path(), 4, |left, _| {
            fs::rename(left, left.with_file_name("moved")).unwrap();
            fs::write(left, b"unrelated").unwrap();
            if last_rename_works { Ok(()) } else { Err(io::Error::other("made to fail")) }
        })
        .unwrap_err();
        let read = |n: &str| fs::read(dir.path().join(n)).unwrap();
        assert_eq!((read("a_L.vag"), read("a_R.vag"), read("moved")), (b"unrelated".to_vec(), b"old right".to_vec(), b"new left".to_vec()));
        let kept: Vec<String> = names(dir.path()).into_iter().filter(|n| n.starts_with('.')).collect();
        assert_eq!(kept.len(), 1, "{kept:?}");
        assert_eq!(read(&kept[0]), b"old left");
        assert!(message.contains("left alone") && message.contains(&kept[0]), "{message}");
    }
}

/// Put an unrelated file in the place of a side file of the export.
fn swap_side_file(folder: &Path, start: &str, end: &str) -> String {
    let name = names(folder).into_iter().find(|n| n.starts_with(start) && n.ends_with(end)).unwrap();
    fs::remove_file(folder.join(&name)).unwrap();
    fs::write(folder.join(&name), b"unrelated").unwrap();
    name
}

#[test]
fn a_swapped_copy_of_an_old_file_is_left_alone() {
    for last_rename_works in [true, false] {
        let dir = tempfile::tempdir().unwrap();
        let swapped = std::cell::OnceCell::new();
        let result = pair_with(dir.path(), 4, |left, _| {
            swapped.set(swap_side_file(left.parent().unwrap(), ".a_L.vag", ".old")).unwrap();
            if last_rename_works { Ok(()) } else { Err(io::Error::other("made to fail")) }
        });
        let name = swapped.get().unwrap().as_str();
        let read = |n: &str| fs::read(dir.path().join(n)).unwrap();
        assert_eq!(read(name), b"unrelated");
        if last_rename_works {
            assert_eq!(result, Ok(()));
            assert_eq!(names(dir.path()), [name, "a_L.vag", "a_R.vag"]);
            assert_eq!((read("a_L.vag"), read("a_R.vag")), (b"new left".to_vec(), b"new right".to_vec()));
        } else {
            // It is not the old file, so it is not put back as one.
            assert_eq!(names(dir.path()), [name, "a_R.vag"]);
            assert_eq!(read("a_R.vag"), b"old right");
            let message = result.unwrap_err();
            assert!(message.contains("not the same file") && message.contains(name), "{message}");
        }
    }
}

#[test]
fn a_copy_that_is_swapped_while_it_is_written_is_not_used() {
    for write_works in [true, false] {
        let dir = tempfile::tempdir().unwrap();
        let path = |n: &str| dir.path().join(n);
        fs::write(path("a_L.vag"), b"old left").unwrap();
        fs::write(path("a_R.vag"), b"old right").unwrap();
        let targets = [path("a_L.vag"), path("a_R.vag")];
        let old = existing(&targets).unwrap();
        let files = [(targets[0].clone(), b"new left".to_vec()), (targets[1].clone(), b"new right".to_vec())];
        let (mut swapped, mut renames) = (None, 0);
        let message = write_files_with(
            &files,
            &old,
            &mut |new, file, bytes| {
                if bytes == b"new right" {
                    // Another program takes the place while the file is open.
                    fs::rename(new, path("moved"))?;
                    fs::write(new, b"unrelated")?;
                    swapped = Some(new.to_owned());
                }
                write_synced(new, file, bytes)?;
                if write_works || swapped.is_none() { Ok(()) } else { Err(io::Error::other("made to fail")) }
            },
            &mut |from, to| {
                renames += 1;
                fs::rename(from, to)
            },
        )
        .unwrap_err();
        assert!(message.contains(if write_works { "changed while it was written" } else { "made to fail" }), "{message}");
        let swapped = swapped.unwrap();
        assert_eq!(fs::read(&swapped).unwrap(), b"unrelated");
        assert_eq!(names(dir.path()), [swapped.file_name().unwrap().to_str().unwrap(), "a_L.vag", "a_R.vag", "moved"]);
        let read = |n: &str| fs::read(path(n)).unwrap();
        assert_eq!((read("a_L.vag"), read("a_R.vag"), read("moved")), (b"old left".to_vec(), b"old right".to_vec(), b"new right".to_vec()));
        assert_eq!(renames, 0, "no old file is touched");
    }
}

#[test]
fn a_finished_copy_that_was_swapped_is_not_put_in_place() {
    let dir = tempfile::tempdir().unwrap();
    let swapped = std::cell::OnceCell::new();
    let message = pair_with(dir.path(), 3, |_, right| {
        swapped.set(swap_side_file(right.parent().unwrap(), ".a_R.vag", ".new")).unwrap();
        Ok(())
    })
    .unwrap_err();
    assert!(message.contains("changed before"), "{message}");
    let name = swapped.get().unwrap();
    assert_eq!(names(dir.path()), [name.as_str(), "a_L.vag", "a_R.vag"]);
    let read = |n: &str| fs::read(dir.path().join(n)).unwrap();
    assert_eq!((read("a_L.vag"), read("a_R.vag"), read(name)), (b"old left".to_vec(), b"old right".to_vec(), b"unrelated".to_vec()));
}

/// With umask 0444 the export cannot read the files it makes.  The test starts
/// itself again for that, because a umask counts for the whole process.
#[cfg(unix)]
#[test]
fn an_export_need_not_read_its_own_files() {
    use std::os::unix::fs::PermissionsExt;
    const FOLDER: &str = "VAG_GUI_TEST_FOLDER";
    const FAIL_AT: &str = "VAG_GUI_TEST_FAIL_AT";
    const SWAP_L: &str = "VAG_GUI_TEST_SWAP_L";
    if let Some(folder) = std::env::var_os(FOLDER) {
        if std::env::var_os(SWAP_L).is_some() {
            // While R is installed, L is removed and replaced by a foreign file of the same
            // length within the same clock tick.  Holding the write-only L open keeps its inode
            // from being reused, so the foreign L is always detected and left alone.
            for round in 0..10 {
                for fail_right in [false, true] {
                    let sub = tempfile::tempdir_in(&folder).unwrap();
                    fs::set_permissions(sub.path(), fs::Permissions::from_mode(0o700)).unwrap();
                    let [left, right] = ["a_L.vag", "a_R.vag"].map(|n| sub.path().join(n));
                    fs::write(&left, b"old left").unwrap();
                    fs::write(&right, b"old right").unwrap();
                    fs::set_permissions(&left, fs::Permissions::from_mode(0o600)).unwrap();
                    fs::set_permissions(&right, fs::Permissions::from_mode(0o600)).unwrap();
                    let old = existing(&[left.clone(), right.clone()]).unwrap();
                    let files = [(left.clone(), b"new left".to_vec()), (right.clone(), b"new right".to_vec())];
                    let mut count = 0;
                    let result = write_files_with(&files, &old, &mut write_synced, &mut |from, to| {
                        count += 1;
                        if count == 4 {
                            #[cfg(target_os = "linux")]
                            {
                                use std::os::unix::fs::MetadataExt;
                                let live = fs::metadata(&left).unwrap();
                                let want = (live.dev(), live.ino());
                                let held = fs::read_dir("/proc/self/fd")
                                    .unwrap()
                                    .flatten()
                                    .any(|entry| fs::metadata(entry.path()).ok().is_some_and(|m| (m.dev(), m.ino()) == want));
                                assert!(
                                    held,
                                    "round {round} fail_right={fail_right}: a_L.vag ({want:?}) is not held open in /proc/self/fd"
                                );
                            }
                            fs::remove_file(&left)?;
                            fs::write(&left, b"not ours")?;
                            if fail_right {
                                return Err(io::Error::other("made to fail"));
                            }
                        }
                        fs::rename(from, to)
                    });
                    let err = result.expect_err(&format!("round {round} fail_right={fail_right}: swapped L must not pass for ours"));
                    assert!(err.contains("left alone"), "round {round} fail_right={fail_right}: {err}");
                    if !fail_right {
                        assert!(err.contains("changed while the export was finished"), "round {round}: {err}");
                    }
                    fs::set_permissions(&left, fs::Permissions::from_mode(0o600)).unwrap();
                    assert_eq!(fs::read(&left).unwrap(), b"not ours", "round {round} fail_right={fail_right}");
                    assert_eq!(fs::read(&right).unwrap(), b"old right", "round {round} fail_right={fail_right}");
                }
            }
            return;
        }
        let fail_at: usize = std::env::var(FAIL_AT).unwrap().parse().unwrap();
        let [left, right] = ["a_L.vag", "a_R.vag"].map(|n| Path::new(&folder).join(n));
        let old = existing(&[left.clone(), right.clone()]).unwrap();
        let files = [(left, b"new left".to_vec()), (right, b"new right".to_vec())];
        let mut count = 0;
        let result = write_files_with(&files, &old, &mut write_synced, &mut |from, to| {
            count += 1;
            if count == fail_at { Err(io::Error::other("made to fail")) } else { fs::rename(from, to) }
        });
        assert_eq!(result.is_ok(), fail_at == 0, "{result:?}");
        if let Err(e) = result {
            assert!(e.ends_with("made to fail"), "{e}");
        }
        return;
    }
    for fail_at in 0..=4 {
        let dir = tempfile::tempdir().unwrap();
        fs::write(dir.path().join("a_L.vag"), b"old left").unwrap();
        fs::write(dir.path().join("a_R.vag"), b"old right").unwrap();
        let out = std::process::Command::new("sh")
            .args(["-c", "umask 0444 && exec \"$0\" --exact an_export_need_not_read_its_own_files"])
            .arg(std::env::current_exe().unwrap())
            .env(FOLDER, dir.path())
            .env(FAIL_AT, fail_at.to_string())
            .output()
            .unwrap();
        assert!(out.status.success(), "rename {fail_at}: {}", String::from_utf8_lossy(&out.stdout));
        assert!(String::from_utf8_lossy(&out.stdout).contains("1 passed"));
        assert_eq!(names(dir.path()), ["a_L.vag", "a_R.vag"], "rename {fail_at}");
        let read = |n: &str| {
            fs::set_permissions(dir.path().join(n), fs::Permissions::from_mode(0o600)).unwrap();
            fs::read(dir.path().join(n)).unwrap()
        };
        let which = if fail_at == 0 { "new" } else { "old" };
        assert_eq!((read("a_L.vag"), read("a_R.vag")), (format!("{which} left").into_bytes(), format!("{which} right").into_bytes()));
    }
    let dir = tempfile::tempdir().unwrap();
    let out = std::process::Command::new("sh")
        .args(["-c", "umask 0444 && exec \"$0\" --exact an_export_need_not_read_its_own_files"])
        .arg(std::env::current_exe().unwrap())
        .env(FOLDER, dir.path())
        .env(SWAP_L, "1")
        .output()
        .unwrap();
    assert!(out.status.success(), "swap L: {}{}", String::from_utf8_lossy(&out.stdout), String::from_utf8_lossy(&out.stderr));
    assert!(String::from_utf8_lossy(&out.stdout).contains("1 passed"));
}

#[test]
fn only_the_confirmed_file_is_replaced() {
    let folder = |right: &Path| {
        fs::rename(right, right.with_file_name("moved")).unwrap();
        fs::create_dir(right).unwrap();
        fs::write(right.join("inside"), b"x").unwrap();
    };
    let other = |right: &Path| {
        fs::rename(right, right.with_file_name("moved")).unwrap();
        fs::write(right, b"new right").unwrap();
    };
    // Before rename 2 the check of the right file is still to come; before
    // rename 3 it is over, and only a look at what was moved can tell.
    for at in [2, 3] {
        for (is_folder, swap) in [(true, &folder as &dyn Fn(&Path)), (false, &other)] {
            let dir = tempfile::tempdir().unwrap();
            pair_with(dir.path(), at, |_, right| {
                swap(right);
                Ok(())
            })
            .unwrap_err();
            assert_eq!(names(dir.path()), ["a_L.vag", "a_R.vag", "moved"], "{at} {is_folder}");
            assert_eq!(fs::read(dir.path().join("a_L.vag")).unwrap(), b"old left");
            let right = dir.path().join("a_R.vag");
            assert_eq!(fs::read(if is_folder { right.join("inside") } else { right }).unwrap(), if is_folder { &b"x"[..] } else { b"new right" });
        }
    }
}

/// A new file can get the number of a removed one, within the same tick of the
/// clock.  Many rounds, because that depends on the time.
#[test]
fn a_new_file_never_passes_for_a_removed_one() {
    let dir = tempfile::tempdir().unwrap();
    let target = dir.path().join("a.vag");
    for round in 0..200 {
        fs::write(&target, b"old file").unwrap();
        let old = existing(std::slice::from_ref(&target)).unwrap();
        fs::remove_file(&target).unwrap();
        fs::write(&target, b"not ours").unwrap();
        assert!(write_files(&[(target.clone(), b"new file".to_vec())], &old).is_err(), "round {round}");
        assert_eq!(fs::read(&target).unwrap(), b"not ours");
    }
}

#[test]
fn a_file_that_changes_after_the_question_is_kept() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(1), NoDevice);
    let target = dir.path().join("a.vag");
    fs::write(&target, b"old").unwrap();
    model.export();
    fs::remove_file(&target).unwrap();
    fs::write(&target, b"someone's work").unwrap();
    model.answer(true);
    wait(&mut model);
    assert_eq!(fs::read(&target).unwrap(), b"someone's work");
    assert!(model.export_errors[0].contains("not the file any more"), "{:?}", model.export_errors);
}

#[test]
fn an_export_error_outlives_the_preview() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(1), Recorder::default());
    // The recorder renders 6000 frames of 2810, so this preview is at its end.
    model.play(Mode::Source);
    model.poll();
    fs::write(dir.path().join("a.vag"), b"old").unwrap();
    model.export();
    fs::remove_file(dir.path().join("a.vag")).unwrap();
    fs::create_dir(dir.path().join("a.vag")).unwrap();
    model.answer(true);
    std::thread::sleep(Duration::from_millis(500));
    wait(&mut model);
    model.poll();
    assert!(model.playing().is_none());
    assert!(model.status.0 == Level::Bad && model.status.1.contains("a.vag"), "{:?}", model.status);
    model.play(Mode::Source);
    let source = dir.path().join("a.wav");
    model.open(&source);
    assert_eq!(model.export_errors.len(), 1, "only the user takes it away");
}

#[test]
fn an_old_file_that_cannot_come_back_is_named() {
    let dir = tempfile::tempdir().unwrap();
    let path = dir.path().join("a.vag");
    fs::write(&path, b"old").unwrap();
    let mut count = 0;
    let message = write_files_with(&[(path.clone(), b"new".to_vec())], &existing(std::slice::from_ref(&path)).unwrap(), &mut write_synced, &mut |from, to| {
        count += 1;
        if count > 1 { Err(io::Error::other("made to fail")) } else { fs::rename(from, to) }
    })
    .unwrap_err();
    let kept: Vec<PathBuf> = names(dir.path()).iter().map(|n| dir.path().join(n)).collect();
    assert_eq!(kept.len(), 1);
    assert_eq!(fs::read(&kept[0]).unwrap(), b"old");
    assert!(message.contains(&kept[0].display().to_string()), "{message}");
}

#[test]
fn a_folder_or_a_missing_folder_is_refused() {
    let dir = tempfile::tempdir().unwrap();
    let right = dir.path().join("a_R.vag");
    fs::create_dir(&right).unwrap();
    let files = [(dir.path().join("a_L.vag"), vec![1]), (right.clone(), vec![2])];
    assert!(existing(&[right]).unwrap_err().contains("not a regular file"));
    assert!(write_files(&files, &[]).unwrap_err().contains("not a regular file"));
    assert_eq!(names(dir.path()), ["a_R.vag"]);
    assert!(write_files(&[(dir.path().join("none").join("a.vag"), vec![1])], &[]).is_err());
}

// ---- whole blocks of a VAG -------------------------------------------------

/// An opened VAG file of whole blocks.
fn open_vag(dir: &Path, samples: &[i16], loop_range: Option<(u64, u64)>) -> Model {
    let mut model = open(dir, "a.vag", &encode_vag_channel(samples, 44_100, "a", loop_range).unwrap(), NoDevice);
    model.set_stem("b".into());
    model
}

/// The samples before and after the export.
fn exported(dir: &Path, model: &mut Model) -> (Vec<i16>, Vec<i16>) {
    model.export();
    model.answer(true);
    wait(model);
    assert!(model.status.1.starts_with("Wrote"), "{}", model.status.1);
    (model.sound.as_ref().unwrap().channels[0].clone(), decode_vag(&fs::read(dir.join("b.vag")).unwrap()).unwrap().0)
}

#[test]
fn blocks_of_another_encoder_stay_exact() {
    let mut x = 7u32;
    let mut random = || {
        x = x.wrapping_mul(1_103_515_245).wrapping_add(12_345);
        (x >> 16) as u8
    };
    let mut file = encode_vag_channel(&tone(28 * 300, 0.11), 44_100, "a", None).unwrap();
    let mut changed = 0;
    for block in file[48..].chunks_exact_mut(16).skip(1).filter(|block| block[1] == 0) {
        block[0] = random() % 5 << 4 | random() % 13;
        block[2..].fill_with(&mut random);
        changed += 1;
    }
    assert!(changed > 290);
    let (samples, rate) = decode_vag(&file).unwrap();
    let again = encode_vag_channel(&samples, rate, "a", None).unwrap();
    assert!(decode_vag(&again).unwrap().0 == samples);
}

#[test]
fn a_whole_block_cut_keeps_a_loud_high_sine() {
    let dir = tempfile::tempdir().unwrap();
    // The hard case: behind the cut it need not become the same again.
    let sine: Vec<i16> = (0..28 * 400).map(|i| (30_000.0 * (f64::from(i) * 9000.0 / 44_100.0 * std::f64::consts::TAU).sin()) as i16).collect();
    let mut model = open_vag(dir.path(), &sine, None);
    model.selection = 2800..3080;
    model.delete();
    assert!(!model.is_shifted());
    let (before, after) = exported(dir.path(), &mut model);
    assert!(before[..2800] == after[..2800]);
    let power = |samples: &mut dyn Iterator<Item = f64>| samples.map(|s| s * s).sum::<f64>();
    let signal = power(&mut before[2800..].iter().map(|&s| f64::from(s)));
    let noise = power(&mut before[2800..].iter().zip(&after[2800..]).map(|(&a, &b)| f64::from(a) - f64::from(b)));
    let ratio = 10.0 * (signal / noise.max(1.0)).log10();
    assert!(ratio >= 40.0, "{ratio} dB");
}

#[test]
fn a_paste_that_shifts_the_blocks_is_not_changed() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open_vag(dir.path(), &tone(2800, 0.11), None);
    let paste = |model: &mut Model, count: usize, to: std::ops::Range<usize>| {
        model.selection = 0..count;
        assert!(model.copy());
        model.selection = to;
        model.paste();
        (model.status.1.clone(), model.is_shifted())
    };
    let old = model.sound.as_ref().unwrap().channels[0].clone();
    // The window warns; the status only counts, whatever the export writes.
    assert_eq!(paste(&mut model, 275, 560..560), ("Pasted 275 samples".into(), true));
    let new = &model.sound.as_ref().unwrap().channels[0];
    assert!(new.len() == 3075 && new[..560] == old[..560] && new[560..835] == old[..275] && new[835..] == old[560..]);
    assert_eq!(model.selection, 560..835, "what was pasted, also with whole blocks");
    // Taking it out again puts the blocks right.
    model.delete();
    assert!(!model.is_shifted());
    model.undo();
    assert!(model.is_shifted());
    model.undo();
    assert!(!model.is_shifted() && model.is_vag());
    model.redo();
    assert!(model.is_shifted());
    model.undo();
    assert_eq!(paste(&mut model, 280, 560..560), ("Pasted 280 samples".into(), false));
    model.undo();
    assert_eq!(paste(&mut model, 275, 2800..2800), ("Pasted 275 samples".into(), false), "nothing follows");
    model.undo();
    assert_eq!(paste(&mut model, 28, 560..570), ("Pasted 28 samples".into(), true));
    let end = model.sound.as_ref().unwrap().len();
    assert_eq!(paste(&mut model, 275, end..end), ("Pasted 275 samples".into(), true), "it was so before");
    model.undo();
    model.undo();
    // The same number of samples goes back.
    model.selection = 560..835;
    model.delete();
    assert!(model.is_shifted());
    assert_eq!(paste(&mut model, 275, 560..560), ("Pasted 275 samples".into(), false));
}

#[test]
fn whole_blocks_are_for_an_opened_vag() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open_vag(dir.path(), &tone(2800, 0.11), None);
    assert!(model.whole_blocks() && model.step() == 28);
    assert_eq!((model.silence, model.silence_len()), (1000, 1008));
    model.silence = 5;
    assert_eq!(model.silence_len(), 28, "at least one block");
    model.insert_silence();
    assert_eq!(model.sound.as_ref().unwrap().len(), 2828);
    assert!(!model.is_shifted());
    model.set_whole_blocks(false);
    assert_eq!((model.step(), model.silence_len()), (1, 5));
    model.selection = 285..2828;
    assert_eq!(model.selection, 285..2828);
    // Once for what is selected now.
    model.set_whole_blocks(true);
    assert_eq!(model.selection, 280..2828);
    model.set_whole_blocks(false);
    model.open(&dir.path().join("a.vag"));
    assert!(model.whole_blocks(), "on for every file");
    // All of it can be kept, and what is behind the last cut.
    model.selection = 2520..2800;
    model.trim();
    assert_eq!((model.sound.as_ref().unwrap().len(), model.is_shifted()), (280, false));
    fs::write(dir.path().join("w.wav"), wav(1)).unwrap();
    model.open(&dir.path().join("w.wav"));
    assert_eq!((model.step(), model.silence_len()), (1, 5));
    model.selection = 100..385;
    model.delete();
    assert!(model.sound.as_ref().unwrap().len() == 2525 && !model.is_shifted());
}

#[test]
fn the_end_behind_an_exported_loop_is_known_exactly() {
    let dir = tempfile::tempdir().unwrap();
    let behind = Some("the sound behind the loop end, which was not exported");
    let looped = || {
        let mut model = open(dir.path(), "c.wav", &write_wav(&tone(2800, 0.11), 1, 22_050).unwrap(), NoDevice);
        (model.loop_on, model.loop_start, model.loop_end) = (true, "28".into(), "1400".into());
        model.set_stem("b".into());
        model
    };
    // A copy of the end, added before the export.
    let mut model = looped();
    model.selection = 2772..2800;
    assert!(model.copy());
    model.selection = 2800..2800;
    model.paste();
    exported(dir.path(), &mut model);
    assert_eq!(model.unsaved(), behind);
    model.undo();
    assert_eq!(model.unsaved(), None);
    // A cut right behind the loop end, after the export.
    let mut model = looped();
    exported(dir.path(), &mut model);
    assert_eq!(model.unsaved(), None);
    model.selection = 1400..1428;
    model.delete();
    assert_eq!(model.unsaved(), behind);
    model.undo();
    assert_eq!(model.unsaved(), None);
    // A longer one, and only a part put back.
    model.selection = 1400..1456;
    assert!(model.cut());
    model.selection = 1428..1456;
    assert!(model.copy());
    model.selection = 1400..1400;
    model.paste();
    assert_eq!(model.unsaved(), behind);
    model.undo();
    model.undo();
    assert_eq!(model.unsaved(), None);
    // Side by side: with nothing, less and more samples in front than in the file.
    let paste = |model: &mut Model, at: usize| {
        model.selection = 0..28;
        assert!(model.copy());
        model.selection = at..at;
        model.paste();
    };
    for (cut, added) in [(0, 0), (56, 0), (0, 56)] {
        // The block before the loop end is new, and so is something behind it.
        for behind_it in [0, 1400] {
            let mut model = looped();
            model.loop_on = false;
            if cut > 0 {
                model.selection = 100..100 + cut;
                model.delete();
            }
            if added > 0 {
                (model.selection, model.silence) = (100..100, added);
                model.insert_silence();
            }
            let end = 1400 + added - cut;
            (model.selection, model.silence) = (end - 28..end, 28);
            model.insert_silence();
            (model.loop_on, model.loop_start, model.loop_end) = (true, "28".into(), end.to_string());
            paste(&mut model, end + behind_it);
            exported(dir.path(), &mut model);
            let case = format!("{cut} {added} {behind_it}");
            assert_eq!(model.unsaved(), behind, "{case}");
            model.undo();
            assert_eq!((model.loop_end.clone(), model.unsaved()), (end.to_string(), None), "{case}");
            model.redo();
            assert_eq!(model.unsaved(), behind, "{case}");
            model.undo();
            // A cut at its beginning or its end is in no file.
            for cut in [end..end + 28, end + 1372..end + 1400] {
                model.selection = cut;
                model.delete();
                assert_eq!(model.unsaved(), behind, "{case}");
                model.undo();
                assert_eq!(model.unsaved(), None, "{case}");
            }
        }
    }
    // The end was silence at the export; the samples of the file come back.
    let mut model = looped();
    (model.selection, model.silence) = (1400..2800, 1400);
    model.insert_silence();
    exported(dir.path(), &mut model);
    assert_eq!(model.unsaved(), behind);
    model.undo();
    assert!(!model.is_edited() && model.unsaved().is_none());
    // The same end as at the export.
    model.selection = 1400..1428;
    model.delete();
    exported(dir.path(), &mut model);
    assert_eq!(model.unsaved(), None);
    model.selection = 1400..1428;
    model.delete();
    assert_eq!(model.unsaved(), behind);
}

#[test]
fn an_edited_vag_is_exported_without_typing_a_name() {
    let dir = tempfile::tempdir().unwrap();
    let file = encode_vag_channel(&tone(2800, 0.11), 22_050, "bell", None).unwrap();
    let mut model = open(dir.path(), "a.vag", &file, NoDevice);
    let to = |name: &str| Ok(vec![dir.path().join(name)]);
    assert_eq!(model.outputs(), to("a.wav"), "the decoded sound keeps the name");
    model.selection = 0..28;
    model.delete();
    assert_eq!((model.outputs(), model.export_blocked()), (to("a_edited.vag"), None));
    model.export();
    wait(&mut model);
    assert!(model.status.1.starts_with("Wrote"), "{}", model.status.1);
    assert_eq!(names(dir.path()), ["a.vag", "a_edited.vag"]);
    assert_eq!(fs::read(dir.path().join("a.vag")).unwrap(), file);
    model.undo();
    assert_eq!(model.outputs(), to("a.wav"));
    model.redo();
    assert_eq!(model.outputs(), to("a_edited.vag"));
    // It is asked for like every other file.
    model.export();
    assert!(model.confirm.is_some());
    model.answer(false);
    // In another folder the name is free.
    let other = tempfile::tempdir().unwrap();
    model.set_folder(other.path().into());
    assert_eq!(model.outputs(), Ok(vec![other.path().join("a.vag")]));
    model.set_folder(dir.path().into());
    assert_eq!(model.outputs(), to("a_edited.vag"));
    // A name of the user stays, also one that cannot be written.
    model.set_stem("mine".into());
    model.undo();
    model.redo();
    assert_eq!(model.outputs(), to("mine.vag"));
    model.set_stem("a".into());
    model.undo();
    model.redo();
    assert_eq!(model.stem(), "a");
    assert!(model.export_blocked().unwrap().contains("the opened file itself"));
    // The next file has its own.
    model.open(&dir.path().join("a_edited.vag"));
    assert_eq!(model.outputs(), to("a_edited.wav"));
}

#[test]
fn a_blocked_export_says_why() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(1), NoDevice);
    assert_eq!(model.export_blocked(), None);
    let mut why = |act: &dyn Fn(&mut Model)| {
        act(&mut model);
        let text = model.export_blocked().unwrap();
        model.set_stem("a".into());
        (model.name, model.loop_on) = ("a".into(), false);
        assert_eq!(model.export_blocked(), None);
        text
    };
    assert!(why(&|m| m.set_stem(" ".into())).contains("type a file name"));
    assert!(why(&|m| m.set_stem("a?".into())).contains("cannot have the character"));
    assert!(why(&|m| m.name = "seventeen letters".into()).contains("the header holds 16"));
    assert!(why(&|m| (m.loop_on, m.loop_start) = (true, "5".into())).starts_with("loop: 5 is not a multiple"));
    model.export();
    assert_eq!(model.export_blocked().unwrap(), "an export is running");
    wait(&mut model);
    assert_eq!(model.export_blocked(), None);
}

#[test]
fn a_typed_name_never_changes_by_itself() {
    let (dir, other) = (tempfile::tempdir().unwrap(), tempfile::tempdir().unwrap());
    let file = encode_vag_channel(&tone(2800, 0.11), 22_050, "bell", None).unwrap();
    let edited = || {
        let mut model = open(dir.path(), "a.vag", &file, NoDevice);
        model.selection = 0..28;
        model.delete();
        assert_eq!(model.stem(), "a_edited");
        model.set_stem("mine".into());
        model.set_folder(other.path().into());
        assert_eq!(model.stem(), "mine");
        model
    };
    // In the other folder "a" is proposed, so the name of the first folder is typed.
    let mut model = edited();
    model.set_stem("a_edited".into());
    model.selection = 0..28;
    model.delete();
    assert_eq!(model.stem(), "a_edited");
    model.undo();
    model.redo();
    model.set_folder(dir.path().into());
    model.set_folder(other.path().into());
    assert_eq!(model.stem(), "a_edited");
    // The proposal of that folder is automatic again.
    let mut model = edited();
    model.set_stem("a".into());
    model.set_folder(dir.path().into());
    assert_eq!((model.stem(), model.export_blocked()), ("a_edited", None));
    // Typed, and set back to the proposal.
    model.set_stem("x".into());
    model.undo();
    assert_eq!(model.stem(), "x");
    model.redo();
    model.set_stem("a_edited".into());
    model.undo();
    assert_eq!(model.stem(), "a");
    // The next file has its own name.
    model.set_stem("x".into());
    model.open(&dir.path().join("a.vag"));
    assert_eq!(model.stem(), "a");
    model.selection = 0..28;
    model.delete();
    assert_eq!(model.stem(), "a_edited");
}

#[test]
fn a_wav_holds_all_samples() {
    let dir = tempfile::tempdir().unwrap();
    for channels in [1, 2] {
        let mut model = open(dir.path(), "a.wav", &wav(channels), NoDevice);
        (model.loop_on, model.loop_start, model.loop_end) = (true, "28".into(), "1400".into());
        model.set_format(Format::Wav);
        assert_eq!(model.outputs(), Ok(vec![dir.path().join("a_edited.wav")]), "one file, not the opened one");
        model.selection = 0..5;
        model.delete();
        // A loop that is on no blocks does not matter to a WAV.
        assert!(model.loop_range().is_err());
        model.set_stem(format!("out{channels}"));
        assert_eq!(model.export_blocked(), None);
        model.export();
        let sound = model.sound.as_ref().unwrap();
        let written = Sound::open(&dir.path().join(format!("out{channels}.wav"))).unwrap();
        assert_eq!((written.channels.len(), written.rate), (usize::from(channels), sound.rate));
        assert_eq!(written.channels, sound.channels);
    }
}

#[test]
fn a_wav_saves_what_is_behind_the_loop_end() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(2), NoDevice);
    (model.loop_on, model.loop_start, model.loop_end) = (true, "28".into(), "1400".into());
    let len = model.sound.as_ref().unwrap().len();
    model.selection = 2000..2100;
    model.delete();
    model.set_stem("b".into());
    model.export();
    wait(&mut model);
    assert_eq!(model.unsaved(), Some("the sound behind the loop end, which was not exported"));
    model.set_format(Format::Wav);
    model.export();
    assert_eq!((model.sound.as_ref().unwrap().len(), model.unsaved()), (len - 100, None));
    let written = Sound::open(&dir.path().join("b.wav")).unwrap();
    assert_eq!(written.channels, model.sound.as_ref().unwrap().channels);
    // The loop is only in the VAG.
    model.loop_end = "1428".into();
    assert_eq!(model.unsaved(), Some("the loop"));
    model.loop_end = "1400".into();
    // Another edit is in neither, and undo leads back to both.
    model.selection = 2000..2028;
    model.delete();
    assert_eq!(model.unsaved(), Some("the sound behind the loop end, which was not exported"));
    model.undo();
    assert_eq!(model.unsaved(), None);
}

#[test]
fn a_wav_alone_does_not_save_a_loop() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(1), NoDevice);
    model.selection = 0..28;
    model.delete();
    (model.loop_on, model.loop_start, model.loop_end) = (true, "28".into(), "1400".into());
    model.set_format(Format::Wav);
    assert_eq!(model.unsaved(), Some("the edits and the loop"));
    model.export();
    assert_eq!(model.unsaved(), Some("the loop"));
    model.loop_on = false;
    assert_eq!(model.unsaved(), None);
    // A failed export saves nothing.
    model.selection = 0..28;
    model.delete();
    model.set_folder(dir.path().join("none"));
    model.export();
    assert!(!model.export_errors.is_empty());
    assert_eq!(model.unsaved(), Some("the edits"));
}

// The original encoder chose the sound blocks before setting the loop flags.
// Mark them here without asking the current encoder to improve the join.
fn old_loop(samples: &[i16], start: usize) -> Vec<u8> {
    let mut file = encode_vag_channel(samples, 22_050, "bell", None).unwrap();
    file.truncate(file.len() - vagconv::VAG_BLOCK_SIZE); // remove the terminator
    let size = (file.len() - vagconv::VAG_HEADER_SIZE) as u32;
    file[12..16].copy_from_slice(&size.to_be_bytes());
    let blocks = file[vagconv::VAG_HEADER_SIZE + vagconv::VAG_BLOCK_SIZE..]
        .chunks_exact_mut(vagconv::VAG_BLOCK_SIZE);
    for (i, block) in blocks.enumerate() {
        block[1] = 2;
        if i * 28 == start { block[1] |= 4; }
        if (i + 1) * 28 == samples.len() { block[1] |= 1; }
    }
    file
}

#[test]
fn unchanged_loop_keeps_old_and_new_blocks_over_five_exports() {
    let pcm = tone(1400, 0.11);
    let old = old_loop(&pcm, 280);
    // Set a new loop on an opened VAG, then reopen the actual GUI export.
    let first = tempfile::tempdir().unwrap();
    let no_loop = encode_vag_channel(&pcm, 22_050, "bell", None).unwrap();
    let mut model = open(first.path(), "source.vag", &no_loop, NoDevice);
    (model.loop_on, model.loop_start, model.loop_end) = (true, "280".into(), "1400".into());
    model.set_format(Format::Vag);
    model.set_stem("looped".into());
    model.export();
    wait(&mut model);
    let new = fs::read(first.path().join("looped.vag")).unwrap();
    assert_eq!(vag_info(&new).unwrap().loop_range, Some((280, 1400)));
    assert_ne!(old, new, "the older join must be one the encoder would change");
    for original in [old, new] {
        let dir = tempfile::tempdir().unwrap();
        let mut model = open(dir.path(), "a.vag", &original, NoDevice);
        for n in 1..=5 {
            model.set_format(Format::Vag);
            model.set_stem(format!("pass{n}"));
            model.export();
            wait(&mut model);
            let path = dir.path().join(format!("pass{n}.vag"));
            assert_eq!(fs::read(&path).unwrap(), original, "export {n}");
            model.open(&path);
        }
        // A header rename alone cannot change the old join either.
        model.set_format(Format::Vag);
        model.set_stem("named".into());
        model.name = "x".into();
        model.export();
        wait(&mut model);
        let renamed = fs::read(dir.path().join("named.vag")).unwrap();
        assert_eq!(vag_info(&renamed).unwrap().name, "x");
        assert_eq!(renamed[..0x20], original[..0x20]);
        assert_eq!(renamed[vagconv::VAG_HEADER_SIZE..], original[vagconv::VAG_HEADER_SIZE..]);
    }
}

fn export_intro_effect_and_undo(effect: Effect) -> (Vec<i16>, Vec<i16>) {
    let original = old_loop(&tone(1400, 0.11), 280);
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.vag", &original, NoDevice);
    // Six whole blocks in the intro. The loop markers never move.
    model.selection = 0..168;
    model.apply_effect(effect);
    assert_eq!(model.loop_range(), Ok(Some((280, 1400))));
    model.set_format(Format::Vag);
    model.set_stem("edited".into());
    model.export();
    wait(&mut model);
    let file = fs::read(dir.path().join("edited.vag")).unwrap();
    assert!(file != original, "{effect} was lost");
    assert_eq!(vag_info(&file).unwrap().loop_range, Some((280, 1400)));
    model.undo();
    model.set_format(Format::Vag);
    model.set_stem("undone".into());
    model.export();
    wait(&mut model);
    assert_eq!(fs::read(dir.path().join("undone.vag")).unwrap(), original, "undo {effect}");
    (decode_vag(&original).unwrap().0, decode_vag(&file).unwrap().0)
}

#[test]
fn an_unchanged_loop_keeps_mute_until_undo() {
    let (_, edited) = export_intro_effect_and_undo(Effect::Mute);
    assert_eq!(edited[..168], [0; 168]);
}

#[test]
fn an_unchanged_loop_keeps_invert_until_undo() {
    let (source, edited) = export_intro_effect_and_undo(Effect::Invert);
    // An inverted signal has negative correlation with its source.
    let product: i64 = edited[..168].iter().zip(&source).map(|(&a, &b)| i64::from(a) * i64::from(b)).sum();
    assert!(product < 0, "the exported intro was not inverted");
}

#[test]
fn a_rate_change_survives_export_even_when_the_loop_numbers_stay_the_same() {
    let dir = tempfile::tempdir().unwrap();
    let original = old_loop(&tone(1400, 0.11), 280);
    let mut model = open(dir.path(), "a.vag", &original, NoDevice);
    model.new_rate = 22_051;
    model.change_rate();
    wait(&mut model);
    assert_eq!(model.loop_range(), Ok(Some((280, 1400))));
    model.set_format(Format::Vag);
    model.set_stem("rated".into());
    model.export();
    wait(&mut model);
    let file = fs::read(dir.path().join("rated.vag")).unwrap();
    let info = vag_info(&file).unwrap();
    assert_eq!((info.sample_rate, info.loop_range), (22_051, Some((280, 1400))));
}

#[test]
fn a_new_loop_preserves_a_matching_history() {
    let dir = tempfile::tempdir().unwrap();
    let mut samples = tone(1400, 0.11);
    // A silent block on each side of the jump leaves the same decoder history.
    samples[0..280].fill(0);
    samples[840..].fill(0);
    let file = encode_vag_channel(&samples, 22_050, "bell", None).unwrap();
    let mut model = open(dir.path(), "a.vag", &file, NoDevice);
    (model.loop_on, model.loop_start, model.loop_end) = (true, "280".into(), "1400".into());
    model.set_format(Format::Vag);
    model.export();
    wait(&mut model);
    let saved = fs::read(dir.path().join("a_edited.vag")).unwrap();
    let before = decode_vag(&file).unwrap().0;
    assert_eq!(&before[278..280], &before[1398..1400]);
    assert_eq!(decode_vag(&saved).unwrap().0, before);
    let repeat: Vec<_> = VagPlayer::new(&saved).unwrap().skip(50).take(40).flatten().collect();
    assert_eq!(repeat, before[280..]);
}

#[test]
fn a_new_loop_limits_first_play_error_and_improves_both_repeats() {
    let dir = tempfile::tempdir().unwrap();
    let samples = tone(2800, 0.11);
    let file = encode_vag_channel(&samples, 22_050, "bell", None).unwrap();
    let mut model = open(dir.path(), "a.vag", &file, NoDevice);
    assert_eq!((model.format(), model.stem()), (Format::Wav, "a"));
    (model.loop_on, model.loop_start, model.loop_end) = (true, "280".into(), "1400".into());
    assert_eq!(model.unsaved(), Some("the loop"));
    model.set_format(Format::Vag);
    assert_eq!(model.stem(), "a_edited", "never over the opened file");
    model.export();
    wait(&mut model);
    assert_eq!(model.unsaved(), None);
    let new = fs::read(dir.path().join("a_edited.vag")).unwrap();
    assert_eq!(vag_info(&new).unwrap().loop_range, Some((280, 1400)));
    let old = decode_vag(&file).unwrap().0;
    let previous = old_loop(&old[..1400], 280);
    let play = |bytes: &[u8]| VagPlayer::new(bytes).unwrap().take(50 + 2 * 40).flatten().collect::<Vec<_>>();
    let (before, after) = (play(&previous), play(&new));
    assert_eq!(before[..1400], old[..1400]);
    assert_eq!(after[..280], old[..280]);
    assert_eq!(after[840..1400], old[840..1400]);
    let peak = |a: &[i16], b: &[i16]| a.iter().zip(b).map(|(&x, &y)| (i32::from(x) - i32::from(y)).abs()).max().unwrap();
    let rms = |a: &[i16], b: &[i16]| {
        let sum: f64 = a.iter().zip(b).map(|(&x, &y)| (f64::from(x) - f64::from(y)).powi(2)).sum();
        (sum / a.len() as f64).sqrt()
    };
    // The bell measured 990 at entry, 2626 peak and 234.94 RMS overall.
    // Each repeat measured 1055.95 RMS with the old flags and 262.67 here.
    assert!(peak(&after[280..308], &old[280..308]) <= 1000);
    assert!(peak(&after[..1400], &old[..1400]) <= 2650);
    assert!(rms(&after[..1400], &old[..1400]) <= 238.0);
    for start in [1400, 2520] {
        let original = &old[280..1400];
        let was = rms(&before[start..start+1120], original);
        let now = rms(&after[start..start+1120], original);
        assert!(was > 1050.0 && now < 266.0 && now * 4.0 < was, "{was} -> {now}");
    }
    assert_eq!(fs::read(dir.path().join("a.vag")).unwrap(), file);
    // The next file starts with the proposal again.
    model.open(&dir.path().join("a_edited.vag"));
    assert_eq!((model.format(), model.unsaved()), (Format::Wav, None));
}

#[test]
fn the_loop_of_an_unedited_vag_can_be_changed() {
    let dir = tempfile::tempdir().unwrap();
    let file = encode_vag_channel(&tone(2800, 0.11), 22_050, "bell", Some((280, 2800))).unwrap();
    let mut model = open(dir.path(), "a.vag", &file, NoDevice);
    assert_eq!(model.unsaved(), None, "the loop of the file");
    model.move_loop(LoopEdge::End, 1400);
    assert_eq!((model.loop_range(), model.unsaved()), (Ok(Some((280, 1400))), Some("the loop")));
    assert!(model.is_vag() && !model.is_edited());
    model.loop_end = "2800".into();
    assert_eq!(model.unsaved(), None, "set back");
    model.loop_on = false;
    assert_eq!(model.unsaved(), Some("the loop"));
    model.loop_on = true;
    assert_eq!(model.unsaved(), None);
}

#[test]
fn a_vag_with_a_new_loop_is_played_with_it() {
    let dir = tempfile::tempdir().unwrap();
    let file = encode_vag_channel(&tone(2800, 0.11), 22_050, "bell", Some((280, 2800))).unwrap();
    let mut model = open(dir.path(), "a.vag", &file, Recorder::default());
    model.play(Mode::Encoded);
    assert!(!model.is_busy(), "the file itself");
    assert!(model.status.1.contains("loop 280 to 2800"), "{}", model.status.1);
    model.loop_end = "1400".into();
    model.play(Mode::Encoded);
    wait(&mut model);
    assert!(model.status.1.contains("loop 280 to 1400"), "{}", model.status.1);
}

#[test]
fn a_wav_has_a_largest_size() {
    // 36 bytes and the samples in 32 bits.
    for (channels, most) in [(1, 2_147_483_629), (2, 1_073_741_814)] {
        assert_eq!(check_wav(most, channels, 48_000), Ok(()));
        assert!(check_wav(most + 1, channels, 48_000).unwrap_err().contains("at most 4 GB"));
    }
    assert_eq!(check_wav(sound_edit::MAX_LEN as u64, 2, 48_000), Ok(()), "every edited sound fits");
    assert!(check_wav(u64::MAX, 2, 48_000).is_err());
    // The export asks for it before it does anything.
    let dir = tempfile::tempdir().unwrap();
    let file = encode_vag_channel(&tone(280, 0.11), 0x8000_0000, "", None).unwrap();
    let mut model = open(dir.path(), "a.vag", &file, NoDevice);
    assert!(model.export_blocked().unwrap().contains("cannot have the sample rate 2147483648 Hz"));
    model.export();
    assert!(model.export_errors.is_empty() && names(dir.path()) == ["a.vag"]);
    model.set_format(Format::Vag);
    assert_eq!(model.export_blocked(), None);
}

#[test]
fn the_format_and_the_proposed_name_go_together() {
    let dir = tempfile::tempdir().unwrap();
    let file = encode_vag_channel(&tone(2800, 0.11), 22_050, "bell", None).unwrap();
    let mut model = open(dir.path(), "a.vag", &file, NoDevice);
    for _ in 0..2 {
        assert_eq!(model.outputs(), Ok(vec![dir.path().join("a.wav")]));
        model.set_format(Format::Vag);
        assert_eq!(model.outputs(), Ok(vec![dir.path().join("a_edited.vag")]));
        model.set_format(Format::Wav);
    }
    model.set_stem("mine".into());
    for format in [Format::Vag, Format::Wav] {
        model.set_format(format);
        assert_eq!((model.stem(), model.export_blocked()), ("mine", None));
    }
}

#[test]
fn a_wrong_header_name_can_be_heard() {
    let dir = tempfile::tempdir().unwrap();
    let file = encode_vag_channel(&tone(2800, 0.11), 22_050, "bell", None).unwrap();
    for (name, bytes) in [("a.wav", wav(1)), ("b.vag", file)] {
        let mut model = open(dir.path(), name, &bytes, Recorder::default());
        (model.loop_on, model.loop_start, model.loop_end) = (true, "280".into(), "1400".into());
        model.name = "seventeen letters".into();
        for (format, mode) in [(Format::Vag, Mode::Encoded), (Format::Wav, Mode::Loop)] {
            model.set_format(format);
            model.play(mode);
            wait(&mut model);
            assert!(model.playing().is_some_and(|(playing, _)| playing == mode), "{}", model.status.1);
            assert!(model.status.1.contains("loop 280 to 1400"), "{}", model.status.1);
        }
        model.set_format(Format::Vag);
        assert!(model.export_blocked().unwrap().contains("the header holds 16"));
        // A wrong loop can still not be played.
        model.loop_start = "5".into();
        model.play(Mode::Encoded);
        assert!(model.playing().is_none() && model.status.1.starts_with("loop: 5 is not a multiple"), "{}", model.status.1);
    }
}

#[test]
fn the_loop_of_the_opened_file_is_safe_after_an_edit() {
    let dir = tempfile::tempdir().unwrap();
    // Silence for silence leaves the loop; a deletion moves it.
    for (cut, own) in [(false, "280"), (true, "252")] {
        let mut model = open_vag(dir.path(), &tone(2800, 0.11), Some((280, 2800)));
        (model.selection, model.silence) = (0..28, 28);
        if cut {
            model.delete();
        } else {
            model.insert_silence();
        }
        assert_eq!((model.loop_start.as_str(), model.unsaved()), (own, Some("the edits")));
        model.loop_start = "308".into();
        assert_eq!(model.unsaved(), Some("the edits and the loop"));
        exported(dir.path(), &mut model);
        assert_eq!(model.unsaved(), None);
        // Back to the loop of the opened file, and the samples in a WAV.
        model.loop_start = own.into();
        model.set_format(Format::Wav);
        model.set_stem(format!("c{own}"));
        model.export();
        assert_eq!(model.unsaved(), None, "{own}");
        model.loop_start = "308".into();
        assert_eq!(model.unsaved(), None, "the loop of the VAG");
        model.loop_start = "336".into();
        assert_eq!(model.unsaved(), Some("the loop"), "in no file");
        model.loop_on = false;
        assert_eq!(model.unsaved(), Some("the loop"), "both files have one");
    }
}

#[test]
fn a_loop_that_moved_after_an_export_is_safe() {
    let dir = tempfile::tempdir().unwrap();
    // Silence in front of silence: the sound still begins like the exported VAG.
    for (name, samples) in [("a.wav", vec![0; 2800]), ("b.wav", tone(2800, 0.11))] {
        let mut model = open(dir.path(), name, &write_wav(&samples, 1, 22_050).unwrap(), NoDevice);
        let lost = |model: &mut Model, start: &str| {
            model.loop_start = start.into();
            model.unsaved()
        };
        (model.loop_on, model.loop_start, model.loop_end) = (true, "280".into(), "1400".into());
        model.export();
        wait(&mut model);
        assert_eq!(model.unsaved(), None);
        (model.selection, model.silence) = (0..0, 28);
        model.insert_silence();
        assert_eq!(model.loop_range(), Ok(Some((308, 1428))));
        model.set_format(Format::Wav);
        model.set_stem(format!("{name} saved"));
        model.export();
        assert_eq!(model.unsaved(), None, "{name}: moved");
        assert_eq!(lost(&mut model, "336"), Some("the loop"), "{name}: a third loop");
        (model.loop_start, model.loop_end) = ("280".into(), "1400".into());
        assert_eq!(model.unsaved(), None, "{name}: as it is in the VAG");
        (model.loop_start, model.loop_end) = ("308".into(), "1428".into());
        model.undo();
        assert_eq!((model.loop_range(), model.unsaved()), (Ok(Some((280, 1400))), None), "{name}: undone");
        assert_eq!(lost(&mut model, "336"), Some("the loop"), "{name}");
        model.loop_start = "280".into();
        model.redo();
        assert_eq!((model.loop_range(), model.unsaved()), (Ok(Some((308, 1428))), None), "{name}: done again");
    }
}

#[test]
fn no_export_is_no_vag_without_a_loop() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open_vag(dir.path(), &tone(2800, 0.11), Some((280, 2800)));
    for edited in [false, true] {
        if edited {
            model.loop_on = true;
            model.selection = 0..28;
            model.delete();
            model.set_format(Format::Wav);
            model.export();
            assert_eq!(model.unsaved(), None);
            // The start of the opened file and the moved end: the loop of neither.
            (model.loop_start, model.loop_end) = ("280".into(), "2772".into());
            assert_eq!(model.unsaved(), Some("the loop"));
        }
        model.loop_on = false;
        assert_eq!(model.unsaved(), Some("the loop"), "edited: {edited}");
    }
}

#[test]
fn an_effect_is_one_step_on_the_selection_or_on_everything() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open_vag(dir.path(), &tone(2800, 0.11), Some((280, 2800)));
    model.selection = 0..28;
    let old = seen(&model);
    model.apply_effect(Effect::Invert);
    assert_eq!(model.status, (Level::Good, "Invert on 28 samples".into()));
    assert!(model.is_treated() && !model.is_shifted() && !model.is_vag());
    model.undo();
    assert!(!model.is_treated() && model.is_vag() && seen(&model) == old);
    model.selection = 0..0;
    model.apply_effect(Effect::Volume(-6.0));
    assert_eq!(model.status.1, "Volume -6.0 dB on 2800 samples. The loop has changed with it");
    assert_eq!((model.loop_range(), model.unsaved()), (Ok(Some((280, 2800))), Some("the edits")));
    model.undo();
    // Silence is not compressed twice.
    model.selection = 28..56;
    model.apply_effect(Effect::Mute);
    assert!(!model.is_treated() && !model.is_vag());
}

#[test]
fn an_effect_without_a_change_leaves_the_vag_as_it_is() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open_vag(dir.path(), &[0; 2800], None);
    for effect in [Effect::Volume(6.0), Effect::Normalize(-1.0), Effect::Mute, Effect::RemoveOffset, Effect::Reverse] {
        model.apply_effect(effect);
        assert_eq!(model.status, (Level::Info, "Nothing changed".into()), "{effect}");
        assert!(model.is_vag() && model.undo_name().is_none() && model.unsaved().is_none(), "{effect}");
    }
}

#[test]
fn an_effect_clips_only_when_it_may() {
    let dir = tempfile::tempdir().unwrap();
    let path = write_wav(&[20_000, -20_000, 100, 0].repeat(700), 1, 22_050).unwrap();
    let mut model = open(dir.path(), "a.wav", &path, NoDevice);
    model.apply_effect(Effect::Volume(6.0));
    assert!(model.status.0 == Level::Bad && model.status.1.contains("1400 samples would be too loud"), "{}", model.status.1);
    assert!(model.undo_name().is_none());
    model.allow_clipping = true;
    model.apply_effect(Effect::Volume(6.0));
    assert_eq!(model.status, (Level::Good, "Volume +6.0 dB on 2800 samples. 1400 were too loud and are cut off".into()));
    // The next file starts with the switch off.
    model.open(&dir.path().join("a.wav"));
    assert!(!model.allow_clipping);
}

#[test]
fn an_effect_half_inside_the_loop_leaves_it_in_place() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &write_wav(&tone(2800, 0.11), 1, 22_050).unwrap(), NoDevice);
    (model.loop_on, model.loop_start, model.loop_end) = (true, "280".into(), "1400".into());
    for part in [0..560, 1120..2800] {
        model.selection = part.clone();
        model.apply_effect(Effect::Invert);
        assert_eq!(model.status.1, format!("Invert on {} samples. The loop has changed with it", part.len()));
        assert_eq!((model.loop_range(), model.unsaved()), (Ok(Some((280, 1400))), Some("the edits and the loop")));
        assert_eq!(model.selection, part);
        model.undo();
        assert_eq!((model.loop_range(), model.unsaved()), (Ok(Some((280, 1400))), Some("the loop")));
    }
}

#[test]
fn reversed_samples_warn_where_they_are_now() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open_vag(dir.path(), &tone(2800, 0.11), None);
    model.selection = 1400..2800;
    model.apply_effect(Effect::Mute);
    model.selection = 0..0;
    model.apply_effect(Effect::Reverse);
    for (part, warns) in [(1400..2800, true), (0..1400, false)] {
        model.selection = part;
        model.trim();
        assert_eq!((model.is_treated(), model.sound.as_ref().unwrap().len()), (warns, 1400));
        model.undo();
        assert!(model.is_treated());
    }
}

#[test]
fn an_effect_behind_the_exported_loop_is_not_mistaken_for_a_cut() {
    let dir = tempfile::tempdir().unwrap();
    let behind = Some("the sound behind the loop end, which was not exported");
    for effect in [Effect::Invert, Effect::Mute, Effect::Reverse] {
        let mut model = open(dir.path(), "a.wav", &write_wav(&tone(2800, 0.11), 1, 22_050).unwrap(), NoDevice);
        (model.loop_on, model.loop_start, model.loop_end) = (true, "28".into(), "1400".into());
        // An edit in front, so that the sound is never again the opened one.
        model.selection = 0..28;
        model.apply_effect(Effect::Invert);
        model.selection = 1400..1428;
        model.apply_effect(effect);
        model.set_stem(format!("{effect}"));
        model.export();
        wait(&mut model);
        assert_eq!(model.unsaved(), behind, "{effect}: in no file");
        model.selection = 1400..1428;
        model.delete();
        assert_eq!(model.unsaved(), behind, "{effect}: a cut behind the loop");
        model.undo();
        assert_eq!(model.unsaved(), behind, "{effect}");
        model.undo();
        assert_eq!(model.unsaved(), None, "{effect}: the opened file has the end");
        model.redo();
        assert_eq!(model.unsaved(), behind, "{effect}: again");
        model.undo();
        // An export with the untouched end, and the effect after it.
        model.set_stem(format!("{effect} 2"));
        model.export();
        wait(&mut model);
        assert_eq!(model.unsaved(), None, "{effect}: untouched");
        model.selection = 1400..1428;
        model.apply_effect(effect);
        assert_eq!(model.unsaved(), behind, "{effect}: after the export");
        model.undo();
        assert_eq!(model.unsaved(), None, "{effect}");
    }
}

#[test]
fn a_crossfade_blends_samples_before_the_loop_into_its_end() {
    let dir = tempfile::tempdir().unwrap();
    // At its highest at the loop start and near its lowest at the end.
    let samples: Vec<i16> = (0..2940).map(|i| (10_000.0 * ((f64::from(i) - 2800.0) * 0.11).cos()) as i16).collect();
    let mut model = open(dir.path(), "a.wav", &write_wav(&samples, 1, 22_050).unwrap(), NoDevice);
    (model.loop_on, model.loop_start, model.loop_end) = (true, "2800".into(), "2940".into());
    // Measure the edit before compression. A good loop encoder can make
    // the first block identical across passes even without this edit.
    let step = |s: &[i16]| (i32::from(s[2939]) - i32::from(s[2800])).abs();
    assert!(step(&samples) > 19_000);
    model.set_crossfade(141);
    model.crossfade_loop();
    assert!(model.status.0 == Level::Bad && model.status.1.contains("1 to 140"), "{}", model.status.1);
    model.set_crossfade(84);
    model.crossfade_loop();
    assert_eq!(model.status.1, "Crossfade of 84 samples at the join. The loop has changed with it");
    let after = &model.sound.as_ref().unwrap().channels[0];
    assert_eq!(after[..2856], samples[..2856]);
    let middle = (f64::from(samples[2897]) + f64::from(samples[2757])) / 2.0;
    assert_eq!(after[2897], middle.round() as i16);
    assert_eq!(after[2939], samples[2799]);
    assert!(step(after) < 64);
    assert_eq!(model.loop_range(), Ok(Some((2800, 2940))));
}

#[test]
fn mono_is_exported_as_one_file_and_is_new() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(2), NoDevice);
    assert_eq!((model.outputs().unwrap().len(), model.crossfade()), (2, 220));
    model.to_mono();
    assert_eq!((model.status.1.as_str(), model.unsaved()), ("Stereo to mono", Some("the edits")));
    assert_eq!(model.outputs().unwrap().len(), 1);
    model.to_mono();
    assert_eq!(model.status, (Level::Info, "Nothing changed".into()));
    // The opened file does not have the end in one channel.
    (model.loop_on, model.loop_start, model.loop_end) = (true, "28".into(), "1400".into());
    model.export();
    wait(&mut model);
    assert_eq!(model.unsaved(), Some("the sound behind the loop end, which was not exported"));
    model.undo();
    assert_eq!(model.outputs().unwrap().len(), 2);
}

#[test]
fn a_crossfade_in_a_vag_warns() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open_vag(dir.path(), &tone(2800, 0.11), Some((560, 2800)));
    model.crossfade_loop();
    assert!(model.is_treated() && !model.is_shifted(), "{}", model.status.1);
    model.undo();
    assert!(!model.is_treated() && model.is_vag());
}

#[test]
fn undo_of_mono_brings_the_pair_back() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(2), NoDevice);
    (model.loop_on, model.loop_start, model.loop_end) = (true, "280".into(), "2800".into());
    model.set_stem("b".into());
    let names = |model: &Model| model.outputs().unwrap().iter().map(|p| p.file_name().unwrap().to_str().unwrap().to_owned()).collect::<Vec<_>>();
    let (old, pair) = (seen(&model), names(&model));
    assert_eq!(pair, ["b_L.vag", "b_R.vag"]);
    model.to_mono();
    assert_eq!(names(&model), ["b.vag"]);
    model.set_format(Format::Wav);
    assert_eq!(names(&model), ["b.wav"]);
    model.set_format(Format::Vag);
    assert_eq!((names(&model), model.loop_range()), (vec!["b.vag".to_owned()], Ok(Some((280, 2800)))));
    model.undo();
    assert_eq!((names(&model), seen(&model) == old), (pair, true));
    model.redo();
    assert_eq!((names(&model), model.loop_range()), (vec!["b.vag".to_owned()], Ok(Some((280, 2800)))));
}

#[test]
fn another_rate_is_a_step_with_everything_that_hangs_on_it() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open_vag(dir.path(), &tone(2800, 0.11), Some((560, 2800)));
    assert_eq!((model.new_rate, model.crossfade()), (44_100, 441));
    model.change_rate();
    assert_eq!(model.status, (Level::Info, "Nothing changed".into()));
    model.new_rate = 22_050;
    model.change_rate();
    wait(&mut model);
    assert_eq!(model.status.1, "Sample rate 22050 Hz, 1400 samples. The loop 560 to 2800 became 280 to 1400");
    assert_eq!((model.sound.as_ref().unwrap().rate, model.loop_range(), model.crossfade()), (22_050, Ok(Some((280, 1400))), 220));
    assert!(model.is_treated() && !model.is_vag() && !model.is_shifted());
    assert_eq!(model.unsaved(), Some("the edits"), "the loop is that of the file");
    model.export();
    wait(&mut model);
    assert_eq!(vag_info(&fs::read(dir.path().join("b.vag")).unwrap()).unwrap().sample_rate, 22_050);
    assert_eq!(model.unsaved(), None);
    model.set_crossfade(50);
    model.undo();
    assert_eq!((model.new_rate, model.crossfade(), model.loop_range()), (44_100, 50, Ok(Some((560, 2800)))));
    assert!(model.is_vag() && !model.is_treated());
}

#[test]
fn another_rate_says_what_happens_to_the_loop() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open_vag(dir.path(), &tone(2800, 0.11), Some((280, 2800)));
    model.new_rate = 48_000;
    let (old, moved) = model.rated_loop().unwrap();
    assert_eq!((old, moved.range, moved.exact), (280..2800, Some(308..3024), false));
    model.change_rate();
    wait(&mut model);
    assert_eq!(model.status.1, "Sample rate 48000 Hz, 3048 samples. The loop 280 to 2800 became 308 to 3024, the nearest blocks, so its join can click");
    assert_eq!((model.loop_range(), model.export_blocked()), (Ok(Some((308, 3024))), None));
    // 24 samples are left behind the loop, and no file has them.
    model.export();
    wait(&mut model);
    assert_eq!(model.unsaved(), Some("the sound behind the loop end, which was not exported"));
    model.undo();
    assert_eq!((model.loop_range(), model.is_vag()), (Ok(Some((280, 2800))), true));
    // Both ends at 56.
    (model.loop_start, model.loop_end) = ("280".into(), "308".into());
    model.new_rate = 8000;
    assert_eq!(model.rated_loop().unwrap().1.range, None);
    model.change_rate();
    wait(&mut model);
    assert!(!model.loop_on && model.status.1.contains("Both ends of the loop 280 to 308 would be the same block. Nothing of the loop is left, so it is off"), "{}", model.status.1);
}

#[test]
fn nothing_else_happens_while_the_rate_changes() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(1), Recorder::default());
    let len = model.sound.as_ref().unwrap().len();
    model.selection = 0..28;
    model.delete();
    model.play(Mode::Selection);
    model.new_rate = 11_025;
    model.change_rate();
    assert!(model.is_converting() && model.is_busy() && !model.is_exporting());
    assert!(model.playing().is_none() && model.status.1.contains("Changing the sample rate to 11025 Hz"));
    let before = seen(&model);
    // Also a second click.
    for act in [Model::delete, Model::undo, Model::insert_silence, Model::change_rate] as [fn(&mut Model); 4] {
        act(&mut model);
        assert!(model.is_converting() && seen(&model) == before && model.status.1.contains("still changing the sample rate"));
    }
    model.export();
    assert!(!model.is_exporting() && model.status.1.contains("the sample rate is being changed"));
    model.play_or_stop();
    model.play(Mode::Encoded);
    assert!(model.playing().is_none() && model.is_converting());
    let opened = model.opened;
    model.open(&dir.path().join("a.wav"));
    assert!(model.opened == opened && model.status.1.contains("open the file when that is done"));
    // A question about old files from before starts no export.
    model.confirm = Some(Vec::new());
    model.answer(true);
    assert!(!model.is_exporting() && model.status.1.contains("nothing was written"));
    assert_eq!(model.unsaved(), Some("the edits"));
    wait(&mut model);
    let sound = model.sound.as_ref().unwrap();
    assert_eq!((sound.rate, sound.len(), model.undo_name()), (11_025, (len - 28).div_ceil(2), Some("Sample rate")));
    assert!(!model.is_converting() && !dir.path().join("a.vag").exists());
    model.undo();
    model.undo();
    assert_eq!(model.unsaved(), None, "one step for the rate and one for the cut");
}

#[test]
fn what_clips_at_another_rate_is_refused_at_the_end() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(1), NoDevice);
    model.new_rate = 48_000;
    model.volume = 24.0;
    model.allow_clipping = true;
    model.apply_effect(Effect::Volume(24.0));
    model.allow_clipping = false;
    let before = seen(&model);
    model.change_rate();
    // Not what is switched on later.
    model.allow_clipping = true;
    wait(&mut model);
    assert!(model.status.0 == Level::Bad && seen(&model) == before, "{}", model.status.1);
    model.change_rate();
    wait(&mut model);
    assert!(model.status.1.contains("samples were too loud and are cut off") && model.sound.as_ref().unwrap().rate == 48_000);
}

#[test]
fn the_loop_of_the_preview_comes_out() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open_vag(dir.path(), &tone(2800, 0.11), Some((560, 2800)));
    model.new_rate = 22_050;
    let shown = model.rated_loop().unwrap().1.range.unwrap();
    model.change_rate();
    assert!(model.is_converting());
    model.move_loop(LoopEdge::End, 1400);
    assert_eq!(model.loop_range(), Ok(Some((560, 2800))), "the handles are locked");
    // Nor by what stands in the fields, whole or half typed.
    for end in ["1400", "14x"] {
        model.loop_end = end.into();
        wait(&mut model);
        assert_eq!(model.loop_range(), Ok(Some((shown.start as u64, shown.end as u64))));
        assert_eq!(model.sound.as_ref().unwrap().rate, 22_050);
        model.undo();
        assert_eq!(model.loop_range(), Ok(Some((560, 2800))));
        model.new_rate = 22_050;
        model.change_rate();
    }
    wait(&mut model);
    model.move_loop(LoopEdge::End, 700);
    assert_eq!(model.loop_range(), Ok(Some((280, 700))));
}

#[test]
fn a_set_crossfade_stays_at_every_rate() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open_vag(dir.path(), &tone(2800, 0.11), None);
    let to = |model: &mut Model, rate| {
        model.new_rate = rate;
        model.change_rate();
        wait(model);
        model.crossfade()
    };
    assert_eq!((to(&mut model, 22_050), to(&mut model, 48_000)), (220, 480), "10 ms");
    model.undo();
    model.undo();
    // It is the proposal at the next rate, but the user has set it.
    model.set_crossfade(220);
    assert_eq!((to(&mut model, 22_050), to(&mut model, 48_000)), (220, 220));
    model.undo();
    model.undo();
    assert_eq!(model.crossfade(), 220);
    model.redo();
    model.redo();
    assert_eq!(model.crossfade(), 220);
    model.undo();
    model.undo();
    model.set_crossfade(441);
    assert_eq!(to(&mut model, 22_050), 220, "the proposal again");
    model.set_crossfade(50);
    let path = dir.path().join("a.vag");
    model.open(&path);
    assert_eq!(model.crossfade(), 441, "another file");
}

#[test]
fn the_numbers_of_a_loop_count_only_at_their_rate() {
    let dir = tempfile::tempdir().unwrap();
    let to = |model: &mut Model, rate| {
        model.new_rate = rate;
        model.change_rate();
        wait(model);
    };
    let save = |model: &mut Model, format| {
        model.set_format(format);
        model.export();
        model.answer(true);
        wait(model);
    };
    let with = |model: &mut Model, range: Option<(u32, u32)>| {
        model.loop_on = range.is_some();
        let (start, end) = range.unwrap_or((0, 28));
        (model.loop_start, model.loop_end) = (start.to_string(), end.to_string());
        model.unsaved()
    };
    // Once from the opened file, once from the last VAG.
    let mut from_file = open_vag(dir.path(), &tone(2800, 0.11), Some((280, 2800)));
    fs::write(dir.path().join("c.wav"), write_wav(&tone(2800, 0.11), 1, 44_100).unwrap()).unwrap();
    let mut from_export = Model::new(Box::new(NoDevice));
    from_export.open(&dir.path().join("c.wav"));
    with(&mut from_export, Some((280, 2800)));
    save(&mut from_export, Format::Vag);
    assert_eq!(from_export.unsaved(), None);
    for (model, off) in [(&mut from_file, Some("the loop")), (&mut from_export, None)] {
        to(model, 88_200);
        save(model, Format::Wav);
        assert_eq!(model.loop_range(), Ok(Some((560, 5600))));
        assert_eq!(model.unsaved(), None, "it has moved with the rate");
        assert_eq!(with(model, Some((280, 2800))), Some("the loop"), "the same numbers are another place");
        assert_eq!(with(model, None), off, "no loop is no loop at any rate");
        with(model, Some((560, 5600)));
        model.undo();
        // There and back, the moved end is 2772 and that of the file 2800.
        to(model, 48_000);
        to(model, 44_100);
        save(model, Format::Wav);
        assert_eq!((model.loop_range(), model.unsaved()), (Ok(Some((280, 2772))), None));
        assert_eq!(with(model, Some((280, 2800))), None, "the rate of the file again");
        assert_eq!(with(model, Some((308, 2800))), Some("the loop"));
    }
}

#[test]
fn an_open_question_and_a_change_of_the_rate_wait_for_each_other() {
    let dir = tempfile::tempdir().unwrap();
    let mut model = open(dir.path(), "a.wav", &wav(1), NoDevice);
    let file = dir.path().join("a.vag");
    fs::write(&file, b"old").unwrap();
    model.export();
    assert!(model.confirm.is_some());
    model.new_rate = 11_025;
    model.change_rate();
    assert!(!model.is_converting() && model.confirm.is_some() && model.status.1.contains("first answer the question"));
    model.answer(false);
    // The other way round: a question that is there while the rate changes.
    model.export();
    let question = model.confirm.take();
    model.change_rate();
    assert!(question.is_some() && model.is_converting());
    model.confirm = question;
    model.answer(true);
    assert!(model.is_converting() && !model.is_exporting() && model.status.1.contains("nothing was written"));
    wait(&mut model);
    assert_eq!((fs::read(&file).unwrap(), model.sound.as_ref().unwrap().rate), (b"old".to_vec(), 11_025));
}

#[test]
fn no_loop_in_the_last_vag_counts_before_a_change_of_the_rate() {
    // The loop that is exported at 22050 Hz, then no loop and that loop at 44100 Hz.
    for (range, off, same_numbers) in [(None, None, Some("the loop")), (Some((280, 1120)), Some("the loop"), Some("the loop"))] {
        let dir = tempfile::tempdir().unwrap();
        let mut model = open_vag(dir.path(), &tone(2800, 0.11), Some((560, 2800)));
        let with = |model: &mut Model, range: Option<(u32, u32)>| {
            model.loop_on = range.is_some();
            let (start, end) = range.unwrap_or((0, 28));
            (model.loop_start, model.loop_end) = (start.to_string(), end.to_string());
            model.unsaved()
        };
        model.new_rate = 22_050;
        model.change_rate();
        wait(&mut model);
        with(&mut model, range);
        model.set_format(Format::Vag);
        // Before any export, no loop is a change.
        assert_eq!(model.unsaved(), Some("the edits and the loop"));
        model.export();
        wait(&mut model);
        assert_eq!(vag_info(&fs::read(dir.path().join("b.vag")).unwrap()).unwrap().sample_rate, 22_050);
        model.undo();
        assert_eq!((model.sound.as_ref().unwrap().rate, model.loop_range(), model.unsaved()), (44_100, Ok(Some((560, 2800))), None));
        assert_eq!(with(&mut model, None), off, "{range:?}");
        assert_eq!(with(&mut model, Some((280, 1120))), same_numbers, "{range:?}");
    }
}
