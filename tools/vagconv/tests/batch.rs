//! Batch mode CLI tests: `vagconv encode --out-dir DIR ...` and `vagconv decode --out-dir DIR ...`.

use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, Output};

fn temp_dir(test: &str) -> PathBuf {
    let dir = std::env::temp_dir().join(format!("vagconv-batch-{test}-{}", std::process::id()));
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

/// Hand-written 16-bit PCM WAV (with optional forward smpl loop).
fn make_wav(channels: u16, sample_rate: u32, frames: usize, smpl_loop: Option<(u32, u32)>) -> Vec<u8> {
    let mut pcm = Vec::with_capacity(frames * usize::from(channels) * 2);
    for f in 0..frames {
        for c in 0..usize::from(channels) {
            let s = (((f as i32 * 317 + c as i32 * 911) % 20000) - 10000) as i16;
            pcm.extend_from_slice(&s.to_le_bytes());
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
        body.extend_from_slice(&60u32.to_le_bytes()); // 36 header + 24 loop
        body.extend_from_slice(&[0u8; 28]);
        body.extend_from_slice(&1u32.to_le_bytes()); // num sample loops
        body.extend_from_slice(&0u32.to_le_bytes()); // sampler data
        body.extend_from_slice(&0u32.to_le_bytes()); // cue point id
        body.extend_from_slice(&0u32.to_le_bytes()); // type 0 = forward
        body.extend_from_slice(&start.to_le_bytes());
        body.extend_from_slice(&end_inclusive.to_le_bytes());
        body.extend_from_slice(&0u32.to_le_bytes()); // fraction
        body.extend_from_slice(&0u32.to_le_bytes()); // play count
    }
    let mut wav = Vec::with_capacity(8 + body.len());
    wav.extend_from_slice(b"RIFF");
    wav.extend_from_slice(&(body.len() as u32).to_le_bytes());
    wav.extend_from_slice(&body);
    wav
}

/// Encode an integer sample rate as 80-bit IEEE 754 extended float (big-endian).
fn extended80(rate: u32) -> [u8; 10] {
    let shift = rate.leading_zeros();
    let exp = (16383 + 31 - shift) as u16;
    let mantissa = (u64::from(rate) << (shift + 32)) as u64;
    let mut out = [0u8; 10];
    out[0..2].copy_from_slice(&exp.to_be_bytes());
    out[2..10].copy_from_slice(&mantissa.to_be_bytes());
    out
}

/// Hand-written 16-bit big-endian PCM AIFF (with optional forward INST/MARK sustain loop).
fn make_aiff(channels: u16, sample_rate: u32, frames: usize, inst_loop: Option<(u32, u32)>) -> Vec<u8> {
    let mut pcm = Vec::with_capacity(frames * usize::from(channels) * 2);
    for f in 0..frames {
        for c in 0..usize::from(channels) {
            let s = (((f as i32 * 409 + c as i32 * 733) % 20000) - 10000) as i16;
            pcm.extend_from_slice(&s.to_be_bytes());
        }
    }
    let mut body = Vec::new();
    body.extend_from_slice(b"AIFF");
    // COMM (18 bytes)
    body.extend_from_slice(b"COMM");
    body.extend_from_slice(&18u32.to_be_bytes());
    body.extend_from_slice(&channels.to_be_bytes());
    body.extend_from_slice(&(frames as u32).to_be_bytes());
    body.extend_from_slice(&16u16.to_be_bytes());
    body.extend_from_slice(&extended80(sample_rate));
    // SSND (8 + pcm.len())
    body.extend_from_slice(b"SSND");
    body.extend_from_slice(&((8 + pcm.len()) as u32).to_be_bytes());
    body.extend_from_slice(&0u32.to_be_bytes()); // offset
    body.extend_from_slice(&0u32.to_be_bytes()); // blockSize
    body.extend_from_slice(&pcm);
    if let Some((start, end_exclusive)) = inst_loop {
        // MARK chunk with 2 markers (id 1 = start, id 2 = end)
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
        // INST chunk (20 bytes)
        let mut inst = [0u8; 20];
        inst[8..10].copy_from_slice(&1u16.to_be_bytes()); // forward sustain loop
        inst[10..12].copy_from_slice(&1u16.to_be_bytes()); // begin marker 1
        inst[12..14].copy_from_slice(&2u16.to_be_bytes()); // end marker 2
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
fn unused_stored_loop_is_reported_once_per_stereo_input() {
    let dir = temp_dir("unused-loop");
    let wav = dir.join("first.wav");
    let aiff = dir.join("second.aiff");
    fs::write(&wav, make_wav(2, 48000, 112, Some((0, 55)))).unwrap();
    fs::write(&aiff, make_aiff(2, 44100, 112, Some((0, 56)))).unwrap();

    let result = run_in(&dir, &["encode", "--out-dir", "out", "first.wav", "second.aiff"]);
    let log = String::from_utf8_lossy(&result.stderr);
    assert!(result.status.success(), "{log}");
    for name in ["first.wav", "second.aiff"] {
        let prefix = format!("vagconv: note: {name} has a stored loop");
        let notes = log.lines().filter(|line| line.starts_with(&prefix) && line.contains("not used; pass --file-loop"));
        assert_eq!(notes.count(), 1, "{log}");
    }
    assert_eq!(log.matches("vagconv: note:").count(), 2, "{log}");
    let _ = fs::remove_dir_all(&dir);
}

#[test]
fn batch_encode_and_decode_match_single_file_bytes_across_formats() {
    let dir = temp_dir("parity");
    let src = dir.join("in");
    fs::create_dir_all(&src).unwrap();

    let mw = src.join("mono_w.wav");
    let sw = src.join("stereo_w.wav");
    let ma = src.join("mono_a.aiff");
    let sa = src.join("stereo_a.aiff");
    fs::write(&mw, make_wav(1, 44100, 84, Some((28, 83)))).unwrap();
    fs::write(&sw, make_wav(2, 48000, 112, Some((0, 55)))).unwrap();
    fs::write(&ma, make_aiff(1, 22050, 84, Some((28, 84)))).unwrap();
    fs::write(&sa, make_aiff(2, 44100, 112, Some((0, 56)))).unwrap();

    // Test plain encode, --whole-loop, --file-loop, and --loop + --rate against single-file encode.
    for (tag, extra) in [
        ("plain", &[][..]),
        ("whole", &["--whole-loop"][..]),
        ("file", &["--file-loop"][..]),
        ("range-rate", &["--loop", "0:28", "--rate", "22050"][..]),
    ] {
        let single_dir = dir.join(format!("single_{tag}"));
        let batch_dir = dir.join(format!("batch_{tag}"));
        fs::create_dir_all(&single_dir).unwrap();

        let mut args = vec!["encode", "--out-dir", batch_dir.to_str().unwrap()];
        args.extend_from_slice(extra);
        args.extend_from_slice(&[mw.to_str().unwrap(), sw.to_str().unwrap(), ma.to_str().unwrap(), sa.to_str().unwrap()]);
        let out = run(&args);
        let stderr = String::from_utf8_lossy(&out.stderr);
        assert_eq!(out.status.code(), Some(0), "{tag}: {stderr}");
        assert!(stderr.contains("4 written, 0 skipped, 0 failed"), "{tag}: {stderr}");

        for (input, stem, stereo) in [
            (&mw, "mono_w", false),
            (&sw, "stereo_w", true),
            (&ma, "mono_a", false),
            (&sa, "stereo_a", true),
        ] {
            let ref_out = single_dir.join(format!("{stem}.vag"));
            let mut sargs = vec!["encode", input.to_str().unwrap(), ref_out.to_str().unwrap()];
            sargs.extend_from_slice(extra);
            let s = run(&sargs);
            assert_eq!(s.status.code(), Some(0), "single {tag} {stem}: {}", String::from_utf8_lossy(&s.stderr));
            if stereo {
                for ch in ["L", "R"] {
                    let name = format!("{stem}_{ch}.vag");
                    assert_eq!(
                        fs::read(batch_dir.join(&name)).unwrap(),
                        fs::read(single_dir.join(&name)).unwrap(),
                        "{tag} {name}"
                    );
                }
            } else {
                let name = format!("{stem}.vag");
                assert_eq!(
                    fs::read(batch_dir.join(&name)).unwrap(),
                    fs::read(single_dir.join(&name)).unwrap(),
                    "{tag} {name}"
                );
            }
        }
    }

    // Batch decode of the encoded VAGs must match single-file decode byte-for-byte.
    let vags = dir.join("batch_plain");
    let dec_single = dir.join("dec_single");
    let dec_batch = dir.join("dec_batch");
    fs::create_dir_all(&dec_single).unwrap();
    let v1 = vags.join("mono_w.vag");
    let v2 = vags.join("stereo_w_L.vag");
    let v3 = vags.join("mono_a.vag");
    let out = run(&[
        "decode",
        "--out-dir",
        dec_batch.to_str().unwrap(),
        v1.to_str().unwrap(),
        v2.to_str().unwrap(),
        v3.to_str().unwrap(),
    ]);
    let stderr = String::from_utf8_lossy(&out.stderr);
    assert_eq!(out.status.code(), Some(0), "decode batch: {stderr}");
    assert!(stderr.contains("3 written, 0 skipped, 0 failed"), "{stderr}");
    for (v, stem) in [(&v1, "mono_w"), (&v2, "stereo_w_L"), (&v3, "mono_a")] {
        let single_wav = dec_single.join(format!("{stem}.wav"));
        let s = run(&["decode", v.to_str().unwrap(), single_wav.to_str().unwrap()]);
        assert_eq!(s.status.code(), Some(0));
        assert_eq!(
            fs::read(dec_batch.join(format!("{stem}.wav"))).unwrap(),
            fs::read(&single_wav).unwrap(),
            "decode {stem}"
        );
    }

    let _ = fs::remove_dir_all(&dir);
}

#[test]
fn collisions_and_option_errors_refuse_before_creating_out_dir() {
    let dir = temp_dir("refusals");
    let d1 = dir.join("d1");
    let d2 = dir.join("d2");
    fs::create_dir_all(&d1).unwrap();
    fs::create_dir_all(&d2).unwrap();

    let a1 = d1.join("bgm.wav");
    let a2 = d2.join("bgm.wav");
    let a_aiff = d1.join("bgm.aiff");
    let stereo_s = d1.join("hit.wav");
    let mono_sl = d1.join("hit_L.wav");
    fs::write(&a1, make_wav(1, 44100, 56, None)).unwrap();
    fs::write(&a2, make_wav(1, 44100, 56, None)).unwrap();
    fs::write(&a_aiff, make_aiff(1, 44100, 56, None)).unwrap();
    fs::write(&stereo_s, make_wav(2, 44100, 56, None)).unwrap();
    fs::write(&mono_sl, make_wav(1, 44100, 56, None)).unwrap();

    // 1. Same stem from different directories -> refused, DIR not created.
    let out1 = dir.join("out_dup_dir");
    let r = run(&["encode", "--out-dir", out1.to_str().unwrap(), a1.to_str().unwrap(), a2.to_str().unwrap()]);
    let err = String::from_utf8_lossy(&r.stderr);
    assert!(r.status.code() == Some(1) && err.contains("collision") && err.contains("bgm.vag"), "{err}");
    assert!(!out1.exists(), "out_dir must not be created on collision");

    // 2. Same stem across WAV and AIFF -> refused, DIR not created.
    let out2 = dir.join("out_dup_ext");
    let r = run(&["encode", "--out-dir", out2.to_str().unwrap(), a1.to_str().unwrap(), a_aiff.to_str().unwrap()]);
    let err = String::from_utf8_lossy(&r.stderr);
    assert!(r.status.code() == Some(1) && err.contains("collision") && err.contains("bgm.vag"), "{err}");
    assert!(!out2.exists(), "out_dir must not be created on ext collision");

    // 3. Stereo hit.wav (hit_L.vag, hit_R.vag) vs mono hit_L.wav (hit_L.vag) -> refused, DIR not created.
    let out3 = dir.join("out_stereo_mono");
    let r = run(&["encode", "--out-dir", out3.to_str().unwrap(), stereo_s.to_str().unwrap(), mono_sl.to_str().unwrap()]);
    let err = String::from_utf8_lossy(&r.stderr);
    assert!(r.status.code() == Some(1) && err.contains("collision") && err.contains("hit_L.vag"), "{err}");
    assert!(!out3.exists(), "out_dir must not be created on stereo/mono collision");

    // 4. --name refused with --out-dir, DIR not created.
    let out4 = dir.join("out_name");
    let r = run(&["encode", "--out-dir", out4.to_str().unwrap(), "--name", "x", a1.to_str().unwrap()]);
    let err = String::from_utf8_lossy(&r.stderr);
    assert!(r.status.code() == Some(1) && err.contains("--name cannot be used with --out-dir"), "{err}");
    assert!(!out4.exists());

    // 5. --force and --skip-existing together refused, DIR not created.
    let out5 = dir.join("out_both");
    let r = run(&["encode", "--out-dir", out5.to_str().unwrap(), "--force", "--skip-existing", a1.to_str().unwrap()]);
    let err = String::from_utf8_lossy(&r.stderr);
    assert!(r.status.code() == Some(1) && err.contains("cannot be combined"), "{err}");
    assert!(!out5.exists());

    // 6. --force or --skip-existing without --out-dir refused.
    let single = dir.join("single.vag");
    for flag in ["--force", "--skip-existing"] {
        let r = run(&["encode", flag, a1.to_str().unwrap(), single.to_str().unwrap()]);
        let err = String::from_utf8_lossy(&r.stderr);
        assert!(r.status.code() == Some(1) && err.contains("only valid with --out-dir"), "{flag}: {err}");
        assert!(!single.exists());
    }

    // 7. --out-dir with 0 inputs refused, DIR not created.
    let out7 = dir.join("out_empty");
    let r = run(&["encode", "--out-dir", out7.to_str().unwrap()]);
    let err = String::from_utf8_lossy(&r.stderr);
    assert!(r.status.code() == Some(1) && err.contains("at least one input"), "{err}");
    assert!(!out7.exists());

    // 8. decode --out-dir duplicate stem collision refused, DIR not created.
    let v1 = d1.join("tone.vag");
    let v2 = d2.join("tone.vag");
    fs::write(&v1, b"x").unwrap();
    fs::write(&v2, b"y").unwrap();
    let out8 = dir.join("out_dec_dup");
    let r = run(&["decode", "--out-dir", out8.to_str().unwrap(), v1.to_str().unwrap(), v2.to_str().unwrap()]);
    let err = String::from_utf8_lossy(&r.stderr);
    assert!(r.status.code() == Some(1) && err.contains("collision") && err.contains("tone.wav"), "{err}");
    assert!(!out8.exists());

    let _ = fs::remove_dir_all(&dir);
}

#[test]
fn existing_files_without_flag_refuse_whole_batch_listing_first_ten_and_rest() {
    let dir = temp_dir("existing-refuse");
    let src = dir.join("in");
    let out_dir = dir.join("out");
    fs::create_dir_all(&src).unwrap();
    fs::create_dir_all(&out_dir).unwrap();

    // Create 13 inputs; 12 already exist in out_dir, 1 (s13) is brand new.
    let mut inputs = Vec::new();
    for i in 1..=13 {
        let name = format!("s{i:02}.wav");
        let p = src.join(&name);
        fs::write(&p, make_wav(1, 44100, 56, None)).unwrap();
        inputs.push(p);
        if i <= 12 {
            fs::write(out_dir.join(format!("s{i:02}.vag")), b"OLD").unwrap();
        }
    }

    let mut args = vec!["encode".to_string(), "--out-dir".into(), out_dir.to_str().unwrap().into()];
    args.extend(inputs.iter().map(|p| p.to_str().unwrap().to_string()));
    let arg_refs: Vec<&str> = args.iter().map(String::as_str).collect();
    let r = run(&arg_refs);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    // First 10 named, remaining 2 counted ("and 2 more").
    for i in 1..=10 {
        assert!(stderr.contains(&format!("s{i:02}.vag")), "missing s{i:02}.vag in:\n{stderr}");
    }
    assert!(stderr.contains("2 more"), "missing remainder count in:\n{stderr}");
    assert!(!stderr.contains("s11.vag"), "should only list first 10:\n{stderr}");
    // Nothing written, nothing overwritten!
    assert!(!out_dir.join("s13.vag").exists(), "new file must not be written when batch is refused");
    for i in 1..=12 {
        assert_eq!(fs::read(out_dir.join(format!("s{i:02}.vag"))).unwrap(), b"OLD");
    }

    // Same check when out_dir is reached via a missing/.. path (must NOT create dir if refused upfront,
    // or if created after, must still refuse before writing anything).
    let sneak = out_dir.join("new_sub").join("..");
    let mut args2 = vec!["encode".to_string(), "--out-dir".into(), sneak.to_str().unwrap().into()];
    args2.push(inputs[0].to_str().unwrap().to_string());
    args2.push(inputs[12].to_str().unwrap().to_string());
    let arg_refs2: Vec<&str> = args2.iter().map(String::as_str).collect();
    let r2 = run(&arg_refs2);
    assert_eq!(r2.status.code(), Some(1), "{}", String::from_utf8_lossy(&r2.stderr));
    assert!(!out_dir.join("s13.vag").exists());
    assert_eq!(fs::read(out_dir.join("s01.vag")).unwrap(), b"OLD");

    let _ = fs::remove_dir_all(&dir);
}

#[test]
fn skip_existing_and_force_handle_mono_and_half_stereo_pairs() {
    let dir = temp_dir("skip-force");
    let src = dir.join("in");
    let out_dir = dir.join("out");
    fs::create_dir_all(&src).unwrap();
    fs::create_dir_all(&out_dir).unwrap();

    let m_old = src.join("m_old.wav");
    let m_new = src.join("m_new.wav");
    let s_both = src.join("s_both.wav");
    let s_half = src.join("s_half.wav");
    fs::write(&m_old, make_wav(1, 44100, 56, None)).unwrap();
    fs::write(&m_new, make_wav(1, 44100, 56, None)).unwrap();
    fs::write(&s_both, make_wav(2, 44100, 56, None)).unwrap();
    fs::write(&s_half, make_wav(2, 44100, 56, None)).unwrap();

    fs::write(out_dir.join("m_old.vag"), b"KEEP-MONO").unwrap();
    fs::write(out_dir.join("s_both_L.vag"), b"KEEP-L").unwrap();
    fs::write(out_dir.join("s_both_R.vag"), b"KEEP-R").unwrap();
    // Only _L exists for s_half!
    fs::write(out_dir.join("s_half_L.vag"), b"HALF-L").unwrap();

    // --skip-existing: m_old and s_both skipped, m_new written, s_half fails by name!
    let r = run(&[
        "encode",
        "--out-dir",
        out_dir.to_str().unwrap(),
        "--skip-existing",
        m_old.to_str().unwrap(),
        m_new.to_str().unwrap(),
        s_both.to_str().unwrap(),
        s_half.to_str().unwrap(),
    ]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("s_half"), "half stereo must be named:\n{stderr}");
    assert!(stderr.contains("1 written, 2 skipped, 1 failed"), "{stderr}");
    assert_eq!(fs::read(out_dir.join("m_old.vag")).unwrap(), b"KEEP-MONO");
    assert_eq!(fs::read(out_dir.join("s_both_L.vag")).unwrap(), b"KEEP-L");
    assert_eq!(fs::read(out_dir.join("s_both_R.vag")).unwrap(), b"KEEP-R");
    assert_eq!(fs::read(out_dir.join("s_half_L.vag")).unwrap(), b"HALF-L");
    assert!(!out_dir.join("s_half_R.vag").exists(), "missing half must not be written");
    assert!(out_dir.join("m_new.vag").is_file());

    // --force replaces all four cleanly, leaving hard link to old m_old intact.
    let hard = dir.join("old_hardlink.vag");
    fs::hard_link(out_dir.join("m_old.vag"), &hard).unwrap();
    let r = run(&[
        "encode",
        "--out-dir",
        out_dir.to_str().unwrap(),
        "--force",
        m_old.to_str().unwrap(),
        m_new.to_str().unwrap(),
        s_both.to_str().unwrap(),
        s_half.to_str().unwrap(),
    ]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(0), "{stderr}");
    assert!(stderr.contains("4 written, 0 skipped, 0 failed"), "{stderr}");
    assert_eq!(fs::read(&hard).unwrap(), b"KEEP-MONO");
    assert!(fs::read(out_dir.join("m_old.vag")).unwrap().starts_with(b"VAGp"));
    assert!(fs::read(out_dir.join("s_half_R.vag")).unwrap().starts_with(b"VAGp"));

    let _ = fs::remove_dir_all(&dir);
}

#[test]
fn bad_file_among_many_continues_and_sets_exit_status() {
    let dir = temp_dir("partial");
    let src = dir.join("in");
    fs::create_dir_all(&src).unwrap();

    let good1 = src.join("good1.wav");
    let good2 = src.join("good2.aiff");
    let corrupt = src.join("corrupt.wav");
    let missing = src.join("missing.wav");
    fs::write(&good1, make_wav(1, 44100, 56, None)).unwrap();
    fs::write(&good2, make_aiff(1, 44100, 56, None)).unwrap();
    fs::write(&corrupt, b"not a wav file").unwrap();

    // Format error only -> exit 4, both good files written, corrupt named.
    let out_fmt = dir.join("out_fmt");
    let r = run(&[
        "encode",
        "--out-dir",
        out_fmt.to_str().unwrap(),
        good1.to_str().unwrap(),
        corrupt.to_str().unwrap(),
        good2.to_str().unwrap(),
    ]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(4), "{stderr}");
    assert!(stderr.contains("corrupt.wav"), "{stderr}");
    assert!(stderr.contains("2 written, 0 skipped, 1 failed"), "{stderr}");
    assert!(out_fmt.join("good1.vag").is_file());
    assert!(out_fmt.join("good2.vag").is_file());
    assert!(!out_fmt.join("corrupt.vag").exists());

    // Unreadable/missing input alongside good files -> exit 1, good files still written!
    let out_io = dir.join("out_io");
    let r = run(&[
        "encode",
        "--out-dir",
        out_io.to_str().unwrap(),
        missing.to_str().unwrap(),
        good1.to_str().unwrap(),
    ]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("missing.wav"), "{stderr}");
    assert!(stderr.contains("1 written, 0 skipped, 1 failed"), "{stderr}");
    assert!(out_io.join("good1.vag").is_file());

    // Output is a hard link to one of the batch inputs -> refused, input untouched!
    let out_link = dir.join("out_link");
    fs::create_dir_all(&out_link).unwrap();
    fs::hard_link(&good1, out_link.join("good2.vag")).unwrap();
    let orig = fs::read(&good1).unwrap();
    let r = run(&[
        "encode",
        "--out-dir",
        out_link.to_str().unwrap(),
        "--force",
        good1.to_str().unwrap(),
        good2.to_str().unwrap(),
    ]);
    assert_eq!(r.status.code(), Some(1), "{}", String::from_utf8_lossy(&r.stderr));
    assert_eq!(fs::read(&good1).unwrap(), orig);

    let _ = fs::remove_dir_all(&dir);
}

#[cfg(windows)]
#[test]
fn windows_expands_wildcards_sorted_and_refuses_unmatched_pattern() {
    let dir = temp_dir("win-glob");
    let src = dir.join("in");
    fs::create_dir_all(&src).unwrap();
    fs::write(src.join("b.wav"), make_wav(1, 44100, 56, None)).unwrap();
    fs::write(src.join("a.wav"), make_wav(1, 44100, 56, None)).unwrap();
    fs::write(src.join("c1.wav"), make_wav(1, 44100, 56, None)).unwrap();
    fs::write(src.join("note.txt"), b"ignore").unwrap();

    // Unmatched pattern refused with its text, DIR not created.
    let out_none = dir.join("out_none");
    let r = run_in(&dir, &["encode", "--out-dir", "out_none", "in\\*.aiff"]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("*.aiff"), "{stderr}");
    assert!(!out_none.exists());

    // * expands sorted: a.wav, b.wav, c1.wav (ignores note.txt).
    let out_star = dir.join("out_star");
    let r = run_in(&dir, &["encode", "--out-dir", "out_star", "in\\*.wav"]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(0), "{stderr}");
    assert!(stderr.contains("3 written, 0 skipped, 0 failed"), "{stderr}");
    let pos_a = stderr.find("a.vag").unwrap();
    let pos_b = stderr.find("b.vag").unwrap();
    let pos_c = stderr.find("c1.vag").unwrap();
    assert!(pos_a < pos_b && pos_b < pos_c, "must be sorted:\n{stderr}");
    assert!(out_star.join("a.vag").is_file() && out_star.join("b.vag").is_file() && out_star.join("c1.vag").is_file());

    // ? matches single character (c?.wav -> only c1.wav).
    let out_q = dir.join("out_q");
    let r = run_in(&dir, &["encode", "--out-dir", "out_q", "in\\c?.wav"]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(0), "{stderr}");
    assert!(stderr.contains("1 written, 0 skipped, 0 failed"), "{stderr}");
    assert!(out_q.join("c1.vag").is_file() && !out_q.join("a.vag").exists());

    let _ = fs::remove_dir_all(&dir);
}

#[cfg(unix)]
#[test]
fn unix_keeps_star_as_literal_filename() {
    let dir = temp_dir("unix-star");
    let src = dir.join("in");
    let out_dir = dir.join("out");
    fs::create_dir_all(&src).unwrap();
    let literal = src.join("a*b.wav");
    fs::write(&literal, make_wav(1, 44100, 56, None)).unwrap();

    let r = run_in(&dir, &["encode", "--out-dir", "out", "in/a*b.wav"]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(0), "{stderr}");
    assert!(stderr.contains("1 written, 0 skipped, 0 failed"), "{stderr}");
    assert!(out_dir.join("a*b.vag").is_file());

    let _ = fs::remove_dir_all(&dir);
}

#[test]
fn decode_batch_handles_existing_skip_force_and_corrupt_input() {
    let dir = temp_dir("decode-batch");
    let src = dir.join("in");
    let vags = dir.join("vags");
    fs::create_dir_all(&src).unwrap();
    let w1 = src.join("one.wav");
    let w2 = src.join("two.wav");
    fs::write(&w1, make_wav(1, 44100, 56, None)).unwrap();
    fs::write(&w2, make_wav(1, 44100, 56, None)).unwrap();
    let r = run(&["encode", "--out-dir", vags.to_str().unwrap(), w1.to_str().unwrap(), w2.to_str().unwrap()]);
    assert_eq!(r.status.code(), Some(0));

    let v1 = vags.join("one.vag");
    let v2 = vags.join("two.vag");
    let bad = vags.join("bad.vag");
    fs::write(&bad, b"not a vag").unwrap();

    // Corrupt input among valid VAGs -> valid ones decoded, corrupt named, exit 4.
    let out_dir = dir.join("dec");
    let r = run(&["decode", "--out-dir", out_dir.to_str().unwrap(), v1.to_str().unwrap(), bad.to_str().unwrap(), v2.to_str().unwrap()]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(4), "{stderr}");
    assert!(stderr.contains("bad.vag"), "{stderr}");
    assert!(stderr.contains("2 written, 0 skipped, 1 failed"), "{stderr}");
    assert!(out_dir.join("one.wav").is_file() && out_dir.join("two.wav").is_file());

    // Without flag over existing decoded output -> whole batch refused.
    fs::write(out_dir.join("one.wav"), b"KEEP").unwrap();
    let r = run(&["decode", "--out-dir", out_dir.to_str().unwrap(), v1.to_str().unwrap(), v2.to_str().unwrap()]);
    assert_eq!(r.status.code(), Some(1));
    assert_eq!(fs::read(out_dir.join("one.wav")).unwrap(), b"KEEP");

    // --skip-existing keeps one.wav and skips both.
    let r = run(&["decode", "--out-dir", out_dir.to_str().unwrap(), "--skip-existing", v1.to_str().unwrap(), v2.to_str().unwrap()]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(0), "{stderr}");
    assert!(stderr.contains("0 written, 2 skipped, 0 failed"), "{stderr}");
    assert_eq!(fs::read(out_dir.join("one.wav")).unwrap(), b"KEEP");

    // --force replaces one.wav with valid WAV.
    let r = run(&["decode", "--out-dir", out_dir.to_str().unwrap(), "--force", v1.to_str().unwrap()]);
    assert_eq!(r.status.code(), Some(0));
    assert!(fs::read(out_dir.join("one.wav")).unwrap().starts_with(b"RIFF"));

    let _ = fs::remove_dir_all(&dir);
}

#[cfg(windows)]
#[test]
fn windows_case_only_collision_refuses_before_creating_out_dir() {
    let dir = temp_dir("win-case-collision");
    let d1 = dir.join("d1");
    let d2 = dir.join("d2");
    fs::create_dir_all(&d1).unwrap();
    fs::create_dir_all(&d2).unwrap();
    let f1 = d1.join("bgm.wav");
    let f2 = d2.join("BGM.wav");
    fs::write(&f1, make_wav(1, 44100, 56, None)).unwrap();
    fs::write(&f2, make_wav(1, 44100, 56, None)).unwrap();

    let out_dir = dir.join("out");
    let r = run(&["encode", "--out-dir", out_dir.to_str().unwrap(), f1.to_str().unwrap(), f2.to_str().unwrap()]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert!(r.status.code() == Some(1) && stderr.contains("collision"), "{stderr}");
    assert!(!out_dir.exists(), "out_dir must not be created on case-only Windows collision");

    let _ = fs::remove_dir_all(&dir);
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
    let st = Command::new("mkfifo").arg(path).status().expect("mkfifo failed to run");
    assert!(st.success(), "mkfifo failed for {}", path.display());
}

#[cfg(unix)]
#[test]
fn fifo_target_is_refused_without_hanging() {
    use std::os::unix::fs::FileTypeExt;
    let dir = temp_dir("fifo-target");
    let src = dir.join("in");
    let out_dir = dir.join("out");
    fs::create_dir_all(&src).unwrap();
    fs::create_dir_all(&out_dir).unwrap();

    let a = src.join("a.wav");
    let b = src.join("b.wav");
    fs::write(&a, make_wav(1, 44100, 56, None)).unwrap();
    fs::write(&b, make_wav(1, 44100, 56, None)).unwrap();

    // Case 1: a.vag regular, b.vag is a FIFO.
    let out_a = out_dir.join("a.vag");
    let out_b = out_dir.join("b.vag");
    fs::write(&out_a, b"OLD-A").unwrap();
    mkfifo(&out_b);

    let r = run_with_timeout(
        None,
        &[
            "encode",
            "--out-dir",
            out_dir.to_str().unwrap(),
            "--force",
            a.to_str().unwrap(),
            b.to_str().unwrap(),
        ],
        std::time::Duration::from_secs(5),
    );
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("not a regular file"), "{stderr}");
    assert_eq!(fs::read(&out_a).unwrap(), b"OLD-A");
    assert!(fs::symlink_metadata(&out_b).unwrap().file_type().is_fifo());

    // Case 2: a.vag regular, b.vag is a symlink to a FIFO.
    let real_fifo = dir.join("real.fifo");
    mkfifo(&real_fifo);
    fs::remove_file(&out_b).unwrap();
    std::os::unix::fs::symlink(&real_fifo, &out_b).unwrap();

    let r2 = run_with_timeout(
        None,
        &[
            "encode",
            "--out-dir",
            out_dir.to_str().unwrap(),
            "--force",
            a.to_str().unwrap(),
            b.to_str().unwrap(),
        ],
        std::time::Duration::from_secs(5),
    );
    let stderr2 = String::from_utf8_lossy(&r2.stderr);
    assert_eq!(r2.status.code(), Some(1), "{stderr2}");
    assert!(stderr2.contains("not a regular file"), "{stderr2}");
    assert_eq!(fs::read(&out_a).unwrap(), b"OLD-A");
    assert!(fs::symlink_metadata(&out_b).unwrap().file_type().is_symlink());

    let _ = fs::remove_dir_all(&dir);
}

#[test]
fn missing_input_with_existing_output_continues_and_keeps_corrupt_input_protected() {
    let dir = temp_dir("missing-existing");
    let src = dir.join("in");
    fs::create_dir_all(&src).unwrap();

    let missing = src.join("missing.wav");
    let good = src.join("good.wav");
    let fresh = src.join("fresh.wav");
    let corrupt = src.join("corrupt.wav");
    fs::write(&good, make_wav(1, 44100, 56, None)).unwrap();
    fs::write(&fresh, make_wav(1, 44100, 56, None)).unwrap();
    fs::write(&corrupt, b"not a valid wav").unwrap();

    // Encode --force with missing.wav and existing out/good.vag.
    let out_force = dir.join("out_force");
    fs::create_dir_all(&out_force).unwrap();
    fs::write(out_force.join("good.vag"), b"OLD-GOOD").unwrap();
    let r = run(&[
        "encode",
        "--out-dir",
        out_force.to_str().unwrap(),
        "--force",
        missing.to_str().unwrap(),
        good.to_str().unwrap(),
        fresh.to_str().unwrap(),
    ]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("missing.wav"), "{stderr}");
    assert!(stderr.contains("2 written, 0 skipped, 1 failed"), "{stderr}");
    assert!(out_force.join("fresh.vag").is_file(), "fresh.vag must be written:\n{stderr}");
    assert!(fs::read(out_force.join("good.vag")).unwrap().starts_with(b"VAGp"));

    // Encode --skip-existing with missing.wav and existing out/good.vag.
    let out_skip = dir.join("out_skip");
    fs::create_dir_all(&out_skip).unwrap();
    fs::write(out_skip.join("good.vag"), b"OLD-GOOD").unwrap();
    let r = run(&[
        "encode",
        "--out-dir",
        out_skip.to_str().unwrap(),
        "--skip-existing",
        missing.to_str().unwrap(),
        good.to_str().unwrap(),
        fresh.to_str().unwrap(),
    ]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("missing.wav"), "{stderr}");
    assert!(stderr.contains("1 written, 1 skipped, 1 failed"), "{stderr}");
    assert!(out_skip.join("fresh.vag").is_file(), "fresh.vag must be written:\n{stderr}");
    assert_eq!(fs::read(out_skip.join("good.vag")).unwrap(), b"OLD-GOOD");

    // Corrupt existing input stays protected against overwrite (encode).
    let out_prot = dir.join("out_prot");
    fs::create_dir_all(&out_prot).unwrap();
    fs::hard_link(&corrupt, out_prot.join("good.vag")).unwrap();
    let r = run(&[
        "encode",
        "--out-dir",
        out_prot.to_str().unwrap(),
        "--force",
        corrupt.to_str().unwrap(),
        good.to_str().unwrap(),
    ]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("is an input and the output"), "{stderr}");
    assert_eq!(fs::read(&corrupt).unwrap(), b"not a valid wav");

    // Decode --force and --skip-existing with missing.vag and existing out/good.wav.
    let vags = dir.join("vags");
    let r = run(&[
        "encode",
        "--out-dir",
        vags.to_str().unwrap(),
        good.to_str().unwrap(),
        fresh.to_str().unwrap(),
    ]);
    assert_eq!(r.status.code(), Some(0));
    let missing_v = vags.join("missing.vag");
    let good_v = vags.join("good.vag");
    let fresh_v = vags.join("fresh.vag");
    let corrupt_v = vags.join("corrupt.vag");
    fs::write(&corrupt_v, b"not a vag").unwrap();

    let dec_force = dir.join("dec_force");
    fs::create_dir_all(&dec_force).unwrap();
    fs::write(dec_force.join("good.wav"), b"OLD-WAV").unwrap();
    let r = run(&[
        "decode",
        "--out-dir",
        dec_force.to_str().unwrap(),
        "--force",
        missing_v.to_str().unwrap(),
        good_v.to_str().unwrap(),
        fresh_v.to_str().unwrap(),
    ]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("missing.vag"), "{stderr}");
    assert!(stderr.contains("2 written, 0 skipped, 1 failed"), "{stderr}");
    assert!(dec_force.join("fresh.wav").is_file(), "fresh.wav must be written:\n{stderr}");
    assert!(fs::read(dec_force.join("good.wav")).unwrap().starts_with(b"RIFF"));

    let dec_skip = dir.join("dec_skip");
    fs::create_dir_all(&dec_skip).unwrap();
    fs::write(dec_skip.join("good.wav"), b"OLD-WAV").unwrap();
    let r = run(&[
        "decode",
        "--out-dir",
        dec_skip.to_str().unwrap(),
        "--skip-existing",
        missing_v.to_str().unwrap(),
        good_v.to_str().unwrap(),
        fresh_v.to_str().unwrap(),
    ]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("missing.vag"), "{stderr}");
    assert!(stderr.contains("1 written, 1 skipped, 1 failed"), "{stderr}");
    assert!(dec_skip.join("fresh.wav").is_file(), "fresh.wav must be written:\n{stderr}");
    assert_eq!(fs::read(dec_skip.join("good.wav")).unwrap(), b"OLD-WAV");

    // Corrupt existing VAG input stays protected against overwrite (decode).
    let dec_prot = dir.join("dec_prot");
    fs::create_dir_all(&dec_prot).unwrap();
    fs::hard_link(&corrupt_v, dec_prot.join("good.wav")).unwrap();
    let r = run(&[
        "decode",
        "--out-dir",
        dec_prot.to_str().unwrap(),
        "--force",
        corrupt_v.to_str().unwrap(),
        good_v.to_str().unwrap(),
    ]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("is an input and the output"), "{stderr}");
    assert_eq!(fs::read(&corrupt_v).unwrap(), b"not a vag");

    // Symlinked input stays protected when a target hard-links its underlying file.
    #[cfg(unix)]
    {
        let real_in = src.join("real_target.wav");
        let link_in = src.join("link_in.wav");
        let orig_bytes = make_wav(1, 44100, 56, None);
        fs::write(&real_in, &orig_bytes).unwrap();
        std::os::unix::fs::symlink(&real_in, &link_in).unwrap();
        let out_sym = dir.join("out_sym");
        fs::create_dir_all(&out_sym).unwrap();
        fs::hard_link(&real_in, out_sym.join("good.vag")).unwrap();
        let r = run(&[
            "encode",
            "--out-dir",
            out_sym.to_str().unwrap(),
            "--force",
            link_in.to_str().unwrap(),
            good.to_str().unwrap(),
        ]);
        let stderr = String::from_utf8_lossy(&r.stderr);
        assert_eq!(r.status.code(), Some(1), "{stderr}");
        assert!(stderr.contains("is an input and the output"), "{stderr}");
        assert_eq!(fs::read(&real_in).unwrap(), orig_bytes);
    }

    let _ = fs::remove_dir_all(&dir);
}

#[cfg(unix)]
#[test]
fn hardlinked_outputs_behind_mkdir_dotdot_are_refused() {
    let dir = temp_dir("mkdir-collision");
    let src = dir.join("in");
    let out_dir = dir.join("out");
    fs::create_dir_all(&src).unwrap();
    fs::create_dir_all(&out_dir).unwrap();

    let a = src.join("a.wav");
    let b = src.join("b.wav");
    fs::write(&a, make_wav(1, 44100, 56, None)).unwrap();
    fs::write(&b, make_wav(1, 44100, 56, None)).unwrap();

    let out_a = out_dir.join("a.vag");
    let out_b = out_dir.join("b.vag");
    fs::write(&out_a, b"OLD-LINKED").unwrap();
    fs::hard_link(&out_a, &out_b).unwrap();

    // out/new does not exist yet: out/new/.. hides the existing hardlinked targets until mkdir.
    let sneak = out_dir.join("new").join("..");
    let r = run(&[
        "encode",
        "--out-dir",
        sneak.to_str().unwrap(),
        "--force",
        a.to_str().unwrap(),
        b.to_str().unwrap(),
    ]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("collision"), "{stderr}");
    assert_eq!(fs::read(&out_a).unwrap(), b"OLD-LINKED");
    assert_eq!(fs::read(&out_b).unwrap(), b"OLD-LINKED");

    let _ = fs::remove_dir_all(&dir);
}

#[cfg(unix)]
#[test]
fn input_alias_revealed_after_mkdir_dotdot_is_refused() {
    let dir = temp_dir("mkdir-input-alias");
    let good_dir = dir.join("good");
    let out_dir = dir.join("out");
    fs::create_dir_all(&good_dir).unwrap();
    fs::create_dir_all(&out_dir).unwrap();

    let a_wav = good_dir.join("a.wav");
    fs::write(&a_wav, make_wav(1, 44100, 56, None)).unwrap();

    let out_a = out_dir.join("a.vag");
    fs::write(&out_a, b"ORIG-BYTES").unwrap();

    // out/new does not exist yet; out/new/../a.vag resolves to out/a.vag only after mkdir.
    let sneak_dir = out_dir.join("new").join("..");
    let alias_in = sneak_dir.join("a.vag");
    let r = run(&[
        "encode",
        "--out-dir",
        sneak_dir.to_str().unwrap(),
        "--force",
        a_wav.to_str().unwrap(),
        alias_in.to_str().unwrap(),
    ]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("is an input and the output"), "{stderr}");
    assert_eq!(fs::read(&out_a).unwrap(), b"ORIG-BYTES");

    let _ = fs::remove_dir_all(&dir);
}

#[test]
fn double_dash_stops_help_and_version_scanning() {
    let dir = temp_dir("double-dash");
    let src = dir.join("src");
    let out_enc = dir.join("out_enc");
    let vags = dir.join("vags");
    let out_dec = dir.join("out_dec");
    fs::create_dir_all(&src).unwrap();
    fs::create_dir_all(&vags).unwrap();

    fs::write(src.join("--help"), make_wav(1, 44100, 56, None)).unwrap();
    fs::write(src.join("--version"), make_wav(1, 44100, 56, None)).unwrap();

    // Encode files literally named --help and --version after --.
    let r = run_in(
        &src,
        &[
            "encode",
            "--out-dir",
            out_enc.to_str().unwrap(),
            "--",
            "--help",
            "--version",
        ],
    );
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(0), "{stderr}");
    assert!(stderr.contains("2 written, 0 skipped, 0 failed"), "{stderr}");
    assert!(fs::read(out_enc.join("--help.vag")).unwrap().starts_with(b"VAGp"));
    assert!(fs::read(out_enc.join("--version.vag")).unwrap().starts_with(b"VAGp"));

    // Decode VAG files literally named --help and --version after --.
    fs::copy(out_enc.join("--help.vag"), vags.join("--help")).unwrap();
    fs::copy(out_enc.join("--version.vag"), vags.join("--version")).unwrap();
    let r = run_in(
        &vags,
        &[
            "decode",
            "--out-dir",
            out_dec.to_str().unwrap(),
            "--",
            "--help",
            "--version",
        ],
    );
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(0), "{stderr}");
    assert!(stderr.contains("2 written, 0 skipped, 0 failed"), "{stderr}");
    assert!(fs::read(out_dec.join("--help.wav")).unwrap().starts_with(b"RIFF"));
    assert!(fs::read(out_dec.join("--version.wav")).unwrap().starts_with(b"RIFF"));

    // --help and --version before -- still print help/version without creating out_dir.
    let unused_out = dir.join("unused_out");
    let r_help = run(&["encode", "--out-dir", unused_out.to_str().unwrap(), "--help"]);
    assert_eq!(r_help.status.code(), Some(0));
    assert!(String::from_utf8_lossy(&r_help.stdout).contains("usage:"));
    assert!(!unused_out.exists());

    let r_ver = run(&["decode", "--version"]);
    assert_eq!(r_ver.status.code(), Some(0));
    assert!(String::from_utf8_lossy(&r_ver.stdout).contains("vagconv: version"));

    let _ = fs::remove_dir_all(&dir);
}

#[test]
fn non_regular_inputs_are_refused_before_reading_and_others_continue() {
    let dir = temp_dir("non-regular-input");
    let src = dir.join("in");
    let subdir = src.join("subdir");
    fs::create_dir_all(&subdir).unwrap();

    let good_wav = src.join("good.wav");
    fs::write(&good_wav, make_wav(1, 44100, 56, None)).unwrap();

    // Directory passed directly alongside good.wav in encode.
    let out_enc = dir.join("out_enc");
    let r = run(&[
        "encode",
        "--out-dir",
        out_enc.to_str().unwrap(),
        subdir.to_str().unwrap(),
        good_wav.to_str().unwrap(),
    ]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("subdir") && stderr.contains("not a regular file"), "{stderr}");
    assert!(stderr.contains("1 written, 0 skipped, 1 failed"), "{stderr}");
    assert!(out_enc.join("good.vag").is_file());

    // Directory passed directly alongside good.vag in decode.
    let good_vag = out_enc.join("good.vag");
    let out_dec = dir.join("out_dec");
    let r = run(&[
        "decode",
        "--out-dir",
        out_dec.to_str().unwrap(),
        subdir.to_str().unwrap(),
        good_vag.to_str().unwrap(),
    ]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("subdir") && stderr.contains("not a regular file"), "{stderr}");
    assert!(stderr.contains("1 written, 0 skipped, 1 failed"), "{stderr}");
    assert!(out_dec.join("good.wav").is_file());

    // FIFO passed as input (Unix): must be refused without hanging, others continue.
    #[cfg(unix)]
    {
        let fifo_wav = src.join("pipe.wav");
        mkfifo(&fifo_wav);
        let out_fifo_enc = dir.join("out_fifo_enc");
        let r = run_with_timeout(
            None,
            &[
                "encode",
                "--out-dir",
                out_fifo_enc.to_str().unwrap(),
                fifo_wav.to_str().unwrap(),
                good_wav.to_str().unwrap(),
            ],
            std::time::Duration::from_secs(5),
        );
        let stderr = String::from_utf8_lossy(&r.stderr);
        assert_eq!(r.status.code(), Some(1), "{stderr}");
        assert!(stderr.contains("pipe.wav") && stderr.contains("not a regular file"), "{stderr}");
        assert!(stderr.contains("1 written, 0 skipped, 1 failed"), "{stderr}");
        assert!(out_fifo_enc.join("good.vag").is_file());

        let fifo_vag = src.join("pipe.vag");
        mkfifo(&fifo_vag);
        let out_fifo_dec = dir.join("out_fifo_dec");
        let r = run_with_timeout(
            None,
            &[
                "decode",
                "--out-dir",
                out_fifo_dec.to_str().unwrap(),
                fifo_vag.to_str().unwrap(),
                good_vag.to_str().unwrap(),
            ],
            std::time::Duration::from_secs(5),
        );
        let stderr = String::from_utf8_lossy(&r.stderr);
        assert_eq!(r.status.code(), Some(1), "{stderr}");
        assert!(stderr.contains("pipe.vag") && stderr.contains("not a regular file"), "{stderr}");
        assert!(stderr.contains("1 written, 0 skipped, 1 failed"), "{stderr}");
        assert!(out_fifo_dec.join("good.wav").is_file());
    }

    let _ = fs::remove_dir_all(&dir);
}

#[test]
fn duplicate_input_reports_input_given_twice() {
    let dir = temp_dir("dup-input");
    let src = dir.join("in");
    fs::create_dir_all(&src).unwrap();
    let a = src.join("a.wav");
    fs::write(&a, make_wav(1, 44100, 56, None)).unwrap();

    // Same spelling twice (encode).
    let out1 = dir.join("out1");
    let r = run_in(&src, &["encode", "--out-dir", out1.to_str().unwrap(), "a.wav", "a.wav"]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("input given twice"), "{stderr}");
    assert!(!stderr.contains("collision"), "{stderr}");
    assert!(!out1.exists());

    // Different spelling of the same file (a.wav and ./a.wav).
    let out2 = dir.join("out2");
    let r = run_in(&src, &["encode", "--out-dir", out2.to_str().unwrap(), "a.wav", "./a.wav"]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("input given twice"), "{stderr}");
    assert!(!out2.exists());

    // Same input twice in decode.
    let vags = dir.join("vags");
    let r = run(&["encode", "--out-dir", vags.to_str().unwrap(), a.to_str().unwrap()]);
    assert_eq!(r.status.code(), Some(0));
    let out3 = dir.join("out3");
    let r = run_in(&vags, &["decode", "--out-dir", out3.to_str().unwrap(), "a.vag", "a.vag"]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("input given twice"), "{stderr}");
    assert!(!out3.exists());

    // Explicit name overlapping with wildcard on Windows.
    #[cfg(windows)]
    {
        let out4 = dir.join("out4");
        let r = run_in(&dir, &["encode", "--out-dir", out4.to_str().unwrap(), "in\\a.wav", "in\\*.wav"]);
        let stderr = String::from_utf8_lossy(&r.stderr);
        assert_eq!(r.status.code(), Some(1), "{stderr}");
        assert!(stderr.contains("input given twice"), "{stderr}");
        assert!(!out4.exists());
    }

    let _ = fs::remove_dir_all(&dir);
}

#[cfg(windows)]
#[test]
fn windows_glob_skips_directories_while_direct_directory_fails() {
    let dir = temp_dir("win-glob-dirs");
    let src = dir.join("in");
    fs::create_dir_all(src.join("sub")).unwrap();
    fs::create_dir_all(src.join("dir.wav")).unwrap();
    fs::write(src.join("a.wav"), make_wav(1, 44100, 56, None)).unwrap();

    // * skips both sub/ and dir.wav/, converting only a.wav.
    let out1 = dir.join("out1");
    let r = run_in(&dir, &["encode", "--out-dir", "out1", "in\\*"]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(0), "{stderr}");
    assert!(stderr.contains("1 written, 0 skipped, 0 failed"), "{stderr}");
    assert!(out1.join("a.vag").is_file());

    // *.wav skips dir.wav/.
    let out2 = dir.join("out2");
    let r = run_in(&dir, &["encode", "--out-dir", "out2", "in\\*.wav"]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(0), "{stderr}");
    assert!(stderr.contains("1 written, 0 skipped, 0 failed"), "{stderr}");
    assert!(out2.join("a.vag").is_file());

    // Pattern matching only directories fails with no match, DIR not created.
    let out3 = dir.join("out3");
    let r = run_in(&dir, &["encode", "--out-dir", "out3", "in\\sub*"]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("no files matched pattern"), "{stderr}");
    assert!(!out3.exists());

    // Direct directory name still fails by name.
    let out4 = dir.join("out4");
    let r = run_in(&dir, &["encode", "--out-dir", "out4", "in\\sub"]);
    let stderr = String::from_utf8_lossy(&r.stderr);
    assert_eq!(r.status.code(), Some(1), "{stderr}");
    assert!(stderr.contains("sub") && stderr.contains("not a regular file"), "{stderr}");
    assert!(!out4.exists());

    let _ = fs::remove_dir_all(&dir);
}
