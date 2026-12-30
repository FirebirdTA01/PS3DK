//! Tests of `pamftool build`: a project file gives what `create` gives.

mod h264;
mod program;

use h264::*;
use std::path::{Path, PathBuf};
use std::process::Command;

fn temp_dir(test: &str) -> PathBuf {
    let dir = std::env::temp_dir().join(format!("pamftool-build-{test}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(dir.join("p")).unwrap();
    std::fs::create_dir_all(dir.join("in")).unwrap();
    std::fs::create_dir_all(dir.join("else")).unwrap();
    dir
}

fn tool(dir: &Path, args: &[&str]) -> (i32, String) {
    let out = Command::new(program::pamftool()).current_dir(dir).args(args).output().unwrap();
    (out.status.code().unwrap(), String::from_utf8_lossy(&out.stderr).into_owned())
}

/// 48 kHz, 16 bit, stereo: raw, and the same samples as a WAV file.
fn sounds(units: usize) -> (Vec<u8>, Vec<u8>) {
    let raw: Vec<u8> = (0..units * 960).map(|i| (i * 7 + i / 960) as u8).collect();
    let mut wav = b"RIFF\0\0\0\0WAVEfmt \x10\0\0\0\x01\0\x02\0\x80\xBB\0\0\0\xEE\x02\0\x04\0\x10\0data".to_vec();
    wav.extend((raw.len() as u32).to_le_bytes());
    wav.extend(raw.chunks_exact(2).flat_map(|s| [s[1], s[0]]));
    let size = wav.len() as u32 - 8;
    wav[4..8].copy_from_slice(&size.to_le_bytes());
    (raw, wav)
}

fn project(dir: &Path, entries: &str) {
    std::fs::write(dir.join("p/film.pamfproj"), format!("{{\"project\": \"pamf\", \"version\": 1, {entries}}}")).unwrap();
}

/// Every file below a folder.
fn files(dir: &Path) -> Vec<PathBuf> {
    let mut all = Vec::new();
    for entry in std::fs::read_dir(dir).unwrap() {
        let path = entry.unwrap().path();
        if path.is_dir() { all.extend(files(&path)) } else { all.push(path) }
    }
    all.sort();
    all
}

#[test]
fn build_gives_the_bytes_of_create() {
    let dir = temp_dir("same");
    let video = Video { timing: None, ..Default::default() }.stream(&pictures(3, 11, true, |i| i * 300));
    let (raw, wav) = sounds(50);
    std::fs::write(dir.join("in/v.h264"), &video).unwrap();
    std::fs::write(dir.join("in/a.pcm"), raw).unwrap();
    std::fs::write(dir.join("in/a.wav"), wav).unwrap();
    let read = |name: &str| std::fs::read(dir.join(name)).unwrap();
    let mut different = std::collections::HashSet::new();
    for (n, (args, entries)) in [
        (&["--fps", "25"][..], r#""frame_rate": "25""#),
        (&["--fps", "29.97", "--lpcm", "in/a.pcm"], r#""frame_rate": "29.97", "sound": "../in/a.pcm""#),
        (&["--fps", "24000/1001", "--lpcm", "in/a.pcm", "--mux-rate", "60000"], r#""frame_rate": "24000/1001", "sound": "../in/a.wav", "mux_rate": 60000"#),
    ]
    .into_iter()
    .enumerate()
    {
        let made = format!("create{n}.pam");
        let (code, err) = tool(&dir, &[&["create", "--video", "in/v.h264"], args, &[&made]].concat());
        assert_eq!(code, 0, "{err}");
        assert!(different.insert(read(&made)));
        project(&dir, &format!("{entries}, \"video\": \"../in/v.h264\", \"output\": \"video/film{n}.pam\""));
        // From another folder than that of the project; the missing folders are made.
        let (code, err) = tool(&dir.join("else"), &["build", "../p/film.pamfproj"]);
        assert_eq!(code, 0, "{err}");
        assert!(read(&format!("p/video/film{n}.pam")) == read(&made), "{entries}");
        let out = format!("out{n}/deep");
        let (code, err) = tool(&dir.join("else"), &["build", "--out-dir", &out, "../p/film.pamfproj"]);
        assert_eq!(code, 0, "{err}");
        assert!(read(&format!("else/{out}/video/film{n}.pam")) == read(&made), "{entries}");
        // And from its own folder, where its name has no folder.
        let (code, err) = tool(&dir.join("p"), &["build", "film.pamfproj", "--force"]);
        assert_eq!(code, 0, "{err}");
        assert!(read(&format!("p/video/film{n}.pam")) == read(&made), "{entries}");
    }
    assert!(!files(&dir).iter().any(|f| f.extension().is_some_and(|e| e == "tmp")));
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn a_build_that_fails_leaves_everything_as_it_is() {
    let dir = temp_dir("fails");
    let video = Video::default().stream(&pictures(1, 5, false, |_| 100));
    let (_, mut wav) = sounds(4);
    std::fs::write(dir.join("in/v.h264"), &video).unwrap();
    std::fs::write(dir.join("in/bad.h264"), &video[9..]).unwrap();
    std::fs::write(dir.join("in/open.h264"), Video { timing: None, ..Default::default() }.stream(&pictures(1, 5, false, |_| 100))).unwrap();
    std::fs::write(dir.join("in/a.wav"), &wav).unwrap();
    wav[24..28].copy_from_slice(&44_100u32.to_le_bytes());
    std::fs::write(dir.join("in/a44.wav"), &wav).unwrap();
    std::fs::write(dir.join("p/o.pam"), "old").unwrap();
    for (entries, want) in [
        (r#""video": "../in/bad.h264", "output": "o.pam""#, "delimiter"),
        (r#""video": "../in/none.h264", "output": "o.pam""#, "cannot read"),
        (r#""video": "../in/V.h264", "output": "o.pam""#, "V.h264 is spelled v.h264"),
        (r#""video": "../in/v.h264", "sound": "../in/a44.wav", "output": "o.pam""#, "a44.wav: the WAV file has 44100 Hz"),
        (r#""video": "../in/v.h264", "frame_rate": "26", "output": "o.pam""#, r#""frame_rate": "26" is not one of "23.976", "24", "25", "29.97", "30", "50", "59.94""#),
        (r#""video": "../in/v.h264", "frame_rate": 25, "output": "o.pam""#, r#""frame_rate" as a text in quotes, such as "29.97""#),
        (r#""video": "../in/v.h264", "frame_rate": "25", "output": "o.pam""#, r#"but "frame_rate" says 25"#),
        (r#""video": "../in/open.h264", "output": "o.pam""#, r#"name it with "frame_rate""#),
        (r#""video": "../in/v.h264", "mux_rate": 1, "output": "o.pam""#, r#"raise "mux_rate""#),
        (r#""video": "../in/v.h264", "mux_rate": 0, "output": "o.pam""#, "mux rate"),
        (r#""video": "../in/v.h264", "output": "../o.pam""#, "leaves the output folder"),
        (r#""video": "../in/v.h264", "output": "o.pam", "loop": [0, 28]"#, "unknown field `loop`"),
    ] {
        project(&dir, entries);
        let before = files(&dir);
        let (code, err) = tool(&dir, &["build", "--force", "p/film.pamfproj"]);
        assert!(code == 1 && err.contains(want) && err.contains("film.pamfproj: "), "{want:?} in {err:?}");
        assert!(std::fs::read(dir.join("p/o.pam")).unwrap() == b"old" && files(&dir) == before, "{entries}");
    }
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn an_output_is_replaced_only_with_force_and_never_an_input() {
    let dir = temp_dir("output");
    let video = Video::default().stream(&pictures(1, 5, false, |_| 100));
    std::fs::write(dir.join("in/v.h264"), &video).unwrap();
    std::fs::write(dir.join("p/film.pam"), "old").unwrap();
    // Another name of the old file keeps the old content.
    std::fs::hard_link(dir.join("p/film.pam"), dir.join("second.pam")).unwrap();
    project(&dir, r#""video": "../in/v.h264", "output": "film.pam""#);
    let output = || std::fs::read(dir.join("p/film.pam")).unwrap();
    let (code, err) = tool(&dir, &["build", "p/film.pamfproj"]);
    assert!(code == 1 && err.contains("--force") && output() == b"old", "{err}");
    // CMake runs the same command again when a source has changed.
    for _ in 0..2 {
        let (code, err) = tool(&dir, &["build", "--force", "p/film.pamfproj"]);
        assert!(code == 0 && output().starts_with(b"PAMF"), "{err}");
    }
    assert!(std::fs::read(dir.join("second.pam")).unwrap() == b"old");
    // The names differ, but --out-dir leads to the input.
    project(&dir, r#""video": "../in/v.h264", "output": "v.h264""#);
    let (code, err) = tool(&dir, &["build", "--force", "--out-dir", "in", "p/film.pamfproj"]);
    assert!(code == 1 && err.contains("is an input and the output"), "{err}");
    assert!(std::fs::read(dir.join("in/v.h264")).unwrap() == video);
    // Here the path means the input only after the missing folder was made.
    for (n, name) in ["v.h264", "a.pcm"].into_iter().enumerate() {
        std::fs::write(dir.join("in/a.pcm"), sounds(4).0).unwrap();
        project(&dir, &format!("\"video\": \"../in/v.h264\", \"sound\": \"../in/a.pcm\", \"output\": \"{name}\""));
        let before = files(&dir);
        let (code, err) = tool(&dir, &["build", "--force", "--out-dir", &format!("in/new{n}/.."), "p/film.pamfproj"]);
        assert!(code == 1 && err.contains("is an input and the output"), "{err}");
        assert!(std::fs::read(dir.join("in/v.h264")).unwrap() == video && std::fs::read(dir.join("in/a.pcm")).unwrap() == sounds(4).0);
        assert_eq!(files(&dir), before);
    }
    // The project file under a second name: only the file itself tells.
    for folder in ["p", "p/new/.."] {
        let _ = std::fs::remove_file(dir.join("else/link.pamfproj"));
        project(&dir, r#""video": "../in/v.h264", "output": "film.pamfproj""#);
        let text = std::fs::read(dir.join("p/film.pamfproj")).unwrap();
        std::fs::hard_link(dir.join("p/film.pamfproj"), dir.join("else/link.pamfproj")).unwrap();
        let (code, err) = tool(&dir, &["build", "--force", "--out-dir", folder, "else/link.pamfproj"]);
        assert!(code == 1 && err.contains("is an input and the output"), "{err}");
        assert!(std::fs::read(dir.join("p/film.pamfproj")).unwrap() == text);
    }
    // And the video.
    std::fs::hard_link(dir.join("in/v.h264"), dir.join("p/second.pam")).unwrap();
    project(&dir, r#""video": "../in/v.h264", "output": "second.pam""#);
    let (code, err) = tool(&dir, &["build", "--force", "p/film.pamfproj"]);
    assert!(code == 1 && err.contains("is an input and the output"), "{err}");
    assert!(std::fs::read(dir.join("in/v.h264")).unwrap() == video && std::fs::read(dir.join("p/second.pam")).unwrap() == video);
    // One file on Windows, two on Linux; the folder is seen only after the first one is made.
    std::fs::create_dir_all(dir.join("else/Video")).unwrap();
    std::fs::write(dir.join("else/Video/Film.pam"), "old").unwrap();
    for (output, folder, want) in [
        ("video/film.pam", "else", "video is spelled Video"),
        ("Video/film.pam", "else", "film.pam is spelled Film.pam"),
        ("video/new.pam", "else/x/..", "video is spelled Video"),
    ] {
        project(&dir, &format!("\"video\": \"../in/v.h264\", \"output\": \"{output}\""));
        let before = files(&dir);
        let (code, err) = tool(&dir, &["build", "--force", "--out-dir", folder, "p/film.pamfproj"]);
        assert!(code == 1 && err.contains(want), "{err}");
        assert!(files(&dir) == before && std::fs::read(dir.join("else/Video/Film.pam")).unwrap() == b"old");
        assert_eq!(std::fs::read_dir(dir.join("else")).unwrap().filter(|e| e.as_ref().unwrap().file_name().eq_ignore_ascii_case("video")).count(), 1);
    }
    // A folder is no output.
    std::fs::create_dir(dir.join("p/x.pam")).unwrap();
    project(&dir, r#""video": "../in/v.h264", "output": "x.pam""#);
    let (code, err) = tool(&dir, &["build", "--force", "p/film.pamfproj"]);
    assert!(code == 1 && err.contains("not a regular file"), "{err}");
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn mistyped_commands_are_refused() {
    let dir = temp_dir("options");
    for (args, want) in [
        (&["build"][..], "exactly one project file is needed, 0 given"),
        (&["build", "a", "b"], "2 given"),
        (&["build", "a", "--out-dir"], "--out-dir needs a value"),
        (&["build", "--out-dir", "--force", "a"], "--out-dir needs a value"),
        (&["build", "--out-dir", "", "a"], "--out-dir needs a value"),
        (&["build", "--out-dir", "x", "--out-dir", "y", "a"], "--out-dir given twice"),
        (&["build", "--fps", "25", "a"], "unknown option: --fps"),
        (&["build", "none.pamfproj"], "none.pamfproj: cannot read it"),
    ] {
        let (code, err) = tool(&dir, args);
        assert!(code == 1 && err.contains(want), "{want:?} in {err:?}");
    }
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn written_project_builds_same_bytes_as_create() {
    let dir = temp_dir("written");
    let timed_video = Video::default().stream(&pictures(2, 11, true, |i| i * 300));
    let untimed_video = Video { timing: None, ..Default::default() }.stream(&pictures(2, 11, true, |i| i * 300));
    let (raw, wav) = sounds(50);

    let in_dir = dir.join("in folder äöü");
    let proj_dir = dir.join("proj folder äöü");
    std::fs::create_dir_all(&in_dir).unwrap();
    std::fs::create_dir_all(&proj_dir).unwrap();

    let v_timed = in_dir.join("my film äöü.h264");
    let v_untimed = in_dir.join("open film äöü.h264");
    let a_wav = in_dir.join("my sound äöü.wav");
    let a_pcm = in_dir.join("my sound äöü.pcm");
    std::fs::write(&v_timed, &timed_video).unwrap();
    std::fs::write(&v_untimed, &untimed_video).unwrap();
    std::fs::write(&a_wav, &wav).unwrap();
    std::fs::write(&a_pcm, &raw).unwrap();

    let proj_file = proj_dir.join("clip äöü.pamfproj");
    let out_file = proj_dir.join("out äöü/clip äöü.pam");
    let mut distinct = std::collections::HashSet::new();

    // Cover all eight combinations. The WAV and raw file contain the
    // same samples, so create can always take raw LPCM as the control.
    for (n, (video_path, sound_path, frame_rate, mux_rate)) in [
        (&v_timed, None, None, None),
        (&v_untimed, Some(&a_wav), Some("29.97"), None),
        (&v_untimed, Some(&a_pcm), Some("25"), Some(60_000u32)),
        (&v_untimed, None, Some("24000/1001"), Some(80_000)),
        (&v_timed, Some(&a_pcm), None, None),
        (&v_untimed, None, Some("25"), None),
        (&v_timed, None, None, Some(60_000)),
        (&v_timed, Some(&a_wav), None, Some(80_000)),
    ]
    .into_iter()
    .enumerate()
    {
        let made = format!("ref_{n}.pam");
        let video = video_path.strip_prefix(&dir).unwrap().to_str().unwrap();
        let sound = a_pcm.strip_prefix(&dir).unwrap().to_str().unwrap();
        let rate = mux_rate.map(|v| v.to_string());
        let mut args = vec!["create", "--video", video];
        if sound_path.is_some() {
            args.extend(["--lpcm", sound]);
        }
        if let Some(fps) = frame_rate {
            args.extend(["--fps", fps]);
        }
        if let Some(mux) = rate.as_deref() {
            args.extend(["--mux-rate", mux]);
        }
        args.push(&made);
        let (code, err) = tool(&dir, &args);
        assert_eq!(code, 0, "create case {n}: {err}");
        let expected = std::fs::read(dir.join(&made)).unwrap();
        assert!(distinct.insert(expected.clone()), "duplicate control for case {n}");

        let mut p = project_file::PamfProject::new(&proj_file, video_path, sound_path.map(PathBuf::as_path), &out_file).unwrap();
        p.frame_rate = frame_rate.map(str::to_owned);
        p.mux_rate = mux_rate;
        p.write(&proj_file, &[], n > 0).unwrap();
        assert_eq!(project_file::PamfProject::read(&proj_file).unwrap(), p);

        let (code, err) = tool(&dir.join("else"), &["build", "--force", "../proj folder äöü/clip äöü.pamfproj"]);
        assert_eq!(code, 0, "build case {n}: {err}");
        assert_eq!(std::fs::read(&out_file).unwrap(), expected, "case {n}");
    }

    // Only pamftool knows which frame rates it can use.
    let before = std::fs::read(&out_file).unwrap();
    let mut bad = project_file::PamfProject::new(&proj_file, &v_timed, None, &out_file).unwrap();
    bad.frame_rate = Some("99".into());
    bad.write(&proj_file, &[], true).unwrap();
    let (code, err) = tool(&dir, &["build", "--force", "proj folder äöü/clip äöü.pamfproj"]);
    assert!(code == 1 && err.contains("\"frame_rate\"") && err.contains("\"99\""), "{err}");
    assert_eq!(std::fs::read(&out_file).unwrap(), before);

    assert!(!files(&dir).iter().any(|f| f.extension().is_some_and(|e| e == "tmp")));

    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn build_names_the_mux_rate_entry_outside_the_range() {
    let dir = temp_dir("mux-entry");
    let video = Video::default().stream(&pictures(2, 11, true, |i| i * 300));
    std::fs::write(dir.join("in/v.h264"), video).unwrap();
    let output = dir.join("p/film.pam");
    std::fs::write(&output, b"old").unwrap();
    for value in [0, u32::MAX] {
        project(&dir, &format!(r#""video": "../in/v.h264", "output": "film.pam", "mux_rate": {value}"#));
        let (code, err) = tool(&dir, &["build", "--force", "p/film.pamfproj"]);
        assert_eq!(code, 1, "{err}");
        assert!(err.contains(&format!("\"mux_rate\": the mux rate {value} is out of range")), "{err}");
        assert_eq!(std::fs::read(&output).unwrap(), b"old");
    }
    let _ = std::fs::remove_dir_all(&dir);
}
