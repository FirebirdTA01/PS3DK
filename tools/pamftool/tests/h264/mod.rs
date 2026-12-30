//! Synthetic H.264 streams, made bit by bit: real parameter sets and slice headers
//! with filler behind them.  No decoder could show these pictures, but everything
//! that pamftool reads is there.  The tests of pamf-gui use this file too.

#![allow(dead_code)]

#[derive(Default)]
pub struct BitWriter {
    bits: Vec<bool>,
}

impl BitWriter {
    pub fn u(&mut self, n: u32, v: u32) -> &mut Self {
        self.bits.extend((0..n).rev().map(|i| v >> i & 1 == 1));
        self
    }
    pub fn ue(&mut self, v: u32) -> &mut Self {
        let n = 32 - (v + 1).leading_zeros();
        self.u(n - 1, 0).u(n, v + 1)
    }
    /// The NAL unit with its start code, stop bit and emulation prevention.
    pub fn nal(&self, header: u8, filler: usize) -> Vec<u8> {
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
pub struct Video {
    pub profile: u8,
    pub level: u8,
    pub width_mbs: u32,
    pub height_mbs: u32,
    pub poc_type: u32,
    pub progressive: bool,
    pub crop: Option<[u32; 4]>,
    pub aspect: Option<(u8, u16, u16)>,
    pub signal: Option<[u8; 3]>,
    /// num_units_in_tick, time_scale, fixed_frame_rate_flag
    pub timing: Option<(u32, u32, bool)>,
    pub cabac: bool,
    pub slices: u32,
    pub delimiters: bool,
    /// (id, SPS id) of each PPS sent with an IDR picture.
    pub sent_pps: Vec<(u32, u32)>,
    /// The PPS of the first slice of a picture, and of the others.
    pub used_pps: [u32; 2],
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
pub struct Pic {
    pub kind: Kind,
    /// The place in the display order since the last IDR picture.
    pub display: u32,
    pub filler: usize,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Kind {
    Idr,
    /// An IDR picture without SPS and PPS.
    BareIdr,
    P,
    B,
}

impl Video {
    pub fn sps(&self) -> Vec<u8> {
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

    pub fn pps(&self, id: u32, sps_id: u32) -> Vec<u8> {
        let mut b = BitWriter::default();
        b.ue(id).ue(sps_id).u(1, self.cabac.into()).u(1, 0).ue(0).ue(0).ue(0).u(1, 0).u(2, 0);
        b.ue(0).ue(0).ue(0).u(1, 1).u(1, 0).u(1, 0);
        b.nal(0x68, 0)
    }

    /// The access units of the stream, one entry per picture.
    pub fn units(&self, pics: &[Pic]) -> Vec<Vec<u8>> {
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

    pub fn stream(&self, pics: &[Pic]) -> Vec<u8> {
        self.units(pics).concat()
    }
}

/// `groups` IDR periods of `len` pictures.  With `b_pictures`, I P B P B ...:
/// each P picture is shown after the B picture that follows it.
pub fn pictures(groups: usize, len: usize, b_pictures: bool, filler: impl Fn(usize) -> usize) -> Vec<Pic> {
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
