//! The logic of "Inspect and extract", without a window.

#[path = "../../pamftool/tests/h264/mod.rs"]
mod h264;

use std::fs;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use h264::*;
use pamf_gui::inspect::{Fact, Inspect, Pamf};
use pamftool::{create_pamf, CreateOptions};

fn wait(i: &mut Inspect) {
    let start = Instant::now();
    while i.is_busy() {
        assert!(start.elapsed() < Duration::from_secs(20));
        std::thread::sleep(Duration::from_millis(2));
        i.poll();
    }
}

fn pcm(units: usize) -> Vec<u8> {
    (0..units * 960).map(|i| (i * 7 + i / 960) as u8).collect()
}

/// Video, sound and the PAMF of both.
fn sample(units: usize) -> (Vec<u8>, Vec<u8>, Vec<u8>) {
    let (video, sound) = (Video::default().stream(&pictures(2, 15, false, |_| 3000)), pcm(units));
    let pamf = create_pamf(&video, Some(&sound), &CreateOptions::default()).unwrap();
    (video, sound, pamf)
}

fn opened(dir: &Path, name: &str, data: &[u8]) -> (Inspect, PathBuf) {
    let path = dir.join(name);
    fs::write(&path, data).unwrap();
    let mut i = Inspect::default();
    i.open(path.clone());
    wait(&mut i);
    (i, path)
}

fn fact<'a>(facts: &'a [Fact], label: &str) -> &'a Fact {
    facts.iter().find(|f| f.label == label).unwrap_or_else(|| panic!("no {label}"))
}

#[test]
fn the_facts_are_those_of_the_file() {
    let (video, sound, data) = sample(200);
    let pamf = Pamf::read(data.clone(), &|| true).unwrap();
    let value = |label| fact(&pamf.facts, label).value.clone();
    // 30 pictures at 29.97 last 1.001 s, 200 units of 5 ms 1 s.
    assert_eq!((value("Version"), value("Length")), ("0041".into(), "1.001 s".into()));
    assert_eq!(value("Highest data rate"), "6000000 bytes per second");
    let [v, a] = &pamf.streams[..] else { panic!() };
    assert_eq!((v.kind, v.is_video, v.size, &*v.file_name), ("AVC (H.264)", true, video.len() as u64, "stream-0.h264"));
    assert_eq!((a.kind, a.is_video, a.size, &*a.file_name), ("LPCM", false, sound.len() as u64, "stream-1.pcm"));
    for (label, want) in [("Size", "640 x 480"), ("Profile and level", "77, 3.0"), ("Pictures per second", "29.97")] {
        assert_eq!((fact(&v.facts, label).value.as_str(), fact(&v.facts, label).known), (want, true));
    }
    for (label, want) in [("Channels", "2"), ("Sample rate", "48000 Hz"), ("Sample size", "16 bit")] {
        assert_eq!((fact(&a.facts, label).value.as_str(), fact(&a.facts, label).known), (want, true));
    }
    // Two entry points, 15 pictures apart; each starts a pack.
    assert_eq!((v.entries.len(), a.entries.len(), v.entries[0].time), (2, 0, 0.0));
    assert!((v.entries[1].time - 0.5005).abs() < 0.0001, "{:?}", v.entries);
    for e in &v.entries {
        assert_eq!(data[e.position as usize..][..4], [0, 0, 1, 0xBA]);
    }
}

#[test]
fn what_is_not_known_is_marked_and_not_guessed() {
    let (_, _, mut data) = sample(2);
    let entry = 0x88 + 48;
    data[0x20] = 7;
    data[entry + 19] = 9;
    data[entry + 20] = 0x55;
    data[0x88 + 18] = data[0x88 + 18] & 0xF0 | 0x0C;
    let pamf = Pamf::read(data, &|| true).unwrap();
    let raw = |facts: &[Fact], label: &str| (fact(facts, label).value.clone(), fact(facts, label).known);
    assert!(!fact(&pamf.facts, "Bytes 0x10 to 0x4F").known);
    assert_eq!(raw(&pamf.streams[0].facts, "Frame rate code"), ("12".into(), false));
    assert_eq!(raw(&pamf.streams[1].facts, "Sample rate code"), ("9".into(), false));
    assert_eq!(raw(&pamf.streams[1].facts, "Sample size byte"), ("55".into(), false));
    for label in ["Deblocking flag", "nfwIdc", "maxMeanBitrate", "All parameter bytes"] {
        assert!(!fact(&pamf.streams[0].facts, label).known, "{label}");
    }
}

#[test]
fn chosen_streams_keep_their_names() {
    let dir = tempfile::tempdir().unwrap();
    let (video, sound, data) = sample(20);
    let (mut i, path) = opened(dir.path(), "a.pam", &data);
    assert!(i.is_input(&path) && !i.is_input(&dir.path().join("stream-0.h264")));
    let out = dir.path().join("out");
    let extract = |i: &mut Inspect| {
        let named = i.outputs(&out);
        i.extract(&out);
        assert!(i.is_busy() && !i.is_ready());
        wait(i);
        let files = i.take_files().unwrap();
        assert_eq!(files.iter().map(|(path, _)| path.clone()).collect::<Vec<_>>(), named);
        assert!(i.take_files().is_none() && i.failure().is_none());
        files
    };
    let both = [(out.join("stream-0.h264"), video), (out.join("stream-1.pcm"), sound)];
    assert_eq!(extract(&mut i), both);
    // The sound alone is still stream 1.
    i.choose(0, false);
    assert_eq!(extract(&mut i), both[1..]);
    i.choose(1, false);
    assert!(!i.is_ready() && i.outputs(&out).is_empty());
    i.extract(&out);
    assert!(!i.is_busy());
    i.choose(0, true);
    assert_eq!(extract(&mut i), both[..1]);
    i.choose(7, true);
    assert!(!i.is_chosen(7) && !out.exists(), "nothing is written");
}

#[test]
fn files_that_are_no_pamf_are_refused() {
    let dir = tempfile::tempdir().unwrap();
    let (.., data) = sample(4);
    let mut broken = data.clone();
    let packs = data.len() - 2048;
    broken[packs] = 9;
    for (name, data, words) in [("a.pam", &b"text"[..], "PAMF"), ("b.pam", &data[..data.len() - 2048], "header claims"), ("c.pam", &broken[..], "no pack header")] {
        let (i, _) = opened(dir.path(), name, data);
        let why = i.pamf().refusal().unwrap();
        assert!(why.contains(words) && !i.is_ready() && !i.is_chosen(0), "{name}: {why}");
    }
}

#[test]
fn another_file_or_choice_throws_the_old_result_away() {
    let dir = tempfile::tempdir().unwrap();
    let (.., one) = sample(4);
    let video = Video::default().stream(&pictures(1, 9, false, |_| 50));
    let two = create_pamf(&video, None, &CreateOptions::default()).unwrap();
    let (_, two_path) = opened(dir.path(), "two.pam", &two);
    for finished in [false, true] {
        for other_file in [false, true] {
            let (mut i, _) = opened(dir.path(), "one.pam", &one);
            i.extract(dir.path());
            if finished {
                wait(&mut i);
            }
            if other_file {
                i.open(two_path.clone());
                assert!(!i.is_ready() && !i.is_chosen(0), "the choice was for the old file");
            } else {
                i.choose(1, false);
            }
            wait(&mut i);
            assert!(i.take_files().is_none(), "finished: {finished}, other file: {other_file}");
            assert!(i.is_chosen(0) && !i.is_chosen(1) && i.is_ready());
        }
    }
}

#[test]
fn a_damaged_file_gives_a_reason_and_no_panic() {
    let video = Video::default().stream(&pictures(2, 3, false, |_| 40));
    let data = create_pamf(&video, Some(&pcm(3)), &CreateOptions::default()).unwrap();
    assert!(Pamf::read(data.clone(), &|| true).is_ok());
    // Cut off anywhere, also in the middle of a pack.
    for len in (0..0x200).chain((0x200..data.len()).step_by(61)) {
        assert!(!Pamf::read(data[..len].to_vec(), &|| true).unwrap_err().is_empty(), "{len}");
    }
    // Any byte wrong: it is refused with a reason or can still be shown.
    for at in (0..0x200).chain((0x200..data.len()).step_by(7)) {
        for value in [0, 1, 0x7F, 0x80, 0xFF] {
            let mut bad = data.clone();
            bad[at] = value;
            if let Err(why) = Pamf::read(bad, &|| true) {
                assert!(!why.is_empty(), "{at:#x} {value:#x}");
            }
        }
    }
    // An end before the start, which would be a negative length.
    let start = pamftool::parse_pamf(&data).unwrap().sequence.start;
    let end = data.windows(6).position(|w| w == &(start + 18018).to_be_bytes()[2..]).unwrap();
    let mut bad = data.clone();
    bad[end..end + 6].fill(0);
    assert!(Pamf::read(bad, &|| true).unwrap_err().contains("before the start"));
}

#[test]
fn no_two_streams_have_the_same_name() {
    let (.., data) = sample(4);
    let file = pamftool::parse_pamf(&data).unwrap();
    // The number of the stream is in the name, whatever kind it is.
    for stream in &file.streams {
        let names: std::collections::BTreeSet<_> = (0..256).map(|i| stream.file_name(i).to_lowercase()).collect();
        assert_eq!(names.len(), 256);
        for i in 0..256 {
            assert_eq!(stream.file_name(i).rsplit_once('.').unwrap().0, format!("stream-{i}"));
        }
    }
}

/// The sample with another kind of stream in the table entry `index`.
fn of_kind(index: usize, kind: u8, params: &[(usize, &[u8])]) -> (Inspect, Vec<u8>, tempfile::TempDir) {
    let (video, sound, mut data) = sample(20);
    let entry = 0x88 + 48 * index;
    data[entry] = kind;
    data[entry + 16..entry + 48].fill(0);
    for (at, bytes) in params {
        data[entry + at..entry + at + bytes.len()].copy_from_slice(bytes);
    }
    let dir = tempfile::tempdir().unwrap();
    let (mut i, _) = opened(dir.path(), "a.pam", &data);
    i.extract(dir.path());
    wait(&mut i);
    assert!(i.pamf().refusal().is_none() && i.failure().is_none());
    (i, if index == 0 { video } else { sound }, dir)
}

fn check_kind(index: usize, kind: u8, params: &[(usize, &[u8])], name: &str, file_name: &str, want: &[(&str, &str, bool)]) {
    let (mut i, bytes, dir) = of_kind(index, kind, params);
    let files = i.take_files().unwrap();
    assert!(files[index].0 == dir.path().join(file_name) && files[index].1 == bytes, "{:?}", files[index].0);
    let stream = &i.pamf().ready().unwrap().streams[index];
    assert_eq!((stream.kind, stream.is_video, &*stream.file_name), (name, index == 0, file_name));
    for (label, value, known) in want {
        let f = fact(&stream.facts, label);
        assert_eq!((f.value.as_str(), f.known), (*value, *known), "{label}");
    }
}

#[test]
fn mpeg_2_video_is_shown_and_named() {
    let params: [(usize, &[u8]); 3] = [(16, &[0x44]), (18, &[0x45, 4]), (28, &[0x05, 0, 0x02, 0xD0])];
    let want = [("Size", "1280 x 720", true), ("Profile and level", "44", false), ("Frame rate code", "5", false)];
    check_kind(0, 0x02, &params, "MPEG-2 video", "stream-0.m2v", &want);
}

#[test]
fn atrac3plus_is_shown_and_named() {
    let want = [("Channels", "6", true), ("Sample rate", "48000 Hz", true)];
    check_kind(1, 0xDC, &[(18, &[6, 1])], "ATRAC3plus", "stream-1.at3", &want);
}

#[test]
fn ac_3_is_shown_and_named() {
    let want = [("Channels", "2", true), ("Sample rate code", "3", false)];
    check_kind(1, 0x81, &[(18, &[2, 3])], "AC-3", "stream-1.ac3", &want);
}

/// 120 x 68 macroblocks are 1920 x 1088, and 4 pairs of rows are cut off below.
#[test]
fn the_size_is_the_one_that_is_shown() {
    let v = Video { profile: 100, level: 41, width_mbs: 120, height_mbs: 68, crop: Some([0, 0, 0, 4]), ..Video::default() };
    let stream = v.stream(&pictures(2, 3, false, |_| 100));
    let data = create_pamf(&stream, None, &CreateOptions::default()).unwrap();
    let size = |data: Vec<u8>| -> Vec<(&str, String, bool)> {
        let pamf = Pamf::read(data, &|| true).unwrap();
        let of = |f: &&Fact| ["Size", "Coded size", "Frame crop"].contains(&f.label);
        pamf.streams[0].facts.iter().filter(of).map(|f| (f.label, f.value.clone(), f.known)).collect()
    };
    let want = [("Size", "1920 x 1080".into(), true), ("Coded size", "1920 x 1088, cut off: 8 below".into(), true)];
    assert_eq!(size(data.clone()), want);
    // Create says the same about the stream alone.
    let facts = pamftool::video_facts(&stream).unwrap();
    assert_eq!((facts.shown_size, facts.cut_off), ((1920, 1080), [0, 0, 0, 8]));
    let video = pamf_gui::create::Video { data: stream, facts };
    assert_eq!(video.size().into_iter().map(|f| (f.label, f.value, f.known)).collect::<Vec<_>>(), want);
    // A header that does not fit the stream: the unit of its numbers is not known.
    for (bottom, text) in [(5, "left 0, right 0, top 0, bottom 5"), (0, "left 0, right 0, top 0, bottom 0")] {
        let mut other = data.clone();
        other[0x88 + 35] = bottom;
        assert_eq!(size(other), [("Coded size", "1920 x 1088".into(), true), ("Frame crop", text.into(), false)]);
    }
    // The same without a cut: another coded size, and a stream that cannot be read.
    let plain = create_pamf(&Video::default().stream(&pictures(2, 3, false, |_| 100)), None, &CreateOptions::default()).unwrap();
    assert_eq!(size(plain.clone()), [("Size", "640 x 480".into(), true)]);
    let raw = |width: &str| [("Coded size", format!("{width} x 480"), true), ("Frame crop", "left 0, right 0, top 0, bottom 0".into(), false)];
    let mut wider = plain.clone();
    wider[0x88 + 25] += 1;
    assert_eq!(size(wider), raw("656"));
    let mut unreadable = plain;
    let sets: Vec<usize> = (2048..unreadable.len() - 4).filter(|&at| unreadable[at..at + 4] == [0, 0, 1, 0x67]).collect();
    assert!(!sets.is_empty());
    for at in sets {
        unreadable[at + 4] = 66;
    }
    assert_eq!(size(unreadable), raw("640"));
    let all = pamf_gui::inspect::size_facts((64, 48), [2, 4, 6, 8]);
    assert_eq!((&*all[0].value, &*all[1].value), ("58 x 34", "64 x 48, cut off: 2 left, 4 right, 6 above, 8 below"));
}

/// The broken pack is only found when the streams are taken out, so the other
/// reason shows that this was not begun.
#[test]
fn work_that_is_not_wanted_stops_before_the_streams_are_taken_out() {
    let (.., good) = sample(4);
    let mut bad = good.clone();
    let last = bad.len() - 2048;
    bad[last] = 9;
    assert!(Pamf::read(bad.clone(), &|| true).unwrap_err().contains("no pack header"));
    assert_eq!(Pamf::read(bad.clone(), &|| false).unwrap_err(), "no longer wanted");
    let mut pamf = Pamf::read(good, &|| true).unwrap();
    pamf.data = bad;
    let folder = Path::new("x");
    assert!(pamf.files(&[true, true], folder, &|| true).unwrap_err().contains("no pack header"));
    assert_eq!(pamf.files(&[true, true], folder, &|| false).unwrap_err(), "no longer wanted");
}

#[test]
fn an_unknown_kind_shows_its_byte_and_can_be_taken_out() {
    let (mut i, bytes, dir) = of_kind(0, 0xFE, &[]);
    let files = i.take_files().unwrap();
    assert!(files[0].0 == dir.path().join("stream-0.bin") && files[0].1 == bytes, "{:?}", files[0].0);
    let streams = &i.pamf().ready().unwrap().streams;
    assert_eq!((streams[0].kind, streams[0].is_video), ("unknown", false));
    let f = fact(&streams[0].facts, "Stream type");
    assert_eq!((f.value.as_str(), f.known), ("fe", false));
    assert!(streams[1].facts.iter().all(|f| f.label != "Stream type"), "a known kind has a name");
}
