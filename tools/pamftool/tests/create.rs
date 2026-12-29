//! Tests of `pamftool create`: a new PAMF from separate streams.
//!
//! The H.264 streams are made here, bit by bit: real parameter sets and slice
//! headers with filler behind them.  They are no pictures a decoder could show,
//! but everything `create` reads is there.  The finished files are read by the
//! small demultiplexer below, which shares no code with the tool.

mod program;

use pamftool::{create_pamf, CreateOptions, FrameRate};
use std::process::Command;

// ---- synthetic H.264 -------------------------------------------------------

#[derive(Default)]
struct BitWriter {
    bits: Vec<bool>,
}

impl BitWriter {
    fn u(&mut self, n: u32, v: u32) -> &mut Self {
        self.bits.extend((0..n).rev().map(|i| v >> i & 1 == 1));
        self
    }
    fn ue(&mut self, v: u32) -> &mut Self {
        let n = 32 - (v + 1).leading_zeros();
        self.u(n - 1, 0).u(n, v + 1)
    }
    /// The NAL unit with its start code, stop bit and emulation prevention.
    fn nal(&self, header: u8, filler: usize) -> Vec<u8> {
        let mut bits = self.bits.clone();
        bits.push(true);
        bits.resize(bits.len().div_ceil(8) * 8, false);
        let mut payload: Vec<u8> = bits.chunks(8).map(|c| c.iter().fold(0, |a, &b| a << 1 | u8::from(b))).collect();
        payload.extend((0..filler).map(|i| (i % 251) as u8 | 0x10));
        let mut out = vec![0, 0, 0, 1, header];
        let mut zeros = 0;
        for b in payload {
            if zeros == 2 && b <= 3 {
                out.push(3);
                zeros = 0;
            }
            zeros = if b == 0 { zeros + 1 } else { 0 };
            out.push(b);
        }
        out
    }
}

#[derive(Clone)]
struct Video {
    profile: u8,
    level: u8,
    width_mbs: u32,
    height_mbs: u32,
    poc_type: u32,
    progressive: bool,
    crop: Option<[u32; 4]>,
    aspect: Option<(u8, u16, u16)>,
    signal: Option<[u8; 3]>,
    /// num_units_in_tick, time_scale, fixed_frame_rate_flag
    timing: Option<(u32, u32, bool)>,
    cabac: bool,
    slices: u32,
    delimiters: bool,
    /// (id, SPS id) of each PPS sent with an IDR picture.
    sent_pps: Vec<(u32, u32)>,
    /// The PPS of the first slice of a picture, and of the others.
    used_pps: [u32; 2],
}

impl Default for Video {
    fn default() -> Self {
        Video {
            profile: 77,
            level: 30,
            width_mbs: 40,
            height_mbs: 30,
            poc_type: 0,
            progressive: true,
            crop: None,
            aspect: Some((1, 0, 0)),
            signal: Some([1, 1, 1]),
            timing: Some((1001, 60000, true)),
            cabac: true,
            slices: 1,
            delimiters: true,
            sent_pps: vec![(0, 0)],
            used_pps: [0, 0],
        }
    }
}

/// One picture in decoding order.
#[derive(Clone, Copy, Debug)]
struct Pic {
    kind: Kind,
    /// The place in the display order since the last IDR picture.
    display: u32,
    filler: usize,
}

#[derive(Clone, Copy, Debug, PartialEq)]
enum Kind {
    Idr,
    /// An IDR picture without SPS and PPS.
    BareIdr,
    P,
    B,
}

impl Video {
    fn sps(&self) -> Vec<u8> {
        let mut b = BitWriter::default();
        b.u(8, self.profile.into()).u(8, 0).u(8, self.level.into()).ue(0);
        if self.profile == 100 {
            b.ue(1).ue(0).ue(0).u(1, 0).u(1, 0);
        }
        b.ue(0).ue(self.poc_type); // 4 bits of frame_num
        if self.poc_type == 0 {
            b.ue(1); // 5 bits of picture order count, so that it wraps
        }
        b.ue(2).u(1, 0).ue(self.width_mbs - 1).ue(self.height_mbs - 1);
        b.u(1, self.progressive.into());
        if !self.progressive {
            b.u(1, 0);
        }
        b.u(1, 1);
        match self.crop {
            Some(c) => {
                b.u(1, 1);
                c.iter().for_each(|&v| {
                    b.ue(v);
                });
            }
            None => {
                b.u(1, 0);
            }
        }
        b.u(1, 1); // VUI
        match self.aspect {
            Some((255, w, h)) => {
                b.u(1, 1).u(8, 255).u(16, w.into()).u(16, h.into());
            }
            Some((code, ..)) => {
                b.u(1, 1).u(8, code.into());
            }
            None => {
                b.u(1, 0);
            }
        }
        b.u(1, 0);
        match self.signal {
            Some(c) => {
                b.u(1, 1).u(3, 5).u(1, 0).u(1, 1);
                c.iter().for_each(|&v| {
                    b.u(8, v.into());
                });
            }
            None => {
                b.u(1, 0);
            }
        }
        b.u(1, 0);
        match self.timing {
            Some((units, scale, fixed)) => {
                b.u(1, 1).u(32, units).u(32, scale).u(1, fixed.into());
            }
            None => {
                b.u(1, 0);
            }
        }
        b.u(4, 0);
        b.nal(0x67, 0)
    }

    fn pps(&self, id: u32, sps_id: u32) -> Vec<u8> {
        let mut b = BitWriter::default();
        b.ue(id).ue(sps_id).u(1, self.cabac.into()).u(1, 0).ue(0).ue(0).ue(0).u(1, 0).u(2, 0);
        b.ue(0).ue(0).ue(0).u(1, 1).u(1, 0).u(1, 0);
        b.nal(0x68, 0)
    }

    /// The access units of the stream, one entry per picture.
    fn units(&self, pics: &[Pic]) -> Vec<Vec<u8>> {
        let mut frame_num = 0;
        pics.iter()
            .enumerate()
            .map(|(i, p)| {
                let idr = matches!(p.kind, Kind::Idr | Kind::BareIdr);
                if idr {
                    frame_num = 0;
                }
                let mut au = Vec::new();
                if self.delimiters {
                    au.extend(BitWriter::default().u(3, 7).nal(0x09, 0));
                }
                if p.kind == Kind::Idr {
                    au.extend(self.sps());
                    self.sent_pps.iter().for_each(|&(id, sps)| au.extend(self.pps(id, sps)));
                }
                for s in 0..self.slices {
                    let mut b = BitWriter::default();
                    b.ue(s * 40).ue(match p.kind {
                        Kind::P => 5,
                        Kind::B => 6,
                        _ => 7,
                    });
                    b.ue(self.used_pps[usize::from(s > 0)]).u(4, frame_num % 16);
                    if idr {
                        b.ue(i as u32 % 2);
                    }
                    if self.poc_type == 0 {
                        b.u(5, p.display * 2 % 32);
                    }
                    match p.kind {
                        Kind::P => b.u(1, 0).u(1, 0).u(1, 0), // reference counts, lists, marking
                        Kind::B => b.u(1, 1).u(1, 0).u(1, 0).u(1, 0),
                        _ => b.u(2, 0),
                    };
                    let header = match p.kind {
                        Kind::P => 0x41,
                        Kind::B => 0x01,
                        _ => 0x65,
                    };
                    au.extend(b.nal(header, p.filler / self.slices as usize));
                }
                if p.kind != Kind::B {
                    frame_num += 1;
                }
                au
            })
            .collect()
    }

    fn stream(&self, pics: &[Pic]) -> Vec<u8> {
        self.units(pics).concat()
    }
}

/// `groups` IDR periods of `len` pictures.  With `b_pictures`, I P B P B ...:
/// each P picture is shown after the B picture that follows it.
fn pictures(groups: usize, len: usize, b_pictures: bool, filler: impl Fn(usize) -> usize) -> Vec<Pic> {
    let mut out = Vec::new();
    for _ in 0..groups {
        for i in 0..len {
            let (kind, display) = match i {
                0 => (Kind::Idr, 0),
                _ if !b_pictures || (i % 2 == 1 && i + 1 == len) => (Kind::P, i),
                _ if i % 2 == 1 => (Kind::P, i + 1),
                _ => (Kind::B, i - 1),
            };
            out.push(Pic { kind, display: display as u32, filler: filler(out.len()) });
        }
    }
    out
}

fn lpcm(units: usize) -> Vec<u8> {
    (0..units * 960).map(|i| (i * 7 + i / 960) as u8).collect()
}

// ---- an independent reader -------------------------------------------------

fn be(b: &[u8]) -> u64 {
    b.iter().fold(0, |a, &x| a << 8 | u64::from(x))
}

fn read_time(b: &[u8], prefix: u8) -> u64 {
    assert_eq!(b[0] >> 4, prefix, "time stamp prefix");
    assert!(b[0] & b[2] & b[4] & 1 == 1, "time stamp marker bits");
    (u64::from(b[0]) >> 1 & 7) << 30 | (be(&b[1..3]) >> 1) << 15 | be(&b[3..5]) >> 1
}

#[derive(Debug, Clone)]
struct Pes {
    pack: usize,
    /// Offset of its bytes in the elementary stream.
    at: usize,
    len: usize,
    pts: Option<u64>,
    dts: Option<u64>,
    buffer: Option<u16>,
    /// The four bytes before private stream data.
    framing: Vec<u8>,
}

#[derive(Default, Debug)]
struct Demuxed {
    header_len: usize,
    /// SCR of every pack, 27 MHz.
    scr: Vec<u64>,
    video: Vec<Pes>,
    audio: Vec<Pes>,
    es: [Vec<u8>; 2],
    /// Private stream 2 payloads with their pack.
    info: Vec<(usize, Vec<u8>)>,
    /// (time, position, index word)
    entries: Vec<(u64, usize, u16)>,
}

fn demux(f: &[u8]) -> Demuxed {
    let mut d = Demuxed { header_len: be(&f[8..12]) as usize * 2048, ..Default::default() };
    assert_eq!(f.len(), d.header_len + be(&f[12..16]) as usize * 2048);
    let rate = be(&f[0x62..0x66]);
    for (n, p) in f[d.header_len..].chunks(2048).enumerate() {
        assert_eq!(p[..4], [0, 0, 1, 0xBA]);
        let v = be(&p[4..10]);
        assert_eq!(v >> 46, 1, "MPEG-2 pack header");
        assert_eq!((v >> 42 & 1, v >> 26 & 1, v >> 10 & 1, v & 1), (1, 1, 1, 1), "SCR marker bits");
        let base = (v >> 43 & 7) << 30 | (v >> 27 & 0x7FFF) << 15 | v >> 11 & 0x7FFF;
        let ext = v >> 1 & 0x1FF;
        assert!(ext < 300);
        d.scr.push(base * 300 + ext);
        assert_eq!(be(&p[10..13]), rate << 2 | 3, "mux rate of the pack");
        assert_eq!(p[13], 0xF8);
        let mut o = 14;
        while o < 2048 {
            assert_eq!(p[o..o + 3], [0, 0, 1], "pack {n}: start code at {o}");
            let end = o + 6 + be(&p[o + 4..o + 6]) as usize;
            assert!(end <= 2048);
            match p[o + 3] {
                0xBB => assert_eq!(be(&p[o + 6..o + 9]), 1 << 23 | rate << 1 | 1, "rate bound"),
                0xBE => assert!(p[o + 6..end].iter().all(|&b| b == 0xFF)),
                0xBF => d.info.push((n, p[o + 6..end].to_vec())),
                id @ (0xE0 | 0xBD) => {
                    let (flags, mut h) = (p[o + 7], o + 9);
                    let mut payload = h + p[o + 8] as usize;
                    let (mut pts, mut dts, mut buffer) = (None, None, None);
                    if flags >> 6 == 2 {
                        pts = Some(read_time(&p[h..], 2));
                        h += 5;
                    } else if flags >> 6 == 3 {
                        pts = Some(read_time(&p[h..], 3));
                        dts = Some(read_time(&p[h + 5..], 1));
                        h += 10;
                    }
                    if flags & 1 == 1 {
                        assert_eq!(p[h], 0x1E);
                        assert_eq!(p[h + 1] >> 6, 1);
                        buffer = Some(be(&p[h + 1..h + 3]) as u16 & 0x3FFF);
                        h += 3;
                    }
                    assert!(p[h..payload].iter().all(|&b| b == 0xFF), "stuffing");
                    let mut framing = Vec::new();
                    if id == 0xBD {
                        framing = p[payload..payload + 4].to_vec();
                        payload += 4;
                    }
                    let s = usize::from(id == 0xBD);
                    let pes = Pes { pack: n, at: d.es[s].len(), len: end - payload, pts, dts, buffer, framing };
                    d.es[s].extend(&p[payload..end]);
                    if s == 0 { d.video.push(pes) } else { d.audio.push(pes) }
                }
                other => panic!("pack {n}: packet {other:02x}"),
            }
            o = end;
        }
    }
    let table = be(&f[0x90..0x94]) as usize;
    for i in 0..be(&f[0x94..0x98]) as usize {
        let r = &f[table + 12 * i..];
        d.entries.push((be(&r[2..8]), be(&r[8..12]) as usize, be(&r[..2]) as u16));
    }
    d
}

/// The tick of the 90 kHz clock for frame `n`, rounded down, with whole numbers.
fn tick(n: i64, num: i64, den: i64) -> u64 {
    (90_000 + (n * 90_000 * den).div_euclid(num)) as u64
}

/// Check everything about times, entry points and buffers, from the pictures the
/// test made and not from what the tool says about them.
fn check(f: &[u8], v: &Video, pics: &[Pic], num: i64, den: i64, pcm: Option<&[u8]>) -> Demuxed {
    let d = demux(f);
    let units = v.units(pics);
    assert_eq!(d.es[0], units.concat(), "the video comes back unchanged");
    assert_eq!(d.es[1], pcm.unwrap_or(&[]), "the LPCM comes back unchanged");

    let mut starts = vec![0];
    units.iter().for_each(|u| starts.push(starts.last().unwrap() + u.len()));
    let mut base = 0;
    let display: Vec<i64> = pics
        .iter()
        .enumerate()
        .map(|(i, p)| {
            if matches!(p.kind, Kind::Idr | Kind::BareIdr) {
                base = i as i64;
            }
            base + i64::from(p.display)
        })
        .collect();
    let delay = display.iter().enumerate().map(|(i, &p)| i as i64 - p).max().unwrap().max(1);
    let pts = |i: usize| tick(display[i], num, den);
    let dts = |i: usize| tick(i as i64 - delay, num, den);

    let bytes_per_second = be(&f[0x62..0x66]) * 50;
    for w in d.scr.windows(2) {
        assert!((w[1] - w[0]) * bytes_per_second >= 2048 * 27_000_000, "a pack comes too early for the mux rate");
    }
    // Every time stamp belongs to the first picture that starts in the packet,
    // and every byte arrives before its picture is decoded, at most 1 s earlier.
    for p in &d.video {
        let first_start = starts.partition_point(|&s| s < p.at);
        if first_start < pics.len() && starts[first_start] < p.at + p.len {
            assert_eq!(p.pts, Some(pts(first_start)), "PTS of picture {first_start}");
            assert_eq!(p.dts.or(p.pts), Some(dts(first_start)), "DTS of picture {first_start}");
            assert!(p.dts.is_none_or(|t| t < p.pts.unwrap()), "a DTS equal to the PTS is left out");
        } else {
            assert_eq!((p.pts, p.dts), (None, None));
        }
        let picture = |byte: usize| starts.partition_point(|&s| s <= byte) - 1;
        let arrived = d.scr[p.pack] * bytes_per_second + 2048 * 27_000_000;
        assert!(arrived <= dts(picture(p.at)) * 300 * bytes_per_second, "a picture arrives too late");
        assert!(d.scr[p.pack] + 90_000 * 300 >= dts(picture(p.at + p.len - 1)) * 300, "a picture waits longer than 1 s");
    }

    // Entry points: one for each IDR picture with its parameter sets.
    let entries: Vec<usize> = (0..pics.len()).filter(|&i| pics[i].kind == Kind::Idr).collect();
    assert_eq!(d.entries.len(), entries.len());
    assert_eq!(d.info.len(), entries.len());
    let pack_of = |byte: usize| d.video.iter().find(|p| (p.at..p.at + p.len).contains(&byte)).unwrap().pack;
    for (k, &i) in entries.iter().enumerate() {
        let (time, pack, index) = d.entries[k];
        assert_eq!(time, pts(i), "time of entry point {k}");
        assert_eq!(pack, pack_of(starts[i]), "position of entry point {k}");
        let pes = d.video.iter().find(|p| p.pack == pack).unwrap();
        assert_eq!(pes.at, starts[i], "an entry point starts its pack");
        assert_eq!(pes.buffer, Some(be(&f[0x8E..0x90]) as u16), "buffer size at an entry point");
        let end = entries.get(k + 1).copied().unwrap_or(pics.len());
        let refs: Vec<usize> = (i..end).filter(|&p| pics[p].kind != Kind::B).take(4).collect();
        let offsets: Vec<u16> = refs.iter().map(|&p| (pack_of(starts[p + 1] - 1) - pack) as u16).collect();
        assert_eq!(index, (refs.len() as u16 - 1) << 14 | offsets.last().unwrap(), "index word of entry point {k}");
        let (at, info) = &d.info[k];
        assert_eq!(*at, pack);
        let mut want = vec![1, 0xE0];
        (0..4).for_each(|n| want.extend(offsets.get(n).copied().unwrap_or(0xFFFF).to_be_bytes()));
        want.extend([0; 4]);
        want.extend((2 + 4 * (end - i) as u16).to_be_bytes());
        want.extend(((end - i) as u16).to_be_bytes());
        for p in i..end {
            let flag = if pics[p].kind == Kind::B { 0 } else { 0x80_0000 };
            want.extend((units[p].len() as u32 | flag).to_be_bytes());
        }
        assert_eq!(*info, want, "picture list of entry point {k}");
    }

    // LPCM: the framing names the next 5 ms unit, and its time.
    let units = d.es[1].len() / 960;
    for p in &d.audio {
        let next = p.at.div_ceil(960);
        let time = 90_000 + next as u64 * 450;
        let distance = if next < units { (next * 960 - p.at) as u16 } else { 0x3FFF };
        assert_eq!(p.framing, [[0x40, 0x31], (0x4000 | distance).to_be_bytes()].concat());
        assert_eq!((p.pts, p.dts), ((next < units).then_some(time), None));
        let first = 90_000 + (p.at / 960) as u64 * 450;
        assert!(d.scr[p.pack] * bytes_per_second + 2048 * 27_000_000 <= first * 300 * bytes_per_second, "LPCM arrives too late");
    }
    d
}

fn rate(name: &str) -> CreateOptions {
    CreateOptions { frame_rate: Some(FrameRate::from_name(name).unwrap()), ..Default::default() }
}

fn create(v: &Video, pics: &[Pic], pcm: Option<&[u8]>) -> Vec<u8> {
    create_pamf(&v.stream(pics), pcm, &CreateOptions::default()).unwrap()
}

fn refusal(v: &Video, pics: &[Pic]) -> String {
    create_pamf(&v.stream(pics), None, &CreateOptions::default()).unwrap_err().to_string()
}

// ---- accepted streams ------------------------------------------------------

#[test]
fn several_idr_periods_with_b_pictures_at_a_fractional_rate() {
    let v = Video::default();
    let pics = pictures(5, 47, true, |i| 300 + i * 7919 % 9000);
    let pcm = lpcm(1600);
    let f = create(&v, &pics, Some(&pcm));
    let d = check(&f, &v, &pics, 30000, 1001, Some(&pcm));
    assert_eq!(d.entries.len(), 5);
    // Both forms of the times are there: PTS with DTS, and PTS alone.
    assert!(d.video.iter().any(|p| p.dts.is_some()));
    assert!(d.video.iter().any(|p| p.pts.is_some() && p.dts.is_none()));
    // The first LPCM packet after each entry point names its buffer.
    for (_, pack, _) in &d.entries {
        let next = d.audio.iter().find(|p| p.pack > *pack).unwrap();
        assert_eq!(next.buffer, Some(0x2080));
    }
    assert_eq!(d.audio.iter().filter(|p| p.buffer.is_some()).count(), 5);
}

#[test]
fn every_frame_rate_keeps_its_times_over_many_pictures() {
    for (n, (name, num, den)) in [
        ("23.976", 24000, 1001),
        ("24", 24, 1),
        ("25", 25, 1),
        ("29.97", 30000, 1001),
        ("30", 30, 1),
        ("50", 50, 1),
        ("59.94", 60000, 1001),
    ]
    .into_iter()
    .enumerate()
    {
        let v = Video { timing: None, ..Default::default() };
        let pics = pictures(8, 60, true, |_| 200);
        let f = create_pamf(&v.stream(&pics), None, &rate(name)).unwrap();
        check(&f, &v, &pics, num, den, None);
        assert_eq!(f[0x88 + 18] & 15, n as u8 + 1, "code of {name}");
        assert_eq!(be(&f[0x5C..0x62]), tick(480, num, den), "end time at {name}");
        // The same rate stated by the stream itself gives the same file.
        let stated = Video { timing: Some((den as u32, num as u32 * 2, true)), ..v };
        let g = create(&stated, &pics, None);
        assert_eq!(g[0x88 + 18], f[0x88 + 18]);
    }
}

#[test]
fn sizes_and_picture_orders() {
    // Decoding order as display order (type 2), one picture, High profile with
    // several slices, pictures larger than many packs.
    let cases = [
        (Video { poc_type: 2, ..Default::default() }, pictures(3, 20, false, |i| 50 + i * 911)),
        (Video::default(), pictures(1, 1, false, |_| 10)),
        (Video::default(), pictures(2, 2, true, |_| 5000)),
        (Video { profile: 100, slices: 4, ..Default::default() }, pictures(2, 9, true, |i| i * 13_000)),
        (Video::default(), pictures(1, 480, true, |_| 60)),
    ];
    for (v, pics) in cases {
        let f = create(&v, &pics, None);
        check(&f, &v, &pics, 30000, 1001, None);
    }
}

/// Every length of the rest of a pack occurs, also the ones too short for a
/// padding packet.
#[test]
fn every_rest_of_a_pack_is_filled() {
    let v = Video::default();
    let mut lengths = std::collections::BTreeSet::new();
    for filler in 1850..1950 {
        let pics = pictures(3, 1, false, |_| filler);
        let d = check(&create(&v, &pics, None), &v, &pics, 30000, 1001, None);
        lengths.extend(d.video.iter().filter(|p| p.buffer.is_some()).map(|p| p.len));
    }
    // A pack with an entry point of one picture has room for 1966 bytes.
    let full = 2048 - 14 - 18 - (24 + 4) - (9 + 13);
    assert!((full - 20..=full).all(|n| lengths.contains(&n)), "{lengths:?}");
}

#[test]
fn an_idr_picture_without_parameter_sets_is_no_entry_point() {
    let v = Video::default();
    let mut pics = pictures(3, 10, true, |_| 400);
    pics[10].kind = Kind::BareIdr;
    let f = create(&v, &pics, None);
    assert_eq!(check(&f, &v, &pics, 30000, 1001, None).entries.len(), 2);
}

/// Three IDR periods of four pictures; the pictures from `from` to 7 are those of
/// `changed`.  Gives the pictures that became entry points.
fn entry_pictures(from: usize, changed: &Video, first: &Video) -> Vec<usize> {
    let pics = pictures(3, 4, false, |i| 900 + i);
    let (mut units, other) = (first.units(&pics), changed.units(&pics));
    units[from..8].clone_from_slice(&other[from..8]);
    let d = demux(&create_pamf(&units.concat(), None, &CreateOptions::default()).unwrap());
    assert_eq!(d.es[0], units.concat());
    d.entries.iter().map(|&(time, ..)| (0..12).find(|&n| tick(n, 30000, 1001) == time).unwrap() as usize).collect()
}

#[test]
fn an_entry_point_needs_every_pps_that_is_used_from_there_on() {
    let both = Video { sent_pps: vec![(0, 0), (1, 0)], ..Video::default() };
    let only_1 = |used| Video { sent_pps: vec![(1, 0)], used_pps: [used; 2], ..Video::default() };
    // The second IDR picture brings PPS 1 and uses it, and so do its P pictures.
    assert_eq!(entry_pictures(4, &only_1(1), &both), [0, 4, 8]);
    // It brings PPS 1 but uses PPS 0, which came with the first.
    assert_eq!(entry_pictures(4, &only_1(0), &both), [0, 8]);
    // It is complete itself, but its P pictures use the older PPS 0.
    let pics = pictures(3, 4, false, |i| 900 + i);
    let mut units = both.units(&pics);
    units[4] = only_1(1).units(&pics)[4].clone();
    let d = demux(&create_pamf(&units.concat(), None, &CreateOptions::default()).unwrap());
    assert_eq!(d.entries.len(), 2, "{:?}", d.entries);
    // It brings its PPS but no SPS.
    let v = Video::default();
    let mut units = v.units(&pics);
    let delimiter = BitWriter::default().u(3, 7).nal(0x09, 0).len();
    units[4].drain(delimiter..delimiter + v.sps().len());
    let d = demux(&create_pamf(&units.concat(), None, &CreateOptions::default()).unwrap());
    assert_eq!(d.entries.len(), 2, "{:?}", d.entries);
    // Only the last picture of all needs the older PPS: no later entry point.
    let mut units = Video::default().units(&pics);
    units[0] = both.units(&pics)[0].clone();
    units[11] = only_1(1).units(&pics)[11].clone();
    let d = demux(&create_pamf(&units.concat(), None, &CreateOptions::default()).unwrap());
    assert_eq!(d.entries.len(), 1, "{:?}", d.entries);
}

#[test]
fn inconsistent_parameter_sets_are_refused() {
    let v = Video::default();
    let pics = pictures(1, 3, false, |_| 200);
    let refused = |stream: &[u8]| create_pamf(stream, None, &CreateOptions::default()).unwrap_err().to_string();

    let two = Video { slices: 2, sent_pps: vec![(0, 0), (1, 0)], used_pps: [0, 1], ..v.clone() };
    assert!(refused(&two.stream(&pics)).contains("its PPS"), "{}", refused(&two.stream(&pics)));

    // A PPS for another SPS, behind the SPS and in front of it.
    let foreign = Video { sent_pps: vec![(0, 1)], ..v.clone() }.stream(&pics);
    assert!(refused(&foreign).contains("another SPS"), "{}", refused(&foreign));
    let mut early = Video { sent_pps: vec![], ..v.clone() }.stream(&pics);
    let delimiter = BitWriter::default().u(3, 7).nal(0x09, 0).len();
    early.splice(delimiter..delimiter, v.pps(0, 1));
    assert!(refused(&early).contains("another SPS"), "{}", refused(&early));
    // The right PPS in front of the SPS is fine.
    let mut early = Video { sent_pps: vec![], ..v.clone() }.stream(&pics);
    early.splice(delimiter..delimiter, v.pps(0, 0));
    assert_eq!(demux(&create_pamf(&early, None, &CreateOptions::default()).unwrap()).es[0], early);

    for set in [v.pps(0, 0), v.sps()] {
        let mut units = v.units(&pics);
        units[1].extend(set);
        assert!(refused(&units.concat()).contains("delimiter"), "{}", refused(&units.concat()));
    }
}

#[test]
fn a_crop_must_leave_a_picture() {
    let pics = pictures(1, 2, false, |_| 200);
    // 640 x 480: 320 pairs of columns and 240 pairs of rows.
    for crop in [[160, 160, 0, 0], [0, 320, 0, 0], [0, 0, 240, 0], [0, 0, 1, 239], [65535, 65535, 0, 0]] {
        let v = Video { crop: Some(crop), ..Video::default() };
        assert!(refusal(&v, &pics).contains("leaves no picture"), "{crop:?}: {}", refusal(&v, &pics));
    }
    let v = Video { crop: Some([160, 159, 239, 0]), ..Video::default() };
    check(&create(&v, &pics, None), &v, &pics, 30000, 1001, None);
}

#[test]
fn header_fields_come_from_the_streams() {
    let v = Video {
        profile: 100,
        level: 41,
        width_mbs: 120,
        height_mbs: 68,
        crop: Some([0, 1, 2, 4]),
        aspect: Some((255, 40, 33)),
        signal: Some([6, 5, 4]),
        slices: 4,
        ..Default::default()
    };
    let pics = pictures(2, 5, true, |_| 3000);
    let pcm = lpcm(20);
    let bytes = create(&v, &pics, Some(&pcm));
    let f = pamftool::parse_pamf(&bytes).unwrap();
    assert_eq!((f.sequence, f.mux_rate_bound, f.std_delay_bound), (f.period, 120_000, 90_000));
    assert_eq!((f.sequence.start, f.sequence.end), (90_000, 90_000 + 10 * 3003));
    let Some(pamftool::VideoParams::Avc(a)) = f.streams[0].params.video else { panic!("no AVC entry") };
    assert_eq!((a.profile, a.level, a.width, a.height), (100, 41, 1920, 1088));
    assert_eq!((a.frame_mbs_only_flag, a.video_signal_info_flag, a.frame_rate_code), (true, true, 4));
    assert_eq!((a.aspect_code, a.sar, a.frame_crop), (255, Some((40, 33)), (0, 1, 2, 4)));
    let s = a.signal.unwrap();
    assert_eq!((s.video_format, s.video_full_range_flag), (5, false));
    assert_eq!((s.colour_primaries, s.transfer_characteristics, s.matrix_coefficients), (6, 5, 4));
    assert_eq!((a.entropy_coding_mode_flag, a.min_num_slice_per_picture_idc), (true, 3));
    // Not understood yet: written as 0.
    assert_eq!((a.deblocking_filter_flag, a.nfw_idc, a.max_mean_bitrate), (false, 0, 0));
    let l = &f.streams[1];
    assert_eq!((l.stream_type, l.stream_id, l.private_id, l.pstd_buffer), (pamftool::StreamType::Lpcm, 0xBD, 0x40, 0x2080));
    let p = l.params.audio.unwrap();
    assert_eq!((p.channels, p.rate_code, p.sample_size_byte), (2, 1, Some(0x40)));

    // CAVLC, one slice, no colour block, no aspect: other values in each field.
    let v = Video { cabac: false, signal: None, aspect: None, ..Default::default() };
    let bytes = create(&v, &pics, None);
    let f = pamftool::parse_pamf(&bytes).unwrap();
    let Some(pamftool::VideoParams::Avc(a)) = f.streams[0].params.video else { panic!("no AVC entry") };
    assert_eq!((a.entropy_coding_mode_flag, a.min_num_slice_per_picture_idc, a.aspect_code), (false, 0, 0));
    assert_eq!((a.video_signal_info_flag, a.signal, a.sar), (false, None, None));
    assert_eq!(f.streams[0].params.raw[20..], [0; 12], "no colour fields");
}

/// The end is the end of the video; LPCM that runs on lengthens it, a tail
/// shorter than one unit does not.
#[test]
fn the_end_time_covers_both_streams() {
    let v = Video::default();
    let pics = pictures(1, 30, false, |_| 100); // 90090 ticks, 200.2 units
    for (units, end) in [(100, 180_090), (200, 180_090), (201, 180_090), (202, 180_900), (400, 270_000)] {
        let f = create(&v, &pics, Some(&lpcm(units)));
        assert_eq!((be(&f[0x5C..0x62]), be(&f[0x7A..0x80])), (end, end), "{units} units");
        check(&f, &v, &pics, 30000, 1001, Some(&lpcm(units)));
    }
}

#[test]
fn the_buffer_size_covers_what_waits() {
    let v = Video::default();
    let pics = pictures(2, 30, false, |i| if i == 15 { 900_000 } else { 100 });
    let f = create(&v, &pics, None);
    let d = check(&f, &v, &pics, 30000, 1001, None);
    // Count the buffer again: bytes come at the SCR, pictures leave at the DTS.
    let units = v.units(&pics);
    let (mut sent, mut peak) = (0usize, 0usize);
    for p in &d.video {
        sent += p.len;
        let time = d.scr[p.pack] / 300;
        let left: usize = units.iter().enumerate().filter(|(i, _)| tick(*i as i64 - 1, 30000, 1001) <= time).map(|(_, u)| u.len()).sum();
        peak = peak.max(sent - left.min(sent));
    }
    let size = (be(&f[0x8E..0x90]) & 0x1FFF) as usize * 1024;
    assert!(peak > 900_000 && size >= peak && size < peak + 4096, "peak {peak}, size {size}");
}

/// A picture that fills the whole buffer, and a small one behind it.
#[test]
fn a_picture_may_fill_the_buffer_exactly() {
    const BUFFER: usize = 2360 * 1024;
    let v = Video::default();
    for (at, mux_rate) in [(0, 120_000), (10, 4_000_000)] {
        // A P picture has a shorter header than the first one; measure it.
        let base = |filler| pictures(1, at + 2, false, move |i| if i == at { filler } else { 80 });
        let overhead = v.units(&base(5000))[at].len() - 5000;
        let options = CreateOptions { mux_rate, ..Default::default() };
        let pics = base(BUFFER - overhead);
        assert_eq!(v.units(&pics)[at].len(), BUFFER);
        let f = create_pamf(&v.stream(&pics), None, &options).unwrap();
        let d = check(&f, &v, &pics, 30000, 1001, None);
        assert_eq!(be(&f[0x8E..0x90]) & 0x1FFF, 2360);
        // The next picture finds room only after the large one has left.
        let last = d.video.last().unwrap();
        assert!(d.scr[last.pack] >= tick(at as i64 - 1, 30000, 1001) * 300);

        let got = create_pamf(&v.stream(&base(BUFFER - overhead + 1)), None, &options).unwrap_err().to_string();
        assert!(got.contains(&format!("picture {at} has {} bytes", BUFFER + 1)), "{got}");
    }
}

#[test]
fn full_hd_with_a_crop_and_two_or_three_slices() {
    let pics = pictures(2, 6, true, |_| 3000);
    for slices in [2, 3] {
        let v = Video { profile: 100, level: 41, width_mbs: 120, height_mbs: 68, crop: Some([0, 0, 0, 4]), slices, ..Video::default() };
        let f = create(&v, &pics, None);
        check(&f, &v, &pics, 30000, 1001, None);
        assert_eq!(f[0x88 + 24..0x88 + 36], [0, 120, 0, 68, 0, 0, 0, 0, 0, 0, 0, 4]);
        assert_eq!(u32::from(f[0x88 + 40] >> 4 & 3), slices - 1);
    }
}

#[test]
fn the_largest_picture_sizes() {
    let pics = pictures(1, 3, false, |_| 200);
    for (width_mbs, height_mbs) in [(255, 30), (40, 255)] {
        let v = Video { width_mbs, height_mbs, ..Video::default() };
        let f = create(&v, &pics, None);
        assert_eq!(f[0x88 + 24..0x88 + 28], [0, width_mbs as u8, 0, height_mbs as u8]);
    }
}

#[test]
fn the_mux_rate_sets_the_pack_times() {
    let v = Video::default();
    let pics = pictures(1, 30, false, |_| 20_000);
    for (mux_rate, step) in [(30_000, 36_864), (120_000, 9_216), (70_001, 15_799)] {
        let f = create_pamf(&v.stream(&pics), None, &CreateOptions { mux_rate, ..Default::default() }).unwrap();
        let d = check(&f, &v, &pics, 30000, 1001, None);
        assert_eq!(d.scr[0], 9_000_000 + step);
        assert_eq!(d.scr.windows(2).map(|w| w[1] - w[0]).min(), Some(step));
    }
}

// ---- refused streams -------------------------------------------------------

#[test]
fn unsupported_video_is_refused_by_name() {
    let pics = pictures(2, 6, true, |_| 100);
    let base = Video::default;
    for (v, want) in [
        (Video { profile: 66, ..base() }, "H.264 profile 66"),
        (Video { level: 51, ..base() }, "level 5.1"),
        (Video { progressive: false, ..base() }, "interlaced"),
        (Video { width_mbs: 256, ..base() }, "256 x 30 macroblocks"),
        (Video { height_mbs: 256, ..base() }, "40 x 256 macroblocks"),
        (Video { crop: Some([70_000, 0, 0, 0]), ..base() }, "frame crop"),
        (Video { delimiters: false, ..base() }, "access unit delimiter"),
        (Video { timing: None, ..base() }, "--fps"),
        (Video { timing: Some((1001, 60000, false)), ..base() }, "--fps"),
        (Video { timing: Some((1, 30, true)), ..base() }, "30/2"),
    ] {
        let got = refusal(&v, &pics);
        assert!(got.contains(want), "expected {want:?} in {got:?}");
    }
    let got = create_pamf(&base().stream(&pics), None, &rate("25")).unwrap_err().to_string();
    assert!(got.contains("29.97") && got.contains("25"), "{got}");
}

#[test]
fn a_missing_delimiter_inside_the_stream_is_refused() {
    let v = Video::default();
    let mut units = v.units(&pictures(1, 6, false, |_| 100));
    units[3].drain(..6);
    let got = create_pamf(&units.concat(), None, &CreateOptions::default()).unwrap_err().to_string();
    assert!(got.contains("picture 2") && got.contains("delimiter"), "{got}");
}

#[test]
fn unsupported_picture_orders_are_refused() {
    let v = Video::default();
    let good = pictures(1, 12, true, |_| 100);
    // A hole, a repeated place, and a picture shown before its IDR picture.
    let mut hole = good.clone();
    hole.iter_mut().skip(7).for_each(|p| p.display += 1);
    let mut twice = good.clone();
    twice[2].display = 2;
    for pics in [hole, twice] {
        let got = refusal(&v, &pics);
        assert!(got.contains("display order"), "{got}");
    }
    // One picture taken out: the numbering has a gap.
    let mut units = v.units(&pictures(1, 6, false, |_| 100));
    units.remove(3);
    let got = create_pamf(&units.concat(), None, &CreateOptions::default()).unwrap_err().to_string();
    assert!(got.contains("frame_num is 4, expected 3"), "{got}");
}

#[test]
fn a_restart_of_the_picture_order_is_refused() {
    let v = Video::default();
    let mut units = v.units(&pictures(1, 4, false, |_| 100));
    let mut b = BitWriter::default();
    b.ue(0).ue(5).ue(0).u(4, 3).u(5, 6).u(1, 0).u(1, 0).u(1, 1).ue(5).ue(0);
    units[3] = [BitWriter::default().u(3, 7).nal(0x09, 0), b.nal(0x41, 50)].concat();
    let got = create_pamf(&units.concat(), None, &CreateOptions::default()).unwrap_err().to_string();
    assert!(got.contains("memory management operation 5"), "{got}");
}

#[test]
fn a_stream_must_start_with_an_entry_point_and_keep_its_sps() {
    let v = Video::default();
    let mut pics = pictures(2, 6, false, |_| 100);
    pics[0].kind = Kind::BareIdr;
    assert!(refusal(&v, &pics).contains("first picture"));
    pics[0].kind = Kind::P;
    assert!(refusal(&v, &pics).contains("first picture"));

    let pics = pictures(1, 6, false, |_| 100);
    let other = Video { level: 31, ..Video::default() };
    let both = [v.stream(&pics), other.stream(&pics)].concat();
    let got = create_pamf(&both, None, &CreateOptions::default()).unwrap_err().to_string();
    assert!(got.contains("SPS differs"), "{got}");
}

#[test]
fn values_that_do_not_fit_their_fields_are_refused() {
    let v = Video::default();
    // The picture list of an entry point must fit one pack.
    let got = refusal(&v, &pictures(1, 493, false, |_| 20));
    assert!(got.contains("493 pictures") && got.contains("the most is 492"), "{got}");
    check(&create(&v, &pictures(1, 492, false, |_| 20), None), &v, &pictures(1, 492, false, |_| 20), 30000, 1001, None);
    // One picture larger than the buffer.
    let got = refusal(&v, &pictures(1, 40, false, |i| if i == 30 { 3_000_000 } else { 20 }));
    assert!(got.contains("picture 30") && got.contains("buffer"), "{got}");
    let got = refusal(&v, &pictures(1, 40, false, |i| if i == 30 { 9_000_000 } else { 20 }));
    assert!(got.contains("picture 30") && got.contains("buffer"), "{got}");
}

#[test]
fn data_that_cannot_arrive_in_time_is_refused() {
    let v = Video::default();
    let video = v.stream(&pictures(2, 30, false, |_| 20_000));
    let slow = CreateOptions { mux_rate: 8_000, ..Default::default() };
    let got = create_pamf(&video, None, &slow).unwrap_err().to_string();
    assert!(got.contains("mux rate of 8000 (400000 bytes per second)") && got.contains("--mux-rate"), "{got}");
    for mux_rate in [0, 1 << 22] {
        let options = CreateOptions { mux_rate, ..Default::default() };
        assert!(create_pamf(&video, None, &options).unwrap_err().to_string().contains("out of range"));
    }
}

#[test]
fn bad_lpcm_is_refused() {
    let video = Video::default().stream(&pictures(1, 6, false, |_| 100));
    for (pcm, want) in [(vec![], "empty"), (vec![0; 961], "961 bytes")] {
        let got = create_pamf(&video, Some(&pcm), &CreateOptions::default()).unwrap_err().to_string();
        assert!(got.contains(want), "{got}");
    }
}

/// Cut and damaged streams give an error or a file, never a panic.
#[test]
fn damaged_streams_never_panic() {
    let v = Video { slices: 2, ..Default::default() };
    let video = v.stream(&pictures(2, 5, true, |_| 40));
    let options = CreateOptions::default();
    assert!(create_pamf(&video, None, &options).is_ok());
    for i in 0..video.len() {
        let _ = create_pamf(&video[..i], None, &options);
        for bit in 0..8 {
            let mut bad = video.clone();
            bad[i] ^= 1 << bit;
            let _ = create_pamf(&bad, None, &options);
        }
    }
}

// ---- the command -----------------------------------------------------------

fn temp_dir(test: &str) -> std::path::PathBuf {
    let dir = std::env::temp_dir().join(format!("pamftool-create-{test}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    dir
}

/// Run the tool in `dir`: exit status, standard output, standard error.
fn tool(dir: &std::path::Path, args: &[&str]) -> (i32, String, String) {
    let out = Command::new(program::pamftool()).current_dir(dir).args(args).output().unwrap();
    let text = |b: &[u8]| String::from_utf8_lossy(b).into_owned();
    (out.status.code().unwrap(), text(&out.stdout), text(&out.stderr))
}

#[test]
fn command_round_trip() {
    let dir = temp_dir("round-trip");
    let video = Video { timing: None, ..Default::default() }.stream(&pictures(3, 11, true, |i| i * 300));
    std::fs::write(dir.join("v.h264"), &video).unwrap();
    std::fs::write(dir.join("a.pcm"), lpcm(50)).unwrap();
    let args = ["create", "--video", "v.h264", "--lpcm", "a.pcm", "--fps", "24000/1001", "--mux-rate", "60000", "o.pam"];
    let (code, _, err) = tool(&dir, &args);
    assert_eq!(code, 0, "{err}");
    let (code, info, _) = tool(&dir, &["info", "o.pam"]);
    assert_eq!(code, 0);
    for want in ["mux rate bound: 60000", "frameRateCode=1", "640x480", "entry points (3)", "80 (LPCM)"] {
        assert!(info.contains(want), "{want:?} in {info}");
    }
    assert_eq!(tool(&dir, &["extract", "o.pam", "x"]).0, 0);
    assert!(std::fs::read(dir.join("x/stream-0.h264")).unwrap() == video);
    assert!(std::fs::read(dir.join("x/stream-1.pcm")).unwrap() == lpcm(50));
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn an_existing_output_is_safe() {
    let dir = temp_dir("output");
    let good = Video::default().stream(&pictures(1, 5, false, |_| 100));
    std::fs::write(dir.join("v.h264"), &good).unwrap();
    std::fs::write(dir.join("bad.h264"), &good[..good.len() / 2 + 3][6..]).unwrap();
    std::fs::write(dir.join("o.pam"), "old").unwrap();
    let old = |dir: &std::path::Path| std::fs::read(dir.join("o.pam")).unwrap() == b"old";

    let (code, _, err) = tool(&dir, &["create", "--video", "v.h264", "o.pam"]);
    assert!(code == 1 && err.contains("--force") && old(&dir), "{err}");
    // With --force a refused input still leaves the old file alone.
    for args in [
        &["create", "--force", "--video", "bad.h264", "o.pam"][..],
        &["create", "--force", "--video", "missing.h264", "o.pam"],
        &["create", "--force", "--video", "v.h264", "--mux-rate", "1", "o.pam"],
        &["create", "--force", "--video", "v.h264", "--fps", "25", "o.pam"],
    ] {
        let (code, _, err) = tool(&dir, args);
        assert!(code == 1 && old(&dir), "{args:?}: {err}");
    }
    let (code, _, err) = tool(&dir, &["create", "--force", "--video", "v.h264", "o.pam"]);
    assert!(code == 0 && !old(&dir), "{err}");
    // An input is never the output.
    let (code, _, err) = tool(&dir, &["create", "--force", "--video", "v.h264", "./v.h264"]);
    assert!(code == 1 && err.contains("input and the output"), "{err}");
    assert!(std::fs::read(dir.join("v.h264")).unwrap() == good);
    let _ = std::fs::remove_dir_all(&dir);
}

/// create, mux and extract, with --force, by the same name and by a hard link.
#[test]
fn a_source_is_never_replaced() {
    let dir = temp_dir("sources");
    std::fs::write(dir.join("v.h264"), Video::default().stream(&pictures(1, 5, false, |_| 100))).unwrap();
    std::fs::write(dir.join("a.pcm"), lpcm(4)).unwrap();
    std::fs::write(dir.join("other.pcm"), vec![0; 4 * 960]).unwrap();
    let good = |args: &[&str]| assert_eq!(tool(&dir, args).0, 0, "{args:?}");
    good(&["create", "--video", "v.h264", "--lpcm", "a.pcm", "t.pam"]);
    // Extracting this one would write a stream under its own name.
    std::fs::create_dir(dir.join("x")).unwrap();
    std::fs::copy(dir.join("t.pam"), dir.join("x/stream-1.pcm")).unwrap();
    for (source, link) in [("t.pam", "t2.pam"), ("v.h264", "v2.pam"), ("a.pcm", "a2.pam"), ("x/stream-1.pcm", "in.pam")] {
        std::fs::hard_link(dir.join(source), dir.join(link)).unwrap();
    }
    let all = ["t.pam", "v.h264", "a.pcm", "other.pcm", "x/stream-1.pcm"];
    let read = || all.map(|name| std::fs::read(dir.join(name)).unwrap());
    let before = read();
    let mut cases = Vec::new();
    for out in ["t.pam", "./t.pam", "t2.pam"] {
        cases.push((vec!["mux", "--like", "t.pam", "--force", out, "v.h264", "other.pcm"], out, "t.pam"));
    }
    for (out, source) in [("v.h264", "v.h264"), ("v2.pam", "v.h264"), ("a.pcm", "a.pcm"), ("a2.pam", "a.pcm")] {
        cases.push((vec!["mux", "--like", "t.pam", "--force", out, "v.h264", "a.pcm"], out, source));
        cases.push((vec!["create", "--force", "--video", "v.h264", "--lpcm", "a.pcm", out], out, source));
    }
    for input in ["x/stream-1.pcm", "in.pam"] {
        for folder in ["x", "x/new/.."] {
            let _ = std::fs::remove_dir(dir.join("x/new"));
            let (code, _, err) = tool(&dir, &["extract", "--force", input, folder]);
            assert!(code == 1 && err.contains("stream-1.pcm is an input and the output") && err.contains(input), "{folder}: {err}");
            // Nothing is written before all outputs are checked.
            assert!(read() == before && !dir.join("x/stream-0.h264").exists());
        }
    }
    for (args, out, source) in cases {
        let (code, _, err) = tool(&dir, &args);
        assert!(code == 1 && err.contains(&format!("{out} is an input and the output: it is the same file as {source}")), "{args:?}: {err}");
        assert!(read() == before, "{args:?}");
    }
    // Any other file is replaced as before.
    good(&["mux", "--like", "t.pam", "--force", "other.pcm", "v.h264", "a.pcm"]);
    assert!(std::fs::read(dir.join("other.pcm")).unwrap() == before[0]);
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn mistyped_commands_are_refused() {
    let dir = temp_dir("options");
    std::fs::write(dir.join("v.h264"), Video::default().stream(&pictures(1, 5, false, |_| 100))).unwrap();
    for (args, want) in [
        (&["create", "o.pam"][..], "--video IN.h264 is needed"),
        (&["create", "--video", "v.h264"], "exactly one output"),
        (&["create", "--video", "v.h264", "o.pam", "p.pam"], "exactly one output"),
        (&["create", "--video", "v.h264", "--video", "v.h264", "o.pam"], "given twice"),
        (&["create", "o.pam", "--video"], "needs a value"),
        (&["create", "--video", "--force", "o.pam"], "needs a value"),
        (&["create", "--video", "v.h264", "--vidoe", "o.pam"], "unknown option"),
        (&["create", "--video", "v.h264", "--fps", "26", "o.pam"], "not one of 23.976"),
        (&["create", "--video", "v.h264", "--mux-rate", "fast", "o.pam"], "not a number"),
    ] {
        let (code, _, err) = tool(&dir, args);
        assert!(code == 1 && err.contains(want), "{args:?}: {err}");
    }
    assert!(!dir.join("o.pam").exists());
    let _ = std::fs::remove_dir_all(&dir);
}

#[cfg(unix)] // Unix resolves x/new/.. only after mkdir (Windows collapses .. lexically before mkdir)
#[test]
fn extract_rechecks_existing_file_after_mkdir() {
    let dir = temp_dir("extract-recheck-file");
    let video = Video::default().stream(&pictures(1, 5, false, |_| 100));
    let pcm = lpcm(4);
    let pamf = create_pamf(&video, Some(&pcm), &CreateOptions::default()).unwrap();
    std::fs::write(dir.join("in.pam"), &pamf).unwrap();
    std::fs::create_dir(dir.join("x")).unwrap();
    std::fs::write(dir.join("x/stream-1.pcm"), "old").unwrap();

    let (code, _, err) = tool(&dir, &["extract", "in.pam", "x/new/.."]);
    assert!(code == 1 && err.contains("stream-1.pcm"), "code={code} err={err:?}");
    assert_eq!(std::fs::read(dir.join("x/stream-1.pcm")).unwrap(), b"old");
    assert!(!dir.join("x/stream-0.h264").exists(), "stream-0.h264 must not be created");
    let _ = std::fs::remove_dir_all(&dir);
}

#[cfg(unix)] // uses POSIX symlinks and Unix post-mkdir x/new/.. resolution
#[test]
fn extract_rechecks_symlink_after_mkdir_with_force() {
    let dir = temp_dir("extract-recheck-symlink");
    let video = Video::default().stream(&pictures(1, 5, false, |_| 100));
    let pcm = lpcm(4);
    let pamf = create_pamf(&video, Some(&pcm), &CreateOptions::default()).unwrap();
    std::fs::write(dir.join("in.pam"), &pamf).unwrap();
    std::fs::create_dir(dir.join("x")).unwrap();
    std::fs::write(dir.join("target.pcm"), "old").unwrap();
    std::os::unix::fs::symlink(dir.join("target.pcm"), dir.join("x/stream-1.pcm")).unwrap();

    let (code, _, err) = tool(&dir, &["extract", "--force", "in.pam", "x/new/.."]);
    assert!(code == 1 && err.contains("not a regular file"), "code={code} err={err:?}");
    assert!(std::fs::symlink_metadata(dir.join("x/stream-1.pcm")).unwrap().is_symlink());
    assert_eq!(std::fs::read(dir.join("target.pcm")).unwrap(), b"old");
    assert!(!dir.join("x/stream-0.h264").exists(), "stream-0.h264 must not be created");
    let _ = std::fs::remove_dir_all(&dir);
}

#[cfg(unix)] // uses POSIX mkfifo named pipes
#[test]
fn extract_from_fifo_with_force_does_not_hang() {
    use std::process::Stdio;
    use std::time::{Duration, Instant};

    let dir = temp_dir("extract-fifo");
    let video = Video::default().stream(&pictures(1, 5, false, |_| 100));
    let pcm = lpcm(4);
    let pamf = create_pamf(&video, Some(&pcm), &CreateOptions::default()).unwrap();
    let fifo = dir.join("in.pam");
    let mkfifo = Command::new("mkfifo").arg(&fifo).status().expect("failed to run mkfifo");
    assert!(mkfifo.success(), "mkfifo failed: {mkfifo}");

    std::fs::create_dir(dir.join("x")).unwrap();
    std::fs::write(dir.join("x/stream-0.h264"), "old").unwrap();
    std::fs::write(dir.join("x/stream-1.pcm"), "old").unwrap();

    let fifo_writer = fifo.clone();
    let pamf_writer = pamf.clone();
    let writer = std::thread::spawn(move || {
        std::fs::write(&fifo_writer, &pamf_writer).expect("write to fifo failed");
    });

    let mut child = Command::new(program::pamftool())
        .current_dir(&dir)
        .args(["extract", "--force", "in.pam", "x"])
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .expect("failed to spawn pamftool");

    let deadline = Instant::now() + Duration::from_secs(10);
    let status = loop {
        if let Some(s) = child.try_wait().unwrap() {
            break s;
        }
        if Instant::now() >= deadline {
            let _ = child.kill();
            let _ = child.wait();
            let _ = std::fs::remove_dir_all(&dir);
            panic!("pamftool extract --force hung on FIFO input past 10s");
        }
        std::thread::sleep(Duration::from_millis(25));
    };

    writer.join().unwrap();
    let out = child.wait_with_output().unwrap();
    let err = String::from_utf8_lossy(&out.stderr);
    assert_eq!(status.code(), Some(0), "expected exit 0, got {:?}: {err}", status.code());
    assert_eq!(std::fs::read(dir.join("x/stream-0.h264")).unwrap(), video);
    assert_eq!(std::fs::read(dir.join("x/stream-1.pcm")).unwrap(), pcm);
    let _ = std::fs::remove_dir_all(&dir);
}
