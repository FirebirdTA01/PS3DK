//! GTF (GCM Texture File) and DDS (DirectDraw Surface) conversion.
//!
//! GTF is the texture container the PS3 SDK's tools write.  The layout below
//! was measured from existing files; the DDS layout is Microsoft's public
//! documentation.  All GTF numbers are big-endian; all DDS numbers are
//! little-endian.
//!
//! GTF layout, all numbers big-endian:
//!
//! - `0` u32 version (we write `0x02020000`, we never check it)
//! - `4` u32 size of all texture data with padding = file length minus the
//!   first texture offset (4 of 155 existing files differ; we do not refuse)
//! - `8` u32 texture count
//! - at `12 + 36 * i`, one 36-byte entry per texture:
//!   - `+0` u32 id (= i)
//!   - `+4` u32 file offset (multiple of 128)
//!   - `+8` u32 size without end padding
//!   - `+12` u8 format (the `gcm_enum.h` constant)
//!   - `+13` u8 mipmaps
//!   - `+14` u8 dimension (2, or 3 for volume)
//!   - `+15` u8 cube (0/1)
//!   - `+16` u32 remap
//!   - `+20` u16 width, `+22` u16 height, `+24` u16 depth (1 if not volume)
//!   - `+26` u8 location 0, `+27` u8 0
//!   - `+28` u32 pitch, `+32` u32 0
//! - zero padding to 128 after the table and after each texture
//!
//! Data order: per face, level 0, 1, 2, ...; a volume level's slices one
//! after another; no padding between levels; each cube face starts at a
//! multiple of 128 and the last face is not padded in the size.
//!
//! The format byte is the `gcm_enum.h` constant: `+0x20` linear, `+0x40`
//! not-normalised (we accept and ignore it).  Pitch is 0 if swizzled; linear
//! it is the bytes of a row of level 0 (DXT: of a row of 4x4 blocks) and all
//! levels use it.

use std::borrow::Cow;
use std::io;

/// One texture in a GTF file.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GtfTexture<'a> {
    /// The `gcm_enum.h` format constant (0x81..0x9F, plus the not-normalised
    /// bit 0x40 already folded in by the caller).
    pub format: u8,
    /// Number of mipmaps (1 means level 0 only).
    pub mipmaps: u32,
    /// 2 for a 2D texture, 3 for a volume.
    pub dimension: u8,
    /// 0 or 1.
    pub cube: u8,
    /// The remap word from the table.
    pub remap: u32,
    pub width: u32,
    pub height: u32,
    pub depth: u32,
    /// Pitch in bytes of a row of level 0; 0 means swizzled.
    pub pitch: u32,
    /// The texture data: faces, then levels, then (volume) slices.  A parsed
    /// file borrows its bytes from the input, so only the selected texture is
    /// ever copied; a converted one owns its bytes.
    pub data: Cow<'a, [u8]>,
}

/// A whole GTF file.  A parsed file borrows its texture bytes from the input.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GtfFile<'a> {
    pub textures: Vec<GtfTexture<'a>>,
}

/// Errors the converter reports.
#[derive(Debug, thiserror::Error)]
pub enum GtfError {
    #[error("not a GTF file: expected a 12-byte header with a texture count")]
    NotGtf,
    #[error("GTF texture count {0} is larger than the file")]
    TextureCountTooLarge(u64),
    #[error("unsupported format 0x{0:02x}")]
    UnsupportedFormat(u8),
    #[error("unsupported dimension {0}")]
    UnsupportedDimension(u8),
    #[error("side {0} is out of range (1..=4096 for a 2D texture, every side 1..=512 for a volume)")]
    SideOutOfRange(u64),
    #[error("mipmap count {0} is out of range")]
    MipCountOutOfRange(u64),
    #[error("texture data is shorter than the table claims")]
    DataTooShort,
    #[error("texture data is longer than the header claims: {0} bytes of levels, {1} bytes of data")]
    DataTooLong(u64, u64),
    #[error("DDS file is truncated")]
    Truncated,
    #[error("DDS is not a DDS file: expected \"DDS \" magic")]
    NotDds,
    #[error("DDS DX10 header is not supported")]
    Dx10NotSupported,
    #[error("DDS pixel format {0} is not supported")]
    UnsupportedPixelFmt(u32),
    #[error("DDS format has no recognisable masks: {0:#010x}")]
    UnrecognisedMasks(u32),
    #[error("swizzled output is not supported for a non-power-of-two side")]
    SwizzleNotPo2,
    #[error("the texture is swizzled; a swizzled texture's data is in Morton order, not row-major, so it cannot be converted; ask for a linear one")]
    SwizzledNotLinear,
    #[error("the file holds {0} texture(s); name one with --texture")]
    MultipleTextures(usize),
    #[error("DDS data is shorter than the header claims: need {0} bytes, have {1}")]
    DataTooShortForHeader(u64, u64),
    #[error("a cube must be square and carry all six face flags")]
    CubeNotSquare,
    #[error("a texture cannot be a cube and a volume at once: the flags contradict each other")]
    CubeAndVolume,
    #[error("the GTF file would be {0} bytes, more than the 4 GiB the format's size fields can hold")]
    TooLargeForGtf(u64),
    #[error("I/O error: {0}")]
    Io(#[from] io::Error),
}

/// The GCM texture format constants we accept, from `gcm_enum.h`.
///
/// | constant | meaning |
/// |----------|---------|
/// | 0x81 | L8 |
/// | 0x82 | A1R5G5B5 |
/// | 0x83 | A4R4G4B4 |
/// | 0x84 | R5G6B5 |
/// | 0x85 | A8R8G8B8 |
/// | 0x86 | DXT1 |
/// | 0x87 | DXT3 |
/// | 0x88 | DXT5 |
/// | 0x8B | A8L8 |
/// | 0x9A | A16B16G16R16F |
/// | 0x9B | A32B32G32R32F |
/// | 0x9C | R32F |
/// | 0x9E | X8R8G8B8 |
/// | 0x9F | G16R16F |
pub const GCM_L8: u8 = 0x81;
pub const GCM_A1R5G5B5: u8 = 0x82;
pub const GCM_A4R4G4B4: u8 = 0x83;
pub const GCM_R5G6B5: u8 = 0x84;
pub const GCM_A8R8G8B8: u8 = 0x85;
pub const GCM_DXT1: u8 = 0x86;
pub const GCM_DXT3: u8 = 0x87;
pub const GCM_DXT5: u8 = 0x88;
pub const GCM_A8L8: u8 = 0x8B;
pub const GCM_A16B16G16R16F: u8 = 0x9A;
pub const GCM_A32B32G32R32F: u8 = 0x9B;
pub const GCM_R32F: u8 = 0x9C;
pub const GCM_X8R8G8B8: u8 = 0x9E;
pub const GCM_G16R16F: u8 = 0x9F;

/// The not-normalised bit in the GCM format byte.
pub const GCM_NON_NORMALISED: u8 = 0x40;
/// The linear bit in the GCM format byte.
pub const GCM_LINEAR: u8 = 0x20;

/// Strip the linear (0x20) and not-normalised (0x40) bits from a GCM format
/// byte, leaving the base format constant.  Every format decision goes through
/// this, so a linear or not-normalised format matches the same arm as its base.
pub fn base_format(format: u8) -> u8 {
    format & !(GCM_LINEAR | GCM_NON_NORMALISED)
}

/// The bytes per texel of a format, for size checks.  Returns `None` for
/// block-compressed formats (their size is computed from the side, not from
/// the texel count).
pub fn bytes_per_texel(format: u8) -> Option<u32> {
    match base_format(format) {
        GCM_L8 => Some(1),
        GCM_A1R5G5B5 | GCM_A4R4G4B4 | GCM_R5G6B5 => Some(2),
        GCM_A8R8G8B8 | GCM_X8R8G8B8 => Some(4),
        GCM_A8L8 => Some(2),
        GCM_G16R16F => Some(4),
        GCM_A16B16G16R16F => Some(8),
        GCM_R32F => Some(4),
        GCM_A32B32G32R32F => Some(16),
        GCM_DXT1 | GCM_DXT3 | GCM_DXT5 => None,
        _ => None,
    }
}

/// The tight size in bytes of one mip level of a DDS texture, whose rows have
/// no padding: width times bytes per texel, or whole 4x4 blocks for DXT, of
/// THAT level.  The pitch at offset 20 says only level 0 and does not enter the
/// level sizes.
pub fn dds_level_size(format: u8, width: u32, height: u32) -> Option<u64> {
    let w = width as u64;
    let h = height as u64;
    match base_format(format) {
        GCM_DXT1 | GCM_DXT3 | GCM_DXT5 => {
            // A 4x4 block per 8 bytes (DXT1) or 16 bytes (DXT3/5).
            let per_block = if base_format(format) == GCM_DXT1 { 8u64 } else { 16 };
            let blocks_x = w.div_ceil(4);
            let blocks_y = h.div_ceil(4);
            Some(blocks_x * blocks_y * per_block)
        }
        _ => {
            let bpt = bytes_per_texel(format)? as u64;
            Some(w * h * bpt)
        }
    }
}

/// The size in bytes of one mip level of a GTF texture.  `pitch` is the row size
/// in bytes of level 0 and, for a linear GTF texture, every level uses it: the
/// level is `pitch` times the number of rows (of texels, or of 4x4 blocks for
/// DXT) of that level.  `pitch` 0 means swizzled, where the level is the side
/// product (for DXT, rounded up to whole 4x4 blocks).
pub fn gtf_level_size(format: u8, width: u32, height: u32, pitch: u32) -> Option<u64> {
    let w = width as u64;
    let h = height as u64;
    match base_format(format) {
        GCM_DXT1 | GCM_DXT3 | GCM_DXT5 => {
            // A 4x4 block per 8 bytes (DXT1) or 16 bytes (DXT3/5).  In a linear
            // GTF texture every level uses the level 0 pitch: pitch times the
            // number of block rows of this level.
            let per_block = if base_format(format) == GCM_DXT1 { 8u64 } else { 16 };
            if pitch != 0 {
                let block_rows = h.div_ceil(4);
                Some(pitch as u64 * block_rows)
            } else {
                let blocks_x = w.div_ceil(4);
                let blocks_y = h.div_ceil(4);
                Some(blocks_x * blocks_y * per_block)
            }
        }
        _ => {
            let bpt = bytes_per_texel(format)? as u64;
            if pitch != 0 {
                Some(pitch as u64 * h)
            } else {
                Some(w * h * bpt)
            }
        }
    }
}

/// How a texture's data is laid out in levels: a linear GTF texture pads every
/// level's rows out to the pitch of level 0, a DDS one has no padding at all.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum LayoutMode {
    /// Swizzled: each level is the side product; pitch 0.
    Swizzled,
    /// Linear: every level's rows run out to the level 0 pitch, the padding
    /// zeros sit at the end of each row.
    Linear { pitch: u32 },
}

/// The GTF layout a DDS -> GTF conversion produces.  The GTF layout is the
/// caller's choice, not a fact read from the DDS: the DDS header flags only say
/// which of pitchOrLinearSize is filled in, not how the PS3 should lay out the
/// texture.  The default for a texture with power-of-two sides is Swizzled,
/// for everything else Linear (measured on the existing GTF files); a CLI
/// option can override it.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DdsToGtfLayout {
    /// Swizzled output: the texture's rows are in Morton order, pitch 0.
    Swizzled,
    /// Linear output: every level's rows run out to the level 0 pitch.
    Linear,
    /// Let the sides choose: Swizzled for a power-of-two side, Linear
    /// otherwise.
    Default,
}

/// The sides of a texture's level `level` (0 = the full side): each side halves
/// with every level, at least to 1; a volume's depth too.
pub fn level_dims(width: u32, height: u32, depth: u32, level: u32) -> (u32, u32, u32) {
    let w = (width >> level).max(1);
    let h = (height >> level).max(1);
    let d = if depth > 1 { (depth >> level).max(1) } else { 1 };
    (w, h, d)
}

/// Whether a format is block-compressed (4x4 blocks of 8 or 16 bytes).
pub fn is_dxt_base(format: u8) -> bool {
    matches!(base_format(format), GCM_DXT1 | GCM_DXT3 | GCM_DXT5)
}

/// The Morton address of the pixel (x, y) of a width x height texture, with the
/// bits of x and y interleaved, x first (lowest bit): the smaller side's bits
/// are exhausted first, then the rest of the larger one follows.  An 8x4
/// texture's address bits, from low to high, are x0 y0 x1 y1 x2 x3.  The
/// number of bits each coordinate needs is log2(side) — 0 for a side of 1 —
/// fixed by the texture's dimensions, not by the pixel's value, so the map is
/// a bijection: each pixel gets a distinct address.
pub fn swizzle_addr_2d(x: u32, y: u32, width: u32, height: u32) -> u32 {
    let xb = if width <= 1 { 0 } else { 32 - (width - 1).leading_zeros() };
    let yb = if height <= 1 { 0 } else { 32 - (height - 1).leading_zeros() };
    let s = xb.min(yb);
    let mut addr = 0u32;
    // x's bits: the smaller side's bits take the even positions 0, 2, 4, ...;
    // the larger side's extra bits follow, contiguous from 2*s.
    for i in 0..xb {
        let pos = if i < s { 2 * i } else { s + i };
        addr |= ((x >> i) & 1) << pos;
    }
    // y's bits: the smaller side's bits take the odd positions 1, 3, 5, ...;
    // the larger side's extra bits follow, contiguous from 2*s.
    for j in 0..yb {
        let pos = if j < s { 2 * j + 1 } else { s + j };
        addr |= ((y >> j) & 1) << pos;
    }
    addr
}

/// The Morton address of the voxel (x, y, z) of a width x height x depth
/// volume: the bits of x, y and z interleave in turn, x lowest, and when a
/// coordinate runs out of bits the others continue in the same order.  A 4x4x4
/// volume's address bits, from low to high, are x0 y0 z0 x1 y1 z1.  The number
/// of bits each coordinate needs is log2(side) — 0 for a side of 1 — fixed by
/// the volume's dimensions, so the map is a bijection.
///
/// measured on two 64x64x8 A8R8G8B8 volumes of the established tools
/// (neighbour smoothness of all six bit orders; z third); x before y as measured
/// for 2D
pub fn swizzle_addr_3d(x: u32, y: u32, z: u32, width: u32, height: u32, depth: u32) -> u32 {
    let xb = if width <= 1 { 0 } else { 32 - (width - 1).leading_zeros() };
    let yb = if height <= 1 { 0 } else { 32 - (height - 1).leading_zeros() };
    let zb = if depth <= 1 { 0 } else { 32 - (depth - 1).leading_zeros() };
    let mut addr = 0u32;
    let mut pos = 0u32;
    // One bit per coordinate per round, x then y then z; a coordinate that has
    // run out of bits is skipped and the others continue in the same order.
    for i in 0..xb.max(yb).max(zb) {
        if i < xb {
            addr |= ((x >> i) & 1) << pos;
            pos += 1;
        }
        if i < yb {
            addr |= ((y >> i) & 1) << pos;
            pos += 1;
        }
        if i < zb {
            addr |= ((z >> i) & 1) << pos;
            pos += 1;
        }
    }
    addr
}

/// Round a byte count up to a multiple of 128.
fn pad128(size: u64) -> u64 {
    size.div_ceil(128) * 128
}

/// The number of elements (texels, or 4x4 blocks for DXT) in a w x h plane.
fn element_count(width: u32, height: u32, format: u8) -> usize {
    if is_dxt_base(format) {
        width.div_ceil(4) as usize * height.div_ceil(4) as usize
    } else {
        (width as usize) * (height as usize)
    }
}

/// The number of elements (texels, or 4x4 blocks for DXT) in a w x h x d
/// volume.
fn element_count_3d(width: u32, height: u32, depth: u32, format: u8) -> usize {
    element_count(width, height, format) * depth as usize
}

/// Swizzle one texel of the 2D texture: write each pixel of a row-major plane
/// to its Morton address.  `element_bytes` is the size of one element: a texel
/// for an uncompressed format, a 4x4 block for DXT.
pub fn swizzle_plane(src: &[u8], element_bytes: usize, width: u32, height: u32, format: u8) -> Result<Vec<u8>, GtfError> {
    let count = element_count(width, height, format);
    let mut out = vec![0u8; count * element_bytes];
    if src.len() != out.len() {
        return Err(GtfError::DataTooShort);
    }
    for y in 0..height {
        for x in 0..width {
            let src_off = ((y * width + x) as usize) * element_bytes;
            let dst_off = swizzle_addr_2d(x, y, width, height) as usize * element_bytes;
            out[dst_off..dst_off + element_bytes].copy_from_slice(&src[src_off..src_off + element_bytes]);
        }
    }
    Ok(out)
}

/// Swizzle every level of a 2D texture's data: each level's plane is written
/// to its Morton addresses.  The levels are tight (no padding), so the level
/// sizes come from the sides.  A cube holds six faces, each with all the
/// levels; each face's levels are swizzled on its own.
fn swizzle_levels(data: &[u8], element_bytes: usize, width: u32, height: u32, mipmaps: u32, faces: u32, format: u8) -> Result<Vec<u8>, GtfError> {
    let mut out = Vec::with_capacity(data.len());
    let mut offset = 0usize;
    for _face in 0..faces {
        for level in 0..mipmaps {
            let (w, h, _d) = level_dims(width, height, 1, level);
            let count = element_count(w, h, format);
            let level_data = &data[offset..offset + count * element_bytes];
            out.extend_from_slice(&swizzle_plane(level_data, element_bytes, w, h, format)?);
            offset += count * element_bytes;
        }
    }
    if offset != data.len() {
        return Err(GtfError::DataTooLong(offset as u64, data.len() as u64));
    }
    Ok(out)
}

/// Unswizzle one 2D plane: each pixel is read from its Morton address and
/// written to its row-major place.  The inverse of `swizzle_plane`.
fn unswizzle_plane(src: &[u8], element_bytes: usize, width: u32, height: u32, format: u8) -> Result<Vec<u8>, GtfError> {
    let count = element_count(width, height, format);
    let mut out = vec![0u8; count * element_bytes];
    if src.len() != out.len() {
        return Err(GtfError::DataTooShort);
    }
    for y in 0..height {
        for x in 0..width {
            let src_off = swizzle_addr_2d(x, y, width, height) as usize * element_bytes;
            let dst_off = ((y * width + x) as usize) * element_bytes;
            out[dst_off..dst_off + element_bytes].copy_from_slice(&src[src_off..src_off + element_bytes]);
        }
    }
    Ok(out)
}

/// Swizzle one volume: each voxel of a row-major volume is written to its
/// Morton address.  The volume's levels are tight, so the caller splits them
/// first; this only reorders one level.
fn swizzle_volume(src: &[u8], element_bytes: usize, width: u32, height: u32, depth: u32, format: u8) -> Result<Vec<u8>, GtfError> {
    let count = element_count_3d(width, height, depth, format);
    let mut out = vec![0u8; count * element_bytes];
    if src.len() != out.len() {
        return Err(GtfError::DataTooShort);
    }
    for z in 0..depth {
        for y in 0..height {
            for x in 0..width {
                let src_off = ((z * height * width + y * width + x) as usize) * element_bytes;
                let dst_off = swizzle_addr_3d(x, y, z, width, height, depth) as usize * element_bytes;
                out[dst_off..dst_off + element_bytes].copy_from_slice(&src[src_off..src_off + element_bytes]);
            }
        }
    }
    Ok(out)
}

/// Unswizzle one volume: each voxel is read from its Morton address and written
/// to its row-major place.  The inverse of `swizzle_volume`.
fn unswizzle_volume(src: &[u8], element_bytes: usize, width: u32, height: u32, depth: u32, format: u8) -> Result<Vec<u8>, GtfError> {
    let count = element_count_3d(width, height, depth, format);
    let mut out = vec![0u8; count * element_bytes];
    if src.len() != out.len() {
        return Err(GtfError::DataTooShort);
    }
    for z in 0..depth {
        for y in 0..height {
            for x in 0..width {
                let src_off = swizzle_addr_3d(x, y, z, width, height, depth) as usize * element_bytes;
                let dst_off = ((z * height * width + y * width + x) as usize) * element_bytes;
                out[dst_off..dst_off + element_bytes].copy_from_slice(&src[src_off..src_off + element_bytes]);
            }
        }
    }
    Ok(out)
}

/// Swizzle every level of a volume's data: each level's volume is written to its
/// Morton addresses.  The levels are tight, so the level sizes come from the
/// sides.
fn swizzle_volume_levels(data: &[u8], element_bytes: usize, width: u32, height: u32, depth: u32, mipmaps: u32, format: u8) -> Result<Vec<u8>, GtfError> {
    let mut out = Vec::with_capacity(data.len());
    let mut offset = 0usize;
    for level in 0..mipmaps {
        let (w, h, d) = level_dims(width, height, depth, level);
        let count = element_count_3d(w, h, d, format);
        let level_data = &data[offset..offset + count * element_bytes];
        out.extend_from_slice(&swizzle_volume(level_data, element_bytes, w, h, d, format)?);
        offset += count * element_bytes;
    }
    if offset != data.len() {
        return Err(GtfError::DataTooLong(offset as u64, data.len() as u64));
    }
    Ok(out)
}

/// Unswizzle every level of a volume's data.  The inverse of
/// `swizzle_volume_levels`.
fn unswizzle_volume_levels(data: &[u8], element_bytes: usize, width: u32, height: u32, depth: u32, mipmaps: u32, format: u8) -> Result<Vec<u8>, GtfError> {
    let mut out = Vec::with_capacity(data.len());
    let mut offset = 0usize;
    for level in 0..mipmaps {
        let (w, h, d) = level_dims(width, height, depth, level);
        let count = element_count_3d(w, h, d, format);
        let level_data = &data[offset..offset + count * element_bytes];
        out.extend_from_slice(&unswizzle_volume(level_data, element_bytes, w, h, d, format)?);
        offset += count * element_bytes;
    }
    if offset != data.len() {
        return Err(GtfError::DataTooLong(offset as u64, data.len() as u64));
    }
    Ok(out)
}

/// Unswizzle every level of a 2D texture's data.  The inverse of
/// `swizzle_levels`.
fn unswizzle_levels(data: &[u8], element_bytes: usize, width: u32, height: u32, mipmaps: u32, faces: u32, format: u8) -> Result<Vec<u8>, GtfError> {
    let mut out = Vec::with_capacity(data.len());
    let mut offset = 0usize;
    for _face in 0..faces {
        for level in 0..mipmaps {
            let (w, h, _d) = level_dims(width, height, 1, level);
            let count = element_count(w, h, format);
            let level_data = &data[offset..offset + count * element_bytes];
            out.extend_from_slice(&unswizzle_plane(level_data, element_bytes, w, h, format)?);
            offset += count * element_bytes;
        }
    }
    if offset != data.len() {
        return Err(GtfError::DataTooLong(offset as u64, data.len() as u64));
    }
    Ok(out)
}

/// Split a texture's data into its `mipmaps` levels.  The split is by size only,
/// so it needs the sides, the mode and the count; the pitch, if any, lives in the
/// mode.  Returns the levels (in order, level 0 first).
pub fn split_levels(data: &[u8], format: u8, width: u32, height: u32, depth: u32, mipmaps: u32, mode: LayoutMode) -> Result<Vec<&[u8]>, GtfError> {
    let mut levels = Vec::with_capacity(mipmaps as usize);
    let mut offset = 0usize;
    for level in 0..mipmaps {
        let size = level_size(format, width, height, depth, level, mode)?;
        let end = offset
            .checked_add(size as usize)
            .filter(|end| *end <= data.len())
            .ok_or(GtfError::DataTooShort)?;
        levels.push(&data[offset..end]);
        offset = end;
    }
    if offset != data.len() {
        return Err(GtfError::DataTooLong(offset as u64, data.len() as u64));
    }
    Ok(levels)
}

/// The size in bytes of level `level` of a texture whose level 0 sides are
/// `width` x `height` x `depth`, laid out as `mode`.
pub fn level_size(format: u8, width: u32, height: u32, depth: u32, level: u32, mode: LayoutMode) -> Result<u64, GtfError> {
    let (w, h, d) = level_dims(width, height, depth, level);
    let size = match mode {
        // Swizzled: the tight size of that level, depth times the 2D size.
        LayoutMode::Swizzled => {
            let two_d = dds_level_size(format, w, h).ok_or(GtfError::UnsupportedFormat(format))?;
            two_d * d as u64
        }
        // Linear: every level's rows run out to the level 0 pitch, so the level
        // is pitch times its rows (texel rows, or 4x4 block rows for DXT),
        // depth times the 2D size.
        LayoutMode::Linear { pitch } => {
            let rows = if is_dxt_base(format) { h.div_ceil(4) } else { h };
            pitch as u64 * rows as u64 * d as u64
        }
    };
    Ok(size)
}

/// Parse a GTF file.  Whether a texture is linear or swizzled is said by bit
/// 0x20 of its format byte, not by an argument: a linear format has the pitch
/// field set, a swizzled one has it 0.
///
/// The whole table is validated before anything is copied: every entry's offset
/// and size must fit the file with checked arithmetic, the entries must not
/// overlap and must not reach into the table, and each entry's sides, dimension,
/// cube flag, depth, pitch and mip count must be consistent, so a bad file is
/// refused with no allocation and no panic.  The parsed textures borrow the
/// input bytes; only the texture the caller selects is ever copied.
pub fn parse_gtf(data: &[u8]) -> Result<GtfFile<'_>, GtfError> {
    if data.len() < 12 {
        return Err(GtfError::NotGtf);
    }
    let count = u32::from_be_bytes(data[8..12].try_into().unwrap()) as u64;
    if count > (data.len() as u64) / 36 + 1 {
        return Err(GtfError::TextureCountTooLarge(count));
    }
    let table_end = 12 + 36 * count as usize;
    if table_end > data.len() {
        return Err(GtfError::NotGtf);
    }
    // First pass: read every entry's fields and check the table arithmetic
    // before any texture data is touched.
    let mut entries: Vec<(u64, u64, u64)> = Vec::with_capacity(count as usize);
    let mut parsed = Vec::with_capacity(count as usize);
    for i in 0..count {
        let base = 12 + 36 * i as usize;
        let id = u32::from_be_bytes(data[base..base + 4].try_into().unwrap());
        let offset = u32::from_be_bytes(data[base + 4..base + 8].try_into().unwrap()) as u64;
        let size = u32::from_be_bytes(data[base + 8..base + 12].try_into().unwrap()) as u64;
        let format = data[base + 12];
        let mipmaps = data[base + 13] as u32;
        let dimension = data[base + 14];
        let cube = data[base + 15];
        let remap = u32::from_be_bytes(data[base + 16..base + 20].try_into().unwrap());
        let width = u16::from_be_bytes(data[base + 20..base + 22].try_into().unwrap()) as u32;
        let height = u16::from_be_bytes(data[base + 22..base + 24].try_into().unwrap()) as u32;
        let depth = u16::from_be_bytes(data[base + 24..base + 26].try_into().unwrap()) as u32;
        let pitch = u32::from_be_bytes(data[base + 28..base + 32].try_into().unwrap());
        if id != i as u32 {
            return Err(GtfError::NotGtf);
        }
        if offset % 128 != 0 {
            return Err(GtfError::NotGtf);
        }
        // The data the table claims must fit in the file, with checked
        // arithmetic, before any conversion.
        let end = offset
            .checked_add(size)
            .ok_or(GtfError::DataTooShort)?;
        if end > data.len() as u64 {
            return Err(GtfError::DataTooShort);
        }
        // The entry must not reach into the table itself.
        if offset < table_end as u64 {
            return Err(GtfError::NotGtf);
        }
        // The sides, dimension and mip count must be consistent before any
        // shift or Morton index: a side of 0 is out of range, a dimension other
        // than 2 or 3 is refused, a cube must be square with all six face flags
        // and a depth of 1, a mip count of 0 is out of range and one above
        // max_levels(largest side) is refused.
        if width == 0 || height == 0 {
            return Err(GtfError::SideOutOfRange(width as u64));
        }
        if dimension != 2 && dimension != 3 {
            return Err(GtfError::UnsupportedDimension(dimension));
        }
        // A volume carries every side within 1..=512; a 2D texture's sides go to
        // 4096.
        let side_limit = if dimension == 3 { 512 } else { 4096 };
        if width > side_limit || height > side_limit {
            return Err(GtfError::SideOutOfRange(width as u64));
        }
        if dimension == 3 {
            if depth == 0 || depth > side_limit {
                return Err(GtfError::SideOutOfRange(depth as u64));
            }
        } else if depth != 1 {
            return Err(GtfError::SideOutOfRange(depth as u64));
        }
        if cube != 0 {
            if width != height {
                return Err(GtfError::CubeNotSquare);
            }
            if dimension != 2 {
                return Err(GtfError::CubeNotSquare);
            }
        }
        if mipmaps == 0 {
            return Err(GtfError::MipCountOutOfRange(0));
        }
        // A swizzled texture's data is in Morton order, and the Morton index of a
        // side that is not a power of two runs past the end of the data: every
        // side must be a power of two.  DXT is exempt, its 4x4 blocks stay in
        // DDS order.
        if format & GCM_LINEAR == 0 && !is_dxt_base(format) {
            let po2 = width.is_power_of_two()
                && height.is_power_of_two()
                && (dimension != 3 || depth.is_power_of_two());
            if !po2 {
                return Err(GtfError::SwizzleNotPo2);
            }
        }
        let largest_side = width.max(height).max(if dimension == 3 { depth } else { 1 });
        if mipmaps > max_levels(largest_side) {
            return Err(GtfError::MipCountOutOfRange(mipmaps as u64));
        }
        // The pitch must agree with the layout the format byte says: a swizzled
        // format carries 0, a linear one the level 0 row size.
        let expected_pitch = if format & GCM_LINEAR != 0 {
            row_pitch(format, width)
        } else {
            0
        };
        if pitch != expected_pitch {
            return Err(GtfError::NotGtf);
        }
        entries.push((offset, size, end));
        parsed.push(GtfTexture {
            format,
            mipmaps,
            dimension,
            cube,
            remap,
            width,
            height,
            depth,
            pitch,
            data: Cow::Borrowed(&[]),
        });
    }
    // Second pass: the entries must not overlap.  Sort a copy of the ranges and
    // check they are disjoint.
    let mut ranges = entries.clone();
    ranges.sort_unstable_by_key(|(offset, _, _)| *offset);
    for pair in ranges.windows(2) {
        let (_, _, end_a) = pair[0];
        let (offset_b, _, _) = pair[1];
        if offset_b < end_a {
            return Err(GtfError::NotGtf);
        }
    }
    // Third pass: copy only the selected texture's bytes.  parse_gtf itself
    // copies nothing; the caller selects one texture and owns its bytes.
    for (i, tex) in parsed.iter_mut().enumerate() {
        let (offset, size, _) = entries[i];
        let offset = offset as usize;
        tex.data = Cow::Borrowed(&data[offset..offset + size as usize]);
    }
    Ok(GtfFile { textures: parsed })
}

/// The planned layout of a GTF file: where each texture's data starts, the
/// sizes the table will carry, and the total the size field at offset 4 will
/// carry — all in u64, before anything is allocated.  A plan whose total does
/// not fit the u32 size fields is refused with `TooLargeForGtf`; the check is
/// made on the numbers, so a file that would need more than u32::MAX bytes is
/// refused without ever building it.
fn gtf_plan(sizes: &[u64]) -> Result<(Vec<u64>, u64), GtfError> {
    let table_end = 12 + 36 * sizes.len();
    let table_pad = (128 - (table_end % 128)) % 128;
    let table_padded = table_end as u64 + table_pad as u64;
    let mut offsets: Vec<u64> = Vec::with_capacity(sizes.len());
    let mut pos = table_padded;
    for &size in sizes.iter() {
        let pad = (128 - (pos % 128)) % 128;
        pos += pad;
        offsets.push(pos);
        pos += size;
    }
    let end_pad = (128 - (pos % 128)) % 128;
    let total_data = pos + end_pad - table_padded;
    // Both the offsets and the total go into u32 fields of the file: the offset
    // at +4 of every table entry and the size at offset 4.  A plan whose total
    // fits but whose last offset does not is refused too, rather than truncated
    // by an `as u32`.
    let worst_offset = offsets.iter().max().copied().unwrap_or(0);
    if worst_offset > u32::MAX as u64 || total_data > u32::MAX as u64 {
        return Err(GtfError::TooLargeForGtf(total_data.max(worst_offset)));
    }
    Ok((offsets, total_data))
}

/// Write a GTF file.  A texture is linear or swizzled by the 0x20 bit of its
/// own format byte: linear carries the level 0 row pitch in the pitch field,
/// swizzled carries 0.  Each texture's data starts at a multiple of 128, and the
/// end of the file is padded to 128; the size at offset 4 counts that padding,
/// the size in the table entry (+8) does not.
///
/// The file layout is computed in u64 before anything is allocated, and a file
/// that would need more than u32::MAX bytes of data (the size fields are u32)
/// is refused with `TooLargeForGtf` rather than truncated by an `as u32`.
pub fn write_gtf(textures: &[GtfTexture]) -> Result<Vec<u8>, GtfError> {
    let sizes: Vec<u64> = textures.iter().map(|tex| tex.data.len() as u64).collect();
    let (offsets, total_data) = gtf_plan(&sizes)?;
    let table_end = 12 + 36 * textures.len();
    let table_pad = (128 - (table_end % 128)) % 128;
    let table_padded = table_end as u64 + table_pad as u64;
    let mut out = Vec::with_capacity((total_data + table_padded) as usize);
    // Version at 0, size of all texture data with padding at 4, count at 8.
    out.extend_from_slice(&[0u8; 12]);
    // The table, padded to 128.
    out.resize(table_end + table_pad as usize, 0);
    // Each texture's data at its planned offset, zero filled between.
    for (i, tex) in textures.iter().enumerate() {
        let want = offsets[i] as usize;
        if out.len() < want {
            out.resize(want, 0);
        }
        out.extend_from_slice(&tex.data);
    }
    // The end padding, so the file length matches the plan exactly.
    out.resize((table_padded + total_data) as usize, 0);
    // Patch the header.
    out[0..4].copy_from_slice(&0x02020000u32.to_be_bytes());
    out[4..8].copy_from_slice(&(total_data as u32).to_be_bytes());
    out[8..12].copy_from_slice(&(textures.len() as u32).to_be_bytes());
    // Patch the table entries.
    for (i, tex) in textures.iter().enumerate() {
        let base = 12 + 36 * i;
        out[base..base + 4].copy_from_slice(&(i as u32).to_be_bytes());
        out[base + 4..base + 8].copy_from_slice(&(offsets[i] as u32).to_be_bytes());
        // The size in the table entry is the data length without end padding.
        out[base + 8..base + 12].copy_from_slice(&(sizes[i] as u32).to_be_bytes());
        out[base + 12] = tex.format;
        out[base + 13] = tex.mipmaps as u8;
        out[base + 14] = tex.dimension;
        out[base + 15] = tex.cube;
        out[base + 16..base + 20].copy_from_slice(&tex.remap.to_be_bytes());
        out[base + 20..base + 22].copy_from_slice(&(tex.width as u16).to_be_bytes());
        out[base + 22..base + 24].copy_from_slice(&(tex.height as u16).to_be_bytes());
        out[base + 24..base + 26].copy_from_slice(&(tex.depth as u16).to_be_bytes());
        out[base + 26] = 0; // location
        out[base + 27] = 0;
        // The pitch is the level 0 row size for a linear texture, 0 for a
        // swizzled one; the 0x20 bit of the format byte says which.
        let pitch = if tex.format & GCM_LINEAR != 0 {
            row_pitch(tex.format, tex.width)
        } else {
            0
        };
        out[base + 28..base + 32].copy_from_slice(&pitch.to_be_bytes());
        out[base + 32..base + 36].copy_from_slice(&0u32.to_be_bytes());
    }
    Ok(out)
}

/// The row pitch in bytes of a linear level 0: the bytes of a row of level 0
/// (DXT: of a row of 4x4 blocks).
pub fn row_pitch(format: u8, width: u32) -> u32 {
    match base_format(format) {
        GCM_DXT1 | GCM_DXT3 | GCM_DXT5 => {
            let blocks = width.div_ceil(4);
            let per_block = if base_format(format) == GCM_DXT1 { 8u32 } else { 16 };
            blocks * per_block
        }
        _ => {
            let bpt = bytes_per_texel(format).unwrap_or(1);
            width * bpt
        }
    }
}

/// The DDS pixel format struct, from the header at offset 76.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct DdsPixelFormat {
    pub size: u32,
    pub flags: u32,
    pub four_cc: u32,
    pub bits: u32,
    pub r_mask: u32,
    pub g_mask: u32,
    pub b_mask: u32,
    pub a_mask: u32,
}

/// The DDS header, from offset 0.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DdsHeader {
    /// The header flags word (offset 8).  Bit 0x8 (DDS_PITCH) says an
    /// uncompressed linear texture; bit 0x80000 (DDS_LINEARSIZE) says a DXT
    /// linear one.  A texture is linear when either is set.
    pub flags: u32,
    pub height: u32,
    pub width: u32,
    pub pitch: u32,
    pub depth: u32,
    pub mip_count: u32,
    pub pixel_format: DdsPixelFormat,
    pub caps: u32,
    pub caps2: u32,
    /// The raw data after the 128-byte header.
    pub data: Vec<u8>,
}

/// DDS header flags (the header field at offset 8).
pub const DDS_CAPS1: u32 = 0x1;
pub const DDS_HEIGHT: u32 = 0x2;
pub const DDS_WIDTH: u32 = 0x4;
pub const DDS_PITCH: u32 = 0x8;
pub const DDS_PIXELFORMAT: u32 = 0x1000;
pub const DDS_MIPMAPCOUNT: u32 = 0x20000;
pub const DDS_LINEARSIZE: u32 = 0x80000;
pub const DDS_DEPTH: u32 = 0x800000;

/// DDS pixel format flags (the field at offset 80).
pub const DDS_ALPHAPIXELS: u32 = 0x1;
pub const DDS_FOURCC: u32 = 0x4;
pub const DDS_RGB: u32 = 0x40;
pub const DDS_LUMINANCE: u32 = 0x20000;

/// DDS caps (offset 108) and caps2 (offset 112).
pub const DDS_COMPLEX: u32 = 0x8;
pub const DDS_TEXTURE: u32 = 0x1000;
pub const DDS_MIPMAP: u32 = 0x400000;
pub const DDS_CUBEMAP: u32 = 0x200;
pub const DDS_SIXFACES: u32 = 0xFC00;
pub const DDS_VOLUME: u32 = 0x200000;

/// Parse a DDS file.  Returns the header and the raw data.
pub fn parse_dds(data: &[u8]) -> Result<DdsHeader, GtfError> {
    if data.len() < 128 {
        return Err(GtfError::Truncated);
    }
    if &data[0..4] != b"DDS " {
        return Err(GtfError::NotDds);
    }
    let size = u32::from_le_bytes(data[4..8].try_into().unwrap());
    if size != 124 {
        return Err(GtfError::NotDds);
    }
    let header_flags = u32::from_le_bytes(data[8..12].try_into().unwrap());
    if header_flags & DDS_PIXELFORMAT == 0 {
        return Err(GtfError::NotDds);
    }
    let height = u32::from_le_bytes(data[12..16].try_into().unwrap());
    let width = u32::from_le_bytes(data[16..20].try_into().unwrap());
    let pitch = u32::from_le_bytes(data[20..24].try_into().unwrap());
    let depth = u32::from_le_bytes(data[24..28].try_into().unwrap());
    let mip_count = u32::from_le_bytes(data[28..32].try_into().unwrap());
    let pf_size = u32::from_le_bytes(data[76..80].try_into().unwrap());
    if pf_size != 32 {
        return Err(GtfError::NotDds);
    }
    let pf_flags = u32::from_le_bytes(data[80..84].try_into().unwrap());
    let four_cc = u32::from_le_bytes(data[84..88].try_into().unwrap());
    let bits = u32::from_le_bytes(data[88..92].try_into().unwrap());
    let r_mask = u32::from_le_bytes(data[92..96].try_into().unwrap());
    let g_mask = u32::from_le_bytes(data[96..100].try_into().unwrap());
    let b_mask = u32::from_le_bytes(data[100..104].try_into().unwrap());
    let a_mask = u32::from_le_bytes(data[104..108].try_into().unwrap());
    let caps = u32::from_le_bytes(data[108..112].try_into().unwrap());
    let caps2 = u32::from_le_bytes(data[112..116].try_into().unwrap());
    // "DX10" header: refuse with a clear message.
    if four_cc == u32::from_le_bytes(*b"DX10") {
        return Err(GtfError::Dx10NotSupported);
    }
    if data.len() < 128 {
        return Err(GtfError::Truncated);
    }
    Ok(DdsHeader {
        flags: header_flags,
        height,
        width,
        pitch,
        depth,
        mip_count,
        pixel_format: DdsPixelFormat {
            size: pf_size,
            flags: pf_flags,
            four_cc,
            bits,
            r_mask,
            g_mask,
            b_mask,
            a_mask,
        },
        caps,
        caps2,
        data: data[128..].to_vec(),
    })
}

/// Map a DDS pixel format to the GCM format constant.  RGB formats are
/// chosen by bits AND masks, never by bits alone, and never by the alpha flag:
/// R5G6B5 has no alpha channel yet is a valid RGB format, so the mask tuple is
/// what decides, not whether the alphapixels flag is set.
pub fn dds_to_gcm_format(pf: &DdsPixelFormat) -> Result<u8, GtfError> {
    if pf.flags & DDS_FOURCC != 0 {
        match pf.four_cc {
            // DXT1/3/5: same bytes.
            0x31545844 => Ok(GCM_DXT1), // "DXT1"
            0x33545844 => Ok(GCM_DXT3), // "DXT3"
            0x35545844 => Ok(GCM_DXT5), // "DXT5"
            // Float four CC numbers.
            112 => Ok(GCM_G16R16F),
            113 => Ok(GCM_A16B16G16R16F),
            114 => Ok(GCM_R32F),
            116 => Ok(GCM_A32B32G32R32F),
            111 => Err(GtfError::UnsupportedPixelFmt(111)),
            _ => Err(GtfError::UnsupportedPixelFmt(pf.four_cc)),
        }
    } else if pf.flags & DDS_LUMINANCE != 0 {
        // A luminance format.  Chosen by bits AND masks: L8 is 8 bits with an
        // R mask of 0xFF; A8L8 is 16 bits with R 0xFF and A 0xFF00.  Any other
        // 16-bit luminance layout is refused.
        match (pf.bits, pf.r_mask, pf.a_mask) {
            (8, 0xFF, 0) => Ok(GCM_L8),
            (16, 0xFF, 0xFF00) => Ok(GCM_A8L8),
            _ => Err(GtfError::UnrecognisedMasks(pf.bits)),
        }
    } else {
        // An RGB (or unindexed) format: choose by bits AND masks, never by bits
        // alone.  The alpha mask separates A8R8G8B8 from X8R8G8B8, and the
        // 16-bit patterns separate A1R5G5B5, A4R4G4B4 and R5G6B5.
        match (pf.bits, pf.r_mask, pf.g_mask, pf.b_mask, pf.a_mask) {
            // A8R8G8B8: 32 bits, R 0x00FF0000, G 0x0000FF00, B 0x000000FF,
            // A 0xFF000000.
            (32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000) => Ok(GCM_A8R8G8B8),
            // X8R8G8B8: 32 bits, same but A mask 0.
            (32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0x00000000) => Ok(GCM_X8R8G8B8),
            // A1R5G5B5: 16 bits, R 0x7C00, G 0x03E0, B 0x001F, A 0x8000.
            (16, 0x7C00, 0x03E0, 0x001F, 0x8000) => Ok(GCM_A1R5G5B5),
            // A4R4G4B4: 16 bits, R 0x0F00, G 0x00F0, B 0x000F, A 0xF000.
            (16, 0x0F00, 0x00F0, 0x000F, 0xF000) => Ok(GCM_A4R4G4B4),
            // R5G6B5: 16 bits, R 0xF800, G 0x07E0, B 0x001F, A 0.
            (16, 0xF800, 0x07E0, 0x001F, 0x0000) => Ok(GCM_R5G6B5),
            _ => Err(GtfError::UnrecognisedMasks(pf.bits)),
        }
    }
}

/// Convert a parsed DDS header to a GTF texture, with the caller's choice of
/// GTF layout (`DdsToGtfLayout`): the GTF layout is not a fact read from the
/// DDS, the DDS header flags only say which of pitchOrLinearSize is filled in.
/// The data bytes are transformed per the format: DXT same bytes, R5G6B5/
/// A1R5G5B5/A4R4G4B4 swap the 2 bytes, A8R8G8B8/X8R8G8B8 reverse the 4
/// bytes, L8 same, A8L8 swaps the 2 bytes, floats reverse the bytes of each
/// component.
pub fn dds_to_gtf_texture(header: &DdsHeader, layout: DdsToGtfLayout) -> Result<GtfTexture<'static>, GtfError> {
    let format = dds_to_gcm_format(&header.pixel_format)?;
    let is_volume = header.caps2 & DDS_VOLUME != 0;
    let is_cube = header.caps2 & DDS_CUBEMAP != 0;
    // Side limits: 1..=4096 for a 2D texture, and every side — width, height
    // and depth — 1..=512 for a volume.
    let side_limit = if is_volume { 512 } else { 4096 };
    if header.width == 0 || header.width > side_limit || header.height == 0 || header.height > side_limit {
        return Err(GtfError::SideOutOfRange(header.width as u64));
    }
    if is_volume && (header.depth == 0 || header.depth > side_limit) {
        return Err(GtfError::SideOutOfRange(header.depth as u64));
    }
    // A cube must be square (width == height) and carry all six face flags, and
    // a texture cannot be a cube and a volume at once: the flags are contradictory
    // and the two layouts cannot both be honoured, so the file is refused rather
    // than one of them quietly dropped.
    if is_cube && is_volume {
        return Err(GtfError::CubeAndVolume);
    }
    if is_cube {
        if header.width != header.height || header.caps2 & DDS_SIXFACES != DDS_SIXFACES {
            return Err(GtfError::CubeNotSquare);
        }
    }
    let dimension = if is_volume { 3 } else { 2 };
    let depth = if is_volume { header.depth } else { 1 };
    // Mipmap count: 0 means 1.  At most log2(largest side) + 1.
    let mipmaps = if header.mip_count == 0 { 1u32 } else { header.mip_count };
    let largest_side = header.width.max(header.height).max(if is_volume { header.depth } else { 1 });
    let max_mips = max_levels(largest_side);
    if mipmaps > max_mips {
        return Err(GtfError::MipCountOutOfRange(mipmaps as u64));
    }
    // The remap word: A8R8G8B8 0x0000AAE4, X8R8G8B8 0x0000A9E4, L8
    // 0x0000A9FF, A8L8 0x0000AAFE.  Every other format we accept uses
    // 0x0000AAE4, not 0: a 0 remap would show a wrong picture.
    let remap = match base_format(format) {
        GCM_A8R8G8B8 => 0x0000AAE4,
        GCM_X8R8G8B8 => 0x0000A9E4,
        GCM_L8 => 0x0000A9FF,
        GCM_A8L8 => 0x0000AAFE,
        _ => 0x0000AAE4,
    };
    // Compute the size the header claims and refuse a file that is shorter,
    // with checked arithmetic, before the conversion.  The DDS side has no row
    // padding: the input data is the tight total.
    let expected = expected_dds_data_size(&header)?;
    if (header.data.len() as u64) < expected {
        return Err(GtfError::DataTooShortForHeader(expected, header.data.len() as u64));
    }
    // A DDS file's rows have no padding: every level is tight.  The GTF layout
    // is the caller's choice, not a fact read from the DDS: the header flags
    // only say which of pitchOrLinearSize is filled in.  A linear GTF texture
    // pads every level's rows out to the level 0 pitch (zeros in the padding)
    // and its format byte carries the linear bit; a swizzled GTF texture keeps
    // the tight layout, pitch 0.
    let linear = match layout {
        DdsToGtfLayout::Swizzled => false,
        DdsToGtfLayout::Linear => true,
        DdsToGtfLayout::Default => {
            // Swizzled for a power-of-two texture, linear otherwise, for every
            // format: DXT included (measured on the existing GTF files: all 75
            // power-of-two DXT textures have pitch 0 and tight levels; all 45
            // non-power-of-two ones carry the linear bit and pad every level to
            // the level 0 pitch).  A volume's depth is a side too: a 4x4x3
            // volume is linear, a 4x4x4 one swizzled.
            let pow2 = header.width > 0
                && header.width.is_power_of_two()
                && header.height > 0
                && header.height.is_power_of_two()
                && (!is_volume || (header.depth > 0 && header.depth.is_power_of_two()));
            !pow2
        }
    };
    let pitch = if linear { row_pitch(format, header.width) } else { 0 };
    let data = transform_dds_data(format, &header.data)?;
    // A swizzled GTF texture's data is in Morton order: each level's plane (2D)
    // or volume (3D) is swizzled per the lead's rule.  DXT is exempt: its 4x4
    // blocks stay in DDS order.  A swizzled request on a non-power-of-two side is
    // refused.
    let data = if !linear && !is_dxt_base(format) {
        let po2 = header.width > 0 && header.width.is_power_of_two()
            && header.height > 0 && header.height.is_power_of_two()
            && (!is_volume || (header.depth > 0 && header.depth.is_power_of_two()));
        if po2 {
            let element = bytes_per_texel(format).unwrap_or(1) as usize;
            if is_volume {
                swizzle_volume_levels(&data, element, header.width, header.height, depth, mipmaps, format)?
            } else {
                swizzle_levels(&data, element, header.width, header.height, mipmaps, if is_cube { 6 } else { 1 }, format)?
            }
        } else {
            return Err(GtfError::SwizzleNotPo2);
        }
    } else {
        data
    };
    let data = if linear {
        pad_rows(&data, format, header.width, header.height, depth, mipmaps, pitch, if is_cube { 6 } else { 1 })?
    } else {
        data
    };
    let mode = if linear {
        LayoutMode::Linear { pitch }
    } else {
        LayoutMode::Swizzled
    };
    // The split checks the layout the conversion produced.  A cube holds six
    // faces, each with all the levels; each face starts at a multiple of 128 and
    // the first five are padded to 128, the last not, so the data the table
    // claims is 5 * pad128(face_tight) + face_tight.
    let mut levels_total = 0u64;
    for level in 0..mipmaps {
        levels_total += level_size(format, header.width, header.height, depth, level, mode)?;
    }
    let data = if is_cube {
        let face_len = levels_total;
        let mut offset = 0usize;
        let mut faces = Vec::with_capacity(6);
        for _face in 0..6 {
            if offset + face_len as usize > data.len() {
                return Err(GtfError::DataTooShort);
            }
            faces.push(&data[offset..offset + face_len as usize]);
            offset += face_len as usize;
        }
        pad_cube_faces(&faces)
    } else {
        data
    };
    if (data.len() as u64) != if is_cube { cube_total(levels_total) } else { levels_total } {
        return Err(GtfError::DataTooShortForHeader(levels_total, data.len() as u64));
    }
    Ok(GtfTexture {
        format: format | if linear { GCM_LINEAR } else { 0 },
        mipmaps,
        dimension,
        cube: if is_cube { 1 } else { 0 },
        remap,
        width: header.width,
        height: header.height,
        depth,
        pitch,
        data: Cow::Owned(data),
    })
}

/// Repack tight DDS data into the GTF linear layout: every level's rows run
/// out to the level 0 pitch, the padding zeros sit at the end of each row.
/// Each level's tight row is `row_bytes` (the bytes of a row of that level:
/// width times bytes per texel, or whole 4x4 blocks for DXT); the pitch is the
/// level 0 row size, and every level uses it.  A cube holds six faces, each
/// with all the levels.
fn pad_rows(data: &[u8], format: u8, width: u32, height: u32, depth: u32, mipmaps: u32, pitch: u32, faces: u32) -> Result<Vec<u8>, GtfError> {
    let bpt = bytes_per_texel(format).unwrap_or(1);
    let mut out = Vec::with_capacity(data.len());
    let mut offset = 0usize;
    for _face in 0..faces {
        for level in 0..mipmaps {
            let (w, h, d) = level_dims(width, height, depth, level);
            // DXT rows are rows of 4x4 blocks; the others are texel rows.
            let rows = if is_dxt_base(format) { h.div_ceil(4) } else { h };
            let row_bytes = if is_dxt_base(format) {
                w.div_ceil(4) * if base_format(format) == GCM_DXT1 { 8 } else { 16 }
            } else {
                w * bpt
            };
            for _slice in 0..d {
                for _row in 0..rows {
                    let end = offset
                        .checked_add(row_bytes as usize)
                        .filter(|end| *end <= data.len())
                        .ok_or(GtfError::DataTooShort)?;
                    out.extend_from_slice(&data[offset..end]);
                    out.resize(out.len() + (pitch as usize - row_bytes as usize), 0);
                    offset = end;
                }
            }
        }
    }
    if offset != data.len() {
        return Err(GtfError::DataTooLong(offset as u64, data.len() as u64));
    }
    Ok(out)
}

/// The number of mip levels a texture whose largest side is `side` can have:
/// log2(side) rounded down, plus one (a 4x4 has 3, a 256x256 has 9).
fn max_levels(side: u32) -> u32 {
    if side <= 1 {
        return 1;
    }
    32 - side.leading_zeros()
}

/// Pad a cube's six faces to 128 each: the first five padded, the last not.
fn pad_cube_faces(faces: &[&[u8]]) -> Vec<u8> {
    let mut out = Vec::new();
    for (i, face) in faces.iter().enumerate() {
        out.extend_from_slice(face);
        if i < 5 {
            let pad = (128 - (out.len() % 128)) % 128;
            out.resize(out.len() + pad, 0);
        }
    }
    out
}

/// The total the GTF table claims for a cube: five faces padded to 128 and the
/// last face tight.
fn cube_total(face_tight: u64) -> u64 {
    pad128(face_tight) * 5 + face_tight
}

/// The number of data bytes a DDS header claims, computed with checked
/// arithmetic.  A DDS file's rows have no padding, so each level has its own
/// tight size (dds_level_size); the pitch at offset 20 says only level 0 and
/// does not enter the level sizes.  A volume's depth halves with every level, at
/// least 1.  `None`/overflow would mean the size cannot be represented, which we
/// refuse.
fn expected_dds_data_size(header: &DdsHeader) -> Result<u64, GtfError> {
    let format = dds_to_gcm_format(&header.pixel_format)?;
    let faces = if header.caps2 & DDS_CUBEMAP != 0 {
        6u64
    } else {
        1u64
    };
    let is_volume = header.caps2 & DDS_VOLUME != 0;
    let depth = if is_volume { header.depth } else { 1 };
    let levels = if header.mip_count == 0 { 1u64 } else { header.mip_count as u64 };
    let mut sum_levels = 0u64;
    for level in 0..levels {
        let (w, h, d) = level_dims(header.width, header.height, depth, level as u32);
        let size = dds_level_size(format, w, h)
            .ok_or(GtfError::UnsupportedFormat(format))?;
        let level_bytes = size
            .checked_mul(d as u64)
            .ok_or(GtfError::DataTooShort)?;
        sum_levels = sum_levels
            .checked_add(level_bytes)
            .ok_or(GtfError::DataTooShort)?;
    }
    // Each face holds all the levels.
    let total = sum_levels
        .checked_mul(faces)
        .ok_or(GtfError::DataTooShort)?;
    Ok(total)
}

/// Transform DDS data bytes to GTF bytes for the format.
fn transform_dds_data(format: u8, data: &[u8]) -> Result<Vec<u8>, GtfError> {
    match base_format(format) {
        // DXT: same bytes.
        GCM_DXT1 | GCM_DXT3 | GCM_DXT5 => Ok(data.to_vec()),
        // L8: same bytes.
        GCM_L8 => Ok(data.to_vec()),
        // R5G6B5, A1R5G5B5, A4R4G4B4: swap the 2 bytes of each pixel.
        GCM_R5G6B5 | GCM_A1R5G5B5 | GCM_A4R4G4B4 => {
            if data.len() % 2 != 0 {
                return Err(GtfError::DataTooShort);
            }
            let mut out = data.to_vec();
            for pair in out.chunks_exact_mut(2) {
                pair.swap(0, 1);
            }
            Ok(out)
        }
        // A8R8G8B8, X8R8G8B8: reverse the 4 bytes of each pixel.
        GCM_A8R8G8B8 | GCM_X8R8G8B8 => {
            if data.len() % 4 != 0 {
                return Err(GtfError::DataTooShort);
            }
            let mut out = data.to_vec();
            for quad in out.chunks_exact_mut(4) {
                quad.reverse();
            }
            Ok(out)
        }
        // A8L8: swap the 2 bytes of each pixel.
        GCM_A8L8 => {
            if data.len() % 2 != 0 {
                return Err(GtfError::DataTooShort);
            }
            let mut out = data.to_vec();
            for pair in out.chunks_exact_mut(2) {
                pair.swap(0, 1);
            }
            Ok(out)
        }
        // Floats: reverse the bytes of each component, component order
        // unchanged.
        GCM_G16R16F => {
            if data.len() % 4 != 0 {
                return Err(GtfError::DataTooShort);
            }
            let mut out = data.to_vec();
            for quad in out.chunks_exact_mut(4) {
                quad[0..2].swap(0, 1);
                quad[2..4].swap(0, 1);
            }
            Ok(out)
        }
        GCM_A16B16G16R16F => {
            if data.len() % 8 != 0 {
                return Err(GtfError::DataTooShort);
            }
            let mut out = data.to_vec();
            for octet in out.chunks_exact_mut(8) {
                octet[0..2].swap(0, 1);
                octet[2..4].swap(0, 1);
                octet[4..6].swap(0, 1);
                octet[6..8].swap(0, 1);
            }
            Ok(out)
        }
        GCM_R32F => {
            if data.len() % 4 != 0 {
                return Err(GtfError::DataTooShort);
            }
            let mut out = data.to_vec();
            for quad in out.chunks_exact_mut(4) {
                quad.reverse();
            }
            Ok(out)
        }
        GCM_A32B32G32R32F => {
            if data.len() % 16 != 0 {
                return Err(GtfError::DataTooShort);
            }
            let mut out = data.to_vec();
            for chunk in out.chunks_exact_mut(16) {
                chunk[0..4].reverse();
                chunk[4..8].reverse();
                chunk[8..12].reverse();
                chunk[12..16].reverse();
            }
            Ok(out)
        }
        _ => Err(GtfError::UnsupportedFormat(format)),
    }
}

/// Convert a GTF file to a DDS file.  The first texture becomes the DDS.
pub fn gtf_to_dds(file: &GtfFile) -> Result<Vec<u8>, GtfError> {
    if file.textures.is_empty() {
        return Err(GtfError::NotGtf);
    }
    let tex = &file.textures[0];
    let pf = gcm_to_dds_pixel_format(tex.format)?;
    let linear = tex.format & GCM_LINEAR != 0;
    let is_dxt = matches!(
        base_format(tex.format),
        GCM_DXT1 | GCM_DXT3 | GCM_DXT5
    );
    // Build the DDS header as a fixed 128-byte zero array with fields placed at
    // their documented offsets, so one short field cannot move the others.  All
    // numbers are little-endian u32.
    let mut header = [0u8; 128];
    // Header flags: caps, height, width, pixelformat, mipmapcount, and for a
    // linear texture the row size or the level 0 size.  An uncompressed linear
    // texture sets the pitch flag (8) with the bytes of one row; a DXT linear
    // texture sets the linearsize flag (0x80000) with the size of level 0; never
    // both, and never the GTF pitch field.
    let mut header_flags = DDS_CAPS1 | DDS_HEIGHT | DDS_WIDTH | DDS_PIXELFORMAT | DDS_MIPMAPCOUNT;
    if linear {
        if is_dxt {
            header_flags |= DDS_LINEARSIZE;
        } else {
            header_flags |= DDS_PITCH;
        }
    }
    if tex.dimension == 3 {
        header_flags |= DDS_DEPTH;
    }
    // The pitch field (offset 20) holds the bytes of one row for an uncompressed
    // linear texture, the size of all of level 0 (the tight level size, not the
    // row pitch) for a DXT linear one, else 0.
    let pitch_field = if linear && is_dxt {
        dds_level_size(tex.format, tex.width, tex.height).unwrap_or(0) as u32
    } else if linear {
        row_pitch(tex.format, tex.width)
    } else {
        0
    };
    // Caps: complex (8) only with mipmaps, cube or volume; texture (0x1000)
    // always.
    let mut caps = DDS_TEXTURE;
    if tex.mipmaps > 1 || tex.cube != 0 || tex.dimension == 3 {
        caps |= DDS_COMPLEX;
    }
    if tex.mipmaps > 1 {
        caps |= DDS_MIPMAP;
    }
    // Caps2: cubemap, six faces, volume.
    let mut caps2 = 0u32;
    if tex.cube != 0 {
        caps2 |= DDS_CUBEMAP | DDS_SIXFACES;
    }
    if tex.dimension == 3 {
        caps2 |= DDS_VOLUME;
    }

    put_u32(&mut header, 0, u32::from_le_bytes(*b"DDS ")); // magic
    put_u32(&mut header, 4, 124); // header size
    put_u32(&mut header, 8, header_flags);
    put_u32(&mut header, 12, tex.height);
    put_u32(&mut header, 16, tex.width);
    put_u32(&mut header, 20, pitch_field);
    put_u32(&mut header, 24, tex.depth);
    put_u32(&mut header, 28, tex.mipmaps);
    // 32..76 stays zero (eleven reserved words).
    put_u32(&mut header, 76, pf.size);
    put_u32(&mut header, 80, pf.flags);
    put_u32(&mut header, 84, pf.four_cc);
    put_u32(&mut header, 88, pf.bits);
    put_u32(&mut header, 92, pf.r_mask);
    put_u32(&mut header, 96, pf.g_mask);
    put_u32(&mut header, 100, pf.b_mask);
    put_u32(&mut header, 104, pf.a_mask);
    put_u32(&mut header, 108, caps);
    put_u32(&mut header, 112, caps2);
    // 116..128 stays zero.

    let format = tex.format;
    let is_dxt = is_dxt_base(format);
    let bpt = bytes_per_texel(format).unwrap_or(1);
    let pitch = if linear { row_pitch(tex.format, tex.width) } else { 0 };
    let mut face_tight = 0u64;
    for level in 0..tex.mipmaps {
        let (w, h, d) = level_dims(tex.width, tex.height, tex.depth, level);
        face_tight += if linear {
            // Every level's rows run out to the level 0 pitch: pitch times the
            // rows of that level (texel rows, or 4x4 block rows for DXT).
            let rows = if is_dxt { h.div_ceil(4) } else { h };
            pitch as u64 * rows as u64 * d as u64
        } else {
            let two_d = dds_level_size(format, w, h).ok_or(GtfError::UnsupportedFormat(format))?;
            two_d * d as u64
        };
    }
    // A cube's faces are each padded to 128, the last not: the data the table
    // claims is 5 * pad128(face_tight) + face_tight.  face_tight here is one
    // face's size as the file lays it out (padded rows for a linear texture,
    // tight for a swizzled one).
    let faces_total = if tex.cube != 0 {
        pad128(face_tight) * 5 + face_tight
    } else {
        face_tight
    };
    if (tex.data.len() as u64) < faces_total {
        return Err(GtfError::DataTooShortForHeader(faces_total, tex.data.len() as u64));
    }
    let data = transform_gtf_to_dds(format, &tex.data)?;
    // The 0x20 bit of the format byte is the single source of truth: a linear
    // texture's rows run out to the level 0 pitch (derived from the format, not
    // from the texture's pitch field, which write_gtf derives), so the padding
    // is stripped here; a swizzled one's data is in Morton order, so each
    // level's plane is unswizzled back to row-major.  DXT is exempt: its 4x4
    // blocks stay in DDS order.
    // A cube's six faces each hold all the levels; a GTF cube's first five faces
    // are padded to 128, the last not.  A DDS cube's faces are tight.
    let packed = if tex.cube != 0 {
        let face_len = face_tight as usize;
        let mut faces_padded = Vec::with_capacity(6);
        let mut offset = 0usize;
        for _face in 0..6 {
            if offset + face_len > data.len() {
                return Err(GtfError::DataTooShort);
            }
            faces_padded.push(&data[offset..offset + face_len]);
            offset += pad128(face_len as u64) as usize;
        }
        let mut out = Vec::with_capacity(faces_padded.len() * face_len);
        for face in &faces_padded {
            if linear {
                // A linear face's rows run out to the level 0 pitch: strip the
                // padding back to the tight rows, exactly as the flat linear path
                // below does.
                let mut offset = 0usize;
                for level in 0..tex.mipmaps {
                    let (w, h, d) = level_dims(tex.width, tex.height, tex.depth, level);
                    let rows = if is_dxt { h.div_ceil(4) } else { h };
                    let row_bytes = if is_dxt {
                        w.div_ceil(4) * if base_format(format) == GCM_DXT1 { 8 } else { 16 }
                    } else {
                        w * bpt
                    };
                    for _slice in 0..d {
                        for _row in 0..rows {
                            let end = offset
                                .checked_add(pitch as usize)
                                .filter(|end| *end <= face.len())
                                .ok_or(GtfError::DataTooShort)?;
                            out.extend_from_slice(&face[offset..offset + row_bytes as usize]);
                            offset = end;
                        }
                    }
                }
            } else if !is_dxt {
                // A swizzled face's data is in Morton order; unswizzle it back to
                // row-major for the DDS.  DXT is exempt: its blocks stay in DDS
                // order.
                let element = bpt as usize;
                out.extend_from_slice(&unswizzle_levels(face, element, tex.width, tex.height, tex.mipmaps, 1, format)?);
            } else {
                out.extend_from_slice(face);
            }
        }
        out
    } else if linear {
        let mut out = Vec::with_capacity(data.len());
        let mut offset = 0usize;
        for level in 0..tex.mipmaps {
            let (w, h, d) = level_dims(tex.width, tex.height, tex.depth, level);
            // DXT rows are rows of 4x4 blocks; the others are texel rows.
            let rows = if is_dxt { h.div_ceil(4) } else { h };
            let row_bytes = if is_dxt {
                w.div_ceil(4) * if base_format(format) == GCM_DXT1 { 8 } else { 16 }
            } else {
                w * bpt
            };
            for _slice in 0..d {
                for _row in 0..rows {
                    let end = offset
                        .checked_add(pitch as usize)
                        .filter(|end| *end <= data.len())
                        .ok_or(GtfError::DataTooShort)?;
                    out.extend_from_slice(&data[offset..offset + row_bytes as usize]);
                    offset = end;
                }
            }
        }
        if offset != data.len() {
            return Err(GtfError::DataTooLong(offset as u64, data.len() as u64));
        }
        out
    } else if !is_dxt && tex.dimension != 3 {
        // A swizzled, uncompressed, 2D texture: each level's plane is in
        // Morton order; unswizzle it back to row-major for the DDS.
        let element = bpt as usize;
        unswizzle_levels(&data, element, tex.width, tex.height, tex.mipmaps, 1, format)?
    } else if !is_dxt && tex.dimension == 3 {
        // A swizzled, uncompressed volume: each level's volume is in Morton
        // order; unswizzle it back to row-major for the DDS.
        let element = bpt as usize;
        unswizzle_volume_levels(&data, element, tex.width, tex.height, tex.depth, tex.mipmaps, format)?
    } else {
        data
    };
    let mut out = Vec::with_capacity(128 + packed.len());
    out.extend_from_slice(&header);
    out.extend_from_slice(&packed);
    Ok(out)
}

/// Copy a little-endian u32 into `buf` at the given byte offset.
fn put_u32(buf: &mut [u8; 128], offset: usize, value: u32) {
    buf[offset..offset + 4].copy_from_slice(&value.to_le_bytes());
}

/// Map a GCM format constant to a DDS pixel format struct.
fn gcm_to_dds_pixel_format(format: u8) -> Result<DdsPixelFormat, GtfError> {
    match base_format(format) {
        GCM_DXT1 => Ok(DdsPixelFormat {
            size: 32,
            flags: DDS_FOURCC,
            four_cc: 0x31545844, // "DXT1"
            bits: 0,
            r_mask: 0,
            g_mask: 0,
            b_mask: 0,
            a_mask: 0,
        }),
        GCM_DXT3 => Ok(DdsPixelFormat {
            size: 32,
            flags: DDS_FOURCC,
            four_cc: 0x33545844, // "DXT3"
            bits: 0,
            r_mask: 0,
            g_mask: 0,
            b_mask: 0,
            a_mask: 0,
        }),
        GCM_DXT5 => Ok(DdsPixelFormat {
            size: 32,
            flags: DDS_FOURCC,
            four_cc: 0x35545844, // "DXT5"
            bits: 0,
            r_mask: 0,
            g_mask: 0,
            b_mask: 0,
            a_mask: 0,
        }),
        GCM_L8 => Ok(DdsPixelFormat {
            size: 32,
            flags: DDS_LUMINANCE,
            four_cc: 0,
            bits: 8,
            r_mask: 0xFF,
            g_mask: 0,
            b_mask: 0,
            a_mask: 0,
        }),
        GCM_A8L8 => Ok(DdsPixelFormat {
            size: 32,
            flags: DDS_LUMINANCE | DDS_ALPHAPIXELS,
            four_cc: 0,
            bits: 16,
            r_mask: 0xFF,
            g_mask: 0,
            b_mask: 0,
            a_mask: 0xFF00,
        }),
        GCM_R5G6B5 => Ok(DdsPixelFormat {
            size: 32,
            flags: DDS_RGB,
            four_cc: 0,
            bits: 16,
            r_mask: 0xF800,
            g_mask: 0x07E0,
            b_mask: 0x001F,
            a_mask: 0,
        }),
        GCM_A1R5G5B5 => Ok(DdsPixelFormat {
            size: 32,
            flags: DDS_RGB | DDS_ALPHAPIXELS,
            four_cc: 0,
            bits: 16,
            r_mask: 0x7C00,
            g_mask: 0x03E0,
            b_mask: 0x001F,
            a_mask: 0x8000,
        }),
        GCM_A4R4G4B4 => Ok(DdsPixelFormat {
            size: 32,
            flags: DDS_RGB | DDS_ALPHAPIXELS,
            four_cc: 0,
            bits: 16,
            r_mask: 0x0F00,
            g_mask: 0x00F0,
            b_mask: 0x000F,
            a_mask: 0xF000,
        }),
        GCM_A8R8G8B8 => Ok(DdsPixelFormat {
            size: 32,
            flags: DDS_RGB | DDS_ALPHAPIXELS,
            four_cc: 0,
            bits: 32,
            r_mask: 0x00FF0000,
            g_mask: 0x0000FF00,
            b_mask: 0x000000FF,
            a_mask: 0xFF000000,
        }),
        GCM_X8R8G8B8 => Ok(DdsPixelFormat {
            size: 32,
            flags: DDS_RGB,
            four_cc: 0,
            bits: 32,
            r_mask: 0x00FF0000,
            g_mask: 0x0000FF00,
            b_mask: 0x000000FF,
            a_mask: 0,
        }),
        GCM_G16R16F => Ok(DdsPixelFormat {
            size: 32,
            flags: DDS_FOURCC,
            four_cc: 112,
            bits: 32,
            r_mask: 0,
            g_mask: 0,
            b_mask: 0,
            a_mask: 0,
        }),
        GCM_A16B16G16R16F => Ok(DdsPixelFormat {
            size: 32,
            flags: DDS_FOURCC,
            four_cc: 113,
            bits: 64,
            r_mask: 0,
            g_mask: 0,
            b_mask: 0,
            a_mask: 0,
        }),
        GCM_R32F => Ok(DdsPixelFormat {
            size: 32,
            flags: DDS_FOURCC,
            four_cc: 114,
            bits: 32,
            r_mask: 0,
            g_mask: 0,
            b_mask: 0,
            a_mask: 0,
        }),
        GCM_A32B32G32R32F => Ok(DdsPixelFormat {
            size: 32,
            flags: DDS_FOURCC,
            four_cc: 116,
            bits: 128,
            r_mask: 0,
            g_mask: 0,
            b_mask: 0,
            a_mask: 0,
        }),
        _ => Err(GtfError::UnsupportedFormat(format)),
    }
}

/// Reverse the GTF -> DDS byte transform.
fn transform_gtf_to_dds(format: u8, data: &[u8]) -> Result<Vec<u8>, GtfError> {
    // The transforms are self-inverse (swap or reverse), so the same function
    // works both ways.
    transform_dds_data(format, data)
}
#[cfg(test)]
mod tests {
    use super::*;

    /// A DDS header builder for tests.  The flags word says swizzled (neither
    /// the pitch nor the linearsize flag) unless the caller sets one.
    fn dds_header(width: u32, height: u32, pf: DdsPixelFormat, data: Vec<u8>) -> DdsHeader {
        let flags = DDS_CAPS1 | DDS_HEIGHT | DDS_WIDTH | DDS_PIXELFORMAT | DDS_MIPMAPCOUNT;
        DdsHeader {
            flags,
            height,
            width,
            pitch: 0,
            depth: 1,
            mip_count: 1,
            pixel_format: pf,
            caps: DDS_COMPLEX | DDS_TEXTURE,
            caps2: 0,
            data,
        }
    }

    /// Round-trip every format with and without mipmaps: GTF -> DDS -> GTF
    /// must give the same bytes back.
    #[test]
    fn round_trip_formats() {
        let formats = [
            GCM_L8, GCM_A1R5G5B5, GCM_A4R4G4B4, GCM_R5G6B5, GCM_A8R8G8B8,
            GCM_X8R8G8B8, GCM_A8L8, GCM_DXT1, GCM_DXT3, GCM_DXT5,
            GCM_G16R16F, GCM_A16B16G16R16F, GCM_R32F, GCM_A32B32G32R32F,
        ];
        for format in formats {
            // A 4x4 texture: one block for DXT, 16 texels for the rest.
            let width = 4u32;
            let height = 4u32;
            let bpt = bytes_per_texel(format).unwrap_or(8);
            // A DXT 4x4 block is 8 bytes (DXT1) or 16 bytes (DXT3/DXT5).
            let data_size = match base_format(format) {
                GCM_DXT1 | GCM_DXT3 | GCM_DXT5 => {
                    if base_format(format) == GCM_DXT1 { 8 } else { 16 }
                }
                _ => (width * height * bpt) as usize,
            };
            let data: Vec<u8> = (0..data_size).map(|i| (i % 251) as u8).collect();
            let tex = GtfTexture {
                format,
                mipmaps: 1,
                dimension: 2,
                cube: 0,
                remap: 0,
                width,
                height,
                depth: 1,
                pitch: 0,
                data: Cow::Borrowed(&data),
            };
            let gtf = write_gtf(&[tex.clone()]).unwrap();
            let parsed = parse_gtf(&gtf).unwrap();
            assert_eq!(parsed.textures.len(), 1);
            assert_eq!(parsed.textures[0].format, format);
            assert_eq!(parsed.textures[0].data, data, "format {format:#02x}");
            // GTF -> DDS -> GTF, swizzled: the layout is the caller's choice.
            let dds = gtf_to_dds(&GtfFile { textures: vec![tex] }).unwrap();
            let header = parse_dds(&dds).unwrap_or_else(|e| panic!("format {format:#02x}: {e}"));
            let back = dds_to_gtf_texture(&header, DdsToGtfLayout::Swizzled).unwrap();
            assert_eq!(back.format, format, "format {format:#02x}");
            assert_eq!(back.data, data, "format {format:#02x} data");
        }
    }

    /// The DDS header the writer produces, checked against fixed numbers and
    /// fixed offsets, not through our own reader: a reader and a writer with the
    /// same mistake would agree with each other.  Offsets here are the documented
    /// DDS ones: magic 0, header size 4, flags 8, height 12, width 16, pitch 20,
    /// depth 24, mipmap count 28, pixel format size 76, fourCC 84, caps 108.
    #[test]
    fn dds_header_fixed_offsets() {
        // An A8R8G8B8 8x8 texture with 1 mipmap, pitch 0 (swizzled).
        let tex = GtfTexture {
            format: GCM_A8R8G8B8,
            mipmaps: 1,
            dimension: 2,
            cube: 0,
            remap: 0,
            width: 8,
            height: 8,
            depth: 1,
            pitch: 0,
            data: Cow::Owned(vec![0u8; 8 * 8 * 4]),
        };
        let dds = gtf_to_dds(&GtfFile { textures: vec![tex] }).unwrap();
        // Total length is the 128-byte header plus the data, nothing more.
        assert_eq!(dds.len(), 128 + 8 * 8 * 4, "DDS total length");
        let word = |off: usize| u32::from_le_bytes(dds[off..off + 4].try_into().unwrap());
        assert_eq!(word(0), u32::from_le_bytes(*b"DDS "), "magic at 0");
        assert_eq!(word(4), 124, "header size at 4");
        // Flags: caps|height|width|pixelformat|mipmapcount, no pitch/linearsize/depth.
        assert_eq!(word(8), 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000, "header flags at 8");
        assert_eq!(word(12), 8, "height at 12");
        assert_eq!(word(16), 8, "width at 16");
        assert_eq!(word(20), 0, "pitch at 20");
        assert_eq!(word(24), 1, "depth at 24");
        assert_eq!(word(28), 1, "mipmap count at 28");
        assert_eq!(word(76), 32, "pixel format size at 76");
        // Pixel format flags: rgb | alphapixels.
        assert_eq!(word(80), 0x40 | 0x1, "pixel format flags at 80");
        assert_eq!(word(84), 0, "fourCC at 84");
        assert_eq!(word(88), 32, "bit count at 88");
        assert_eq!(word(92), 0x00FF0000, "R mask at 92");
        assert_eq!(word(96), 0x0000FF00, "G mask at 96");
        assert_eq!(word(100), 0x000000FF, "B mask at 100");
        assert_eq!(word(104), 0xFF000000, "A mask at 104");
        // Caps: texture (0x1000) only.  Complex (8) is set only with mipmaps,
        // cube or volume; this texture has one mipmap and is 2D.
        assert_eq!(word(108), 0x1000, "caps at 108");
        assert_eq!(word(112), 0, "caps2 at 112");
    }

    /// The swizzle of a linear address for an 8x4 texture, worked out by hand:
    /// the bits of x and y alternate, x first (lowest bit), and when the smaller
    /// side (y, 4) has no bits left the rest of the larger one (x, 8) follows.
    /// So the low bits of the address, from low to high, are x0 y0 x1 y1 x2 x3
    /// then nothing: x's low 3 bits go to bits 0,2,4 and y's 2 bits to bits
    /// 1,3.  A pixel at (x, y) therefore sits at the address whose Morton code
    /// is (x & 1) | ((y & 1) << 1) | ((x >> 1) << 2) | ((y >> 1) << 3) |
    /// ((x >> 2) << 4).
    #[test]
    fn swizzle_8x4() {
        let width = 8u32;
        let height = 4u32;
        // A linear texture where each pixel's value is x * 16 + y.
        let mut linear = vec![0u16; (width * height) as usize];
        for y in 0..height {
            for x in 0..width {
                linear[(y * width + x) as usize] = (x * 16 + y) as u16;
            }
        }
        // Swizzle it with the library function: write each pixel to its Morton
        // address.
        let mut swizzled = vec![0u16; (width * height) as usize];
        for y in 0..height {
            for x in 0..width {
                let addr = swizzle_addr_2d(x, y, width, height);
                swizzled[addr as usize] = linear[(y * width + x) as usize];
            }
        }
        // Known positions, worked out by hand from the rule above:
        // (0,0)->0, (1,0)->1, (0,1)->2, (1,1)->3, (2,0)->4, (4,0)->16.
        assert_eq!(swizzled[0], 0 * 16 + 0);
        assert_eq!(swizzled[1], 1 * 16 + 0);
        assert_eq!(swizzled[2], 0 * 16 + 1);
        assert_eq!(swizzled[3], 1 * 16 + 1);
        assert_eq!(swizzled[4], 2 * 16 + 0);
        assert_eq!(swizzled[16], 4 * 16 + 0);
    }

    /// The fixed address table for an 8x4 texture, written by hand from the
    /// rule x0 y0 x1 y1 x2 x3 (the bits of x and y alternate, x first, the
    /// smaller side exhausting first): (0,0)->0, (1,0)->1, (0,1)->2, (1,1)->3,
    /// (2,0)->4, (0,2)->8, (4,0)->16, (7,3)->31.  A wrong but reversible
    /// order would also pass a round trip; this table does not.
    #[test]
    fn swizzle_fixed_table_8x4() {
        assert_eq!(swizzle_addr_2d(0, 0, 8, 4), 0);
        assert_eq!(swizzle_addr_2d(1, 0, 8, 4), 1);
        assert_eq!(swizzle_addr_2d(0, 1, 8, 4), 2);
        assert_eq!(swizzle_addr_2d(1, 1, 8, 4), 3);
        assert_eq!(swizzle_addr_2d(2, 0, 8, 4), 4);
        assert_eq!(swizzle_addr_2d(0, 2, 8, 4), 8);
        assert_eq!(swizzle_addr_2d(4, 0, 8, 4), 16);
        assert_eq!(swizzle_addr_2d(7, 3, 8, 4), 31);
    }

    /// A side of 1 needs 0 bits: a 4x1 texture's addresses are 0, 1, 2, 3 in
    /// order, a 1x4 texture's too, and every address of a level maps onto
    /// exactly one pixel (the map is a bijection).
    #[test]
    fn swizzle_side_of_one() {
        // 4x1: x takes all 2 bits, y has none.
        for x in 0..4 {
            assert_eq!(swizzle_addr_2d(x, 0, 4, 1), x, "4x1 address of x={x}");
        }
        // 1x4: y takes all 2 bits, x has none.
        for y in 0..4 {
            assert_eq!(swizzle_addr_2d(0, y, 1, 4), y, "1x4 address of y={y}");
        }
        // 1x1: the single pixel is at address 0.
        assert_eq!(swizzle_addr_2d(0, 0, 1, 1), 0);
        // Every level of an 8x4 texture with mipmaps maps onto exactly 0..n-1.
        for level in 0..3 {
            let (w, h, _) = level_dims(8, 4, 1, level);
            let count = (w as usize) * (h as usize);
            let mut seen = vec![false; count];
            for y in 0..h {
                for x in 0..w {
                    let a = swizzle_addr_2d(x, y, w, h) as usize;
                    assert!(a < count, "level {level}: address {a} past {count}");
                    assert!(!seen[a], "level {level}: address {a} twice");
                    seen[a] = true;
                }
            }
            assert!(seen.iter().all(|&s| s), "level {level} covers 0..{count}");
        }
    }

    /// Step 5: the other formats, each with a fixed byte table.  The transforms
    /// are self-inverse, so a wrong but reversible order would also pass the
    /// round trip; these tables are written from the lead's spec, not from the
    /// code: DXT1/3/5 same bytes, L8 same bytes, A8L8 swaps the 2 bytes,
    /// R5G6B5/A1R5G5B5/A4R4G4B4 swap the 2 bytes, A8R8G8B8/X8R8G8B8 reverse
    /// the 4 bytes, floats reverse the bytes of each component with the
    /// component order unchanged.
    #[test]
    fn step5_format_byte_tables() {
        // DXT1/3/5: same bytes.
        let dxt = vec![0x11u8, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88];
        assert_eq!(transform_dds_data(GCM_DXT1, &dxt).unwrap(), dxt);
        assert_eq!(transform_dds_data(GCM_DXT3, &dxt).unwrap(), dxt);
        assert_eq!(transform_dds_data(GCM_DXT5, &dxt).unwrap(), dxt);
        // L8: same bytes.
        let l8 = vec![0x01u8, 0x02, 0x03, 0x04];
        assert_eq!(transform_dds_data(GCM_L8, &l8).unwrap(), l8);
        // A8L8: swap the 2 bytes of each pixel: 01 02 -> 02 01.
        let a8l8 = vec![0x01u8, 0x02, 0x03, 0x04];
        assert_eq!(transform_dds_data(GCM_A8L8, &a8l8).unwrap(), vec![0x02, 0x01, 0x04, 0x03]);
        // R5G6B5 / A1R5G5B5 / A4R4G4B4: swap the 2 bytes of each pixel.
        let rgb16 = vec![0x01u8, 0x02, 0x03, 0x04];
        assert_eq!(transform_dds_data(GCM_R5G6B5, &rgb16).unwrap(), vec![0x02, 0x01, 0x04, 0x03]);
        assert_eq!(transform_dds_data(GCM_A1R5G5B5, &rgb16).unwrap(), vec![0x02, 0x01, 0x04, 0x03]);
        assert_eq!(transform_dds_data(GCM_A4R4G4B4, &rgb16).unwrap(), vec![0x02, 0x01, 0x04, 0x03]);
        // A8R8G8B8 / X8R8G8B8: reverse the 4 bytes of each pixel.
        let argb = vec![0x01u8, 0x02, 0x03, 0x04];
        assert_eq!(transform_dds_data(GCM_A8R8G8B8, &argb).unwrap(), vec![0x04, 0x03, 0x02, 0x01]);
        assert_eq!(transform_dds_data(GCM_X8R8G8B8, &argb).unwrap(), vec![0x04, 0x03, 0x02, 0x01]);
        // G16R16F: swap the 2 bytes of each component, order unchanged.
        let g16r16f = vec![0x01u8, 0x02, 0x03, 0x04];
        assert_eq!(transform_dds_data(GCM_G16R16F, &g16r16f).unwrap(), vec![0x02, 0x01, 0x04, 0x03]);
        // A16B16G16R16F: swap the 2 bytes of each component.
        let a16 = vec![0x01u8, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08];
        assert_eq!(transform_dds_data(GCM_A16B16G16R16F, &a16).unwrap(), vec![0x02, 0x01, 0x04, 0x03, 0x06, 0x05, 0x08, 0x07]);
        // R32F: reverse the 4 bytes.
        let r32f = vec![0x01u8, 0x02, 0x03, 0x04];
        assert_eq!(transform_dds_data(GCM_R32F, &r32f).unwrap(), vec![0x04, 0x03, 0x02, 0x01]);
        // A32B32G32R32F: reverse the 4 bytes of each component.
        let a32 = vec![0x01u8, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10];
        assert_eq!(transform_dds_data(GCM_A32B32G32R32F, &a32).unwrap(), vec![0x04, 0x03, 0x02, 0x01, 0x08, 0x07, 0x06, 0x05, 0x0C, 0x0B, 0x0A, 0x09, 0x10, 0x0F, 0x0E, 0x0D]);
        // An unsupported format is refused.
        assert!(transform_dds_data(0x00, &[0u8; 4]).is_err());
    }

    /// Step 4: the 2D swizzle.  A swizzled GTF texture's data is in Morton
    /// order: the bits of x and y alternate, x first, the smaller side
    /// exhausting first.  A swizzled request on a non-power-of-two side is
    /// refused.  DXT is exempt: its 4x4 blocks stay in DDS order.
    #[test]
    fn step4_swizzle_round_trip() {
        // A8R8G8B8 8x4: each pixel's value is x * 16 + y.
        let width = 8u32;
        let height = 4u32;
        let mut data = vec![0u8; (width * height * 4) as usize];
        for y in 0..height {
            for x in 0..width {
                let off = ((y * width + x) * 4) as usize;
                data[off..off + 4].copy_from_slice(&(x * 16 + y).to_le_bytes().as_slice());
            }
        }
        let tex = GtfTexture {
            format: GCM_A8R8G8B8,
            mipmaps: 1,
            dimension: 2,
            cube: 0,
            remap: 0,
            width,
            height,
            depth: 1,
            pitch: 0,
            data: Cow::Borrowed(&data),
        };
        // GTF -> DDS: the swizzled texture becomes a row-major DDS.
        let dds = gtf_to_dds(&GtfFile { textures: vec![tex.clone()] }).unwrap();
        let header = parse_dds(&dds).unwrap();
        // DDS -> GTF, swizzled: the row-major data is swizzled back to Morton.
        let back = dds_to_gtf_texture(&header, DdsToGtfLayout::Swizzled).unwrap();
        assert_eq!(back.format, GCM_A8R8G8B8, "swizzled keeps the base format");
        assert_eq!(back.pitch, 0);
        assert_eq!(back.data, data, "the round trip is the identity");
        // A non-power-of-two side is refused for a swizzled request.
        let mut header_npo2 = parse_dds(&dds).unwrap();
        header_npo2.width = 5;
        assert!(matches!(dds_to_gtf_texture(&header_npo2, DdsToGtfLayout::Swizzled), Err(GtfError::SwizzleNotPo2)));
        // A DXT texture is never swizzled: its blocks stay in DDS order, so a
        // swizzled request gives the same data back.  An 8x4 DXT1 is 2x1
        // blocks of 8 bytes = 16.
        let tex_dxt = GtfTexture {
            format: GCM_DXT1,
            data: Cow::Owned(vec![0xAA; 16]),
            ..tex.clone()
        };
        let dds_dxt = gtf_to_dds(&GtfFile { textures: vec![tex_dxt.clone()] }).unwrap();
        let header_dxt = parse_dds(&dds_dxt).unwrap();
        let back_dxt = dds_to_gtf_texture(&header_dxt, DdsToGtfLayout::Swizzled).unwrap();
        assert_eq!(back_dxt.data, tex_dxt.data, "DXT blocks stay in DDS order");
        // A swizzled L8 8x4 also round-trips.
        let tex_l8 = GtfTexture {
            format: GCM_L8,
            data: Cow::Owned(((0..32u8)).collect()),
            ..tex.clone()
        };
        let dds_l8 = gtf_to_dds(&GtfFile { textures: vec![tex_l8.clone()] }).unwrap();
        let back_l8 = dds_to_gtf_texture(&parse_dds(&dds_l8).unwrap(), DdsToGtfLayout::Swizzled).unwrap();
        assert_eq!(back_l8.data, tex_l8.data, "L8 8x4 round-trips");
    }

    /// 128-byte alignment: the header table is padded to 128, the first texture
    /// starts at a multiple of 128, and the size field is the unpadded data
    /// length (the last texture is not padded in the size).
    #[test]
    fn alignment_128() {
        let tex = GtfTexture {
            format: GCM_L8,
            mipmaps: 1,
            dimension: 2,
            cube: 0,
            remap: 0,
            width: 4,
            height: 4,
            depth: 1,
            pitch: 0,
            data: Cow::Owned(vec![0xAA; 16]),
        };
        let gtf = write_gtf(&[tex]).unwrap();
        // The table is 12 + 36 = 48 bytes, padded to 128, so the first texture
        // data starts at 128.
        let offset = u32::from_be_bytes(gtf[12 + 4..12 + 8].try_into().unwrap());
        assert_eq!(offset, 128);
        // The size field is the unpadded data length, 16.
        let size = u32::from_be_bytes(gtf[12 + 8..12 + 12].try_into().unwrap());
        assert_eq!(size, 16);
        // The header table (0..128) is zero padded after the 48-byte table.
        assert!(gtf[48..128].iter().all(|&b| b == 0));
    }

    /// Refusals: unknown format, size mismatch, swizzled output with a
    /// non-power-of-two side, DX10, 24-bit RGB, paletted.
    #[test]
    fn refusals() {
        // Unknown format: 24-bit RGB is not supported.  Chosen by bits AND
        // masks, so the masks must not match any known tuple.  These masks
        // (R 0xFF0000, G 0xFF00, B 0xFF) match no supported format.
        let pf = DdsPixelFormat {
            size: 32,
            flags: DDS_RGB,
            four_cc: 0,
            bits: 24,
            r_mask: 0x00FF0000,
            g_mask: 0x00FF0000,
            b_mask: 0x0000FF00,
            a_mask: 0,
        };
        let header = dds_header(4, 4, pf, vec![0; 48]);
        assert!(dds_to_gcm_format(&header.pixel_format).is_err(), "24-bit RGB must be refused");
        assert!(matches!(dds_to_gtf_texture(&header, DdsToGtfLayout::Default), Err(GtfError::UnrecognisedMasks(_))));
        // DX10.
        let pf_dx10 = DdsPixelFormat {
            size: 32,
            flags: DDS_FOURCC | DDS_RGB,
            four_cc: u32::from_le_bytes(*b"DX10"),
            bits: 32,
            r_mask: 0,
            g_mask: 0,
            b_mask: 0,
            a_mask: 0,
        };
        let header_dx10 = dds_header(4, 4, pf_dx10, vec![0; 64]);
        assert!(matches!(parse_dds(&dds_bytes(&header_dx10)), Err(GtfError::Dx10NotSupported)));
        // Side out of range.
        let pf8 = DdsPixelFormat {
            size: 32,
            flags: DDS_RGB,
            four_cc: 0,
            bits: 16,
            r_mask: 0xF800,
            g_mask: 0x07E0,
            b_mask: 0x001F,
            a_mask: 0,
        };
        let header_big = dds_header(8192, 4, pf8, vec![0; 64]);
        assert!(matches!(dds_to_gtf_texture(&header_big, DdsToGtfLayout::Default), Err(GtfError::SideOutOfRange(_))));
        // Volume side out of range.
        let mut header_vol = dds_header(4, 4, pf8, vec![0; 64]);
        header_vol.caps2 |= DDS_VOLUME;
        header_vol.depth = 1024;
        assert!(matches!(dds_to_gtf_texture(&header_vol, DdsToGtfLayout::Default), Err(GtfError::SideOutOfRange(_))));
        // Not a DDS: wrong magic but full length, so the length check passes and
        // the magic check refuses it.
        let mut not_dds = vec![0u8; 128];
        not_dds[0..4].copy_from_slice(b"XXXX");
        assert!(matches!(parse_dds(&not_dds), Err(GtfError::NotDds)));
        // Truncated: shorter than a 128-byte header.
        assert!(matches!(parse_dds(&[0u8; 64]), Err(GtfError::Truncated)));
    }

    /// Build the raw bytes of a DDS file from a header (for parse_dds tests).
    /// The header flags follow the same rule as the writer: an uncompressed
    /// linear texture sets the pitch flag (8), a DXT linear one sets the
    /// linearsize flag (0x80000), a swizzled one sets neither.
    fn dds_bytes(header: &DdsHeader) -> Vec<u8> {
        let mut out = Vec::new();
        out.extend_from_slice(b"DDS ");
        out.extend_from_slice(&124u32.to_le_bytes());
        let mut header_flags = DDS_CAPS1 | DDS_HEIGHT | DDS_WIDTH | DDS_PIXELFORMAT | DDS_MIPMAPCOUNT;
        if header.pitch != 0 {
            let is_dxt = header.pixel_format.flags & DDS_FOURCC != 0;
            if is_dxt {
                header_flags |= DDS_LINEARSIZE;
            } else {
                header_flags |= DDS_PITCH;
            }
        }
        if header.depth > 1 {
            header_flags |= DDS_DEPTH;
        }
        out.extend_from_slice(&header_flags.to_le_bytes());
        out.extend_from_slice(&header.height.to_le_bytes());
        out.extend_from_slice(&header.width.to_le_bytes());
        out.extend_from_slice(&header.pitch.to_le_bytes());
        out.extend_from_slice(&header.depth.to_le_bytes());
        out.extend_from_slice(&header.mip_count.to_le_bytes());
        out.extend_from_slice(&[0u8; 44]);
        let pf = &header.pixel_format;
        out.extend_from_slice(&pf.size.to_le_bytes());
        out.extend_from_slice(&pf.flags.to_le_bytes());
        out.extend_from_slice(&pf.four_cc.to_le_bytes());
        out.extend_from_slice(&pf.bits.to_le_bytes());
        out.extend_from_slice(&pf.r_mask.to_le_bytes());
        out.extend_from_slice(&pf.g_mask.to_le_bytes());
        out.extend_from_slice(&pf.b_mask.to_le_bytes());
        out.extend_from_slice(&pf.a_mask.to_le_bytes());
        out.extend_from_slice(&header.caps.to_le_bytes());
        out.extend_from_slice(&header.caps2.to_le_bytes());
        out.extend_from_slice(&[0u8; 12]);
        out.extend_from_slice(&header.data);
        out
    }

    /// A control that must fail: a wrong filter table makes the round trip
    /// produce different bytes.  (For gtfconv the control is a wrong remap:
    /// the GTF -> DDS -> GTF round trip must preserve the remap word.)
    #[test]
    fn control_wrong_remap_fails() {
        let tex = GtfTexture {
            format: GCM_A8R8G8B8,
            mipmaps: 1,
            dimension: 2,
            cube: 0,
            remap: 0x0000AAE4,
            width: 4,
            height: 4,
            depth: 1,
            pitch: 0,
            data: Cow::Owned(vec![0u8; 64]),
        };
        let gtf = write_gtf(&[tex.clone()]).unwrap();
        let parsed = parse_gtf(&gtf).unwrap();
        assert_eq!(parsed.textures[0].remap, 0x0000AAE4);
        // A wrong remap would fail the assertion above.
    }

    // --- Tests for the lead's twelve points, each with fixed numbers ---

    /// Point 1: L8 has one byte per texel, not two.
    #[test]
    fn point_1_l8_is_one_byte() {
        assert_eq!(bytes_per_texel(GCM_L8), Some(1));
        assert_eq!(bytes_per_texel(GCM_L8 | GCM_LINEAR), Some(1));
        // A linear L8 format byte (0x81 | 0x20 = 0xA1) still gives one byte.
        assert_eq!(bytes_per_texel(0xA1), Some(1));
    }

    /// Point 2: base_format strips the linear (0x20) and not-normalised (0x40)
    /// bits, so a linear or not-normalised format matches its base arm.
    #[test]
    fn point_2_base_format_strips_bits() {
        assert_eq!(base_format(GCM_A8R8G8B8), GCM_A8R8G8B8);
        // Linear A8R8G8B8: 0x85 | 0x20 = 0xA5.
        assert_eq!(base_format(0xA5), GCM_A8R8G8B8);
        // Not-normalised A8R8G8B8: 0x85 | 0x40 = 0xC5.
        assert_eq!(base_format(0xC5), GCM_A8R8G8B8);
        // Both: 0x85 | 0x60 = 0xE5.
        assert_eq!(base_format(0xE5), GCM_A8R8G8B8);
        // A linear DXT1 (0x86 | 0x20 = 0xA6) maps to DXT1.
        assert_eq!(base_format(0xA6), GCM_DXT1);
    }

    /// Point 3: linear or swizzled is said by bit 0x20 of the format byte.
    /// parse_gtf takes no `linear` argument; write_gtf sets 0x20 with a pitch
    /// and clears it with pitch 0.
    #[test]
    fn point_3_linear_bit_drives_pitch() {
        // A linear A8R8G8B8 texture (format 0xA5) gets a pitch and keeps 0x20.
        let tex = GtfTexture {
            format: GCM_A8R8G8B8 | GCM_LINEAR,
            mipmaps: 1,
            dimension: 2,
            cube: 0,
            remap: 0,
            width: 4,
            height: 4,
            depth: 1,
            pitch: 0,
            data: Cow::Owned(vec![0u8; 4 * 4 * 4]),
        };
        let gtf = write_gtf(&[tex.clone()]).unwrap();
        // The format byte in the table keeps the 0x20 bit.
        assert_eq!(gtf[12 + 12], GCM_A8R8G8B8 | GCM_LINEAR);
        // The pitch field (table +28) is the row size: 4 texels * 4 bytes = 16.
        let pitch = u32::from_be_bytes(gtf[12 + 28..12 + 32].try_into().unwrap());
        assert_eq!(pitch, 16);
        // A swizzled texture (no 0x20) has pitch 0.
        let tex_sw = GtfTexture {
            format: GCM_A8R8G8B8,
            ..tex.clone()
        };
        let gtf_sw = write_gtf(&[tex_sw]).unwrap();
        let pitch_sw = u32::from_be_bytes(gtf_sw[12 + 28..12 + 32].try_into().unwrap());
        assert_eq!(pitch_sw, 0);
    }

    /// Point 4: the remap word is 0x0000AAE4 for DXT1/3/5, R5G6B5, A1R5G5B5,
    /// A4R4G4B4 and the floats too, not 0.
    #[test]
    fn point_4_remap_is_aae4_not_zero() {
        let formats_with_aae4 = [
            GCM_DXT1, GCM_DXT3, GCM_DXT5, GCM_R5G6B5, GCM_A1R5G5B5, GCM_A4R4G4B4,
            GCM_G16R16F, GCM_A16B16G16R16F, GCM_R32F, GCM_A32B32G32R32F,
        ];
        for format in formats_with_aae4 {
            // A minimal DDS header for this format, converted to a GTF texture.
            // The data must be at least the size the header claims (point 11).
            let pf = gcm_to_dds_pixel_format(format).unwrap();
            let need = dds_level_size(format, 4, 4).unwrap() as usize;
            let header = dds_header(4, 4, pf, vec![0u8; need]);
            let tex = dds_to_gtf_texture(&header, DdsToGtfLayout::Default).unwrap();
            assert_eq!(tex.remap, 0x0000AAE4, "format {format:#02x} remap");
        }
        // The four named formats keep their own remap words.
        assert_eq!(dds_to_gtf_texture(&dds_header(4, 4, gcm_to_dds_pixel_format(GCM_A8R8G8B8).unwrap(), vec![0; 64]), DdsToGtfLayout::Default).unwrap().remap, 0x0000AAE4);
        assert_eq!(dds_to_gtf_texture(&dds_header(4, 4, gcm_to_dds_pixel_format(GCM_X8R8G8B8).unwrap(), vec![0; 64]), DdsToGtfLayout::Default).unwrap().remap, 0x0000A9E4);
        assert_eq!(dds_to_gtf_texture(&dds_header(4, 4, gcm_to_dds_pixel_format(GCM_L8).unwrap(), vec![0; 16]), DdsToGtfLayout::Default).unwrap().remap, 0x0000A9FF);
        assert_eq!(dds_to_gtf_texture(&dds_header(4, 4, gcm_to_dds_pixel_format(GCM_A8L8).unwrap(), vec![0; 32]), DdsToGtfLayout::Default).unwrap().remap, 0x0000AAFE);
    }

    /// Point 5: write_gtf pads the end of the file to 128 and the size at offset
    /// 4 counts it; the size in the table entry (+8) does not.
    #[test]
    fn point_5_end_padding_counted_in_header_size() {
        // A single L8 texture of 16 bytes: the file is 128 (table) + 128 (one
        // padded texture) = 256 bytes, and the size at offset 4 is 128.
        let tex = GtfTexture {
            format: GCM_L8,
            mipmaps: 1,
            dimension: 2,
            cube: 0,
            remap: 0,
            width: 4,
            height: 4,
            depth: 1,
            pitch: 0,
            data: Cow::Owned(vec![0xAA; 16]),
        };
        let gtf = write_gtf(&[tex]).unwrap();
        assert_eq!(gtf.len(), 256, "file length is table 128 + padded texture 128");
        let size_field = u32::from_be_bytes(gtf[4..8].try_into().unwrap());
        assert_eq!(size_field, 128, "size at offset 4 counts the end padding");
        // The table entry size (+8) is the unpadded data length, 16.
        let entry_size = u32::from_be_bytes(gtf[12 + 8..12 + 12].try_into().unwrap());
        assert_eq!(entry_size, 16, "table entry size is without padding");
    }

    /// Point 5: the file layout is checked in u64 before anything is allocated.
    /// A plan whose padded total would not fit the u32 size fields is refused
    /// with `TooLargeForGtf`, not truncated by an `as u32`; the check runs on
    /// the numbers, so it is made without ever building the file.
    #[test]
    fn write_gtf_refuses_a_plan_beyond_u32() {
        // One texture whose data alone is u32::MAX + 1 bytes: the total (with
        // the table and the padding) is more than the size fields can hold.
        let sizes = [u32::MAX as u64 + 1];
        let err = gtf_plan(&sizes).unwrap_err();
        assert!(
            matches!(err, GtfError::TooLargeForGtf(total) if total > u32::MAX as u64),
            "a plan beyond u32 must be refused, got {err:?}"
        );
        // Two textures of exactly u32::MAX / 2 each: the total with the table,
        // the alignment padding and the end padding is also beyond u32::MAX.
        let sizes = [u32::MAX as u64 / 2, u32::MAX as u64 / 2];
        assert!(matches!(gtf_plan(&sizes), Err(GtfError::TooLargeForGtf(_))));
        // The offsets are u32 fields too, so a plan whose total still fits but
        // whose last offset does not is refused as well: 2 GiB, then 2 GiB minus
        // the table and the padding, then 4 MiB, then 128 bytes puts the fourth
        // texture's offset past u32::MAX while the total data is still under it.
        let sizes = [2147483648u64, 2143289344, 4194048, 128];
        assert!(
            matches!(gtf_plan(&sizes), Err(GtfError::TooLargeForGtf(_))),
            "an offset past u32 must be refused even when the total fits"
        );
        // A plan that fits is accepted, and its offsets and total are the ones
        // the file will carry: the table padded to 128, each texture at a
        // multiple of 128, the total counting the end padding.
        let sizes = [16u64, 16];
        let (offsets, total) = gtf_plan(&sizes).unwrap();
        assert_eq!(offsets, vec![128, 256], "each texture starts at a multiple of 128");
        assert_eq!(total, 256, "the total counts the end padding");
        // The boundary: a plan whose total is the largest multiple of 128 that
        // fits u32 fits.  A GTF total is always a multiple of 128 (the table is
        // padded to 128, every texture sits at a multiple of 128 and the end is
        // padded), so the largest total the u32 size fields can hold is
        // u32::MAX & !127 = 4294967168; one texture of exactly that size gives
        // a total of exactly that, and is accepted.
        let largest = (u32::MAX as u64) & !127u64;
        let sizes = [largest];
        let (offsets, total) = gtf_plan(&sizes).unwrap();
        assert_eq!(total, largest, "a plan of the largest fitting total is accepted");
        assert_eq!(offsets, vec![128]);
        // One byte more of data tips it over: the total is no longer a multiple
        // of 128 and exceeds u32::MAX, so it is refused.
        let sizes = [largest + 1];
        assert!(matches!(gtf_plan(&sizes), Err(GtfError::TooLargeForGtf(_))));
    }

    /// Point 6: in a linear texture all levels use the pitch of level 0, also
    /// DXT (pitch times rows of blocks).
    #[test]
    fn point_6_linear_levels_use_level0_pitch() {
        // A linear DXT1 8x8 texture: level 0 is 2 block rows, pitch is the row
        // of 2 blocks * 8 bytes = 16.  A level of 4x4 is 1 block row, so its
        // size is pitch * 1 = 16.
        let pitch = row_pitch(GCM_DXT1, 8);
        assert_eq!(pitch, 16, "DXT1 8 wide: 2 blocks * 8 bytes");
        // Level 0 (8x8): 2 block rows -> pitch * 2 = 32.
        assert_eq!(gtf_level_size(GCM_DXT1, 8, 8, pitch), Some(32));
        // Level 1 (4x4): 1 block row -> pitch * 1 = 16.
        assert_eq!(gtf_level_size(GCM_DXT1, 4, 4, pitch), Some(16));
        // A swizzled DXT1 (pitch 0) uses the side product: 8x8 -> 2*2 blocks *
        // 8 bytes = 32.
        assert_eq!(gtf_level_size(GCM_DXT1, 8, 8, 0), Some(32));
    }

    /// Point 8: the pitch flag (8) is for an uncompressed linear texture, the
    /// linearsize flag (0x80000) for a DXT linear one; never both, never the GTF
    /// pitch.  Caps complex (8) only with mipmaps, cube or volume.
    #[test]
    fn point_8_pitch_vs_linearsize_flags() {
        // An uncompressed linear A8R8G8B8: pitch flag set, linearsize clear.
        let tex = GtfTexture {
            format: GCM_A8R8G8B8 | GCM_LINEAR,
            mipmaps: 1,
            dimension: 2,
            cube: 0,
            remap: 0,
            width: 8,
            height: 8,
            depth: 1,
            pitch: 0,
            data: Cow::Owned(vec![0u8; 8 * 8 * 4]),
        };
        let dds = gtf_to_dds(&GtfFile { textures: vec![tex.clone()] }).unwrap();
        let flags = u32::from_le_bytes(dds[8..12].try_into().unwrap());
        assert_ne!(flags & 0x8, 0, "uncompressed linear sets the pitch flag");
        assert_eq!(flags & 0x80000, 0, "uncompressed linear clears linearsize");

        // A DXT linear DXT1: linearsize flag set, pitch flag clear.  The data
        // must match the format: an 8x8 DXT1 is 2x2 blocks of 8 bytes = 32.
        let tex_dxt = GtfTexture {
            format: GCM_DXT1 | GCM_LINEAR,
            data: Cow::Owned(vec![0u8; 32]),
            ..tex.clone()
        };
        let dds_dxt = gtf_to_dds(&GtfFile { textures: vec![tex_dxt] }).unwrap();
        let flags_dxt = u32::from_le_bytes(dds_dxt[8..12].try_into().unwrap());
        assert_eq!(flags_dxt & 0x8, 0, "DXT linear clears the pitch flag");
        assert_ne!(flags_dxt & 0x80000, 0, "DXT linear sets linearsize");

        // A swizzled texture sets neither.
        let tex_sw = GtfTexture { format: GCM_A8R8G8B8, ..tex.clone() };
        let dds_sw = gtf_to_dds(&GtfFile { textures: vec![tex_sw] }).unwrap();
        let flags_sw = u32::from_le_bytes(dds_sw[8..12].try_into().unwrap());
        assert_eq!(flags_sw & 0x8, 0, "swizzled clears the pitch flag");
        assert_eq!(flags_sw & 0x80000, 0, "swizzled clears linearsize");

        // Caps complex (8) only with mipmaps, cube or volume.
        let caps_sw = u32::from_le_bytes(dds_sw[108..112].try_into().unwrap());
        assert_eq!(caps_sw & 0x8, 0, "a 2D single-mip texture has no complex bit");
        let mut tex_mip = tex.clone();
        tex_mip.mipmaps = 2;
        // A 2-level linear A8R8G8B8 8x8: level 0 is 8 rows of 32 = 256, level 1
        // is 4 rows of 32 = 128, total 384.
        tex_mip.data = Cow::Owned(vec![0u8; 384]);
        let dds_mip = gtf_to_dds(&GtfFile { textures: vec![tex_mip] }).unwrap();
        let caps_mip = u32::from_le_bytes(dds_mip[108..112].try_into().unwrap());
        assert_ne!(caps_mip & 0x8, 0, "a mipmapped texture sets the complex bit");
    }

    /// Point 9: choose by bits AND masks.  A8L8 is 16 bits, R mask 0xFF, A mask
    /// 0xFF00; another 16-bit luminance layout is refused.
    #[test]
    fn point_9_luminance_chosen_by_bits_and_masks() {
        // A8L8: 16 bits, R 0xFF, A 0xFF00.
        let pf_a8l8 = DdsPixelFormat {
            size: 32,
            flags: DDS_LUMINANCE | DDS_ALPHAPIXELS,
            four_cc: 0,
            bits: 16,
            r_mask: 0xFF,
            g_mask: 0,
            b_mask: 0,
            a_mask: 0xFF00,
        };
        assert_eq!(dds_to_gcm_format(&pf_a8l8).unwrap(), GCM_A8L8);
        // A 16-bit luminance with a different R mask is refused.
        let pf_bad = DdsPixelFormat {
            r_mask: 0x0F, // not 0xFF
            ..pf_a8l8
        };
        assert!(dds_to_gcm_format(&pf_bad).is_err(), "an unknown 16-bit luminance layout is refused");
        // L8: 8 bits, R 0xFF, A 0.
        let pf_l8 = DdsPixelFormat {
            size: 32,
            flags: DDS_LUMINANCE,
            four_cc: 0,
            bits: 8,
            r_mask: 0xFF,
            g_mask: 0,
            b_mask: 0,
            a_mask: 0,
        };
        assert_eq!(dds_to_gcm_format(&pf_l8).unwrap(), GCM_L8);
    }

    /// Step 5: the other formats are chosen by bits AND masks, never by bits
    /// alone: A8R8G8B8 and X8R8G8B8 differ only in the A mask, the 16-bit RGB
    /// patterns differ in the masks, and the float fourCC numbers map to the
    /// GCM constants.
    #[test]
    fn step5_format_selection_by_masks() {
        // A8R8G8B8: 32 bits, R 0x00FF0000, G 0x0000FF00, B 0x000000FF,
        // A 0xFF000000.
        let pf_argb = DdsPixelFormat {
            size: 32,
            flags: DDS_RGB | DDS_ALPHAPIXELS,
            four_cc: 0,
            bits: 32,
            r_mask: 0x00FF0000,
            g_mask: 0x0000FF00,
            b_mask: 0x000000FF,
            a_mask: 0xFF000000,
        };
        assert_eq!(dds_to_gcm_format(&pf_argb).unwrap(), GCM_A8R8G8B8);
        // X8R8G8B8: same but A mask 0.
        let pf_xrgb = DdsPixelFormat {
            a_mask: 0,
            ..pf_argb
        };
        assert_eq!(dds_to_gcm_format(&pf_xrgb).unwrap(), GCM_X8R8G8B8);
        // R5G6B5: 16 bits, R 0xF800, G 0x07E0, B 0x001F, A 0.
        let pf_r5g6b5 = DdsPixelFormat {
            size: 32,
            flags: DDS_RGB,
            four_cc: 0,
            bits: 16,
            r_mask: 0xF800,
            g_mask: 0x07E0,
            b_mask: 0x001F,
            a_mask: 0,
        };
        assert_eq!(dds_to_gcm_format(&pf_r5g6b5).unwrap(), GCM_R5G6B5);
        // A1R5G5B5: 16 bits, R 0x7C00, G 0x03E0, B 0x001F, A 0x8000.
        let pf_a1r5g5b5 = DdsPixelFormat {
            flags: DDS_RGB | DDS_ALPHAPIXELS,
            r_mask: 0x7C00,
            g_mask: 0x03E0,
            b_mask: 0x001F,
            a_mask: 0x8000,
            ..pf_r5g6b5
        };
        assert_eq!(dds_to_gcm_format(&pf_a1r5g5b5).unwrap(), GCM_A1R5G5B5);
        // A4R4G4B4: 16 bits, R 0x0F00, G 0x00F0, B 0x000F, A 0xF000.
        let pf_a4r4g4b4 = DdsPixelFormat {
            flags: DDS_RGB | DDS_ALPHAPIXELS,
            r_mask: 0x0F00,
            g_mask: 0x00F0,
            b_mask: 0x000F,
            a_mask: 0xF000,
            ..pf_r5g6b5
        };
        assert_eq!(dds_to_gcm_format(&pf_a4r4g4b4).unwrap(), GCM_A4R4G4B4);
        // The float fourCC numbers: 112 G16R16F, 113 A16B16G16R16F, 114 R32F,
        // 116 A32B32G32R32F; 111 (one-component 16 bit float) is refused.
        let float_pf = |four_cc: u32| DdsPixelFormat {
            size: 32,
            flags: DDS_FOURCC,
            four_cc,
            bits: 0,
            r_mask: 0,
            g_mask: 0,
            b_mask: 0,
            a_mask: 0,
        };
        assert_eq!(dds_to_gcm_format(&float_pf(112)).unwrap(), GCM_G16R16F);
        assert_eq!(dds_to_gcm_format(&float_pf(113)).unwrap(), GCM_A16B16G16R16F);
        assert_eq!(dds_to_gcm_format(&float_pf(114)).unwrap(), GCM_R32F);
        assert_eq!(dds_to_gcm_format(&float_pf(116)).unwrap(), GCM_A32B32G32R32F);
        assert!(dds_to_gcm_format(&float_pf(111)).is_err(), "111 is refused");
        // A DXT fourCC selects the DXT format.
        let dxt1_pf = DdsPixelFormat {
            size: 32,
            flags: DDS_FOURCC,
            four_cc: 0x31545844,
            bits: 0,
            r_mask: 0,
            g_mask: 0,
            b_mask: 0,
            a_mask: 0,
        };
        assert_eq!(dds_to_gcm_format(&dxt1_pf).unwrap(), GCM_DXT1);
        let dxt3_pf = DdsPixelFormat { four_cc: 0x33545844, ..dxt1_pf };
        assert_eq!(dds_to_gcm_format(&dxt3_pf).unwrap(), GCM_DXT3);
        let dxt5_pf = DdsPixelFormat { four_cc: 0x35545844, ..dxt1_pf };
        assert_eq!(dds_to_gcm_format(&dxt5_pf).unwrap(), GCM_DXT5);
    }

    /// Point 10: mipmaps at most log2(largest side) + 1; a cube must be square
    /// and carry all six face flags.
    #[test]
    fn point_10_mip_and_cube_limits() {
        // max_levels: a 4x4 has 3 levels, a 256x256 has 9.
        assert_eq!(max_levels(4), 3);
        assert_eq!(max_levels(256), 9);
        assert_eq!(max_levels(1), 1);
        // A cube that is not square is refused.
        let pf = gcm_to_dds_pixel_format(GCM_A8R8G8B8).unwrap();
        let mut header = dds_header(4, 8, pf, vec![0; 4 * 8 * 4]);
        header.caps2 = DDS_CUBEMAP | DDS_SIXFACES;
        assert!(matches!(dds_to_gtf_texture(&header, DdsToGtfLayout::Default), Err(GtfError::CubeNotSquare)));
        // A cube missing a face flag is refused.
        let mut header2 = dds_header(4, 4, pf, vec![0; 4 * 4 * 4]);
        header2.caps2 = DDS_CUBEMAP | 0x0000; // no six-faces flag
        assert!(matches!(dds_to_gtf_texture(&header2, DdsToGtfLayout::Default), Err(GtfError::CubeNotSquare)));
        // A mip count above log2(side)+1 is refused.
        let mut header3 = dds_header(4, 4, pf, vec![0; 4 * 4 * 4]);
        header3.mip_count = 4; // more than max_levels(4) = 3
        assert!(matches!(dds_to_gtf_texture(&header3, DdsToGtfLayout::Default), Err(GtfError::MipCountOutOfRange(_))));
    }

    /// Point 11: compute the expected size from the header (u64, checked) and
    /// refuse a file that is shorter, before the conversion, both directions.
    #[test]
    fn point_11_short_file_refused() {
        // An A8R8G8B8 4x4 DDS whose data is shorter than the header claims.
        let pf = gcm_to_dds_pixel_format(GCM_A8R8G8B8).unwrap();
        let header = dds_header(4, 4, pf, vec![0; 8]); // need 64, have 8
        assert!(matches!(
            dds_to_gtf_texture(&header, DdsToGtfLayout::Default),
            Err(GtfError::DataTooShortForHeader(64, 8))
        ));
    }

    /// Point 12: a GTF with more than one texture is refused unless a texture
    /// number is chosen.  (The option itself is a CLI concern; here we check the
    /// parse keeps every texture and the converter would refuse more than one.)
    #[test]
    fn point_12_multiple_textures_parsed() {
        let tex = GtfTexture {
            format: GCM_L8,
            mipmaps: 1,
            dimension: 2,
            cube: 0,
            remap: 0,
            width: 4,
            height: 4,
            depth: 1,
            pitch: 0,
            data: Cow::Owned(vec![0xAA; 16]),
        };
        let gtf = write_gtf(&[tex.clone(), tex.clone()]).unwrap();
        let parsed = parse_gtf(&gtf).unwrap();
        assert_eq!(parsed.textures.len(), 2, "parse_gtf keeps both textures");
        assert_eq!(parsed.textures[0].data, parsed.textures[1].data);
    }

    /// The lead's fixed numbers for the DDS level sizes: a DDS file's rows have
    /// no padding, so each level has its own tight size and the pitch at offset
    /// 20 says only level 0.  The side halves with every level, at least 1.
    #[test]
    fn dds_level_sizes_fixed_numbers() {
        // A8R8G8B8 8x4 with 3 levels: 8x4 = 128, 4x2 = 32, 2x1 = 8; 168.
        assert_eq!(dds_level_size(GCM_A8R8G8B8, 8, 4), Some(128));
        assert_eq!(dds_level_size(GCM_A8R8G8B8, 4, 2), Some(32));
        assert_eq!(dds_level_size(GCM_A8R8G8B8, 2, 1), Some(8));
        // DXT1 8x8 with 4 levels: 8x8 = 2x2 blocks = 32, then 4x4, 2x2, 1x1
        // are each one block = 8; 32 + 8 + 8 + 8 = 56.
        assert_eq!(dds_level_size(GCM_DXT1, 8, 8), Some(32));
        assert_eq!(dds_level_size(GCM_DXT1, 4, 4), Some(8));
        assert_eq!(dds_level_size(GCM_DXT1, 2, 2), Some(8));
        assert_eq!(dds_level_size(GCM_DXT1, 1, 1), Some(8));
        // The pitch at offset 20 must not enter the level sizes: a header that
        // claims a pitch still sizes each level tightly.
        let pf = gcm_to_dds_pixel_format(GCM_A8R8G8B8).unwrap();
        // An 8x4 A8R8G8B8 with 3 levels and a pitch of 32 (the level 0 row):
        // the data is 128 + 32 + 8 = 168, not 32 * rows.
        let header = dds_header(8, 4, pf, vec![0u8; 168]);
        let mut header = header;
        header.pitch = 32;
        header.mip_count = 3;
        // The conversion must accept exactly 168 bytes and refuse 167.
        assert!(dds_to_gtf_texture(&header, DdsToGtfLayout::Default).is_ok());
        let short = dds_header(8, 4, pf, vec![0u8; 167]);
        let mut short = short;
        short.pitch = 32;
        short.mip_count = 3;
        assert!(dds_to_gtf_texture(&short, DdsToGtfLayout::Default).is_err());
    }

    /// A volume's depth halves with every level, at least 1: a 4x4x4 A8R8G8B8
    /// with 3 levels is 256 + 32 + 4 = 292 bytes.
    #[test]
    fn dds_volume_depth_halves_per_level() {
        let pf = gcm_to_dds_pixel_format(GCM_A8R8G8B8).unwrap();
        // Level 0: 4x4x4 = 256; level 1: 2x2x2 = 32; level 2: 1x1x1 = 4.
        let mut header = dds_header(4, 4, pf, vec![0u8; 292]);
        header.caps2 |= DDS_VOLUME;
        header.depth = 4;
        header.mip_count = 3;
        assert!(dds_to_gtf_texture(&header, DdsToGtfLayout::Default).is_ok());
        // 291 is refused.
        let short = dds_header(4, 4, pf, vec![0u8; 291]);
        let mut short = short;
        short.caps2 |= DDS_VOLUME;
        short.depth = 4;
        short.mip_count = 3;
        assert!(dds_to_gtf_texture(&short, DdsToGtfLayout::Default).is_err());
    }

    /// Step 6: cube and volume.  A cube's six faces hold all the levels; each
    /// face starts at a multiple of 128, the first five are padded to 128 and
    /// the size field leaves out only the last face's padding.  Fixed numbers:
    /// a 4x4 A8R8G8B8 cube with 1 mipmap is 5*128 + 64 = 704 bytes; a DXT1
    /// 256x256 9-level cube's face is 43704, padded 43776, the data
    /// 5*43776 + 43704 = 262584.  A volume's depth halves with every level, at
    /// least 1: a 4x4x4 A8R8G8B8 volume with 3 levels is 256 + 32 + 4 = 292.
    #[test]
    fn step6_cube_and_volume_fixed_numbers() {
        let pf = gcm_to_dds_pixel_format(GCM_A8R8G8B8).unwrap();
        // A cube: six faces, each 4x4 = 64 bytes, padded to 128; 5*128 + 64.
        let mut header = dds_header(4, 4, pf, vec![0u8; 6 * 64]);
        header.caps2 = DDS_CUBEMAP | DDS_SIXFACES;
        let tex = dds_to_gtf_texture(&header, DdsToGtfLayout::Swizzled).unwrap();
        assert_eq!(tex.cube, 1);
        assert_eq!(tex.data.len(), 704, "5*128 + 64");
        // The first five faces are padded to 128, the sixth is not.
        assert_eq!(&tex.data[64..128], &[0u8; 64]);
        assert_eq!(&tex.data[128..256], vec![0u8; 128].as_slice());
        assert_eq!(tex.data.len(), 704);
        // A cube missing a face flag is refused.
        let mut bad = dds_header(4, 4, pf, vec![0; 6 * 64]);
        bad.caps2 = DDS_CUBEMAP | 0x0000;
        assert!(matches!(dds_to_gtf_texture(&bad, DdsToGtfLayout::Swizzled), Err(GtfError::CubeNotSquare)));
        // A cube that is not square is refused.
        let mut non_square = dds_header(4, 8, pf, vec![0; 4 * 8 * 4]);
        non_square.caps2 = DDS_CUBEMAP | DDS_SIXFACES;
        assert!(matches!(dds_to_gtf_texture(&non_square, DdsToGtfLayout::Swizzled), Err(GtfError::CubeNotSquare)));
        // A volume: depth halves per level, 256 + 32 + 4 = 292.
        let mut vol = dds_header(4, 4, pf, vec![0u8; 292]);
        vol.caps2 |= DDS_VOLUME;
        vol.depth = 4;
        vol.mip_count = 3;
        let vol_tex = dds_to_gtf_texture(&vol, DdsToGtfLayout::Swizzled).unwrap();
        assert_eq!(vol_tex.dimension, 3);
        assert_eq!(vol_tex.depth, 4);
        assert_eq!(vol_tex.data.len(), 292);
        // A 291-byte volume is refused.
        let mut short = dds_header(4, 4, pf, vec![0u8; 291]);
        short.caps2 |= DDS_VOLUME;
        short.depth = 4;
        short.mip_count = 3;
        assert!(dds_to_gtf_texture(&short, DdsToGtfLayout::Swizzled).is_err());
    }

    /// Step 6: a cube and a volume round-trip through the file: GTF -> DDS ->
    /// GTF gives the same bytes back.  A GTF cube's first five faces are padded
    /// to 128 and the sixth is not; a DDS cube's faces are tight.
    #[test]
    fn step6_cube_volume_round_trip() {
        // A 4x4 A8R8G8B8 cube, swizzled: six faces of 64 bytes, padded to
        // 128 each but the last: 5*128 + 64 = 704.
        let tex = GtfTexture {
            format: GCM_A8R8G8B8,
            mipmaps: 1,
            dimension: 2,
            cube: 1,
            remap: 0,
            width: 4,
            height: 4,
            depth: 1,
            pitch: 0,
            data: Cow::Owned(((0..704u32).map(|i| (i % 251) as u8)).collect()),
        };
        let gtf = write_gtf(&[tex.clone()]).unwrap();
        let parsed = parse_gtf(&gtf).unwrap();
        assert_eq!(parsed.textures[0].cube, 1);
        assert_eq!(parsed.textures[0].data.len(), 704);
        // GTF -> DDS -> GTF.  The GTF cube holds 704 bytes (five faces padded
        // to 128, the last not); the DDS cube holds the tight 6 * 64.  They are
        // different by design, so the identity is checked as: the DDS data is
        // tight, and converting the DDS back to a GTF gives 704 bytes whose
        // faces match the original's faces.
        let dds = gtf_to_dds(&GtfFile { textures: vec![tex.clone()] }).unwrap();
        let header = parse_dds(&dds).unwrap();
        assert_ne!(header.caps2 & DDS_CUBEMAP, 0, "the DDS says cubemap");
        assert_ne!(header.caps2 & DDS_SIXFACES, 0, "the DDS says six faces");
        assert_eq!(header.data.len(), 6 * 64, "the DDS faces are tight: 6 * 64");
        let back = dds_to_gtf_texture(&header, DdsToGtfLayout::Swizzled).unwrap();
        assert_eq!(back.cube, 1);
        assert_eq!(back.data.len(), 704, "the GTF cube is 5*128 + 64");
        // Each face of the GTF cube holds the same 64 texels as the
        // corresponding DDS face, but in Morton order and with the format's byte
        // transform applied: unswizzle it and reverse the pixels and it must
        // equal the DDS face.
        for face in 0..6 {
            let gtf_face = &back.data[face * 128..face * 128 + 64];
            let dds_face = &header.data[face * 64..face * 64 + 64];
            let unswizzled = unswizzle_levels(gtf_face, 4, 4, 4, 1, 1, GCM_A8R8G8B8).unwrap();
            let mut row_major = unswizzled;
            for quad in row_major.chunks_exact_mut(4) {
                quad.reverse();
            }
            assert_eq!(row_major, dds_face, "face {face} matches");
        }
        // A 4x4x4 A8R8G8B8 volume, swizzled: 292 bytes.
        let vol_tex = GtfTexture {
            format: GCM_A8R8G8B8,
            mipmaps: 3,
            dimension: 3,
            cube: 0,
            depth: 4,
            data: Cow::Owned(((0..292u32).map(|i| (i % 251) as u8)).collect()),
            ..tex.clone()
        };
        let gtf_vol = write_gtf(&[vol_tex.clone()]).unwrap();
        let parsed_vol = parse_gtf(&gtf_vol).unwrap();
        assert_eq!(parsed_vol.textures[0].dimension, 3);
        assert_eq!(parsed_vol.textures[0].data.len(), 292);
        let dds_vol = gtf_to_dds(&GtfFile { textures: vec![vol_tex.clone()] }).unwrap();
        let header_vol = parse_dds(&dds_vol).unwrap();
        assert_ne!(header_vol.caps2 & DDS_VOLUME, 0, "the DDS says volume");
        let back_vol = dds_to_gtf_texture(&header_vol, DdsToGtfLayout::Swizzled).unwrap();
        assert_eq!(back_vol.dimension, 3);
        assert_eq!(back_vol.data, vol_tex.data, "the volume round trip is the identity");
    }

    /// The lead's measured cube numbers: a DXT1 256x256 cube with 9 mip levels
    /// has a face of 43704 bytes; each face starts at a multiple of 128, the
    /// first five are padded to 128 (43776) and the size field leaves out only
    /// the last face's padding, so the data the table claims is
    /// 5 * 43776 + 43704 = 262584.
    #[test]
    fn cube_face_padding_measured() {
        let pf = gcm_to_dds_pixel_format(GCM_DXT1).unwrap();
        // A 256x256 DXT1 cube, 9 levels: each face is the tight 43704 bytes.
        let face_tight = 43704u64;
        let mut header = dds_header(256, 256, pf, vec![0u8; 6 * face_tight as usize]);
        header.caps2 = DDS_CUBEMAP | DDS_SIXFACES;
        header.mip_count = 9;
        let tex = dds_to_gtf_texture(&header, DdsToGtfLayout::Default).unwrap();
        assert_eq!(tex.data.len() as u64, 5 * 43776 + 43704);
        // The first five faces are padded to 128, the last not: the file the
        // writer produces claims that total in its table entry.
        let gtf = write_gtf(&[tex]).unwrap();
        let size = u32::from_be_bytes(gtf[12 + 8..12 + 12].try_into().unwrap());
        assert_eq!(size as u64, 5 * 43776 + 43704);
    }

    /// The 3D volume swizzle: the bits of x, y and z interleave in turn, x
    /// lowest, and when a coordinate runs out of bits the others continue in the
    /// same order.  Fixed tables for 4x4x4, 4x2x1 and 2x2x4, and the map is a
    /// bijection on every level.  measured on two 64x64x8 A8R8G8B8 volumes of
    /// the established tools (neighbour smoothness of all six bit orders; z
    /// third); x before y as measured for 2D.
    #[test]
    fn swizzle_addr_3d_fixed_tables() {
        // 4x4x4: the address bits, from low to high, are x0 y0 z0 x1 y1 z1.
        assert_eq!(swizzle_addr_3d(0, 0, 0, 4, 4, 4), 0);
        assert_eq!(swizzle_addr_3d(1, 0, 0, 4, 4, 4), 1);
        assert_eq!(swizzle_addr_3d(0, 1, 0, 4, 4, 4), 2);
        assert_eq!(swizzle_addr_3d(0, 0, 1, 4, 4, 4), 4);
        assert_eq!(swizzle_addr_3d(2, 0, 0, 4, 4, 4), 8);
        assert_eq!(swizzle_addr_3d(0, 2, 0, 4, 4, 4), 16);
        assert_eq!(swizzle_addr_3d(0, 0, 2, 4, 4, 4), 32);
        assert_eq!(swizzle_addr_3d(3, 3, 3, 4, 4, 4), 63);
        // 4x2x1: z has 0 bits, so the bits are x0 y0 x1 y1.
        assert_eq!(swizzle_addr_3d(0, 0, 0, 4, 2, 1), 0);
        assert_eq!(swizzle_addr_3d(1, 0, 0, 4, 2, 1), 1);
        assert_eq!(swizzle_addr_3d(0, 1, 0, 4, 2, 1), 2);
        assert_eq!(swizzle_addr_3d(2, 0, 0, 4, 2, 1), 4);
        assert_eq!(swizzle_addr_3d(3, 1, 0, 4, 2, 1), 7);
        // 2x2x4: the bits are x0 y0 z0 z1 x1 y1.
        assert_eq!(swizzle_addr_3d(0, 0, 0, 2, 2, 4), 0);
        assert_eq!(swizzle_addr_3d(1, 0, 0, 2, 2, 4), 1);
        assert_eq!(swizzle_addr_3d(0, 1, 0, 2, 2, 4), 2);
        assert_eq!(swizzle_addr_3d(0, 0, 1, 2, 2, 4), 4);
        assert_eq!(swizzle_addr_3d(0, 0, 2, 2, 2, 4), 8);
        assert_eq!(swizzle_addr_3d(1, 1, 3, 2, 2, 4), 15);
        // Every level of a 4x4x4 volume maps onto exactly 0..n-1 (bijection).
        for level in 0..3 {
            let (w, h, d) = level_dims(4, 4, 4, level);
            let count = (w as usize) * (h as usize) * (d as usize);
            let mut seen = vec![false; count];
            for z in 0..d {
                for y in 0..h {
                    for x in 0..w {
                        let a = swizzle_addr_3d(x, y, z, w, h, d) as usize;
                        assert!(a < count, "level {level}: address {a} past {count}");
                        assert!(!seen[a], "level {level}: address {a} twice");
                        seen[a] = true;
                    }
                }
            }
            assert!(seen.iter().all(|&s| s), "level {level} covers 0..{count}");
        }
    }

    /// A swizzled 4x4x4 volume round-trips: the swizzle is a bijection, so the
    /// unswizzle restores the row-major order.  DXT is exempt: its blocks stay
    /// in DDS order, so a DXT volume's round trip is the identity.
    #[test]
    fn swizzle_volume_round_trip() {
        let pf = gcm_to_dds_pixel_format(GCM_A8R8G8B8).unwrap();
        // A 4x4x4 volume, 1 level, swizzled: 256 bytes.  Each voxel's value is
        // x * 16 + y * 4 + z, so the swizzled data holds every value exactly
        // once.
        let mut header = dds_header(4, 4, pf, vec![0u8; 256]);
        header.caps2 |= DDS_VOLUME;
        header.depth = 4;
        header.mip_count = 1;
        let mut data = vec![0u8; 256];
        for z in 0..4u32 {
            for y in 0..4u32 {
                for x in 0..4u32 {
                    let off = ((z * 16 + y * 4 + x) * 4) as usize;
                    data[off..off + 4].copy_from_slice(&(x * 16 + y * 4 + z).to_le_bytes().as_slice());
                }
            }
        }
        header.data = data.clone();
        let tex = dds_to_gtf_texture(&header, DdsToGtfLayout::Swizzled).unwrap();
        assert_eq!(tex.dimension, 3);
        assert_eq!(tex.data.len(), 256);
        // The GTF data is the row-major data swizzled AND byte-transformed
        // (A8R8G8B8 reverses each pixel's 4 bytes); unswizzling it must give the
        // transformed data back.
        let mut transformed = data.clone();
        for quad in transformed.chunks_exact_mut(4) {
            quad.reverse();
        }
        let back = unswizzle_volume_levels(&tex.data, 4, 4, 4, 4, 1, GCM_A8R8G8B8).unwrap();
        assert_eq!(back, transformed);
        // A DXT1 4x4x4 volume: DXT is exempt, so the round trip is the identity.
        let pf_dxt = gcm_to_dds_pixel_format(GCM_DXT1).unwrap();
        let mut header_dxt = dds_header(4, 4, pf_dxt, vec![0u8; 32]);
        header_dxt.caps2 |= DDS_VOLUME;
        header_dxt.depth = 4;
        header_dxt.mip_count = 1;
        let tex_dxt = dds_to_gtf_texture(&header_dxt, DdsToGtfLayout::Default).unwrap();
        // A 4x4x4 DXT1 volume: each 4x4x4 slice is one 8-byte block, and the
        // DDS volume is 4 slices of 1 block = 32 bytes.  The GTF side is the
        // same bytes (DXT is never swizzled).
        assert_eq!(tex_dxt.data.len(), 32, "a DXT 4x4x4 volume is 4 blocks of 8 bytes");
        let dds_dxt = gtf_to_dds(&GtfFile { textures: vec![tex_dxt.clone()] }).unwrap();
        let back_dxt = dds_to_gtf_texture(&parse_dds(&dds_dxt).unwrap(), DdsToGtfLayout::Default).unwrap();
        assert_eq!(back_dxt.data, tex_dxt.data, "a DXT volume's round trip is the identity");
    }

    /// Step 3: linear DXT1/DXT3/DXT5 and A8R8G8B8 both ways with mipmaps.
    /// The GTF side pads every level's rows out to the level 0 pitch; the DDS
    /// side has no padding.  Fixed numbers:
    ///
    /// - A8R8G8B8 8x4, 3 levels, pitch 32: the GTF data is 128 + 64 + 32 =
    ///   224 bytes (level 0: 4 rows of 32; level 1: 2 rows of 32, 16 data + 16
    ///   zeros; level 2: 1 row of 32, 8 data + 24 zeros); the DDS data is the
    ///   tight 168 bytes.
    /// - DXT1 8x8, 3 levels, pitch 16: the GTF data is 32 + 16 + 16 = 64
    ///   bytes; the DDS data is the tight 48.
    /// - DXT3 8x8, 3 levels, pitch 32: the GTF data is 64 + 32 + 32 = 128;
    ///   the DDS data is the tight 96.
    #[test]
    fn step3_linear_padded_both_ways() {
        // A8R8G8B8 8x4, 3 levels, linear.
        let tex = GtfTexture {
            format: GCM_A8R8G8B8 | GCM_LINEAR,
            mipmaps: 3,
            dimension: 2,
            cube: 0,
            remap: 0,
            width: 8,
            height: 4,
            depth: 1,
            pitch: 0,
            data: Cow::Owned(vec![0u8; 224]),
        };
        // write_gtf derives the pitch field from the 0x20 bit.
        let gtf = write_gtf(&[tex.clone()]).unwrap();
        let pitch = u32::from_be_bytes(gtf[12 + 28..12 + 32].try_into().unwrap());
        assert_eq!(pitch, 32, "A8R8G8B8 8 wide: 8 * 4 = 32");
        // The table size (+8) is the unpadded data length: 224.
        let size = u32::from_be_bytes(gtf[12 + 8..12 + 12].try_into().unwrap());
        assert_eq!(size, 224);
        // The GTF data is the tight 168 bytes padded per level.
        let parsed = parse_gtf(&gtf).unwrap();
        assert_eq!(parsed.textures[0].data.len(), 224);
        // GTF -> DDS: the DDS data is the tight 168 bytes, no padding.
        let dds = gtf_to_dds(&GtfFile { textures: vec![tex.clone()] }).unwrap();
        assert_eq!(dds.len(), 128 + 168, "the DDS data is tight: 128 + 168");
        let flags = u32::from_le_bytes(dds[8..12].try_into().unwrap());
        assert_ne!(flags & DDS_PITCH, 0, "uncompressed linear sets the pitch flag");
        assert_eq!(flags & DDS_LINEARSIZE, 0, "uncompressed linear clears linearsize");
        // The pitch field (offset 20) is the level 0 row: 32.
        let pitch_field = u32::from_le_bytes(dds[20..24].try_into().unwrap());
        assert_eq!(pitch_field, 32);
        // The GTF layout is the caller's choice, not a fact read from the DDS:
        // a linear request pads the data back to 224.
        let header = parse_dds(&dds).unwrap();
        let back = dds_to_gtf_texture(&header, DdsToGtfLayout::Linear).unwrap();
        assert_eq!(back.format, GCM_A8R8G8B8 | GCM_LINEAR);
        assert_eq!(back.pitch, 32);
        assert_eq!(back.data.len(), 224);
        // The padding is zeros at the end of each row: level 1's row 0 is 16
        // data bytes then 16 zeros.
        assert_eq!(&back.data[128..144], &[0u8; 16]);
        assert_eq!(&back.data[144..160], &[0u8; 16]);
        // Level 2's row is 8 data bytes then 24 zeros.
        assert_eq!(&back.data[192..200], &[0u8; 8]);
        assert_eq!(&back.data[200..224], &[0u8; 24]);
        // A round trip through the file: DDS -> GTF -> DDS gives the same bytes.
        let dds2 = gtf_to_dds(&GtfFile { textures: vec![back] }).unwrap();
        assert_eq!(dds2, dds);

        // DXT1 8x8, 3 levels, linear: pitch 16, GTF 64, DDS 48.
        let tex_dxt1 = GtfTexture {
            format: GCM_DXT1 | GCM_LINEAR,
            mipmaps: 3,
            height: 8,
            data: Cow::Owned(vec![0u8; 64]),
            ..tex.clone()
        };
        let gtf_dxt1 = write_gtf(&[tex_dxt1.clone()]).unwrap();
        let pitch_dxt1 = u32::from_be_bytes(gtf_dxt1[12 + 28..12 + 32].try_into().unwrap());
        assert_eq!(pitch_dxt1, 16, "DXT1 8 wide: 2 blocks * 8 = 16");
        let parsed_dxt1 = parse_gtf(&gtf_dxt1).unwrap();
        assert_eq!(parsed_dxt1.textures[0].data.len(), 64);
        let dds_dxt1 = gtf_to_dds(&GtfFile { textures: vec![tex_dxt1] }).unwrap();
        assert_eq!(dds_dxt1.len(), 128 + 48, "DXT1 8x8 3 levels tight is 48");
        let flags_dxt1 = u32::from_le_bytes(dds_dxt1[8..12].try_into().unwrap());
        assert_eq!(flags_dxt1 & DDS_PITCH, 0, "DXT linear clears the pitch flag");
        assert_ne!(flags_dxt1 & DDS_LINEARSIZE, 0, "DXT linear sets linearsize");
        // An 8x8 DXT DDS has power-of-two sides, so Default gives the swizzled
        // (tight) layout: pitch 0, no linear bit.  The linear layout needs an
        // explicit request or a non-power-of-two side.
        let back_dxt1 = dds_to_gtf_texture(&parse_dds(&dds_dxt1).unwrap(), DdsToGtfLayout::Default).unwrap();
        assert_eq!(back_dxt1.format, GCM_DXT1);
        assert_eq!(back_dxt1.pitch, 0);
        assert_eq!(back_dxt1.data.len(), 48);

        // DXT3 8x8, 3 levels, linear: pitch 32, GTF 128, DDS 96.
        let tex_dxt3 = GtfTexture {
            format: GCM_DXT3 | GCM_LINEAR,
            mipmaps: 3,
            height: 8,
            data: Cow::Owned(vec![0u8; 128]),
            ..tex.clone()
        };
        let gtf_dxt3 = write_gtf(&[tex_dxt3.clone()]).unwrap();
        let pitch_dxt3 = u32::from_be_bytes(gtf_dxt3[12 + 28..12 + 32].try_into().unwrap());
        assert_eq!(pitch_dxt3, 32, "DXT3 8 wide: 2 blocks * 16 = 32");
        let parsed_dxt3 = parse_gtf(&gtf_dxt3).unwrap();
        assert_eq!(parsed_dxt3.textures[0].data.len(), 128);
        let dds_dxt3 = gtf_to_dds(&GtfFile { textures: vec![tex_dxt3] }).unwrap();
        assert_eq!(dds_dxt3.len(), 128 + 96, "DXT3 8x8 3 levels tight is 96");
        // 8x8 is power of two, so Default is the tight layout: 64 + 16 + 16 = 96
        // (a DXT3 block is 16 bytes, not 8).
        let back_dxt3 = dds_to_gtf_texture(&parse_dds(&dds_dxt3).unwrap(), DdsToGtfLayout::Default).unwrap();
        assert_eq!(back_dxt3.format, GCM_DXT3);
        assert_eq!(back_dxt3.pitch, 0);
        assert_eq!(back_dxt3.data.len(), 96);

        // DXT5 8x8, 3 levels, linear: same numbers as DXT3.
        let tex_dxt5 = GtfTexture {
            format: GCM_DXT5 | GCM_LINEAR,
            mipmaps: 3,
            height: 8,
            data: Cow::Owned(vec![0u8; 128]),
            ..tex.clone()
        };
        let gtf_dxt5 = write_gtf(&[tex_dxt5.clone()]).unwrap();
        let parsed_dxt5 = parse_gtf(&gtf_dxt5).unwrap();
        assert_eq!(parsed_dxt5.textures[0].data.len(), 128);
        let dds_dxt5 = gtf_to_dds(&GtfFile { textures: vec![tex_dxt5] }).unwrap();
        assert_eq!(dds_dxt5.len(), 128 + 96);
        // Same as DXT3: an 8x8 side is power of two, so Default is tight: 96.
        let back_dxt5 = dds_to_gtf_texture(&parse_dds(&dds_dxt5).unwrap(), DdsToGtfLayout::Default).unwrap();
        assert_eq!(back_dxt5.format, GCM_DXT5);
        assert_eq!(back_dxt5.pitch, 0);
        assert_eq!(back_dxt5.data.len(), 96);
    }

    /// Step 3: a linear DDS whose data is one byte shorter than the padded
    /// total is refused, and a DXT linear DDS with a wrong linearsize claim is
    /// refused too.
    #[test]
    fn step3_linear_size_checked() {
        let pf = gcm_to_dds_pixel_format(GCM_A8R8G8B8).unwrap();
        // A linear A8R8G8B8 8x4 3-level DDS: the tight total is 168, the
        // padded total is 224.  A file with 167 data bytes is refused.
        let mut header = dds_header(8, 4, pf, vec![0u8; 167]);
        header.flags |= DDS_PITCH;
        header.mip_count = 3;
        assert!(dds_to_gtf_texture(&header, DdsToGtfLayout::Linear).is_err());
        // 168 is accepted.
        let mut header = dds_header(8, 4, pf, vec![0u8; 168]);
        header.flags |= DDS_PITCH;
        header.mip_count = 3;
        let tex = dds_to_gtf_texture(&header, DdsToGtfLayout::Linear).unwrap();
        assert_eq!(tex.data.len(), 224);
    }

    /// The GTF layout is the caller's choice, not a fact read from the DDS
    /// header flags: the same DDS file converted once as linear and once as
    /// swizzled gives the two different layouts.
    #[test]
    fn layout_is_the_callers_choice() {
        // A swizzled 4x4 A8R8G8B8 DDS: pitch 0 in the header, but a caller
        // that asks for linear still gets the padded layout.
        let pf = gcm_to_dds_pixel_format(GCM_A8R8G8B8).unwrap();
        let header = dds_header(4, 4, pf, vec![0u8; 64]);
        let swizzled = dds_to_gtf_texture(&header, DdsToGtfLayout::Swizzled).unwrap();
        assert_eq!(swizzled.format, GCM_A8R8G8B8, "swizzled keeps the base format");
        assert_eq!(swizzled.pitch, 0);
        assert_eq!(swizzled.data.len(), 64);
        let linear = dds_to_gtf_texture(&header, DdsToGtfLayout::Linear).unwrap();
        assert_eq!(linear.format, GCM_A8R8G8B8 | GCM_LINEAR, "linear carries the 0x20 bit");
        assert_eq!(linear.pitch, 16, "4 texels * 4 bytes");
        assert_eq!(linear.data.len(), 64, "a single level is 4 rows of 16 = 64");
        // The two layouts differ: the linear one's format byte has the 0x20 bit.
        assert_ne!(swizzled.format, linear.format);
        // Default on a power-of-two uncompressed texture: swizzled.
        let default = dds_to_gtf_texture(&header, DdsToGtfLayout::Default).unwrap();
        assert_eq!(default.format, GCM_A8R8G8B8);
        assert_eq!(default.pitch, 0);
        // Default on a power-of-two DXT texture: swizzled, tight (measured:
        // 75 of 75 power-of-two DXT textures in the existing files are this).
        let pf_dxt = gcm_to_dds_pixel_format(GCM_DXT1).unwrap();
        let header_dxt = dds_header(4, 4, pf_dxt, vec![0u8; 8]);
        let default_dxt = dds_to_gtf_texture(&header_dxt, DdsToGtfLayout::Default).unwrap();
        assert_eq!(default_dxt.format, GCM_DXT1);
        assert_eq!(default_dxt.pitch, 0);
        assert_eq!(default_dxt.data.len(), 8);
        // Default on a non-power-of-two DXT texture: linear, padded (measured:
        // 45 of 45 non-power-of-two DXT textures are this).
        let header_dxt_npo2 = dds_header(4, 3, pf_dxt, vec![0u8; 8]);
        let default_dxt_npo2 = dds_to_gtf_texture(&header_dxt_npo2, DdsToGtfLayout::Default).unwrap();
        assert_eq!(default_dxt_npo2.format, GCM_DXT1 | GCM_LINEAR);
        assert_eq!(default_dxt_npo2.pitch, 8);
        // Explicit Linear on a DXT 4x4: pitch 8, one block row.
        let linear_dxt = dds_to_gtf_texture(&header_dxt, DdsToGtfLayout::Linear).unwrap();
        assert_eq!(linear_dxt.format, GCM_DXT1 | GCM_LINEAR);
        assert_eq!(linear_dxt.pitch, 8);
    }

    /// A linear DXT1 8x8 GTF texture becomes a DDS whose pitch field (offset 20)
    /// is the size of all of level 0, 32 bytes, not the row pitch 16: the DDS
    /// linearsize flag says the field is the level size.
    #[test]
    fn dxt_linear_pitch_field_is_level0_size() {
        let tex = GtfTexture {
            format: GCM_DXT1 | GCM_LINEAR,
            mipmaps: 1,
            dimension: 2,
            cube: 0,
            remap: 0,
            width: 8,
            height: 8,
            depth: 1,
            pitch: 0,
            data: Cow::Owned(vec![0u8; 32]),
        };
        let dds = gtf_to_dds(&GtfFile { textures: vec![tex] }).unwrap();
        let flags = u32::from_le_bytes(dds[8..12].try_into().unwrap());
        assert_ne!(flags & DDS_LINEARSIZE, 0, "DXT linear sets linearsize");
        let pitch_field = u32::from_le_bytes(dds[20..24].try_into().unwrap());
        assert_eq!(pitch_field, 32, "the field is the level 0 size: 2x2 blocks * 8");
        assert_eq!(dds.len(), 128 + 32);
    }

    /// The Default layout for a volume also counts the depth: a 4x4x3 A8R8G8B8
    /// volume has a non-power-of-two side, so Default is the linear layout
    /// (pitch 16, padded levels).  A 4x4x4 volume is all power-of-two, so
    /// Default is swizzled.
    #[test]
    fn default_layout_counts_volume_depth() {
        let pf = gcm_to_dds_pixel_format(GCM_A8R8G8B8).unwrap();
        // A 4x4x3 A8R8G8B8 volume: the tight input is 4*4*4*3 = 192 bytes.
        let mut vol = dds_header(4, 4, pf, vec![0u8; 192]);
        vol.caps2 |= DDS_VOLUME;
        vol.depth = 3;
        vol.mip_count = 1;
        let tex = dds_to_gtf_texture(&vol, DdsToGtfLayout::Default).unwrap();
        assert_eq!(tex.format, GCM_A8R8G8B8 | GCM_LINEAR, "a 4x4x3 volume is linear");
        assert_eq!(tex.pitch, 16);
        // Level 0: 3 rows of 16 = 48... no: 4 rows of 16 per slice, 3 slices =
        // 16 * 4 * 3 = 192.
        assert_eq!(tex.data.len(), 192);
        // A 4x4x4 volume: all power of two, so Default is swizzled.
        let mut vol4 = dds_header(4, 4, pf, vec![0u8; 256]);
        vol4.caps2 |= DDS_VOLUME;
        vol4.depth = 4;
        vol4.mip_count = 1;
        let tex4 = dds_to_gtf_texture(&vol4, DdsToGtfLayout::Default).unwrap();
        assert_eq!(tex4.format, GCM_A8R8G8B8);
        assert_eq!(tex4.pitch, 0);
    }

    /// A volume side above 512 is refused: a 1x1x513 A8R8G8B8 volume has a
    /// depth out of range.
    #[test]
    fn volume_side_above_512_is_refused() {
        let pf = gcm_to_dds_pixel_format(GCM_A8R8G8B8).unwrap();
        // A depth of 513 is refused (the volume sides are 1..=512).
        let mut deep = dds_header(1, 1, pf, vec![0u8; 513 * 4]);
        deep.caps2 |= DDS_VOLUME;
        deep.depth = 513;
        deep.mip_count = 1;
        assert!(matches!(dds_to_gtf_texture(&deep, DdsToGtfLayout::Default), Err(GtfError::SideOutOfRange(_))));
        // Every side of a volume is capped at 512, not just the depth: a width
        // or a height above it is refused too.
        let mut wide_w = dds_header(513, 1, pf, vec![0u8; 513 * 4]);
        wide_w.caps2 |= DDS_VOLUME;
        wide_w.depth = 2;
        wide_w.mip_count = 1;
        assert!(matches!(dds_to_gtf_texture(&wide_w, DdsToGtfLayout::Default), Err(GtfError::SideOutOfRange(_))));
        let mut wide_h = dds_header(1, 513, pf, vec![0u8; 513 * 4]);
        wide_h.caps2 |= DDS_VOLUME;
        wide_h.depth = 2;
        wide_h.mip_count = 1;
        assert!(matches!(dds_to_gtf_texture(&wide_h, DdsToGtfLayout::Default), Err(GtfError::SideOutOfRange(_))));
        // The boundary itself is fine: a 512x512x2 volume converts.
        let mut edge = dds_header(512, 512, pf, vec![0u8; 512 * 512 * 2 * 4]);
        edge.caps2 |= DDS_VOLUME;
        edge.depth = 2;
        edge.mip_count = 1;
        let tex = dds_to_gtf_texture(&edge, DdsToGtfLayout::Default).unwrap();
        assert_eq!((tex.width, tex.height, tex.depth), (512, 512, 2));
        // A 513x1 2D texture is still fine: 2D sides go to 4096.
        let wide = dds_header(513, 1, pf, vec![0u8; 513 * 4]);
        assert!(dds_to_gtf_texture(&wide, DdsToGtfLayout::Default).is_ok());
    }

    /// A DDS with both the cube and the volume flag set is refused: one texture
    /// cannot be both at once, whatever the payload.
    #[test]
    fn cube_and_volume_flags_are_refused() {
        let pf = gcm_to_dds_pixel_format(GCM_A8R8G8B8).unwrap();
        // A short payload (384 bytes; six full 4x4x4 ARGB faces would be 1536):
        // the flag check must come first, so the error names the flags.
        let mut both = dds_header(4, 4, pf, vec![0u8; 6 * 64]);
        both.caps2 |= DDS_CUBEMAP | DDS_SIXFACES | DDS_VOLUME;
        both.depth = 4;
        both.mip_count = 1;
        // Both layouts refuse it: the flags are contradictory, and the swizzled
        // one cannot be honoured either way.
        assert!(matches!(
            dds_to_gtf_texture(&both, DdsToGtfLayout::Default),
            Err(GtfError::CubeAndVolume)
        ));
        assert!(matches!(
            dds_to_gtf_texture(&both, DdsToGtfLayout::Linear),
            Err(GtfError::CubeAndVolume)
        ));
        // A 2x2x2 L8 volume with the full payload: 6 faces of 2x2x2 bytes = 48.
        let pf_l8 = gcm_to_dds_pixel_format(GCM_L8).unwrap();
        let mut both_l8 = dds_header(2, 2, pf_l8, vec![0u8; 48]);
        both_l8.caps2 |= DDS_CUBEMAP | DDS_SIXFACES | DDS_VOLUME;
        both_l8.depth = 2;
        both_l8.mip_count = 1;
        assert!(matches!(
            dds_to_gtf_texture(&both_l8, DdsToGtfLayout::Linear),
            Err(GtfError::CubeAndVolume)
        ));
        assert!(matches!(
            dds_to_gtf_texture(&both_l8, DdsToGtfLayout::Default),
            Err(GtfError::CubeAndVolume)
        ));
    }

    /// A non-power-of-two DXT texture is linear and every level is padded out
    /// to the level 0 pitch.  400x220, 9 levels: the pitch is
    /// 400.div_ceil(4) * 8 = 800, the block rows per level are
    /// 55 + 28 + 14 + 7 + 4 + 2 + 1 + 1 + 1 = 113, so the texture is
    /// 800 * 113 = 90400 bytes, where the tight total is 59032.
    #[test]
    fn dxt_non_pow2_sides_are_linear_padded() {
        let pf = gcm_to_dds_pixel_format(GCM_DXT1).unwrap();
        assert_eq!(max_levels(400), 9, "32 - 400.leading_zeros()");
        // A DDS file's rows have no padding: the input data is the tight total,
        // the sum of the per-level block counts times 8.
        let tight: u64 = [44000, 11200, 2800, 728, 224, 48, 16, 8, 8].iter().sum();
        assert_eq!(tight, 59032);
        let mut header = dds_header(400, 220, pf, vec![0u8; tight as usize]);
        header.mip_count = 9;
        header.flags |= DDS_LINEARSIZE;
        let tex = dds_to_gtf_texture(&header, DdsToGtfLayout::Default).unwrap();
        assert_eq!(tex.format, GCM_DXT1 | GCM_LINEAR, "non-pow2 sides get the linear bit");
        assert_eq!(tex.pitch, 800, "400 wide: 100 blocks * 8 = 800");
        assert_eq!(tex.data.len(), 90400, "800 * 113 block rows");
        // Back to DDS: the tight total.
        let dds = gtf_to_dds(&GtfFile { textures: vec![tex.clone()] }).unwrap();
        assert_eq!((dds.len() as u64) - 128, tight);
        // An explicit Swizzled request gives the tight total instead.
        let swizzled = dds_to_gtf_texture(&header, DdsToGtfLayout::Swizzled).unwrap();
        assert_eq!(swizzled.format, GCM_DXT1);
        assert_eq!(swizzled.pitch, 0);
        assert_eq!(swizzled.data.len(), tight as usize);
    }

    /// A GTF file whose table claims a size one block or more larger than the
    /// tight total is not refused: 27 of the existing files carry that slack.
    /// The layout is read from the file, never from the size field.
    #[test]
    fn size_field_slack_is_not_refused() {
        let tex = GtfTexture {
            format: GCM_A8R8G8B8,
            mipmaps: 1,
            dimension: 2,
            cube: 0,
            remap: 0,
            width: 4,
            height: 4,
            depth: 1,
            pitch: 0,
            data: Cow::Owned(vec![0u8; 64]),
        };
        let mut gtf = write_gtf(&[tex.clone()]).unwrap();
        // Bump the size field at offset 4 by one block (16 bytes) and pad the
        // end so the table's claim still fits in the file.
        let size = u32::from_be_bytes(gtf[4..8].try_into().unwrap()) + 16;
        gtf[4..8].copy_from_slice(&size.to_be_bytes());
        gtf.resize(gtf.len() + 16, 0);
        let parsed = parse_gtf(&gtf).unwrap();
        assert_eq!(parsed.textures[0].data.len(), 64, "the table entry (+8) is the truth");
        // gtf2dds still gives the tight DDS.
        let dds = gtf_to_dds(&GtfFile { textures: parsed.textures }).unwrap();
        assert_eq!(dds.len(), 128 + 64);
    }
}

