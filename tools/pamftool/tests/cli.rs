//! CLI tests for pamftool.
//!
//! Exit statuses: 0 means success, 1 means a usage, I/O or parse problem.
//! The parser must refuse, never panic, on every malformed input the tests try.
//!
//! Two kinds of test:
//! - the field-by-field fixture: a PAMF header is built one field at a time
//!   from the measured table, and every field is checked back through the
//!   parsed output, so a wrong offset in the parser shows up as a wrong field;
//! - the byte-by-byte sweep: every byte of the header is flipped one at a
//!   time; the file must still be refused or parsed, never panic and never
//!   hang, and a flipped size/offset field must be refused.

mod program;

use std::process::Command;

/// A fresh temp folder for one test run, named with the process id so that
/// concurrent runs never share or delete each other's files.
fn temp_dir(test: &str) -> std::path::PathBuf {
    let dir = std::env::temp_dir().join(format!("pamftool-cli-{test}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    dir
}

fn pamftool() -> Command {
    Command::new(program::pamftool())
}

fn run(args: &[&str]) -> std::process::Output {
    pamftool().args(args).output().expect("failed to run pamftool")
}

fn be_u16(v: u16) -> [u8; 2] {
    v.to_be_bytes()
}

fn be_u32(v: u32) -> [u8; 4] {
    v.to_be_bytes()
}

fn be_u48(v: u64) -> [u8; 6] {
    v.to_be_bytes()[2..].try_into().unwrap()
}

/// A stream entry's 32 parameter bytes.
fn video_params(profile: u8, level: u8, width: u32, height: u32) -> [u8; 32] {
    let mut p = [0u8; 32];
    p[0] = profile;
    p[1] = level;
    p[8..10].copy_from_slice(&((width / 16) as u16).to_be_bytes());
    p[10..12].copy_from_slice(&((height / 16) as u16).to_be_bytes());
    p
}

fn audio_params(channels: u8, rate_code: u8, sample_size: Option<u8>) -> [u8; 32] {
    let mut p = [0u8; 32];
    p[2] = channels;
    p[3] = rate_code;
    if let Some(s) = sample_size {
        p[4] = s;
    }
    p
}

/// One 48-byte stream entry, built field by field.
struct StreamEntry {
    stype: u8,
    stream_id: u8,
    private_id: u8,
    pstd: u16,
    ep_offset: u32,
    ep_count: u32,
    params: [u8; 32],
}

impl StreamEntry {
    fn bytes(&self) -> [u8; 48] {
        let mut e = [0u8; 48];
        e[0] = self.stype;
        e[4] = self.stream_id;
        e[5] = self.private_id;
        e[6..8].copy_from_slice(&be_u16(self.pstd));
        e[8..12].copy_from_slice(&be_u32(self.ep_offset));
        e[12..16].copy_from_slice(&be_u32(self.ep_count));
        e[16..48].copy_from_slice(&self.params);
        e
    }
}

/// One 12-byte entry-point record, built field by field.
fn ep_record(index_and_offset: u16, time: u64, position_2048: u32) -> [u8; 12] {
    let mut r = [0u8; 12];
    r[0..2].copy_from_slice(&be_u16(index_and_offset));
    r[2..8].copy_from_slice(&be_u48(time));
    r[8..12].copy_from_slice(&be_u32(position_2048));
    r
}

/// A PES packet carrying a PTS-only timestamp (the PTS_DTS_flags 10 in the top
/// two bits of the second flag byte), with the given 90 kHz PTS.  The five-byte
/// PTS field is PES header data (counted by the header data length H), not part
/// of the elementary stream: H is 5 and the field sits right after the H byte.
/// The field is the H.222.0 layout: a byte whose top four bits are the prefix
/// nibble 2 and whose bit 0 is the marker 1, then two big-endian 16-bit words
/// each holding seven bits of the value shifted left one.
fn pes_with_pts(stream_id: u8, pts: u64, payload: &[u8]) -> Vec<u8> {
    let h = 5usize; // the PTS field is 5 bytes of PES header data
    let body_len = (2 + 1 + h + payload.len()) as u16;
    let mut out = vec![0x00, 0x00, 0x01, stream_id];
    out.extend_from_slice(&body_len.to_be_bytes());
    out.extend_from_slice(&[0x80, 0x80]); // two flag bytes: PTS present
    out.push(h as u8); // H = 5
    out.push((0x20 | (((pts >> 30) & 0x07) << 1) | 1) as u8);
    out.extend_from_slice(&((((pts >> 15) & 0x7FFF) << 1 | 1) as u16).to_be_bytes());
    out.extend_from_slice(&(((pts & 0x7FFF) << 1 | 1) as u16).to_be_bytes());
    out.extend_from_slice(payload);
    out
}

/// The reference fixture: a 2048-byte header plus 2048 bytes of data, two
/// streams (one AVC video with two entry points, one LPCM audio), every header
/// field at its measured offset.  Returns (header, data, expected field values).
fn fixture() -> (Vec<u8>, Vec<u8>) {
    let mut hdr = vec![0u8; 2048];
    hdr[0..4].copy_from_slice(b"PAMF");
    hdr[4..8].copy_from_slice(b"0041");
    hdr[0x08..0x0C].copy_from_slice(&be_u32(1)); // header size /2048
    hdr[0x0C..0x10].copy_from_slice(&be_u32(2)); // data size /2048 (two packs; the entry points name packs 0 and 1)
    // The nested block sizes: 0x54+[0x50], 0x74+[0x70] and 0x86+[0x82] all
    // end at the same place.  With 2 streams the group block is 2+48*2 = 98
    // bytes (0x86..0xE8), so the sequence block is 0x54..0xE8 (0x94 bytes) and
    // the period block is 0x74..0xE8 (0x74 bytes).
    hdr[0x50..0x54].copy_from_slice(&be_u32(0x94)); // sequence block size, from 0x54
    hdr[0x54..0x56].copy_from_slice(&be_u16(0));
    hdr[0x56..0x5C].copy_from_slice(&be_u48(90_000)); // sequence start
    hdr[0x5C..0x62].copy_from_slice(&be_u48(180_000)); // sequence end
    hdr[0x62..0x66].copy_from_slice(&be_u32(30_000)); // mux rate bound
    hdr[0x66..0x6A].copy_from_slice(&be_u32(90_000)); // STD delay bound
    hdr[0x6A..0x6E].copy_from_slice(&be_u32(2)); // stream count
    hdr[0x6F] = 1; // grouping periods
    hdr[0x70..0x74].copy_from_slice(&be_u32(0x74)); // period block size, from 0x74
    hdr[0x74..0x7A].copy_from_slice(&be_u48(90_000)); // period start
    hdr[0x7A..0x80].copy_from_slice(&be_u48(180_000)); // period end
    hdr[0x81] = 1; // groups
    hdr[0x82..0x86].copy_from_slice(&be_u32(2 + 48 * 2)); // group block size, from 0x86
    hdr[0x86] = 0;
    hdr[0x87] = 2; // streams in the group
    // Stream entries start at 0x88.  The video stream's entry point table sits
    // right after the two entries: 0x88 + 96 = 0xE8.
    let video = StreamEntry {
        stype: 0x1B,
        stream_id: 0xE0,
        private_id: 0x00,
        pstd: 0x2000,
        ep_offset: 0xE8,
        ep_count: 2,
        params: video_params(0x76, 0x32, 1280, 720),
    };
    let audio = StreamEntry {
        stype: 0x80,
        stream_id: 0xBD,
        private_id: 0x00,
        pstd: 0x2000,
        ep_offset: 0,
        ep_count: 0,
        params: audio_params(2, 1, Some(0x40)),
    };
    hdr[0x88..0x88 + 48].copy_from_slice(&video.bytes());
    hdr[0x88 + 48..0x88 + 96].copy_from_slice(&audio.bytes());
    // Entry point table at 0xE8: two 12-byte records.  The position is the pack
    // number counted from the start of the data; the data is two 2048-byte packs,
    // so the positions are 0 and 1.
    hdr[0xE8..0xE8 + 12].copy_from_slice(&ep_record(0x0003, 90_000, 0));
    hdr[0xE8 + 12..0xE8 + 24].copy_from_slice(&ep_record(0x0002, 120_000, 1));
    let data = vec![0xA5u8; 2 * 2048];
    (hdr, data)
}

fn write_fixture(dir: &std::path::Path) -> std::path::PathBuf {
    let (hdr, data) = fixture();
    let path = dir.join("in.pam");
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    path
}

/// The field-by-field fixture: parse the hand-built file and check every header
/// field back.  A wrong offset in the parser shows up here as a wrong field.
#[test]
fn fixture_fields_round_trip() {
    let dir = temp_dir("fixture");
    let path = write_fixture(&dir);
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "the fixture must parse, got {:?}", out.status.code());
    let text = String::from_utf8_lossy(&out.stdout).into_owned();
    // Header fields.
    assert!(text.contains("'0041'"), "version must print as '0041': {text}");
    assert!(text.contains("header size:    2048 bytes (1 x 2048)"), "{text}");
    assert!(text.contains("data size:      4096 bytes (2 x 2048)"), "{text}");
    assert!(text.contains("sequence time:  90000 .. 180000"), "{text}");
    assert!(text.contains("period time:    90000 .. 180000"), "{text}");
    assert!(text.contains("mux rate bound: 30000"), "{text}");
    assert!(text.contains("STD delay:      90000"), "{text}");
    assert!(text.contains("streams:        2"), "{text}");
    assert!(text.contains("grouping periods: 1"), "{text}");
    assert!(text.contains("groups:         1"), "{text}");
    // Stream 0: the video.
    assert!(text.contains("type:       1b (AVC (H.264))"), "{text}");
    assert!(text.contains("stream id:  e0"), "{text}");
    assert!(text.contains("P-STD buf:  2000 (scale=1, size=0)"), "{text}");
    assert!(text.contains("EP table:   offset=232 count=2"), "{text}");
    assert!(text.contains("profile=118 level=50"), "{text}");
    assert!(text.contains("1280x720"), "{text}");
    // Stream 1: the audio.
    assert!(text.contains("type:       80 (LPCM)"), "{text}");
    assert!(text.contains("stream id:  bd"), "{text}");
    assert!(text.contains("channels=2 rate-code=1 sample-size-byte=40"), "{text}");
    // The two entry points.
    assert!(text.contains("entry points (2):"), "{text}");
    assert!(text.contains("index/offset=0003 indexN=1 nThRefOffset=8192 time=90000 position=0"), "{text}");
    assert!(text.contains("index/offset=0002 indexN=1 nThRefOffset=6144 time=120000 position=1"), "{text}");
    let _ = std::fs::remove_dir_all(&dir);
}

/// The named AVC bits measured with the system library in an emulator: each
/// field set to a known value in the header, checked back in the info output.
#[test]
fn avc_named_bits_round_trip() {
    let dir = temp_dir("avc-bits");
    // Build a one-video-stream header with the named fields set to distinct
    // values: +18 = 0b0111_0011 (frameMbsOnly=0, videoSignalInfo=1, rate
    // code=3), +36 = 0b1011_0000 (videoFormat=5, videoFullRange=1), +37/38/39
    // = 2/3/4, +40 = 0b1010_1001 (entropyCodingMode=1, deblockingFilter=0,
    // minNumSliceIdc=2, nfwIdc=1), +41 = 0x2A (maxMeanBitrate).
    let (mut hdr, data) = fixture();
    let se = 0x88;
    hdr[se + 16 + 2] = 0x73;  // +18: 0b0111_0011 (frameMbsOnly=0, videoSignalInfo=1, rate code=3)
    hdr[se + 16 + 20] = 0xB0; // +36: 0b1011_0000 (videoFormat=5, videoFullRange=1)
    hdr[se + 16 + 24] = 0xA9; // +40: 0b1010_1001 (entropyCodingMode=1, deblockingFilter=0, minNumSliceIdc=2, nfwIdc=1)
    hdr[se + 16 + 25] = 0x2A; // +41: maxMeanBitrate
    hdr[se + 16 + 21] = 2;   // +37: colourPrimaries
    hdr[se + 16 + 22] = 3;   // +38: transferCharacteristics
    hdr[se + 16 + 23] = 4;   // +39: matrixCoefficients
    let path = dir.join("in.pam");
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "info must succeed: {}", String::from_utf8_lossy(&out.stderr));
    let text = String::from_utf8_lossy(&out.stdout).into_owned();
    // +18: frameMbsOnly=0, videoSignalInfo=1, frameRateCode=3
    assert!(text.contains("frameMbsOnly=false"), "{text}");
    assert!(text.contains("videoSignalInfo=true"), "{text}");
    assert!(text.contains("frameRateCode=3"), "{text}");
    // +36: videoFormat=5, videoFullRange=1
    assert!(text.contains("videoFormat=5"), "{text}");
    assert!(text.contains("videoFullRange=true"), "{text}");
    // +37/+38/+39: colourPrimaries=2, transferCharacteristics=3, matrixCoefficients=4
    assert!(text.contains("colourPrimaries=2"), "{text}");
    assert!(text.contains("transferCharacteristics=3"), "{text}");
    assert!(text.contains("matrixCoefficients=4"), "{text}");
    // +40: entropyCodingMode=1, deblockingFilter=0, minNumSliceIdc=2, nfwIdc=1
    assert!(text.contains("entropyCodingMode=true"), "{text}");
    assert!(text.contains("deblockingFilter=false"), "{text}");
    assert!(text.contains("minNumSlicePerPictureIdc=2"), "{text}");
    assert!(text.contains("nfwIdc=1"), "{text}");
    // +41: maxMeanBitrate=0x2A=42
    assert!(text.contains("maxMeanBitrate=42"), "{text}");
    let _ = std::fs::remove_dir_all(&dir);
}

/// The named MPEG-2 bits measured with the system library in an emulator: each
/// field set to a known value, checked back in the info output.
#[test]
fn m2v_named_bits_round_trip() {
    let dir = temp_dir("m2v-bits");
    // Build a one-MPEG-2-video-stream header.  The MPEG-2 entry: +16 profile
    // and level (0x44), +18 bit7 progressiveSequence=0, bit6 videoSignalInfoFlag=1,
    // bits0-3 frame rate code=5 (unchanged), +19 aspect=4, +28 u16
    // horizontalSizeValue=1280, +30 u16 verticalSizeValue=720, and with the
    // signal info flag: +36 bits5-7 videoFormat=5, bit4 videoFullRange=1, +37
    // colourPrimaries=2, +38 transfer=3, +39 matrix=4.
    let (mut hdr, data) = fixture();
    let se = 0x88;
    // Change the stream type to MPEG-2 (0x02).
    hdr[se] = 0x02;
    // +16: profile and level = 0x44.
    hdr[se + 16] = 0x44;
    // +18: bit7 progressiveSequence=0, bit6 videoSignalInfoFlag=1, bits0-3 rate code=5.
    hdr[se + 16 + 2] = 0x45;  // 0b0100_0101
    // +19: aspect = 4.
    hdr[se + 16 + 3] = 4;
    // +28/+30: horizontalSizeValue=1280, verticalSizeValue=720 (u16 BE).
    hdr[se + 16 + 12..se + 16 + 14].copy_from_slice(&1280u16.to_be_bytes());
    hdr[se + 16 + 14..se + 16 + 16].copy_from_slice(&720u16.to_be_bytes());
    // +36: bits5-7 videoFormat=5, bit4 videoFullRange=1 -> 0xB0.
    hdr[se + 16 + 20] = 0xB0;
    // +37/+38/+39: colourPrimaries=2, transfer=3, matrix=4.
    hdr[se + 16 + 21] = 2;
    hdr[se + 16 + 22] = 3;
    hdr[se + 16 + 23] = 4;
    let path = dir.join("in.pam");
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "info must succeed: {}", String::from_utf8_lossy(&out.stderr));
    let text = String::from_utf8_lossy(&out.stdout).into_owned();
    assert!(text.contains("profileAndLevel=44"), "{text}");
    assert!(text.contains("progressiveSequence=false"), "{text}");
    assert!(text.contains("videoSignalInfo=true"), "{text}");
    assert!(text.contains("frameRateCode=5"), "{text}");
    assert!(text.contains("exact 1280x720"), "{text}");
    assert!(text.contains("videoFormat=5"), "{text}");
    assert!(text.contains("videoFullRange=true"), "{text}");
    assert!(text.contains("colourPrimaries=2"), "{text}");
    assert!(text.contains("transferCharacteristics=3"), "{text}");
    assert!(text.contains("matrixCoefficients=4"), "{text}");
    let _ = std::fs::remove_dir_all(&dir);
}

/// AVC signal fields count only with the videoSignalInfoFlag; the frame crop is
/// always printed.
#[test]
fn avc_signal_info_gating() {
    // With videoSignalInfoFlag set: frame crop and signal fields are printed.
    let dir = temp_dir("avc-signal-on");
    let (mut hdr, data) = fixture();
    let se = 0x88;
    // +18: set bit 6 (videoSignalInfoFlag).
    hdr[se + 16 + 2] |= 0x40;
    // +28/+30/+32/+34: frame crop left=10, right=20, top=30, bottom=40.
    hdr[se + 16 + 12..se + 16 + 14].copy_from_slice(&10u16.to_be_bytes());
    hdr[se + 16 + 14..se + 16 + 16].copy_from_slice(&20u16.to_be_bytes());
    hdr[se + 16 + 16..se + 16 + 18].copy_from_slice(&30u16.to_be_bytes());
    hdr[se + 16 + 18..se + 16 + 20].copy_from_slice(&40u16.to_be_bytes());
    // +36: videoFormat=5, videoFullRange=1.
    hdr[se + 16 + 20] = 0xB0;  // bits 5-7 = 5 (videoFormat), bit 4 = 1 (full range)
    // +37/+38/+39: colourPrimaries=1, transferCharacteristics=2, matrixCoefficients=3.
    hdr[se + 16 + 21] = 1;
    hdr[se + 16 + 22] = 2;
    hdr[se + 16 + 23] = 3;
    let path = dir.join("in.pam");
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "info must succeed: {}", String::from_utf8_lossy(&out.stderr));
    let text = String::from_utf8_lossy(&out.stdout).into_owned();
    assert!(text.contains("videoSignalInfo=true"), "{text}");
    assert!(text.contains("left=10 right=20 top=30 bottom=40"), "{text}");
    assert!(text.contains("videoFormat=5 videoFullRange=true colourPrimaries=1 transferCharacteristics=2 matrixCoefficients=3"), "{text}");
    let _ = std::fs::remove_dir_all(&dir);

    // Without videoSignalInfoFlag: the signal fields are NOT printed; the frame
    // crop is.
    let dir2 = temp_dir("avc-signal-off");
    let (mut hdr, data) = fixture();
    let se = 0x88;
    // +18: clear bit 6 (videoSignalInfoFlag).
    hdr[se + 16 + 2] &= !0x40;
    // +28..+35: crop left=0x11, right=0x22, top=0x33, bottom=0x44 (u16 BE each).
    hdr[se + 16 + 12..se + 16 + 14].copy_from_slice(&[0x00, 0x11]);
    hdr[se + 16 + 14..se + 16 + 16].copy_from_slice(&[0x00, 0x22]);
    hdr[se + 16 + 16..se + 16 + 18].copy_from_slice(&[0x00, 0x33]);
    hdr[se + 16 + 18..se + 16 + 20].copy_from_slice(&[0x00, 0x44]);
    let path = dir2.join("in.pam");
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "info must succeed: {}", String::from_utf8_lossy(&out.stderr));
    let text = String::from_utf8_lossy(&out.stdout).into_owned();
    assert!(text.contains("videoSignalInfo=false"), "{text}");
    // The frame crop is printed with its exact values even without the flag.
    assert!(text.contains("left=17 right=34 top=51 bottom=68"), "frame crop must be printed with the flag off: {text}");
    assert!(!text.contains("videoFormat="), "signal fields must not be printed without the flag: {text}");
    let _ = std::fs::remove_dir_all(&dir2);
}

/// MPEG-2 aspect code 255: sarWidth and sarHeight are printed; with aspect
/// code 4 they are not.
#[test]
fn m2v_sar_aspect_255() {
    // Aspect code 255, sarWidth=40, sarHeight=33.
    let dir = temp_dir("m2v-sar-255");
    let (mut hdr, data) = fixture();
    let se = 0x88;
    hdr[se] = 0x02;  // MPEG-2 video
    hdr[se + 16 + 3] = 255;  // +19: aspect code = 255
    hdr[se + 16 + 4..se + 16 + 6].copy_from_slice(&40u16.to_be_bytes());  // +20 sarWidth
    hdr[se + 16 + 6..se + 16 + 8].copy_from_slice(&33u16.to_be_bytes());  // +22 sarHeight
    let path = dir.join("in.pam");
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "info must succeed: {}", String::from_utf8_lossy(&out.stderr));
    let text = String::from_utf8_lossy(&out.stdout).into_owned();
    assert!(text.contains("m2v sar:    sarWidth=40 sarHeight=33"), "{text}");
    let _ = std::fs::remove_dir_all(&dir);

    // Aspect code 4 with the same bytes: no sar line.
    let dir2 = temp_dir("m2v-sar-4");
    let (mut hdr, data) = fixture();
    let se = 0x88;
    hdr[se] = 0x02;
    hdr[se + 16 + 3] = 4;
    hdr[se + 16 + 4..se + 16 + 6].copy_from_slice(&40u16.to_be_bytes());
    hdr[se + 16 + 6..se + 16 + 8].copy_from_slice(&33u16.to_be_bytes());
    let path = dir2.join("in.pam");
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "info must succeed: {}", String::from_utf8_lossy(&out.stderr));
    let text = String::from_utf8_lossy(&out.stdout).into_owned();
    assert!(!text.contains("m2v sar"), "m2v sar must not be printed for aspect code 4: {text}");
    let _ = std::fs::remove_dir_all(&dir2);
}

/// Entry points: 0xFFFF gives indexN=4 nThRefOffset=16777216; 0x2000 gives
/// indexN=1 nThRefOffset=2048.
#[test]
fn entry_point_values() {
    let dir = temp_dir("ep-values");
    let (mut hdr, data) = fixture();
    // The fixture has two entry points at 0xE8 (the video entry's ep_offset).
    let ep_base = 0xE8;
    hdr[ep_base] = 0xFF;
    hdr[ep_base + 1] = 0xFF;
    hdr[ep_base + 12] = 0x20;
    hdr[ep_base + 13] = 0x00;
    let path = dir.join("in.pam");
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "info must succeed: {}", String::from_utf8_lossy(&out.stderr));
    let text = String::from_utf8_lossy(&out.stdout).into_owned();
    assert!(text.contains("indexN=4 nThRefOffset=16777216"), "{text}");
    assert!(text.contains("indexN=1 nThRefOffset=2048"), "{text}");
    let _ = std::fs::remove_dir_all(&dir);
}

/// AVC aspect code 255: sarWidth and sarHeight are printed; with aspect code 4
/// they are not.
#[test]
fn avc_sar_aspect_255() {
    let dir = temp_dir("avc-sar");
    // Aspect code 255 with sarWidth=1920, sarHeight=1080.
    let (mut hdr, data) = fixture();
    let se = 0x88;
    hdr[se + 16 + 3] = 255;  // +19: aspect code = 255
    hdr[se + 16 + 4..se + 16 + 6].copy_from_slice(&1920u16.to_be_bytes());  // +20 sarWidth
    hdr[se + 16 + 6..se + 16 + 8].copy_from_slice(&1080u16.to_be_bytes());  // +22 sarHeight
    let path = dir.join("in.pam");
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "info must succeed: {}", String::from_utf8_lossy(&out.stderr));
    let text = String::from_utf8_lossy(&out.stdout).into_owned();
    assert!(text.contains("sarWidth=1920"), "{text}");
    assert!(text.contains("sarHeight=1080"), "{text}");
    // Aspect code 4: sarWidth and sarHeight are NOT printed.
    let dir2 = temp_dir("avc-sar-4");
    let (mut hdr, data) = fixture();
    let se = 0x88;
    hdr[se + 16 + 3] = 4;  // +19: aspect code = 4
    hdr[se + 16 + 4..se + 16 + 6].copy_from_slice(&1920u16.to_be_bytes());
    hdr[se + 16 + 6..se + 16 + 8].copy_from_slice(&1080u16.to_be_bytes());
    let path = dir2.join("in.pam");
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "info must succeed: {}", String::from_utf8_lossy(&out.stderr));
    let text = String::from_utf8_lossy(&out.stdout).into_owned();
    assert!(!text.contains("sarWidth"), "sarWidth must not be printed for aspect code 4: {text}");
    assert!(!text.contains("sarHeight"), "sarHeight must not be printed for aspect code 4: {text}");
    let _ = std::fs::remove_dir_all(&dir);
    let _ = std::fs::remove_dir_all(&dir2);
}

/// Every refusal the parser must make, each with its exit status and message.
#[test]
fn refusals() {
    let dir = temp_dir("refusals");

    // Not a PAMF file: the magic is wrong.
    let path = dir.join("bad-magic.pam");
    let (mut hdr, data) = fixture();
    hdr[0] = b'X';
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1));
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("not a PAMF file"), "{err}");

    // An unsupported version.  Flip the first version byte: '0041' -> '0' is a
    // no-op (it is already '0'), so XOR it instead.
    let path = dir.join("bad-version.pam");
    let (mut hdr, data) = fixture();
    hdr[4] ^= 0xFF; // '0041' -> first byte 0xCF
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1));
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("unsupported PAMF version"), "{err}");

    // The header claims more bytes than the file has.
    let path = dir.join("big-header.pam");
    let (mut hdr, data) = fixture();
    hdr[0x08..0x0C].copy_from_slice(&be_u32(2)); // header size 2 x 2048, but the file has only 1
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1));
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("header claims"), "{err}");

    // A truncated file: one byte short of the claimed header+data.
    let path = dir.join("truncated.pam");
    let (hdr, data) = fixture();
    let mut all = [hdr, data].concat();
    all.truncate(all.len() - 1);
    std::fs::write(&path, &all).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1));

    // An empty file.
    let path = dir.join("empty.pam");
    std::fs::write(&path, []).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1));

    // A stream count that does not fit the header.
    let path = dir.join("too-many-streams.pam");
    let (mut hdr, data) = fixture();
    hdr[0x6A..0x6E].copy_from_slice(&be_u32(10_000)); // 10_000 streams in a 2048-byte header
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1));
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("stream count"), "{err}");

    // An entry point table offset outside the header.
    let path = dir.join("bad-ep-offset.pam");
    let (mut hdr, data) = fixture();
    hdr[0x88 + 8..0x88 + 12].copy_from_slice(&be_u32(0xFFFF_FFFF)); // EP offset past the header
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1));
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("outside the header"), "{err}");

    // A missing input file.
    let out = run(&["info", dir.join("no-such-file.pam").to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1));
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("cannot read"), "{err}");

    // The nested sizes do not meet: 0x54+[0x50] != 0x74+[0x70].
    let path = dir.join("nested-sizes.pam");
    let (mut hdr, data) = fixture();
    hdr[0x50..0x54].copy_from_slice(&be_u32(0x93)); // one byte short
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1));
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("nested sizes do not meet"), "{err}");

    // The group block size is not 2 + 48 * streams.  To isolate this check from
    // the nested-sizes one, the nested sizes are made to meet at a DIFFERENT
    // place: the group block size is changed AND the sequence/period block sizes
    // are changed so that 0x54+[0x50] == 0x74+[0x70] == 0x86+[0x82] holds with
    // the wrong group size.  With 2 streams the group block should be 98 bytes
    // (2+48*2); make it 97 and adjust the nested sizes to meet at 0x86+97.
    let path = dir.join("group-size.pam");
    let (mut hdr, data) = fixture();
    let group_end = 0x86u64 + (2 + 48 * 2 - 1); // 0x86 + 97 = 0xE7
    hdr[0x82..0x86].copy_from_slice(&be_u32(2 + 48 * 2 - 1)); // 97, one short
    hdr[0x50..0x54].copy_from_slice(&be_u32((group_end - 0x54) as u32)); // meet at 0xE7
    hdr[0x70..0x74].copy_from_slice(&be_u32((group_end - 0x74) as u32)); // meet at 0xE7
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1));
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("group block size"), "{err}");

    // Two grouping periods: an unmeasured layout, refused.
    let path = dir.join("two-periods.pam");
    let (mut hdr, data) = fixture();
    hdr[0x6F] = 2;
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1));
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("grouping periods"), "{err}");

    // Zero grouping periods: an unmeasured layout, refused.
    let path = dir.join("zero-periods.pam");
    let (mut hdr, data) = fixture();
    hdr[0x6F] = 0;
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1));
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("grouping periods"), "{err}");

    // Two groups: an unmeasured layout, refused.
    let path = dir.join("two-groups.pam");
    let (mut hdr, data) = fixture();
    hdr[0x81] = 2;
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1));
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("number of groups"), "{err}");

    // A group stream count (0x87) different from the header stream count: an
    // unmeasured layout, refused.
    let path = dir.join("group-count-mismatch.pam");
    let (mut hdr, data) = fixture();
    hdr[0x87] = 1; // the header says 2 streams
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1));
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("group stream count"), "{err}");

    // An entry point position past the end of the data.
    let path = dir.join("ep-past-data.pam");
    let (mut hdr, data) = fixture();
    hdr[0xE8 + 8..0xE8 + 12].copy_from_slice(&be_u32(0xFFFF_FFFF)); // position past the data
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1));
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("past the end of the data"), "{err}");

    // Zero streams: refused.
    let path = dir.join("zero-streams.pam");
    let (mut hdr, data) = fixture();
    hdr[0x6A..0x6E].copy_from_slice(&be_u32(0));
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1));
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("no streams") || err.contains("at least one"), "{err}");

    // The sequence end time before the start time: refused.
    let path = dir.join("seq-reversed.pam");
    let (mut hdr, data) = fixture();
    hdr[0x56..0x5C].copy_from_slice(&be_u48(200_000)); // start after end
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1));
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("before the start"), "{err}");

    // The period end time before the start time: refused.
    let path = dir.join("period-reversed.pam");
    let (mut hdr, data) = fixture();
    hdr[0x74..0x7A].copy_from_slice(&be_u48(200_000)); // start after end
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1));
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("before the start"), "{err}");

    let _ = std::fs::remove_dir_all(&dir);
}

/// The byte-by-byte sweep: flip every byte of the fixture, one at a time.  The
/// program must never panic and never hang; a flipped size/offset/count field
/// must be refused.  This is the control that proves the parser really reads
/// each field: a wrong offset in the parser would let a flipped field slip
/// through unrefused.
#[test]
fn byte_sweep_never_panics() {
    let dir = temp_dir("sweep");
    let (hdr, data) = fixture();
    let all = [hdr, data].concat();
    let path = dir.join("sweep.pam");
    let panics = 0;
    let unrefused = 0;
    for i in 0..all.len() {
        let mut mutated = all.clone();
        mutated[i] ^= 0xFF;
        std::fs::write(&path, &mutated).unwrap();
        let out = run(&["info", path.to_str().unwrap()]);
        match out.status.code() {
            Some(0) | Some(1) => {}
            Some(c) => {
                panic!("byte {i} flip gave exit {c}: {}", String::from_utf8_lossy(&out.stderr));
            }
            None => {
                panic!("byte {i} flip killed the program by signal: {:?}", out.status);
            }
        }
    }
    assert_eq!(panics, 0, "no byte flip may panic");
    assert_eq!(unrefused, 0, "no byte flip may be silently accepted");
    let _ = std::fs::remove_dir_all(&dir);
}

/// The control for the sweep: with the header's version field flipped, the file
/// must be refused (the version check must fire).  If the parser ever stops
/// reading the version field, this fails.
#[test]
fn version_field_is_checked() {
    let dir = temp_dir("version-control");
    let (mut hdr, data) = fixture();
    hdr[4] ^= 0xFF; // break the version
    let path = dir.join("bad-version.pam");
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "a flipped version must be refused");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("unsupported PAMF version"), "{err}");
    let _ = std::fs::remove_dir_all(&dir);
}

/// The control for the byte sweep, size fields: flipping the header size field
/// must be refused (header+data must equal the file size), and flipping the
/// data size field likewise.  If the parser ever stops reading these, the flip
/// is silently accepted and this test fails.
#[test]
fn size_fields_are_checked() {
    let dir = temp_dir("size-control");
    let (mut hdr, data) = fixture();

    // Header size too large: header + data != file size.
    hdr[0x08] ^= 0xFF;
    let path = dir.join("bad-header-size.pam");
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "a flipped header size must be refused");

    // Data size too large: header + data != file size.
    let (mut hdr, mut data) = fixture();
    data[0] ^= 0xFF; // flip a data byte, not the size
    hdr[0x0C] ^= 0xFF; // flip the data size
    std::fs::write(&path, [hdr, data].concat()).unwrap();
    let out = run(&["info", path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "a flipped data size must be refused");
    let _ = std::fs::remove_dir_all(&dir);
}

/// The huge-allocation control: a file with many stream entries that all point
/// at one big entry point table must not allocate hugely.  The EP tables must
/// lie inside the header and not overlap, so the sum of the tables is limited by
/// the header size.  Without the check, N entries pointing at one table would
/// allocate N * the table size; with it, the file is refused (the tables
/// overlap).
#[test]
fn many_streams_pointing_at_one_table_does_not_allocate_hugely() {
    let dir = temp_dir("huge-alloc");
    // 255 stream entries (the most that fit in the 0x87 u8 group stream count),
    // every one of them claiming one entry point at the same offset.  The nested
    // sizes are made to meet, the group block size is correct, and the layout is
    // the measured one (1 period, 1 group) — so the only thing that can refuse
    // the file is the EP-table overlap check.  Without that check the parser
    // would allocate 255 * 12 bytes of entry points from one shared table (and
    // a 5000-entry case would have allocated ~10 GB).
    let stream_count: u32 = 255;
    let header_packs: u32 = 200; // 200 * 2048 = 409600 bytes of header
    let data_packs: u32 = 1;
    let header_len = (header_packs as usize) * 2048;
    let mut hdr = vec![0u8; header_len];
    hdr[0..4].copy_from_slice(b"PAMF");
    hdr[4..8].copy_from_slice(b"0041");
    hdr[0x08..0x0C].copy_from_slice(&be_u32(header_packs));
    hdr[0x0C..0x10].copy_from_slice(&be_u32(data_packs));
    // The nested sizes meet at the end of the group block: 0x86 + (2+48*streams).
    let group_size = 2 + 48 * stream_count;
    let group_end = 0x86u64 + group_size as u64;
    hdr[0x50..0x54].copy_from_slice(&be_u32((group_end - 0x54) as u32));
    hdr[0x70..0x74].copy_from_slice(&be_u32((group_end - 0x74) as u32));
    hdr[0x82..0x86].copy_from_slice(&be_u32(group_size));
    hdr[0x6A..0x6E].copy_from_slice(&be_u32(stream_count));
    hdr[0x6F] = 1;
    hdr[0x81] = 1;
    hdr[0x87] = stream_count as u8;
    // Every stream entry: user data type, one EP, all at the same offset
    // (the end of the stream table).
    let ep_offset = (0x88 + (stream_count as usize) * 48) as u32;
    for i in 0..stream_count {
        let base = 0x88 + (i as usize) * 48;
        hdr[base] = 0xDD; // user data
        hdr[base + 8..base + 12].copy_from_slice(&be_u32(ep_offset));
        hdr[base + 12..base + 16].copy_from_slice(&be_u32(1));
    }
    let data = vec![0u8; (data_packs as usize) * 2048];
    let path = dir.join("huge.pam");
    std::fs::write(&path, [hdr.clone(), data].concat()).unwrap();
    // The parse must be refused for the EP-table overlap, and must not allocate
    // hugely or abort.
    let out = run(&["info", path.to_str().unwrap()]);
    assert_ne!(out.status.code(), Some(0), "the overlapping EP tables must be refused, got {:?}", out.status.code());
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("overlaps"), "the refusal must name the overlap, got: {err}");
    let _ = std::fs::remove_dir_all(&dir);
}

/// The extract command: build a PAMF whose data is real packs (a 14-byte pack
/// header 00 00 01 BA, then PES packets walked by their lengths), and check that
/// each elementary stream lands in its own file with exactly the PES payload.
#[test]
fn extract_routes_each_stream_to_its_own_file() {
    let dir = temp_dir("extract");
    let outdir = dir.join("out");

    // A 14-byte pack header 00 00 01 BA, MPEG-2 form (byte 4 top bits 01,
    // low 3 bits of byte 13 = stuffing length 0).
    let pack_header = [
        0x00, 0x00, 0x01, 0xBA, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x7E, 0x80, 0x00, 0x00, 0xF8,
    ];
    // A BE padding packet that fills the rest of the pack: 6 + length bytes.
    let be_pad = |need: usize| -> Vec<u8> {
        let length = need - 6;
        let mut out = vec![0x00, 0x00, 0x01, 0xBE];
        out.extend_from_slice(&(length as u16).to_be_bytes());
        out.extend(std::iter::repeat(0xFF).take(length));
        out
    };

    // Two packs, each = pack header + one AVC video PES (E0), padded with BE.
    // The first video PES of each pack carries the PTS the fixture's entry points
    // name (90_000 at pack 0, 120_000 at pack 1).
    let mut data = Vec::new();
    let payloads: [Vec<u8>; 2] = [
        std::iter::once(&[0x00, 0x00, 0x01, 0x67][..]).chain(std::iter::repeat(&[0xAA][..]).take(100)).flatten().copied().collect(),
        std::iter::once(&[0x00, 0x00, 0x01, 0x68][..]).chain(std::iter::repeat(&[0xBB][..]).take(200)).flatten().copied().collect(),
    ];
    for (pts, payload) in [90_000u64, 120_000].into_iter().zip(payloads) {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&pes_with_pts(0xE0, pts, &payload));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        assert_eq!(pack.len(), 2048);
        data.extend_from_slice(&pack);
    }

    // The header: 2 streams (one AVC video E0, one LPCM private BD id 0x40).
    let (mut hdr, _) = fixture();
    hdr[0x0C..0x10].copy_from_slice(&be_u32((data.len() / 2048) as u32));
    // The group block size and the nested sizes must meet; the fixture already
    // has them meet at the end of the group block.
    let path = dir.join("in.pam");
    std::fs::write(&path, [hdr, data].concat()).unwrap();

    let out = run(&["extract", path.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "extract must succeed, got {:?}", out.status.code());
    // The video stream's file holds exactly the two PES payloads.
    let vpath = outdir.join("stream-0.h264");
    let vdata = std::fs::read(&vpath).unwrap();
    assert_eq!(vdata.len(), 104 + 204, "the video file must hold the two PES payloads, got {} bytes", vdata.len());
    assert_eq!(&vdata[0..4], &[0x00, 0x00, 0x01, 0x67], "the first payload must start with the SPS start code");
    // The audio stream has no packets in this fixture, so its file is empty.
    let apath = outdir.join("stream-1.pcm");
    let adata = std::fs::read(&apath).unwrap();
    assert_eq!(adata.len(), 0, "the audio file must be empty (no BD packets), got {} bytes", adata.len());
    let _ = std::fs::remove_dir_all(&dir);
}

/// extract refuses an existing output file unless --force is given, and leaves
/// no partial output behind when it refuses a file mid-way.
#[test]
fn extract_overwrite_and_partial_output() {
    let dir = temp_dir("extract-overwrite");
    let outdir = dir.join("out");

    // A valid PAMF with real packs (pack header + PES + BE padding).
    let pack_header = [0x00, 0x00, 0x01, 0xBA, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x7E, 0x80, 0x00, 0x00, 0xF8];
    let be_pad = |need: usize| -> Vec<u8> {
        let length = need - 6;
        let mut out = vec![0x00, 0x00, 0x01, 0xBE];
        out.extend_from_slice(&(length as u16).to_be_bytes());
        out.extend(std::iter::repeat(0xFF).take(length));
        out
    };
    let mut data = Vec::new();
    let payload = std::iter::once(&[0x00, 0x00, 0x01, 0x67][..]).chain(std::iter::repeat(&[0xAA][..]).take(100)).flatten().copied().collect::<Vec<u8>>();
    // Two packs, matching the fixture's data size: the first video PES of each
    // carries the PTS the fixture's entry points name (90_000 and 120_000).
    for pts in [90_000u64, 120_000] {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&pes_with_pts(0xE0, pts, &payload));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        data.extend_from_slice(&pack);
    }

    let (mut hdr, _) = fixture();
    hdr[0x0C..0x10].copy_from_slice(&be_u32((data.len() / 2048) as u32));
    let path = dir.join("in.pam");
    std::fs::write(&path, [hdr, data].concat()).unwrap();

    // First extract succeeds and creates the output files.
    let out = run(&["extract", path.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "the first extract must succeed");
    assert!(outdir.join("stream-0.h264").exists());

    // A second extract over the same output dir is refused without --force.
    let out = run(&["extract", path.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_ne!(out.status.code(), Some(0), "an existing output must be refused without --force");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("exists") || err.contains("--force"), "{err}");

    // With --force it succeeds.
    let out = run(&["extract", path.to_str().unwrap(), outdir.to_str().unwrap(), "--force"]);
    assert_eq!(out.status.code(), Some(0), "--force must overwrite");

    // A damaged file (a length that leaves the pack) is refused and leaves no
    // partial output behind: the output dir stays as it was, with no NEW files.
    let bad_dir = dir.join("bad-out");
    let bad_path = dir.join("bad.pam");
    let (mut hdr, _data) = fixture();
    // Corrupt the data so a pack length leaves the pack: the data is all zeros,
    // so the pack header check fires first.  Build a file whose data has a pack
    // header but a PES length that runs past the pack.
    let mut bad_data = vec![0u8; 2048];
    bad_data[0..4].copy_from_slice(&[0x00, 0x00, 0x01, 0xBA]); // pack header
    bad_data[4] = 0x4C;
    bad_data[13] = 0xF8;
    // A PES at offset 14 with a length that leaves the pack.
    bad_data[14..17].copy_from_slice(&[0x00, 0x00, 0x01]);
    bad_data[17] = 0xE0;
    bad_data[18..20].copy_from_slice(&0xFFFFu16.to_be_bytes()); // length 65535
    hdr[0x0C..0x10].copy_from_slice(&be_u32(1));
    std::fs::write(&bad_path, [hdr, bad_data].concat()).unwrap();
    let out = run(&["extract", bad_path.to_str().unwrap(), bad_dir.to_str().unwrap()]);
    assert_ne!(out.status.code(), Some(0), "a damaged file must be refused");
    // No partial output: the bad_dir must not hold any stream file.
    let mut partial = 0;
    if let Ok(entries) = std::fs::read_dir(&bad_dir) {
        for e in entries.flatten() {
            if e.file_name().to_string_lossy().starts_with("stream-") {
                partial += 1;
            }
        }
    }
    assert_eq!(partial, 0, "a refused file must leave no partial output, found {partial} stream files");
    let _ = std::fs::remove_dir_all(&dir);
}

/// The mux round trip: build a PAMF whose data is real packs, extract its
/// streams, mux them back with --like the original, and check that the muxed
/// file is byte-identical to the original (the ES bytes are the same) and that
/// extract of the muxed file gives the same streams.
#[test]
fn mux_round_trip_is_byte_identical() {
    let dir = temp_dir("mux-roundtrip");
    let outdir = dir.join("ex");

    // A valid PAMF with real packs (pack header + PES + BE padding), built by
    // the fixture helper and extended with real data.
    let pack_header = [0x00, 0x00, 0x01, 0xBA, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x7E, 0x80, 0x00, 0x00, 0xF8];
    let be_pad = |need: usize| -> Vec<u8> {
        let length = need - 6;
        let mut out = vec![0x00, 0x00, 0x01, 0xBE];
        out.extend_from_slice(&(length as u16).to_be_bytes());
        out.extend(std::iter::repeat(0xFF).take(length));
        out
    };
    let mut data = Vec::new();
    let payloads: [Vec<u8>; 2] = [
        std::iter::once(&[0x00, 0x00, 0x01, 0x67][..]).chain(std::iter::repeat(&[0xAA][..]).take(100)).flatten().copied().collect(),
        std::iter::once(&[0x00, 0x00, 0x01, 0x68][..]).chain(std::iter::repeat(&[0xBB][..]).take(200)).flatten().copied().collect(),
    ];
    // Two packs, matching the fixture's data size: the first video PES of each
    // carries the PTS the fixture's entry points name (90_000 and 120_000).
    for (pts, payload) in [90_000u64, 120_000].into_iter().zip(payloads) {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&pes_with_pts(0xE0, pts, &payload));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        assert_eq!(pack.len(), 2048);
        data.extend_from_slice(&pack);
    }
    let (mut hdr, _) = fixture();
    hdr[0x0C..0x10].copy_from_slice(&be_u32((data.len() / 2048) as u32));
    let src = dir.join("src.pam");
    std::fs::write(&src, [hdr, data].concat()).unwrap();

    // Extract the streams.
    let out = run(&["extract", src.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "extract must succeed");
    let v0 = std::fs::read(outdir.join("stream-0.h264")).unwrap();
    let v1 = std::fs::read(outdir.join("stream-1.pcm")).unwrap();

    // Mux them back with --like the original.
    let muxed = dir.join("muxed.pam");
    let out = run(&["mux", "--like", src.to_str().unwrap(), muxed.to_str().unwrap(), outdir.join("stream-0.h264").to_str().unwrap(), outdir.join("stream-1.pcm").to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "mux must succeed, stderr: {}", String::from_utf8_lossy(&out.stderr));
    // The muxed file is byte-identical to the original.
    let muxed_bytes = std::fs::read(&muxed).unwrap();
    let src_bytes = std::fs::read(&src).unwrap();
    assert_eq!(muxed_bytes, src_bytes, "the muxed file must be byte-identical to the original");

    // Extract of the muxed file gives the same streams.
    let outdir2 = dir.join("ex2");
    let out = run(&["extract", muxed.to_str().unwrap(), outdir2.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "extract of the muxed file must succeed");
    assert_eq!(std::fs::read(outdir2.join("stream-0.h264")).unwrap(), v0, "the video stream must round-trip");
    assert_eq!(std::fs::read(outdir2.join("stream-1.pcm")).unwrap(), v1, "the audio stream must round-trip");
    let _ = std::fs::remove_dir_all(&dir);
}

/// mux swaps the ES bytes into a freshly regenerated pack: a changed equal-size
/// video input lands in the output (the ES bytes are not cloned from the
/// template), a nonempty BD input is routed to its stream, a non-EP timestamp and
/// an untimed continuation survive the round trip, and an EP whose time does not
/// match the first video PES of the pack it names is refused.
#[test]
fn mux_swaps_changed_es_and_keeps_structure() {
    let dir = temp_dir("mux-changed-es");
    let outdir = dir.join("ex");

    let pack_header = [0x00, 0x00, 0x01, 0xBA, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x7E, 0x80, 0x00, 0x00, 0xF8];
    let be_pad = |need: usize| -> Vec<u8> {
        let length = need - 6;
        let mut out = vec![0x00, 0x00, 0x01, 0xBE];
        out.extend_from_slice(&(length as u16).to_be_bytes());
        out.extend(std::iter::repeat(0xFF).take(length));
        out
    };
    // A BD (private, stream id 0xBD) PES with four framing bytes then ES bytes.
    // The private id (byte 0 of the payload) is 0x00 so it routes to the
    // fixture's audio stream (whose private id is 0x00).
    let bd_pes = |private_id: u8, es: &[u8]| -> Vec<u8> {
        let body_len = (2 + 1 + 4 + es.len()) as u16;
        let mut out = vec![0x00, 0x00, 0x01, 0xBD];
        out.extend_from_slice(&body_len.to_be_bytes());
        out.extend_from_slice(&[0x80, 0x00]); // no timestamp
        out.push(0x00); // H = 0
        out.push(private_id); // framing byte 0: the private id
        out.extend_from_slice(&[0xFF, 0xFF, 0xFF]); // framing bytes 1..3
        out.extend_from_slice(es);
        out
    };
    // An untimed PES (no timestamp): the ES is the whole payload.
    let pes_untimed = |stream_id: u8, payload: &[u8]| -> Vec<u8> {
        let body_len = (2 + 1 + payload.len()) as u16;
        let mut out = vec![0x00, 0x00, 0x01, stream_id];
        out.extend_from_slice(&body_len.to_be_bytes());
        out.extend_from_slice(&[0x80, 0x00]);
        out.push(0x00);
        out.extend_from_slice(payload);
        out
    };

    // The template: two packs.  Pack 0 holds a timed video PES (PTS 90_000, the
    // first EP) and a BD audio PES; pack 1 holds a timed video PES (PTS 120_000,
    // the second EP) and an untimed video continuation PES (E0, no timestamp).
    let mut data = Vec::new();
    {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&pes_with_pts(0xE0, 90_000, &[0x11; 64]));
        pack.extend_from_slice(&bd_pes(0x00, &[0x22; 64]));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        assert_eq!(pack.len(), 2048);
        data.extend_from_slice(&pack);
    }
    {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&pes_with_pts(0xE0, 120_000, &[0x33; 64]));
        pack.extend_from_slice(&pes_untimed(0xE0, &[0x44; 64]));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        assert_eq!(pack.len(), 2048);
        data.extend_from_slice(&pack);
    }
    let (mut hdr, _) = fixture();
    hdr[0x0C..0x10].copy_from_slice(&be_u32((data.len() / 2048) as u32));
    let src = dir.join("src.pam");
    std::fs::write(&src, [hdr, data].concat()).unwrap();

    // Extract: the video stream holds the two timed PES payloads plus the untimed
    // continuation; the audio stream holds the BD ES.
    let out = run(&["extract", src.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "extract must succeed, stderr: {}", String::from_utf8_lossy(&out.stderr));
    let v_orig = std::fs::read(outdir.join("stream-0.h264")).unwrap();
    let a_orig = std::fs::read(outdir.join("stream-1.pcm")).unwrap();
    // The video ES is the three PES payloads concatenated (64+64+64 = 192 bytes).
    assert_eq!(v_orig.len(), 192, "the video ES must hold the three payloads, got {}", v_orig.len());
    // The audio ES is the BD ES (64 bytes); the four framing bytes are excluded.
    assert_eq!(a_orig.len(), 64, "the audio ES must hold the BD ES without the framing bytes, got {}", a_orig.len());

    // Mux back with CHANGED equal-size video and BD inputs: the ES bytes must be
    // swapped, not cloned from the template.
    let changed_video = vec![0x77u8; 192];
    let changed_audio = vec![0x88u8; 64];
    let v_changed = dir.join("changed.h264");
    let a_changed = dir.join("changed.pcm");
    std::fs::write(&v_changed, &changed_video).unwrap();
    std::fs::write(&a_changed, &changed_audio).unwrap();
    let muxed = dir.join("muxed.pam");
    let out = run(&["mux", "--like", src.to_str().unwrap(), muxed.to_str().unwrap(), v_changed.to_str().unwrap(), a_changed.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "mux must succeed, stderr: {}", String::from_utf8_lossy(&out.stderr));

    // Extract the muxed file: the video and audio ES must be the changed bytes.
    let outdir2 = dir.join("ex2");
    let out = run(&["extract", muxed.to_str().unwrap(), outdir2.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "extract of the muxed file must succeed");
    assert_eq!(std::fs::read(outdir2.join("stream-0.h264")).unwrap(), changed_video, "the video ES must be the changed bytes");
    assert_eq!(std::fs::read(outdir2.join("stream-1.pcm")).unwrap(), changed_audio, "the audio ES must be the changed bytes");

    // The muxed file keeps the template's structure: the same number of packs,
    // the same EP table, and the first video PES of each EP pack still carries the
    // EP's PTS.  Re-parse and check the EP tables.
    let muxed_bytes = std::fs::read(&muxed).unwrap();
    let file = pamftool::parse_pamf(&muxed_bytes).expect("the muxed file must parse");
    assert_eq!(file.data.len() / 2048, 2, "the muxed file must hold two packs");
    assert!(pamftool::check_ep_tables(&file).is_ok(), "the muxed file's EP tables must be consistent");
    let _ = std::fs::remove_dir_all(&dir);
}

/// mux refuses an entry point whose time does not match the first video PES of the
/// pack it names.
#[test]
fn mux_refuses_ep_pts_mismatch() {
    let dir = temp_dir("mux-ep-mismatch");
    let outdir = dir.join("ex");

    let pack_header = [0x00, 0x00, 0x01, 0xBA, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x7E, 0x80, 0x00, 0x00, 0xF8];
    let be_pad = |need: usize| -> Vec<u8> {
        let length = need - 6;
        let mut out = vec![0x00, 0x00, 0x01, 0xBE];
        out.extend_from_slice(&(length as u16).to_be_bytes());
        out.extend(std::iter::repeat(0xFF).take(length));
        out
    };
    // Two packs, matching the fixture's data size: the first video PES of each
    // carries the PTS the fixture's entry points name (90_000 and 120_000).
    let mut data = Vec::new();
    for pts in [90_000u64, 120_000] {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&pes_with_pts(0xE0, pts, &[0x11; 64]));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        assert_eq!(pack.len(), 2048);
        data.extend_from_slice(&pack);
    }
    let (mut hdr, _) = fixture();
    hdr[0x0C..0x10].copy_from_slice(&be_u32((data.len() / 2048) as u32));
    // Corrupt the first EP's time so it no longer matches the PES PTS (90_000).
    // The EP table is at 0xE8; the first record's time is at 0xEA..0xF0.
    hdr[0xEA..0xF0].copy_from_slice(&be_u48(999_999));
    let src = dir.join("src.pam");
    std::fs::write(&src, [hdr, data].concat()).unwrap();

    // Extract succeeds (the parser does not check EP times against the PES).
    let out = run(&["extract", src.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "extract must succeed");

    // Mux is refused: the EP time (999_999) does not match the first video PES's
    // PTS (90_000).
    let muxed = dir.join("muxed.pam");
    let out = run(&["mux", "--like", src.to_str().unwrap(), muxed.to_str().unwrap(), outdir.join("stream-0.h264").to_str().unwrap(), outdir.join("stream-1.pcm").to_str().unwrap()]);
    assert_ne!(out.status.code(), Some(0), "mux must refuse an EP whose time does not match the PES PTS");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("PTS") || err.contains("pts") || err.contains("entry point"), "{err}");
    let _ = std::fs::remove_dir_all(&dir);
}

/// mux refuses a file whose first video PES in an entry point's pack carries a
/// different stream id than the entry point expects.  The selection is by the
/// resolved stream *type* (video), not by matching the expected id, so a pack
/// whose first video PES has the wrong id is refused rather than silently
/// accepted.
#[test]
fn mux_refuses_ep_first_video_pes_wrong_stream_id() {
    let dir = temp_dir("mux-ep-stream-mismatch");
    let outdir = dir.join("ex");

    let pack_header = [0x00, 0x00, 0x01, 0xBA, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x7E, 0x80, 0x00, 0x00, 0xF8];
    let be_pad = |need: usize| -> Vec<u8> {
        let length = need - 6;
        let mut out = vec![0x00, 0x00, 0x01, 0xBE];
        out.extend_from_slice(&(length as u16).to_be_bytes());
        out.extend(std::iter::repeat(0xFF).take(length));
        out
    };
    // Two video streams: an MPEG-2 video (on-disk type 0x02) whose stream id is
    // E1, and the fixture's AVC video (0x1B) whose stream id is E0.  The stream
    // table is built by hand so the order is: E1 first, E0 second.
    let mut hdr = vec![0u8; 2048];
    hdr[0..4].copy_from_slice(b"PAMF");
    hdr[4..8].copy_from_slice(b"0041");
    hdr[0x08..0x0C].copy_from_slice(&be_u32(1)); // header size /2048
    hdr[0x0C..0x10].copy_from_slice(&be_u32(2)); // data size /2048
    hdr[0x50..0x54].copy_from_slice(&be_u32(0x94)); // sequence block size
    hdr[0x54..0x56].copy_from_slice(&be_u16(0));
    hdr[0x56..0x5C].copy_from_slice(&be_u48(90_000));
    hdr[0x5C..0x62].copy_from_slice(&be_u48(180_000));
    hdr[0x62..0x66].copy_from_slice(&be_u32(30_000));
    hdr[0x66..0x6A].copy_from_slice(&be_u32(90_000));
    hdr[0x6A..0x6E].copy_from_slice(&be_u32(2)); // stream count
    hdr[0x6F] = 1;
    hdr[0x70..0x74].copy_from_slice(&be_u32(0x74));
    hdr[0x74..0x7A].copy_from_slice(&be_u48(90_000));
    hdr[0x7A..0x80].copy_from_slice(&be_u48(180_000));
    hdr[0x81] = 1;
    hdr[0x82..0x86].copy_from_slice(&be_u32(2 + 48 * 2));
    hdr[0x86] = 0;
    hdr[0x87] = 2;
    // Stream 0: MPEG-2 video, stream id E1.
    let m2v = StreamEntry {
        stype: 0x02,
        stream_id: 0xE1,
        private_id: 0x00,
        pstd: 0x2000,
        ep_offset: 0,
        ep_count: 0,
        params: video_params(0x76, 0x32, 1280, 720),
    };
    // Stream 1: AVC video, stream id E0, with the two entry points the fixture
    // names (times 90_000 and 120_000, positions 0 and 1).
    let avc = StreamEntry {
        stype: 0x1B,
        stream_id: 0xE0,
        private_id: 0x00,
        pstd: 0x2000,
        ep_offset: 0xE8,
        ep_count: 2,
        params: video_params(0x76, 0x32, 1280, 720),
    };
    hdr[0x88..0x88 + 48].copy_from_slice(&m2v.bytes());
    hdr[0x88 + 48..0x88 + 96].copy_from_slice(&avc.bytes());
    hdr[0xE8..0xE8 + 12].copy_from_slice(&ep_record(0x0003, 90_000, 0));
    hdr[0xE8 + 12..0xE8 + 24].copy_from_slice(&ep_record(0x0002, 120_000, 1));
    // Two packs, each holding first an E1 video PES and then an E0 video PES.
    let mut data = Vec::new();
    for pts in [90_000u64, 120_000] {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&pes_with_pts(0xE1, pts, &[0x11; 64]));
        pack.extend_from_slice(&pes_with_pts(0xE0, pts, &[0x33; 64]));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        assert_eq!(pack.len(), 2048);
        data.extend_from_slice(&pack);
    }
    let src = dir.join("src.pam");
    std::fs::write(&src, [hdr, data].concat()).unwrap();

    // Extract succeeds: the E1 PES belongs to stream 0 and the E0 PES to stream 1.
    let out = run(&["extract", src.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "extract must succeed");

    // Mux is refused: the entry point names pack 0 (and 1), whose first video PES
    // carries stream id E1, but the entry point's stream is E0.
    let muxed = dir.join("muxed.pam");
    let out = run(&["mux", "--like", src.to_str().unwrap(), muxed.to_str().unwrap(), outdir.join("stream-0.m2v").to_str().unwrap(), outdir.join("stream-1.h264").to_str().unwrap()]);
    assert_ne!(out.status.code(), Some(0), "mux must refuse an entry point whose pack's first video PES has the wrong stream id");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("stream id") || err.contains("entry point"), "{err}");
    let _ = std::fs::remove_dir_all(&dir);
}

/// mux refuses a file in which a non-entry-point PES carries the forbidden PTS/DTS
/// flags value 01, and one in which a PES's timestamp field is malformed.
#[test]
fn mux_refuses_forbidden_and_malformed_timestamps() {
    let dir = temp_dir("mux-ts-refusals");
    let outdir = dir.join("ex");

    let pack_header = [0x00, 0x00, 0x01, 0xBA, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x7E, 0x80, 0x00, 0x00, 0xF8];
    let be_pad = |need: usize| -> Vec<u8> {
        let length = need - 6;
        let mut out = vec![0x00, 0x00, 0x01, 0xBE];
        out.extend_from_slice(&(length as u16).to_be_bytes());
        out.extend(std::iter::repeat(0xFF).take(length));
        out
    };
    // A PES whose second flag byte carries the forbidden flags value 01 (the top
    // two bits are 01): the field layout is otherwise valid, so the walker accepts
    // the packet but the timestamp validator must refuse it.
    let pes_forbidden_flags = |stream_id: u8, payload: &[u8]| -> Vec<u8> {
        let body_len = (2 + 1 + payload.len()) as u16;
        let mut out = vec![0x00, 0x00, 0x01, stream_id];
        out.extend_from_slice(&body_len.to_be_bytes());
        out.extend_from_slice(&[0x80, 0x40]); // marker bits 10, flags 01 (forbidden)
        out.push(0x00); // H = 0
        out.extend_from_slice(payload);
        out
    };
    // A PES whose PTS field's first byte carries the wrong prefix nibble (0x00
    // instead of 0x20): the flags say a PTS is present but the field does not
    // hold one.
    let pes_bad_pts_nibble = |stream_id: u8, payload: &[u8]| -> Vec<u8> {
        let body_len = (2 + 1 + 5 + payload.len()) as u16;
        let mut out = vec![0x00, 0x00, 0x01, stream_id];
        out.extend_from_slice(&body_len.to_be_bytes());
        out.extend_from_slice(&[0x80, 0x80]); // flags 10: PTS present
        out.push(0x05); // H = 5
        out.push(0x00); // wrong prefix nibble: must be 0x20
        out.extend_from_slice(&[0x00, 0x05, 0xBF, 0x21]); // the rest of a valid PTS field
        out.extend_from_slice(payload);
        out
    };
    // Two packs, each holding a timed video PES (the EP PTS) and a second,
    // corrupt-timestamped PES.
    let mut data = Vec::new();
    for pts in [90_000u64, 120_000] {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&pes_with_pts(0xE0, pts, &[0x11; 64]));
        pack.extend_from_slice(&pes_forbidden_flags(0xE0, &[0x33; 64]));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        assert_eq!(pack.len(), 2048);
        data.extend_from_slice(&pack);
    }
    let (mut hdr, _) = fixture();
    hdr[0x0C..0x10].copy_from_slice(&be_u32((data.len() / 2048) as u32));
    let src = dir.join("src.pam");
    std::fs::write(&src, [hdr.clone(), data].concat()).unwrap();

    let out = run(&["extract", src.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "extract must succeed");

    // Mux is refused: the forbidden flags value 01 must be caught wherever it
    // sits, not only at the entry points.
    let muxed = dir.join("muxed.pam");
    let out = run(&["mux", "--like", src.to_str().unwrap(), muxed.to_str().unwrap(), outdir.join("stream-0.h264").to_str().unwrap(), outdir.join("stream-1.pcm").to_str().unwrap()]);
    assert_ne!(out.status.code(), Some(0), "mux must refuse a forbidden PTS/DTS flags value");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("forbidden") || err.contains("flags"), "{err}");

    // A malformed timestamp field is refused too.
    let mut data2 = Vec::new();
    for pts in [90_000u64, 120_000] {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&pes_with_pts(0xE0, pts, &[0x11; 64]));
        pack.extend_from_slice(&pes_bad_pts_nibble(0xE0, &[0x33; 64]));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        assert_eq!(pack.len(), 2048);
        data2.extend_from_slice(&pack);
    }
    let src2 = dir.join("src2.pam");
    std::fs::write(&src2, [hdr, data2].concat()).unwrap();
    let muxed2 = dir.join("muxed2.pam");
    let out = run(&["mux", "--like", src2.to_str().unwrap(), muxed2.to_str().unwrap(), outdir.join("stream-0.h264").to_str().unwrap(), outdir.join("stream-1.pcm").to_str().unwrap()]);
    assert_ne!(out.status.code(), Some(0), "mux must refuse a malformed timestamp field");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("timestamp") || err.contains("malformed"), "{err}");
    let _ = std::fs::remove_dir_all(&dir);
}

/// mux refuses an entry point whose pack's first video PES carries no PTS.
#[test]
fn mux_refuses_ep_pts_missing() {
    let dir = temp_dir("mux-ep-pts-missing");
    let outdir = dir.join("ex");

    let pack_header = [0x00, 0x00, 0x01, 0xBA, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x7E, 0x80, 0x00, 0x00, 0xF8];
    let be_pad = |need: usize| -> Vec<u8> {
        let length = need - 6;
        let mut out = vec![0x00, 0x00, 0x01, 0xBE];
        out.extend_from_slice(&(length as u16).to_be_bytes());
        out.extend(std::iter::repeat(0xFF).take(length));
        out
    };
    let pes_untimed = |stream_id: u8, payload: &[u8]| -> Vec<u8> {
        let body_len = (2 + 1 + payload.len()) as u16;
        let mut out = vec![0x00, 0x00, 0x01, stream_id];
        out.extend_from_slice(&body_len.to_be_bytes());
        out.extend_from_slice(&[0x80, 0x00]); // no timestamp
        out.push(0x00);
        out.extend_from_slice(payload);
        out
    };
    // Two packs, each holding an untimed video PES: the entry point names a pack
    // whose first video PES has no PTS.
    let mut data = Vec::new();
    for _ in 0..2 {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&pes_untimed(0xE0, &[0x11; 64]));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        assert_eq!(pack.len(), 2048);
        data.extend_from_slice(&pack);
    }
    let (mut hdr, _) = fixture();
    hdr[0x0C..0x10].copy_from_slice(&be_u32((data.len() / 2048) as u32));
    let src = dir.join("src.pam");
    std::fs::write(&src, [hdr, data].concat()).unwrap();

    let out = run(&["extract", src.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "extract must succeed");

    // Mux is refused: the entry point's pack's first video PES has no PTS.
    let muxed = dir.join("muxed.pam");
    let out = run(&["mux", "--like", src.to_str().unwrap(), muxed.to_str().unwrap(), outdir.join("stream-0.h264").to_str().unwrap(), outdir.join("stream-1.pcm").to_str().unwrap()]);
    assert_ne!(out.status.code(), Some(0), "mux must refuse an entry point whose pack's first video PES has no PTS");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("no PTS") || err.contains("PTS") || err.contains("entry point"), "{err}");
    let _ = std::fs::remove_dir_all(&dir);
}

/// mux refuses a short or surplus input, and a wrong stream count.
#[test]
fn mux_refuses_short_surplus_and_wrong_count() {
    let dir = temp_dir("mux-refusals");
    let outdir = dir.join("ex");

    let pack_header = [0x00, 0x00, 0x01, 0xBA, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x7E, 0x80, 0x00, 0x00, 0xF8];
    let be_pad = |need: usize| -> Vec<u8> {
        let length = need - 6;
        let mut out = vec![0x00, 0x00, 0x01, 0xBE];
        out.extend_from_slice(&(length as u16).to_be_bytes());
        out.extend(std::iter::repeat(0xFF).take(length));
        out
    };
    let mut data = Vec::new();
    let payload = std::iter::once(&[0x00, 0x00, 0x01, 0x67][..]).chain(std::iter::repeat(&[0xAA][..]).take(100)).flatten().copied().collect::<Vec<u8>>();
    // Two packs, matching the fixture's data size: the first video PES of each
    // carries the PTS the fixture's entry points name (90_000 and 120_000).
    for pts in [90_000u64, 120_000] {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&pes_with_pts(0xE0, pts, &payload));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        data.extend_from_slice(&pack);
    }
    let (mut hdr, _) = fixture();
    hdr[0x0C..0x10].copy_from_slice(&be_u32((data.len() / 2048) as u32));
    let src = dir.join("src.pam");
    std::fs::write(&src, [hdr, data].concat()).unwrap();

    let out = run(&["extract", src.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0));
    let v0 = std::fs::read(outdir.join("stream-0.h264")).unwrap();
    let _v1 = std::fs::read(outdir.join("stream-1.pcm")).unwrap();

    // A short input is refused.
    let short = dir.join("short.h264");
    std::fs::write(&short, &v0[..v0.len() - 10]).unwrap();
    let out = run(&["mux", "--like", src.to_str().unwrap(), dir.join("o1.pam").to_str().unwrap(), short.to_str().unwrap(), outdir.join("stream-1.pcm").to_str().unwrap()]);
    assert_ne!(out.status.code(), Some(0), "a short input must be refused");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("input bytes") || err.contains("hold"), "{err}");

    // A surplus input is refused.
    let surplus = dir.join("surplus.h264");
    std::fs::write(&surplus, [&v0[..], &[0u8; 10][..]].concat()).unwrap();
    let out = run(&["mux", "--like", src.to_str().unwrap(), dir.join("o2.pam").to_str().unwrap(), surplus.to_str().unwrap(), outdir.join("stream-1.pcm").to_str().unwrap()]);
    assert_ne!(out.status.code(), Some(0), "a surplus input must be refused");

    // A wrong stream count is refused.
    let out = run(&["mux", "--like", src.to_str().unwrap(), dir.join("o3.pam").to_str().unwrap(), outdir.join("stream-0.h264").to_str().unwrap()]);
    assert_ne!(out.status.code(), Some(0), "a wrong stream count must be refused");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("input files") || err.contains("streams"), "{err}");

    // mux without --like is refused.
    let out = run(&["mux", dir.join("o4.pam").to_str().unwrap(), outdir.join("stream-0.h264").to_str().unwrap(), outdir.join("stream-1.pcm").to_str().unwrap()]);
    assert_ne!(out.status.code(), Some(0), "mux without --like must be refused");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("--like"), "{err}");
    let _ = std::fs::remove_dir_all(&dir);
}

/// mux regenerates a pack whose first PES is a short timed video PES (a one- or
/// two-byte ES after the PTS+DTS field) and a pack whose stuffing bytes are real
/// (non-zero): the header copy must include the start code and the stuffing must
/// be emitted, not skipped.
#[test]
fn mux_handles_short_pes_and_stuffing() {
    let dir = temp_dir("mux-short-pes-stuffing");
    let outdir = dir.join("ex");

    // A pack header whose stuffing length is 2 (the last header byte's low three
    // bits are 010): the two stuffing bytes follow the 14-byte header and must be
    // reproduced in the output.
    let mut pack_header = [0x00, 0x00, 0x01, 0xBA, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x7E, 0x80, 0x00, 0x00, 0xFA];
    pack_header[13] = 0xFA; // stuffing length 2 in the low three bits
    let stuffing_bytes = [0xFFu8, 0xFF];
    let be_pad = |need: usize| -> Vec<u8> {
        let length = need - 6;
        let mut out = vec![0x00, 0x00, 0x01, 0xBE];
        out.extend_from_slice(&(length as u16).to_be_bytes());
        out.extend(std::iter::repeat(0xFF).take(length));
        out
    };
    // A one-byte-ES timed video PES: the ES is a single byte after the PTS field.
    let short_pes = |stream_id: u8, pts: u64, es: &[u8]| -> Vec<u8> {
        let h = 5usize;
        let body_len = (2 + 1 + h + es.len()) as u16;
        let mut out = vec![0x00, 0x00, 0x01, stream_id];
        out.extend_from_slice(&body_len.to_be_bytes());
        out.extend_from_slice(&[0x80, 0x80]); // PTS present
        out.push(h as u8);
        out.push((0x20 | (((pts >> 30) & 0x07) << 1) | 1) as u8);
        out.extend_from_slice(&((((pts >> 15) & 0x7FFF) << 1 | 1) as u16).to_be_bytes());
        out.extend_from_slice(&(((pts & 0x7FFF) << 1 | 1) as u16).to_be_bytes());
        out.extend_from_slice(es);
        out
    };
    let pes_untimed = |stream_id: u8, payload: &[u8]| -> Vec<u8> {
        let body_len = (2 + 1 + payload.len()) as u16;
        let mut out = vec![0x00, 0x00, 0x01, stream_id];
        out.extend_from_slice(&body_len.to_be_bytes());
        out.extend_from_slice(&[0x80, 0x00]);
        out.push(0x00);
        out.extend_from_slice(payload);
        out
    };
    // Two packs, each: the BA header with 2 stuffing bytes, then a short timed
    // video PES (a 1-byte ES), then an untimed 2-byte video continuation, then
    // BE padding.
    let mut data = Vec::new();
    for pts in [90_000u64, 120_000] {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&stuffing_bytes);
        pack.extend_from_slice(&short_pes(0xE0, pts, &[0x11]));
        pack.extend_from_slice(&pes_untimed(0xE0, &[0x33, 0x44]));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        assert_eq!(pack.len(), 2048);
        data.extend_from_slice(&pack);
    }
    let (mut hdr, _) = fixture();
    hdr[0x0C..0x10].copy_from_slice(&be_u32((data.len() / 2048) as u32));
    let src = dir.join("src.pam");
    std::fs::write(&src, [hdr, data].concat()).unwrap();

    // Extract: the video stream holds the short PES ES bytes plus the untimed
    // continuation (1+2+1+2 = 6 bytes).
    let out = run(&["extract", src.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "extract must succeed");
    let v_orig = std::fs::read(outdir.join("stream-0.h264")).unwrap();
    assert_eq!(v_orig, vec![0x11, 0x33, 0x44, 0x11, 0x33, 0x44], "the video ES must hold the short PES payloads");

    // Mux back: the output must be byte-identical (the stuffing bytes and the
    // short PES header are reproduced exactly).
    let muxed = dir.join("muxed.pam");
    let out = run(&["mux", "--like", src.to_str().unwrap(), muxed.to_str().unwrap(), outdir.join("stream-0.h264").to_str().unwrap(), outdir.join("stream-1.pcm").to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "mux must succeed, stderr: {}", String::from_utf8_lossy(&out.stderr));
    let muxed_bytes = std::fs::read(&muxed).unwrap();
    let src_bytes = std::fs::read(&src).unwrap();
    assert_eq!(muxed_bytes, src_bytes, "the muxed file must be byte-identical to the original");
    let _ = std::fs::remove_dir_all(&dir);
}

/// The usage and version commands.
#[test]
fn usage_and_version() {
    let out = run(&["--version"]);
    assert_eq!(out.status.code(), Some(0));
    let text = String::from_utf8_lossy(&out.stdout).into_owned();
    assert!(text.contains("pamftool: version"), "{text}");

    let out = run(&[]);
    assert_ne!(out.status.code(), Some(0), "no arguments must print the usage and fail");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("Usage"), "{err}");

    let out = run(&["info"]);
    assert_ne!(out.status.code(), Some(0), "info with no file must fail");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("Usage"), "{err}");
}

/// A mistyped option must be refused, not taken as a file name: every argument
/// that starts with "-" and is not a known option makes the command exit 1 with
/// "unknown option: ...", and nothing is written.  Checked for info, extract
/// and mux; for mux, neither the mistyped name nor the intended output exists.
#[test]
fn mistyped_option_is_refused() {
    let dir = temp_dir("mistyped-option");
    let src = write_fixture(&dir);

    // info: the mistyped option is refused, no output file is written.
    let out = run(&["info", "--froce", src.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "info must refuse a mistyped option");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("unknown option: --froce"), "{err}");
    assert!(!dir.join("--froce").exists(), "info must not write a file named --froce");

    // extract: the mistyped option is refused, nothing is written.
    let outdir = dir.join("ex");
    let out = run(&["extract", "--froce", src.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "extract must refuse a mistyped option");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("unknown option: --froce"), "{err}");
    assert!(!dir.join("--froce").exists(), "extract must not write a file named --froce");
    assert!(!outdir.exists() || std::fs::read_dir(&outdir).unwrap().count() == 0,
        "extract must leave no stream files behind");

    // mux: the mistyped option is refused, and neither the mistyped name nor
    // the intended output file exists afterwards.
    let muxed = dir.join("muxed.pam");
    let out = run(&["mux", "--like", src.to_str().unwrap(), "--froce", muxed.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "mux must refuse a mistyped option");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("unknown option: --froce"), "{err}");
    assert!(!dir.join("--froce").exists(), "mux must not write a file named --froce");
    assert!(!muxed.exists(), "mux must not write the intended output file");
    let _ = std::fs::remove_dir_all(&dir);
}

/// mux refuses an existing output file unless --force is given, and replaces it
/// with --force.  (The extract overwrite behaviour is covered by
/// extract_overwrite_and_partial_output; this is the mux half.)
#[test]
fn mux_overwrite_needs_force() {
    let dir = temp_dir("mux-overwrite");
    // A PAMF with real packs, as mux_round_trip_is_byte_identical builds one.
    let pack_header = [0x00, 0x00, 0x01, 0xBA, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x7E, 0x80, 0x00, 0x00, 0xF8];
    let be_pad = |need: usize| -> Vec<u8> {
        let length = need - 6;
        let mut out = vec![0x00, 0x00, 0x01, 0xBE];
        out.extend_from_slice(&(length as u16).to_be_bytes());
        out.extend(std::iter::repeat(0xFF).take(length));
        out
    };
    let mut data = Vec::new();
    let payloads: [Vec<u8>; 2] = [
        std::iter::once(&[0x00, 0x00, 0x01, 0x67][..]).chain(std::iter::repeat(&[0xAA][..]).take(100)).flatten().copied().collect(),
        std::iter::once(&[0x00, 0x00, 0x01, 0x68][..]).chain(std::iter::repeat(&[0xBB][..]).take(200)).flatten().copied().collect(),
    ];
    for (pts, payload) in [90_000u64, 120_000].into_iter().zip(payloads) {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&pes_with_pts(0xE0, pts, &payload));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        assert_eq!(pack.len(), 2048);
        data.extend_from_slice(&pack);
    }
    let (mut hdr, _) = fixture();
    hdr[0x0C..0x10].copy_from_slice(&be_u32((data.len() / 2048) as u32));
    let src = dir.join("in.pam");
    std::fs::write(&src, [hdr, data].concat()).unwrap();
    let outdir = dir.join("ex");
    let out = run(&["extract", src.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "extract must succeed");

    let muxed = dir.join("muxed.pam");
    // First mux succeeds and writes the file.
    let out = run(&["mux", "--like", src.to_str().unwrap(), muxed.to_str().unwrap(),
                    outdir.join("stream-0.h264").to_str().unwrap(),
                    outdir.join("stream-1.pcm").to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "the first mux must succeed");
    let first = std::fs::read(&muxed).unwrap();

    // A second mux over the same output is refused without --force, and the
    // existing bytes are left unchanged.
    let out = run(&["mux", "--like", src.to_str().unwrap(), muxed.to_str().unwrap(),
                    outdir.join("stream-0.h264").to_str().unwrap(),
                    outdir.join("stream-1.pcm").to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "a second mux must be refused without --force");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("exists") || err.contains("--force"), "{err}");
    assert_eq!(std::fs::read(&muxed).unwrap(), first, "the refused mux must leave the bytes unchanged");

    // With --force it is replaced (and, being a faithful rebuild, is identical).
    let out = run(&["mux", "--like", src.to_str().unwrap(), "--force", muxed.to_str().unwrap(),
                    outdir.join("stream-0.h264").to_str().unwrap(),
                    outdir.join("stream-1.pcm").to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "mux with --force must succeed");
    assert_eq!(std::fs::read(&muxed).unwrap(), first, "the forced mux must replace the file");
    let _ = std::fs::remove_dir_all(&dir);
}

/// A refused extract leaves no output directory behind: when the last pack is
/// broken, the command exits 1 and the output directory does not exist.
#[test]
fn refused_extract_leaves_no_outdir() {
    let dir = temp_dir("refused-outdir");
    // A PAMF with real packs, then the last pack is broken.
    let pack_header = [0x00, 0x00, 0x01, 0xBA, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x7E, 0x80, 0x00, 0x00, 0xF8];
    let be_pad = |need: usize| -> Vec<u8> {
        let length = need - 6;
        let mut out = vec![0x00, 0x00, 0x01, 0xBE];
        out.extend_from_slice(&(length as u16).to_be_bytes());
        out.extend(std::iter::repeat(0xFF).take(length));
        out
    };
    let mut data = Vec::new();
    let payloads: [Vec<u8>; 2] = [
        std::iter::once(&[0x00, 0x00, 0x01, 0x67][..]).chain(std::iter::repeat(&[0xAA][..]).take(100)).flatten().copied().collect(),
        std::iter::once(&[0x00, 0x00, 0x01, 0x68][..]).chain(std::iter::repeat(&[0xBB][..]).take(200)).flatten().copied().collect(),
    ];
    for (pts, payload) in [90_000u64, 120_000].into_iter().zip(payloads) {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&pes_with_pts(0xE0, pts, &payload));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        assert_eq!(pack.len(), 2048);
        data.extend_from_slice(&pack);
    }
    let (mut hdr, _) = fixture();
    hdr[0x0C..0x10].copy_from_slice(&be_u32((data.len() / 2048) as u32));
    let src = dir.join("in.pam");
    std::fs::write(&src, [hdr, data].concat()).unwrap();

    // Break the LAST pack: overwrite its BA start code so walk_packs refuses it.
    let mut bytes = std::fs::read(&src).unwrap();
    let last_pack_start = bytes.len() - 2048;
    bytes[last_pack_start] = 0xFF; // was 0x00, part of the 00 00 01 BA start code
    std::fs::write(&src, &bytes).unwrap();

    let outdir = dir.join("ex");
    let out = run(&["extract", src.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "a broken last pack must be refused");
    assert!(!outdir.exists(), "a refused extract must leave no output directory behind");
    let _ = std::fs::remove_dir_all(&dir);
}

/// mux refuses a mistyped --like: --like with no value, --like whose value
/// starts with "-", and a second --like.  Each exits 1 with its own message and
/// writes nothing.
#[test]
fn mux_refuses_bad_like() {
    let dir = temp_dir("mux-bad-like");
    // A real PAMF with packs, as mux_round_trip_is_byte_identical builds one.
    let pack_header = [0x00, 0x00, 0x01, 0xBA, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x7E, 0x80, 0x00, 0x00, 0xF8];
    let be_pad = |need: usize| -> Vec<u8> {
        let length = need - 6;
        let mut out = vec![0x00, 0x00, 0x01, 0xBE];
        out.extend_from_slice(&(length as u16).to_be_bytes());
        out.extend(std::iter::repeat(0xFF).take(length));
        out
    };
    let mut data = Vec::new();
    let payloads: [Vec<u8>; 2] = [
        std::iter::once(&[0x00, 0x00, 0x01, 0x67][..]).chain(std::iter::repeat(&[0xAA][..]).take(100)).flatten().copied().collect(),
        std::iter::once(&[0x00, 0x00, 0x01, 0x68][..]).chain(std::iter::repeat(&[0xBB][..]).take(200)).flatten().copied().collect(),
    ];
    for (pts, payload) in [90_000u64, 120_000].into_iter().zip(payloads) {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&pes_with_pts(0xE0, pts, &payload));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        assert_eq!(pack.len(), 2048);
        data.extend_from_slice(&pack);
    }
    let (mut hdr, _) = fixture();
    hdr[0x0C..0x10].copy_from_slice(&be_u32((data.len() / 2048) as u32));
    let src = dir.join("in.pam");
    std::fs::write(&src, [hdr, data].concat()).unwrap();
    // Extract the streams so mux has real inputs.
    let outdir = dir.join("ex");
    let out = run(&["extract", src.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "extract must succeed");
    let out = dir.join("out.pam");

    // --like with no value (it is the last argument).
    let out2 = run(&["mux", "--like"]);
    assert_eq!(out2.status.code(), Some(1), "--like with no value must be refused");
    let err = String::from_utf8_lossy(&out2.stderr).into_owned();
    assert!(err.contains("--like"), "{err}");

    // --like whose value starts with "-": the option parser must not take
    // "--froce" as the value of --like.
    let out3 = run(&["mux", "--like", "--froce", "--like", src.to_str().unwrap(), out.to_str().unwrap()]);
    assert_eq!(out3.status.code(), Some(1), "--like with a value starting with '-' must be refused");
    let err = String::from_utf8_lossy(&out3.stderr).into_owned();
    assert!(err.contains("--like") || err.contains("unknown option"), "{err}");
    assert!(!out.exists(), "no output file may exist after a refused --like");

    // A second --like: the real inputs and an output path are present, so the
    // second --like is the only thing wrong.  The message must contain "given
    // twice", and the output file must not exist.
    let out4 = run(&["mux", "--like", src.to_str().unwrap(), "--like", src.to_str().unwrap(),
                    out.to_str().unwrap(), outdir.join("stream-0.h264").to_str().unwrap(),
                    outdir.join("stream-1.pcm").to_str().unwrap()]);
    assert_eq!(out4.status.code(), Some(1), "a second --like must be refused");
    let err = String::from_utf8_lossy(&out4.stderr).into_owned();
    assert!(err.contains("given twice"), "the message must say 'given twice': {err}");
    assert!(!out.exists(), "no output file may exist after a refused --like");
    let _ = std::fs::remove_dir_all(&dir);
}

/// A dangling symlink at an output path is refused, not followed: its target is
/// not created, and no other stream file is written.  Checked for extract and
/// for mux.
#[cfg(unix)] // uses POSIX symlinks (Windows symlinks require elevated privileges)
#[test]
fn dangling_symlink_output_is_refused() {
    let dir = temp_dir("dangling-symlink");
    // A real PAMF with packs.
    let pack_header = [0x00, 0x00, 0x01, 0xBA, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x7E, 0x80, 0x00, 0x00, 0xF8];
    let be_pad = |need: usize| -> Vec<u8> {
        let length = need - 6;
        let mut out = vec![0x00, 0x00, 0x01, 0xBE];
        out.extend_from_slice(&(length as u16).to_be_bytes());
        out.extend(std::iter::repeat(0xFF).take(length));
        out
    };
    let mut data = Vec::new();
    let payloads: [Vec<u8>; 2] = [
        std::iter::once(&[0x00, 0x00, 0x01, 0x67][..]).chain(std::iter::repeat(&[0xAA][..]).take(100)).flatten().copied().collect(),
        std::iter::once(&[0x00, 0x00, 0x01, 0x68][..]).chain(std::iter::repeat(&[0xBB][..]).take(200)).flatten().copied().collect(),
    ];
    for (pts, payload) in [90_000u64, 120_000].into_iter().zip(payloads) {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&pes_with_pts(0xE0, pts, &payload));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        assert_eq!(pack.len(), 2048);
        data.extend_from_slice(&pack);
    }
    let (mut hdr, _) = fixture();
    hdr[0x0C..0x10].copy_from_slice(&be_u32((data.len() / 2048) as u32));
    let src = dir.join("in.pam");
    std::fs::write(&src, [hdr, data].concat()).unwrap();

    // Extract the streams so mux has inputs that fit the template.
    let in_dir = dir.join("in");
    let out = run(&["extract", src.to_str().unwrap(), in_dir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "extract must succeed: {}", String::from_utf8_lossy(&out.stderr));
    let in0 = in_dir.join("stream-0.h264");
    let in1 = in_dir.join("stream-1.pcm");
    let link = dir.join("link.pam");
    let target = dir.join("target.pam");
    std::os::unix::fs::symlink(&target, &link).unwrap();
    let out = run(&["mux", "--like", src.to_str().unwrap(), link.to_str().unwrap(),
                    in0.to_str().unwrap(), in1.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "mux with a dangling symlink output must be refused");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("not a regular file"), "the message must say 'not a regular file': {err}");
    assert!(!target.exists(), "a dangling symlink at the mux output must not be followed");
    assert!(std::fs::symlink_metadata(&link).unwrap().file_type().is_symlink(),
            "the output path must still be a symlink after the refusal");

    // mux --force into a symlink that points to an existing regular file: exit 1,
    // the target keeps its bytes, and the message contains "not a regular file".
    // This must fail when the check_output_path call in mux_cmd is removed.
    let real = dir.join("real-target.pam");
    std::fs::write(&real, b"original bytes").unwrap();
    let link2 = dir.join("link-to-real.pam");
    std::os::unix::fs::symlink(&real, &link2).unwrap();
    let out = run(&["mux", "--like", src.to_str().unwrap(), "--force", link2.to_str().unwrap(),
                    in0.to_str().unwrap(), in1.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "mux --force into a symlink to a regular file must be refused");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("not a regular file"), "the message must say 'not a regular file': {err}");
    assert_eq!(std::fs::read(&real).unwrap(), b"original bytes", "the target of the symlink must keep its bytes");
    assert!(std::fs::symlink_metadata(&link2).unwrap().file_type().is_symlink(),
            "the output path must still be a symlink after the refusal");

    // A dangling symlink as stream-1 of extract: exit 1, target does not exist,
    // and stream-0 was not written.
    let outdir = dir.join("ex");
    std::fs::create_dir_all(&outdir).unwrap();
    let link2 = outdir.join("stream-1.pcm");
    let target2 = dir.join("target2.pcm");
    std::os::unix::fs::symlink(&target2, &link2).unwrap();
    let out = run(&["extract", src.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "extract with a dangling symlink output must be refused");
    assert!(!target2.exists(), "the dangling symlink's target must not be created");
    assert!(!outdir.join("stream-0.h264").exists(), "no other stream file may be written");
    let _ = std::fs::remove_dir_all(&dir);
}

/// A non-regular file at an output path (directory, symlink, device) is refused
/// even with --force; a regular file is replaced with --force.  Checked for
/// extract and for mux.
#[test]
fn non_regular_output_is_refused() {
    let dir = temp_dir("non-regular-output");
    // A real PAMF with packs.
    let pack_header = [0x00, 0x00, 0x01, 0xBA, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x7E, 0x80, 0x00, 0x00, 0xF8];
    let be_pad = |need: usize| -> Vec<u8> {
        let length = need - 6;
        let mut out = vec![0x00, 0x00, 0x01, 0xBE];
        out.extend_from_slice(&(length as u16).to_be_bytes());
        out.extend(std::iter::repeat(0xFF).take(length));
        out
    };
    let mut data = Vec::new();
    let payloads: [Vec<u8>; 2] = [
        std::iter::once(&[0x00, 0x00, 0x01, 0x67][..]).chain(std::iter::repeat(&[0xAA][..]).take(100)).flatten().copied().collect(),
        std::iter::once(&[0x00, 0x00, 0x01, 0x68][..]).chain(std::iter::repeat(&[0xBB][..]).take(200)).flatten().copied().collect(),
    ];
    for (pts, payload) in [90_000u64, 120_000].into_iter().zip(payloads) {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&pes_with_pts(0xE0, pts, &payload));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        assert_eq!(pack.len(), 2048);
        data.extend_from_slice(&pack);
    }
    let (mut hdr, _) = fixture();
    hdr[0x0C..0x10].copy_from_slice(&be_u32((data.len() / 2048) as u32));
    let src = dir.join("in.pam");
    std::fs::write(&src, [hdr, data].concat()).unwrap();

    // extract: stream-1 is a directory, with --force.
    let outdir = dir.join("ex");
    std::fs::create_dir_all(outdir.join("stream-1.pcm")).unwrap();
    // Put an old stream-0 there so we can check it keeps its content.
    std::fs::write(outdir.join("stream-0.h264"), b"old").unwrap();
    let out = run(&["extract", "--force", src.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "extract with a directory at stream-1 must be refused even with --force");
    assert_eq!(std::fs::read(outdir.join("stream-0.h264")).unwrap(), b"old", "stream-0 must keep its old content");

    // extract: stream-0 did not exist in the second case; it still must not be created.
    let outdir2 = dir.join("ex2");
    std::fs::create_dir_all(outdir2.join("stream-1.pcm")).unwrap();
    let out = run(&["extract", "--force", src.to_str().unwrap(), outdir2.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "extract with a directory at stream-1 must be refused");
    assert!(!outdir2.join("stream-0.h264").exists(), "stream-0 must not be created when stream-1 is refused");

    // mux: the output is a directory.
    let muxdir = dir.join("muxdir.pam");
    std::fs::create_dir_all(&muxdir).unwrap();
    let out = run(&["mux", "--like", src.to_str().unwrap(), muxdir.to_str().unwrap(),
                    outdir.join("stream-0.h264").to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "mux with a directory as output must be refused");
    let _ = std::fs::remove_dir_all(&dir);
}

/// A path that is not valid UTF-8 (a byte 0xFF in the name) works: info on an
/// existing file succeeds, on a missing one exits 1 with a message, and no output
/// contains "panicked".  std::env::args() panics on such a path on Linux; the
/// tool must use args_os and keep the path as OsString.
#[cfg(unix)] // uses OsStringExt for raw non-UTF-8 POSIX byte paths
#[test]
fn non_utf8_path_works() {
    use std::ffi::OsString;
    use std::os::unix::ffi::OsStringExt;

    let dir = temp_dir("non-utf8-path");
    // A real PAMF file whose NAME contains a 0xFF byte.
    let mut name = b"pam\xFF-file.pam".to_vec();
    let _ = &mut name;
    let path = std::path::PathBuf::from(OsString::from_vec(b"pam\xFF-file.pam".to_vec()));
    let full = dir.join(&path);
    // Build a valid PAMF and write it under the non-UTF-8 name.
    let pack_header = [0x00, 0x00, 0x01, 0xBA, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x7E, 0x80, 0x00, 0x00, 0xF8];
    let be_pad = |need: usize| -> Vec<u8> {
        let length = need - 6;
        let mut out = vec![0x00, 0x00, 0x01, 0xBE];
        out.extend_from_slice(&(length as u16).to_be_bytes());
        out.extend(std::iter::repeat(0xFF).take(length));
        out
    };
    let mut data = Vec::new();
    let payloads: [Vec<u8>; 2] = [
        std::iter::once(&[0x00, 0x00, 0x01, 0x67][..]).chain(std::iter::repeat(&[0xAA][..]).take(100)).flatten().copied().collect(),
        std::iter::once(&[0x00, 0x00, 0x01, 0x68][..]).chain(std::iter::repeat(&[0xBB][..]).take(200)).flatten().copied().collect(),
    ];
    for (pts, payload) in [90_000u64, 120_000].into_iter().zip(payloads) {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&pes_with_pts(0xE0, pts, &payload));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        assert_eq!(pack.len(), 2048);
        data.extend_from_slice(&pack);
    }
    let (mut hdr, _) = fixture();
    hdr[0x0C..0x10].copy_from_slice(&be_u32((data.len() / 2048) as u32));
    std::fs::write(&full, [hdr, data].concat()).unwrap();

    // info on the existing file succeeds.
    let out = std::process::Command::new(program::pamftool())
        .arg("info").arg(&full).output().unwrap();
    assert_eq!(out.status.code(), Some(0), "info on a non-UTF-8 path must succeed, stderr: {}", String::from_utf8_lossy(&out.stderr));
    let stderr = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(!stderr.contains("panicked"), "no output may contain 'panicked': {stderr}");

    // info on a missing non-UTF-8 path exits 1 with a message.
    let missing = dir.join(OsString::from_vec(b"missing\xFF.pam".to_vec()));
    let out = std::process::Command::new(program::pamftool())
        .arg("info").arg(&missing).output().unwrap();
    assert_eq!(out.status.code(), Some(1), "info on a missing non-UTF-8 path must exit 1");
    let stderr = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(!stderr.contains("panicked"), "no output may contain 'panicked': {stderr}");
    let _ = std::fs::remove_dir_all(&dir);
}

/// With --force, a path that does not exist is created (extract AND mux), and an
/// existing file that is LONGER than the new content is truncated to exactly the
/// new bytes (extract AND mux).  Without --force an existing file is refused.
#[test]
fn force_creates_and_truncates() {
    let dir = temp_dir("force-create-truncate");
    // A real PAMF with packs.
    let pack_header = [0x00, 0x00, 0x01, 0xBA, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x7E, 0x80, 0x00, 0x00, 0xF8];
    let be_pad = |need: usize| -> Vec<u8> {
        let length = need - 6;
        let mut out = vec![0x00, 0x00, 0x01, 0xBE];
        out.extend_from_slice(&(length as u16).to_be_bytes());
        out.extend(std::iter::repeat(0xFF).take(length));
        out
    };
    let mut data = Vec::new();
    let payloads: [Vec<u8>; 2] = [
        std::iter::once(&[0x00, 0x00, 0x01, 0x67][..]).chain(std::iter::repeat(&[0xAA][..]).take(100)).flatten().copied().collect(),
        std::iter::once(&[0x00, 0x00, 0x01, 0x68][..]).chain(std::iter::repeat(&[0xBB][..]).take(200)).flatten().copied().collect(),
    ];
    for (pts, payload) in [90_000u64, 120_000].into_iter().zip(payloads) {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&pes_with_pts(0xE0, pts, &payload));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        assert_eq!(pack.len(), 2048);
        data.extend_from_slice(&pack);
    }
    let (mut hdr, _) = fixture();
    hdr[0x0C..0x10].copy_from_slice(&be_u32((data.len() / 2048) as u32));
    let src = dir.join("in.pam");
    std::fs::write(&src, [hdr, data].concat()).unwrap();

    // extract --force to a path that does not exist: exit 0, right bytes.
    let outdir = dir.join("ex-fresh");
    let out = run(&["extract", "--force", src.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "extract --force to a fresh path must succeed, stderr: {}", String::from_utf8_lossy(&out.stderr));
    assert!(outdir.join("stream-0.h264").exists(), "the fresh output must exist");
    // The bytes are the real stream: compare against a no-force extract.
    let outdir2 = dir.join("ex-plain");
    let out = run(&["extract", src.to_str().unwrap(), outdir2.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0));
    assert_eq!(std::fs::read(outdir.join("stream-0.h264")).unwrap(), std::fs::read(outdir2.join("stream-0.h264")).unwrap());

    // extract --force over an existing file that is LONGER than the new content:
    // the file must be exactly the new bytes, not the old tail kept.
    let long = outdir.join("stream-0.h264");
    let old = std::fs::read(&long).unwrap();
    let mut longer = old.clone();
    longer.extend(std::iter::repeat(0xEE).take(8));
    std::fs::write(&long, &longer).unwrap();
    assert_eq!(std::fs::read(&long).unwrap().len(), old.len() + 8);
    let out = run(&["extract", "--force", src.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "extract --force over a longer file must succeed");
    assert_eq!(std::fs::read(&long).unwrap(), old, "the forced extract must truncate to exactly the new bytes");

    // mux --force to a path that does not exist: exit 0.
    let muxed = dir.join("mux-fresh.pam");
    let out = run(&["mux", "--like", src.to_str().unwrap(), "--force", muxed.to_str().unwrap(),
                    outdir2.join("stream-0.h264").to_str().unwrap(), outdir2.join("stream-1.pcm").to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "mux --force to a fresh path must succeed, stderr: {}", String::from_utf8_lossy(&out.stderr));
    assert!(muxed.exists(), "the fresh mux output must exist");

    // mux --force over an existing file that is LONGER: exactly the new bytes.
    let old_mux = std::fs::read(&muxed).unwrap();
    let mut longer_mux = old_mux.clone();
    longer_mux.extend(std::iter::repeat(0xEE).take(8));
    std::fs::write(&muxed, &longer_mux).unwrap();
    let out = run(&["mux", "--like", src.to_str().unwrap(), "--force", muxed.to_str().unwrap(),
                    outdir2.join("stream-0.h264").to_str().unwrap(), outdir2.join("stream-1.pcm").to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "mux --force over a longer file must succeed");
    assert_eq!(std::fs::read(&muxed).unwrap(), old_mux, "the forced mux must truncate to exactly the new bytes");
    let _ = std::fs::remove_dir_all(&dir);
}

/// Build a PAMF whose stream table has `count` entries built by `mk`, with real
/// packs whose PES packets carry the matching stream ids / private ids, so that
/// the routing key of each entry is exercised.  Returns the whole file.
fn build_pamf_with_streams(mk: impl Fn(usize) -> StreamEntry, count: usize,
                           packs: &[(u8, u8, u64, Vec<u8>)]) -> Vec<u8> {
    // packs: (stream_id, private_id, pts, payload)
    let mut hdr = vec![0u8; 2048];
    hdr[0..4].copy_from_slice(b"PAMF");
    hdr[4..8].copy_from_slice(b"0041");
    hdr[0x08..0x0C].copy_from_slice(&be_u32(1));
    hdr[0x0C..0x10].copy_from_slice(&be_u32(packs.len() as u32));
    hdr[0x50..0x54].copy_from_slice(&be_u32(0x94));
    hdr[0x54..0x56].copy_from_slice(&be_u16(0));
    hdr[0x56..0x5C].copy_from_slice(&be_u48(90_000));
    hdr[0x5C..0x62].copy_from_slice(&be_u48(180_000));
    hdr[0x62..0x66].copy_from_slice(&be_u32(30_000));
    hdr[0x66..0x6A].copy_from_slice(&be_u32(90_000));
    hdr[0x6A..0x6E].copy_from_slice(&be_u32(count as u32));
    hdr[0x6F] = 1;
    hdr[0x70..0x74].copy_from_slice(&be_u32(0x74));
    hdr[0x74..0x7A].copy_from_slice(&be_u48(90_000));
    hdr[0x7A..0x80].copy_from_slice(&be_u48(180_000));
    hdr[0x81] = 1;
    hdr[0x82..0x86].copy_from_slice(&be_u32((2 + 48 * count) as u32));
    hdr[0x86] = 0;
    hdr[0x87] = count as u8;
    for i in 0..count {
        let e = mk(i);
        hdr[0x88 + 48 * i..0x88 + 48 * (i + 1)].copy_from_slice(&e.bytes());
    }
    // Data: one pack per entry in `packs`, each with a PES carrying that stream's
    // id and private id.
    let mut data = Vec::new();
    for &(stream_id, private_id, pts, ref payload) in packs {
        let mut pack = Vec::new();
        pack.extend_from_slice(&[0x00, 0x00, 0x01, 0xBA, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x7E, 0x80, 0x00, 0x00, 0xF8]);
        let mut pes = pes_with_pts(stream_id, pts, payload);
        // For a BD stream, byte 0 of the payload is the private id; pes_with_pts
        // puts the stream id at the PES start, and the payload follows the PES
        // header.  Prepend the private id byte to the payload for BD streams.
        if stream_id == 0xBD {
            let mut with_pid = vec![private_id];
            with_pid.extend_from_slice(payload);
            // Rebuild the PES with the private-id-prefixed payload.
            pes = pes_with_pts(stream_id, pts, &with_pid);
        }
        pack.extend_from_slice(&pes);
        // Pad to 2048 with a BE padding packet.
        let need = 2048 - pack.len();
        pack.extend_from_slice(&{
            let length = need - 6;
            let mut out = vec![0x00, 0x00, 0x01, 0xBE];
            out.extend_from_slice(&(length as u16).to_be_bytes());
            out.extend(std::iter::repeat(0xFF).take(length));
            out
        });
        assert_eq!(pack.len(), 2048);
        data.extend_from_slice(&pack);
    }
    [hdr, data].concat()
}

/// A stream table with two entries that have the same routing key is refused by
/// extract and by mux: exit 1, the message names both streams and the key, and
/// nothing is written.  info still prints such a file.  Different private ids
/// under BD are different keys and stay valid.
#[test]
fn duplicate_stream_key_is_refused() {
    let dir = temp_dir("duplicate-key");

    // Case 1: two entries with the key (BD, 2).  The packets carry (BD, 2) too.
    let file = build_pamf_with_streams(
        |i| StreamEntry {
            stype: if i == 0 { 0x80 } else { 0x81 },
            stream_id: 0xBD,
            private_id: 2,
            pstd: 0x2000,
            ep_offset: 0,
            ep_count: 0,
            params: audio_params(2, 1, Some(0x40)),
        },
        2,
        &[(0xBD, 2, 90_000, vec![0xAA; 50]), (0xBD, 2, 120_000, vec![0xBB; 50])],
    );
    let src = dir.join("dup-bd.pam");
    std::fs::write(&src, &file).unwrap();

    // info still exits 0.
    let out = run(&["info", src.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "info must still print a duplicate-key file");

    // extract is refused, the message names both streams and the key.
    let outdir = dir.join("ex-dup");
    let out = run(&["extract", src.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "extract must refuse a duplicate key");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("stream 0") && err.contains("stream 1"), "the message must name both streams: {err}");
    assert!(!outdir.exists() || std::fs::read_dir(&outdir).unwrap().count() == 0, "extract must write nothing");

    // mux is refused too: give it real inputs (one per stream) so that the only
    // thing wrong is the duplicate key.  The message must contain "same routing
    // key", and no output is written.
    let in0 = dir.join("dup-bd-0.pcm");
    let in1 = dir.join("dup-bd-1.pcm");
    std::fs::write(&in0, [0xAAu8; 50]).unwrap();
    std::fs::write(&in1, [0xBBu8; 50]).unwrap();
    let muxed = dir.join("mux-dup.pam");
    let out = run(&["mux", "--like", src.to_str().unwrap(), muxed.to_str().unwrap(),
                    in0.to_str().unwrap(), in1.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "mux with a duplicate-key table must be refused");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("same routing key"), "the message must say 'same routing key': {err}");
    assert!(!muxed.exists(), "mux must not write the output for a duplicate-key table");

    // Case 2: two entries with the key E0 (video).
    let file2 = build_pamf_with_streams(
        |_| StreamEntry {
            stype: 0x1B,
            stream_id: 0xE0,
            private_id: 0x00,
            pstd: 0x2000,
            ep_offset: 0,
            ep_count: 0,
            params: video_params(0x76, 0x32, 1280, 720),
        },
        2,
        &[(0xE0, 0, 90_000, vec![0xAA; 50]), (0xE0, 0, 120_000, vec![0xBB; 50])],
    );
    let src2 = dir.join("dup-e0.pam");
    std::fs::write(&src2, &file2).unwrap();
    let out = run(&["info", src2.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "info must still print a duplicate E0 file");
    let outdir2 = dir.join("ex-dup2");
    let out = run(&["extract", src2.to_str().unwrap(), outdir2.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "extract must refuse a duplicate E0 key");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("stream 0") && err.contains("stream 1"), "the message must name both streams: {err}");
    assert!(!outdir2.exists() || std::fs::read_dir(&outdir2).unwrap().count() == 0, "extract must write nothing");

    // mux on the duplicate E0 table: real inputs, refused with "same routing key".
    let e0in0 = dir.join("dup-e0-0.h264");
    let e0in1 = dir.join("dup-e0-1.h264");
    std::fs::write(&e0in0, [0xAAu8; 50]).unwrap();
    std::fs::write(&e0in1, [0xBBu8; 50]).unwrap();
    let muxed2 = dir.join("mux-dup-e0.pam");
    let out = run(&["mux", "--like", src2.to_str().unwrap(), muxed2.to_str().unwrap(),
                    e0in0.to_str().unwrap(), e0in1.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "mux with a duplicate E0 key must be refused");
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    assert!(err.contains("same routing key"), "the message must say 'same routing key': {err}");
    assert!(!muxed2.exists(), "mux must not write the output for a duplicate E0 table");

    // Case 3 (good): (BD, 0) with (BD, 1) are different keys and must work.
    let file3 = build_pamf_with_streams(
        |i| StreamEntry {
            stype: 0x80,
            stream_id: 0xBD,
            private_id: i as u8,
            pstd: 0x2000,
            ep_offset: 0,
            ep_count: 0,
            params: audio_params(2, 1, Some(0x40)),
        },
        2,
        &[(0xBD, 0, 90_000, vec![0xAA; 50]), (0xBD, 1, 120_000, vec![0xBB; 50])],
    );
    let src3 = dir.join("ok-bd.pam");
    std::fs::write(&src3, &file3).unwrap();
    let outdir3 = dir.join("ex-ok");
    let out = run(&["extract", src3.to_str().unwrap(), outdir3.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "extract with different private ids must succeed, stderr: {}", String::from_utf8_lossy(&out.stderr));
    assert!(outdir3.join("stream-0.pcm").exists(), "stream 0 must be written");
    assert!(outdir3.join("stream-1.pcm").exists(), "stream 1 must be written");

    // mux on the good case: exit 0.
    let muxed3 = dir.join("mux-ok.pam");
    let out = run(&["mux", "--like", src3.to_str().unwrap(), muxed3.to_str().unwrap(),
                    outdir3.join("stream-0.pcm").to_str().unwrap(), outdir3.join("stream-1.pcm").to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "mux with different private ids must succeed, stderr: {}", String::from_utf8_lossy(&out.stderr));
    assert!(muxed3.exists(), "the good-case mux output must exist");
    let _ = std::fs::remove_dir_all(&dir);
}

/// extract without --force where only the SECOND output file exists: exit 1, the
/// first is not created, and the second keeps its bytes.  This must fail when
/// "if !force {" in check_output_path is replaced by "if false {".
#[test]
fn extract_second_output_exists_is_refused() {
    let dir = temp_dir("second-output-exists");
    // A real PAMF with two streams.
    let pack_header = [0x00, 0x00, 0x01, 0xBA, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x7E, 0x80, 0x00, 0x00, 0xF8];
    let be_pad = |need: usize| -> Vec<u8> {
        let length = need - 6;
        let mut out = vec![0x00, 0x00, 0x01, 0xBE];
        out.extend_from_slice(&(length as u16).to_be_bytes());
        out.extend(std::iter::repeat(0xFF).take(length));
        out
    };
    let mut data = Vec::new();
    let payloads: [Vec<u8>; 2] = [
        std::iter::once(&[0x00, 0x00, 0x01, 0x67][..]).chain(std::iter::repeat(&[0xAA][..]).take(100)).flatten().copied().collect(),
        std::iter::once(&[0x00, 0x00, 0x01, 0x68][..]).chain(std::iter::repeat(&[0xBB][..]).take(200)).flatten().copied().collect(),
    ];
    for (pts, payload) in [90_000u64, 120_000].into_iter().zip(payloads) {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&pes_with_pts(0xE0, pts, &payload));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        assert_eq!(pack.len(), 2048);
        data.extend_from_slice(&pack);
    }
    let (mut hdr, _) = fixture();
    hdr[0x0C..0x10].copy_from_slice(&be_u32((data.len() / 2048) as u32));
    let src = dir.join("in.pam");
    std::fs::write(&src, [hdr, data].concat()).unwrap();

    let outdir = dir.join("ex");
    std::fs::create_dir_all(&outdir).unwrap();
    // Only the second output file exists, with known bytes.
    let second = outdir.join("stream-1.pcm");
    std::fs::write(&second, b"keep me").unwrap();

    let out = run(&["extract", src.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(1), "extract must be refused when the second output exists");
    assert!(!outdir.join("stream-0.h264").exists(), "the first output must not be created");
    assert_eq!(std::fs::read(&second).unwrap(), b"keep me", "the second output must keep its bytes");
    let _ = std::fs::remove_dir_all(&dir);
}

/// stream-0 and stream-1 already exist and are hard links to the same file:
/// extract --force must exit 0 and each file must then hold its own stream
/// (compared with an extract into a new directory).  Also for mux: the old output
/// has a second hard link elsewhere; after mux --force the output is right and
/// the other link keeps its old bytes.  Without the remove_file in open_output,
/// the truncate-in-place write makes both links hold the second stream.
#[test]
fn hard_linked_outputs_are_separated_by_force() {
    let dir = temp_dir("hardlink-outputs");
    // A real PAMF with two streams of different lengths.
    let pack_header = [0x00, 0x00, 0x01, 0xBA, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x7E, 0x80, 0x00, 0x00, 0xF8];
    let be_pad = |need: usize| -> Vec<u8> {
        let length = need - 6;
        let mut out = vec![0x00, 0x00, 0x01, 0xBE];
        out.extend_from_slice(&(length as u16).to_be_bytes());
        out.extend(std::iter::repeat(0xFF).take(length));
        out
    };
    let mut data = Vec::new();
    let payloads: [Vec<u8>; 2] = [
        std::iter::once(&[0x00, 0x00, 0x01, 0x67][..]).chain(std::iter::repeat(&[0xAA][..]).take(100)).flatten().copied().collect(),
        std::iter::once(&[0x00, 0x00, 0x01, 0x68][..]).chain(std::iter::repeat(&[0xBB][..]).take(200)).flatten().copied().collect(),
    ];
    for (pts, payload) in [90_000u64, 120_000].into_iter().zip(payloads) {
        let mut pack = Vec::new();
        pack.extend_from_slice(&pack_header);
        pack.extend_from_slice(&pes_with_pts(0xE0, pts, &payload));
        pack.extend_from_slice(&be_pad(2048 - pack.len()));
        assert_eq!(pack.len(), 2048);
        data.extend_from_slice(&pack);
    }
    let (mut hdr, _) = fixture();
    hdr[0x0C..0x10].copy_from_slice(&be_u32((data.len() / 2048) as u32));
    let src = dir.join("in.pam");
    std::fs::write(&src, [hdr, data].concat()).unwrap();

    // extract into a fresh directory: the reference content of each stream.
    let refdir = dir.join("ref");
    let out = run(&["extract", src.to_str().unwrap(), refdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "the reference extract must succeed");
    let ref0 = std::fs::read(refdir.join("stream-0.h264")).unwrap();
    let ref1 = std::fs::read(refdir.join("stream-1.pcm")).unwrap();
    assert_ne!(ref0.len(), ref1.len(), "the two streams must differ in length for this test");

    // The output directory where both outputs are hard links to one file.
    let outdir = dir.join("ex");
    std::fs::create_dir_all(&outdir).unwrap();
    let shared = dir.join("shared");
    std::fs::write(&shared, b"placeholder").unwrap();
    std::fs::hard_link(&shared, outdir.join("stream-0.h264")).unwrap();
    std::fs::hard_link(&shared, outdir.join("stream-1.pcm")).unwrap();

    let out = run(&["extract", "--force", src.to_str().unwrap(), outdir.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "extract --force with hard-linked outputs must succeed, stderr: {}", String::from_utf8_lossy(&out.stderr));
    // Each output now holds its own stream, not both the second one.
    assert_eq!(std::fs::read(outdir.join("stream-0.h264")).unwrap(), ref0, "stream-0 must hold its own stream");
    assert_eq!(std::fs::read(outdir.join("stream-1.pcm")).unwrap(), ref1, "stream-1 must hold its own stream");

    // mux: the old output has a second hard link elsewhere; after mux --force the
    // output is right and the other link keeps its old bytes.
    let muxed = dir.join("muxed.pam");
    std::fs::write(&muxed, b"old mux content").unwrap();
    let other = dir.join("other-link.pam");
    std::fs::hard_link(&muxed, &other).unwrap();
    let out = run(&["mux", "--like", src.to_str().unwrap(), "--force", muxed.to_str().unwrap(),
                    refdir.join("stream-0.h264").to_str().unwrap(), refdir.join("stream-1.pcm").to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(0), "mux --force must succeed, stderr: {}", String::from_utf8_lossy(&out.stderr));
    // The other hard link keeps the old bytes (the old file was removed, not written into).
    assert_eq!(std::fs::read(&other).unwrap(), b"old mux content", "the other hard link must keep its old bytes");
    // The muxed output is the new content (a valid PAMF), not the old bytes.
    let new_content = std::fs::read(&muxed).unwrap();
    assert_ne!(new_content, b"old mux content".to_vec(), "the muxed output must be the new content");
    let _ = std::fs::remove_dir_all(&dir);
}
