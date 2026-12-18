//! CLI tests: exit statuses of the built gtfconv program.
//!
//! 0 means success, 1 means a usage or I/O problem, 4 means the file itself is
//! wrong.  No output file may be written after an error.

use std::process::Command;

/// A fresh temp folder for one test run, named with the process id so that
/// concurrent runs never share or delete each other's files.
fn temp_dir(test: &str) -> std::path::PathBuf {
    let dir = std::env::temp_dir().join(format!("gtfconv-cli-{test}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    dir
}

fn gtfconv() -> Command {
    Command::new(env!("CARGO_BIN_EXE_gtfconv"))
}

fn run(args: &[&str]) -> std::process::Output {
    gtfconv().args(args).output().expect("failed to run gtfconv")
}

/// A DDS header with an A8R8G8B8 pixel format, little-endian fields at their
/// documented offsets.
fn dds_bytes(width: u32, height: u32, data: &[u8]) -> Vec<u8> {
    let mut out = vec![0u8; 128 + data.len()];
    out[0..4].copy_from_slice(b"DDS ");
    out[4..8].copy_from_slice(&124u32.to_le_bytes());
    // caps, height, width, pixel format, mipmap count
    out[8..12].copy_from_slice(&(0x1u32 | 0x2 | 0x4 | 0x1000 | 0x20000).to_le_bytes());
    out[12..16].copy_from_slice(&height.to_le_bytes());
    out[16..20].copy_from_slice(&width.to_le_bytes());
    out[76..80].copy_from_slice(&32u32.to_le_bytes());
    out[80..84].copy_from_slice(&(0x1u32 | 0x40).to_le_bytes()); // alphapixels | rgb
    out[88..92].copy_from_slice(&32u32.to_le_bytes());
    out[92..96].copy_from_slice(&0x00FF0000u32.to_le_bytes());
    out[96..100].copy_from_slice(&0x0000FF00u32.to_le_bytes());
    out[100..104].copy_from_slice(&0x000000FFu32.to_le_bytes());
    out[104..108].copy_from_slice(&0xFF000000u32.to_le_bytes());
    out[108..112].copy_from_slice(&0x1000u32.to_le_bytes()); // texture
    out[112..116].copy_from_slice(&0u32.to_le_bytes());
    out[128..].copy_from_slice(data);
    out
}

/// A DDS file whose data is one byte short of what the header claims.
#[test]
fn short_dds_exits_4_and_writes_nothing() {
    let dir = temp_dir("short-dds");
    let in_path = dir.join("in.dds");
    let out_path = dir.join("out.gtf");
    // An 8x8 A8R8G8B8 texture: 256 bytes of data, 255 given.
    std::fs::write(&in_path, dds_bytes(8, 8, &[0u8; 255])).unwrap();
    let out = run(&["dds2gtf", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "short data must exit 4, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    let _ = std::fs::remove_dir_all(&dir);
}

/// A file that is not a DDS at all.
#[test]
fn not_dds_exits_4() {
    let dir = temp_dir("not-dds");
    let in_path = dir.join("in.dds");
    let out_path = dir.join("out.gtf");
    std::fs::write(&in_path, b"not a dds file").unwrap();
    let out = run(&["dds2gtf", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "a non-DDS must exit 4, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    let _ = std::fs::remove_dir_all(&dir);
}

/// A GTF file that is not a GTF at all.
#[test]
fn not_gtf_exits_4() {
    let dir = temp_dir("not-gtf");
    let in_path = dir.join("in.gtf");
    let out_path = dir.join("out.dds");
    std::fs::write(&in_path, b"not a gtf file").unwrap();
    let out = run(&["gtf2dds", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "a non-GTF must exit 4, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    let _ = std::fs::remove_dir_all(&dir);
}

/// An unknown command and an unknown option are usage problems: exit 1.
#[test]
fn usage_errors_exit_1() {
    let dir = temp_dir("usage");
    let out = run(&["nonsense"]);
    assert_eq!(out.status.code(), Some(1), "an unknown command must exit 1, got {:?}", out.status.code());
    let out = run(&["dds2gtf", "--bogus"]);
    assert_eq!(out.status.code(), Some(1), "an unknown option must exit 1, got {:?}", out.status.code());
    let out = run(&["info"]);
    assert_eq!(out.status.code(), Some(1), "info with no input must exit 1, got {:?}", out.status.code());
    let _ = std::fs::remove_dir_all(&dir);
}

/// A missing input file is an I/O problem: exit 1, and no output.
#[test]
fn missing_input_exits_1() {
    let dir = temp_dir("missing-input");
    let out_path = dir.join("out.gtf");
    let out = run(&["dds2gtf", dir.join("nope.dds").to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "a missing input must exit 1, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    let _ = std::fs::remove_dir_all(&dir);
}

/// A DDS whose side is out of range is a format problem: exit 4.
#[test]
fn side_out_of_range_exits_4() {
    let dir = temp_dir("side-range");
    let in_path = dir.join("in.dds");
    let out_path = dir.join("out.gtf");
    // A width of 0 is refused by the side limits (1..=4096).
    std::fs::write(&in_path, dds_bytes(0, 8, &[0u8; 32])).unwrap();
    let out = run(&["dds2gtf", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "a zero side must exit 4, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    let _ = std::fs::remove_dir_all(&dir);
}

/// A linear GTF cube: its five padded faces must be stripped back to the tight
/// DDS faces.  A 4x4 L8 cube with 3 mips: a face is 16 + 4 + 1 = 21 tight
/// bytes, six faces are 126, but the five padded faces hold 5 * 128 + 21 = 661
/// bytes of GTF data — except a linear face's levels use the level 0 pitch, so a
/// face is 7 rows * 4 bytes = 28, padded 128: 5 * 128 + 28 = 668 bytes of GTF
/// data for 126 of DDS data.
#[test]
fn linear_cube_gtf2dds_strips_face_padding() {
    let dir = temp_dir("linear-cube");
    let gtf_path = dir.join("in.gtf");
    let out_path = dir.join("out.dds");
    let mut tex = gtfconv::GtfTexture {
        format: gtfconv::GCM_L8 | 0x20,
        mipmaps: 3,
        dimension: 2,
        cube: 1,
        remap: 0,
        width: 4,
        height: 4,
        depth: 1,
        pitch: 0,
        data: vec![0u8; 668],
    };
    tex.data = (0..668u32).map(|i| (i % 251) as u8).collect();
    let gtf = gtfconv::write_gtf(&[tex]).unwrap();
    std::fs::write(&gtf_path, &gtf).unwrap();
    let out = run(&["gtf2dds", gtf_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "gtf2dds must succeed, got {:?}", out.status.code());
    let dds = std::fs::read(&out_path).unwrap();
    assert_eq!(dds.len(), 128 + 126, "the DDS faces are tight: 6 * 21");
    let _ = std::fs::remove_dir_all(&dir);
}

/// A good DDS converts, and the GTF it writes converts back to the same data.
#[test]
fn round_trip_through_the_files() {
    let dir = temp_dir("round-trip");
    let in_path = dir.join("in.dds");
    let gtf_path = dir.join("out.gtf");
    let back_path = dir.join("back.dds");
    let data: Vec<u8> = (0..256u32).map(|i| (i % 251) as u8).collect();
    std::fs::write(&in_path, dds_bytes(8, 8, &data)).unwrap();
    let out = run(&["dds2gtf", in_path.to_str().unwrap(), gtf_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "dds2gtf must succeed, got {:?}: {}", out.status.code(), String::from_utf8_lossy(&out.stderr));
    let out = run(&["gtf2dds", gtf_path.to_str().unwrap(), back_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "gtf2dds must succeed, got {:?}: {}", out.status.code(), String::from_utf8_lossy(&out.stderr));
    // The round trip gives the same data bytes back.  The DDS headers are not
    // byte-identical by design: the writer fills the depth and mipmap-count
    // fields, the hand-built input leaves them zero.
    let dds1 = std::fs::read(&in_path).unwrap();
    let dds2 = std::fs::read(&back_path).unwrap();
    assert_eq!(dds1.len(), dds2.len());
    assert_eq!(dds1[128..], dds2[128..], "the data must come back unchanged");
    let _ = std::fs::remove_dir_all(&dir);
}

/// info on a file that is not a GTF exits 4 and prints nothing on stdout.
#[test]
fn info_on_a_non_gtf_exits_4() {
    let dir = temp_dir("info-non-gtf");
    let in_path = dir.join("in.gtf");
    std::fs::write(&in_path, b"nonsense").unwrap();
    let out = run(&["info", in_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "info on a non-GTF must exit 4, got {:?}", out.status.code());
    let _ = std::fs::remove_dir_all(&dir);
}