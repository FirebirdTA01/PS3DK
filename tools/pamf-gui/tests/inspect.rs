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
    let pamf = Pamf::read(data.clone()).unwrap();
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
    let pamf = Pamf::read(data).unwrap();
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
    let (mut i, _) = opened(dir.path(), "a.pam", &data);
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
    assert!(Pamf::read(data.clone()).is_ok());
    // Cut off anywhere, also in the middle of a pack.
    for len in (0..0x200).chain((0x200..data.len()).step_by(61)) {
        assert!(!Pamf::read(data[..len].to_vec()).unwrap_err().is_empty(), "{len}");
    }
    // Any byte wrong: it is refused with a reason or can still be shown.
    for at in (0..0x200).chain((0x200..data.len()).step_by(7)) {
        for value in [0, 1, 0x7F, 0x80, 0xFF] {
            let mut bad = data.clone();
            bad[at] = value;
            if let Err(why) = Pamf::read(bad) {
                assert!(!why.is_empty(), "{at:#x} {value:#x}");
            }
        }
    }
    // An end before the start, which would be a negative length.
    let start = pamftool::parse_pamf(&data).unwrap().sequence.start;
    let end = data.windows(6).position(|w| w == &(start + 18018).to_be_bytes()[2..]).unwrap();
    let mut bad = data.clone();
    bad[end..end + 6].fill(0);
    assert!(Pamf::read(bad).unwrap_err().contains("before the start"));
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
