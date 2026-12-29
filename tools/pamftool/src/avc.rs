//! H.264 (ITU-T H.264 / ISO/IEC 14496-10) byte stream reader for `create`.
//!
//! It reads what a PAMF needs to know about a finished stream and nothing else:
//! where each access unit starts, which ones are IDR and reference pictures, the
//! decoding and the display order, and the sequence parameters that the header
//! repeats.  No picture data is decoded and no byte is changed.
//!
//! Everything outside the supported profile is refused by name (see
//! [`AvcError`]), never guessed at.

use crate::{buffer, list, push, NoMemory};

/// Why an H.264 stream cannot be used.  Pictures are numbered from 0 in decoding
/// order.
#[derive(Debug, thiserror::Error, PartialEq, Eq)]
pub enum AvcError {
    #[error(transparent)]
    NoMemory(#[from] NoMemory),
    #[error("the video does not start with an access unit delimiter (00 00 00 01 09); encode it with delimiters (x264: --aud)")]
    NoLeadingDelimiter,
    #[error("picture {picture}: a second picture follows without an access unit delimiter; encode the video with delimiters (x264: --aud)")]
    MissingDelimiter { picture: usize },
    #[error("access unit {picture} holds no picture")]
    EmptyAccessUnit { picture: usize },
    #[error("the first picture is not an IDR picture with its SPS and PPS")]
    FirstPictureNotIdr,
    #[error("picture {picture}: the {what} is cut short or damaged")]
    Damaged { picture: usize, what: &'static str },
    #[error("picture {picture}: {what} is not supported")]
    Unsupported { picture: usize, what: String },
    #[error("picture {picture}: the SPS differs from the first one; the parameters of a stream must not change")]
    SpsChanged { picture: usize },
    #[error("picture {picture}: the slices of one picture disagree about {what}")]
    SlicesDisagree { picture: usize, what: &'static str },
    #[error("picture {picture}: frame_num is {got}, expected {want}; a picture is missing")]
    FrameNumGap { picture: usize, got: u32, want: u32 },
    #[error("the display order in the pictures {first}..{last} has a gap or a repeated position; only a constant frame rate is supported")]
    UnevenDisplayOrder { first: usize, last: usize },
}

/// The colour description of the VUI video_signal_type block.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) struct SignalType {
    pub video_format: u8,
    pub full_range: bool,
    pub primaries: u8,
    pub transfer: u8,
    pub matrix: u8,
}

/// The parts of a sequence parameter set that the slice headers or the PAMF
/// header need.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub(crate) struct Sps {
    id: u32,
    pub profile: u8,
    pub level: u8,
    log2_max_frame_num: u32,
    poc_type: u32,
    log2_max_poc_lsb: u32,
    pub width_mbs: u32,
    pub height_mbs: u32,
    /// frame_crop_*_offset (left, right, top, bottom), in the units of the SPS.
    pub crop: [u32; 4],
    pub aspect_idc: u8,
    pub sar: (u16, u16),
    pub signal: Option<SignalType>,
    /// num_units_in_tick, time_scale, fixed_frame_rate_flag.
    pub timing: Option<(u32, u32, bool)>,
}

#[derive(Debug, Clone, Copy)]
struct Pps {
    sps_id: u32,
    cabac: bool,
    bottom_field_pic_order: bool,
    num_ref_idx: [u32; 2],
    weighted_pred: bool,
    weighted_bipred_idc: u32,
}

/// One access unit (one frame).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) struct Picture {
    /// Offset of the access unit in the stream; it reaches to the next one.
    pub start: usize,
    pub size: usize,
    pub is_reference: bool,
    /// An IDR picture that comes with its SPS, and from which on every picture
    /// uses a PPS that was sent here or later: decoding can start here.
    pub is_entry: bool,
    /// The place in the display order of the whole stream.
    pub display: usize,
}

/// A whole parsed stream.
#[derive(Debug)]
pub(crate) struct AvcStream {
    pub sps: Sps,
    pub cabac: bool,
    /// The smallest number of slices any picture has.
    pub min_slices: usize,
    pub pictures: Vec<Picture>,
}

/// A bit reader over the payload of a NAL unit, without its emulation
/// prevention bytes.  Every read is checked: `None` means the data ended.
struct Bits {
    data: Vec<u8>,
    pos: usize,
}

impl Bits {
    /// `nal` starts at the NAL header byte.  At most `limit` payload bytes are
    /// copied; a slice header never needs the slice data behind it.
    fn new(nal: &[u8], limit: usize) -> Self {
        let mut data = Vec::with_capacity(limit.min(nal.len()));
        let mut zeros = 0;
        for &b in &nal[1..] {
            if zeros >= 2 && b == 3 {
                zeros = 0;
                continue;
            }
            zeros = if b == 0 { zeros + 1 } else { 0 };
            data.push(b);
            if data.len() == limit {
                break;
            }
        }
        Bits { data, pos: 0 }
    }

    fn bit(&mut self) -> Option<bool> {
        let b = *self.data.get(self.pos / 8)?;
        let v = b >> (7 - self.pos % 8) & 1;
        self.pos += 1;
        Some(v == 1)
    }

    fn u(&mut self, n: u32) -> Option<u32> {
        let mut v = 0u32;
        for _ in 0..n {
            v = v << 1 | u32::from(self.bit()?);
        }
        Some(v)
    }

    fn ue(&mut self) -> Option<u32> {
        let mut zeros = 0;
        while !self.bit()? {
            zeros += 1;
            if zeros > 31 {
                return None;
            }
        }
        Some((1u32 << zeros) - 1 + self.u(zeros)?)
    }

    fn se(&mut self) -> Option<i64> {
        let k = i64::from(self.ue()?);
        Some(if k % 2 == 1 { (k + 1) / 2 } else { -(k / 2) })
    }
}

/// The largest slice header is far below this (two weight tables of 32 entries).
const HEADER_LIMIT: usize = 4096;

type Unsupported = String;

/// Read an SPS.  The outer `None` means damaged data, the inner error a feature
/// outside the supported profile.
fn parse_sps(nal: &[u8]) -> Option<Result<Sps, Unsupported>> {
    let mut b = Bits::new(nal, HEADER_LIMIT);
    let profile = b.u(8)? as u8;
    b.u(8)?; // constraint flags
    let level = b.u(8)? as u8;
    if profile != 77 && profile != 100 {
        return Some(Err(format!("H.264 profile {profile} (only Main, 77, and High, 100, are)")));
    }
    if level > 42 {
        return Some(Err(format!("H.264 level {}.{} (the highest is 4.2)", level / 10, level % 10)));
    }
    let id = b.ue()?;
    if profile == 100 {
        let chroma = b.ue()?;
        if chroma != 1 {
            return Some(Err(format!("chroma format {chroma} (only 4:2:0 is)")));
        }
        let (luma, chroma) = (b.ue()?, b.ue()?);
        if luma != 0 || chroma != 0 {
            return Some(Err("more than 8 bits per sample".into()));
        }
        b.bit()?; // qpprime_y_zero_transform_bypass_flag
        if b.bit()? {
            for i in 0..8 {
                if b.bit()? {
                    skip_scaling_list(&mut b, if i < 6 { 16 } else { 64 })?;
                }
            }
        }
    }
    let log2_max_frame_num = b.ue()?.checked_add(4)?;
    let poc_type = b.ue()?;
    let mut log2_max_poc_lsb = 0;
    match poc_type {
        0 => log2_max_poc_lsb = b.ue()?.checked_add(4)?,
        2 => {}
        other => return Some(Err(format!("picture order count type {other} (only 0 and 2 are)"))),
    }
    if log2_max_frame_num > 16 || log2_max_poc_lsb > 16 {
        return None;
    }
    b.ue()?; // max_num_ref_frames
    b.bit()?; // gaps_in_frame_num_value_allowed_flag; a real gap is refused
    let width_mbs = b.ue()?.checked_add(1)?;
    let height_mbs = b.ue()?.checked_add(1)?;
    // The system library reads only one byte of each.
    if width_mbs > 255 || height_mbs > 255 {
        return Some(Err(format!("a picture of {width_mbs} x {height_mbs} macroblocks (the most is 255 x 255)")));
    }
    if !b.bit()? {
        return Some(Err("interlaced video (frame_mbs_only_flag 0)".into()));
    }
    b.bit()?; // direct_8x8_inference_flag
    let mut crop = [0u32; 4];
    if b.bit()? {
        for c in &mut crop {
            *c = b.ue()?;
        }
        if crop.iter().any(|&c| c > 0xFFFF) {
            return Some(Err("a frame crop offset above 65535".into()));
        }
        // The offsets count pairs of pixels (4:2:0, progressive).
        let [left, right, top, bottom] = crop;
        if 2 * (left + right) >= 16 * width_mbs || 2 * (top + bottom) >= 16 * height_mbs {
            return Some(Err("a frame crop that leaves no picture".into()));
        }
    }
    let mut sps = Sps {
        id,
        profile,
        level,
        log2_max_frame_num,
        poc_type,
        log2_max_poc_lsb,
        width_mbs,
        height_mbs,
        crop,
        aspect_idc: 0,
        sar: (0, 0),
        signal: None,
        timing: None,
    };
    if b.bit()? {
        parse_vui(&mut b, &mut sps)?;
    }
    Some(Ok(sps))
}

fn skip_scaling_list(b: &mut Bits, size: usize) -> Option<()> {
    let (mut last, mut next) = (8i64, 8i64);
    for _ in 0..size {
        if next != 0 {
            next = (last + b.se()?).rem_euclid(256);
        }
        if next != 0 {
            last = next;
        }
    }
    Some(())
}

/// The VUI up to the timing block; what follows it is not needed.
fn parse_vui(b: &mut Bits, sps: &mut Sps) -> Option<()> {
    if b.bit()? {
        sps.aspect_idc = b.u(8)? as u8;
        if sps.aspect_idc == 255 {
            sps.sar = (b.u(16)? as u16, b.u(16)? as u16);
        }
    }
    if b.bit()? {
        b.bit()?; // overscan_appropriate_flag
    }
    if b.bit()? {
        // Without a colour description the three codes are 2, "unspecified".
        let mut s = SignalType { video_format: b.u(3)? as u8, full_range: b.bit()?, primaries: 2, transfer: 2, matrix: 2 };
        if b.bit()? {
            s.primaries = b.u(8)? as u8;
            s.transfer = b.u(8)? as u8;
            s.matrix = b.u(8)? as u8;
        }
        sps.signal = Some(s);
    }
    if b.bit()? {
        b.ue()?; // chroma_sample_loc_type_top_field
        b.ue()?; // chroma_sample_loc_type_bottom_field
    }
    if b.bit()? {
        sps.timing = Some((b.u(32)?, b.u(32)?, b.bit()?));
    }
    Some(())
}

/// Read a PPS: its id and the rest.
fn parse_pps(nal: &[u8]) -> Option<Result<(u32, Pps), Unsupported>> {
    let mut b = Bits::new(nal, HEADER_LIMIT);
    let (id, sps_id) = (b.ue()?, b.ue()?);
    let cabac = b.bit()?;
    let bottom_field_pic_order = b.bit()?;
    if b.ue()? != 0 {
        return Some(Err("slice groups".into()));
    }
    let num_ref_idx = [b.ue()?.checked_add(1)?, b.ue()?.checked_add(1)?];
    let weighted_pred = b.bit()?;
    let weighted_bipred_idc = b.u(2)?;
    b.se()?; // pic_init_qp_minus26
    b.se()?; // pic_init_qs_minus26
    b.se()?; // chroma_qp_index_offset
    b.bit()?; // deblocking_filter_control_present_flag
    b.bit()?; // constrained_intra_pred_flag
    if b.bit()? {
        return Some(Err("redundant slices".into()));
    }
    Some(Ok((id, Pps { sps_id, cabac, bottom_field_pic_order, num_ref_idx, weighted_pred, weighted_bipred_idc })))
}

/// What the slices of one picture must agree about.
#[derive(Clone, Copy, PartialEq, Eq)]
struct SliceInfo {
    first_mb: u32,
    pps_id: u32,
    frame_num: u32,
    poc_lsb: u32,
    delta_bottom: i64,
}

/// Read a slice header up to and including dec_ref_pic_marking, because a memory
/// management operation 5 there would restart the picture order count.
fn parse_slice(
    nal: &[u8],
    sps: &Sps,
    pps_of: impl Fn(u32) -> Option<Pps>,
) -> Option<Result<(SliceInfo, Pps), Unsupported>> {
    let is_idr = nal[0] & 31 == 5;
    let mut b = Bits::new(nal, HEADER_LIMIT);
    let first_mb = b.ue()?;
    let slice_type = b.ue()?;
    let pps_id = b.ue()?;
    let pps = pps_of(pps_id)?;
    let (is_p, is_b) = match slice_type {
        0 | 5 => (true, false),
        1 | 6 => (false, true),
        2 | 7 => (false, false),
        3 | 4 | 8 | 9 => return Some(Err("an SP or SI slice".into())),
        _ => return None,
    };
    let frame_num = b.u(sps.log2_max_frame_num)?;
    if is_idr {
        b.ue()?; // idr_pic_id
    }
    let (mut poc_lsb, mut delta_bottom) = (0, 0);
    if sps.poc_type == 0 {
        poc_lsb = b.u(sps.log2_max_poc_lsb)?;
        if pps.bottom_field_pic_order {
            delta_bottom = b.se()?;
        }
    }
    let mut num_ref_idx = pps.num_ref_idx;
    if is_b {
        b.bit()?; // direct_spatial_mv_pred_flag
    }
    let lists = usize::from(is_p) + 2 * usize::from(is_b);
    if lists > 0 {
        if b.bit()? {
            for n in num_ref_idx.iter_mut().take(lists) {
                *n = b.ue()?.checked_add(1)?;
            }
        }
        if num_ref_idx.iter().take(lists).any(|&n| n > 32) {
            return None;
        }
        for _ in 0..lists {
            if b.bit()? {
                loop {
                    match b.ue()? {
                        0..=2 => b.ue()?,
                        3 => break,
                        _ => return None,
                    };
                }
            }
        }
    }
    if (is_p && pps.weighted_pred) || (is_b && pps.weighted_bipred_idc == 1) {
        b.ue()?; // luma_log2_weight_denom
        b.ue()?; // chroma_log2_weight_denom
        for n in num_ref_idx.iter().take(lists) {
            for _ in 0..*n {
                for values in [2, 4] {
                    if b.bit()? {
                        for _ in 0..values {
                            b.se()?;
                        }
                    }
                }
            }
        }
    }
    if nal[0] >> 5 & 3 != 0 {
        if is_idr {
            b.u(2)?; // no_output_of_prior_pics_flag, long_term_reference_flag
        } else if b.bit()? {
            loop {
                match b.ue()? {
                    0 => break,
                    1 | 2 | 4 | 6 => {
                        b.ue()?;
                    }
                    3 => {
                        b.ue()?;
                        b.ue()?;
                    }
                    5 => return Some(Err("memory management operation 5 (a restart of the picture order without an IDR picture)".into())),
                    _ => return None,
                }
            }
        }
    }
    Some(Ok((SliceInfo { first_mb, pps_id, frame_num, poc_lsb, delta_bottom }, pps)))
}

/// The NAL units of a byte stream: the offset of the start code (with one
/// leading zero byte, when there is one) and the bytes of the unit.
fn nal_units(data: &[u8]) -> Result<Vec<(usize, &[u8])>, NoMemory> {
    let mut codes = Vec::new();
    let mut i = 0;
    while i + 3 <= data.len() {
        // The third byte decides how far the next start code can be at least.
        match data[i + 2] {
            1 if data[i] == 0 && data[i + 1] == 0 => {
                push(&mut codes, i)?;
                i += 3;
            }
            0 => i += 1,
            _ => i += 3,
        }
    }
    let mut out = buffer(codes.len())?;
    for (k, &code) in codes.iter().enumerate() {
        let end = codes.get(k + 1).copied().unwrap_or(data.len());
        let mut unit = &data[code + 3..end];
        while let [rest @ .., 0] = unit {
            unit = rest;
        }
        let start = if code > 0 && data[code - 1] == 0 { code - 1 } else { code };
        out.push((start, unit));
    }
    Ok(out)
}

/// Read an SPS of profile 44, 66, 77, 88, 100, 110, 122 or 244 through to its end,
/// which `parse_sps` does not do.
/// `None` means that this is none: the stop bit has to be where the last field ends,
/// and other bytes that begin like an SPS do not have it there.
fn read_whole_sps(nal: &[u8]) -> Option<()> {
    let mut b = Bits::new(nal, HEADER_LIMIT);
    let profile = b.u(8)?;
    b.u(16)?; // constraint flags and level
    b.ue()?;
    match profile {
        66 | 77 | 88 => {}
        44 | 100 | 110 | 122 | 244 => {
            let chroma = b.ue().filter(|&c| c <= 3)?;
            if chroma == 3 {
                b.bit()?; // separate_colour_plane_flag
            }
            b.ue()?;
            b.ue()?;
            b.bit()?; // qpprime_y_zero_transform_bypass_flag
            if b.bit()? {
                for i in 0..if chroma == 3 { 12 } else { 8 } {
                    if b.bit()? {
                        skip_scaling_list(&mut b, if i < 6 { 16 } else { 64 })?;
                    }
                }
            }
        }
        _ => return None,
    }
    b.ue()?; // log2_max_frame_num_minus4
    match b.ue()? {
        0 => {
            b.ue()?;
        }
        1 => {
            b.bit()?; // delta_pic_order_always_zero_flag
            b.se()?;
            b.se()?;
            for _ in 0..b.ue().filter(|&n| n <= 255)? {
                b.se()?;
            }
        }
        2 => {}
        _ => return None,
    }
    b.ue()?; // max_num_ref_frames
    b.bit()?;
    b.ue()?; // the size
    b.ue()?;
    if !b.bit()? {
        b.bit()?; // mb_adaptive_frame_field_flag
    }
    b.bit()?;
    if b.bit()? {
        for _ in 0..4 {
            b.ue()?;
        }
    }
    if b.bit()? {
        parse_vui(&mut b, &mut Sps::default())?;
        let hrd = [read_hrd(&mut b)?, read_hrd(&mut b)?];
        if hrd != [false; 2] {
            b.bit()?; // low_delay_hrd_flag
        }
        b.bit()?; // pic_struct_present_flag
        if b.bit()? {
            b.bit()?; // motion_vectors_over_pic_boundaries_flag
            for _ in 0..6 {
                b.ue()?;
            }
        }
    }
    let mut end = b.bit()?;
    while let Some(bit) = b.bit() {
        end &= !bit;
    }
    end.then_some(())
}

/// Read the flag of an HRD block and the block; returns the flag.
fn read_hrd(b: &mut Bits) -> Option<bool> {
    let present = b.bit()?;
    if present {
        let count = b.ue().filter(|&n| n <= 31)? + 1;
        b.u(8)?; // bit_rate_scale, cpb_size_scale
        for _ in 0..count {
            b.ue()?;
            b.ue()?;
            b.bit()?;
        }
        b.u(20)?; // four lengths
    }
    Some(present)
}

/// Whether the data begins as H.264, also of a kind that `create` refuses: with a
/// whole sequence parameter set, alone or behind an access unit delimiter.
pub fn begins_as_avc(data: &[u8]) -> bool {
    let Ok(units) = nal_units(&data[..data.len().min(2 * HEADER_LIMIT)]) else { return false };
    let kind = |i: usize| units.get(i).and_then(|(_, unit)| unit.first()).map(|header| header & 0x9F);
    let sps = match (kind(0), kind(1)) {
        (Some(7), _) => 0,
        (Some(9), Some(7)) => 1,
        _ => return false,
    };
    data[..units[0].0].iter().all(|&b| b == 0) && read_whole_sps(units[sps].1).is_some()
}

/// Parse a whole H.264 byte stream.
pub(crate) fn parse_avc(data: &[u8]) -> Result<AvcStream, AvcError> {
    let units = nal_units(data)?;
    match units.first() {
        Some((0, unit)) if unit.first().is_some_and(|h| h & 31 == 9) => {}
        _ => return Err(AvcError::NoLeadingDelimiter),
    }
    // The access units: from one delimiter to the next.
    let mut groups: Vec<(usize, Vec<&[u8]>)> = Vec::new();
    for (start, unit) in units {
        let header = *unit.first().ok_or(AvcError::Damaged { picture: groups.len().saturating_sub(1), what: "NAL unit" })?;
        if header & 31 == 9 {
            push(&mut groups, (start, Vec::new()))?;
        }
        push(&mut groups.last_mut().expect("the first unit is a delimiter").1, unit)?;
    }

    let mut sps: Option<(&[u8], Sps)> = None;
    // Each PPS with the picture that it was last sent with.
    let mut pps_table: std::collections::HashMap<u32, (usize, Pps)> = std::collections::HashMap::new();
    let mut pps_sent_with: Vec<usize> = buffer(groups.len())?;
    let mut cabac: Option<bool> = None;
    let mut min_slices = usize::MAX;
    let mut pictures: Vec<Picture> = buffer(groups.len())?;
    let mut order: Vec<i64> = buffer(groups.len())?;
    let mut idr = Vec::new();
    let mut prev_ref_frame_num = 0u32;
    let (mut prev_msb, mut prev_lsb) = (0i64, 0i64);

    for (picture, (start, group)) in groups.iter().enumerate() {
        let damaged = |what| AvcError::Damaged { picture, what };
        let unsupported = |what| AvcError::Unsupported { picture, what };
        let mut has_sps = false;
        let mut slices = 0usize;
        let mut first: Option<(u8, SliceInfo)> = None;
        for &unit in group {
            if unit[0] & 0x80 != 0 {
                return Err(damaged("NAL unit header"));
            }
            match unit[0] & 31 {
                // A parameter set behind a slice belongs to the next picture.
                7 | 8 if first.is_some() => return Err(AvcError::MissingDelimiter { picture }),
                7 => {
                    match &sps {
                        Some((known, _)) if *known == unit => {}
                        Some(_) => return Err(AvcError::SpsChanged { picture }),
                        None => {
                            let parsed = parse_sps(unit).ok_or(damaged("SPS"))?.map_err(unsupported)?;
                            sps = Some((unit, parsed));
                        }
                    }
                    has_sps = true;
                }
                8 => {
                    let (id, pps) = parse_pps(unit).ok_or(damaged("PPS"))?.map_err(unsupported)?;
                    pps_table.insert(id, (picture, pps));
                }
                kind @ (1 | 5) => {
                    let Some((_, s)) = &sps else { return Err(AvcError::FirstPictureNotIdr) };
                    let (info, pps) = parse_slice(unit, s, |id| pps_table.get(&id).map(|p| p.1))
                        .ok_or(damaged("slice header"))?
                        .map_err(unsupported)?;
                    if pps.sps_id != s.id {
                        return Err(unsupported("a PPS for another SPS".into()));
                    }
                    // The header has one entropy mode for the whole stream.
                    if *cabac.get_or_insert(pps.cabac) != pps.cabac {
                        return Err(unsupported("a change of the entropy coding mode".into()));
                    }
                    slices += 1;
                    match first {
                        None if info.first_mb != 0 => return Err(damaged("first slice")),
                        None => first = Some((unit[0], info)),
                        Some(_) if info.first_mb == 0 => return Err(AvcError::MissingDelimiter { picture }),
                        Some((header, f)) => {
                            let same_kind = header & 31 == kind && (header >> 5 & 3 == 0) == (unit[0] >> 5 & 3 == 0);
                            if !same_kind {
                                return Err(AvcError::SlicesDisagree { picture, what: "the kind of picture" });
                            }
                            if f.pps_id != info.pps_id {
                                return Err(AvcError::SlicesDisagree { picture, what: "its PPS" });
                            }
                            if (f.frame_num, f.poc_lsb, f.delta_bottom) != (info.frame_num, info.poc_lsb, info.delta_bottom) {
                                return Err(AvcError::SlicesDisagree { picture, what: "its number" });
                            }
                        }
                    }
                }
                // SEI, delimiter, end of sequence, end of stream, filler data.
                6 | 9..=12 => {}
                other => return Err(unsupported(format!("NAL unit type {other}"))),
            }
        }
        let Some((header, info)) = first else { return Err(AvcError::EmptyAccessUnit { picture }) };
        let is_idr = header & 31 == 5;
        let is_reference = header >> 5 & 3 != 0;
        if picture == 0 && !(is_idr && has_sps) {
            return Err(AvcError::FirstPictureNotIdr);
        }
        let s = &sps.as_ref().expect("a slice was read").1;
        if is_idr {
            if info.frame_num != 0 || !is_reference {
                return Err(damaged("IDR slice header"));
            }
            push(&mut idr, picture)?;
            (prev_msb, prev_lsb) = (0, 0);
        } else {
            let want = (prev_ref_frame_num + 1) % (1 << s.log2_max_frame_num);
            if info.frame_num != want {
                return Err(AvcError::FrameNumGap { picture, got: info.frame_num, want });
            }
        }
        if is_reference {
            prev_ref_frame_num = info.frame_num;
        }
        // The picture order count, 8.2.1.  With type 2 the display order is the
        // decoding order by definition.
        order.push(if s.poc_type == 0 {
            let (lsb, max) = (i64::from(info.poc_lsb), 1i64 << s.log2_max_poc_lsb);
            let msb = if lsb < prev_lsb && prev_lsb - lsb >= max / 2 {
                prev_msb + max
            } else if lsb > prev_lsb && lsb - prev_lsb > max / 2 {
                prev_msb - max
            } else {
                prev_msb
            };
            if is_reference {
                (prev_msb, prev_lsb) = (msb, lsb);
            }
            msb + lsb + info.delta_bottom.min(0)
        } else {
            (picture - idr.last().expect("the first picture is IDR")) as i64
        });
        pps_sent_with.push(pps_table[&info.pps_id].0);
        min_slices = min_slices.min(slices);
        let end = groups.get(picture + 1).map_or(data.len(), |g| g.0);
        pictures.push(Picture {
            start: *start,
            size: end - start,
            is_reference,
            is_entry: is_idr && has_sps,
            display: 0,
        });
    }

    // A decoder that starts at a picture has no older PPS, for the whole rest.
    let mut oldest = usize::MAX;
    for (i, p) in pictures.iter_mut().enumerate().rev() {
        oldest = oldest.min(pps_sent_with[i]);
        p.is_entry &= oldest >= i;
    }

    assign_display_order(&mut pictures, &order, &idr)?;
    let (_, sps) = sps.expect("the first picture has an SPS");
    Ok(AvcStream { sps, cabac: cabac.expect("a slice was read"), min_slices, pictures })
}

/// Turn the picture order counts into places in the display order.  Every IDR
/// picture starts a new count.  A constant frame rate means equal steps, 2 (or 1)
/// per frame; anything else would need times that the stream does not give.
fn assign_display_order(pictures: &mut [Picture], order: &[i64], idr: &[usize]) -> Result<(), AvcError> {
    let mut step = None;
    for (k, &first) in idr.iter().enumerate() {
        let end = idr.get(k + 1).copied().unwrap_or(pictures.len());
        let mut sorted = list(first..end)?;
        sorted.sort_by_key(|&p| order[p]);
        let uneven = AvcError::UnevenDisplayOrder { first, last: end - 1 };
        if sorted[0] != first {
            return Err(uneven);
        }
        for pair in sorted.windows(2) {
            let d = order[pair[1]] - order[pair[0]];
            if !(1..=2).contains(&d) || *step.get_or_insert(d) != d {
                return Err(uneven);
            }
        }
        for (place, &p) in sorted.iter().enumerate() {
            pictures[p].display = first + place;
        }
    }
    Ok(())
}
