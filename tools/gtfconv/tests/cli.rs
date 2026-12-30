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

/// Run the converter with the child's file size limit (RLIMIT_FSIZE) set to
/// `blocks` 512-byte blocks and SIGXFSZ ignored, so that the limit makes
/// `write` return EFBIG instead of killing the process: the converter then
/// reports the I/O failure with its own exit status.  The limit and the ignored
/// signal belong to the wrapper shell, which `exec`s the converter, so both are
/// inherited and this test process is unaffected.
#[cfg(unix)]
fn run_with_size_limit(blocks: u32, args: &[&str]) -> std::process::Output {
    let gtfconv = env!("CARGO_BIN_EXE_gtfconv");
    let mut command = String::from("trap '' XFSZ; ulimit -f ");
    command.push_str(&blocks.to_string());
    command.push_str("; exec \"$0\" \"$@\"");
    let mut argv = vec![gtfconv];
    argv.extend(args.iter().copied());
    // $0 is the converter and "$@" its arguments, so nothing is re-quoted here.
    std::process::Command::new("sh")
        .arg("-c")
        .arg(command)
        .args(argv)
        .output()
        .expect("failed to run sh")
}

/// A write that fails partway must leave no partial file behind.  The repro is a
/// file size limit (RLIMIT_FSIZE) that bites inside the write, so with the old
/// plain `std::fs::write` the output path was left holding a partial file.
/// Skipped as root, where uid 0 bypasses the limit and the repro cannot bite.
#[cfg(unix)]
#[test]
fn failed_write_leaves_no_partial_file() {
    if is_root() {
        eprintln!("skipped: running as root, RLIMIT_FSIZE does not apply");
        return;
    }
    let dir = temp_dir("failed-write");
    // A DDS whose GTF output is well above one 512-byte block, so a 1-block
    // limit fails partway: 64x64 A8R8G8B8 is 16384 bytes of data.
    let in_path = dir.join("in.dds");
    std::fs::write(&in_path, dds_bytes(64, 64, &[0u8; 64 * 64 * 4])).unwrap();
    let out_path = dir.join("out.gtf");
    let out = run_with_size_limit(1, &["dds2gtf", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "a failed write must exit 1, got {:?}", out.status.code());
    // No output file, and no temporary either: only the input remains.  This is
    // the assertion the old code fails — it wrote the partial file straight to
    // <out>, so <out> itself was the leftover.
    let entries: Vec<_> = std::fs::read_dir(&dir).unwrap().filter_map(|e| e.ok()).collect();
    assert_eq!(entries.len(), 1, "only the input may remain: {:?}", entries);
    let _ = std::fs::remove_dir_all(&dir);
}

/// A failure that leaves an existing output untouched: the output path already
/// holds a good file, the write to it fails, and the file must still hold its
/// original bytes afterwards.  With the old code the output was created with
/// `std::fs::write`, which truncates before it writes, so the original bytes
/// were gone.  Skipped as root.
#[cfg(unix)]
#[test]
fn failed_write_keeps_an_existing_output() {
    if is_root() {
        eprintln!("skipped: running as root, RLIMIT_FSIZE does not apply");
        return;
    }
    let dir = temp_dir("failed-write-keeps");
    let in_path = dir.join("in.dds");
    std::fs::write(&in_path, dds_bytes(64, 64, &[0u8; 64 * 64 * 4])).unwrap();
    let out_path = dir.join("out.gtf");
    // Known bytes, more than one 512-byte block, so the limit bites.
    let original: Vec<u8> = (0..1024u32).map(|i| (i % 251) as u8).collect();
    std::fs::write(&out_path, &original).unwrap();
    let out = run_with_size_limit(1, &["dds2gtf", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "a failed write must exit 1, got {:?}", out.status.code());
    let after = std::fs::read(&out_path).unwrap_or_default();
    assert_eq!(after, original, "a failed write must leave the existing output unchanged");
    let entries: Vec<_> = std::fs::read_dir(&dir).unwrap().filter_map(|e| e.ok()).collect();
    assert_eq!(entries.len(), 2, "no temporary may be left behind: {:?}", entries);
    let _ = std::fs::remove_dir_all(&dir);
}

/// An output path that cannot be created at all — its parent is a file, not a
/// directory — is refused with the I/O status, and nothing is created on the way.
/// This needs no privilege, so it runs everywhere.
#[test]
fn output_path_under_a_file_is_refused() {
    let dir = temp_dir("output-under-file");
    let in_path = dir.join("in.dds");
    std::fs::write(&in_path, dds_bytes(8, 8, &[0u8; 8 * 8 * 4])).unwrap();
    // A plain file standing where a directory would have to be.
    let blocker = dir.join("not-a-directory");
    std::fs::write(&blocker, b"").unwrap();
    let out_path = blocker.join("out.gtf");
    let out = run(&["dds2gtf", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "an uncreatable output must exit 1, got {:?}", out.status.code());
    // The only entry in the folder is still the blocker file.
    let entries: Vec<_> = std::fs::read_dir(&dir).unwrap().filter_map(|e| e.ok()).collect();
    assert_eq!(entries.len(), 2, "nothing may be created: {:?}", entries);
    assert!(!out_path.exists(), "no output file may be written");
    let _ = std::fs::remove_dir_all(&dir);
}

#[cfg(unix)]
fn is_root() -> bool {
    // geteuid() == 0 without a libc dependency: a root-only path opens only
    // for root.
    std::fs::File::open("/etc/shadow").is_ok()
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

/// A volume DDS with a side above 512 is refused: every side of a volume is
/// capped at 512, while a 2D texture's sides go to 4096.  The refusal happens
/// before any conversion, so no output file appears.
#[test]
fn volume_side_above_512_exits_4() {
    let dir = temp_dir("volume-range");
    let in_path = dir.join("in.dds");
    let out_path = dir.join("out.gtf");
    // 513x1x2: the width is a volume side too, so it is refused.
    let mut bytes = dds_bytes(513, 1, &[0u8; 513 * 2 * 4]);
    bytes[24..28].copy_from_slice(&2u32.to_le_bytes()); // depth
    bytes[112..116].copy_from_slice(&(0x200000u32).to_le_bytes()); // caps2: volume
    std::fs::write(&in_path, &bytes).unwrap();
    let out = run(&["dds2gtf", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "a 513-wide volume side must exit 4, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    // 512x512x2 is the boundary and converts.
    let mut bytes = dds_bytes(512, 512, &[0u8; 512 * 512 * 2 * 4]);
    bytes[24..28].copy_from_slice(&2u32.to_le_bytes());
    bytes[112..116].copy_from_slice(&(0x200000u32).to_le_bytes());
    std::fs::write(&in_path, &bytes).unwrap();
    let out = run(&["dds2gtf", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "a 512x512x2 volume must convert, got {:?}", out.status.code());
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

/// A DDS that claims to be both a cube and a volume is refused, and not for a
/// reason that hides the contradiction.  This is the reported case: a 2x2x2 L8
/// cube with the cube, six-faces and volume flags, --linear.  On 4e636629 the
/// linear run exits 0 and writes 896 bytes; the flags guard runs before any data
/// length is checked, so the file is now refused with the contradiction named,
/// with --linear as well as with the default layout.
#[test]
fn cube_and_volume_ddos_exits_4() {
    let dir = temp_dir("cube-volume-dds");
    let in_path = dir.join("in.dds");
    let out_path = dir.join("out.gtf");
    // A 2x2x2 L8 cube: six faces of 2x2x2 bytes is 48, the payload the old code
    // accepted with --linear.  Anything shorter is refused as short data, which
    // would hide the contradiction, so the payload has to be the real one.
    let mut bytes = dds_bytes(2, 2, &[0u8; 48]);
    bytes[24..28].copy_from_slice(&2u32.to_le_bytes()); // depth
    // L8: luminance, 8 bits, R mask 0xFF, no fourCC.
    bytes[80..84].copy_from_slice(&0x20000u32.to_le_bytes()); // DDS_LUMINANCE
    bytes[84..88].copy_from_slice(&0u32.to_le_bytes());
    bytes[88..92].copy_from_slice(&8u32.to_le_bytes());
    bytes[92..96].copy_from_slice(&0xFFu32.to_le_bytes());
    bytes[96..100].copy_from_slice(&0u32.to_le_bytes());
    bytes[100..104].copy_from_slice(&0u32.to_le_bytes());
    bytes[104..108].copy_from_slice(&0u32.to_le_bytes());
    bytes[112..116].copy_from_slice(&(0x200u32 | 0xFC00 | 0x200000).to_le_bytes()); // cube | six faces | volume
    std::fs::write(&in_path, &bytes).unwrap();
    for args in [
        vec!["dds2gtf", in_path.to_str().unwrap(), out_path.to_str().unwrap()],
        vec!["dds2gtf", "--linear", in_path.to_str().unwrap(), out_path.to_str().unwrap()],
    ] {
        let out = run(&args);
        assert_eq!(out.status.code(), Some(4), "{args:?} must exit 4, got {:?}", out.status.code());
        assert!(!out_path.exists(), "no output file may be written after an error");
        let err = String::from_utf8_lossy(&out.stderr);
        assert!(err.contains("a texture cannot be a cube and a volume at once"), "the error must name the contradiction: {err}");
    }
    let _ = std::fs::remove_dir_all(&dir);
}

/// A GTF whose volume sides are above 512 is refused on the way in too: the
/// table is checked before any conversion, so the command exits 4 and writes no
/// output.
#[test]
fn gtf_volume_side_above_512_exits_4() {
    let dir = temp_dir("gtf-volume-range");
    let gtf_path = dir.join("in.gtf");
    let out_path = dir.join("out.dds");
    // A LINEAR layout, so the power-of-two guard on a swizzled texture cannot
    // hide the side limit: 513 is not a power of two, and only the side limit
    // can refuse this file.
    let tex = gtfconv::GtfTexture {
        format: gtfconv::GCM_A8R8G8B8 | 0x20,
        mipmaps: 1,
        dimension: 3,
        cube: 0,
        remap: 0,
        width: 513,
        height: 1,
        depth: 2,
        pitch: 513 * 4,
        data: std::borrow::Cow::Owned(vec![0u8; 513 * 2 * 4]),
    };
    std::fs::write(&gtf_path, gtfconv::write_gtf(&[tex]).unwrap()).unwrap();
    let out = run(&["gtf2dds", gtf_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "a 513-wide GTF volume side must exit 4, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    let err = String::from_utf8_lossy(&out.stderr);
    assert!(err.contains("out of range"), "the error must be the side limit, not the swizzle: {err}");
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
        data: std::borrow::Cow::Owned(vec![0u8; 668]),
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

/// A GTF whose table entry claims offset 0: the header bytes would be read as
/// texels.  The whole table must be validated before anything is copied, so the
/// file is refused and no output is written.  The entry is a 4x4 L8 with a depth
/// of 1, so the only thing wrong with it is the offset.
#[test]
fn gtf_entry_offset_zero_exits_4() {
    let dir = temp_dir("offset-zero");
    let in_path = dir.join("in.gtf");
    let out_path = dir.join("out.dds");
    let mut gtf = vec![0u8; 12 + 36];
    gtf[0..4].copy_from_slice(&0x02020000u32.to_be_bytes());
    gtf[8..12].copy_from_slice(&1u32.to_be_bytes());
    // Entry: id=0, offset=0 (refused), size=16, format L8, 1 mip, dim 2, cube 0.
    gtf[12 + 4..12 + 8].copy_from_slice(&0u32.to_be_bytes());
    gtf[12 + 8..12 + 12].copy_from_slice(&16u32.to_be_bytes());
    gtf[12 + 12] = gtfconv::GCM_L8;
    gtf[12 + 13] = 1;
    gtf[12 + 14] = 2;
    gtf[12 + 15] = 0;
    gtf[12 + 20..12 + 22].copy_from_slice(&4u16.to_be_bytes());
    gtf[12 + 22..12 + 24].copy_from_slice(&4u16.to_be_bytes());
    gtf[12 + 24..12 + 26].copy_from_slice(&1u16.to_be_bytes());
    std::fs::write(&in_path, &gtf).unwrap();
    let out = run(&["gtf2dds", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "an entry at offset 0 must exit 4, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    let _ = std::fs::remove_dir_all(&dir);
}

/// Two table entries sharing one offset: the second must not pass because the
/// first one's data happens to fit.  Both entries are 4x4 L8 with a depth of 1,
/// so the only thing wrong with the file is the overlap.
#[test]
fn gtf_overlapping_entries_exit_4() {
    let dir = temp_dir("overlap");
    let in_path = dir.join("in.gtf");
    let out_path = dir.join("out.dds");
    let mut gtf = vec![0u8; 128 + 128];
    gtf[0..4].copy_from_slice(&0x02020000u32.to_be_bytes());
    gtf[8..12].copy_from_slice(&2u32.to_be_bytes());
    for (i, off) in [128u32, 128u32].iter().enumerate() {
        let base = 12 + 36 * i;
        gtf[base..base + 4].copy_from_slice(&(i as u32).to_be_bytes());
        gtf[base + 4..base + 8].copy_from_slice(&off.to_be_bytes());
        gtf[base + 8..base + 12].copy_from_slice(&16u32.to_be_bytes());
        gtf[base + 12] = gtfconv::GCM_L8;
        gtf[base + 13] = 1;
        gtf[base + 14] = 2;
        gtf[base + 15] = 0;
        gtf[base + 20..base + 22].copy_from_slice(&4u16.to_be_bytes());
        gtf[base + 22..base + 24].copy_from_slice(&4u16.to_be_bytes());
        gtf[base + 24..base + 26].copy_from_slice(&1u16.to_be_bytes());
    }
    std::fs::write(&in_path, &gtf).unwrap();
    let out = run(&["gtf2dds", "--texture", "1", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "overlapping entries must exit 4, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    let _ = std::fs::remove_dir_all(&dir);
}

/// A 3x4 swizzled L8 texture: a side that is not a power of two cannot be
/// swizzled, because the Morton index of a 3-wide plane runs past the end of the
/// data.  It is refused before any Morton index, whatever the payload: with 12
/// bytes the old code panicked on the slice (exit 101), and with the full 12
/// bytes it now refuses with the format status.
#[test]
fn gtf_non_pow2_swizzled_exits_4() {
    let dir = temp_dir("short-swizzled");
    let in_path = dir.join("in.gtf");
    let out_path = dir.join("out.dds");
    let mut gtf = vec![0u8; 128 + 128];
    gtf[0..4].copy_from_slice(&0x02020000u32.to_be_bytes());
    gtf[8..12].copy_from_slice(&1u32.to_be_bytes());
    let base = 12;
    gtf[base..base + 4].copy_from_slice(&0u32.to_be_bytes());
    gtf[base + 4..base + 8].copy_from_slice(&128u32.to_be_bytes());
    // 12 bytes is exactly what a 3x4 L8 texture holds: one level of 12 texels.
    gtf[base + 8..base + 12].copy_from_slice(&12u32.to_be_bytes());
    gtf[base + 12] = gtfconv::GCM_L8;
    gtf[base + 13] = 1;
    gtf[base + 14] = 2;
    gtf[base + 15] = 0;
    gtf[base + 20..base + 22].copy_from_slice(&3u16.to_be_bytes());
    gtf[base + 22..base + 24].copy_from_slice(&4u16.to_be_bytes());
    gtf[base + 24..base + 26].copy_from_slice(&1u16.to_be_bytes());
    std::fs::write(&in_path, &gtf).unwrap();
    let out = run(&["gtf2dds", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "a 3x4 swizzled texture must exit 4, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    // The message says why, not merely that the file is bad.
    let err = String::from_utf8_lossy(&out.stderr);
    assert!(err.contains("power of two") || err.contains("swizzl"), "the error must say why: {err}");
    let _ = std::fs::remove_dir_all(&dir);
}

/// A GTF whose entry claims dimension 9, or 0 mipmaps with 0 bytes of data, or
/// 4 mipmaps with 22 bytes: each is refused before any shift or Morton index.
/// Every entry carries a depth of 1, so the depth is never what refuses them.
#[test]
fn gtf_bad_dimension_mips_exits_4() {
    let dir = temp_dir("bad-dim-mips");
    let in_path = dir.join("in.gtf");
    let out_path = dir.join("out.dds");
    // Dimension 9.
    let mut gtf = vec![0u8; 128 + 128];
    gtf[0..4].copy_from_slice(&0x02020000u32.to_be_bytes());
    gtf[8..12].copy_from_slice(&1u32.to_be_bytes());
    let base = 12;
    gtf[base + 4..base + 8].copy_from_slice(&128u32.to_be_bytes());
    gtf[base + 8..base + 12].copy_from_slice(&16u32.to_be_bytes());
    gtf[base + 12] = gtfconv::GCM_L8;
    gtf[base + 13] = 1;
    gtf[base + 14] = 9;
    gtf[base + 20..base + 22].copy_from_slice(&4u16.to_be_bytes());
    gtf[base + 22..base + 24].copy_from_slice(&4u16.to_be_bytes());
    gtf[base + 24..base + 26].copy_from_slice(&1u16.to_be_bytes());
    std::fs::write(&in_path, &gtf).unwrap();
    let out = run(&["gtf2dds", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "dimension 9 must exit 4, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    // 0 mipmaps with 0 bytes.
    let mut gtf = vec![0u8; 128];
    gtf[0..4].copy_from_slice(&0x02020000u32.to_be_bytes());
    gtf[8..12].copy_from_slice(&1u32.to_be_bytes());
    gtf[base + 4..base + 8].copy_from_slice(&128u32.to_be_bytes());
    gtf[base + 8..base + 12].copy_from_slice(&0u32.to_be_bytes());
    gtf[base + 12] = gtfconv::GCM_L8;
    gtf[base + 13] = 0;
    gtf[base + 14] = 2;
    gtf[base + 20..base + 22].copy_from_slice(&4u16.to_be_bytes());
    gtf[base + 22..base + 24].copy_from_slice(&4u16.to_be_bytes());
    gtf[base + 24..base + 26].copy_from_slice(&1u16.to_be_bytes());
    std::fs::write(&in_path, &gtf).unwrap();
    let out = run(&["gtf2dds", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "0 mipmaps with 0 bytes must exit 4, got {:?}", out.status.code());
    // 4 mipmaps with the 22 bytes they would take (16 + 4 + 1 + 1): more levels
    // than max_levels(4) = 3.  With fewer bytes the file is refused as short
    // first, and the level cap is never reached.
    let mut gtf = vec![0u8; 128 + 128];
    gtf[0..4].copy_from_slice(&0x02020000u32.to_be_bytes());
    gtf[8..12].copy_from_slice(&1u32.to_be_bytes());
    gtf[base + 4..base + 8].copy_from_slice(&128u32.to_be_bytes());
    gtf[base + 8..base + 12].copy_from_slice(&22u32.to_be_bytes());
    gtf[base + 12] = gtfconv::GCM_L8;
    gtf[base + 13] = 4;
    gtf[base + 14] = 2;
    gtf[base + 20..base + 22].copy_from_slice(&4u16.to_be_bytes());
    gtf[base + 22..base + 24].copy_from_slice(&4u16.to_be_bytes());
    gtf[base + 24..base + 26].copy_from_slice(&1u16.to_be_bytes());
    std::fs::write(&in_path, &gtf).unwrap();
    let out = run(&["gtf2dds", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "4 mipmaps with 22 bytes must exit 4, got {:?}", out.status.code());
    let stderr = String::from_utf8_lossy(&out.stderr);
    assert!(stderr.contains("mipmap count 4 is out of range"), "refused for another reason: {stderr}");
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

/// --version and -v print the version line on stdout and exit 0, as every
/// shipped tool must (the CI version step calls each with --version).
#[test]
fn version_flags_exit_0() {
    for flag in ["--version", "-v", "version"] {
        let out = run(&[flag]);
        assert_eq!(out.status.code(), Some(0), "{flag} must exit 0, got {:?}", out.status.code());
        let stdout = String::from_utf8_lossy(&out.stdout);
        assert!(stdout.starts_with("gtfconv: version "), "{flag} printed: {stdout}");
    }
}

/// -h and --help print the version line and usage on stdout and exit 0, as
/// every other shipped tool does.
#[test]
fn help_flags_exit_0_on_stdout() {
    for flag in ["-h", "--help"] {
        let out = run(&[flag]);
        assert_eq!(out.status.code(), Some(0), "{flag} must exit 0, got {:?}", out.status.code());
        let stdout = String::from_utf8_lossy(&out.stdout);
        assert!(stdout.contains("Usage:"), "{flag} stdout has no Usage:: {stdout}");
        assert!(stdout.contains("gtfconv: version "), "{flag} stdout has no version line: {stdout}");
        let stderr = String::from_utf8_lossy(&out.stderr);
        assert!(stderr.is_empty(), "{flag} wrote to stderr: {stderr}");
    }
}

/// No argument at all prints the usage on stderr and exits 1.
#[test]
fn no_argument_exits_1_on_stderr() {
    let out = run(&[]);
    assert_eq!(out.status.code(), Some(1), "no argument must exit 1, got {:?}", out.status.code());
    let stdout = String::from_utf8_lossy(&out.stdout);
    assert!(stdout.is_empty(), "no argument wrote to stdout: {stdout}");
    let stderr = String::from_utf8_lossy(&out.stderr);
    assert!(stderr.contains("Usage:"), "no argument stderr has no Usage:: {stderr}");
}

/// -h and --help print the same bytes.
#[test]
fn help_flags_print_the_same_bytes() {
    let h = run(&["-h"]);
    let help = run(&["--help"]);
    assert_eq!(h.stdout, help.stdout, "-h and --help printed different bytes");
    assert_eq!(h.status.code(), help.status.code());
}
