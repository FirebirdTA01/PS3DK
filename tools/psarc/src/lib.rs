//! PSARC archives: the container the PS3 filesystem uses for game data.
//!
//! Public format description, checked against archives made from own test
//! files. All integers are big-endian.
//!
//! ```text
//! 0x000  header, 32 bytes
//!        0x00 u32  magic "PSAR" (0x50534152)
//!        0x04 u16  version major (1), u16 version minor (4)
//!        0x08 u32  compression method: "zlib" (0x7a6c6962) or lzma
//!        0x0c u32  table size: header + entries + block list
//!        0x10 u32  entry size (30)
//!        0x14 u32  number of entries (the name list is entry 0)
//!        0x18 u32  block size (the size of each decompressed block)
//!        0x1c u32  flags: bit 0 ignore case, bit 1 absolute paths
//! 0x020  entries, 30 bytes each, in archive order
//!        0x00 [16] MD5 of the whole stored name (no end mark); upper case when
//!                 ignore case; the leading "/" is part of the MD5 when paths are
//!                 absolute; 16 zero bytes for entry 0 (the name list)
//!        0x10 u32  index of the entry's first block in the block list
//!        0x14 40-bit original size (the file's size in bytes)
//!        0x1a 40-bit start offset (where the entry's data begins)
//! ...    the block list: one number per block, 2 bytes each for a block size up
//!                 to 65536, 3 bytes each for 131072. A number of 0 means a full
//!                 block stored plain when the size does not fit in the field; an
//!                 empty file owns one number, 0, meaning nothing. A block that
//!                 does not get shorter is stored plain; the reader knows it
//!                 because the stored length equals the expected length.
//! ...    entry 0: the name list, names joined by one line feed, none after the
//!                 last; name number i belongs to entry i+1. Compressed only if
//!                 that is shorter.
//! ...    the entries' data, each a sequence of blocks; a compressed block is an
//!                 ordinary zlib stream at level 9.
//! ```
//!
//! This tool writes zlib only. It reads zlib and plain (stored) blocks. An
//! archive whose method is lzma is refused with a clear message.

use std::io::{Read, Write};
use std::path::{Component, Path, PathBuf};

use md5::{Digest, Md5};
use thiserror::Error;

pub const MAGIC: u32 = 0x5053_4152;
pub const HEADER_SIZE: usize = 32;
pub const ENTRY_SIZE: usize = 30;
pub const DEFAULT_BLOCK_SIZE: u32 = 65536;
pub const METHOD_ZLIB: u32 = 0x7a6c_6962;

#[derive(Debug, Error, PartialEq, Eq)]
pub enum PsarcError {
    #[error("not a PSARC archive")]
    NotPsarc,
    #[error("unsupported compression method {0:#010x}; this tool writes and reads zlib only, lzma is refused")]
    UnsupportedMethod(u32),
    #[error("entry size {0} is not {ENTRY_SIZE}")]
    BadEntrySize(u32),
    #[error("block size {0} is not supported: the block-list field width is only settled up to 2 MiB")]
    BadBlockSize(u32),
    #[error("unknown flag bits {0:#010x}; only bits 0 and 1 are known")]
    BadFlags(u32),
    #[error("the archive is truncated or its table is inconsistent")]
    Truncated,
    #[error("entry {0} lies beyond the end of the archive")]
    EntryBeyondEnd(usize),
    #[error("name {0:?} is not safe to extract: it climbs out of the target folder")]
    UnsafeName(String),
    #[error("the stored length of block {0} does not match its expected length")]
    BlockLengthMismatch(usize),
    #[error("the MD5 of the name of entry {0} ({1:?}) does not fit the name")]
    NameMd5Mismatch(usize, String),
    #[error("an empty name is not allowed")]
    EmptyName,
    #[error("two entries share the name {0:?}")]
    DuplicateName(String),
    #[error("the name list holds {0} names but the archive has {1} entries")]
    NameCountMismatch(usize, usize),
    #[error("{0} already exists; pass --force to overwrite")]
    Exists(String),
    #[error("{0} is a link; extraction refuses links, even with --force")]
    IsLink(String),
}

/// A decoded table-of-contents entry.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Entry {
    /// The stored name, with "/" separators. Empty for entry 0 (the name list).
    pub name: String,
    /// The MD5 of the whole stored name, as stored in the table.
    pub md5: [u8; 16],
    /// The file's size in bytes.
    pub size: u64,
    /// Index of the entry's first block in the block list.
    pub block_start: u32,
    /// Where the entry's data begins in the archive.
    pub offset: u64,
}

/// Archive-level settings for [`create`].
#[derive(Debug, Clone)]
pub struct CreateOptions {
    /// Store every block plain (no zlib).
    pub no_compress: bool,
    /// The decompressed block size.
    pub block_size: u32,
    /// Strip this leading path component from every stored name.
    pub strip: Option<String>,
    /// Store absolute paths (a leading "/" in every name) and set flag bit 1.
    pub absolute: bool,
    /// Compare names without case: store the MD5 of the upper-case name and set
    /// flag bit 0. The name list keeps the original spelling.
    pub ignore_case: bool,
}

impl Default for CreateOptions {
    fn default() -> Self {
        CreateOptions {
            no_compress: false,
            block_size: DEFAULT_BLOCK_SIZE,
            strip: None,
            absolute: false,
            ignore_case: false,
        }
    }
}

fn md5_name(name: &str, ignore_case: bool) -> [u8; 16] {
    let mut hasher = Md5::new();
    if ignore_case {
        hasher.update(name.to_uppercase().as_bytes());
    } else {
        hasher.update(name.as_bytes());
    }
    let sum = hasher.finalize();
    let mut out = [0u8; 16];
    out.copy_from_slice(&sum);
    out
}

/// Whether an entry's stored MD5 matches the MD5 of its name. Entry 0 (the name
/// list) always matches: its MD5 field is 16 zero bytes and its name is empty,
/// whose MD5 is not zero, so the check is skipped for it.
pub fn name_md5_matches(arc: &Archive, index: usize) -> bool {
    if index == 0 {
        return true;
    }
    let e = &arc.entries[index];
    let expected = md5_name(&e.name, arc.ignore_case());
    e.md5 == expected
}

fn put_u16(out: &mut Vec<u8>, v: u16) {
    out.extend_from_slice(&v.to_be_bytes());
}

fn put_u32(out: &mut Vec<u8>, v: u32) {
    out.extend_from_slice(&v.to_be_bytes());
}

/// Write a 40-bit value as the low 5 bytes, big-endian.
fn put_u40(out: &mut Vec<u8>, v: u64) {
    out.push((v >> 32) as u8);
    out.extend_from_slice(&(v as u32).to_be_bytes());
}

fn get_u32(b: &[u8], off: usize) -> u32 {
    u32::from_be_bytes(b[off..off + 4].try_into().unwrap())
}

fn get_u40(b: &[u8], off: usize) -> u64 {
    ((b[off] as u64) << 32) | (get_u32(b, off + 1) as u64)
}

/// Compress `data` with zlib at level 9. Returns `None` if the result is not
/// shorter than the input, so the caller stores it plain.
fn zlib_compress(data: &[u8]) -> Option<Vec<u8>> {
    let mut enc = flate2::write::ZlibEncoder::new(Vec::new(), flate2::Compression::best());
    enc.write_all(data).ok()?;
    let out = enc.finish().ok()?;
    if out.len() < data.len() {
        Some(out)
    } else {
        None
    }
}

/// Decompress a zlib stream, refusing a result whose length is not `expected`.
fn zlib_decompress(data: &[u8], expected: usize) -> Result<Vec<u8>, PsarcError> {
    let mut dec = flate2::read::ZlibDecoder::new(data);
    let mut out = Vec::new();
    dec.by_ref()
        .take(expected as u64 + 1)
        .read_to_end(&mut out)
        .map_err(|_| PsarcError::Truncated)?;
    if out.len() != expected {
        return Err(PsarcError::Truncated);
    }
    Ok(out)
}

/// The block-list field width a block size needs: 2 bytes hold up to 65536, 3
/// bytes up to 131072. Above 2 MiB the width is an assumption, so it is refused.
fn block_field_width(block_size: u32) -> Result<usize, PsarcError> {
    if block_size == 0 || block_size > 0x20_0000 {
        Err(PsarcError::BadBlockSize(block_size))
    } else if block_size <= 0x1_0000 {
        Ok(2)
    } else {
        Ok(3)
    }
}

fn push_block_number(out: &mut Vec<u8>, v: u32, width: usize) {
    match width {
        2 => out.extend_from_slice(&(v as u16).to_be_bytes()),
        _ => {
            out.push((v >> 16) as u8);
            out.extend_from_slice(&(v as u16).to_be_bytes());
        }
    }
}

fn read_block_number(b: &[u8], off: usize, width: usize) -> u32 {
    match width {
        2 => u16::from_be_bytes([b[off], b[off + 1]]) as u32,
        _ => ((b[off] as u32) << 16) | ((b[off + 1] as u32) << 8) | b[off + 2] as u32,
    }
}

/// The stored length of each block of `data`: the compressed length when zlib
/// makes it shorter, else the plain length. An empty file owns one number, 0.
fn block_stored_lengths(data: &[u8], block_size: u32, no_compress: bool) -> Vec<u32> {
    if data.is_empty() {
        return vec![0];
    }
    let bs = block_size as usize;
    let mut out = Vec::new();
    let mut off = 0;
    while off < data.len() {
        let end = (off + bs).min(data.len());
        let block = &data[off..end];
        let stored = if no_compress {
            block.len() as u32
        } else {
            zlib_compress(block).map_or(block.len() as u32, |c| c.len() as u32)
        };
        out.push(stored);
        off = end;
    }
    out
}

/// A file to add to an archive.
#[derive(Debug, Clone)]
pub struct InputFile {
    /// The stored name, with "/" separators, no leading "/" unless absolute.
    pub name: String,
    /// The file's bytes.
    pub data: Vec<u8>,
}

/// Build a PSARC archive from `files`, in the order given. The result is
/// repeatable: the same input gives the same bytes. Entry order is the order
/// given; the caller sorts a folder's files by name.
pub fn create(files: &[InputFile], opts: &CreateOptions) -> Result<Vec<u8>, PsarcError> {
    let width = block_field_width(opts.block_size)?;

    // The stored name of each file, after stripping and the absolute rule.
    let names: Vec<String> = files.iter().map(|f| stored_name(&f.name, opts)).collect();
    check_unique_names(&names, opts.ignore_case)?;

    // The name list: names joined by one line feed, none after the last. It is
    // entry 0's data, cut into blocks like every file, so a long list of many
    // files is stored in as many blocks as it needs.
    let name_list = names.join("\n").into_bytes();
    let name_list_blocks = block_stored_lengths(&name_list, opts.block_size, opts.no_compress);

    // Each file's block stored lengths.
    let block_lists: Vec<Vec<u32>> = files
        .iter()
        .map(|f| block_stored_lengths(&f.data, opts.block_size, opts.no_compress))
        .collect();
    // The block list holds the name list's numbers, then each file's numbers.
    let block_list_bytes: usize =
        (name_list_blocks.len() + block_lists.iter().map(|bl| bl.len()).sum::<usize>()) * width;

    // Layout: header, entries (the name list plus the files), block list, name
    // list, file data. The entry count includes the name list, so it is n+1.
    let n = files.len();
    let table_size = HEADER_SIZE as u32 + (n as u32 + 1) * ENTRY_SIZE as u32 + block_list_bytes as u32;
    let name_list_off = HEADER_SIZE + (n + 1) * ENTRY_SIZE + block_list_bytes;

    // Each entry's offset and the block-list index where its blocks begin.
    let mut offsets = Vec::with_capacity(n + 1);
    let mut block_starts = Vec::with_capacity(n + 1);
    // Entry 0 (the name list) owns the first block-list numbers.
    let mut running = name_list_blocks.len();
    block_starts.push(0);
    offsets.push(name_list_off as u64);
    // File data follows the name list's stored blocks, in order.
    let mut cursor = name_list_off;
    for &v in &name_list_blocks {
        cursor += v as usize;
    }
    for bl in &block_lists {
        block_starts.push(running as u32);
        running += bl.len();
        offsets.push(cursor as u64);
        for &v in bl {
            cursor += v as usize;
        }
    }

    // Assemble.
    let mut out = Vec::new();
    // Header.
    put_u32(&mut out, MAGIC);
    put_u16(&mut out, 1);
    put_u16(&mut out, 4);
    put_u32(&mut out, METHOD_ZLIB);
    put_u32(&mut out, table_size);
    put_u32(&mut out, ENTRY_SIZE as u32);
    put_u32(&mut out, (n + 1) as u32); // entries: the name list plus the files
    put_u32(&mut out, opts.block_size);
    let mut flags = 0u32;
    if opts.ignore_case {
        flags |= 1;
    }
    if opts.absolute {
        flags |= 2;
    }
    put_u32(&mut out, flags);

    // Entry 0: the name list. MD5 of 16 zero bytes.
    write_entry(&mut out, &[0u8; 16], 0, name_list.len() as u64, name_list_off as u64);
    // The files.
    for (i, f) in files.iter().enumerate() {
        let md5 = md5_name(&names[i], opts.ignore_case);
        write_entry(&mut out, &md5, block_starts[i + 1], f.data.len() as u64, offsets[i + 1]);
    }

    // Block list: entry 0's numbers, then each file's.
    for &v in &name_list_blocks {
        push_block_number(&mut out, v, width);
    }
    for bl in &block_lists {
        for &v in bl {
            push_block_number(&mut out, v, width);
        }
    }

    // Name list (entry 0's data), in blocks.
    append_blocks(&mut out, &name_list, &name_list_blocks, opts);

    // File data, in order.
    for f in files {
        append_blocks(&mut out, &f.data, &block_stored_lengths(&f.data, opts.block_size, opts.no_compress), opts);
    }

    Ok(out)
}

/// Refuse two entries with the same stored name (also equal after upper case
/// with --ignore-case) and an empty name.
fn check_unique_names(names: &[String], ignore_case: bool) -> Result<(), PsarcError> {
    let mut seen = std::collections::HashSet::new();
    for name in names {
        if name.is_empty() {
            return Err(PsarcError::EmptyName);
        }
        let key = if ignore_case { name.to_uppercase() } else { name.clone() };
        if !seen.insert(key) {
            return Err(PsarcError::DuplicateName(name.clone()));
        }
    }
    Ok(())
}

fn stored_name(name: &str, opts: &CreateOptions) -> String {
    let mut name = name.replace('\\', "/");
    // A ".." component in a given path is an error, not silently dropped.
    if Path::new(&name).components().any(|c| c == Component::ParentDir) {
        return String::new();
    }
    if let Some(strip) = &opts.strip {
        // Whole folders only, with case respected: "art" is not in "artist/a".
        let prefix = strip.replace('\\', "/");
        if let Some(rest) = name.strip_prefix(prefix.trim_end_matches('/')) {
            if rest.starts_with('/') {
                name = rest.trim_start_matches('/').to_string();
            }
        }
    }
    let mut clean = PathBuf::new();
    for c in Path::new(&name).components() {
        if let Component::Normal(s) = c {
            clean.push(s);
        }
    }
    let mut stored = clean.to_string_lossy().replace('\\', "/");
    if opts.absolute {
        stored = format!("/{stored}");
    }
    stored
}

fn write_entry(out: &mut Vec<u8>, md5: &[u8; 16], block_start: u32, size: u64, offset: u64) {
    out.extend_from_slice(md5);
    put_u32(out, block_start);
    put_u40(out, size);
    put_u40(out, offset);
}

fn append_blocks(out: &mut Vec<u8>, data: &[u8], stored: &[u32], opts: &CreateOptions) {
    if data.is_empty() {
        return;
    }
    let bs = opts.block_size as usize;
    let mut off = 0;
    let mut idx = 0;
    while off < data.len() {
        let end = (off + bs).min(data.len());
        let block = &data[off..end];
        let s = stored.get(idx).copied().unwrap_or(block.len() as u32) as usize;
        if opts.no_compress || s == block.len() {
            out.extend_from_slice(block);
        } else {
            match zlib_compress(block) {
                Some(c) => out.extend_from_slice(&c),
                None => out.extend_from_slice(block),
            }
        }
        off = end;
        idx += 1;
    }
}

/// A decoded archive.
#[derive(Debug, Clone)]
pub struct Archive {
    pub version_major: u16,
    pub version_minor: u16,
    pub method: u32,
    pub table_size: u32,
    pub entry_size: u32,
    pub num_entries: u32,
    pub block_size: u32,
    pub flags: u32,
    pub entries: Vec<Entry>,
    bytes: Vec<u8>,
    block_list: Vec<u32>,
}

impl Archive {
    /// Whether the archive stores absolute paths (flag bit 1).
    pub fn absolute(&self) -> bool {
        self.flags & 2 != 0
    }
    /// Whether the archive ignores case (flag bit 0).
    pub fn ignore_case(&self) -> bool {
        self.flags & 1 != 0
    }
}

/// Parse an archive's header and table of contents. An archive whose method is
/// lzma is refused.
pub fn parse(bytes: &[u8]) -> Result<Archive, PsarcError> {
    if bytes.len() < HEADER_SIZE {
        return Err(PsarcError::NotPsarc);
    }
    if get_u32(bytes, 0) != MAGIC {
        return Err(PsarcError::NotPsarc);
    }
    let version_major = ((get_u32(bytes, 4) >> 16) & 0xffff) as u16;
    let version_minor = (get_u32(bytes, 4) & 0xffff) as u16;
    let method = get_u32(bytes, 8);
    if method != METHOD_ZLIB {
        return Err(PsarcError::UnsupportedMethod(method));
    }
    let entry_size = get_u32(bytes, 16);
    if entry_size as usize != ENTRY_SIZE {
        return Err(PsarcError::BadEntrySize(entry_size));
    }
    let num_entries = get_u32(bytes, 20);
    let block_size = get_u32(bytes, 24);
    let flags = get_u32(bytes, 28);
    let width = block_field_width(block_size)?;
    // Only flag bits 0 and 1 are known; anything else is refused.
    if flags & !3 != 0 {
        return Err(PsarcError::BadFlags(flags));
    }

    let entries_off = HEADER_SIZE;
    let entries_end = entries_off + num_entries as usize * ENTRY_SIZE;
    if entries_end > bytes.len() {
        return Err(PsarcError::Truncated);
    }

    // The table size must fit the file, be at least header plus entries, and its
    // rest (the block list) must be a multiple of the block number width.
    let table_size = get_u32(bytes, 12) as usize;
    if table_size > bytes.len() {
        return Err(PsarcError::Truncated);
    }
    if table_size < entries_end {
        return Err(PsarcError::Truncated);
    }
    if (table_size - entries_end) % width != 0 {
        return Err(PsarcError::Truncated);
    }

    let mut entries = Vec::with_capacity(num_entries as usize);
    for i in 0..num_entries as usize {
        let off = entries_off + i * ENTRY_SIZE;
        let mut md5 = [0u8; 16];
        md5.copy_from_slice(&bytes[off..off + 16]);
        entries.push(Entry {
            name: String::new(),
            md5,
            size: get_u40(bytes, off + 20),
            block_start: get_u32(bytes, off + 16),
            offset: get_u40(bytes, off + 25),
        });
    }

    // Decode the block list, which follows the entries and ends at the table
    // size (the table is header + entries + block list).
    let table_size = get_u32(bytes, 12) as usize;
    let bl_end = table_size.min(bytes.len());
    let mut block_list = Vec::new();
    let mut b = entries_end;
    while b + width <= bl_end {
        block_list.push(read_block_number(bytes, b, width));
        b += width;
    }

    // The name list is entry 0's data, read as blocks like every file. Its
    // logical length is entry 0's size field, checked against the block list.
    if num_entries > 1 {
        let names_bytes = entry_data(&Archive {
            version_major,
            version_minor,
            method,
            table_size: get_u32(bytes, 12),
            entry_size,
            num_entries,
            block_size,
            flags,
            entries: entries.clone(),
            bytes: bytes.to_vec(),
            block_list: block_list.clone(),
        }, 0)?;
        let text = String::from_utf8(names_bytes)
            .map_err(|_| PsarcError::UnsafeName("the name list is not valid UTF-8".into()))?;
        let names: Vec<&str> = text.split('\n').collect();
        // The name list holds one name per entry, none more and none fewer.
        if names.len() != num_entries as usize - 1 {
            return Err(PsarcError::NameCountMismatch(names.len(), num_entries as usize - 1));
        }
        for (i, e) in entries.iter_mut().enumerate().skip(1) {
            e.name = names[i - 1].to_string();
        }
        // Two entries may not share a name (also equal after upper case with
        // the ignore-case flag).
        check_unique_names(
            &entries.iter().skip(1).map(|e| e.name.clone()).collect::<Vec<_>>(),
            flags & 1 != 0,
        )?;
    }

    Ok(Archive {
        version_major,
        version_minor,
        method,
        table_size: get_u32(bytes, 12),
        entry_size,
        num_entries,
        block_size,
        flags,
        entries,
        bytes: bytes.to_vec(),
        block_list,
    })
}

/// Check that a stored name is safe to extract: no "..", no absolute path, no
/// drive letter, and it does not climb out of the target folder.
pub fn safe_name(name: &str) -> Result<PathBuf, PsarcError> {
    // Refuse a Windows drive letter ("C:" or "c:") anywhere in the first
    // component, and any absolute or parent-climbing component.
    let mut path = PathBuf::new();
    for c in Path::new(name).components() {
        match c {
            Component::Normal(s) => {
                let s = s.to_string_lossy();
                // A drive letter is a single letter followed by ":".
                if s.len() >= 2 && s.as_bytes()[1] == b':' && s.as_bytes()[0].is_ascii_alphabetic() {
                    return Err(PsarcError::UnsafeName(name.into()));
                }
                path.push(s.as_ref());
            }
            Component::CurDir => {}
            Component::ParentDir | Component::RootDir | Component::Prefix(_) => {
                return Err(PsarcError::UnsafeName(name.into()))
            }
        }
    }
    if path.as_os_str().is_empty() {
        return Err(PsarcError::UnsafeName(name.into()));
    }
    Ok(path)
}

/// Gather one entry's bytes, checking the stored length against the block list.
/// A forged size (too large for the remaining blocks) is refused before any
/// memory is reserved.
pub fn entry_data(arc: &Archive, index: usize) -> Result<Vec<u8>, PsarcError> {
    if index >= arc.entries.len() {
        return Err(PsarcError::EntryBeyondEnd(index));
    }
    let e = &arc.entries[index];
    let bytes = &arc.bytes;
    if e.size == 0 {
        return Ok(Vec::new());
    }
    let bs = arc.block_size as u64;
    // A forged size must fit the number of remaining blocks times the block size
    // before any memory is reserved. Checked arithmetic throughout.
    let remaining_blocks = arc.block_list.len().saturating_sub(e.block_start as usize) as u64;
    if e.size > remaining_blocks.saturating_mul(bs) {
        return Err(PsarcError::EntryBeyondEnd(index));
    }
    let mut out = Vec::new();
    let mut block_idx = e.block_start as usize;
    // The file position of the current block, and how many decompressed bytes are
    // still wanted. Blocks are stored compressed, so the file span of an entry is
    // the sum of its stored block lengths, not its decompressed size.
    let mut file_pos = e.offset as usize;
    let mut need = e.size;
    while need > 0 {
        if block_idx >= arc.block_list.len() {
            return Err(PsarcError::Truncated);
        }
        let stored = arc.block_list[block_idx] as u64;
        let expected = bs.min(need);
        // A stored length of 0 means a full block stored plain, when the block's
        // size does not fit in the block-list field (a 65536-byte block with a
        // 2-byte field). An empty file's single 0 means nothing, handled above.
        let stored = if stored == 0 { expected } else { stored };
        if file_pos as u64 + stored > bytes.len() as u64 {
            return Err(PsarcError::EntryBeyondEnd(index));
        }
        let start = file_pos;
        let end = start + stored as usize;
        let raw = &bytes[start..end];
        let block = if stored == expected {
            // Stored plain: the stored length equals the expected length.
            raw.to_vec()
        } else {
            zlib_decompress(raw, expected as usize)?
        };
        if block.len() != expected as usize {
            return Err(PsarcError::BlockLengthMismatch(block_idx));
        }
        out.extend_from_slice(&block);
        need -= expected;
        file_pos += stored as usize;
        block_idx += 1;
    }
    Ok(out)
}

/// Extract every entry of `arc` into `target`, refusing unsafe names and not
/// overwriting an existing file unless `force` is set. Returns the count written.
/// Every parent folder and the file itself must not be a link: a link in the
/// target would let an archive write outside it, even with --force.
pub fn extract(arc: &Archive, target: &Path, force: bool) -> Result<usize, PsarcError> {
    std::fs::create_dir_all(target)
        .map_err(|e| PsarcError::UnsafeName(format!("cannot create {target:?}: {e}")))?;
    let mut written = 0;
    for i in 1..arc.entries.len() {
        let e = &arc.entries[i];
        // The MD5 of the name must fit the name; a mismatch is an error.
        if !name_md5_matches(arc, i) {
            return Err(PsarcError::NameMd5Mismatch(i, e.name.clone()));
        }
        // With the absolute flag, remove exactly one leading "/" and then apply
        // the same safety rules. Without the flag a leading "/" stays refused.
        let name = if arc.absolute() {
            e.name.strip_prefix('/').unwrap_or(&e.name).to_string()
        } else {
            e.name.clone()
        };
        let rel = safe_name(&name)?;
        let dest = target.join(&rel);
        if !dest.starts_with(target) {
            return Err(PsarcError::UnsafeName(e.name.clone()));
        }
        // Refuse a link as a parent folder, and the file itself, even with
        // --force: a link would write outside the target.
        let mut ancestor = target.to_path_buf();
        let comps: Vec<_> = rel.components().collect();
        for (k, c) in comps.iter().enumerate() {
            ancestor.push(c.as_os_str());
            let meta = std::fs::symlink_metadata(&ancestor).ok();
            if let Some(m) = meta {
                if m.file_type().is_symlink() {
                    return Err(PsarcError::IsLink(ancestor.display().to_string()));
                }
                // The last component is the file; a file may not be a link.
                if k + 1 == comps.len() && m.file_type().is_file() && !force {
                    return Err(PsarcError::Exists(ancestor.display().to_string()));
                }
            }
        }
        let data = entry_data(arc, i)?;
        if let Some(parent) = dest.parent() {
            std::fs::create_dir_all(parent)
                .map_err(|e| PsarcError::UnsafeName(format!("cannot create {parent:?}: {e}")))?;
        }
        let mut f = std::fs::File::create(&dest)
            .map_err(|e| PsarcError::UnsafeName(format!("cannot write {dest:?}: {e}")))?;
        f.write_all(&data)
            .map_err(|e| PsarcError::UnsafeName(format!("cannot write {dest:?}: {e}")))?;
        written += 1;
    }
    Ok(written)
}

/// The entries, for listing (entry 0, the name list, is skipped).
pub fn list(arc: &Archive) -> Vec<&Entry> {
    arc.entries.iter().skip(1).collect()
}

/// Collect the files to add for a set of input paths, in archive order: files in
/// the order given, a folder's files sorted by name and walked recursively. The
/// path as given is kept: a folder argument "Sub" stores "Sub/rand.bin", like a
/// directly-given file keeps its path.
pub fn collect_inputs(paths: &[PathBuf]) -> Result<Vec<InputFile>, PsarcError> {
    let mut out = Vec::new();
    for p in paths {
        if p.is_dir() {
            let prefix = given_name(p)?;
            // "." is the working directory: its files have no folder name
            let prefix = if prefix == "." { "" } else { prefix.trim_end_matches('/') };
            collect_dir(p, prefix, &mut out)?;
        } else if p.is_file() {
            let name = given_name(p)?;
            let data = std::fs::read(p)
                .map_err(|err| PsarcError::UnsafeName(format!("cannot read {p:?}: {err}")))?;
            out.push(InputFile { name, data });
        } else {
            return Err(PsarcError::UnsafeName(format!("cannot open {p:?}")));
        }
    }
    Ok(out)
}

/// The files of `dir` and its subfolders; `prefix` is the stored name of `dir`.
fn collect_dir(dir: &Path, prefix: &str, out: &mut Vec<InputFile>) -> Result<(), PsarcError> {
    let cannot_read = |e| PsarcError::UnsafeName(format!("cannot read {dir:?}: {e}"));
    let mut entries = Vec::new();
    for e in std::fs::read_dir(dir).map_err(cannot_read)? {
        entries.push(e.map_err(cannot_read)?.path());
    }
    entries.sort();
    for e in entries {
        let own = relative_name(dir, &e)?;
        let name = if prefix.is_empty() { own } else { format!("{prefix}/{own}") };
        if e.is_dir() {
            collect_dir(&e, &name, out)?;
        } else if e.is_file() {
            let data = std::fs::read(&e)
                .map_err(|err| PsarcError::UnsafeName(format!("cannot read {e:?}: {err}")))?;
            out.push(InputFile { name, data });
        }
    }
    Ok(())
}

fn relative_name(root: &Path, file: &Path) -> Result<String, PsarcError> {
    let rel = file
        .strip_prefix(root)
        .map_err(|_| PsarcError::UnsafeName(file.display().to_string()))?;
    Ok(rel.to_string_lossy().replace('\\', "/"))
}

/// The stored name of a given path: the path as given, with "/" separators,
/// relative to the working directory when it is inside it. The path is kept,
/// not just the base name. A leading "./" is dropped; a ".." component is an
/// error, not silently dropped.
fn given_name(p: &Path) -> Result<String, PsarcError> {
    let s = p.to_string_lossy().replace('\\', "/");
    if Path::new(&s).components().any(|c| c == Component::ParentDir) {
        return Err(PsarcError::UnsafeName(p.display().to_string()));
    }
    // Keep the path as given, relative to the working directory: an absolute
    // path inside the working directory is stored as its relative form, so the
    // archive does not carry the build machine's paths.
    let s = if let Ok(cwd) = std::env::current_dir() {
        let rel = p.strip_prefix(&cwd).unwrap_or(p);
        rel.to_string_lossy().replace('\\', "/")
    } else {
        s
    };
    let s = s.strip_prefix("./").unwrap_or(&s).to_string();
    if s.is_empty() {
        return Err(PsarcError::UnsafeName(p.display().to_string()));
    }
    Ok(s)
}
#[cfg(test)]
mod tests {
    use super::*;

    fn be32(b: &[u8], off: usize) -> u32 {
        u32::from_be_bytes(b[off..off + 4].try_into().unwrap())
    }

    fn input(name: &str, data: Vec<u8>) -> InputFile {
        InputFile { name: name.into(), data }
    }

    fn seq(n: usize) -> Vec<u8> {
        (0..n).map(|i| (i * 7 + 3) as u8).collect()
    }

    /// A header checked byte by byte against numbers worked out by hand from the
    /// format description: magic, version 1.4, method, table size, entry size 30,
    /// entry count, block size, flags.
    #[test]
    fn header_matches_the_format() {
        // Two empty files: the name list is two empty names joined by one LF, so
        // it is a single LF byte, stored plain (1 byte). Entries: the name list
        // plus the two files = 3. Block list: the name list's one number plus each
        // empty file's one number (0) = 3 numbers, 2 bytes each = 6 bytes.
        let files = vec![input("a", vec![]), input("b", vec![])];
        let f = create(&files, &CreateOptions::default()).unwrap();
        assert_eq!(be32(&f, 0), MAGIC);
        assert_eq!(be32(&f, 4), (1 << 16) | 4); // version 1.4
        assert_eq!(be32(&f, 8), METHOD_ZLIB);
        assert_eq!(be32(&f, 16), ENTRY_SIZE as u32);
        assert_eq!(be32(&f, 20), 3); // name list + 2 files
        assert_eq!(be32(&f, 24), DEFAULT_BLOCK_SIZE);
        assert_eq!(be32(&f, 28), 0); // flags
        // table size = 32 + 3*30 + 6 = 128
        assert_eq!(be32(&f, 12), 128);
    }

    #[test]
    fn round_trip_empty_file() {
        let files = vec![input("empty", vec![])];
        let f = create(&files, &CreateOptions::default()).unwrap();
        let arc = parse(&f).unwrap();
        assert_eq!(entry_data(&arc, 1).unwrap(), Vec::<u8>::new());
    }

    #[test]
    fn round_trip_one_byte() {
        let files = vec![input("one", vec![42])];
        let f = create(&files, &CreateOptions::default()).unwrap();
        let arc = parse(&f).unwrap();
        assert_eq!(entry_data(&arc, 1).unwrap(), vec![42]);
    }

    #[test]
    fn round_trip_exactly_one_block() {
        let data = seq(65536);
        let files = vec![input("full", data.clone())];
        let f = create(&files, &CreateOptions::default()).unwrap();
        let arc = parse(&f).unwrap();
        assert_eq!(entry_data(&arc, 1).unwrap(), data);
    }

    #[test]
    fn round_trip_one_byte_past_a_block() {
        // 65537 bytes: a full incompressible block (stored as 0) plus one byte.
        let mut data = seq(65536);
        data.push(99);
        let files = vec![input("over", data.clone())];
        let f = create(&files, &CreateOptions::default()).unwrap();
        let arc = parse(&f).unwrap();
        assert_eq!(entry_data(&arc, 1).unwrap(), data);
    }

    #[test]
    fn round_trip_data_that_does_not_compress() {
        // Random-looking bytes do not shrink under zlib, so each block is stored
        // plain. A 65536-byte block does not fit in a 2-byte field, so its number
        // is 0, meaning a full block stored plain.
        let mut state: u32 = 0x1234_5678;
        let data: Vec<u8> = (0..65537)
            .map(|_| {
                state = state.wrapping_mul(1103515245).wrapping_add(12345);
                (state >> 16) as u8
            })
            .collect();
        let files = vec![input("rand", data.clone())];
        let f = create(&files, &CreateOptions::default()).unwrap();
        let arc = parse(&f).unwrap();
        assert_eq!(entry_data(&arc, 1).unwrap(), data);
    }

    #[test]
    fn round_trip_300_files() {
        let files: Vec<InputFile> = (0..300)
            .map(|i| input(&format!("f{i:03}.bin"), seq(i * 13)))
            .collect();
        let f = create(&files, &CreateOptions::default()).unwrap();
        let arc = parse(&f).unwrap();
        assert_eq!(arc.entries.len(), 301);
        for (i, file) in files.iter().enumerate() {
            assert_eq!(entry_data(&arc, i + 1).unwrap(), file.data);
        }
    }

    #[test]
    fn round_trip_long_names() {
        let long = "a".repeat(200);
        let files = vec![input(&long, vec![1, 2, 3])];
        let f = create(&files, &CreateOptions::default()).unwrap();
        let arc = parse(&f).unwrap();
        assert_eq!(entry_data(&arc, 1).unwrap(), vec![1, 2, 3]);
    }

    #[test]
    fn repeatable_bytes() {
        let files = vec![input("a", seq(1000)), input("b/Sub/c", seq(50))];
        let one = create(&files, &CreateOptions::default()).unwrap();
        let two = create(&files, &CreateOptions::default()).unwrap();
        assert_eq!(one, two);
    }

    #[test]
    fn no_compress_stores_plain() {
        let data = seq(65536);
        let opts = CreateOptions { no_compress: true, ..Default::default() };
        let f = create(&[input("z", data.clone())], &opts).unwrap();
        let arc = parse(&f).unwrap();
        assert_eq!(entry_data(&arc, 1).unwrap(), data);
    }

    #[test]
    fn absolute_paths_flag_and_name() {
        let opts = CreateOptions { absolute: true, ..Default::default() };
        let f = create(&[input("x", vec![7])], &opts).unwrap();
        assert_eq!(be32(&f, 28) & 2, 2);
        let arc = parse(&f).unwrap();
        assert!(arc.absolute());
        // The stored name begins with "/".
        assert_eq!(arc.entries[1].name, "/x");
    }

    #[test]
    fn ignore_case_uses_uppercase_md5() {
        let opts = CreateOptions { ignore_case: true, ..Default::default() };
        let f = create(&[input("MiXeD", vec![1])], &opts).unwrap();
        assert_eq!(be32(&f, 28) & 1, 1);
        // The MD5 of entry 1 is the MD5 of "MIXED", not "MiXeD". Entry 1 begins
        // at 32 + 30 (entry 0 is the name list); its MD5 is the first 16 bytes.
        let expected = md5_name("MIXED", true);
        assert_eq!(&f[62..78], &expected);
        // The name list keeps the original spelling.
        let arc = parse(&f).unwrap();
        assert_eq!(arc.entries[1].name, "MiXeD");
    }

    #[test]
    fn strip_removes_a_leading_component() {
        let opts = CreateOptions { strip: Some("top".into()), ..Default::default() };
        let f = create(&[input("top/sub/file", vec![1])], &opts).unwrap();
        let arc = parse(&f).unwrap();
        assert_eq!(arc.entries[1].name, "sub/file");
    }

    #[test]
    fn block_size_131072_uses_three_byte_fields() {
        let opts = CreateOptions { block_size: 131072, ..Default::default() };
        let f = create(&[input("big", seq(131072))], &opts).unwrap();
        let arc = parse(&f).unwrap();
        assert_eq!(entry_data(&arc, 1).unwrap(), seq(131072));
    }

    #[test]
    fn block_size_above_2mib_is_refused() {
        let opts = CreateOptions { block_size: 0x40_0000, ..Default::default() };
        assert!(matches!(create(&[input("a", vec![1])], &opts), Err(PsarcError::BadBlockSize(_))));
    }

    // ---- damaged archives -------------------------------------------------

    #[test]
    fn wrong_magic_is_refused() {
        let mut f = create(&[input("a", vec![1])], &CreateOptions::default()).unwrap();
        f[0] = 0;
        assert!(matches!(parse(&f), Err(PsarcError::NotPsarc)));
    }

    #[test]
    fn truncated_archive_is_refused_without_panic() {
        let f = create(&[input("a", seq(1000))], &CreateOptions::default()).unwrap();
        // Cut the archive in many places; parse must not panic.
        for cut in [0, 1, 16, 32, 64, 100, f.len() / 2, f.len() - 1] {
            let _ = parse(&f[..cut]);
        }
    }

    #[test]
    fn entry_beyond_the_end_is_refused() {
        let f = create(&[input("a", seq(100))], &CreateOptions::default()).unwrap();
        // Corrupt an entry's offset to point past the end.
        let mut f = f;
        // entry 1 offset is at 32 + 30 + 25 = 87 (40-bit)
        let off = 32 + 30 + 25;
        f[off] = 0xff;
        f[off + 1] = 0xff;
        let arc = parse(&f).unwrap();
        assert!(entry_data(&arc, 1).is_err());
    }

    #[test]
    fn unsafe_names_are_refused() {
        assert!(safe_name("../escape").is_err());
        assert!(safe_name("/absolute").is_err());
        assert!(safe_name("C:/windows").is_err());
        assert!(safe_name("a/../../escape").is_err());
        assert!(safe_name("good/name").is_ok());
    }

    #[test]
    fn extract_refuses_a_name_that_climbs_out() {
        // Build an archive whose stored name is "../escape" by patching the name
        // list. The name list is entry 0's data, at the table size, its stored
        // length is the first block-list number. Use a name long enough to hold
        // "../escape" (9 bytes): a 16-byte name, then overwrite its first 9 bytes.
        let name = "0123456789abcdef";
        let files = vec![input(name, vec![1])];
        let mut f = create(&files, &CreateOptions::default()).unwrap();
        let ts = be32(&f, 12) as usize;
        let replacement = b"../escape";
        for (i, b) in replacement.iter().enumerate() {
            f[ts + i] = *b;
        }
        let dir = std::env::temp_dir().join("psarc-test-unsafe");
        let _ = std::fs::remove_dir_all(&dir);
        let arc = parse(&f).unwrap();
        let res = extract(&arc, &dir, false);
        // The name is refused either as unsafe (it climbs out) or because its
        // MD5 no longer fits the patched name; both are refusals.
        assert!(
            matches!(res, Err(PsarcError::UnsafeName(_)) | Err(PsarcError::NameMd5Mismatch(_, _))),
            "got {res:?}"
        );
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn extract_does_not_overwrite_without_force() {
        let dir = std::env::temp_dir().join("psarc-test-force");
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("a"), b"original").unwrap();
        let files = vec![input("a", vec![1, 2, 3])];
        let f = create(&files, &CreateOptions::default()).unwrap();
        let arc = parse(&f).unwrap();
        // Without force: refused.
        assert!(matches!(extract(&arc, &dir, false), Err(PsarcError::Exists(_))));
        // With force: overwritten.
        assert!(extract(&arc, &dir, true).is_ok());
        assert_eq!(std::fs::read(dir.join("a")).unwrap(), vec![1, 2, 3]);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn lzma_method_is_refused() {
        let mut f = create(&[input("a", vec![1])], &CreateOptions::default()).unwrap();
        // Overwrite the method field with an lzma-ish value.
        for (i, b) in 0x0432_0700u32.to_be_bytes().iter().enumerate() {
            f[8 + i] = *b;
        }
        assert!(matches!(parse(&f), Err(PsarcError::UnsupportedMethod(_))));
    }

    // ---- review items ---------------------------------------------------

    #[test]
    fn name_list_with_many_files_is_cut_into_blocks() {
        // 5000 files with long names: the name list is longer than one block, so
        // entry 0 must be cut into blocks like every file. Both compressed and
        // plain must round trip.
        for no_compress in [false, true] {
            let long = "a".repeat(200);
            let files: Vec<InputFile> = (0..5000)
                .map(|i| input(&format!("{long}{i:05}"), seq(i % 7)))
                .collect();
            let opts = CreateOptions { no_compress, ..Default::default() };
            let f = create(&files, &opts).unwrap();
            let arc = parse(&f).unwrap();
            assert_eq!(arc.entries.len(), 5001);
            for (i, file) in files.iter().enumerate() {
                assert_eq!(entry_data(&arc, i + 1).unwrap(), file.data);
            }
            // The name list itself reads back as the names, in order.
            let nl = entry_data(&arc, 0).unwrap();
            let text = String::from_utf8(nl).unwrap();
            let names: Vec<&str> = text.split('\n').collect();
            assert_eq!(names.len(), 5000);
            assert_eq!(names[0], format!("{long}00000"));
            assert_eq!(names[4999], format!("{long}04999"));
        }
    }

    #[test]
    fn forged_size_of_entry_0_is_refused_without_hanging() {
        // Entry 0's size field set to ff ff ff ff ff: the size must be refused
        // before any memory is reserved, not abort the process.
        let files: Vec<InputFile> = (0..10).map(|i| input(&format!("f{i}"), seq(i))).collect();
        let mut f = create(&files, &CreateOptions::default()).unwrap();
        // Entry 0's size is the 40-bit field at 32+20.
        for i in 0..5 {
            f[52 + i] = 0xff;
        }
        // The forged size is caught while reading the name list (entry 0).
        assert!(parse(&f).is_err() || entry_data(&parse(&f).unwrap(), 0).is_err());
    }

    #[test]
    fn forged_size_of_a_file_is_refused_without_hanging() {
        let files = vec![input("a", seq(100))];
        let mut f = create(&files, &CreateOptions::default()).unwrap();
        // Entry 1's size is the 40-bit field at 32+30+20.
        for i in 0..5 {
            f[82 + i] = 0xff;
        }
        let arc = parse(&f).unwrap();
        assert!(entry_data(&arc, 1).is_err());
    }

    #[test]
    fn extract_refuses_a_link_folder_even_with_force() {
        // A link inside the target folder must be refused, even with --force:
        // otherwise Sub/rand.bin would be written outside the target.
        let dir = std::env::temp_dir().join("psarc-test-link");
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let outside = std::env::temp_dir().join("psarc-test-link-outside");
        let _ = std::fs::remove_dir_all(&outside);
        std::fs::create_dir_all(&outside).unwrap();
        #[cfg(unix)]
        std::os::unix::fs::symlink(&outside, dir.join("Sub")).unwrap();
        #[cfg(not(unix))]
        return; // symlink test is unix-only here
        let files = vec![input("Sub/rand.bin", vec![1, 2, 3])];
        let f = create(&files, &CreateOptions::default()).unwrap();
        let arc = parse(&f).unwrap();
        assert!(matches!(extract(&arc, &dir, false), Err(PsarcError::IsLink(_))));
        assert!(matches!(extract(&arc, &dir, true), Err(PsarcError::IsLink(_))));
        // Nothing was written outside.
        assert_eq!(std::fs::read_dir(&outside).unwrap().count(), 0);
        let _ = std::fs::remove_dir_all(&dir);
        let _ = std::fs::remove_dir_all(&outside);
    }

    #[test]
    fn extract_refuses_a_link_file() {
        // A link as the file itself is refused, even with --force.
        let dir = std::env::temp_dir().join("psarc-test-linkfile");
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let outside = std::env::temp_dir().join("psarc-test-linkfile-outside");
        let _ = std::fs::remove_dir_all(&outside);
        std::fs::write(&outside, b"secret").unwrap();
        #[cfg(unix)]
        std::os::unix::fs::symlink(&outside, dir.join("target")).unwrap();
        #[cfg(not(unix))]
        return;
        let files = vec![input("target", vec![1, 2, 3])];
        let f = create(&files, &CreateOptions::default()).unwrap();
        let arc = parse(&f).unwrap();
        assert!(matches!(extract(&arc, &dir, false), Err(PsarcError::IsLink(_))));
        assert!(matches!(extract(&arc, &dir, true), Err(PsarcError::IsLink(_))));
        // The outside file was not overwritten.
        assert_eq!(std::fs::read(&outside).unwrap(), b"secret");
        let _ = std::fs::remove_dir_all(&dir);
        let _ = std::fs::remove_dir_all(&outside);
    }

    #[test]
    fn absolute_archive_names_are_accepted_on_extract() {
        // With the absolute flag, remove exactly one leading "/" and apply the
        // same safety rules. Without the flag a leading "/" stays refused.
        let opts = CreateOptions { absolute: true, ..Default::default() };
        let f = create(&[input("x", vec![7])], &opts).unwrap();
        let arc = parse(&f).unwrap();
        assert!(arc.absolute());
        assert_eq!(arc.entries[1].name, "/x");
        let dir = std::env::temp_dir().join("psarc-test-abs");
        let _ = std::fs::remove_dir_all(&dir);
        assert!(extract(&arc, &dir, false).is_ok());
        assert_eq!(std::fs::read(dir.join("x")).unwrap(), vec![7]);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn a_folder_keeps_the_names_of_its_subfolders() {
        let top = std::env::temp_dir().join(format!("psarc-nested-{}", std::process::id()));
        std::fs::create_dir_all(top.join("data/a/deep")).unwrap();
        std::fs::create_dir_all(top.join("data/b")).unwrap();
        for (file, text) in [("z.txt", "0"), ("a/same.txt", "1"), ("a/deep/same.txt", "2"), ("b/same.txt", "3")] {
            std::fs::write(top.join("data").join(file), text).unwrap();
        }
        let mut files = Vec::new();
        collect_dir(&top.join("data"), "data", &mut files).unwrap();
        let mut bare = Vec::new();
        collect_dir(&top.join("data"), "", &mut bare).unwrap();
        std::fs::remove_dir_all(&top).unwrap();
        let got: Vec<(&str, &[u8])> = files.iter().map(|f| (f.name.as_str(), &f.data[..])).collect();
        let want: [(&str, &[u8]); 4] = [
            ("data/a/deep/same.txt", b"2"),
            ("data/a/same.txt", b"1"),
            ("data/b/same.txt", b"3"),
            ("data/z.txt", b"0"),
        ];
        assert_eq!(got, want);
        assert_eq!(bare[0].name, "a/deep/same.txt");
        // all four go into one archive: no name collides
        create(&files, &CreateOptions::default()).unwrap();
    }

    #[test]
    fn duplicate_names_are_refused_when_creating() {
        let files = vec![input("same", vec![1]), input("same", vec![2])];
        assert!(matches!(create(&files, &CreateOptions::default()), Err(PsarcError::DuplicateName(_))));
        // Also equal after upper case with --ignore-case.
        let files = vec![input("Same", vec![1]), input("same", vec![2])];
        let opts = CreateOptions { ignore_case: true, ..Default::default() };
        assert!(matches!(create(&files, &opts), Err(PsarcError::DuplicateName(_))));
    }

    #[test]
    fn duplicate_names_are_refused_when_reading() {
        // Build an archive with two entries that share a name by patching the
        // name list. The name list is entry 0's data; make it two equal names.
        let files = vec![input("aa", vec![1]), input("bb", vec![2])];
        let mut f = create(&files, &CreateOptions::default()).unwrap();
        // The name list holds "aa\nbb" (5 bytes) at the table size. Overwrite
        // "bb" with "aa" so both entries share a name.
        let ts = be32(&f, 12) as usize;
        let nl = &mut f[ts..];
        // Find "bb" in the name list and replace it.
        let pos = nl.windows(2).position(|w| w == b"bb").unwrap();
        nl[pos] = b'a';
        nl[pos + 1] = b'a';
        // The two entries now share a name; reading is refused.
        assert!(matches!(parse(&f), Err(PsarcError::DuplicateName(_))));
    }

    #[test]
    fn name_count_mismatch_is_refused() {
        // An archive whose name list holds fewer names than entries is refused.
        let files = vec![input("a", vec![1]), input("b", vec![2])];
        let mut f = create(&files, &CreateOptions::default()).unwrap();
        // The name list is "a\nb" (3 bytes) at the table size. Make it hold one
        // name only: overwrite the LF and "b" with nothing, and shrink entry 0's
        // size field to 1, so the name list holds one name for two entries.
        let ts = be32(&f, 12) as usize;
        f[ts + 1] = 0; // the LF becomes a NUL, so the list is "a\0" -> one name
        // Entry 0's size is at 52 (40-bit). Set it to 1.
        for i in 0..5 {
            f[52 + i] = 0;
        }
        f[56] = 1;
        // The name list now reads "a\0b" (one name); the second entry has no
        // name, so the count does not match. The forged size is caught either as
        // a count mismatch or as a truncated table, both refusals.
        let err = parse(&f).unwrap_err();
        assert!(
            matches!(err, PsarcError::NameCountMismatch(_, 2) | PsarcError::Truncated),
            "got {err:?}"
        );
    }

    #[test]
    fn empty_name_is_refused_when_creating() {
        let files = vec![input("", vec![1])];
        assert!(matches!(create(&files, &CreateOptions::default()), Err(PsarcError::EmptyName)));
    }

    #[test]
    fn dotdot_in_a_given_path_is_an_error() {
        // A ".." component in a given path is an error, not dropped silently.
        let p = PathBuf::from("../escape/file");
        assert!(given_name(&p).is_err());
        let p2 = PathBuf::from("good/../../escape");
        assert!(given_name(&p2).is_err());
        let ok = PathBuf::from("./good/file");
        assert_eq!(given_name(&ok).unwrap(), "good/file");
    }

    #[test]
    fn strip_is_a_path_prefix_of_any_length_case_respected() {
        // --strip is a path prefix of any length, with case respected.
        let opts = CreateOptions { strip: Some("top/sub".into()), ..Default::default() };
        let f = create(&[input("top/sub/file", vec![1])], &opts).unwrap();
        let arc = parse(&f).unwrap();
        assert_eq!(arc.entries[1].name, "file");
        // Case respected: "TOP/sub/file" is not stripped by "top/sub".
        let f2 = create(&[input("TOP/sub/file", vec![1])], &opts).unwrap();
        let arc2 = parse(&f2).unwrap();
        assert_eq!(arc2.entries[1].name, "TOP/sub/file");
        // Only whole folders, with or without a slash at the end.
        for (strip, given, stored) in [
            ("art", "artist/a", "artist/a"),
            ("art", "art/a", "a"),
            ("art/", "art/a", "a"),
            ("art/", "artist/a", "artist/a"),
            ("art", "art", "art"),
            ("", "art/a", "art/a"),
        ] {
            let opts = CreateOptions { strip: Some(strip.into()), ..Default::default() };
            let f = create(&[input(given, vec![1])], &opts).unwrap();
            assert_eq!(parse(&f).unwrap().entries[1].name, stored, "--strip {strip:?} of {given:?}");
        }
    }

    #[test]
    fn folder_argument_keeps_the_given_path() {
        // "create Sub One.txt" must store "Sub/rand.bin", not "rand.bin". The
        // path as given is kept, relative to the working directory when the given
        // path is inside it.
        let dir = std::env::temp_dir().join("psarc-test-folder");
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(dir.join("Sub")).unwrap();
        std::fs::write(dir.join("Sub/rand.bin"), b"hello").unwrap();
        std::fs::write(dir.join("One.txt"), b"A").unwrap();
        // Given as absolute paths outside the working directory: kept as given.
        let inputs = collect_inputs(&[dir.join("Sub"), dir.join("One.txt")]).unwrap();
        let names: Vec<&str> = inputs.iter().map(|i| i.name.as_str()).collect();
        assert!(names.contains(&"Sub/rand.bin") || names.iter().any(|n| n.ends_with("Sub/rand.bin")), "got {names:?}");
        assert!(names.iter().any(|n| n.ends_with("One.txt")), "got {names:?}");
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn name_list_decision_is_by_stored_length_not_guessing() {
        // The name list is stored plain when that is not longer, and compressed
        // only when that is shorter; the decision is by the stored length, as
        // for files, not by trying zlib and falling back.
        // Many short names: the compressed list is shorter, so it is compressed.
        let files: Vec<InputFile> = (0..100).map(|i| input(&format!("n{i:03}"), vec![1])).collect();
        let f = create(&files, &CreateOptions::default()).unwrap();
        let arc = parse(&f).unwrap();
        // Entry 0's data begins at its offset; the first block is the compressed
        // list, whose stored length is shorter than the logical length.
        let e0 = &arc.entries[0];
        let stored_first = arc.block_list[e0.block_start as usize] as usize;
        assert!(stored_first < e0.size as usize, "name list should be compressed");
    }

    // ---- second review: table size, flags, MD5 -----------------------------

    #[test]
    fn table_size_larger_than_the_file_is_refused() {
        let f = create(&[input("a", vec![1])], &CreateOptions::default()).unwrap();
        let mut f = f;
        // Table size is the u32 at offset 12. Set it to 0xffffffff.
        for i in 0..4 {
            f[12 + i] = 0xff;
        }
        assert!(matches!(parse(&f), Err(PsarcError::Truncated)));
    }

    #[test]
    fn table_size_smaller_than_header_plus_entries_is_refused() {
        let f = create(&[input("a", vec![1])], &CreateOptions::default()).unwrap();
        let mut f = f;
        // Set the table size to 0 (smaller than header + entries).
        for i in 0..4 {
            f[12 + i] = 0;
        }
        assert!(matches!(parse(&f), Err(PsarcError::Truncated)));
    }

    #[test]
    fn table_size_with_a_rest_not_a_multiple_of_the_width_is_refused() {
        // The block list must be a whole number of block numbers. With a 2-byte
        // width, a table whose rest is 1 or 3 bytes is refused.
        let f = create(&[input("a", vec![1])], &CreateOptions::default()).unwrap();
        // Original table size; add 1 byte to make the rest not a multiple.
        let ts = be32(&f, 12) as usize;
        let mut f2 = f.clone();
        // Grow the file by one byte and set the table size to ts+1.
        f2.push(0);
        let v = (ts + 1) as u32;
        f2[12..16].copy_from_slice(&v.to_be_bytes());
        assert!(matches!(parse(&f2), Err(PsarcError::Truncated)));
    }

    #[test]
    fn unknown_flag_bits_are_refused() {
        let f = create(&[input("a", vec![1])], &CreateOptions::default()).unwrap();
        let mut f = f;
        // Flags are the u32 at offset 28. Set them to 0xffffffff.
        for i in 0..4 {
            f[28 + i] = 0xff;
        }
        assert!(matches!(parse(&f), Err(PsarcError::BadFlags(_))));
        // Bits 0 and 1 are known and accepted.
        let mut f2 = f;
        f2[28] = 0;
        f2[29] = 0;
        f2[30] = 0;
        f2[31] = 3;
        assert!(parse(&f2).is_ok());
    }

    #[test]
    fn md5_mismatch_is_an_error_in_extract_and_a_mark_in_list() {
        // Change one byte of an entry's MD5 (offset 70 is entry 1's MD5 start
        // 32+30=62; the MD5 is 16 bytes, so 62..78; offset 70 is inside it).
        let files = vec![input("a", vec![1, 2, 3])];
        let mut f = create(&files, &CreateOptions::default()).unwrap();
        // Entry 1's MD5 begins at 32 + 30 = 62. Change byte 70 (inside the MD5).
        f[70] ^= 0xff;
        let arc = parse(&f).unwrap();
        // extract refuses it.
        let dir = std::env::temp_dir().join("psarc-test-md5");
        let _ = std::fs::remove_dir_all(&dir);
        assert!(matches!(extract(&arc, &dir, false), Err(PsarcError::NameMd5Mismatch(_, _))));
        let _ = std::fs::remove_dir_all(&dir);
        // list marks it visibly.
        let marked = list(&arc);
        assert_eq!(marked.len(), 1);
        // The mark is produced in main.rs; here we check the helper agrees.
        assert!(!name_md5_matches(&arc, 1));
        assert!(name_md5_matches(&arc, 0));
    }
}
