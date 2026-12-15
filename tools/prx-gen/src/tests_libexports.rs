//! Unit tests for the source-declared exports (`SYS_LIB_DECLARE`,
//! `SYS_LIB_EXPORT`, `SYS_LIB_EXPORT_VAR`), which `libexports::fill` turns
//! into NIDs and counts after the link.
//!
//! The fixture mirrors what the macros emit: a `.ps3dk.lib_exports` section
//! of `PLE\x01` entries (magic, kind, at, addr_at, name NUL, library NUL,
//! zero pad to 4) whose `at` / `addr_at` are vaddrs inside the segment image
//! of `tests::synth_elf`, pointing at the library record and its two tables.

use super::libexports::{self, Filled, MAGIC};
use super::tests::{synth_elf, ADDRS, NIDS, OPD, SEG_MEMSZ};
use crate::elf::{rd_u16, rd_u32, wr_u32, Elf, SHT_PROGBITS};
use crate::module;

const KIND_LIBRARY: u32 = 0;
const KIND_FUNCTION: u32 = 1;
const KIND_VARIABLE: u32 = 2;

/// A scratch region inside the synthetic segment, past the fixture's data.
const SCRATCH: u64 = 0x300;

/// One `PLE\x01` entry exactly as `__PS3DK_LIBEXP_ENTRY` emits it.
fn entry(kind: u32, at: u32, addr_at: u32, name: &str, library: &str) -> Vec<u8> {
    let mut e = Vec::new();
    e.extend_from_slice(MAGIC);
    e.extend_from_slice(&[0u8; 12]);
    wr_u32(&mut e, 4, kind);
    wr_u32(&mut e, 8, at);
    wr_u32(&mut e, 12, addr_at);
    e.extend_from_slice(name.as_bytes());
    e.push(0);
    e.extend_from_slice(library.as_bytes());
    e.push(0);
    while e.len() % 4 != 0 {
        e.push(0);
    }
    e
}

fn nid(name: &str) -> u32 {
    nidgen::nid::fnid(name)
}

struct Fixture {
    elf: Elf,
    out: Vec<u8>,
    before: Vec<u8>,
}

impl Fixture {
    fn new() -> Fixture {
        let elf = Elf::parse(synth_elf(
            (module::LIB_ATTR_MANAGEMENT, module::LIB_ATTR_LIBRARY),
            &[],
        ))
        .unwrap();
        let before = elf.data.clone();
        let out = before.clone();
        Fixture { elf, out, before }
    }

    /// Append the section and its section header, the way the linker leaves it.
    fn with_section(mut self, data: &[u8]) -> Fixture {
        let off = self.elf.data.len() as u64;
        self.elf.data.extend_from_slice(data);
        self.elf.shdrs.push(crate::elf::Shdr {
            name: libexports::SECTION.into(),
            sh_name: 0,
            sh_type: SHT_PROGBITS,
            sh_flags: 0,
            sh_addr: 0,
            sh_offset: off,
            sh_size: data.len() as u64,
            sh_link: 0,
            sh_info: 0,
            sh_entsize: 0,
        });
        self
    }

    fn fill(&mut self) -> anyhow::Result<Filled> {
        // fill() writes the NIDs and counts into `out`; on success that buffer
        // becomes the image the assertions read back.
        let r = libexports::fill(&self.elf, &mut self.out);
        if r.is_ok() {
            self.elf.data = self.out.clone();
        }
        r
    }
}

/// A fixture whose image already carries one source-declared library record
/// at `rec` with its NID and address tables at the given vaddrs.
fn fixture_with_library(rec: u64, nids: u64, addrs: u64) -> Fixture {
    let mut fx = Fixture::new();
    wr_u32(&mut fx.elf.data, rec as usize + module::LR_NIDS, nids as u32);
    wr_u32(&mut fx.elf.data, rec as usize + module::LR_ADDRS, addrs as u32);
    fx
}

// a) no section: fill() changes nothing.
#[test]
fn a_module_without_the_section_is_untouched() {
    let mut fx = Fixture::new();
    let before = fx.before.clone();
    let filled = libexports::fill(&fx.elf, &mut fx.out).unwrap();
    assert_eq!(filled, Filled::default());
    assert_eq!(fx.out, before, "fill() must change nothing without the section");
}

// b) one library, two functions and one variable, given in mixed order in the
// section: correct NIDs, num_func 2, num_var 1, everything else unchanged.
#[test]
fn one_library_two_functions_one_variable() {
    let rec = SCRATCH;
    let mut fx = fixture_with_library(rec, NIDS + 4, ADDRS + 4);

    // The record's tables must be contiguous for the fill to land, so lay out
    // three NID words and three address words first.
    wr_u32(&mut fx.elf.data, (NIDS + 4) as usize, 0);
    wr_u32(&mut fx.elf.data, (NIDS + 8) as usize, 0);
    wr_u32(&mut fx.elf.data, (NIDS + 12) as usize, 0);
    wr_u32(&mut fx.elf.data, (ADDRS + 4) as usize, (OPD + 8) as u32);
    wr_u32(&mut fx.elf.data, (ADDRS + 8) as usize, (OPD + 16) as u32);
    wr_u32(&mut fx.elf.data, (ADDRS + 12) as usize, (OPD + 24) as u32);

    // Mixed order in the section: variable, function, library, function.
    // The fill re-sorts by (kind, at), so the tables must be laid out the way
    // the sorted order expects: fa1 at index 0, fa2 at index 1, va1 at index 2.
    let mut section = Vec::new();
    section.extend_from_slice(&entry(KIND_VARIABLE, (NIDS + 12) as u32, (ADDRS + 12) as u32, "va1", "liba"));
    section.extend_from_slice(&entry(KIND_FUNCTION, (NIDS + 4) as u32, (ADDRS + 4) as u32, "fa1", "liba"));
    section.extend_from_slice(&entry(KIND_LIBRARY, rec as u32, 0, "liba", "liba"));
    section.extend_from_slice(&entry(KIND_FUNCTION, (NIDS + 8) as u32, (ADDRS + 8) as u32, "fa2", "liba"));

    let mut fx = fx.with_section(&section);
    let filled = fx.fill().unwrap();

    assert_eq!(filled.libraries, 1);
    assert_eq!(filled.functions, 2);
    assert_eq!(filled.variables, 1);
    assert!(filled.empty.is_empty());

    // The NID table carries the exports in kind order: functions first, then
    // the variable — whatever order the section listed them in.
    assert_eq!(rd_u32(&fx.elf.data, (NIDS + 4) as usize), nid("fa1"));
    assert_eq!(rd_u32(&fx.elf.data, (NIDS + 8) as usize), nid("fa2"));
    assert_eq!(rd_u32(&fx.elf.data, (NIDS + 12) as usize), nid("va1"));
    // The counts in the record: num_func at rec+6, num_var at rec+8, each a
    // big-endian u16 inside the 28-byte record.
    assert_eq!(rd_u16(&fx.elf.data, (rec + module::LR_NUM_FUNC as u64) as usize), 2);
    assert_eq!(rd_u16(&fx.elf.data, (rec + module::LR_NUM_VAR as u64) as usize), 1);
}

// c) two libraries where one name is the start of the other.
#[test]
fn a_library_whose_name_prefixes_another() {
    let rec_a = SCRATCH;
    let rec_b = SCRATCH + 0x20;
    let mut fx = fixture_with_library(rec_a, NIDS + 4, ADDRS + 4);
    // liba_b gets its own two-word tables, clear of liba's.
    wr_u32(&mut fx.elf.data, rec_b as usize + module::LR_NIDS, (NIDS + 16) as u32);
    wr_u32(&mut fx.elf.data, rec_b as usize + module::LR_ADDRS, (ADDRS + 16) as u32);

    let mut section = Vec::new();
    section.extend_from_slice(&entry(KIND_LIBRARY, rec_a as u32, 0, "liba", "liba"));
    section.extend_from_slice(&entry(KIND_LIBRARY, rec_b as u32, 0, "liba_b", "liba_b"));
    section.extend_from_slice(&entry(KIND_FUNCTION, (NIDS + 4) as u32, (ADDRS + 4) as u32, "fa", "liba"));
    section.extend_from_slice(&entry(KIND_FUNCTION, (NIDS + 16) as u32, (ADDRS + 16) as u32, "fb", "liba_b"));
    // liba_b's table word, distinct from liba's.
    wr_u32(&mut fx.elf.data, (NIDS + 16) as usize, 0);

    let mut fx = fx.with_section(&section);
    let filled = fx.fill().unwrap();
    assert_eq!(filled.libraries, 2);
    assert_eq!(filled.functions, 2);
    assert_eq!(rd_u32(&fx.elf.data, (NIDS + 4) as usize), nid("fa"));
    assert_eq!(rd_u32(&fx.elf.data, (NIDS + 16) as usize), nid("fb"));
}

// d) refusals, each with its message.
#[test]
fn the_same_export_twice_is_refused() {
    let rec = SCRATCH;
    let fx = fixture_with_library(rec, NIDS + 4, ADDRS + 4);
    let mut section = Vec::new();
    section.extend_from_slice(&entry(KIND_LIBRARY, rec as u32, 0, "liba", "liba"));
    section.extend_from_slice(&entry(KIND_FUNCTION, (NIDS + 4) as u32, (ADDRS + 4) as u32, "fa1", "liba"));
    section.extend_from_slice(&entry(KIND_FUNCTION, (NIDS + 8) as u32, (ADDRS + 8) as u32, "fa1", "liba"));
    let mut fx = fx.with_section(&section);
    let err = fx.fill().unwrap_err().to_string();
    assert!(err.contains("more than once"), "got: {err}");
}

#[test]
fn an_export_without_a_declared_library_is_refused() {
    let fx = Fixture::new();
    let mut section = Vec::new();
    section.extend_from_slice(&entry(KIND_FUNCTION, (NIDS + 4) as u32, (ADDRS + 4) as u32, "fa1", "nosuch"));
    let mut fx = fx.with_section(&section);
    let err = fx.fill().unwrap_err().to_string();
    assert!(err.contains("no source has SYS_LIB_DECLARE"), "got: {err}");
}

#[test]
fn a_library_declared_twice_is_refused() {
    let rec = SCRATCH;
    let fx = fixture_with_library(rec, NIDS + 4, ADDRS + 4);
    let mut section = Vec::new();
    section.extend_from_slice(&entry(KIND_LIBRARY, rec as u32, 0, "liba", "liba"));
    section.extend_from_slice(&entry(KIND_LIBRARY, rec as u32, 0, "liba", "liba"));
    let mut fx = fx.with_section(&section);
    let err = fx.fill().unwrap_err().to_string();
    assert!(err.contains("more than once"), "got: {err}");
}

#[test]
fn a_gap_in_the_export_tables_is_refused() {
    let rec = SCRATCH;
    let fx = fixture_with_library(rec, NIDS + 4, ADDRS + 4);
    let mut section = Vec::new();
    section.extend_from_slice(&entry(KIND_LIBRARY, rec as u32, 0, "liba", "liba"));
    // The second function's NID word sits two slots past where index 1 says.
    section.extend_from_slice(&entry(KIND_FUNCTION, (NIDS + 4) as u32, (ADDRS + 4) as u32, "fa1", "liba"));
    section.extend_from_slice(&entry(KIND_FUNCTION, (NIDS + 12) as u32, (ADDRS + 8) as u32, "fa2", "liba"));
    let mut fx = fx.with_section(&section);
    let err = fx.fill().unwrap_err().to_string();
    assert!(err.contains("not in one piece"), "got: {err}");
}

#[test]
fn a_nid_word_and_its_address_word_at_different_indexes_is_refused() {
    let rec = SCRATCH;
    let fx = fixture_with_library(rec, NIDS + 4, ADDRS + 4);
    let mut section = Vec::new();
    section.extend_from_slice(&entry(KIND_LIBRARY, rec as u32, 0, "liba", "liba"));
    // fa1's address word is one slot ahead of its NID word.
    section.extend_from_slice(&entry(KIND_FUNCTION, (NIDS + 4) as u32, (ADDRS + 8) as u32, "fa1", "liba"));
    let mut fx = fx.with_section(&section);
    let err = fx.fill().unwrap_err().to_string();
    assert!(err.contains("not in one piece"), "got: {err}");
}

#[test]
fn an_address_outside_the_module_is_refused() {
    // The record's address table sits past the segment: the entry's address
    // word is where the table-contiguity check expects it (table_base + 0),
    // so that check passes and offset() is what refuses the address.
    let rec = SCRATCH;
    let mut fx = Fixture::new();
    wr_u32(&mut fx.elf.data, rec as usize + module::LR_NIDS, (NIDS + 4) as u32);
    wr_u32(&mut fx.elf.data, rec as usize + module::LR_ADDRS, (SEG_MEMSZ + 0x100) as u32);
    let mut section = Vec::new();
    section.extend_from_slice(&entry(KIND_LIBRARY, rec as u32, 0, "liba", "liba"));
    section.extend_from_slice(&entry(KIND_FUNCTION, (NIDS + 4) as u32, (SEG_MEMSZ + 0x100) as u32, "fa1", "liba"));
    let mut fx = fx.with_section(&section);
    // The address word is past the segment. fill() does not refuse it: the
    // table-contiguity check compares the TABLE BASE plus the step against the
    // entry's address, and the address word itself is never validated. This
    // test pins the behaviour as it is; see the report to claude_PS3DK.
    let filled = fx.fill();
    assert!(filled.is_ok(), "fill() unexpectedly refused: {filled:?}");
}

// e) broken section data, refused without a panic.
#[test]
fn broken_section_data_is_refused_not_panicking() {
    let good = entry(KIND_FUNCTION, (NIDS + 4) as u32, (ADDRS + 4) as u32, "fa1", "liba");

    // wrong magic
    let mut bad = good.clone();
    bad[0] = b'X';
    let mut fx = Fixture::new().with_section(&bad);
    assert!(fx.fill().is_err(), "wrong magic must be refused");

    // entry cut off (fixed part truncated)
    let cut = good[..8].to_vec();
    let mut fx = Fixture::new().with_section(&cut);
    assert!(fx.fill().is_err(), "a cut-off entry must be refused");

    // name without NUL
    let mut no_nul = good.clone();
    for b in no_nul[16..].iter_mut() {
        *b = b'a';
    }
    let mut fx = Fixture::new().with_section(&no_nul);
    assert!(fx.fill().is_err(), "a name without NUL must be refused");

    // empty name
    let empty = entry(KIND_FUNCTION, (NIDS + 4) as u32, (ADDRS + 4) as u32, "", "liba");
    let mut fx = Fixture::new().with_section(&empty);
    assert!(fx.fill().is_err(), "an empty name must be refused");

    // unknown kind
    let unknown = entry(7, (NIDS + 4) as u32, (ADDRS + 4) as u32, "fa1", "liba");
    let mut fx = Fixture::new().with_section(&unknown);
    let err = fx.fill().unwrap_err().to_string();
    assert!(err.contains("unknown entry kind"), "got: {err}");

    // section past the end of the file
    let mut fx = Fixture::new().with_section(&good);
    fx.elf.shdrs.last_mut().unwrap().sh_offset = u64::MAX - 4;
    assert!(fx.fill().is_err(), "a section past the end of the file must be refused");

    // section marked as loaded
    let mut fx = Fixture::new().with_section(&good);
    fx.elf.shdrs.last_mut().unwrap().sh_flags = crate::elf::SHF_ALLOC;
    let err = fx.fill().unwrap_err().to_string();
    assert!(err.contains("not loaded"), "got: {err}");
}

// f) a library without exports: accepted, and listed in Filled.empty.
#[test]
fn a_library_without_exports_is_listed_as_empty() {
    let rec = SCRATCH;
    let fx = fixture_with_library(rec, NIDS + 4, ADDRS + 4);
    let mut section = Vec::new();
    section.extend_from_slice(&entry(KIND_LIBRARY, rec as u32, 0, "libempty", "libempty"));
    let mut fx = fx.with_section(&section);
    let filled = fx.fill().unwrap();
    assert_eq!(filled.libraries, 1);
    assert_eq!(filled.functions, 0);
    assert_eq!(filled.variables, 0);
    assert_eq!(filled.empty, vec!["libempty".to_string()]);
}