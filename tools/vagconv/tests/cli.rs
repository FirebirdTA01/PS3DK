//! CLI tests: exit statuses of the built vagconv program.

use std::path::PathBuf;
use std::process::Command;

fn vagconv() -> Command {
    Command::new(env!("CARGO_BIN_EXE_vagconv"))
}

fn run(args: &[&str]) -> std::process::Output {
    vagconv().args(args).output().expect("failed to run vagconv")
}

/// Build a minimal mono PCM WAV in memory; `data_size` is the value written
/// into the data chunk header.
fn wav_bytes(channels: u16, sample_rate: u32, data_size: u32, payload: &[u8]) -> Vec<u8> {
    let mut wav = Vec::new();
    wav.extend_from_slice(b"RIFF");
    wav.extend_from_slice(&0u32.to_le_bytes()); // filled in below
    wav.extend_from_slice(b"WAVE");
    wav.extend_from_slice(b"fmt ");
    wav.extend_from_slice(&16u32.to_le_bytes());
    wav.extend_from_slice(&1u16.to_le_bytes()); // format PCM
    wav.extend_from_slice(&channels.to_le_bytes());
    wav.extend_from_slice(&sample_rate.to_le_bytes());
    let byte_rate = sample_rate
        .checked_mul(channels as u32)
        .and_then(|v| v.checked_mul(2))
        .unwrap_or(u32::MAX);
    wav.extend_from_slice(&byte_rate.to_le_bytes());
    wav.extend_from_slice(&(channels * 2).to_le_bytes());
    wav.extend_from_slice(&16u16.to_le_bytes());
    wav.extend_from_slice(b"data");
    wav.extend_from_slice(&data_size.to_le_bytes());
    wav.extend_from_slice(payload);
    let riff = 4 + 8 + 16 + 8 + data_size; // file size - 8
    wav[4..8].copy_from_slice(&riff.to_le_bytes());
    wav
}

/// A stereo WAV whose data chunk claims 6 bytes (6 % 4 != 0): incomplete data.
#[test]
fn incomplete_data_wav_exits_4() {
    let dir = std::env::temp_dir().join("vagconv-cli-incomplete-wav");
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    let in_path = dir.join("in.wav");
    let out_path = dir.join("out.vag");
    // 6 data bytes: not a multiple of 2 * channels.
    std::fs::write(&in_path, wav_bytes(2, 44100, 6, &[0u8; 6])).unwrap();
    let out = run(&["encode", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "incomplete data must exit 4, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    let _ = std::fs::remove_dir_all(&dir);
}

/// A VAG whose size field is 17 bytes (not a multiple of 16): incomplete data.
#[test]
fn incomplete_data_vag_exits_4() {
    let dir = std::env::temp_dir().join("vagconv-cli-incomplete-vag");
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    let in_path = dir.join("in.vag");
    let out_path = dir.join("out.wav");
    let mut vag = vec![0u8; 48 + 32];
    vag[0..4].copy_from_slice(b"VAGp");
    vag[0x0C..0x10].copy_from_slice(&17u32.to_be_bytes()); // 17: not a multiple of 16
    vag[0x10..0x14].copy_from_slice(&44100u32.to_be_bytes());
    std::fs::write(&in_path, &vag).unwrap();
    let out = run(&["decode", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "incomplete data must exit 4, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    let _ = std::fs::remove_dir_all(&dir);
}

/// A VAG whose rate field is 2147483648 (0x80000000): invalid rate.
#[test]
fn invalid_rate_vag_exits_4() {
    let dir = std::env::temp_dir().join("vagconv-cli-invalid-rate");
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    let in_path = dir.join("in.vag");
    let out_path = dir.join("out.wav");
    let mut vag = vec![0u8; 48 + 16];
    vag[0..4].copy_from_slice(b"VAGp");
    vag[0x0C..0x10].copy_from_slice(&16u32.to_be_bytes());
    vag[0x10..0x14].copy_from_slice(&0x8000_0000u32.to_be_bytes()); // rate 2147483648
    std::fs::write(&in_path, &vag).unwrap();
    let out = run(&["decode", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "invalid rate must exit 4, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    let _ = std::fs::remove_dir_all(&dir);
}

/// A WAV with rate 0: the decoder writes no output when the rate is invalid.
#[test]
fn invalid_rate_wav_exits_4() {
    let dir = std::env::temp_dir().join("vagconv-cli-invalid-rate-wav");
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    let in_path = dir.join("in.wav");
    let out_path = dir.join("out.vag");
    std::fs::write(&in_path, wav_bytes(1, 0, 8, &[0u8; 8])).unwrap();
    let out = run(&["encode", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "invalid rate must exit 4, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    let _ = std::fs::remove_dir_all(&dir);
}

/// A WAV whose rate is 2147483648 (0x80000000): rate * channels * 2 does not
/// fit 32 bits, so the encode refuses it with status 4.
#[test]
fn rate_2147483648_wav_exits_4() {
    let dir = std::env::temp_dir().join("vagconv-cli-rate-2147483648");
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    let in_path = dir.join("in.wav");
    let out_path = dir.join("out.vag");
    // 0x80000000 * 1 channel * 2 = 2^32, does not fit 32 bits.
    std::fs::write(&in_path, wav_bytes(1, 0x8000_0000, 8, &[0u8; 8])).unwrap();
    let out = run(&["encode", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "invalid rate must exit 4, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    let _ = std::fs::remove_dir_all(&dir);
}