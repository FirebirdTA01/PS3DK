//! CLI tests for `vagconv encode --channel left|right` (single-file and `--out-dir` batch).

use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, Output};

fn temp_dir(test: &str) -> PathBuf {
    let dir = std::env::temp_dir().join(format!("vagconv-channel-{test}-{}", std::process::id()));
    let _ = fs::remove_dir_all(&dir);
    fs::create_dir_all(&dir).unwrap();
    dir
}

fn vagconv() -> Command {
    let program: PathBuf = match std::env::var_os("PS3DK_TEST_PROGRAM_DIR").filter(|dir| !dir.is_empty()) {
        Some(dir) => std::env::current_dir().unwrap().join(dir).join(format!("vagconv{}", std::env::consts::EXE_SUFFIX)),
        None => env!("CARGO_BIN_EXE_vagconv").into(),
    };
    Command::new(program)
}

fn run(args: &[&str]) -> Output {
    vagconv().args(args).output().expect("failed to run vagconv")
}

fn run_in(cwd: &Path, args: &[&str]) -> Output {
    vagconv().current_dir(cwd).args(args).output().expect("failed to run vagconv")
}

#[cfg(unix)]
fn run_with_timeout(cwd: Option<&Path>, args: &[&str], limit: std::time::Duration) -> Output {
    use std::io::Read;
    use std::process::Stdio;
    let mut cmd = vagconv();
    if let Some(dir) = cwd {
        cmd.current_dir(dir);
    }
    let mut child = cmd
        .args(args)
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .expect("failed to spawn vagconv");
    let start = std::time::Instant::now();
    loop {
        if let Some(status) = child.try_wait().expect("try_wait failed") {
            let mut stdout = Vec::new();
            let mut stderr = Vec::new();
            if let Some(mut s) = child.stdout.take() {
                let _ = s.read_to_end(&mut stdout);
            }
            if let Some(mut s) = child.stderr.take() {
                let _ = s.read_to_end(&mut stderr);
            }
            return Output { status, stdout, stderr };
        }
        if start.elapsed() >= limit {
            let _ = child.kill();
            let _ = child.wait();
            panic!("vagconv hung for {:?} on args {:?}", limit, args);
        }
        std::thread::sleep(std::time::Duration::from_millis(20));
    }
}

#[cfg(unix)]
fn mkfifo(path: &Path) {
    let st = Command::new("mkfifo").arg(path).status().expect("mkfifo failed");
    assert!(st.success(), "mkfifo failed for {}", path.display());
}

/// Build a 16-bit PCM WAV where stereo left and right carry very different waveforms
/// so swapping channels produces clearly different VAG output.
fn make_distinct_wav(channels: u16, sample_rate: u32, frames: usize, smpl_loop: Option<(u32, u32)>) -> Vec<u8> {
    let mut pcm = Vec::with_capacity(frames * usize::from(channels) * 2);
    for f in 0..frames {
        // Left: gentle low-frequency ramp
        let l = (((f as i32 * 211) % 16000) - 8000) as i16;
        pcm.extend_from_slice(&l.to_le_bytes());
        if channels == 2 {
            // Right: sharp alternating high-energy pattern (unmistakably distinct from left)
            let r = if f % 4 < 2 { 18000i16 } else { -18000i16 };
            pcm.extend_from_slice(&r.to_le_bytes());
        }
    }
    let mut body = Vec::new();
    body.extend_from_slice(b"WAVE");
    body.extend_from_slice(b"fmt ");
    body.extend_from_slice(&16u32.to_le_bytes());
    body.extend_from_slice(&1u16.to_le_bytes());
    body.extend_from_slice(&channels.to_le_bytes());
    body.extend_from_slice(&sample_rate.to_le_bytes());
    let byte_rate = sample_rate * u32::from(channels) * 2;
    body.extend_from_slice(&byte_rate.to_le_bytes());
    body.extend_from_slice(&(channels * 2).to_le_bytes());
    body.extend_from_slice(&16u16.to_le_bytes());
    body.extend_from_slice(b"data");
    body.extend_from_slice(&(pcm.len() as u32).to_le_bytes());
    body.extend_from_slice(&pcm);
    if let Some((start, end_inclusive)) = smpl_loop {
        body.extend_from_slice(b"smpl");
        body.extend_from_slice(&60u32.to_le_bytes());
        body.extend_from_slice(&[0u8; 28]);
        body.extend_from_slice(&1u32.to_le_bytes());
        body.extend_from_slice(&0u32.to_le_bytes());
        body.extend_from_slice(&0u32.to_le_bytes());
        body.extend_from_slice(&0u32.to_le_bytes());
        body.extend_from_slice(&start.to_le_bytes());
        body.extend_from_slice(&end_inclusive.to_le_bytes());
        body.extend_from_slice(&0u32.to_le_bytes());
        body.extend_from_slice(&0u32.to_le_bytes());
    }
    let mut wav = Vec::with_capacity(8 + body.len());
    wav.extend_from_slice(b"RIFF");
    wav.extend_from_slice(&(body.len() as u32).to_le_bytes());
    wav.extend_from_slice(&body);
    wav
}

fn extended80(rate: u32) -> [u8; 10] {
    let shift = rate.leading_zeros();
    let exp = (16383 + 31 - shift) as u16;
    let mantissa = (u64::from(rate) << (shift + 32)) as u64;
    let mut out = [0u8; 10];
    out[0..2].copy_from_slice(&exp.to_be_bytes());
    out[2..10].copy_from_slice(&mantissa.to_be_bytes());
    out
}

/// Stereo AIFF with distinct L/R waveforms and optional forward sustain loop.
fn make_distinct_aiff(channels: u16, sample_rate: u32, frames: usize, inst_loop: Option<(u32, u32)>) -> Vec<u8> {
    let mut pcm = Vec::with_capacity(frames * usize::from(channels) * 2);
    for f in 0..frames {
        let l = (((f as i32 * 313) % 14000) - 7000) as i16;
        pcm.extend_from_slice(&l.to_be_bytes());
        if channels == 2 {
            let r = if f % 6 < 3 { 20000i16 } else { -20000i16 };
            pcm.extend_from_slice(&r.to_be_bytes());
        }
    }
    let mut body = Vec::new();
    body.extend_from_slice(b"AIFF");
    body.extend_from_slice(b"COMM");
    body.extend_from_slice(&18u32.to_be_bytes());
    body.extend_from_slice(&channels.to_be_bytes());
    body.extend_from_slice(&(frames as u32).to_be_bytes());
    body.extend_from_slice(&16u16.to_be_bytes());
    body.extend_from_slice(&extended80(sample_rate));
    body.extend_from_slice(b"SSND");
    body.extend_from_slice(&((8 + pcm.len()) as u32).to_be_bytes());
    body.extend_from_slice(&0u32.to_be_bytes());
    body.extend_from_slice(&0u32.to_be_bytes());
    body.extend_from_slice(&pcm);
    if let Some((start, end_exclusive)) = inst_loop {
        let mut mark = Vec::new();
        mark.extend_from_slice(&2u16.to_be_bytes());
        for (id, pos, label) in [(1u16, start, b"a" as &[u8]), (2u16, end_exclusive, b"b")] {
            mark.extend_from_slice(&id.to_be_bytes());
            mark.extend_from_slice(&pos.to_be_bytes());
            mark.push(label.len() as u8);
            mark.extend_from_slice(label);
            if (1 + label.len()) % 2 == 1 {
                mark.push(0);
            }
        }
        body.extend_from_slice(b"MARK");
        body.extend_from_slice(&(mark.len() as u32).to_be_bytes());
        body.extend_from_slice(&mark);
        let mut inst = [0u8; 20];
        inst[8..10].copy_from_slice(&1u16.to_be_bytes());
        inst[10..12].copy_from_slice(&1u16.to_be_bytes());
        inst[12..14].copy_from_slice(&2u16.to_be_bytes());
        body.extend_from_slice(b"INST");
        body.extend_from_slice(&20u32.to_be_bytes());
        body.extend_from_slice(&inst);
    }
    let mut aiff = Vec::with_capacity(8 + body.len());
    aiff.extend_from_slice(b"FORM");
    aiff.extend_from_slice(&(body.len() as u32).to_be_bytes());
    aiff.extend_from_slice(&body);
    aiff
}

#[test]
fn single_file_channel_left_and_right_match_full_stereo_and_write_exact_path() {
    let dir = temp_dir("single-parity");
    let wav = dir.join("stereo.wav");
    let aiff = dir.join("stereo.aiff");
    fs::write(&wav, make_distinct_wav(2, 44100, 112, Some((28, 83)))).unwrap();
    fs::write(&aiff, make_distinct_aiff(2, 48000, 112, Some((28, 84)))).unwrap();

    for (fmt_tag, input) in [("wav", &wav), ("aiff", &aiff)] {
        for (opt_tag, extra) in [
            ("plain", &[][..]),
            ("whole", &["--whole-loop"][..]),
            ("file", &["--file-loop"][..]),
            ("range-rate-name", &["--loop", "0:56", "--rate", "22050", "--name", "track01"][..]),
        ] {
            let sub = dir.join(format!("{fmt_tag}_{opt_tag}"));
            fs::create_dir_all(&sub).unwrap();
            let full = sub.join("full.vag");
            let mut fargs = vec!["encode", input.to_str().unwrap(), full.to_str().unwrap()];
            fargs.extend_from_slice(extra);
            let r_full = run(&fargs);
            assert_eq!(r_full.status.code(), Some(0), "full {fmt_tag} {opt_tag}: {}", String::from_utf8_lossy(&r_full.stderr));
            let full_l = fs::read(sub.join("full_L.vag")).unwrap();
            let full_r = fs::read(sub.join("full_R.vag")).unwrap();
            assert_ne!(full_l, full_r, "test fixture must keep L and R distinct");

            // --channel left writes EXACTLY single_l.vag (no _L or _R added).
            let single_l = sub.join("exact_left.vag");
            let mut largs = vec!["encode", input.to_str().unwrap(), single_l.to_str().unwrap(), "--channel", "left"];
            largs.extend_from_slice(extra);
            let r_l = run(&largs);
            assert_eq!(r_l.status.code(), Some(0), "left {fmt_tag} {opt_tag}: {}", String::from_utf8_lossy(&r_l.stderr));
            assert!(single_l.is_file());
            assert!(!sub.join("exact_left_L.vag").exists());
            assert!(!sub.join("exact_left_R.vag").exists());
            assert_eq!(fs::read(&single_l).unwrap(), full_l, "left mismatch for {fmt_tag} {opt_tag}");

            // --channel right writes EXACTLY single_r.vag (no _L or _R added).
            let single_r = sub.join("exact_right.vag");
            let mut rargs = vec!["encode", "--channel", "right", input.to_str().unwrap(), single_r.to_str().unwrap()];
            rargs.extend_from_slice(extra);
            let r_r = run(&rargs);
            assert_eq!(r_r.status.code(), Some(0), "right {fmt_tag} {opt_tag}: {}", String::from_utf8_lossy(&r_r.stderr));
            assert!(single_r.is_file());
            assert!(!sub.join("exact_right_L.vag").exists());
            assert!(!sub.join("exact_right_R.vag").exists());
            assert_eq!(fs::read(&single_r).unwrap(), full_r, "right mismatch for {fmt_tag} {opt_tag}");
        }
    }

    let _ = fs::remove_dir_all(&dir);
}

#[test]
fn batch_channel_left_then_right_builds_exact_pair_and_skip_ignores_other_half() {
    let dir = temp_dir("batch-parity");
    let src = dir.join("in");
    fs::create_dir_all(&src).unwrap();
    let s1 = src.join("song.wav");
    let s2 = src.join("fx.aiff");
    fs::write(&s1, make_distinct_wav(2, 44100, 112, Some((28, 83)))).unwrap();
    fs::write(&s2, make_distinct_aiff(2, 48000, 112, Some((28, 84)))).unwrap();

    // Full batch run for reference bytes.
    let ref_dir = dir.join("ref");
    let r_ref = run(&[
        "encode",
        "--out-dir",
        ref_dir.to_str().unwrap(),
        "--file-loop",
        s1.to_str().unwrap(),
        s2.to_str().unwrap(),
    ]);
    assert_eq!(r_ref.status.code(), Some(0), "{}", String::from_utf8_lossy(&r_ref.stderr));

    // Left run then right run into the same --out-dir (without --force!) produces the exact pair.
    let out_dir = dir.join("out");
    let r_l = run(&[
        "encode",
        "--out-dir",
        out_dir.to_str().unwrap(),
        "--channel",
        "left",
        "--file-loop",
        s1.to_str().unwrap(),
        s2.to_str().unwrap(),
    ]);
    let stderr_l = String::from_utf8_lossy(&r_l.stderr);
    assert_eq!(r_l.status.code(), Some(0), "{stderr_l}");
    assert!(stderr_l.contains("2 written, 0 skipped, 0 failed"), "{stderr_l}");
    assert!(out_dir.join("song_L.vag").is_file());
    assert!(out_dir.join("fx_L.vag").is_file());
    assert!(!out_dir.join("song_R.vag").exists());
    assert!(!out_dir.join("fx_R.vag").exists());

    let r_r = run(&[
        "encode",
        "--out-dir",
        out_dir.to_str().unwrap(),
        "--channel",
        "right",
        "--file-loop",
        s1.to_str().unwrap(),
        s2.to_str().unwrap(),
    ]);
    let stderr_r = String::from_utf8_lossy(&r_r.stderr);
    assert_eq!(r_r.status.code(), Some(0), "{stderr_r}");
    assert!(stderr_r.contains("2 written, 0 skipped, 0 failed"), "{stderr_r}");

    for name in ["song_L.vag", "song_R.vag", "fx_L.vag", "fx_R.vag"] {
        assert_eq!(
            fs::read(out_dir.join(name)).unwrap(),
            fs::read(ref_dir.join(name)).unwrap(),
            "batch channel mismatch on {name}"
        );
    }

    // --skip-existing with only _L present and --channel right: writes _R, no half-pair error, keeps _L.
    let skip_dir = dir.join("skip");
    fs::create_dir_all(&skip_dir).unwrap();
    fs::write(skip_dir.join("song_L.vag"), b"KEEP-LEFT").unwrap();
    let r_skip_r = run(&[
        "encode",
        "--out-dir",
        skip_dir.to_str().unwrap(),
        "--skip-existing",
        "--channel",
        "right",
        "--file-loop",
        s1.to_str().unwrap(),
    ]);
    let stderr_sr = String::from_utf8_lossy(&r_skip_r.stderr);
    assert_eq!(r_skip_r.status.code(), Some(0), "{stderr_sr}");
    assert!(stderr_sr.contains("1 written, 0 skipped, 0 failed"), "{stderr_sr}");
    assert!(!stderr_sr.contains("only one half"), "{stderr_sr}");
    assert_eq!(fs::read(skip_dir.join("song_L.vag")).unwrap(), b"KEEP-LEFT");
    assert_eq!(fs::read(skip_dir.join("song_R.vag")).unwrap(), fs::read(ref_dir.join("song_R.vag")).unwrap());

    // --skip-existing with _L present and --channel left: skips cleanly without touching _L.
    let r_skip_l = run(&[
        "encode",
        "--out-dir",
        skip_dir.to_str().unwrap(),
        "--skip-existing",
        "--channel",
        "left",
        "--file-loop",
        s1.to_str().unwrap(),
    ]);
    let stderr_sl = String::from_utf8_lossy(&r_skip_l.stderr);
    assert_eq!(r_skip_l.status.code(), Some(0), "{stderr_sl}");
    assert!(stderr_sl.contains("0 written, 1 skipped, 0 failed"), "{stderr_sl}");
    assert_eq!(fs::read(skip_dir.join("song_L.vag")).unwrap(), b"KEEP-LEFT");

    let _ = fs::remove_dir_all(&dir);
}

#[test]
fn mono_input_is_refused_with_exit_4_in_single_and_continues_in_batch() {
    let dir = temp_dir("mono-refusal");
    let src = dir.join("in");
    fs::create_dir_all(&src).unwrap();
    let mono = src.join("mono.wav");
    let stereo = src.join("stereo.wav");
    fs::write(&mono, make_distinct_wav(1, 44100, 56, None)).unwrap();
    fs::write(&stereo, make_distinct_wav(2, 44100, 56, None)).unwrap();

    // Single mode: mono refused by name, exit 4, no output written.
    let single_out = dir.join("single.vag");
    let r = run(&["encode", mono.to_str().unwrap(), single_out.to_str().unwrap(), "--channel", "left"]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(4), "{stderr}");
    assert!(stderr.contains("mono.wav"), "{stderr}");
    assert!(!single_out.exists());

    // Batch mode: mono fails by name, stereo succeeds, exit 4.
    let batch_out = dir.join("batch");
    let r = run(&[
        "encode",
        "--out-dir",
        batch_out.to_str().unwrap(),
        "--channel",
        "right",
        mono.to_str().unwrap(),
        stereo.to_str().unwrap(),
    ]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(4), "{stderr}");
    assert!(stderr.contains("mono.wav"), "{stderr}");
    assert!(stderr.contains("1 written, 0 skipped, 1 failed"), "{stderr}");
    assert!(batch_out.join("stereo_R.vag").is_file());
    assert!(!batch_out.join("stereo_L.vag").exists());
    assert!(!batch_out.join("mono_R.vag").exists());
    assert!(!batch_out.join("mono.vag").exists());

    // Batch with ONLY mono input: DIR is not created, exit 4.
    let empty_out = dir.join("only_mono");
    let r = run(&[
        "encode",
        "--out-dir",
        empty_out.to_str().unwrap(),
        "--channel",
        "left",
        mono.to_str().unwrap(),
    ]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(4), "{stderr}");
    assert!(stderr.contains("mono.wav"), "{stderr}");
    assert!(!empty_out.exists());

    let _ = fs::remove_dir_all(&dir);
}

#[test]
fn channel_option_validation_other_commands_and_double_dash() {
    let dir = temp_dir("validation");
    let src = dir.join("src");
    fs::create_dir_all(&src).unwrap();
    let stereo = src.join("s.wav");
    fs::write(&stereo, make_distinct_wav(2, 44100, 56, None)).unwrap();

    // Bad values, missing value, and duplicate --channel all exit 1 and create no output.
    let out = dir.join("never.vag");
    for args in [
        vec!["encode", stereo.to_str().unwrap(), out.to_str().unwrap(), "--channel", "center"],
        vec!["encode", stereo.to_str().unwrap(), out.to_str().unwrap(), "--channel", "L"],
        vec!["encode", stereo.to_str().unwrap(), out.to_str().unwrap(), "--channel", "LEFT"],
        vec!["encode", stereo.to_str().unwrap(), out.to_str().unwrap(), "--channel", ""],
        vec!["encode", stereo.to_str().unwrap(), out.to_str().unwrap(), "--channel"],
        vec!["encode", stereo.to_str().unwrap(), out.to_str().unwrap(), "--channel", "left", "--channel", "right"],
        vec!["encode", stereo.to_str().unwrap(), out.to_str().unwrap(), "--channel", "left", "--channel", "left"],
    ] {
        let r = run(&args);
        assert_eq!(r.status.code(), Some(1), "{args:?}: {}", String::from_utf8_lossy(&r.stderr));
        assert!(!out.exists(), "{args:?}");
    }

    // decode, build, and info refuse --channel with exit 1.
    let vag_in = dir.join("in.vag");
    let r = run(&["encode", stereo.to_str().unwrap(), vag_in.to_str().unwrap(), "--channel", "left"]);
    assert_eq!(r.status.code(), Some(0), "{}", String::from_utf8_lossy(&r.stderr));
    let wav_out = dir.join("out.wav");
    for args in [
        vec!["decode", "--channel", "left", vag_in.to_str().unwrap(), wav_out.to_str().unwrap()],
        vec!["build", "--channel", "left", "missing.vagproj"],
        vec!["info", "--channel", "left", vag_in.to_str().unwrap()],
    ] {
        let r = run(&args);
        assert_eq!(r.status.code(), Some(1), "{args:?}: {}", String::from_utf8_lossy(&r.stderr));
    }

    // After "--", "--channel" is treated as a literal filename (both single and batch).
    let lit = src.join("--channel");
    fs::write(&lit, make_distinct_wav(2, 44100, 56, None)).unwrap();

    let single_lit_out = dir.join("lit_single.vag");
    let r = run_in(&src, &["encode", "--channel", "left", "--", "--channel", single_lit_out.to_str().unwrap()]);
    assert_eq!(r.status.code(), Some(0), "single -- --channel: {}", String::from_utf8_lossy(&r.stderr));
    assert!(fs::read(&single_lit_out).unwrap().starts_with(b"VAGp"));

    let batch_lit_dir = dir.join("lit_batch");
    let r = run_in(&src, &["encode", "--out-dir", batch_lit_dir.to_str().unwrap(), "--", "--channel"]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(0), "batch -- --channel: {stderr}");
    assert!(batch_lit_dir.join("--channel_L.vag").is_file());
    assert!(batch_lit_dir.join("--channel_R.vag").is_file());

    let _ = fs::remove_dir_all(&dir);
}

#[test]
fn other_channel_target_is_neither_checked_nor_touched_while_chosen_target_keeps_all_checks() {
    let dir = temp_dir("other-untouched");
    let src = dir.join("in");
    fs::create_dir_all(&src).unwrap();
    let s = src.join("s.wav");
    let s_bytes = make_distinct_wav(2, 44100, 56, None);
    fs::write(&s, &s_bytes).unwrap();

    // 1. Batch --channel left when out/s_R.vag is an existing file (even WITHOUT --force),
    //    or a directory, or a hardlink to input s.wav: all succeed and leave s_R.vag untouched!
    let out_file = dir.join("out_file");
    fs::create_dir_all(&out_file).unwrap();
    fs::write(out_file.join("s_R.vag"), b"KEEP-OTHER-R").unwrap();
    let r = run(&["encode", "--out-dir", out_file.to_str().unwrap(), "--channel", "left", s.to_str().unwrap()]);
    assert_eq!(r.status.code(), Some(0), "{}", String::from_utf8_lossy(&r.stderr));
    assert!(fs::read(out_file.join("s_L.vag")).unwrap().starts_with(b"VAGp"));
    assert_eq!(fs::read(out_file.join("s_R.vag")).unwrap(), b"KEEP-OTHER-R");

    let out_dir_other = dir.join("out_dir_other");
    fs::create_dir_all(out_dir_other.join("s_R.vag")).unwrap();
    let r = run(&["encode", "--out-dir", out_dir_other.to_str().unwrap(), "--channel", "left", s.to_str().unwrap()]);
    assert_eq!(r.status.code(), Some(0), "dir at other channel must not block: {}", String::from_utf8_lossy(&r.stderr));
    assert!(out_dir_other.join("s_L.vag").is_file());
    assert!(out_dir_other.join("s_R.vag").is_dir());

    let out_link_other = dir.join("out_link_other");
    fs::create_dir_all(&out_link_other).unwrap();
    fs::hard_link(&s, out_link_other.join("s_R.vag")).unwrap();
    let r = run(&["encode", "--out-dir", out_link_other.to_str().unwrap(), "--channel", "left", s.to_str().unwrap()]);
    assert_eq!(r.status.code(), Some(0), "hardlink at other channel must not block: {}", String::from_utf8_lossy(&r.stderr));
    assert!(out_link_other.join("s_L.vag").is_file());
    assert_eq!(fs::read(&s).unwrap(), s_bytes);

    // 2. Chosen channel still enforces all protections:
    //    - single mode input == output (hardlink) refused
    let hard_out = dir.join("hard_out.vag");
    fs::hard_link(&s, &hard_out).unwrap();
    let r = run(&["encode", s.to_str().unwrap(), hard_out.to_str().unwrap(), "--channel", "left"]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("is the input and the output"), "{stderr}");
    assert_eq!(fs::read(&s).unwrap(), s_bytes);

    //    - single mode folder spelling refused
    let r = run_in(&dir, &["encode", "in/s.wav", "new/", "--channel", "right"]);
    assert_eq!(r.status.code(), Some(1));
    assert!(String::from_utf8_lossy(&r.stderr).contains("names a folder"));

    //    - batch chosen channel hardlinked to input refused even with --force
    let out_link_chosen = dir.join("out_link_chosen");
    fs::create_dir_all(&out_link_chosen).unwrap();
    fs::hard_link(&s, out_link_chosen.join("s_L.vag")).unwrap();
    let r = run(&["encode", "--out-dir", out_link_chosen.to_str().unwrap(), "--force", "--channel", "left", s.to_str().unwrap()]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("is an input and the output"), "{stderr}");
    assert_eq!(fs::read(&s).unwrap(), s_bytes);

    //    - batch collision on chosen channel refused before creating out_dir
    let src2 = dir.join("in2");
    fs::create_dir_all(&src2).unwrap();
    let s2 = src2.join("s.wav");
    fs::write(&s2, &s_bytes).unwrap();
    let out_coll = dir.join("out_coll");
    let r = run(&["encode", "--out-dir", out_coll.to_str().unwrap(), "--channel", "right", s.to_str().unwrap(), s2.to_str().unwrap()]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("collision") && stderr.contains("s_R.vag"), "{stderr}");
    assert!(!out_coll.exists());

    //    - Unix: FIFO at OTHER channel is ignored (no hang, succeeds!), while FIFO at CHOSEN channel is refused without hanging!
    #[cfg(unix)]
    {
        use std::os::unix::fs::FileTypeExt;
        let out_fifo_other = dir.join("out_fifo_other");
        fs::create_dir_all(&out_fifo_other).unwrap();
        let other_fifo = out_fifo_other.join("s_R.vag");
        mkfifo(&other_fifo);
        let r = run_with_timeout(
            None,
            &["encode", "--out-dir", out_fifo_other.to_str().unwrap(), "--channel", "left", s.to_str().unwrap()],
            std::time::Duration::from_secs(5),
        );
        assert_eq!(r.status.code(), Some(0), "FIFO at other channel must not block: {}", String::from_utf8_lossy(&r.stderr));
        assert!(out_fifo_other.join("s_L.vag").is_file());
        assert!(fs::symlink_metadata(&other_fifo).unwrap().file_type().is_fifo());

        let out_fifo_chosen = dir.join("out_fifo_chosen");
        fs::create_dir_all(&out_fifo_chosen).unwrap();
        let chosen_fifo = out_fifo_chosen.join("s_L.vag");
        mkfifo(&chosen_fifo);
        let r = run_with_timeout(
            None,
            &["encode", "--out-dir", out_fifo_chosen.to_str().unwrap(), "--force", "--channel", "left", s.to_str().unwrap()],
            std::time::Duration::from_secs(5),
        );
        let stderr = String::from_utf8_lossy(&r.stderr);
        assert_eq!(r.status.code(), Some(1), "{stderr}");
        assert!(stderr.contains("not a regular file"), "{stderr}");
        assert!(fs::symlink_metadata(&chosen_fifo).unwrap().file_type().is_fifo());
    }

    let _ = fs::remove_dir_all(&dir);
}
