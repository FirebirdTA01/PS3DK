//! The logic of the "Create" task, without a window.

#[path = "../../pamftool/tests/h264/mod.rs"]
mod h264;

use std::fs;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use h264::*;
use pamf_gui::create::{explain, Create, Place};
use pamftool::{create_pamf, extract_streams, parse_pamf, CreateError, CreateOptions, FrameRate, DEFAULT_MUX_RATE, MAX_ENTRY_PICTURES, MAX_MUX_RATE};

fn wait(c: &mut Create) {
    let start = Instant::now();
    while c.is_busy() {
        assert!(start.elapsed() < Duration::from_secs(20));
        std::thread::sleep(Duration::from_millis(2));
        c.poll();
    }
}

fn file(dir: &Path, name: &str, data: &[u8]) -> PathBuf {
    let path = dir.join(name);
    fs::write(&path, data).unwrap();
    path
}

fn short() -> Vec<Pic> {
    pictures(2, 6, true, |_| 100)
}

fn pcm(units: usize) -> Vec<u8> {
    (0..units * 960).map(|i| (i * 7 + i / 960) as u8).collect()
}

/// 16 bit PCM, stereo, 48 kHz, with the samples of `pcm`.
fn wav(pcm: &[u8]) -> Vec<u8> {
    let mut out = b"RIFF".to_vec();
    out.extend((36 + pcm.len() as u32).to_le_bytes());
    out.extend(b"WAVEfmt \x10\0\0\0\x01\0\x02\0");
    out.extend(48_000_u32.to_le_bytes());
    out.extend(192_000_u32.to_le_bytes());
    out.extend([4, 0, 16, 0]);
    out.extend(b"data");
    out.extend((pcm.len() as u32).to_le_bytes());
    out.extend(pcm.chunks(2).flat_map(|s| [s[1], s[0]]));
    out
}

fn with_video(dir: &Path, v: &Video, pics: &[Pic]) -> Create {
    let mut c = Create::default();
    c.choose_video(file(dir, "a.h264", &v.stream(pics)));
    wait(&mut c);
    c
}

/// The only problem, as its place and text.
fn problem(c: &Create) -> (Place, String) {
    let [p] = &c.problems()[..] else { panic!("{:?}", c.problems()) };
    assert!(!c.is_ready() && !p.text.contains("--fps") && !p.text.contains("--mux-rate"), "{}", p.text);
    (p.place, p.text.clone())
}

#[test]
fn a_file_is_the_one_that_the_command_makes() {
    let dir = tempfile::tempdir().unwrap();
    let (video, sound) = (Video::default().stream(&short()), pcm(40));
    let mut c = Create::default();
    assert!(!c.is_ready() && c.problems().is_empty(), "nothing chosen is no mistake");
    c.choose_video(file(dir.path(), "a.h264", &video));
    assert!(c.video().is_reading() && !c.is_ready());
    wait(&mut c);
    assert_eq!((c.video().ready().unwrap().facts.pictures, c.mux_rate(), c.bytes_per_second()), (12, DEFAULT_MUX_RATE, 6_000_000));
    let options = CreateOptions::default();
    let make = |c: &Create| {
        assert!(c.is_ready(), "{:?}", c.problems());
        c.job().unwrap().run().unwrap()
    };
    assert_eq!(make(&c), create_pamf(&video, None, &options).unwrap());
    let want = create_pamf(&video, Some(&sound), &options).unwrap();
    for (name, data) in [("a.pcm", sound.clone()), ("a.wav", wav(&sound)), ("b.WAV", wav(&sound))] {
        c.choose_sound(file(dir.path(), name, &data));
        // Not without the sound because it is still being read.
        assert!(c.sound().is_reading() && !c.is_ready() && c.job().is_none());
        wait(&mut c);
        assert_eq!(c.sound().ready().unwrap().from_wav, name != "a.pcm");
        let made = make(&c);
        assert_eq!(made, want, "{name}");
        assert_eq!(extract_streams(&parse_pamf(&made).unwrap()).unwrap(), [video.clone(), sound.clone()]);
    }
    c.remove_sound();
    assert_eq!(make(&c), create_pamf(&video, None, &options).unwrap());
    assert_eq!(fs::read_dir(dir.path()).unwrap().count(), 4, "nothing is written");
}

#[test]
fn the_settings_are_used() {
    let dir = tempfile::tempdir().unwrap();
    let v = Video { timing: None, ..Video::default() };
    let mut c = with_video(dir.path(), &v, &short());
    let (place, text) = problem(&c);
    assert!(place == Place::FrameRate && text.contains("no fixed frame rate"), "{text}");
    let rate = FrameRate::from_name("25");
    c.set_frame_rate(rate);
    c.set_mux_rate(90_000);
    let want = create_pamf(&v.stream(&short()), None, &CreateOptions { frame_rate: rate, mux_rate: 90_000 }).unwrap();
    assert_eq!(c.job().unwrap().run().unwrap(), want);
}

#[test]
fn what_does_not_fit_is_explained_at_its_place() {
    let dir = tempfile::tempdir().unwrap();
    let base = Video::default;
    let check = |v: &Video, pics: &[Pic], place: Place, words: &str| {
        let c = with_video(dir.path(), v, pics);
        let got = problem(&c);
        assert!(got.0 == place && got.1.contains(words), "{got:?}");
        // The facts are still there to look at.
        assert_eq!(c.video().ready().unwrap().facts.pictures, pics.len());
    };
    check(&Video { timing: Some((1, 30, true)), ..base() }, &short(), Place::Video, "30/2 pictures per second");
    check(&base(), &pictures(1, MAX_ENTRY_PICTURES + 1, false, |_| 20), Place::Video, &format!("{} pictures from the entry point at picture 0", MAX_ENTRY_PICTURES + 1));
    check(&base(), &pictures(1, MAX_ENTRY_PICTURES + 1, false, |_| 20), Place::Video, "--repeat-headers");
    check(&base(), &pictures(1, 40, false, |i| if i == 30 { 3_000_000 } else { 20 }), Place::Video, "lower bit rate");
    let mut c = with_video(dir.path(), &base(), &short());
    c.set_frame_rate(FrameRate::from_name("25"));
    let got = problem(&c);
    assert!(got.0 == Place::FrameRate && got.1.contains("states 29.97") && got.1.contains("not 25"), "{got:?}");
    c.set_frame_rate(FrameRate::from_name("29.97"));
    assert!(c.is_ready(), "the same rate is no conflict");
    for rate in [0, MAX_MUX_RATE + 1] {
        c.set_mux_rate(rate);
        assert_eq!(problem(&c).0, Place::MuxRate);
    }
    c.set_mux_rate(DEFAULT_MUX_RATE);
    // Two at a time, each at its place.
    c.choose_sound(file(dir.path(), "a.pcm", &[0; 961]));
    c.set_mux_rate(0);
    wait(&mut c);
    assert_eq!(c.problems().iter().map(|p| p.place).collect::<Vec<_>>(), [Place::Sound, Place::MuxRate]);
}

#[test]
fn files_that_cannot_be_read_are_refused() {
    let dir = tempfile::tempdir().unwrap();
    let mut c = Create::default();
    for (path, words) in [
        (dir.path().join("missing.h264"), "cannot read"),
        (dir.path().to_owned(), "not a file"),
        (file(dir.path(), "text.h264", b"no video"), "access unit delimiter"),
    ] {
        c.choose_video(path);
        wait(&mut c);
        let got = problem(&c);
        assert!(got.0 == Place::Video && got.1.contains(words) && c.video().ready().is_none(), "{got:?}");
        assert!(!c.is_busy() && c.job().is_none());
    }
}

/// Only making the file shows that the data does not arrive in time.
#[test]
fn a_mux_rate_that_is_too_low_is_explained_and_can_be_raised() {
    let dir = tempfile::tempdir().unwrap();
    let mut c = with_video(dir.path(), &Video::default(), &pictures(2, 30, false, |_| 20_000));
    c.set_mux_rate(1000);
    assert!(c.is_ready());
    let got = c.job().unwrap().run().unwrap_err();
    assert!(!got.text.contains("--fps") && !got.text.contains("--mux-rate"), "{}", got.text);
    assert!(got.place == Place::MuxRate && got.text.contains("50000 bytes per second") && got.text.contains("Raise the mux rate, or encode the video"), "{got:?}");
    c.set_mux_rate(DEFAULT_MUX_RATE);
    assert!(c.is_ready() && c.problems().is_empty(), "it was about the old rate");
    assert!(c.job().unwrap().run().is_ok());
}

#[test]
fn nothing_old_comes_back_after_a_change() {
    let dir = tempfile::tempdir().unwrap();
    let (one, two) = (Video::default().stream(&short()), Video::default().stream(&pictures(1, 9, false, |_| 50)));
    let (one_file, two_file) = (file(dir.path(), "1.h264", &one), file(dir.path(), "2.h264", &two));
    let changes: [(&str, &dyn Fn(&mut Create)); 5] = [
        ("video", &|c| c.choose_video(two_file.clone())),
        ("sound", &|c| c.choose_sound(file(dir.path(), "a.pcm", &pcm(3)))),
        ("no sound", &|c| c.remove_sound()),
        ("frame rate", &|c| c.set_frame_rate(FrameRate::from_name("25"))),
        ("mux rate", &|c| c.set_mux_rate(100_000)),
    ];
    let baseline = {
        let mut c = Create::default();
        c.choose_video(one_file.clone());
        wait(&mut c);
        c.job().unwrap().run().unwrap()
    };
    for (name, change) in changes {
        let mut c = Create::default();
        c.choose_video(one_file.clone());
        wait(&mut c);
        if name == "no sound" {
            c.choose_sound(file(dir.path(), "s.pcm", &pcm(3)));
            wait(&mut c);
        }
        let before = c.job().unwrap().run().unwrap();
        change(&mut c);
        wait(&mut c);
        if name == "frame rate" {
            // 25 conflicts with 29.97 video, so no job can run.
            assert!(c.job().is_none(), "{name}");
        } else {
            let after = c.job().unwrap().run().unwrap();
            assert_ne!(after, before, "{name} must change output");
        }
    }
    assert!(!baseline.is_empty());
    // The file that was chosen last counts, whichever is read first.
    let mut c = Create::default();
    c.choose_video(one_file);
    c.choose_video(two_file.clone());
    wait(&mut c);
    assert_eq!((c.video().path(), &c.video().ready().unwrap().data), (Some(&*two_file), &two));
    // A setting that stays the same keeps producing the same result.
    let before = c.job().unwrap().run().unwrap();
    c.set_mux_rate(DEFAULT_MUX_RATE);
    c.set_frame_rate(None);
    assert_eq!(c.job().unwrap().run().unwrap(), before);
}

#[test]
fn a_file_named_wav_must_be_one() {
    let dir = tempfile::tempdir().unwrap();
    for name in ["a.wav", "a.WAV"] {
        let mut c = Create::default();
        c.choose_sound(file(dir.path(), name, &pcm(2)));
        wait(&mut c);
        let got = problem(&c);
        assert!(got.0 == Place::Sound && got.1.contains("no RIFF/WAVE header"), "{got:?}");
    }
}

/// The window has no command line, so no text may send the user there.
#[test]
fn every_error_of_the_library_has_its_place() {
    let all = [
        (CreateError::FrameRateNeeded, Place::FrameRate),
        (CreateError::FrameRateUnsupported { num: 15, den: 1 }, Place::Video),
        (CreateError::FrameRateConflict { stream: "25", option: "24" }, Place::FrameRate),
        (CreateError::MuxRateOutOfRange(0), Place::MuxRate),
        (CreateError::LpcmEmpty, Place::Sound),
        (CreateError::LpcmPartialUnit(1), Place::Sound),
        (CreateError::EntryTooLong(600, 0), Place::Video),
        (CreateError::PictureTooLarge { picture: 1, size: 9 }, Place::Video),
        (CreateError::RateTooLow { stream: "video", time: 1.0, rate: 1 }, Place::MuxRate),
        (CreateError::ReferenceTooFar(1), Place::Video),
        (CreateError::TooLong("x"), Place::Video),
        (CreateError::ReadBack("x".into()), Place::Video),
    ];
    for (e, place) in all {
        let p = explain(&e);
        assert_eq!(p.place, place, "{e}");
        assert!(!p.text.contains("--fps") && !p.text.contains("--mux-rate"), "{}", p.text);
    }
}

#[test]
fn an_input_is_known_under_every_path() {
    let dir = tempfile::tempdir().unwrap();
    fs::create_dir(dir.path().join("sub")).unwrap();
    let mut c = with_video(dir.path(), &Video::default(), &short());
    assert!(!c.is_input(&dir.path().join("a.pcm")));
    c.choose_sound(file(dir.path(), "a.pcm", &pcm(2)));
    // Also while a file is still being read.
    for name in ["a.h264", "a.pcm", "sub/../a.h264", "./a.pcm"] {
        assert!(c.is_input(&dir.path().join(name)), "{name}");
    }
    #[cfg(windows)]
    assert!(c.is_input(&dir.path().join("A.H264")) && c.is_input(&dir.path().join("SUB").join("..").join("A.Pcm")));
    #[cfg(unix)]
    {
        std::os::unix::fs::symlink(dir.path().join("a.h264"), dir.path().join("link.pam")).unwrap();
        assert!(c.is_input(&dir.path().join("link.pam")));
    }
    file(dir.path(), "old.pam", b"old");
    for name in ["old.pam", "new.pam", "missing/new.pam"] {
        assert!(!c.is_input(&dir.path().join(name)), "{name}");
    }
    c.remove_sound();
    assert!(!c.is_input(&dir.path().join("a.pcm")));
}

#[test]
fn a_refused_file_names_the_input_and_the_reason() {
    let dir = tempfile::tempdir().unwrap();
    let good = wav(&pcm(2));
    let with = |at: usize, bytes: &[u8]| {
        let mut data = good.clone();
        data[at..at + bytes.len()].copy_from_slice(bytes);
        data
    };
    for (data, words) in [(with(24, &44_100_u32.to_le_bytes()), "WAV file has 44100 Hz"), (with(22, &[1]), "WAV file has 1 channels"), (with(34, &[24]), "WAV file has 24 bits")] {
        let mut c = Create::default();
        c.choose_sound(file(dir.path(), "a.wav", &data));
        wait(&mut c);
        let got = problem(&c);
        assert!(got.0 == Place::Sound && got.1.contains(words), "{got:?}");
    }
    for v in [Video { profile: 66, ..Video::default() }, Video { progressive: false, ..Video::default() }] {
        let c = with_video(dir.path(), &v, &short());
        let got = problem(&c);
        assert!(got.0 == Place::Video && got.1.starts_with("The video cannot be used: ") && got.1.contains("not supported"), "{got:?}");
    }
}

/// Raw sound needs 192000 bytes per second, however small the video is.
#[test]
fn a_smaller_video_is_no_advice_when_the_sound_is_late() {
    let dir = tempfile::tempdir().unwrap();
    let mut c = with_video(dir.path(), &Video::default(), &pictures(2, 30, false, |_| 20));
    c.choose_sound(file(dir.path(), "a.pcm", &pcm(200)));
    wait(&mut c);
    c.set_mux_rate(1000);
    let got = c.job().unwrap().run().unwrap_err();
    assert!(!got.text.contains("--fps") && !got.text.contains("--mux-rate"), "{}", got.text);
    assert!(got.place == Place::MuxRate && got.text.contains("LPCM") && got.text.ends_with("Raise the mux rate."), "{got:?}");
}
