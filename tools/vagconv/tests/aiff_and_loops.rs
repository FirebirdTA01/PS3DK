//! Hand-crafted tests for AIFF / AIFF-C input, WAV `smpl` and AIFF `INST`/`MARK`
//! stored loops, `--file-loop`, `--whole-loop`, and `vagconv info` on WAV/AIFF.
//!
//! All test files are assembled directly from raw bytes per the Apple AIFF 1.3 /
//! AIFF-C and RIFF WAVE / `smpl` specifications — never via `write_wav`.

use std::path::{Path, PathBuf};
use std::process::Command;
use vagconv::{
    encode_vag_channel, nearest_loop_ranges, parse_aiff, parse_sound, parse_wav, parse_wav_sound,
    vag_info, SoundFormat, StoredLoop, VagError,
};

fn vagconv_cmd() -> Command {
    let program: PathBuf = match std::env::var_os("PS3DK_TEST_PROGRAM_DIR").filter(|d| !d.is_empty()) {
        Some(dir) => std::env::current_dir().unwrap().join(dir).join(format!("vagconv{}", std::env::consts::EXE_SUFFIX)),
        None => env!("CARGO_BIN_EXE_vagconv").into(),
    };
    Command::new(program)
}

fn temp_dir(name: &str) -> PathBuf {
    let dir = std::env::temp_dir().join(format!("vagconv-aiff-{name}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    dir
}

fn run_in(dir: &Path, args: &[&str]) -> (i32, String, String) {
    let out = vagconv_cmd().current_dir(dir).args(args).output().expect("failed to run vagconv");
    (
        out.status.code().unwrap(),
        String::from_utf8_lossy(&out.stdout).into_owned(),
        String::from_utf8_lossy(&out.stderr).into_owned(),
    )
}

// ---- hand-crafted RIFF WAVE helpers ----------------------------------------

fn riff_chunk(id: &[u8; 4], body: &[u8]) -> Vec<u8> {
    let mut out = Vec::new();
    out.extend_from_slice(id);
    out.extend_from_slice(&(body.len() as u32).to_le_bytes());
    out.extend_from_slice(body);
    if body.len() % 2 == 1 {
        out.push(0);
    }
    out
}

fn wav_from_chunks(chunks: &[Vec<u8>]) -> Vec<u8> {
    let body_len: usize = chunks.iter().map(|c| c.len()).sum();
    let mut out = Vec::new();
    out.extend_from_slice(b"RIFF");
    out.extend_from_slice(&((4 + body_len) as u32).to_le_bytes());
    out.extend_from_slice(b"WAVE");
    for c in chunks {
        out.extend_from_slice(c);
    }
    out
}

fn wav_fmt_chunk(channels: u16, sample_rate: u32) -> Vec<u8> {
    let mut b = Vec::new();
    b.extend_from_slice(&1u16.to_le_bytes()); // PCM
    b.extend_from_slice(&channels.to_le_bytes());
    b.extend_from_slice(&sample_rate.to_le_bytes());
    b.extend_from_slice(&(sample_rate * u32::from(channels) * 2).to_le_bytes());
    b.extend_from_slice(&(channels * 2).to_le_bytes());
    b.extend_from_slice(&16u16.to_le_bytes());
    riff_chunk(b"fmt ", &b)
}

fn wav_data_chunk(samples: &[i16]) -> Vec<u8> {
    let mut b = Vec::with_capacity(samples.len() * 2);
    for &s in samples {
        b.extend_from_slice(&s.to_le_bytes());
    }
    riff_chunk(b"data", &b)
}

/// Build an `smpl` chunk with the given `(loop_type, start, end_inclusive, fraction, play_count)` entries.
fn wav_smpl_chunk(loops: &[(u32, u32, u32, u32, u32)]) -> Vec<u8> {
    let mut b = vec![0u8; 36];
    b[28..32].copy_from_slice(&(loops.len() as u32).to_le_bytes());
    for (idx, &(ltype, start, end_incl, frac, play_count)) in loops.iter().enumerate() {
        b.extend_from_slice(&(idx as u32).to_le_bytes()); // cue point id
        b.extend_from_slice(&ltype.to_le_bytes());
        b.extend_from_slice(&start.to_le_bytes());
        b.extend_from_slice(&end_incl.to_le_bytes());
        b.extend_from_slice(&frac.to_le_bytes());
        b.extend_from_slice(&play_count.to_le_bytes());
    }
    riff_chunk(b"smpl", &b)
}

// ---- hand-crafted AIFF / AIFF-C helpers ------------------------------------

/// Exact 80-bit IEEE 754 extended bytes for standard integer rates (verified by hand):
///   44100 = 0xAC44 = 0xAC44 * 2^0 -> exp = 16383 + 15 = 0x400E, mant = 0xAC44 << 48
///   48000 = 0xBB80 -> exp = 0x400E, mant = 0xBB80 << 48
///   22050 = 0x5622 = 0xAC44 >> 1 -> exp = 16383 + 14 = 0x400D, mant = 0xAC44 << 48
const RATE_44100_EXT: [u8; 10] = [0x40, 0x0E, 0xAC, 0x44, 0, 0, 0, 0, 0, 0];
const RATE_48000_EXT: [u8; 10] = [0x40, 0x0E, 0xBB, 0x80, 0, 0, 0, 0, 0, 0];
const RATE_22050_EXT: [u8; 10] = [0x40, 0x0D, 0xAC, 0x44, 0, 0, 0, 0, 0, 0];
/// 44100.5 = 0xAC44.8 -> exp = 0x400E, mant = 0xAC44_8000_0000_0000
const RATE_44100_HALF_EXT: [u8; 10] = [0x40, 0x0E, 0xAC, 0x44, 0x80, 0, 0, 0, 0, 0];
/// -44100 -> sign bit set: 0xC0, 0x0E, 0xAC, 0x44, ...
const RATE_NEG_44100_EXT: [u8; 10] = [0xC0, 0x0E, 0xAC, 0x44, 0, 0, 0, 0, 0, 0];
/// 0.0
const RATE_ZERO_EXT: [u8; 10] = [0; 10];
/// +Inf
const RATE_INF_EXT: [u8; 10] = [0x7F, 0xFF, 0x80, 0, 0, 0, 0, 0, 0, 0];
/// NaN
const RATE_NAN_EXT: [u8; 10] = [0x7F, 0xFF, 0xC0, 0, 0, 0, 0, 0, 0, 0];
/// 2^32 = 4294967296 (does not fit u32): exp = 16383 + 32 = 0x401F, mant = 0x8000...
const RATE_OVERFLOW_EXT: [u8; 10] = [0x40, 0x1F, 0x80, 0, 0, 0, 0, 0, 0, 0];

fn iff_chunk(id: &[u8; 4], body: &[u8]) -> Vec<u8> {
    let mut out = Vec::new();
    out.extend_from_slice(id);
    out.extend_from_slice(&(body.len() as u32).to_be_bytes());
    out.extend_from_slice(body);
    if body.len() % 2 == 1 {
        out.push(0);
    }
    out
}

fn form_from_chunks(form_type: &[u8; 4], chunks: &[Vec<u8>]) -> Vec<u8> {
    let body_len: usize = chunks.iter().map(|c| c.len()).sum();
    let mut out = Vec::new();
    out.extend_from_slice(b"FORM");
    out.extend_from_slice(&((4 + body_len) as u32).to_be_bytes());
    out.extend_from_slice(form_type);
    for c in chunks {
        out.extend_from_slice(c);
    }
    out
}

fn aiff_comm_chunk(channels: u16, frames: u32, sample_size: u16, rate_ext: [u8; 10], comp: Option<&[u8; 4]>) -> Vec<u8> {
    let mut b = Vec::new();
    b.extend_from_slice(&channels.to_be_bytes());
    b.extend_from_slice(&frames.to_be_bytes());
    b.extend_from_slice(&sample_size.to_be_bytes());
    b.extend_from_slice(&rate_ext);
    if let Some(fourcc) = comp {
        b.extend_from_slice(fourcc);
        // Pascal string compressionName: "" -> [0, 0] (even total length)
        b.extend_from_slice(&[0u8, 0u8]);
    }
    iff_chunk(b"COMM", &b)
}

fn aiff_ssnd_chunk(samples: &[i16], little_endian: bool, offset: u32, block_size: u32) -> Vec<u8> {
    let mut b = Vec::new();
    b.extend_from_slice(&offset.to_be_bytes());
    b.extend_from_slice(&block_size.to_be_bytes());
    // Distinctive non-zero filler bytes before the audio frames to catch offset bugs.
    for i in 0..offset {
        b.push((0xA5u8).wrapping_add(i as u8));
    }
    for &s in samples {
        if little_endian {
            b.extend_from_slice(&s.to_le_bytes());
        } else {
            b.extend_from_slice(&s.to_be_bytes());
        }
    }
    iff_chunk(b"SSND", &b)
}

fn aiff_mark_chunk(markers: &[(i16, u32, &[u8])]) -> Vec<u8> {
    let mut b = Vec::new();
    b.extend_from_slice(&(markers.len() as u16).to_be_bytes());
    for &(id, pos, name) in markers {
        b.extend_from_slice(&id.to_be_bytes());
        b.extend_from_slice(&pos.to_be_bytes());
        b.push(name.len() as u8);
        b.extend_from_slice(name);
        // Pascal string padded so (1 + name.len()) is even.
        if (1 + name.len()) % 2 == 1 {
            b.push(0);
        }
    }
    iff_chunk(b"MARK", &b)
}

fn aiff_inst_chunk(sustain: (i16, i16, i16), release: (i16, i16, i16)) -> Vec<u8> {
    let mut b = vec![0u8; 20];
    b[8..10].copy_from_slice(&sustain.0.to_be_bytes());
    b[10..12].copy_from_slice(&sustain.1.to_be_bytes());
    b[12..14].copy_from_slice(&sustain.2.to_be_bytes());
    b[14..16].copy_from_slice(&release.0.to_be_bytes());
    b[16..18].copy_from_slice(&release.1.to_be_bytes());
    b[18..20].copy_from_slice(&release.2.to_be_bytes());
    iff_chunk(b"INST", &b)
}

fn hand_samples(count: usize) -> Vec<i16> {
    (0..count).map(|i| (((i as i32 * 317) % 12000) - 6000) as i16).collect()
}

// ---- 1. Format parsing: mono & stereo, AIFF, AIFF-C NONE/sowt, SSND offset, odd pad ----

#[test]
fn parse_aiff_and_aifc_mono_and_stereo_with_offset_and_odd_pad() {
    let mono = hand_samples(56);
    let stereo = hand_samples(56 * 2);

    // AIFF mono with odd-sized NAME chunk (5 bytes + 1 pad byte) AND SSND offset=6.
    let aiff_mono = form_from_chunks(
        b"AIFF",
        &[
            iff_chunk(b"NAME", b"hello"), // 5 bytes -> padded to 6
            aiff_comm_chunk(1, 56, 16, RATE_44100_EXT, None),
            aiff_ssnd_chunk(&mono, false, 6, 0),
        ],
    );
    let parsed = parse_sound(&aiff_mono).unwrap();
    assert_eq!(parsed.format, SoundFormat::Aiff);
    assert_eq!(parsed.sample_rate, 44100);
    assert_eq!(parsed.channels, 1);
    assert_eq!(parsed.samples, mono);
    assert_eq!(parsed.stored_loop, None);

    // AIFF stereo at 48000 Hz.
    let aiff_stereo = form_from_chunks(
        b"AIFF",
        &[
            aiff_comm_chunk(2, 56, 16, RATE_48000_EXT, None),
            aiff_ssnd_chunk(&stereo, false, 0, 0),
        ],
    );
    let parsed = parse_aiff(&aiff_stereo).unwrap();
    assert_eq!(parsed.format, SoundFormat::Aiff);
    assert_eq!(parsed.sample_rate, 48000);
    assert_eq!(parsed.channels, 2);
    assert_eq!(parsed.samples, stereo);

    // AIFF-C NONE (big-endian) mono at 22050 Hz.
    let aifc_none = form_from_chunks(
        b"AIFC",
        &[
            aiff_comm_chunk(1, 56, 16, RATE_22050_EXT, Some(b"NONE")),
            aiff_ssnd_chunk(&mono, false, 4, 0),
        ],
    );
    let parsed = parse_sound(&aifc_none).unwrap();
    assert_eq!(parsed.format, SoundFormat::AiffC);
    assert_eq!(parsed.sample_rate, 22050);
    assert_eq!(parsed.channels, 1);
    assert_eq!(parsed.samples, mono);

    // AIFF-C sowt (little-endian) stereo at 44100 Hz.
    let aifc_sowt = form_from_chunks(
        b"AIFC",
        &[
            aiff_comm_chunk(2, 56, 16, RATE_44100_EXT, Some(b"sowt")),
            aiff_ssnd_chunk(&stereo, true, 2, 0),
        ],
    );
    let parsed = parse_sound(&aifc_sowt).unwrap();
    assert_eq!(parsed.format, SoundFormat::AiffC);
    assert_eq!(parsed.sample_rate, 44100);
    assert_eq!(parsed.channels, 2);
    assert_eq!(parsed.samples, stereo);
}

// ---- 2. Exact first and last loop sample (smpl inclusive vs AIFF exclusive) ----

#[test]
fn wav_smpl_end_is_inclusive_and_aiff_marker_end_is_exclusive() {
    // 84 samples (3 blocks of 28): loop covers samples [28, 84) -> first=28, last played=83.
    let samples = hand_samples(84);

    // WAV smpl AFTER data, with odd-sized JUNK chunk before data.
    let wav = wav_from_chunks(&[
        riff_chunk(b"JUNK", b"12345"), // odd 5 bytes + 1 pad
        wav_fmt_chunk(1, 44100),
        wav_data_chunk(&samples),
        wav_smpl_chunk(&[(0, 28, 83, 0, 0)]), // end=83 inclusive -> exclusive 84
    ]);
    let w = parse_wav_sound(&wav).unwrap();
    assert_eq!(w.format, SoundFormat::Wav);
    assert_eq!(w.samples, samples);
    assert_eq!(w.stored_loop, Some(StoredLoop::Forward { start: 28, end: 84, limited_repeats: None }));
    // parse_wav keeps exact existing signature and returns the same samples.
    let (legacy_samples, legacy_rate, legacy_ch) = parse_wav(&wav).unwrap();
    assert_eq!((legacy_samples, legacy_rate, legacy_ch), (samples.clone(), 44100, 1));

    // WAV smpl BEFORE data, stereo, with play_count=3 (limited repeats).
    let stereo = hand_samples(84 * 2);
    let wav_stereo = wav_from_chunks(&[
        wav_fmt_chunk(2, 48000),
        wav_smpl_chunk(&[(0, 28, 83, 0, 3)]),
        wav_data_chunk(&stereo),
    ]);
    let ws = parse_wav_sound(&wav_stereo).unwrap();
    assert_eq!(ws.channels, 2);
    assert_eq!(ws.stored_loop, Some(StoredLoop::Forward { start: 28, end: 84, limited_repeats: Some(3) }));

    // AIFF with INST BEFORE MARK, mixed even/odd Pascal marker names ("" = 0, "a" = 1, "ab" = 2, "abc" = 3).
    // Markers stand BETWEEN samples: begin=28, end=84 (already exclusive!).
    let aiff = form_from_chunks(
        b"AIFF",
        &[
            aiff_comm_chunk(1, 84, 16, RATE_44100_EXT, None),
            aiff_inst_chunk((1, 10, 20), (0, 0, 0)),
            aiff_ssnd_chunk(&samples, false, 0, 0),
            aiff_mark_chunk(&[
                (1, 0, b""),       // even len 0 -> 1 byte + 1 pad
                (10, 28, b"beg"),  // odd len 3 -> 4 bytes + 0 pad
                (15, 56, b"ab"),   // even len 2 -> 3 bytes + 1 pad
                (20, 84, b"x"),    // odd len 1 -> 2 bytes + 0 pad
            ]),
        ],
    );
    let a = parse_aiff(&aiff).unwrap();
    assert_eq!(a.stored_loop, Some(StoredLoop::Forward { start: 28, end: 84, limited_repeats: None }));
}

// ---- 3. Library refusals & Unsupported stored loops -------------------------

#[test]
fn aiff_format_refusals() {
    let samples = hand_samples(28);

    // AIFF-C unsupported compression types refused BY NAME.
    for comp in [b"ulaw", b"ima4", b"fl32"] {
        let f = form_from_chunks(
            b"AIFC",
            &[
                aiff_comm_chunk(1, 28, 16, RATE_44100_EXT, Some(comp)),
                aiff_ssnd_chunk(&samples, false, 0, 0),
            ],
        );
        let err = parse_sound(&f).unwrap_err();
        let name = std::str::from_utf8(comp).unwrap();
        assert!(matches!(err, VagError::UnsupportedCompression(ref s) if s == name), "{comp:?}: {err:?}");
    }

    // AIFF non-16-bit sample size.
    let bad_bits = form_from_chunks(
        b"AIFF",
        &[
            aiff_comm_chunk(1, 28, 24, RATE_44100_EXT, None),
            aiff_ssnd_chunk(&samples, false, 0, 0),
        ],
    );
    assert!(matches!(parse_aiff(&bad_bits), Err(VagError::UnsupportedAiffSampleSize(24))));

    // AIFF 3 channels.
    let bad_ch = form_from_chunks(
        b"AIFF",
        &[
            aiff_comm_chunk(3, 28, 16, RATE_44100_EXT, None),
            aiff_ssnd_chunk(&hand_samples(28 * 3), false, 0, 0),
        ],
    );
    assert!(matches!(parse_aiff(&bad_ch), Err(VagError::UnsupportedChannels(3))));

    // AIFF COMM frame count disagrees with SSND byte length (both shorter and longer).
    for ssnd_count in [27usize, 29usize] {
        let mismatch = form_from_chunks(
            b"AIFF",
            &[
                aiff_comm_chunk(1, 28, 16, RATE_44100_EXT, None),
                aiff_ssnd_chunk(&hand_samples(ssnd_count), false, 0, 0),
            ],
        );
        assert!(matches!(parse_aiff(&mismatch), Err(VagError::AiffFrameMismatch { comm_frames: 28, .. })), "{ssnd_count}");
    }

    // AIFF invalid 80-bit sample rates (fractional, negative, 0, Inf, NaN, overflow) include value.
    for (ext, expect_sub) in [
        (RATE_44100_HALF_EXT, "44100.5"),
        (RATE_NEG_44100_EXT, "-44100"),
        (RATE_ZERO_EXT, "0"),
        (RATE_INF_EXT, "inf"),
        (RATE_NAN_EXT, "NaN"),
        (RATE_OVERFLOW_EXT, "4294967296"),
    ] {
        let f = form_from_chunks(
            b"AIFF",
            &[
                aiff_comm_chunk(1, 28, 16, ext, None),
                aiff_ssnd_chunk(&samples, false, 0, 0),
            ],
        );
        let err = parse_aiff(&f).unwrap_err();
        assert!(
            matches!(err, VagError::InvalidAiffRate(ref v) if v.contains(expect_sub)),
            "expected {expect_sub} in {err:?}"
        );
    }

    // Untrusted huge sizes in headers must fail cleanly without huge allocation or panic.
    let mut huge_comm = form_from_chunks(
        b"AIFF",
        &[
            aiff_comm_chunk(1, u32::MAX, 16, RATE_44100_EXT, None),
            aiff_ssnd_chunk(&samples, false, 0, 0),
        ],
    );
    assert!(parse_sound(&huge_comm).is_err());
    huge_comm[4..8].copy_from_slice(&u32::MAX.to_be_bytes());
    assert!(matches!(parse_sound(&huge_comm), Err(VagError::AiffTruncated)));
}

#[test]
fn unsupported_and_damaged_stored_loops_do_not_break_parsing() {
    let samples = hand_samples(84);

    // WAV smpl: ping-pong (1), backward (2), non-zero fraction, multiple loops, out-of-range, truncated.
    for (loops, want) in [
        (vec![(1, 28, 83, 0, 0)], "ping-pong"),
        (vec![(2, 28, 83, 0, 0)], "backward"),
        (vec![(0, 28, 83, 5, 0)], "fraction"),
        (vec![(0, 0, 27, 0, 0), (0, 28, 83, 0, 0)], "2"),
        (vec![(0, 28, 84, 0, 0)], "exceeds"), // end_incl=84 -> exclusive 85 > 84
        (vec![(0, 56, 27, 0, 0)], "not after"), // start=56 >= end=28
    ] {
        let wav = wav_from_chunks(&[wav_fmt_chunk(1, 44100), wav_data_chunk(&samples), wav_smpl_chunk(&loops)]);
        let s = parse_wav_sound(&wav).unwrap();
        assert_eq!(s.samples, samples);
        assert!(
            matches!(s.stored_loop, Some(StoredLoop::Unsupported(ref msg)) if msg.contains(want)),
            "want {want:?}, got {:?}",
            s.stored_loop
        );
    }

    // Truncated smpl chunk after data: WAV still parses cleanly, loop is Unsupported.
    let mut wav_trunc_smpl = wav_from_chunks(&[wav_fmt_chunk(1, 44100), wav_data_chunk(&samples), wav_smpl_chunk(&[(0, 28, 83, 0, 0)])]);
    wav_trunc_smpl.truncate(wav_trunc_smpl.len() - 10);
    let s = parse_wav_sound(&wav_trunc_smpl).unwrap();
    assert_eq!(s.samples, samples);
    assert!(matches!(s.stored_loop, Some(StoredLoop::Unsupported(_))));

    // AIFF: ping-pong sustain, sustain + release, release only, missing marker, truncated INST/MARK.
    let base_comm = aiff_comm_chunk(1, 84, 16, RATE_44100_EXT, None);
    let base_ssnd = aiff_ssnd_chunk(&samples, false, 0, 0);
    let base_mark = aiff_mark_chunk(&[(1, 28, b"s"), (2, 84, b"e")]);

    for (inst, mark, want) in [
        (aiff_inst_chunk((2, 1, 2), (0, 0, 0)), Some(base_mark.clone()), "ping-pong"),
        (aiff_inst_chunk((1, 1, 2), (1, 1, 2)), Some(base_mark.clone()), "release"),
        (aiff_inst_chunk((0, 0, 0), (1, 1, 2)), Some(base_mark.clone()), "release"),
        (aiff_inst_chunk((1, 1, 99), (0, 0, 0)), Some(base_mark.clone()), "marker"),
        (iff_chunk(b"INST", &[0u8; 10]), Some(base_mark.clone()), "INST"),
        (aiff_inst_chunk((1, 1, 2), (0, 0, 0)), Some(iff_chunk(b"MARK", &[0, 5, 0, 1])), "MARK"),
    ] {
        let mut chunks = vec![base_comm.clone(), base_ssnd.clone(), inst];
        if let Some(m) = mark {
            chunks.push(m);
        }
        let f = form_from_chunks(b"AIFF", &chunks);
        let s = parse_aiff(&f).unwrap();
        assert_eq!(s.samples, samples);
        assert!(
            matches!(s.stored_loop, Some(StoredLoop::Unsupported(ref msg)) if msg.contains(want)),
            "want {want:?}, got {:?}",
            s.stored_loop
        );
    }
}

// ---- 4. Every truncation of one small file of each kind ---------------------

#[test]
fn every_truncation_of_wav_aiff_and_aifc_never_panics() {
    let samples = hand_samples(28);
    let wav = wav_from_chunks(&[
        wav_fmt_chunk(1, 44100),
        wav_data_chunk(&samples),
        wav_smpl_chunk(&[(0, 0, 27, 0, 0)]),
    ]);
    let aiff = form_from_chunks(
        b"AIFF",
        &[
            aiff_comm_chunk(1, 28, 16, RATE_44100_EXT, None),
            aiff_ssnd_chunk(&samples, false, 2, 0),
            aiff_mark_chunk(&[(1, 0, b"a"), (2, 28, b"bb")]),
            aiff_inst_chunk((1, 1, 2), (0, 0, 0)),
        ],
    );
    let aifc = form_from_chunks(
        b"AIFC",
        &[
            aiff_comm_chunk(1, 28, 16, RATE_44100_EXT, Some(b"sowt")),
            aiff_ssnd_chunk(&samples, true, 0, 0),
            aiff_mark_chunk(&[(1, 0, b""), (2, 28, b"end")]),
            aiff_inst_chunk((1, 1, 2), (0, 0, 0)),
        ],
    );

    // Every strict prefix of AIFF and AIFF-C must return Err (never panic).
    for (label, bytes) in [("AIFF", &aiff), ("AIFF-C", &aifc)] {
        for len in 0..bytes.len() {
            assert!(parse_sound(&bytes[..len]).is_err(), "{label} prefix {len}/{} must fail", bytes.len());
        }
        assert!(parse_sound(bytes).is_ok());
    }
    // Every strict prefix of WAV: before data ends must return Err; inside trailing smpl returns Ok with Unsupported.
    let data_end = 12 + wav_fmt_chunk(1, 44100).len() + wav_data_chunk(&samples).len();
    for len in 0..wav.len() {
        let res = parse_sound(&wav[..len]);
        if len < data_end {
            assert!(res.is_err(), "WAV prefix {len}/{data_end} before data end must fail");
        } else {
            let s = res.expect("WAV truncated only in trailing smpl must still parse");
            if len >= data_end + 8 {
                assert!(matches!(s.stored_loop, Some(StoredLoop::Unsupported(_))), "prefix {len}");
            }
        }
    }
}

#[test]
fn nearest_loop_ranges_edge_cases_u64_max_and_sweep() {
    // Specific edge cases required by review:
    assert_eq!(nearest_loop_ranges(56, 70, 70), vec![(28, 56)]);
    assert_eq!(nearest_loop_ranges(30, 31, 100), vec![(28, 56), (0, 28)]);
    assert_eq!(nearest_loop_ranges(1, 28, 28), vec![(0, 28)]);
    assert!(nearest_loop_ranges(0, 27, 27).is_empty());

    // u64::MAX boundary: checked block arithmetic, never overflows or emits unaligned values.
    let last_u64 = (u64::MAX / 28) * 28;
    for (s, e, f) in [
        (0, u64::MAX, u64::MAX),
        (u64::MAX, u64::MAX, u64::MAX),
        (u64::MAX - 5, u64::MAX, u64::MAX),
        (u64::MAX - 27, u64::MAX, u64::MAX),
        (u64::MAX, 0, u64::MAX),
    ] {
        let near = nearest_loop_ranges(s, e, f);
        assert!((1..=2).contains(&near.len()), "({s}, {e}, {f}) -> {near:?}");
        for &(ns, ne) in &near {
            assert!(ns % 28 == 0 && ne % 28 == 0 && ns < ne && ne <= f, "bad range ({ns}, {ne}) for ({s}, {e}, {f})");
            assert!(ne <= last_u64);
        }
    }

    // Sweep many (start, end, frames) combinations and feed EVERY suggestion into encode_vag_channel.
    for frames in [0u64, 1, 27, 28, 29, 55, 56, 57, 70, 84, 100, 140] {
        let pcm = vec![0i16; frames as usize];
        let probe: Vec<u64> = [0, 1, 14, 27, 28, 29, 30, 31, 55, 56, 57, 69, 70, 84, 99, 100, 140, 200]
            .into_iter()
            .collect();
        for &s in &probe {
            for &e in &probe {
                let near = nearest_loop_ranges(s, e, frames);
                if frames < 28 {
                    assert!(near.is_empty(), "frames={frames} ({s},{e}) -> {near:?}");
                } else {
                    assert!((1..=2).contains(&near.len()), "frames={frames} ({s},{e}) -> {near:?}");
                    for &(ns, ne) in &near {
                        assert!(ns % 28 == 0 && ne % 28 == 0 && ns < ne && ne <= frames, "frames={frames} ({s},{e}) -> ({ns},{ne})");
                        assert!(
                            encode_vag_channel(&pcm, 44100, "", Some((ns, ne))).is_ok(),
                            "suggestion ({ns},{ne}) rejected by encode_vag_channel for frames={frames} ({s},{e})"
                        );
                    }
                }
            }
        }
    }
}

// ---- 5. CLI tests: content detection, --file-loop, --whole-loop, info, refusals ----

#[test]
fn cli_aiff_and_loop_options_end_to_end() {
    let dir = temp_dir("cli-e2e");
    let mono = hand_samples(84);
    let stereo = hand_samples(84 * 2);

    // Content detection independent of filename: AIFF bytes named .wav, WAV bytes named .aiff.
    let aiff_mono = form_from_chunks(
        b"AIFF",
        &[
            aiff_comm_chunk(1, 84, 16, RATE_44100_EXT, None),
            aiff_ssnd_chunk(&mono, false, 4, 0),
            aiff_mark_chunk(&[(1, 28, b"start"), (2, 84, b"stop")]),
            aiff_inst_chunk((1, 1, 2), (0, 0, 0)),
        ],
    );
    let wav_mono = wav_from_chunks(&[
        wav_fmt_chunk(1, 44100),
        wav_data_chunk(&mono),
        wav_smpl_chunk(&[(0, 28, 83, 0, 3)]), // play_count=3
    ]);
    let aifc_stereo = form_from_chunks(
        b"AIFC",
        &[
            aiff_comm_chunk(2, 84, 16, RATE_48000_EXT, Some(b"sowt")),
            aiff_ssnd_chunk(&stereo, true, 0, 0),
        ],
    );
    std::fs::write(dir.join("disguised_aiff.wav"), &aiff_mono).unwrap();
    std::fs::write(dir.join("disguised_wav.aiff"), &wav_mono).unwrap();
    std::fs::write(dir.join("stereo.aifc"), &aifc_stereo).unwrap();

    // Without loop options: encodes cleanly with no loop, prints stderr note about unused stored loop.
    let (code, _, err) = run_in(&dir, &["encode", "disguised_aiff.wav", "noloop_aiff.vag"]);
    assert_eq!(code, 0, "{err}");
    assert!(err.contains("loop") && err.contains("--file-loop"), "expected unused-loop note: {err}");
    let info = vag_info(&std::fs::read(dir.join("noloop_aiff.vag")).unwrap()).unwrap();
    assert_eq!(info.loop_range, None);

    // Identical VAG bytes whether source is WAV or AIFF with the exact same samples & rate!
    let (code, _, err) = run_in(&dir, &["encode", "disguised_wav.aiff", "noloop_wav.vag"]);
    assert_eq!(code, 0, "{err}");
    assert!(err.contains("loop") && err.contains("--file-loop"), "{err}");
    assert_eq!(
        std::fs::read(dir.join("noloop_aiff.vag")).unwrap(),
        std::fs::read(dir.join("noloop_wav.vag")).unwrap(),
        "identical PCM from AIFF and WAV must produce identical VAG"
    );

    // With --file-loop on AIFF and WAV: both yield loop_range Some((28, 84)) and identical bytes!
    let (code, _, err) = run_in(&dir, &["encode", "disguised_aiff.wav", "floop_aiff.vag", "--file-loop"]);
    assert_eq!(code, 0, "{err}");
    let (code, _, err) = run_in(&dir, &["encode", "disguised_wav.aiff", "floop_wav.vag", "--file-loop"]);
    assert_eq!(code, 0, "{err}");
    assert!(err.contains("repeats for ever"), "expected play_count note on stderr: {err}");
    let aiff_vag = std::fs::read(dir.join("floop_aiff.vag")).unwrap();
    let wav_vag = std::fs::read(dir.join("floop_wav.vag")).unwrap();
    assert_eq!(aiff_vag, wav_vag);
    assert_eq!(vag_info(&aiff_vag).unwrap().loop_range, Some((28, 84)));

    // With --whole-loop on stereo AIFF-C sowt: both channels get loop_range Some((0, 84)).
    let (code, _, err) = run_in(&dir, &["encode", "stereo.aifc", "st.vag", "--whole-loop"]);
    assert_eq!(code, 0, "{err}");
    for ch in ["st_L.vag", "st_R.vag"] {
        let vi = vag_info(&std::fs::read(dir.join(ch)).unwrap()).unwrap();
        assert_eq!(vi.sample_rate, 48000);
        assert_eq!(vi.loop_range, Some((0, 84)));
    }

    // vagconv info on WAV, AIFF, AIFF-C.
    let (code, out, err) = run_in(&dir, &["info", "disguised_aiff.wav"]);
    assert_eq!(code, 0, "{err}");
    for want in ["AIFF", "44100 Hz", "Channels: 1", "Samples: 84", "28:84"] {
        assert!(out.contains(want), "want {want:?} in:\n{out}");
    }
    let (code, out, err) = run_in(&dir, &["info", "disguised_wav.aiff"]);
    assert_eq!(code, 0, "{err}");
    for want in ["WAV", "44100 Hz", "Channels: 1", "Samples: 84", "28:84"] {
        assert!(out.contains(want), "want {want:?} in:\n{out}");
    }
    let (code, out, err) = run_in(&dir, &["info", "stereo.aifc"]);
    assert_eq!(code, 0, "{err}");
    for want in ["AIFF-C", "48000 Hz", "Channels: 2", "Samples: 84", "none"] {
        assert!(out.contains(want), "want {want:?} in:\n{out}");
    }

    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn cli_loop_refusals_and_whole_loop_cut_message() {
    let dir = temp_dir("cli-refusals");
    let samples70 = hand_samples(70); // not a multiple of 28; largest fitting is 56
    let wav70 = wav_from_chunks(&[
        wav_fmt_chunk(1, 44100),
        wav_data_chunk(&samples70),
        wav_smpl_chunk(&[(0, 0, 69, 0, 0)]), // exclusive 70, unaligned
    ]);
    let wav_noloop = wav_from_chunks(&[wav_fmt_chunk(1, 44100), wav_data_chunk(&hand_samples(56))]);
    let wav_pingpong = wav_from_chunks(&[
        wav_fmt_chunk(1, 44100),
        wav_data_chunk(&hand_samples(56)),
        wav_smpl_chunk(&[(1, 0, 55, 0, 0)]),
    ]);
    let aiff_both = form_from_chunks(
        b"AIFF",
        &[
            aiff_comm_chunk(1, 56, 16, RATE_44100_EXT, None),
            aiff_ssnd_chunk(&hand_samples(56), false, 0, 0),
            aiff_mark_chunk(&[(1, 0, b"a"), (2, 56, b"b")]),
            aiff_inst_chunk((1, 1, 2), (1, 1, 2)),
        ],
    );
    let aifc_ulaw = form_from_chunks(
        b"AIFC",
        &[
            aiff_comm_chunk(1, 28, 16, RATE_44100_EXT, Some(b"ulaw")),
            aiff_ssnd_chunk(&hand_samples(28), false, 0, 0),
        ],
    );

    std::fs::write(dir.join("len70.wav"), &wav70).unwrap();
    std::fs::write(dir.join("noloop.wav"), &wav_noloop).unwrap();
    std::fs::write(dir.join("pp.wav"), &wav_pingpong).unwrap();
    std::fs::write(dir.join("both.aiff"), &aiff_both).unwrap();
    std::fs::write(dir.join("ulaw.aifc"), &aifc_ulaw).unwrap();

    // Conflicting options -> exit 1.
    for args in [
        &["encode", "noloop.wav", "o.vag", "--file-loop", "--whole-loop"][..],
        &["encode", "noloop.wav", "o.vag", "--file-loop", "--loop", "0:28"],
        &["encode", "noloop.wav", "o.vag", "--whole-loop", "--loop", "0:28"],
    ] {
        let (code, _, err) = run_in(&dir, args);
        assert_eq!(code, 1, "{args:?}: {err}");
        assert!(!dir.join("o.vag").exists());
    }

    // --whole-loop on 70 samples: exit 4, says "cut it to 56 samples", does NOT name 84!
    let (code, _, err) = run_in(&dir, &["encode", "len70.wav", "o.vag", "--whole-loop"]);
    assert_eq!(code, 4, "{err}");
    assert!(err.contains("cut it to 56 samples"), "expected 'cut it to 56 samples' in: {err}");
    assert!(!err.contains("84"), "must not suggest value beyond sound end: {err}");

    // --file-loop on unaligned 0:70 in 70-sample file: exit 4, names 56, does NOT name 84!
    let (code, _, err) = run_in(&dir, &["encode", "len70.wav", "o.vag", "--file-loop"]);
    assert_eq!(code, 4, "{err}");
    assert!(err.contains("56") && !err.contains("84"), "{err}");

    // --file-loop on file without loop -> exit 4.
    let (code, _, err) = run_in(&dir, &["encode", "noloop.wav", "o.vag", "--file-loop"]);
    assert_eq!(code, 4, "{err}");
    assert!(err.contains("no loop"), "{err}");

    // --file-loop on ping-pong WAV -> exit 4 naming ping-pong.
    let (code, _, err) = run_in(&dir, &["encode", "pp.wav", "o.vag", "--file-loop"]);
    assert_eq!(code, 4, "{err}");
    assert!(err.contains("ping-pong"), "{err}");

    // --file-loop on AIFF with sustain + release -> exit 4 naming sustain and release.
    let (code, _, err) = run_in(&dir, &["encode", "both.aiff", "o.vag", "--file-loop"]);
    assert_eq!(code, 4, "{err}");
    assert!(err.contains("sustain") && err.contains("release"), "{err}");

    // AIFF-C ulaw -> exit 4 naming ulaw.
    let (code, _, err) = run_in(&dir, &["encode", "ulaw.aifc", "o.vag"]);
    assert_eq!(code, 4, "{err}");
    assert!(err.contains("ulaw"), "{err}");

    // --loop with unaligned start/end names nearest valid multiples of 28, bounded by sound end.
    let (code, _, err) = run_in(&dir, &["encode", "len70.wav", "o.vag", "--loop", "30:56"]);
    assert_eq!(code, 4, "{err}");
    assert!(err.contains("28"), "{err}");
    let (code, _, err) = run_in(&dir, &["encode", "len70.wav", "o.vag", "--loop", "28:70"]);
    assert_eq!(code, 4, "{err}");
    assert!(err.contains("56") && !err.contains("84"), "{err}");

    // --whole-loop on a sound shorter than one block (20 samples) -> exit 4.
    let wav20 = wav_from_chunks(&[wav_fmt_chunk(1, 44100), wav_data_chunk(&hand_samples(20))]);
    std::fs::write(dir.join("len20.wav"), &wav20).unwrap();
    let (code, _, err) = run_in(&dir, &["encode", "len20.wav", "o.vag", "--whole-loop"]);
    assert_eq!(code, 4, "{err}");
    assert!(err.contains("28"), "{err}");

    // Truncated smpl chunk: without --file-loop gives the exact same VAG bytes as no-smpl WAV;
    // with --file-loop exits 4.
    let plain56 = wav_from_chunks(&[wav_fmt_chunk(1, 44100), wav_data_chunk(&hand_samples(56))]);
    let mut trunc_smpl = wav_from_chunks(&[
        wav_fmt_chunk(1, 44100),
        wav_data_chunk(&hand_samples(56)),
        wav_smpl_chunk(&[(0, 0, 55, 0, 0)]),
    ]);
    trunc_smpl.truncate(trunc_smpl.len() - 10);
    std::fs::write(dir.join("plain56.wav"), &plain56).unwrap();
    std::fs::write(dir.join("trunc_smpl.wav"), &trunc_smpl).unwrap();
    let (code, _, err) = run_in(&dir, &["encode", "plain56.wav", "plain56.vag"]);
    assert_eq!(code, 0, "{err}");
    let (code, _, err) = run_in(&dir, &["encode", "trunc_smpl.wav", "trunc_smpl.vag"]);
    assert_eq!(code, 0, "{err}");
    assert!(err.contains("stored loop") && err.contains("--file-loop"), "{err}");
    assert_eq!(
        std::fs::read(dir.join("plain56.vag")).unwrap(),
        std::fs::read(dir.join("trunc_smpl.vag")).unwrap()
    );
    let (code, _, err) = run_in(&dir, &["encode", "trunc_smpl.wav", "fail.vag", "--file-loop"]);
    assert_eq!(code, 4, "{err}");
    assert!(err.contains("truncated smpl"), "{err}");

    // vagconv info on an unknown file must name VAG, WAV and AIFF.
    std::fs::write(dir.join("unknown.bin"), b"NOT A SOUND FILE AT ALL").unwrap();
    let (code, _, err) = run_in(&dir, &["info", "unknown.bin"]);
    assert_eq!(code, 4, "{err}");
    assert!(
        err.contains("VAG") && err.contains("WAV") && err.contains("AIFF"),
        "info error on unknown file must name VAG, WAV and AIFF: {err}"
    );

    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn wav_chunks_after_data_cannot_alter_or_break_parsing_and_data_before_fmt_is_refused() {
    let samples = hand_samples(56);
    let plain = wav_from_chunks(&[wav_fmt_chunk(1, 44100), wav_data_chunk(&samples)]);
    let expected = parse_wav_sound(&plain).unwrap();

    // (a) Short fmt chunk after data (size 8 < 16).
    let short_fmt_after = wav_from_chunks(&[
        wav_fmt_chunk(1, 44100),
        wav_data_chunk(&samples),
        riff_chunk(b"fmt ", &[0u8; 8]),
    ]);
    assert_eq!(parse_wav_sound(&short_fmt_after).unwrap(), expected);
    assert_eq!(parse_wav(&short_fmt_after).unwrap(), (samples.clone(), 44100, 1));

    // (b) fmt chunk after data whose declared size runs past EOF.
    let mut overflow_fmt_after = plain.clone();
    overflow_fmt_after.extend_from_slice(b"fmt ");
    overflow_fmt_after.extend_from_slice(&1000u32.to_le_bytes());
    overflow_fmt_after.extend_from_slice(&[0u8; 4]);
    assert_eq!(parse_wav_sound(&overflow_fmt_after).unwrap(), expected);
    assert_eq!(parse_wav(&overflow_fmt_after).unwrap(), (samples.clone(), 44100, 1));

    // (c) Complete second fmt chunk after data with different channels (2) and rate (22050).
    let second_fmt_after = wav_from_chunks(&[
        wav_fmt_chunk(1, 44100),
        wav_data_chunk(&samples),
        wav_fmt_chunk(2, 22050),
    ]);
    assert_eq!(parse_wav_sound(&second_fmt_after).unwrap(), expected);
    assert_eq!(parse_wav(&second_fmt_after).unwrap(), (samples.clone(), 44100, 1));

    // (d) Second data chunk after first data chunk.
    let second_data_after = wav_from_chunks(&[
        wav_fmt_chunk(1, 44100),
        wav_data_chunk(&samples),
        wav_data_chunk(&hand_samples(28)),
    ]);
    assert_eq!(parse_wav_sound(&second_data_after).unwrap(), expected);

    // (e) 1 to 7 stray trailing bytes after data.
    for n in 1..=7usize {
        let mut stray = plain.clone();
        stray.extend(std::iter::repeat(0xAAu8).take(n));
        assert_eq!(parse_wav_sound(&stray).unwrap(), expected, "{n} stray bytes");
        assert_eq!(parse_wav(&stray).unwrap(), (samples.clone(), 44100, 1), "{n} stray bytes");
    }

    // (f) data BEFORE the only fmt chunk: must be refused as NotWav, as before.
    let data_before_fmt = wav_from_chunks(&[wav_data_chunk(&samples), wav_fmt_chunk(1, 44100)]);
    assert!(matches!(parse_wav(&data_before_fmt), Err(VagError::NotWav)));
    assert!(matches!(parse_wav_sound(&data_before_fmt), Err(VagError::NotWav)));
}

#[test]
fn aiff_duplicate_comm_and_ssnd_chunks_are_refused_by_name() {
    let samples = hand_samples(28);
    let comm1 = aiff_comm_chunk(1, 28, 16, RATE_44100_EXT, None);
    let comm2 = aiff_comm_chunk(2, 28, 16, RATE_48000_EXT, None);
    let ssnd1 = aiff_ssnd_chunk(&samples, false, 0, 0);
    let ssnd2 = aiff_ssnd_chunk(&samples, false, 0, 0);

    let dup_comm = form_from_chunks(b"AIFF", &[comm1.clone(), comm2, ssnd1.clone()]);
    let err = parse_aiff(&dup_comm).unwrap_err();
    assert!(err.to_string().contains("COMM"), "expected COMM in error: {err}");

    let dup_ssnd = form_from_chunks(b"AIFF", &[comm1, ssnd1, ssnd2]);
    let err = parse_aiff(&dup_ssnd).unwrap_err();
    assert!(err.to_string().contains("SSND"), "expected SSND in error: {err}");

    let dir = temp_dir("dup-aiff");
    std::fs::write(dir.join("dup_comm.aiff"), &dup_comm).unwrap();
    std::fs::write(dir.join("dup_ssnd.aiff"), &dup_ssnd).unwrap();
    let (code, _, err) = run_in(&dir, &["encode", "dup_comm.aiff", "o.vag"]);
    assert_eq!(code, 4, "{err}");
    assert!(err.contains("COMM"), "{err}");
    let (code, _, err) = run_in(&dir, &["encode", "dup_ssnd.aiff", "o.vag"]);
    assert_eq!(code, 4, "{err}");
    assert!(err.contains("SSND"), "{err}");
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn wav_smpl_respects_riff_bounds_and_short_4_to_7_byte_smpl_tag() {
    let samples = hand_samples(84);
    let plain = wav_from_chunks(&[wav_fmt_chunk(1, 44100), wav_data_chunk(&samples)]);
    let smpl = wav_smpl_chunk(&[(0, 28, 83, 0, 0)]);

    // (1) Complete smpl appended AFTER declared RIFF end: must NOT be used.
    let mut after_riff = plain.clone();
    after_riff.extend_from_slice(&smpl);
    let parsed = parse_wav_sound(&after_riff).unwrap();
    assert_eq!(parsed.samples, samples);
    assert_eq!(parsed.stored_loop, None, "smpl past RIFF end must be ignored");

    // (2) Wrong RIFF sizes (0, too small, 0xFFFFFFFF): PCM still parses cleanly.
    for bad_riff_size in [0u32, 4u32, 20u32, u32::MAX] {
        let mut w = plain.clone();
        w[4..8].copy_from_slice(&bad_riff_size.to_le_bytes());
        let p = parse_wav_sound(&w).unwrap();
        assert_eq!(p.samples, samples, "riff_size={bad_riff_size}");
        assert_eq!(p.stored_loop, None, "riff_size={bad_riff_size}");
    }

    // (3) smpl BEFORE data when RIFF size ends before that smpl: ignored, PCM still parses.
    let mut pre_data_outside = wav_from_chunks(&[
        wav_fmt_chunk(1, 44100),
        smpl.clone(),
        wav_data_chunk(&samples),
    ]);
    let fmt_end_riff_size = (4 + wav_fmt_chunk(1, 44100).len()) as u32;
    pre_data_outside[4..8].copy_from_slice(&fmt_end_riff_size.to_le_bytes());
    let p = parse_wav_sound(&pre_data_outside).unwrap();
    assert_eq!(p.samples, samples);
    assert_eq!(p.stored_loop, None, "pre-data smpl past RIFF end must be ignored");

    // (4) smpl BEFORE data that starts inside RIFF but extends past RIFF end: Unsupported, PCM still parses.
    let mut pre_data_cut = wav_from_chunks(&[
        wav_fmt_chunk(1, 44100),
        smpl.clone(),
        wav_data_chunk(&samples),
    ]);
    let cut_riff_size = (4 + wav_fmt_chunk(1, 44100).len() + 12) as u32;
    pre_data_cut[4..8].copy_from_slice(&cut_riff_size.to_le_bytes());
    let p = parse_wav_sound(&pre_data_cut).unwrap();
    assert_eq!(p.samples, samples);
    assert!(matches!(p.stored_loop, Some(StoredLoop::Unsupported(ref m)) if m.contains("truncated smpl")), "{:?}", p.stored_loop);

    // (5) Trailing smpl cut off at 4, 5, 6, or 7 bytes inside RIFF (at EOF and at riff_end): Unsupported.
    for tag_len in 4..=7usize {
        let mut cut_eof = plain.clone();
        cut_eof.extend_from_slice(&smpl[..tag_len]);
        let declared = (cut_eof.len() - 8) as u32;
        cut_eof[4..8].copy_from_slice(&declared.to_le_bytes());
        let p = parse_wav_sound(&cut_eof).unwrap();
        assert_eq!(p.samples, samples, "EOF tag_len={tag_len}");
        assert!(
            matches!(p.stored_loop, Some(StoredLoop::Unsupported(ref m)) if m.contains("truncated smpl")),
            "EOF tag_len={tag_len}: {:?}",
            p.stored_loop
        );

        // Also when file has extra bytes past RIFF end, so riff_end cuts off smpl at 4..=7 bytes.
        let mut cut_riff = cut_eof.clone();
        cut_riff.extend_from_slice(&[0u8; 32]);
        let p = parse_wav_sound(&cut_riff).unwrap();
        assert_eq!(p.samples, samples, "RIFF tag_len={tag_len}");
        assert!(
            matches!(p.stored_loop, Some(StoredLoop::Unsupported(ref m)) if m.contains("truncated smpl")),
            "RIFF tag_len={tag_len}: {:?}",
            p.stored_loop
        );
    }

    // (6) Only 1..=3 bytes of an smpl tag inside RIFF: ignored on BOTH sides (not a full 4-byte tag).
    for tag_len in 1..=3usize {
        // Behind data, cut at EOF and cut at riff_end with extra bytes after RIFF.
        let mut behind_eof = plain.clone();
        behind_eof.extend_from_slice(&smpl[..tag_len]);
        let declared = (behind_eof.len() - 8) as u32;
        behind_eof[4..8].copy_from_slice(&declared.to_le_bytes());
        let p = parse_wav_sound(&behind_eof).unwrap();
        assert_eq!(p.samples, samples, "behind EOF tag_len={tag_len}");
        assert_eq!(p.stored_loop, None, "behind EOF tag_len={tag_len}");

        let mut behind_riff = behind_eof.clone();
        behind_riff.extend_from_slice(&smpl[tag_len..]);
        let p = parse_wav_sound(&behind_riff).unwrap();
        assert_eq!(p.samples, samples, "behind RIFF tag_len={tag_len}");
        assert_eq!(p.stored_loop, None, "behind RIFF tag_len={tag_len}");

        // Before data, riff_end cuts inside the 4-byte "smpl" tag (1..=3 bytes inside RIFF).
        let mut before_riff = wav_from_chunks(&[
            wav_fmt_chunk(1, 44100),
            smpl.clone(),
            wav_data_chunk(&samples),
        ]);
        let cut_riff_size = (4 + wav_fmt_chunk(1, 44100).len() + tag_len) as u32;
        before_riff[4..8].copy_from_slice(&cut_riff_size.to_le_bytes());
        let p = parse_wav_sound(&before_riff).unwrap();
        assert_eq!(p.samples, samples, "before RIFF tag_len={tag_len}");
        assert_eq!(p.stored_loop, None, "before RIFF tag_len={tag_len}");
    }

    // (7) Before data, 4..=7 bytes of smpl inside RIFF: all four tag bytes are inside, so truncated smpl.
    for tag_len in 4..=7usize {
        let mut before_riff = wav_from_chunks(&[
            wav_fmt_chunk(1, 44100),
            smpl.clone(),
            wav_data_chunk(&samples),
        ]);
        let cut_riff_size = (4 + wav_fmt_chunk(1, 44100).len() + tag_len) as u32;
        before_riff[4..8].copy_from_slice(&cut_riff_size.to_le_bytes());
        let p = parse_wav_sound(&before_riff).unwrap();
        assert_eq!(p.samples, samples, "before RIFF tag_len={tag_len}");
        assert!(
            matches!(p.stored_loop, Some(StoredLoop::Unsupported(ref m)) if m.contains("truncated smpl")),
            "before RIFF tag_len={tag_len}: {:?}",
            p.stored_loop
        );
    }
}

#[test]
fn aiff_duplicate_marker_id_used_by_sustain_loop_is_unsupported() {
    let samples = hand_samples(84);
    let comm = aiff_comm_chunk(1, 84, 16, RATE_44100_EXT, None);
    let ssnd = aiff_ssnd_chunk(&samples, false, 0, 0);
    let inst = aiff_inst_chunk((1, 1, 2), (0, 0, 0));

    // Duplicate begin marker ID 1 -> Unsupported naming 1; audio still usable.
    let dup_begin = form_from_chunks(
        b"AIFF",
        &[
            comm.clone(),
            ssnd.clone(),
            aiff_mark_chunk(&[(1, 0, b"a"), (1, 28, b"b"), (2, 56, b"c")]),
            inst.clone(),
        ],
    );
    let p = parse_aiff(&dup_begin).unwrap();
    assert_eq!(p.samples, samples);
    assert!(
        matches!(p.stored_loop, Some(StoredLoop::Unsupported(ref m)) if m.contains("duplicate") && m.contains('1')),
        "{:?}",
        p.stored_loop
    );

    // Duplicate end marker ID 2 -> Unsupported naming 2.
    let dup_end = form_from_chunks(
        b"AIFF",
        &[
            comm.clone(),
            ssnd.clone(),
            aiff_mark_chunk(&[(1, 0, b"a"), (2, 28, b"b"), (2, 56, b"c")]),
            inst.clone(),
        ],
    );
    let p = parse_aiff(&dup_end).unwrap();
    assert!(
        matches!(p.stored_loop, Some(StoredLoop::Unsupported(ref m)) if m.contains("duplicate") && m.contains('2')),
        "{:?}",
        p.stored_loop
    );

    // Duplicate unused marker ID 9 -> does no harm, Forward loop succeeds!
    let dup_unused = form_from_chunks(
        b"AIFF",
        &[
            comm,
            ssnd,
            aiff_mark_chunk(&[(9, 0, b"u1"), (9, 14, b"u2"), (1, 28, b"s"), (2, 84, b"e")]),
            inst,
        ],
    );
    let p = parse_aiff(&dup_unused).unwrap();
    assert_eq!(p.stored_loop, Some(StoredLoop::Forward { start: 28, end: 84, limited_repeats: None }));

    // CLI: plain encode succeeds on dup_begin; --file-loop exits 4 naming marker 1.
    let dir = temp_dir("dup-marker");
    std::fs::write(dir.join("dup.aiff"), &dup_begin).unwrap();
    assert_eq!(run_in(&dir, &["encode", "dup.aiff", "ok.vag"]).0, 0);
    let (code, _, err) = run_in(&dir, &["encode", "dup.aiff", "bad.vag", "--file-loop"]);
    assert_eq!(code, 4, "{err}");
    assert!(err.contains("duplicate") && err.contains('1'), "{err}");
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn cli_complete_range_suggestions_for_loop_and_file_loop() {
    let dir = temp_dir("cli-ranges");
    let make_case = |name: &str, frames: usize, smpl: Option<(u32, u32)>| {
        let mut chunks = vec![wav_fmt_chunk(1, 44100), wav_data_chunk(&hand_samples(frames))];
        if let Some((s, e_incl)) = smpl {
            chunks.push(wav_smpl_chunk(&[(0, s, e_incl, 0, 0)]));
        }
        std::fs::write(dir.join(name), wav_from_chunks(&chunks)).unwrap();
    };

    make_case("f70.wav", 70, Some((56, 69)));  // 56:70 in 70-frame sound
    make_case("f100.wav", 100, Some((30, 30))); // 30:31 in 100-frame sound
    make_case("f28.wav", 28, Some((1, 27)));    // 1:28 in 28-frame sound
    make_case("f27.wav", 27, Some((0, 26)));    // 0:27 in 27-frame sound

    // 70 samples, 56:70: never "shorter than 28", suggests complete range 28:56 (not 84).
    for args in [
        &["encode", "f70.wav", "o.vag", "--loop", "56:70"][..],
        &["encode", "f70.wav", "o.vag", "--file-loop"],
    ] {
        let (code, _, err) = run_in(&dir, args);
        assert_eq!(code, 4, "{args:?}: {err}");
        assert!(!err.contains("shorter than 28"), "{args:?}: {err}");
        assert!(err.contains("28:56") && !err.contains("84"), "{args:?}: {err}");
    }

    // 100 samples, 30:31: suggests valid complete ranges 28:56 / 0:28, never 56:31.
    for args in [
        &["encode", "f100.wav", "o.vag", "--loop", "30:31"][..],
        &["encode", "f100.wav", "o.vag", "--file-loop"],
    ] {
        let (code, _, err) = run_in(&dir, args);
        assert_eq!(code, 4, "{args:?}: {err}");
        assert!(err.contains("28:56") && err.contains("0:28") && !err.contains("56:31"), "{args:?}: {err}");
    }

    // 28 samples, 1:28: only valid range is 0:28.
    for args in [
        &["encode", "f28.wav", "o.vag", "--loop", "1:28"][..],
        &["encode", "f28.wav", "o.vag", "--file-loop"],
    ] {
        let (code, _, err) = run_in(&dir, args);
        assert_eq!(code, 4, "{args:?}: {err}");
        assert!(err.contains("0:28"), "{args:?}: {err}");
    }

    // 27 samples: shorter than 28 samples.
    for args in [
        &["encode", "f27.wav", "o.vag", "--loop", "0:27"][..],
        &["encode", "f27.wav", "o.vag", "--file-loop"],
    ] {
        let (code, _, err) = run_in(&dir, args);
        assert_eq!(code, 4, "{args:?}: {err}");
        assert!(err.contains("shorter than 28 samples"), "{args:?}: {err}");
    }

    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn exact_stored_loop_and_aligned_identity() {
    let dir = temp_dir("exact-file");
    let pcm = hand_samples(410);
    let aiff = form_from_chunks(b"AIFF", &[
        aiff_comm_chunk(1, 410, 16, RATE_48000_EXT, None),
        aiff_ssnd_chunk(&pcm, false, 0, 0),
        aiff_mark_chunk(&[(1, 101, b"start"), (2, 382, b"stop")]),
        aiff_inst_chunk((1, 1, 2), (0, 0, 0)),
    ]);
    let wav = wav_from_chunks(&[wav_fmt_chunk(1, 48000), wav_data_chunk(&pcm),
        wav_smpl_chunk(&[(0, 101, 381, 0, 0)])]);
    for (input, data) in [("a.aif", aiff), ("b.wav", wav)] {
        std::fs::write(dir.join(input), data).unwrap();
        let (code, _, msg) = run_in(&dir, &["encode", input, "bad.vag", "--file-loop"]);
        assert_eq!(code, 4);
        assert!(msg.contains("nearest valid"));
        let (code, _, _) = run_in(&dir, &["encode", input, input, "--exact-loop", "--file-loop"]);
        assert_ne!(code, 0);
        let out = format!("{input}.vag");
        let (code, _, msg) = run_in(&dir, &["encode", input, &out, "--exact-loop", "--file-loop"]);
        assert_eq!(code, 0, "{msg}");
        assert!(msg.contains("11 leading") && msg.contains("28 omitted"), "{msg}");
        let data = std::fs::read(dir.join(&out)).unwrap();
        let info = vag_info(&data).unwrap();
        assert_eq!(info.loop_range, Some((112, 392)));
        assert_eq!(info.sample_rate, 47829);
        assert!(run_in(&dir, &["info", &out]).1.contains("47829 Hz"));
    }
    assert_eq!(std::fs::read(dir.join("a.aif.vag")).unwrap(), std::fs::read(dir.join("b.wav.vag")).unwrap());
    for (name, opt) in [("plain.vag", vec![]), ("exact.vag", vec!["--exact-loop"])] {
        let mut args = vec!["encode", "a.aif", name, "--loop", "28:364"];
        args.extend(opt);
        assert_eq!(run_in(&dir, &args).0, 0);
    }
    assert_eq!(std::fs::read(dir.join("plain.vag")).unwrap(), std::fs::read(dir.join("exact.vag")).unwrap());
}

#[test]
fn exact_whole_stereo_and_batch() {
    let dir = temp_dir("exact-batch");
    let stereo = hand_samples(534);
    let wav = |rate| vagconv::write_wav(&stereo, 2, rate).unwrap();
    std::fs::write(dir.join("up.wav"), wav(48000)).unwrap();
    std::fs::write(dir.join("low.wav"), wav(8000)).unwrap();
    std::fs::write(dir.join("bad.wav"), vagconv::write_wav(&stereo[..200], 2, 44100).unwrap()).unwrap();
    let (status, _, msg) = run_in(&dir, &["encode", "--whole-loop", "--exact-loop", "--out-dir", "pairs", "up.wav", "bad.wav", "low.wav"]);
    assert_ne!(status, 0);
    assert!(msg.contains("48000 Hz limit") && msg.contains("5%") && msg.contains("84") && msg.contains("112"), "{msg}");
    assert_eq!(msg.matches("leading").count(), 2);
    assert!(!dir.join("pairs/bad_L.vag").exists());
    for (file, rate) in [("up", 50337), ("low", 8390)] {
        for (side, suffix) in [("left", "L"), ("right", "R")] {
            let one = format!("{file}-{suffix}.vag");
            let (code, _, msg) = run_in(&dir, &["encode", &format!("{file}.wav"), &one, "--whole-loop", "--exact-loop", "--channel", side]);
            assert_eq!(code, 0, "{msg}");
            let data = std::fs::read(dir.join(&one)).unwrap();
            assert_eq!(data, std::fs::read(dir.join(format!("pairs/{file}_{suffix}.vag"))).unwrap());
            let info = vag_info(&data).unwrap();
            assert_eq!(info.sample_rate, rate);
            assert_eq!(info.loop_range, Some((0, 280)));
        }
    }
}

#[test]
fn exact_requires_one_loop_and_no_override() {
    let dir = temp_dir("exact-flags");
    for options in [vec![], vec!["--whole-loop", "--rate", "8000"], vec!["--whole-loop", "--exact-loop"],
                    vec!["--file-loop", "--whole-loop"]] {
        let mut args = vec!["encode", "absent.wav", "out.vag", "--exact-loop"];
        args.extend(options);
        let (status, _, msg) = run_in(&dir, &args);
        assert_eq!(status, 1, "{msg}");
        assert!(!msg.contains("unknown option") && msg.contains("loop"), "{msg}");
        assert!(!dir.join("out.vag").exists());
    }
}
