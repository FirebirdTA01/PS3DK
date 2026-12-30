//! Tests of `vagconv build`: a project file gives the same bytes as `encode`.

use std::path::{Path, PathBuf};
use std::process::Command;

fn temp_dir(test: &str) -> PathBuf {
    let dir = std::env::temp_dir().join(format!("vagconv-build-{test}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(dir.join("p")).unwrap();
    std::fs::create_dir_all(dir.join("in")).unwrap();
    std::fs::create_dir_all(dir.join("else")).unwrap();
    dir
}

fn vagconv_program() -> PathBuf {
    match std::env::var_os("PS3DK_TEST_PROGRAM_DIR").filter(|dir| !dir.is_empty()) {
        Some(dir) => std::env::current_dir()
            .unwrap()
            .join(dir)
            .join(format!("vagconv{}", std::env::consts::EXE_SUFFIX)),
        None => env!("CARGO_BIN_EXE_vagconv").into(),
    }
}

fn tool(dir: &Path, args: &[&str]) -> (i32, String) {
    let out = Command::new(vagconv_program())
        .current_dir(dir)
        .args(args)
        .output()
        .unwrap();
    (
        out.status.code().unwrap(),
        String::from_utf8_lossy(&out.stderr).into_owned(),
    )
}

fn hand_samples(count: usize, seed: i32) -> Vec<i16> {
    (0..count)
        .map(|i| (((i as i32 * 97 + seed * 31) % 24000) - 12000) as i16)
        .collect()
}

fn riff_chunk(id: &[u8; 4], body: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(8 + body.len() + (body.len() & 1));
    out.extend_from_slice(id);
    out.extend_from_slice(&(body.len() as u32).to_le_bytes());
    out.extend_from_slice(body);
    if body.len() & 1 == 1 {
        out.push(0);
    }
    out
}

fn wav_with_smpl(channels: u16, rate: u32, samples: &[i16], smpl_loop: Option<(u32, u32, u32)>) -> Vec<u8> {
    let mut fmt = Vec::with_capacity(16);
    fmt.extend_from_slice(&1u16.to_le_bytes());
    fmt.extend_from_slice(&channels.to_le_bytes());
    fmt.extend_from_slice(&rate.to_le_bytes());
    fmt.extend_from_slice(&(rate * u32::from(channels) * 2).to_le_bytes());
    fmt.extend_from_slice(&(channels * 2).to_le_bytes());
    fmt.extend_from_slice(&16u16.to_le_bytes());

    let mut pcm = Vec::with_capacity(samples.len() * 2);
    for &s in samples {
        pcm.extend_from_slice(&s.to_le_bytes());
    }

    let mut body = b"WAVE".to_vec();
    body.extend_from_slice(&riff_chunk(b"fmt ", &fmt));
    body.extend_from_slice(&riff_chunk(b"data", &pcm));
    if let Some((kind, start, end_inclusive)) = smpl_loop {
        let mut smpl = Vec::new();
        for _ in 0..7 {
            smpl.extend_from_slice(&0u32.to_le_bytes());
        }
        smpl.extend_from_slice(&1u32.to_le_bytes()); // num_loops
        smpl.extend_from_slice(&0u32.to_le_bytes()); // sampler_data
        smpl.extend_from_slice(&0u32.to_le_bytes()); // cue_id
        smpl.extend_from_slice(&kind.to_le_bytes());
        smpl.extend_from_slice(&start.to_le_bytes());
        smpl.extend_from_slice(&end_inclusive.to_le_bytes());
        smpl.extend_from_slice(&0u32.to_le_bytes()); // fraction
        smpl.extend_from_slice(&0u32.to_le_bytes()); // play_count
        body.extend_from_slice(&riff_chunk(b"smpl", &smpl));
    }

    let mut wav = Vec::with_capacity(8 + body.len());
    wav.extend_from_slice(b"RIFF");
    wav.extend_from_slice(&(body.len() as u32).to_le_bytes());
    wav.extend_from_slice(&body);
    wav
}

// 44100 Hz as 80-bit IEEE 754 extended: 0x400E, 0xAC44000000000000
const RATE_44100_EXT: [u8; 10] = [0x40, 0x0E, 0xAC, 0x44, 0, 0, 0, 0, 0, 0];

fn iff_chunk(id: &[u8; 4], body: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(8 + body.len() + (body.len() & 1));
    out.extend_from_slice(id);
    out.extend_from_slice(&(body.len() as u32).to_be_bytes());
    out.extend_from_slice(body);
    if body.len() & 1 == 1 {
        out.push(0);
    }
    out
}

fn aiff_with_loop(channels: u16, frames: u32, samples: &[i16], sustain: Option<(u32, u32)>) -> Vec<u8> {
    let mut comm = Vec::with_capacity(18);
    comm.extend_from_slice(&channels.to_be_bytes());
    comm.extend_from_slice(&frames.to_be_bytes());
    comm.extend_from_slice(&16u16.to_be_bytes());
    comm.extend_from_slice(&RATE_44100_EXT);

    let mut ssnd = Vec::with_capacity(8 + samples.len() * 2);
    ssnd.extend_from_slice(&0u32.to_be_bytes()); // offset
    ssnd.extend_from_slice(&0u32.to_be_bytes()); // blockSize
    for &s in samples {
        ssnd.extend_from_slice(&s.to_be_bytes());
    }

    let mut body = b"AIFF".to_vec();
    body.extend_from_slice(&iff_chunk(b"COMM", &comm));
    body.extend_from_slice(&iff_chunk(b"SSND", &ssnd));
    if let Some((start, end_exclusive)) = sustain {
        let mut mark = Vec::new();
        mark.extend_from_slice(&2u16.to_be_bytes());
        for (id, pos, label) in [(1u16, start, b"a" as &[u8]), (2u16, end_exclusive, b"b")] {
            mark.extend_from_slice(&id.to_be_bytes());
            mark.extend_from_slice(&pos.to_be_bytes());
            mark.push(label.len() as u8);
            mark.extend_from_slice(label);
            if (1 + label.len()) & 1 == 1 {
                mark.push(0);
            }
        }
        let mut inst = vec![0u8; 20];
        inst[8..10].copy_from_slice(&1u16.to_be_bytes()); // sustain mode forward
        inst[10..12].copy_from_slice(&1u16.to_be_bytes());
        inst[12..14].copy_from_slice(&2u16.to_be_bytes());
        body.extend_from_slice(&iff_chunk(b"MARK", &mark));
        body.extend_from_slice(&iff_chunk(b"INST", &inst));
    }

    let mut form = Vec::with_capacity(8 + body.len());
    form.extend_from_slice(b"FORM");
    form.extend_from_slice(&(body.len() as u32).to_be_bytes());
    form.extend_from_slice(&body);
    form
}

fn project(dir: &Path, entries: &str) {
    std::fs::write(
        dir.join("p/sound.vagproj"),
        format!("{{\"project\": \"vag\", \"version\": 1, {entries}}}"),
    )
    .unwrap();
}

fn files(dir: &Path) -> Vec<PathBuf> {
    let mut all = Vec::new();
    for entry in std::fs::read_dir(dir).unwrap() {
        let path = entry.unwrap().path();
        if path.is_dir() {
            all.extend(files(&path));
        } else {
            all.push(path);
        }
    }
    all.sort();
    all
}

#[test]
fn build_gives_the_bytes_of_encode() {
    let dir = temp_dir("same");
    let mono_s = hand_samples(84, 1);
    let stereo_s = hand_samples(84 * 2, 2);

    std::fs::write(dir.join("in/mono.wav"), wav_with_smpl(1, 44100, &mono_s, Some((0, 28, 83)))).unwrap();
    std::fs::write(dir.join("in/stereo.wav"), wav_with_smpl(2, 44100, &stereo_s, Some((0, 28, 83)))).unwrap();
    std::fs::write(dir.join("in/mono.aiff"), aiff_with_loop(1, 84, &mono_s, Some((28, 84)))).unwrap();
    std::fs::write(dir.join("in/stereo.aiff"), aiff_with_loop(2, 84, &stereo_s, Some((28, 84)))).unwrap();

    let read = |name: &str| std::fs::read(dir.join(name)).unwrap();
    let mut distinct = std::collections::HashSet::new();

    // Mono cases across WAV and AIFF and every loop kind + name + rate.
    let mono_cases: &[(&str, &[&str], &str)] = &[
        ("in/mono.wav", &[], r#""input": "../in/mono.wav""#),
        ("in/mono.wav", &[], r#""input": "../in/mono.wav", "loop": "none""#),
        ("in/mono.wav", &["--file-loop"], r#""input": "../in/mono.wav", "loop": "file""#),
        ("in/mono.wav", &["--whole-loop"], r#""input": "../in/mono.wav", "loop": "whole""#),
        (
            "in/mono.wav",
            &["--loop", "28:56", "--name", "hero_theme", "--rate", "22050"],
            r#""input": "../in/mono.wav", "loop": {"start": 28, "end": 56}, "name": "hero_theme", "rate": 22050"#,
        ),
        (
            "in/mono.aiff",
            &["--file-loop", "--name", "aiff_loop"],
            r#""input": "../in/mono.aiff", "loop": "file", "name": "aiff_loop""#,
        ),
    ];

    for (n, (input_rel, enc_args, entries)) in mono_cases.iter().enumerate() {
        let enc_out = format!("enc_m{n}.vag");
        let (code, err) = tool(&dir, &[&["encode", input_rel, &enc_out], *enc_args].concat());
        assert_eq!(code, 0, "encode mono {n}: {err}");
        let expected = read(&enc_out);
        if n != 1 {
            assert!(distinct.insert(expected.clone()), "mono case {n} should produce distinct bytes");
        }

        project(&dir, &format!("{entries}, \"output\": \"audio/m{n}.vag\""));
        // Run from another directory.
        let (code, err) = tool(&dir.join("else"), &["build", "../p/sound.vagproj"]);
        assert_eq!(code, 0, "build mono {n}: {err}");
        assert_eq!(read(&format!("p/audio/m{n}.vag")), expected);

        // Run with --out-dir.
        let out_dir = format!("out_m{n}/deep");
        let (code, err) = tool(&dir.join("else"), &["build", "--out-dir", &out_dir, "../p/sound.vagproj"]);
        assert_eq!(code, 0, "build --out-dir mono {n}: {err}");
        assert_eq!(read(&format!("else/{out_dir}/audio/m{n}.vag")), expected);

        // Run from the project's own directory with --force.
        let (code, err) = tool(&dir.join("p"), &["build", "sound.vagproj", "--force"]);
        assert_eq!(code, 0, "build in-dir mono {n}: {err}");
        assert_eq!(read(&format!("p/audio/m{n}.vag")), expected);
    }

    // Stereo cases across WAV and AIFF and every loop kind.
    let stereo_cases: &[(&str, &[&str], &str)] = &[
        ("in/stereo.wav", &[], r#""input": "../in/stereo.wav""#),
        ("in/stereo.wav", &["--file-loop"], r#""input": "../in/stereo.wav", "loop": "file""#),
        ("in/stereo.wav", &["--whole-loop"], r#""input": "../in/stereo.wav", "loop": "whole""#),
        ("in/stereo.aiff", &["--file-loop"], r#""input": "../in/stereo.aiff", "loop": "file""#),
        ("in/stereo.aiff", &[], r#""input": "../in/stereo.aiff", "loop": "none""#),
        ("in/stereo.aiff", &["--whole-loop"], r#""input": "../in/stereo.aiff", "loop": "whole""#),
        (
            "in/stereo.aiff",
            &["--loop", "0:56", "--rate", "48000", "--name", "st16byteslongyes"],
            r#""input": "../in/stereo.aiff", "loop": {"start": 0, "end": 56}, "rate": 48000, "name": "st16byteslongyes""#,
        ),
    ];

    for (n, (input_rel, enc_args, entries)) in stereo_cases.iter().enumerate() {
        let enc_out = format!("enc_s{n}.vag");
        let (code, err) = tool(&dir, &[&["encode", input_rel, &enc_out], *enc_args].concat());
        assert_eq!(code, 0, "encode stereo {n}: {err}");
        let exp_l = read(&format!("enc_s{n}_L.vag"));
        let exp_r = read(&format!("enc_s{n}_R.vag"));
        assert_ne!(exp_l, exp_r);

        project(&dir, &format!("{entries}, \"output\": \"stereo/s{n}.vag\""));
        let (code, err) = tool(&dir.join("else"), &["build", "../p/sound.vagproj"]);
        assert_eq!(code, 0, "build stereo {n}: {err}");
        assert_eq!(read(&format!("p/stereo/s{n}_L.vag")), exp_l);
        assert_eq!(read(&format!("p/stereo/s{n}_R.vag")), exp_r);

        let out_dir = format!("out_s{n}/deep");
        let (code, err) = tool(&dir.join("else"), &["build", "--out-dir", &out_dir, "../p/sound.vagproj"]);
        assert_eq!(code, 0, "build --out-dir stereo {n}: {err}");
        assert_eq!(read(&format!("else/{out_dir}/stereo/s{n}_L.vag")), exp_l);
        assert_eq!(read(&format!("else/{out_dir}/stereo/s{n}_R.vag")), exp_r);
    }

    assert!(!files(&dir).iter().any(|f| f.extension().is_some_and(|e| e == "tmp")));
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn finite_repeats_name_the_loop_setting_and_keep_the_encode_message() {
    let dir = temp_dir("repeats");
    let mut wav = wav_with_smpl(2, 44100, &hand_samples(168, 10), Some((0, 28, 83)));
    // The last word of the smpl loop record is its play count.
    let count = wav.len() - 4;
    wav[count..].copy_from_slice(&3u32.to_le_bytes());
    std::fs::write(dir.join("in/finite.wav"), wav).unwrap();
    let (code, err) = tool(&dir, &["encode", "in/finite.wav", "ref.vag", "--file-loop"]);
    assert_eq!(code, 0, "{err}");
    let note = "file loop specifies 3 repeats, but a VAG loop repeats for ever";
    assert!(err.lines().any(|s| s == format!("vagconv: note: in/finite.wav: {note}")), "{err}");
    project(&dir, r#""input":"../in/finite.wav","output":"audio/mix.take.out","loop":"file""#);
    let (code, err) = tool(&dir, &["build", "p/sound.vagproj"]);
    assert_eq!(code, 0, "{err}");
    assert!(err.contains("\"loop\"") && err.contains(note) && !err.contains("--file-loop"), "{err}");
    for side in ["L", "R"] {
        assert_eq!(
            std::fs::read(dir.join(format!("p/audio/mix.take_{side}.vag"))).unwrap(),
            std::fs::read(dir.join(format!("ref_{side}.vag"))).unwrap()
        );
    }
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn build_notes_and_loop_messages() {
    let dir = temp_dir("notes");
    let s84 = hand_samples(84, 3);
    let s70 = hand_samples(70, 4);
    let s100 = hand_samples(100, 5);
    let s20 = hand_samples(20, 6);

    std::fs::write(dir.join("in/looped.wav"), wav_with_smpl(1, 44100, &s84, Some((0, 28, 83)))).unwrap();
    std::fs::write(dir.join("in/looped.aiff"), aiff_with_loop(1, 84, &s84, Some((28, 84)))).unwrap();
    std::fs::write(dir.join("in/plain70.wav"), wav_with_smpl(1, 44100, &s70, None)).unwrap();
    std::fs::write(dir.join("in/plain100.wav"), wav_with_smpl(1, 44100, &s100, None)).unwrap();
    std::fs::write(dir.join("in/short20.wav"), wav_with_smpl(1, 44100, &s20, None)).unwrap();
    std::fs::write(dir.join("in/pp.wav"), wav_with_smpl(1, 44100, &s84, Some((1, 0, 83)))).unwrap();

    // Omitted "loop" on a file with a stored loop: prints the unused-loop note naming "loop": "file".
    for (input, out) in [("../in/looped.wav", "omitted_w.vag"), ("../in/looped.aiff", "omitted_a.vag")] {
        project(&dir, &format!("\"input\": \"{input}\", \"output\": \"{out}\""));
        let (code, err) = tool(&dir, &["build", "p/sound.vagproj"]);
        assert_eq!(code, 0, "{err}");
        assert!(
            err.contains("stored loop") && err.contains("\"loop\": \"file\"") && !err.contains("--file-loop"),
            "expected unused-loop note naming '\"loop\": \"file\"' in: {err}"
        );
    }

    // Explicit "loop": "none" does NOT print the unused-loop note.
    project(&dir, r#""input": "../in/looped.wav", "output": "explicit_none.vag", "loop": "none""#);
    let (code, err) = tool(&dir, &["build", "p/sound.vagproj"]);
    assert_eq!(code, 0, "{err}");
    assert!(!err.contains("stored loop"), "explicit none should not print unused-loop note: {err}");

    // Format / loop / rate refusals exit 4, name "loop" (never CLI option flags), and suggest valid ranges.
    for (entries, wants, forbids) in [
        (
            r#""input": "../in/plain70.wav", "output": "x.vag", "loop": "whole""#,
            &["\"loop\"", "cut it to 56 samples"][..],
            &["--whole-loop", "84"][..],
        ),
        (
            r#""input": "../in/short20.wav", "output": "x.vag", "loop": "whole""#,
            &["\"loop\"", "28"],
            &["--whole-loop"],
        ),
        (
            r#""input": "../in/plain100.wav", "output": "x.vag", "loop": {"start": 30, "end": 31}"#,
            &["\"loop\"", "28:56 or 0:28"],
            &["--loop"],
        ),
        (
            r#""input": "../in/plain70.wav", "output": "x.vag", "loop": "file""#,
            &["\"loop\"", "no loop"],
            &["--file-loop"],
        ),
        (
            r#""input": "../in/pp.wav", "output": "x.vag", "loop": "file""#,
            &["\"loop\"", "ping-pong"],
            &["--file-loop"],
        ),
        (
            r#""input": "../in/plain70.wav", "output": "x.vag", "rate": 0"#,
            &["invalid sample rate"],
            &["--rate"],
        ),
    ] {
        project(&dir, entries);
        let (code, err) = tool(&dir, &["build", "p/sound.vagproj"]);
        assert_eq!(code, 4, "{entries}: expected exit 4, got {code}: {err}");
        for w in wants {
            assert!(err.contains(w), "{entries}: missing {w:?} in {err:?}");
        }
        for f in forbids {
            assert!(!err.contains(f), "{entries}: forbidden {f:?} in {err:?}");
        }
        assert!(!dir.join("p/x.vag").exists());
    }

    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
#[cfg(unix)] // Creating file symlinks on Windows may require additional privileges.
fn a_link_on_either_side_keeps_both_outputs_untouched() {
    let dir = temp_dir("links");
    let input = dir.join("in/stereo.wav");
    let wav = wav_with_smpl(2, 44100, &hand_samples(168, 11), None);
    std::fs::write(&input, &wav).unwrap();
    project(&dir, r#""input":"../in/stereo.wav","output":"song.vag""#);
    let file = dir.join("p/sound.vagproj");
    let original = std::fs::read(&file).unwrap();
    for (side, source, other) in [("L", &input, "R"), ("R", &file, "L")] {
        let link = dir.join(format!("p/song_{side}.vag"));
        let old = dir.join(format!("p/song_{other}.vag"));
        std::os::unix::fs::symlink(source, &link).unwrap();
        std::fs::write(&old, b"old").unwrap();
        let before = files(&dir);
        let (code, err) = tool(&dir, &["build", "--force", "p/sound.vagproj"]);
        assert_eq!(code, 1, "{err}");
        assert!(err.contains(&format!("song_{side}.vag")), "{err}");
        assert_eq!(std::fs::read_link(&link).unwrap(), *source);
        assert_eq!(std::fs::read(&old).unwrap(), b"old");
        assert_eq!(std::fs::read(&input).unwrap(), wav);
        assert_eq!(std::fs::read(&file).unwrap(), original);
        assert_eq!(files(&dir), before);
        std::fs::remove_file(link).unwrap();
        std::fs::remove_file(old).unwrap();
    }
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn build_protects_existing_files_pairs_inputs_and_project_file() {
    let dir = temp_dir("protect");
    let mono_wav = wav_with_smpl(1, 44100, &hand_samples(56, 7), None);
    let stereo_wav = wav_with_smpl(2, 44100, &hand_samples(56 * 2, 8), None);
    std::fs::write(dir.join("in/mono.wav"), &mono_wav).unwrap();
    std::fs::write(dir.join("in/stereo.wav"), &stereo_wav).unwrap();

    // Mono: existing file protected without --force; --force replaces without touching hard link.
    std::fs::write(dir.join("p/out.vag"), "old").unwrap();
    std::fs::hard_link(dir.join("p/out.vag"), dir.join("old_link.vag")).unwrap();
    project(&dir, r#""input": "../in/mono.wav", "output": "out.vag""#);
    let (code, err) = tool(&dir, &["build", "p/sound.vagproj"]);
    assert!(code == 1 && err.contains("--force"), "{err}");
    assert_eq!(std::fs::read(dir.join("p/out.vag")).unwrap(), b"old");

    let (code, err) = tool(&dir, &["build", "--force", "p/sound.vagproj"]);
    assert_eq!(code, 0, "{err}");
    assert!(std::fs::read(dir.join("p/out.vag")).unwrap().starts_with(b"VAGp"));
    assert_eq!(std::fs::read(dir.join("old_link.vag")).unwrap(), b"old");

    // Stereo: OUT_L exists and OUT_R is free, without --force -> folder unchanged, no temp file!
    let pair_dir = dir.join("pair_l");
    std::fs::create_dir_all(&pair_dir).unwrap();
    std::fs::write(pair_dir.join("song_L.vag"), "old_L").unwrap();
    project(&dir, r#""input": "../in/stereo.wav", "output": "song.vag""#);
    let before = files(&pair_dir);
    let (code, err) = tool(&dir, &["build", "--out-dir", "pair_l", "p/sound.vagproj"]);
    assert!(code == 1 && err.contains("--force"), "{err}");
    assert_eq!(files(&pair_dir), before);
    assert_eq!(std::fs::read(pair_dir.join("song_L.vag")).unwrap(), b"old_L");
    assert!(!pair_dir.join("song_R.vag").exists());

    // Stereo: OUT_R exists and OUT_L is free, without --force -> folder unchanged, no temp file!
    let pair_r_dir = dir.join("pair_r");
    std::fs::create_dir_all(&pair_r_dir).unwrap();
    std::fs::write(pair_r_dir.join("song_R.vag"), "old_R").unwrap();
    let before = files(&pair_r_dir);
    let (code, err) = tool(&dir, &["build", "--out-dir", "pair_r", "p/sound.vagproj"]);
    assert!(code == 1 && err.contains("--force"), "{err}");
    assert_eq!(files(&pair_r_dir), before);
    assert_eq!(std::fs::read(pair_r_dir.join("song_R.vag")).unwrap(), b"old_R");
    assert!(!pair_r_dir.join("song_L.vag").exists());

    // Stereo: --out-dir in/new/.. where input is a hard link to OUT_L -> refused even with --force!
    std::fs::hard_link(dir.join("in/stereo.wav"), dir.join("in/clash_L.vag")).unwrap();
    project(&dir, r#""input": "../in/stereo.wav", "output": "clash.vag""#);
    let (code, err) = tool(&dir, &["build", "--force", "--out-dir", "in/new/..", "p/sound.vagproj"]);
    assert!(code == 1 && err.contains("is an input and the output"), "{err}");
    assert_eq!(std::fs::read(dir.join("in/stereo.wav")).unwrap(), stereo_wav);
    assert_eq!(std::fs::read(dir.join("in/clash_L.vag")).unwrap(), stereo_wav);
    assert!(!dir.join("in/clash_R.vag").exists());

    // Stereo pair where one output name IS the project file itself (song_L.vag) -> refused!
    let proj_pair = dir.join("proj_pair");
    std::fs::create_dir_all(&proj_pair).unwrap();
    let proj_file = proj_pair.join("track_L.vag");
    let proj_text = r#"{"project": "vag", "version": 1, "input": "../in/stereo.wav", "output": "track.vag"}"#;
    std::fs::write(&proj_file, proj_text).unwrap();
    let before = files(&proj_pair);
    let (code, err) = tool(&dir, &["build", "--force", "proj_pair/track_L.vag"]);
    assert!(code == 1 && err.contains("is an input and the output"), "{err}");
    assert_eq!(std::fs::read_to_string(&proj_file).unwrap(), proj_text);
    assert_eq!(files(&proj_pair), before);

    // Stereo pair where OUT_R is a hard link to the project file -> refused!
    let proj_pair_r = dir.join("proj_pair_r");
    std::fs::create_dir_all(&proj_pair_r).unwrap();
    project(&dir, r#""input": "../in/stereo.wav", "output": "track.vag""#);
    let p_bytes = std::fs::read(dir.join("p/sound.vagproj")).unwrap();
    std::fs::hard_link(dir.join("p/sound.vagproj"), proj_pair_r.join("track_R.vag")).unwrap();
    let before = files(&proj_pair_r);
    let (code, err) = tool(&dir, &["build", "--force", "--out-dir", "proj_pair_r", "p/sound.vagproj"]);
    assert!(code == 1 && err.contains("is an input and the output"), "{err}");
    assert_eq!(std::fs::read(dir.join("p/sound.vagproj")).unwrap(), p_bytes);
    assert_eq!(files(&proj_pair_r), before);

    // Case-spelling mismatch on disk (folder and stereo channel file), including through --out-dir else/x/..
    std::fs::create_dir_all(dir.join("else/Audio")).unwrap();
    std::fs::write(dir.join("else/Audio/Clip_L.vag"), "old").unwrap();
    for (output, folder, want) in [
        ("audio/clip.vag", "else", "audio is spelled Audio"),
        ("Audio/clip.vag", "else", "clip_L.vag is spelled Clip_L.vag"),
        ("audio/new.vag", "else/x/..", "audio is spelled Audio"),
    ] {
        project(&dir, &format!("\"input\": \"../in/stereo.wav\", \"output\": \"{output}\""));
        let before = files(&dir);
        let (code, err) = tool(&dir, &["build", "--force", "--out-dir", folder, "p/sound.vagproj"]);
        assert!(code == 1 && err.contains(want), "{output} in {folder}: want {want:?} in {err:?}");
        assert_eq!(files(&dir), before);
        assert_eq!(std::fs::read(dir.join("else/Audio/Clip_L.vag")).unwrap(), b"old");
    }

    // Folder as output refused even with --force.
    std::fs::create_dir(dir.join("p/dir.vag")).unwrap();
    project(&dir, r#""input": "../in/mono.wav", "output": "dir.vag""#);
    let (code, err) = tool(&dir, &["build", "--force", "p/sound.vagproj"]);
    assert!(code == 1 && err.contains("not a regular file"), "{err}");

    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn build_mistyped_commands_and_bad_projects_leave_disk_unchanged() {
    let dir = temp_dir("bad");
    std::fs::write(dir.join("in/mono.wav"), wav_with_smpl(1, 44100, &hand_samples(56, 9), None)).unwrap();
    std::fs::write(dir.join("p/o.vag"), "old").unwrap();

    for (args, want) in [
        (&["build"][..], "exactly one project file is needed, 0 given"),
        (&["build", "a", "b"], "2 given"),
        (&["build", "a", "--out-dir"], "--out-dir needs a value"),
        (&["build", "--out-dir", "--force", "a"], "--out-dir needs a value"),
        (&["build", "--out-dir", "", "a"], "--out-dir needs a value"),
        (&["build", "--out-dir", "x", "--out-dir", "y", "a"], "--out-dir given twice"),
        (&["build", "--loop", "0:28", "a"], "unknown option: --loop"),
        (&["build", "none.vagproj"], "none.vagproj: cannot read it"),
    ] {
        let (code, err) = tool(&dir, args);
        assert!(code == 1 && err.contains(want), "{args:?}: want {want:?} in {err:?}");
    }

    for (entries, want) in [
        (r#""input": "../in/mono.wav", "output": "o.vag", "loop": null"#, "line 1"),
        (r#""input": "../in/mono.wav", "output": "o.vag", "loop": "pingpong""#, "line 1"),
        (r#""input": "../in/mono.wav", "output": "o.vag", "loop": {}"#, "line 1"),
        (r#""input": "../in/mono.wav", "output": "o.vag", "loop": {"start": 0, "end": 28, "extra": 1}"#, "unknown field"),
        (r#""input": "../in/mono.wav", "output": "o.vag", "loop": {"start": 0, "start": 28, "end": 56}"#, "duplicate field"),
        (r#""input": "../in/mono.wav", "output": "o.vag", "name": "12345678901234567""#, "16"),
        (r#""input": "../in/mono.wav", "output": "../o.vag""#, "leaves the output folder"),
        (r#""input": "../in/mono.wav", "output": "o.vag", "fps": 25"#, "unknown field"),
    ] {
        project(&dir, entries);
        let before = files(&dir);
        let (code, err) = tool(&dir, &["build", "--force", "p/sound.vagproj"]);
        assert!(
            code == 1 && err.contains(want) && err.contains("sound.vagproj: "),
            "{entries}: want {want:?} in {err:?}"
        );
        assert_eq!(std::fs::read(dir.join("p/o.vag")).unwrap(), b"old");
        assert_eq!(files(&dir), before);
    }

    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn stereo_project_names_keep_the_folder_on_both_channels() {
    let dir = temp_dir("stereo-folder");
    let wav = wav_with_smpl(2, 44100, &hand_samples(224, 1), None);
    std::fs::write(dir.join("p/song.wav"), wav).unwrap();
    std::fs::write(
        dir.join("p/song.vagproj"),
        r#"{"project":"vag","version":1,"input":"song.wav","output":"Musik für zwei/song.vag"}"#,
    ).unwrap();
    let args = ["build", "p/song.vagproj"];
    let (code, message) = tool(&dir, &args);
    assert_eq!(code, 0, "{message}");
    let left = Path::new("p").join("Musik für zwei").join("song_L.vag");
    let right = left.with_file_name("song_R.vag");
    for path in [&left, &right] {
        assert!(message.contains(path.to_str().unwrap()), "{message}");
        assert!(dir.join(path).is_file());
    }
    let (code, error) = tool(&dir, &args);
    assert_eq!(code, 1, "{error}");
    assert!(error.contains(left.to_str().unwrap()), "{error}");
    std::fs::remove_dir_all(dir).unwrap();
}
