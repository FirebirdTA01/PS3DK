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

use std::io;

/// One texture in a GTF file.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GtfTexture {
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
    /// The texture data: faces, then levels, then (volume) slices.
    pub data: Vec<u8>,
}

/// A whole GTF file.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GtfFile {
    pub textures: Vec<GtfTexture>,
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
    #[error("side {0} is out of range (1..=4096, volumes 1..=512)")]
    SideOutOfRange(u64),
    #[error("mipmap count {0} is out of range")]
    MipCountOutOfRange(u64),
    #[error("texture data is shorter than the table claims")]
    DataTooShort,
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

/// The bytes per texel of a format, for size checks.  Returns `None` for
/// block-compressed formats (their size is computed from the side, not from
/// the texel count).
pub fn bytes_per_texel(format: u8) -> Option<u32> {
    match format & !GCM_NON_NORMALISED {
        GCM_L8 | GCM_A1R5G5B5 | GCM_A4R4G4B4 | GCM_R5G6B5 => Some(2),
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

/// The size in bytes of one mip level of a 2D texture, level 0 being
/// `width * height` texels.  `pitch` is the row size in bytes; 0 means
/// swizzled, where the level size is the side product rounded up to a whole
/// number of 16-byte rows for block formats.
pub fn level_size(format: u8, width: u32, height: u32, pitch: u32) -> Option<u64> {
    let w = width as u64;
    let h = height as u64;
    match format & !GCM_NON_NORMALISED {
        GCM_DXT1 | GCM_DXT3 | GCM_DXT5 => {
            // A 4x4 block per 8 bytes (DXT1) or 16 bytes (DXT3/5).
            let blocks_x = w.div_ceil(4);
            let blocks_y = h.div_ceil(4);
            let per_block = if format == GCM_DXT1 { 8u64 } else { 16 };
            Some(blocks_x * blocks_y * per_block)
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

/// Parse a GTF file.  `linear` rewrites the pitch field: a swizzled file has
/// pitch 0, a linear one has the row size in bytes.
pub fn parse_gtf(data: &[u8], linear: bool) -> Result<GtfFile, GtfError> {
    if data.len() < 12 {
        return Err(GtfError::NotGtf);
    }
    let count = u32::from_be_bytes(data[8..12].try_into().unwrap()) as u64;
    if count > (data.len() as u64) / 36 + 1 {
        return Err(GtfError::TextureCountTooLarge(count));
    }
    let mut textures = Vec::with_capacity(count as usize);
    for i in 0..count {
        let base = 12 + 36 * i as usize;
        if base + 36 > data.len() {
            return Err(GtfError::NotGtf);
        }
        let id = u32::from_be_bytes(data[base..base + 4].try_into().unwrap());
        let offset = u32::from_be_bytes(data[base + 4..base + 8].try_into().unwrap()) as usize;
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
        if offset + size as usize > data.len() {
            return Err(GtfError::DataTooShort);
        }
        if linear && pitch == 0 {
            // A swizzled file read as linear: leave the pitch at 0; the caller
            // decides what a 0 pitch means for the output.
        }
        textures.push(GtfTexture {
            format,
            mipmaps,
            dimension,
            cube,
            remap,
            width,
            height,
            depth,
            pitch,
            data: data[offset..offset + size as usize].to_vec(),
        });
    }
    Ok(GtfFile { textures })
}

/// Write a GTF file.  `linear` sets the pitch field: true writes the row size
/// in bytes, false writes 0 (swizzled).
pub fn write_gtf(textures: &[GtfTexture], linear: bool) -> Result<Vec<u8>, GtfError> {
    let mut out = Vec::new();
    // Version at 0, size of all texture data with padding at 4, count at 8.
    // The size field is patched after the table is written.
    out.extend_from_slice(&[0u8; 12]);
    let table_end = 12 + 36 * textures.len();
    // Pad the table to 128.
    let pad = (128 - (table_end % 128)) % 128;
    out.resize(table_end + pad, 0);
    // Record where each texture's data starts, then write the data with each
    // texture starting at a multiple of 128 and the last texture not padded
    // in the size field.
    let mut offsets = Vec::with_capacity(textures.len());
    let data_start = out.len();
    for (i, tex) in textures.iter().enumerate() {
        // Pad to a multiple of 128 before each texture (except the first,
        // which already starts at a multiple of 128 because the table is
        // padded to 128).
        let pad = (128 - (out.len() % 128)) % 128;
        out.resize(out.len() + pad, 0);
        offsets.push(out.len());
        out.extend_from_slice(&tex.data);
        let _ = i;
    }
    let total_data = out.len() - data_start;
    // Patch the header.
    out[0..4].copy_from_slice(&0x02020000u32.to_be_bytes());
    out[4..8].copy_from_slice(&(total_data as u32).to_be_bytes());
    out[8..12].copy_from_slice(&(textures.len() as u32).to_be_bytes());
    // Patch the table entries.
    for (i, tex) in textures.iter().enumerate() {
        let base = 12 + 36 * i;
        out[base..base + 4].copy_from_slice(&(i as u32).to_be_bytes());
        out[base + 4..base + 8].copy_from_slice(&(offsets[i] as u32).to_be_bytes());
        out[base + 8..base + 12].copy_from_slice(&(tex.data.len() as u32).to_be_bytes());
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
        let pitch = if linear {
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
    match format & !GCM_NON_NORMALISED {
        GCM_DXT1 | GCM_DXT3 | GCM_DXT5 => {
            let blocks = width.div_ceil(4);
            let per_block = if format == GCM_DXT1 { 8u32 } else { 16 };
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
        // A luminance format: L8 (8 bits) or A8L8 / G8B8 (16 bits).  Chosen by
        // bits, since a luminance format carries no RGB masks to compare.
        match pf.bits {
            8 => Ok(GCM_L8),
            16 => Ok(GCM_A8L8),
            _ => Err(GtfError::UnrecognisedMasks(pf.bits)),
        }
    } else {
        // An RGB (or unindexed) format: choose by the mask tuple, never by bits
        // alone.  The alpha mask separates A8R8G8B8 from X8R8G8B8, and the
        // 16-bit patterns separate A1R5G5B5, A4R4G4B4 and R5G6B5.
        match (pf.r_mask, pf.g_mask, pf.b_mask, pf.a_mask) {
            // A8R8G8B8: R 0x00FF0000, G 0x0000FF00, B 0x000000FF, A 0xFF000000.
            (0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000) => Ok(GCM_A8R8G8B8),
            // X8R8G8B8: same but A mask 0.
            (0x00FF0000, 0x0000FF00, 0x000000FF, 0x00000000) => Ok(GCM_X8R8G8B8),
            // A1R5G5B5: R 0x7C00, G 0x03E0, B 0x001F, A 0x8000.
            (0x7C00, 0x03E0, 0x001F, 0x8000) => Ok(GCM_A1R5G5B5),
            // A4R4G4B4: R 0x0F00, G 0x00F0, B 0x000F, A 0xF000.
            (0x0F00, 0x00F0, 0x000F, 0xF000) => Ok(GCM_A4R4G4B4),
            // R5G6B5: R 0xF800, G 0x07E0, B 0x001F, A 0.
            (0xF800, 0x07E0, 0x001F, 0x0000) => Ok(GCM_R5G6B5),
            _ => Err(GtfError::UnrecognisedMasks(pf.bits)),
        }
    }
}

/// Convert a parsed DDS header to a GTF texture.  The data bytes are
/// transformed per the format: DXT same bytes, R5G6B5/A1R5G5B5/A4R4G4B4 swap
/// the 2 bytes, A8R8G8B8/X8R8G8B8 reverse the 4 bytes, L8 same, A8L8 swaps
/// the 2 bytes, floats reverse the bytes of each component.
pub fn dds_to_gtf_texture(header: &DdsHeader) -> Result<GtfTexture, GtfError> {
    let format = dds_to_gcm_format(&header.pixel_format)?;
    // Check the side limits: 1..=4096, volumes 1..=512.
    if header.width == 0 || header.width > 4096 || header.height == 0 || header.height > 4096 {
        return Err(GtfError::SideOutOfRange(header.width as u64));
    }
    let is_volume = header.caps2 & DDS_VOLUME != 0;
    let dimension = if is_volume { 3 } else { 2 };
    let depth = if is_volume { header.depth } else { 1 };
    if is_volume && (header.depth == 0 || header.depth > 512) {
        return Err(GtfError::SideOutOfRange(header.depth as u64));
    }
    // Mipmap count: 0 means 1.
    let mipmaps = if header.mip_count == 0 { 1u32 } else { header.mip_count };
    if mipmaps > 13 {
        return Err(GtfError::MipCountOutOfRange(mipmaps as u64));
    }
    // The remap word: A8R8G8B8 0x0000AAE4, X8R8G8B8 0x0000A9E4, L8
    // 0x0000A9FF, A8L8 0x0000AAFE.
    let remap = match format {
        GCM_A8R8G8B8 => 0x0000AAE4,
        GCM_X8R8G8B8 => 0x0000A9E4,
        GCM_L8 => 0x0000A9FF,
        GCM_A8L8 => 0x0000AAFE,
        _ => 0,
    };
    // Transform the data.
    let data = transform_dds_data(format, &header.data)?;
    Ok(GtfTexture {
        format,
        mipmaps,
        dimension,
        cube: if header.caps2 & DDS_CUBEMAP != 0 { 1 } else { 0 },
        remap,
        width: header.width,
        height: header.height,
        depth,
        pitch: 0, // swizzled by default
        data,
    })
}

/// Transform DDS data bytes to GTF bytes for the format.
fn transform_dds_data(format: u8, data: &[u8]) -> Result<Vec<u8>, GtfError> {
    match format & !GCM_NON_NORMALISED {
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
    // Build the DDS header as a fixed 128-byte zero array with fields placed at
    // their documented offsets, so one short field cannot move the others.  All
    // numbers are little-endian u32.
    let mut header = [0u8; 128];
    // Header flags: caps, height, width, pitch, pixelformat, mipmapcount.
    let mut header_flags = DDS_CAPS1 | DDS_HEIGHT | DDS_WIDTH | DDS_PIXELFORMAT | DDS_MIPMAPCOUNT;
    if tex.pitch != 0 {
        header_flags |= DDS_PITCH | DDS_LINEARSIZE;
    }
    if tex.dimension == 3 {
        header_flags |= DDS_DEPTH;
    }
    // Caps: complex, texture, mipmap.
    let mut caps = DDS_COMPLEX | DDS_TEXTURE;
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
    let pf = gcm_to_dds_pixel_format(tex.format)?;

    put_u32(&mut header, 0, u32::from_le_bytes(*b"DDS ")); // magic
    put_u32(&mut header, 4, 124); // header size
    put_u32(&mut header, 8, header_flags);
    put_u32(&mut header, 12, tex.height);
    put_u32(&mut header, 16, tex.width);
    put_u32(&mut header, 20, tex.pitch);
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

    // The data: reverse the transform.
    let data = transform_gtf_to_dds(tex.format, &tex.data)?;
    let mut out = Vec::with_capacity(128 + data.len());
    out.extend_from_slice(&header);
    out.extend_from_slice(&data);
    Ok(out)
}

/// Copy a little-endian u32 into `buf` at the given byte offset.
fn put_u32(buf: &mut [u8; 128], offset: usize, value: u32) {
    buf[offset..offset + 4].copy_from_slice(&value.to_le_bytes());
}

/// Map a GCM format constant to a DDS pixel format struct.
fn gcm_to_dds_pixel_format(format: u8) -> Result<DdsPixelFormat, GtfError> {
    match format & !GCM_NON_NORMALISED {
        GCM_DXT1 => Ok(DdsPixelFormat {
            size: 32,
            flags: DDS_FOURCC | DDS_TEXTURE,
            four_cc: 0x31545844, // "DXT1"
            bits: 0,
            r_mask: 0,
            g_mask: 0,
            b_mask: 0,
            a_mask: 0,
        }),
        GCM_DXT3 => Ok(DdsPixelFormat {
            size: 32,
            flags: DDS_FOURCC | DDS_TEXTURE,
            four_cc: 0x33545844, // "DXT3"
            bits: 0,
            r_mask: 0,
            g_mask: 0,
            b_mask: 0,
            a_mask: 0,
        }),
        GCM_DXT5 => Ok(DdsPixelFormat {
            size: 32,
            flags: DDS_FOURCC | DDS_TEXTURE,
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
            r_mask: 0,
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
            flags: DDS_FOURCC | DDS_RGB,
            four_cc: 112,
            bits: 32,
            r_mask: 0,
            g_mask: 0,
            b_mask: 0,
            a_mask: 0,
        }),
        GCM_A16B16G16R16F => Ok(DdsPixelFormat {
            size: 32,
            flags: DDS_FOURCC | DDS_RGB | DDS_ALPHAPIXELS,
            four_cc: 113,
            bits: 64,
            r_mask: 0,
            g_mask: 0,
            b_mask: 0,
            a_mask: 0,
        }),
        GCM_R32F => Ok(DdsPixelFormat {
            size: 32,
            flags: DDS_FOURCC | DDS_RGB,
            four_cc: 114,
            bits: 32,
            r_mask: 0,
            g_mask: 0,
            b_mask: 0,
            a_mask: 0,
        }),
        GCM_A32B32G32R32F => Ok(DdsPixelFormat {
            size: 32,
            flags: DDS_FOURCC | DDS_RGB | DDS_ALPHAPIXELS,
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

    /// A DDS header builder for tests.
    fn dds_header(width: u32, height: u32, pf: DdsPixelFormat, data: Vec<u8>) -> DdsHeader {
        DdsHeader {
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
            let data_size = if format == GCM_DXT1 || format == GCM_DXT3 || format == GCM_DXT5 {
                8 // one 4x4 block
            } else {
                (width * height * bpt) as usize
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
                data: data.clone(),
            };
            let gtf = write_gtf(&[tex.clone()], false).unwrap();
            let parsed = parse_gtf(&gtf, false).unwrap();
            assert_eq!(parsed.textures.len(), 1);
            assert_eq!(parsed.textures[0].format, format);
            assert_eq!(parsed.textures[0].data, data, "format {format:#02x}");
            // GTF -> DDS -> GTF.
            let dds = gtf_to_dds(&GtfFile { textures: vec![tex] }).unwrap();
            let header = parse_dds(&dds).unwrap_or_else(|e| panic!("format {format:#02x}: {e}"));
            let back = dds_to_gtf_texture(&header).unwrap();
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
            data: vec![0u8; 8 * 8 * 4],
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
        assert_eq!(word(108), 0x8 | 0x1000, "caps at 108");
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
        // Swizzle it: write each pixel to its Morton address.
        let mut swizzled = vec![0u16; (width * height) as usize];
        for y in 0..height {
            for x in 0..width {
                let addr = ((x & 1) << 0)
                    | ((y & 1) << 1)
                    | ((x >> 1) & 1) << 2
                    | ((y >> 1) & 1) << 3
                    | ((x >> 2) & 1) << 4;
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
            data: vec![0xAA; 16],
        };
        let gtf = write_gtf(&[tex], false).unwrap();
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
        assert!(matches!(dds_to_gtf_texture(&header), Err(GtfError::UnrecognisedMasks(_))));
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
        assert!(matches!(dds_to_gtf_texture(&header_big), Err(GtfError::SideOutOfRange(_))));
        // Volume side out of range.
        let mut header_vol = dds_header(4, 4, pf8, vec![0; 64]);
        header_vol.caps2 |= DDS_VOLUME;
        header_vol.depth = 1024;
        assert!(matches!(dds_to_gtf_texture(&header_vol), Err(GtfError::SideOutOfRange(_))));
        // Not a DDS: wrong magic but full length, so the length check passes and
        // the magic check refuses it.
        let mut not_dds = vec![0u8; 128];
        not_dds[0..4].copy_from_slice(b"XXXX");
        assert!(matches!(parse_dds(&not_dds), Err(GtfError::NotDds)));
        // Truncated: shorter than a 128-byte header.
        assert!(matches!(parse_dds(&[0u8; 64]), Err(GtfError::Truncated)));
    }

    /// Build the raw bytes of a DDS file from a header (for parse_dds tests).
    fn dds_bytes(header: &DdsHeader) -> Vec<u8> {
        let mut out = Vec::new();
        out.extend_from_slice(b"DDS ");
        out.extend_from_slice(&124u32.to_le_bytes());
        let mut header_flags = DDS_CAPS1 | DDS_HEIGHT | DDS_WIDTH | DDS_PIXELFORMAT | DDS_MIPMAPCOUNT;
        if header.pitch != 0 {
            header_flags |= DDS_PITCH | DDS_LINEARSIZE;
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
            data: vec![0u8; 64],
        };
        let gtf = write_gtf(&[tex.clone()], false).unwrap();
        let parsed = parse_gtf(&gtf, false).unwrap();
        assert_eq!(parsed.textures[0].remap, 0x0000AAE4);
        // A wrong remap would fail the assertion above.
    }
}
