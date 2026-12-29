//! Project operations through the model, without a window or a sound device.
use std::fs;
use std::path::Path;
use std::cell::Cell;
use std::rc::Rc;
use std::time::{Duration, Instant};
use vag_gui::audio::{Output, Playing, Source};
use vag_gui::model::{Format, Level, Mode, Model};

mod pcm;

struct Silent;
impl Output for Silent {
    fn start(&self, _: Source, _: u32) -> Result<Playing, String> {
        Err("no device".into())
    }
}

fn wav(rate: u32) -> Vec<u8> {
    let samples: Vec<_> = (0..560).map(|i| i * 31).collect();
    vagconv::write_wav(&samples, 2, rate).unwrap()
}

fn sound(root: &Path) -> Model {
    let path = root.join("song.wav");
    fs::write(&path, wav(22050)).unwrap();
    let mut model = Model::new(Box::new(Silent));
    model.open(&path);
    model
}

fn wait(model: &mut Model) {
    let start = Instant::now();
    while model.is_busy() || model.is_working() {
        assert!(start.elapsed() < Duration::from_secs(10));
        std::thread::sleep(Duration::from_millis(2));
        model.poll();
    }
}

#[test]
fn opened_project_is_a_baseline_even_with_a_loop_and_a_header_rate() {
    let dir = tempfile::tempdir().unwrap();
    let root = dir.path();
    let mut m = sound(root);
    let file = root.join("song.vagproj");
    fs::write(&file, r#"{"project":"vag","version":1,"input":"song.wav","output":"music.vag","rate":44100,"loop":"whole"}"#).unwrap();
    m.open(&file);
    assert_eq!(m.status.0, Level::Good, "{}", m.status.1);
    assert_eq!(m.source_rate(), Some(22050));
    let s = m.sound.as_ref().unwrap();
    assert_eq!((s.rate, s.len()), (44100, 280));
    assert_eq!(m.name, "");
    assert_eq!(m.loop_range(), Ok(Some((0, 280))));
    assert_eq!(m.outputs().unwrap(), [root.join("music_L.vag"), root.join("music_R.vag")]);
    m.selection = 1..20;
    m.new_rate = 48000;
    assert_eq!(m.unsaved(), None);
    m.name = "test".into();
    assert!(m.unsaved().is_some());
    m.export();
    wait(&mut m);
    assert_eq!(m.status.0, Level::Good);
    assert!(m.unsaved().is_some());
    m.save_project(&file, true).unwrap();
    assert_eq!(m.unsaved(), None);
    assert!(fs::read_to_string(&file).unwrap().contains("whole"));
    m.loop_end = "140".into();
    assert!(m.unsaved().is_some());
    m.save_project(&file, true).unwrap();
    assert!(fs::read_to_string(&file).unwrap().contains("140"));
    m.loop_on = false;
    m.save_project(&file, true).unwrap();
    assert!(fs::read_to_string(&file).unwrap().contains("none"));
    m.set_stem("next".into());
    assert!(m.unsaved().is_some());
    m.set_stem("music".into());
    assert_eq!(m.unsaved(), None);
    m.set_folder(root.join("new"));
    assert!(m.unsaved().is_some());
}

#[test]
fn bad_project_open_keeps_edits_and_undo() {
    let dir = tempfile::tempdir().unwrap();
    let mut m = sound(dir.path());
    m.to_mono();
    let file = dir.path().join("bad.vagproj");
    for (source, why) in [("missing.wav", "missing.wav"), ("song.wav", "nearest valid")] {
        fs::write(&file, format!(r#"{{"project":"vag","version":1,"input":"{source}","output":"a.vag","loop":{{"start":1,"end":140}}}}"#)).unwrap();
        m.open(&file);
        assert!(m.status.1.contains(why), "{}", m.status.1);
        assert!(m.is_edited());
        assert_eq!(m.opened, 1);
    }
    m.undo();
    assert!(!m.is_edited());
}

#[test]
fn changed_samples_cannot_be_saved_as_settings() {
    let dir = tempfile::tempdir().unwrap();
    let mut m = sound(dir.path());
    let file = dir.path().join("a.vagproj");
    m.loop_on = true;
    // A crossfade needs a section of sound before the loop start.
    m.loop_start = "56".into();
    m.loop_end = "252".into();
    for change in ["mono", "crossfade", "resample", "cut"] {
        match change {
            "mono" => m.to_mono(),
            "crossfade" => { m.set_crossfade(28); m.crossfade_loop(); }
            "resample" => { m.new_rate = 16000; m.allow_clipping = true; m.change_rate(); wait(&mut m); }
            _ => { m.selection = 0..28; m.cut(); }
        }
        assert!(m.is_edited(), "{change} {:?}", m.status);
        assert!(m.save_project(&file, false).unwrap_err().contains("WAV"), "{change}");
        assert!(!file.exists());
        m.undo();
        assert!(!m.is_edited());
    }
    m.set_format(Format::Wav);
    assert!(m.save_project(&file, false).is_err());
    m.set_format(Format::Vag);
    m.save_project(&file, false).unwrap();
    let saved = fs::read(&file).unwrap();
    let source = dir.path().join("song.wav");
    let mut changed = wav(22050);
    *changed.last_mut().unwrap() ^= 1;
    for data in [changed, wav(32000)] {
        fs::write(&source, data).unwrap();
        assert!(m.save_project(&file, true).unwrap_err().contains("reload"));
        assert_eq!(fs::read(&file).unwrap(), saved);
    }
}

#[test]
fn save_never_takes_an_output_name_even_before_export() {
    let dir = tempfile::tempdir().unwrap();
    let mut m = sound(dir.path());
    for path in m.outputs().unwrap() {
        assert!(m.save_project(&path, true).unwrap_err().contains("output"));
        assert!(!path.exists());
    }
    let file = dir.path().join("song.vagproj");
    m.save_project(&file, false).unwrap();
    let output = &m.outputs().unwrap()[1];
    fs::hard_link(&file, output).unwrap();
    assert!(m.outputs().is_err());
    assert!(m.save_project(&file, true).is_err());
}

#[test]
fn playback_uses_the_header_rate_without_resampling_or_dirtying_the_project() {
    struct Device(Rc<Cell<u32>>);
    impl Output for Device {
        fn start(&self, _: Source, rate: u32) -> Result<Playing, String> {
            self.0.set(rate);
            Ok(Playing::silent(Default::default()))
        }
    }
    let dir = tempfile::tempdir().unwrap();
    let file = dir.path().join("song.vagproj");
    fs::write(dir.path().join("song.wav"), wav(22050)).unwrap();
    fs::write(&file, r#"{"project":"vag","version":1,"input":"song.wav","output":"music.vag","rate":32000}"#).unwrap();
    let rate = Rc::new(Cell::new(0));
    let mut m = Model::new(Box::new(Device(rate.clone())));
    m.open(&file);
    for mode in [Mode::Source, Mode::Encoded] {
        rate.set(0);
        m.play(mode);
        wait(&mut m);
        assert_eq!(rate.get(), 32000);
        assert_eq!(m.unsaved(), None);
        m.stop();
    }
    assert_eq!(m.sound.as_ref().unwrap().channels[1][279], 559 * 31);
}

#[test]
fn save_as_rebases_the_input_and_keeps_the_output_and_the_original_project() {
    let dir = tempfile::tempdir().unwrap();
    let root = dir.path();
    let mut m = sound(root);
    let folder = root.join("mix");
    fs::create_dir(&folder).unwrap();
    m.set_folder(folder.clone());
    let first = root.join("one.vagproj");
    m.save_project(&first, false).unwrap();
    let saved = fs::read(&first).unwrap();
    let second = folder.join("two.vagproj");
    fs::hard_link(&first, &second).unwrap();
    m.name = "updated".into();
    assert!(m.save_project(&second, true).is_err());
    assert_eq!(m.project_path(), Some(first.as_path()));
    assert!(m.project_changed());
    assert_eq!(fs::read(&second).unwrap(), saved);
    let copy = folder.join("copy.vagproj");
    m.save_project(&copy, false).unwrap();
    let p = project_file::VagProject::read(&copy).unwrap();
    assert_eq!(p.input, "../song.wav");
    assert_eq!(p.output, "song.vag");
    assert_eq!(fs::read(&first).unwrap(), saved);
    assert_eq!(m.project_path(), Some(copy.as_path()));
    assert!(!m.project_changed());
}

#[test]
fn opening_a_stored_loop_and_resaving_preserves_the_choice() {
    let dir = tempfile::tempdir().unwrap();
    let file = dir.path().join("song.vagproj");
    let source = dir.path().join("song.wav");
    let mut bytes = wav(22050);
    bytes.extend(b"smpl");
    bytes.extend(60u32.to_le_bytes());
    bytes.extend([0; 28]);
    for value in [1u32, 0, 1, 0, 28, 139, 0, 0] {
        bytes.extend(value.to_le_bytes());
    }
    let length = bytes.len() as u32 - 8;
    bytes[4..8].copy_from_slice(&length.to_le_bytes());
    fs::write(&source, &bytes).unwrap();
    fs::write(&file, r#"{"project":"vag","version":1,"input":"song.wav","output":"music.vag","loop":"file"}"#).unwrap();
    let mut m = Model::new(Box::new(Silent));
    m.open(&file);
    assert_eq!(m.loop_range(), Ok(Some((28, 140))));
    m.save_project(&file, true).unwrap();
    assert_eq!(project_file::VagProject::read(&file).unwrap().loop_mode, Some(project_file::VagLoop::File));
    // Audio samples are identical, only the stored loop changed.
    let end = bytes.len() - 12;
    bytes[end..end + 4].copy_from_slice(&167u32.to_le_bytes());
    fs::write(&source, bytes).unwrap();
    let old = fs::read(&file).unwrap();
    assert!(m.save_project(&file, true).unwrap_err().contains("reload"));
    assert_eq!(fs::read(file).unwrap(), old);
}

#[test]
fn only_a_project_export_makes_its_missing_folders() {
    let dir = tempfile::tempdir().unwrap();
    let root = dir.path();
    let mut m = sound(root);
    let folder = root.join("audio/music");
    m.set_folder(folder.clone());
    m.export();
    wait(&mut m);
    assert_eq!(m.status.0, Level::Bad);
    assert!(!root.join("audio").exists());
    let file = root.join("song.vagproj");
    fs::write(&file, r#"{"project":"vag","version":1,"input":"song.wav","output":"audio/music/theme.vag"}"#).unwrap();
    m.open(&file);
    assert_eq!(m.status.0, Level::Good, "{:?}", m.status);
    m.loop_on = true;
    m.loop_start = "1".into();
    m.export();
    wait(&mut m);
    assert_eq!(m.status.0, Level::Bad);
    assert!(!root.join("audio").exists());
    m.loop_on = false;
    m.export();
    wait(&mut m);
    assert_eq!(m.status.0, Level::Good, "{:?}", m.status);
    for side in ["L", "R"] {
        assert!(folder.join(format!("theme_{side}.vag")).is_file());
    }
}

#[test]
fn a_vag_is_not_a_project_source() {
    let dir = tempfile::tempdir().unwrap();
    let input = dir.path().join("tone.vag");
    fs::write(&input, vagconv::encode_vag_channel(&[0; 112], 22050, "test", None).unwrap()).unwrap();
    let mut m = Model::new(Box::new(Silent));
    m.open(&input);
    let file = dir.path().join("test.vagproj");
    assert!(m.save_project(&file, false).unwrap_err().contains("WAV or AIFF input"));
    assert!(!file.exists());
}

#[test]
fn aiff_open_save_reopen() {
    let dir = tempfile::tempdir().unwrap();
    for kind in ["aiff", "aifc"] {
        for channels in [1, 2] {
            let input = dir.path().join(format!("music{channels}.{kind}"));
            fs::write(&input, pcm::source(kind, channels)).unwrap();
            let mut m = Model::new(Box::new(Silent));
            m.open(&input);
            assert_eq!(m.status.0, Level::Good, "{:?}", m.status);
            let before = m.sound.as_ref().unwrap().channels.clone();
            let outputs = m.outputs().unwrap();
            assert_eq!(outputs.len(), usize::from(channels));
            let file = dir.path().join(format!("{kind}{channels}.vagproj"));
            m.save_project(&file, false).unwrap();
            m.open(&file);
            assert_eq!(m.status.0, Level::Good, "{:?}", m.status);
            assert_eq!(m.sound.as_ref().unwrap().channels, before);
            assert_eq!(m.outputs().unwrap(), outputs);
            assert_eq!(m.source_rate(), Some(22050));
        }
    }
}

#[test]
fn mono_output_extension_and_window_note() {
    let dir = tempfile::tempdir().unwrap();
    let file = dir.path().join("a.vagproj");
    fs::write(dir.path().join("a.wav"), pcm::source("wav", 1)).unwrap();
    let mut m = Model::new(Box::new(Silent));
    for output in ["a.out", "a.VAG", "a.vag"] {
        fs::write(&file, format!(r#"{{"project":"vag","version":1,"input":"a.wav","output":"{output}"}}"#)).unwrap();
        m.open(&file);
        let (level, text) = &m.status;
        if output == "a.vag" {
            assert_eq!(*level, Level::Good, "{text}");
            assert!(text.contains("stored loop") && !text.contains("vagconv") && !text.contains("\"file\""), "{text}");
            assert_eq!(m.loop_range(), Ok(None));
        } else {
            assert_eq!(*level, Level::Bad);
            assert!(text.contains("ending in .vag"), "{text}");
        }
    }
}
