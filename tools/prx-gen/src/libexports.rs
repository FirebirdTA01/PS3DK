//! Exports a module declares in its own source (`SYS_LIB_DECLARE`,
//! `SYS_LIB_EXPORT` and `SYS_LIB_EXPORT_VAR` in `<sys/moduleexport.h>`).
//!
//! The macros emit the 28-byte library record and the NID and address tables,
//! but an assembler cannot hash a name.  Each macro therefore also writes an
//! entry in a section that is not loaded, and this step fills in the NIDs and
//! the counts after the link.
//!
//! Entry layout (big-endian, 4-byte aligned):
//!   0x00 "PLE\1"   magic and entry version
//!   0x04 u32       kind: 0 library, 1 function, 2 variable
//!   0x08 u32       library: address of its record; export: of its NID word
//!   0x0c u32       library: 0; export: address of its address-table word
//!   0x10 char[]    export name (library: the library name), NUL-terminated
//!        char[]    library name, NUL-terminated, then zero padding to 4

use anyhow::{bail, Context, Result};
use std::collections::BTreeMap;

use crate::elf::{rd_u32, wr_u16, wr_u32, Elf, SHT_PROGBITS};
use crate::module::{LR_ADDRS, LR_NIDS, LR_NUM_FUNC, LR_NUM_VAR};

pub const SECTION: &str = ".ps3dk.lib_exports";
pub const MAGIC: &[u8; 4] = b"PLE\x01";
const ENTRY_FIXED: usize = 16;

#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
pub enum Kind {
    Library,
    Function,
    Variable,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Entry {
    pub kind: Kind,
    pub name: String,
    pub library: String,
    /// Library: its record.  Export: its word in the NID table.
    pub at: u32,
    /// Export: its word in the address table.
    pub addr_at: u32,
}

fn take_name(rec: &[u8], pos: &mut usize) -> Result<String> {
    let rest = rec.get(*pos..).unwrap_or(&[]);
    let len = rest
        .iter()
        .position(|&b| b == 0)
        .with_context(|| format!("{SECTION}: a name is not NUL-terminated"))?;
    if len == 0 {
        bail!("{SECTION}: empty name");
    }
    let name = std::str::from_utf8(&rest[..len])
        .with_context(|| format!("{SECTION}: a name is not valid text"))?;
    *pos += len + 1;
    Ok(name.to_string())
}

/// Parse the section.  Empty when the module declares no exports in source.
pub fn read_entries(elf: &Elf) -> Result<Vec<Entry>> {
    let mut found = elf.shdrs.iter().filter(|s| s.name == SECTION);
    let sh = match found.next() {
        Some(sh) => sh,
        None => return Ok(Vec::new()),
    };
    if found.next().is_some() {
        bail!("more than one {SECTION} section");
    }
    if sh.sh_type != SHT_PROGBITS || sh.is_alloc() {
        bail!("{SECTION} must be a PROGBITS section that is not loaded");
    }
    let data = usize::try_from(sh.sh_offset)
        .ok()
        .zip(usize::try_from(sh.sh_size).ok())
        .and_then(|(o, n)| o.checked_add(n).map(|e| (o, e)))
        .and_then(|(o, e)| elf.data.get(o..e))
        .with_context(|| format!("{SECTION} runs past the end of the file"))?;

    let mut out = Vec::new();
    let mut pos = 0usize;
    while pos < data.len() {
        if data.len() - pos < ENTRY_FIXED || &data[pos..pos + 4] != MAGIC {
            bail!("{SECTION}: no valid entry at offset 0x{pos:x}");
        }
        let kind = match rd_u32(data, pos + 4) {
            0 => Kind::Library,
            1 => Kind::Function,
            2 => Kind::Variable,
            k => bail!("{SECTION}: unknown entry kind {k} at offset 0x{pos:x}"),
        };
        let at = rd_u32(data, pos + 8);
        let addr_at = rd_u32(data, pos + 12);
        pos += ENTRY_FIXED;
        let name = take_name(data, &mut pos)?;
        let library = take_name(data, &mut pos)?;
        pos = (pos + 3) & !3;
        out.push(Entry { kind, name, library, at, addr_at });
    }
    Ok(out)
}

#[derive(Debug, Default, PartialEq, Eq)]
pub struct Filled {
    pub libraries: usize,
    pub functions: usize,
    pub variables: usize,
    /// Libraries that are declared but export nothing.
    pub empty: Vec<String>,
}

/// Write the NIDs and the counts for every library declared in source.
pub fn fill(elf: &Elf, out: &mut [u8]) -> Result<Filled> {
    let entries = read_entries(elf)?;
    let mut filled = Filled::default();

    let mut records: BTreeMap<&str, u32> = BTreeMap::new();
    for e in entries.iter().filter(|e| e.kind == Kind::Library) {
        if records.insert(&e.library, e.at).is_some() {
            bail!("SYS_LIB_DECLARE({}) appears more than once in this module", e.library);
        }
    }
    if let Some(e) = entries.iter().find(|e| !records.contains_key(e.library.as_str())) {
        bail!(
            "'{}' is exported from library '{}', but no source has SYS_LIB_DECLARE({}, ...)",
            e.name, e.library, e.library
        );
    }

    // Only bytes that are in the file count: a table in .bss cannot be filled.
    let offset = |addr: u32, size: usize| -> Result<usize> {
        elf.file_offset_of_vaddr(addr as u64)
            .filter(|&o| o.checked_add(size).is_some_and(|e| e <= elf.data.len()))
            .with_context(|| format!("{SECTION}: address 0x{addr:x} is not inside the module"))
    };

    for (lib, &record) in &records {
        let rec = offset(record, 0x1c)?;
        let nids = rd_u32(&elf.data, rec + LR_NIDS);
        let addrs = rd_u32(&elf.data, rec + LR_ADDRS);

        let mut exports: Vec<&Entry> = entries
            .iter()
            .filter(|e| e.kind != Kind::Library && e.library == *lib)
            .collect();
        exports.sort_by_key(|e| (e.kind, e.at));

        // The loader reads both tables by index, functions first.  Each entry
        // must sit exactly where its index says, or the module would publish
        // one export under another one's name.
        let mut seen: BTreeMap<u32, &str> = BTreeMap::new();
        for (i, e) in exports.iter().enumerate() {
            let step = 4 * i as u32;
            if nids.checked_add(step) != Some(e.at) || addrs.checked_add(step) != Some(e.addr_at) {
                bail!(
                    "library '{lib}': the export tables are not in one piece at '{}'.\n\
                     Link with the lv2-prx.ld of this SDK, which sorts the tables by library.",
                    e.name
                );
            }
            let nid = nidgen::nid::fnid(&e.name);
            if let Some(other) = seen.insert(nid, &e.name) {
                if other == e.name {
                    bail!("library '{lib}' exports '{}' more than once", e.name);
                }
                bail!("library '{lib}': '{}' and '{other}' have the same NID 0x{nid:08x}", e.name);
            }
            offset(e.addr_at, 4)?;
            wr_u32(out, offset(e.at, 4)?, nid);
        }

        let functions = exports.iter().filter(|e| e.kind == Kind::Function).count();
        let variables = exports.len() - functions;
        let count = |n: usize| {
            u16::try_from(n).with_context(|| format!("library '{lib}' has too many exports ({n})"))
        };
        wr_u16(out, rec + LR_NUM_FUNC, count(functions)?);
        wr_u16(out, rec + LR_NUM_VAR, count(variables)?);

        filled.libraries += 1;
        filled.functions += functions;
        filled.variables += variables;
        if exports.is_empty() {
            filled.empty.push(lib.to_string());
        }
    }
    Ok(filled)
}
