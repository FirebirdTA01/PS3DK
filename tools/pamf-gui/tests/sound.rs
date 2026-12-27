//! Tests of the sound input: a WAV file and its raw twin give the same LPCM.

use pamf_gui::sound::Sound;

/// Left and right differ, with negative and extreme values.
fn samples(frames: usize) -> Vec<[i16; 2]> {
    (0..frames as i32)
        .map(|i| match i {
            0 => [i16::MIN, i16::MAX],
            1 => [-1, 1],
            _ => [(i * 257 % 60_000 - 30_000) as i16, (12_345 - i * 91 % 24_000) as i16],
        })
        .collect()
}

fn raw(s: &[[i16; 2]]) -> Vec<u8> {
    s.iter().flatten().flat_map(|v| v.to_be_bytes()).collect()
}

fn part(id: &[u8; 4], body: &[u8]) -> Vec<u8> {
    let mut v = [&id[..], &(body.len() as u32).to_le_bytes(), body].concat();
    v.resize(v.len().next_multiple_of(2), 0);
    v
}

fn format(tag: u16, channels: u16, rate: u32, bits: u16) -> Vec<u8> {
    let align = channels * bits / 8;
    let mut v = Vec::new();
    v.extend([tag.to_le_bytes(), channels.to_le_bytes()].concat());
    v.extend([rate.to_le_bytes(), (rate * u32::from(align)).to_le_bytes()].concat());
    v.extend([align.to_le_bytes(), bits.to_le_bytes()].concat());
    v
}

fn extensible(valid: u16, speakers: u32, subformat: u8) -> Vec<u8> {
    let mut v = format(0xFFFE, 2, 48_000, 16);
    v.extend([22u16.to_le_bytes(), valid.to_le_bytes()].concat());
    v.extend(speakers.to_le_bytes());
    v.extend([subformat, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71]);
    v
}

fn wav(parts: &[Vec<u8>]) -> Vec<u8> {
    let body = parts.concat();
    [&b"RIFF"[..], &(body.len() as u32 + 4).to_le_bytes(), b"WAVE", &body].concat()
}

fn data(s: &[[i16; 2]]) -> Vec<u8> {
    part(b"data", &s.iter().flatten().flat_map(|v| v.to_le_bytes()).collect::<Vec<_>>())
}

#[test]
fn a_wav_gives_the_bytes_of_its_raw_twin() {
    let s = samples(480);
    let twin = Sound::read(raw(&s), false).unwrap();
    assert!(!twin.from_wav);
    assert_eq!((twin.frames(), &twin.lpcm[..8]), (480, &[0x80, 0, 0x7F, 0xFF, 0xFF, 0xFF, 0, 1][..]));
    let plain = part(b"fmt ", &format(1, 2, 48_000, 16));
    for parts in [
        vec![plain.clone(), data(&s)],
        // A part of odd size before the samples, another one behind them.
        vec![part(b"LIST", b"odd"), plain, data(&s), part(b"LIST", b"end")],
        vec![part(b"fmt ", &extensible(16, 3, 1)), data(&s)],
        vec![part(b"fmt ", &extensible(16, 0, 1)), data(&s)],
    ] {
        let sound = Sound::read(wav(&parts), true).unwrap();
        assert!(sound.from_wav);
        assert_eq!(sound.lpcm, twin.lpcm);
    }
}

#[test]
fn other_wav_files_are_refused_by_name() {
    let s = samples(240);
    let with = |f: Vec<u8>| wav(&[part(b"fmt ", &f), data(&s)]);
    let mut short = extensible(16, 3, 1);
    short.truncate(30);
    let mut align = format(1, 2, 48_000, 16);
    align[12] = 6;
    let mut cut = with(format(1, 2, 48_000, 16));
    cut.pop();
    for (file, want) in [
        (with(format(3, 2, 48_000, 32)), "not PCM (format 0x3)"),
        (with(format(1, 1, 48_000, 16)), "1 channels"),
        (with(format(1, 6, 48_000, 16)), "6 channels"),
        (with(format(1, 2, 44_100, 16)), "44100 Hz"),
        (with(format(1, 2, 48_000, 24)), "24 bits"),
        (with(extensible(16, 3, 3)), "names another format"),
        (with(extensible(12, 3, 1)), "12 valid bits"),
        (with(extensible(16, 0x30, 1)), "speakers"),
        (with(short), "cut short"),
        (with(align), "6 bytes per frame"),
        (cut, "cut short"),
        (wav(&[data(&s)]), "no format description"),
        (wav(&[part(b"fmt ", &format(1, 2, 48_000, 16))]), "no samples"),
        (wav(&[part(b"fmt ", &format(1, 2, 48_000, 16)), data(&[])]), "empty"),
        (raw(&s), "no RIFF/WAVE header"),
    ] {
        let got = Sound::read(file, true).unwrap_err();
        assert!(got.contains(want), "expected {want:?} in {got:?}");
    }
}

#[test]
fn a_partial_unit_names_the_missing_samples() {
    for (frames, add, cut) in [(1, 239, 1), (239, 1, 239), (241, 239, 1)] {
        let got = Sound::read(raw(&samples(frames)), false).unwrap_err();
        assert!(got.contains(&format!("{frames} samples per channel")) && got.contains(&format!("add {add} samples")) && got.contains(&format!("cut {cut}")), "{got}");
    }
    assert!(Sound::read(vec![0; 961], false).unwrap_err().contains("whole stereo frames"));
    assert!(Sound::read(Vec::new(), false).unwrap_err().contains("empty"));
}
