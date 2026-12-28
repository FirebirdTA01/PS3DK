//! The logic of "Rebuild from a template", without a window.

#[path = "../../pamftool/tests/h264/mod.rs"]
mod h264;

use std::cell::Cell;
use std::fs;
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::time::{Duration, Instant};

use h264::*;
use pamf_gui::inspect::Pamf;
use pamf_gui::rebuild::{rebuild, Rebuild, StreamFile};
use pamftool::{create_pamf, extract_streams, parse_pamf, CreateOptions};

fn wait(r: &mut Rebuild) {
    let start = Instant::now();
    while r.is_busy() {
        assert!(start.elapsed() < Duration::from_secs(20));
        std::thread::sleep(Duration::from_millis(2));
        r.poll();
    }
}

fn file(dir: &Path, name: &str, data: &[u8]) -> PathBuf {
    let path = dir.join(name);
    fs::write(&path, data).unwrap();
    path
}

fn video(filler: usize) -> Vec<u8> {
    Video::default().stream(&pictures(2, 15, false, |_| filler))
}

fn pcm(units: usize, step: usize) -> Vec<u8> {
    (0..units * 960).map(|i| (i * step + i / 960) as u8).collect()
}

/// `data` with another beginning, and as long as before.
fn with_start(start: &[u8], data: &[u8]) -> Vec<u8> {
    [start, &data[start.len()..]].concat()
}

/// The header of a WAV file with an unknown chunk before the format.
fn wav_start(len: usize) -> Vec<u8> {
    let mut out = b"RIFF".to_vec();
    out.extend((len as u32 - 8).to_le_bytes());
    out.extend(b"WAVEJUNK\x03\0\0\0abc\0fmt \x10\0\0\0\x01\0\x02\0");
    out.extend(48_000_u32.to_le_bytes());
    out.extend(192_000_u32.to_le_bytes());
    out.extend([4, 0, 16, 0]);
    out.extend(b"data");
    out.extend((len as u32 - 56).to_le_bytes());
    out
}

/// The sequence header and extension of a 640 x 480 MPEG-2 video, without tables.
fn mpeg_start() -> Vec<u8> {
    let header = 640_u64 << 52 | 480 << 40 | 2 << 36 | 4 << 32 | 10_000 << 14 | 1 << 13 | 112 << 3;
    [&[0, 0, 1, 0xB3][..], &header.to_be_bytes(), &[0, 0, 1, 0xB5, 0x14, 0x8A, 0, 1, 0, 0]].concat()
}

fn template() -> Vec<u8> {
    create_pamf(&video(3000), Some(&pcm(200, 7)), &CreateOptions::default()).unwrap()
}

/// The template opened, with these files for its streams.
fn opened(dir: &Path, template: &[u8], files: &[(&str, &[u8])]) -> Rebuild {
    let mut r = Rebuild::default();
    r.open(file(dir, "template.pam", template));
    wait(&mut r);
    for (i, (name, data)) in files.iter().enumerate() {
        r.choose(i, file(dir, name, data));
    }
    wait(&mut r);
    r
}

fn made(r: &mut Rebuild) -> Vec<u8> {
    assert!(r.is_ready(), "{:?}", r.problems());
    r.make();
    assert!(r.is_making() && !r.is_ready());
    wait(r);
    let made = r.take_made().unwrap_or_else(|| panic!("{:?}", r.problems()));
    assert!(r.take_made().is_none(), "only once");
    made
}

fn problem(r: &Rebuild) -> (Option<usize>, String) {
    let [p] = &r.problems()[..] else { panic!("{:?}", r.problems()) };
    assert!(!r.is_ready());
    (p.stream, p.text.clone())
}

/// Every place of the header where two files differ, by the name of the field.
fn header_differences(a: &[u8], b: &[u8]) -> Vec<String> {
    let fields = [
        (0x00, "magic and version"),
        (0x08, "header size"),
        (0x0C, "data size"),
        (0x10, "bytes 0x10 to 0x4F"),
        (0x50, "sequence block size and times"),
        (0x62, "mux rate and delay"),
        (0x6A, "stream count and periods"),
        (0x70, "period block"),
        (0x82, "group block"),
        (0x88, "stream table and entry points"),
    ];
    let name = |at: usize| fields.iter().rev().find(|f| f.0 <= at).unwrap().1;
    (0..2048).filter(|&at| a[at] != b[at]).map(|at| format!("{at:#x} {}", name(at))).collect()
}

#[test]
fn unchanged_streams_give_the_template_back() {
    let dir = tempfile::tempdir().unwrap();
    let old = template();
    let mut r = opened(dir.path(), &old, &[("v.h264", &video(3000)), ("a.pcm", &pcm(200, 7))]);
    let new = made(&mut r);
    assert_eq!(header_differences(&old, &new), [""; 0]);
    assert!(new == old, "the packs differ");
    assert_eq!(fs::read_dir(dir.path()).unwrap().count(), 3, "nothing is written");
}

#[test]
fn new_streams_go_into_the_packs_of_the_template() {
    let dir = tempfile::tempdir().unwrap();
    let old = template();
    let sound = pcm(200, 11);
    let mut r = opened(dir.path(), &old, &[("v.h264", &video(3000)), ("a.pcm", &sound)]);
    let new = made(&mut r);
    assert_eq!(header_differences(&old, &new), [""; 0]);
    assert_eq!(extract_streams(&parse_pamf(&new).unwrap()).unwrap(), [video(3000), sound.clone()]);
    assert!(new == pamftool::mux_pamf(&old, &[video(3000), sound]).unwrap());
}

#[test]
fn only_the_files_move() {
    let dir = tempfile::tempdir().unwrap();
    let old = template();
    let mut r = opened(dir.path(), &old, &[("a.pcm", &pcm(200, 7)), ("v.h264", &video(3000))]);
    assert_eq!(r.problems().iter().map(|p| p.stream).collect::<Vec<_>>(), [Some(0), Some(1)]);
    r.swap(0, 1);
    let kinds: Vec<_> = r.template().ready().unwrap().streams.iter().map(|s| s.kind).collect();
    assert_eq!(kinds, ["AVC (H.264)", "LPCM"]);
    assert_eq!(r.files()[0].path(), Some(&*dir.path().join("v.h264")));
    assert!(made(&mut r) == old);
    r.swap(1, 2);
    r.swap(1, 1);
    assert!(r.is_ready(), "there is no third stream");
}

#[test]
fn a_file_that_does_not_fit_is_refused_with_both_names() {
    let dir = tempfile::tempdir().unwrap();
    let (old, v, a) = (template(), video(3000), pcm(200, 7));
    let mpeg = with_start(&mpeg_start(), &v);
    let wav = with_start(&wav_start(a.len()), &a);
    let shorter = v.len() - 1;
    let cases: [(usize, &str, &[u8], String); 9] = [
        (0, "x.h264", &v[..shorter], format!("needs exactly {} bytes, but x.h264 has {shorter}: 1 missing.", v.len())),
        (0, "y.h264", &[&v[..], &[0; 5]].concat(), "5 too many.".into()),
        (0, "x.m2v", &mpeg, "but x.m2v is MPEG-2 video.".into()),
        (0, "x.pcm", &a, "but x.pcm cannot be read as one.".into()),
        (0, "x.wav", &wav, "but x.wav is a WAV file.".into()),
        (1, "x.wav", &wav, "but x.wav is a WAV file.".into()),
        (1, "x.m2v", &mpeg, "but x.m2v is MPEG-2 video.".into()),
        (1, "x.h264", &v, "but x.h264 is AVC (H.264).".into()),
        (1, "empty.pcm", &[], format!("{} missing.", a.len())),
    ];
    for (stream, name, data, words) in cases {
        let mut r = opened(dir.path(), &old, &[("v.h264", &v), ("a.pcm", &a)]);
        r.choose(stream, file(dir.path(), name, data));
        wait(&mut r);
        let (at, text) = problem(&r);
        let slot = ["stream-0.h264 (AVC (H.264))", "stream-1.pcm (LPCM)"][stream];
        assert!(at == Some(stream) && text.starts_with(slot) && text.ends_with(&words), "{text}");
        r.make();
        assert!(!r.is_busy() && r.take_made().is_none());
    }
}

/// The table has a row for each stream, so there can be too few files, not too many.
#[test]
fn every_stream_needs_a_file() {
    let dir = tempfile::tempdir().unwrap();
    let mut r = opened(dir.path(), &template(), &[("v.h264", &video(3000))]);
    assert!(r.missing() == [1] && r.problems().is_empty() && !r.is_ready());
    r.choose(2, dir.path().join("v.h264"));
    assert!(!r.is_busy() && r.files().len() == 2);
    r.choose(1, file(dir.path(), "a.pcm", &pcm(200, 7)));
    wait(&mut r);
    assert!(r.missing().is_empty() && r.is_ready());
    r.remove(0);
    assert!(r.missing() == [0] && !r.is_ready());
}

#[test]
fn the_template_and_the_files_are_no_target() {
    let dir = tempfile::tempdir().unwrap();
    fs::create_dir(dir.path().join("sub")).unwrap();
    let r = opened(dir.path(), &template(), &[("v.h264", &video(3000)), ("a.pcm", &pcm(200, 7))]);
    for name in ["template.pam", "sub/../template.pam", "v.h264", "./a.pcm"] {
        assert!(r.is_input(&dir.path().join(name)), "{name}");
    }
    #[cfg(windows)]
    assert!(r.is_input(&dir.path().join("TEMPLATE.PAM")));
    file(dir.path(), "old.pam", b"old");
    assert!(!r.is_input(&dir.path().join("old.pam")) && !r.is_input(&dir.path().join("new.pam")));
}

/// The entry points are only compared with the packs when the file is made.
#[test]
fn a_template_with_wrong_entry_points_is_refused() {
    let dir = tempfile::tempdir().unwrap();
    let mut bad = template();
    let second = parse_pamf(&bad).unwrap().entry_points[0][1].time;
    let at = bad[..2048].windows(6).position(|w| w == &second.to_be_bytes()[2..]).unwrap();
    bad[at + 5] ^= 1;
    let mut r = opened(dir.path(), &bad, &[("v.h264", &video(3000)), ("a.pcm", &pcm(200, 7))]);
    r.make();
    wait(&mut r);
    let (at, text) = problem(&r);
    assert!(at.is_none() && text.contains("entry point 1 of stream 0") && r.take_made().is_none(), "{text}");
    // It was about that template.
    r.open(file(dir.path(), "good.pam", &template()));
    wait(&mut r);
    assert!(r.problems().is_empty() && r.missing() == [0, 1]);
    r.open(file(dir.path(), "text.pam", b"text"));
    wait(&mut r);
    assert!(problem(&r).0.is_none() && r.files().is_empty());
}

#[test]
fn nothing_old_comes_back_after_a_change() {
    let dir = tempfile::tempdir().unwrap();
    let (old, v, a) = (template(), video(3000), pcm(200, 7));
    let other = file(dir.path(), "b.pcm", &pcm(200, 11));
    let changes: [(&str, &dyn Fn(&mut Rebuild)); 4] = [
        ("template", &|r| r.open(dir.path().join("template.pam"))),
        ("file", &|r| r.choose(1, other.clone())),
        ("no file", &|r| r.remove(1)),
        ("order", &|r| r.swap(0, 1)),
    ];
    for (name, change) in changes {
        for finished in [false, true] {
            let mut r = opened(dir.path(), &old, &[("v.h264", &v), ("a.pcm", &a)]);
            r.make();
            if finished {
                wait(&mut r);
            }
            change(&mut r);
            assert!(!r.is_making(), "{name}");
            wait(&mut r);
            assert!(r.take_made().is_none(), "{name}, finished: {finished}");
        }
    }
}

/// Take the streams out of a template and put them back.
fn round_trip(template: &[u8]) {
    let dir = tempfile::tempdir().unwrap();
    let streams = extract_streams(&parse_pamf(template).unwrap()).unwrap();
    let mut r = opened(dir.path(), template, &[("0.bin", &streams[0]), ("1.bin", &streams[1])]);
    assert!(made(&mut r) == template);
}

/// `wav_start` with another size behind RIFF.
fn sized(size: u32) -> Vec<u8> {
    let mut out = wav_start(200 * 960);
    out[4..8].copy_from_slice(&size.to_le_bytes());
    out
}

#[test]
fn a_wav_is_known_wherever_its_format_is() {
    let dir = tempfile::tempdir().unwrap();
    let (v, a, old) = (video(3000), pcm(200, 7), template());
    let head = sized(200 * 960 - 8);
    // The format as chunk 17 and as chunk 1000, and sizes as they are written into a pipe.
    let late = |n: usize| [&head[..12], &b"JUNK\0\0\0\0".repeat(n), &head[24..]].concat();
    for start in [late(16), late(999), sized(0), sized(u32::MAX), sized(200 * 960)] {
        let r = opened(dir.path(), &old, &[("v.h264", &v), ("x.pcm", &with_start(&start, &a))]);
        assert!(problem(&r).1.ends_with("but x.pcm is a WAV file."), "{:x?}", &start[..16]);
    }
    // Too short for the whole extension of MPEG-2, so only the size is wrong.
    let r = opened(dir.path(), &old, &[("v.h264", &v), ("x.pcm", &mpeg_start()[..17])]);
    assert!(problem(&r).1.ends_with("missing."), "{:?}", r.problems());
}

/// Raw sound can begin with any bytes.
#[test]
fn raw_sound_that_begins_like_something_else_is_taken() {
    let dir = tempfile::tempdir().unwrap();
    let (v, a, old) = (video(3000), pcm(200, 7), template());
    // MPEG-2 with an empty extension, without the marker bit, and without a chroma format.  Then WAV
    // whose RIFF ends before the format, and one byte before the end of the format.
    let mpeg = |at: std::ops::Range<usize>| {
        let mut start = mpeg_start();
        start[at].fill(0);
        start
    };
    // Another extension, and a format that is longer than the file.
    let mut other = mpeg_start();
    other[16] = 0x24;
    let mut long = sized(u32::MAX);
    long[28..32].copy_from_slice(&0x00FF_FFFF_u32.to_le_bytes());
    assert!(long[24..28] == *b"fmt ");
    let starts: [&[u8]; 15] = [&other, &long, &mpeg(17..22), &mpeg(19..20), &mpeg(17..18), &sized(4), &sized(39), &[0, 0, 1, 9], b"RIFF", b"RIFF\0\0\0\0WAVE", b"RIFF\0\0\0\0WAVELIST\x20\0\0\0", &[0, 0, 0, 1, 0x67, 77], &[0, 0, 1, 9, 0x10, 0, 0, 1, 0x67, 200, 0, 30], &[0, 0, 1, 0xB3], &mpeg_start()[..12]];
    for start in starts {
        let sound = with_start(start, &a);
        // Unchanged, and as a new sound for another template.
        round_trip(&create_pamf(&v, Some(&sound), &CreateOptions::default()).unwrap());
        let mut r = opened(dir.path(), &old, &[("v.h264", &v), ("new.pcm", &sound)]);
        assert!(extract_streams(&parse_pamf(&made(&mut r)).unwrap()).unwrap()[1] == sound, "{start:x?}");
    }
}

/// What the template holds is right for it, whatever its table says.
#[test]
fn what_begins_as_in_the_template_is_taken() {
    let mut unknown = template();
    unknown[0x88] = 0xFE;
    round_trip(&unknown);
    // A sound whose bytes are a whole WAV header, and one in a row for video.
    let sound = with_start(&wav_start(200 * 960), &pcm(200, 7));
    let mut odd = create_pamf(&video(3000), Some(&sound), &CreateOptions::default()).unwrap();
    round_trip(&odd);
    odd[0x88] = 0x02;
    round_trip(&odd);
    // The size counts all the same.
    let dir = tempfile::tempdir().unwrap();
    let r = opened(dir.path(), &unknown, &[("0.bin", &video(3000)[1..]), ("1.bin", &pcm(200, 7))]);
    assert!(problem(&r).1.contains("is AVC"), "another beginning");
    let long = [video(3000), vec![0]].concat();
    let r = opened(dir.path(), &unknown, &[("0.bin", &long), ("1.bin", &pcm(200, 7))]);
    assert!(problem(&r).1.ends_with("1 too many."));
}

/// `create` refuses these, but they are H.264.
#[test]
fn other_h264_fits_a_row_for_h264_only() {
    let dir = tempfile::tempdir().unwrap();
    let (v, a, old) = (video(3000), pcm(200, 7), template());
    for other in [Video { profile: 66, ..Video::default() }, Video { progressive: false, ..Video::default() }] {
        let mut other = other.stream(&pictures(2, 15, false, |_| 3100));
        assert!(pamftool::video_facts(&other).is_err());
        other.truncate(v.len());
        let mut r = opened(dir.path(), &old, &[("x.h264", &other), ("a.pcm", &a)]);
        assert!(r.is_ready(), "{:?}", r.problems());
        r.choose(1, dir.path().join("x.h264"));
        wait(&mut r);
        assert!(problem(&r).1.ends_with("but x.h264 is AVC (H.264)."));
    }
}

/// The template's entry points are already checked by the library, so no file fails
/// only in the checks behind it.  The answers are counted instead.
#[test]
fn a_rebuild_that_is_not_wanted_lets_go_and_stops() {
    let old = template();
    for answers in 0..3 {
        let template = Arc::new(Pamf::read(old.clone(), &|| true).unwrap());
        let files = [video(3000), pcm(200, 7)].map(|data| Arc::new(StreamFile::read(data)));
        let asked = Cell::new(0);
        let wanted = || {
            assert!(Arc::strong_count(&template) == 1 && files.iter().all(|f| Arc::strong_count(f) == 1), "the inputs are still held");
            asked.set(asked.get() + 1);
            asked.get() <= answers
        };
        let result = rebuild(template.clone(), files.to_vec(), &wanted);
        match answers {
            2 => assert!(result.unwrap() == old),
            _ => assert_eq!(result.unwrap_err(), "no longer wanted"),
        }
    }
}
