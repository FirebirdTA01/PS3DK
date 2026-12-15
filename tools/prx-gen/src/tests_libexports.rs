//! Unit tests for the source-declared exports (`SYS_LIB_DECLARE`,
//! `SYS_LIB_EXPORT`, `SYS_LIB_EXPORT_VAR`), which `libexports::fill` turns
//! into NIDs and counts after the link.
//!
//! The fixture mirrors what the macros emit: a `.ps3dk.lib_exports` section
//! of `PLE\x01` entries (magic, kind, at, addr_at, name NUL, library NUL,
//! zero pad to 4) whose `at` / `addr_at` are vaddrs inside the segment image
//! of `tests::synth_elf`, pointing at the library record and its two tables.

use super::libexports::{self, Filled, MAGIC};
use super::tests::{synth_elf, ADDRS, LIBENT, NAME_STR, NIDS, OPD, SEG_MEMSZ};
use crate::elf::{rd_u16, rd_u32, wr_u16, wr_u32, wr_u64, Elf, SHT_PROGBITS, SHDR_SIZE};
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
    /// build() re-parses the bytes from disk and reads the section header table
    /// by e_shnum, so the header must be written into the image and the count
    /// bumped, not only pushed onto the parsed vector (same approach as
    /// tests::synth_elf_with_tls).  Elf::parse resolves a section's name
    /// through the .shstrtab at e_shstrndx, keyed by sh_name, so the new
    /// section's name must live in the shstrtab and sh_name must point at it;
    /// otherwise the section is invisible on the re-parse and fill() sees none.
    /// The splice shifts the bytes after the shstrtab, so the section's own
    /// offset is recorded only after the name has been spliced in.
    fn with_section(mut self, data: &[u8]) -> Fixture {
        // Splice the section's name into the .shstrtab first.  The table is a
        // run of NUL-terminated strings whose offset is the byte length before
        // it, so the new name's offset is the table's current length.  Splicing
        // shifts the old section header table up, which is fine because we
        // rewrite the whole table at a fresh e_shoff below anyway.
        let shstrndx = self.elf.e_shstrndx as usize;
        let strtab_off = self.elf.shdrs[shstrndx].sh_offset as usize;
        let strtab_len = self.elf.shdrs[shstrndx].sh_size as usize;
        let name_off = strtab_len as u32;
        self.elf.data.splice(
            strtab_off + strtab_len..strtab_off + strtab_len,
            libexports::SECTION
                .as_bytes()
                .iter()
                .copied()
                .chain(std::iter::once(0u8)),
        );
        self.elf.shdrs[shstrndx].sh_size = (strtab_len + libexports::SECTION.len() + 1) as u64;

        // Now append the section data at the (possibly shifted) end of the image.
        let off = self.elf.data.len() as u64;
        self.elf.data.extend_from_slice(data);
        self.elf.shdrs.push(crate::elf::Shdr {
            name: libexports::SECTION.into(),
            sh_name: name_off,
            sh_type: SHT_PROGBITS,
            sh_flags: 0,
            sh_addr: 0,
            sh_offset: off,
            sh_size: data.len() as u64,
            sh_link: 0,
            sh_info: 0,
            sh_entsize: 0,
        });
        // Rewrite the section header table at a fresh, aligned e_shoff past the
        // image, then repoint the ELF header.
        let shdr_size = SHDR_SIZE;
        let shoff = (self.elf.data.len() + 7) & !7;
        self.elf
            .data
            .resize((shoff + self.elf.shdrs.len() * shdr_size) as usize, 0);
        for (i, sh) in self.elf.shdrs.iter().enumerate() {
            let at = shoff + i * shdr_size;
            let mut e = [0u8; SHDR_SIZE];
            wr_u32(&mut e, 0, sh.sh_name);
            wr_u32(&mut e, 4, sh.sh_type);
            wr_u64(&mut e, 8, sh.sh_flags);
            wr_u64(&mut e, 16, sh.sh_addr);
            wr_u64(&mut e, 24, sh.sh_offset);
            wr_u64(&mut e, 32, sh.sh_size);
            wr_u32(&mut e, 40, sh.sh_link);
            wr_u32(&mut e, 44, sh.sh_info);
            wr_u64(&mut e, 48, 1);
            wr_u64(&mut e, 56, sh.sh_entsize);
            self.elf.data[at..at + shdr_size].copy_from_slice(&e);
        }
        crate::elf::wr_u64(&mut self.elf.data, 40, shoff as u64); // e_shoff
        crate::elf::wr_u16(&mut self.elf.data, 60, self.elf.shdrs.len() as u16); // e_shnum
        self
    }

    fn fill(&mut self) -> anyhow::Result<Filled> {
        // fill() writes the NIDs and counts into `out`.  `out` was seeded from
        // the fixture's pre-splice image, so a section added by with_section()
        // would be lost when it is copied back; copy the CURRENT image in first
        // so the fill sees and preserves the spliced bytes.
        self.out = self.elf.data.clone();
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
    // The record's address table and the entry agree, so the contiguity check
    // passes and the range check is what refuses the address.  The second
    // address starts inside the segment and ends in file data behind it.
    for addr in [(SEG_MEMSZ + 0x100) as u32, (SEG_MEMSZ - 2) as u32] {
        let rec = SCRATCH;
        let mut fx = Fixture::new();
        wr_u32(&mut fx.elf.data, rec as usize + module::LR_NIDS, (NIDS + 4) as u32);
        wr_u32(&mut fx.elf.data, rec as usize + module::LR_ADDRS, addr);
        let mut section = Vec::new();
        section.extend_from_slice(&entry(KIND_LIBRARY, rec as u32, 0, "liba", "liba"));
        section.extend_from_slice(&entry(KIND_FUNCTION, (NIDS + 4) as u32, addr, "fa1", "liba"));
        let mut fx = fx.with_section(&section);
        let off = fx.elf.file_offset_of_vaddr((SEG_MEMSZ - 1) as u64).expect("last segment byte");
        assert!(off + 4 < fx.elf.data.len(), "the file must go on behind the segment");
        let err = fx.fill().unwrap_err().to_string();
        assert!(err.contains("is not inside the module"), "0x{addr:x}: {err}");
    }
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
// ---- read_exports / render_yaml over a filled module -----------------------
//
// These exercise the round trip the other way: a module whose tables were
// filled from a .ps3dk.lib_exports section is read back by
// exports::read_exports and rendered by exports::render_yaml.  The fixture
// writes the filled bytes to a real file so read_exports parses it as an ELF.

use super::tests::TempDir;

/// Build a fixture with one source-declared library, fill it, write the module
/// to a file and return (TempDir, path).  `exports` are (kind, name) pairs in
/// the order the section lists them; the record's tables are laid out so the
/// fill's contiguity check passes.
fn filled_module(tag: &str, lib: &str, exports: &[(u32, &str)]) -> (TempDir, std::path::PathBuf) {
    let dir = TempDir::new(tag);
    // read_exports walks the module's export record range (MI_EXPORTS_START..
    // MI_EXPORTS_END = LIBENT..LIBENT_END); the declared record must be one of
    // the slots it walks, or the fill's counts are invisible to it.
    let rec = LIBENT + 28;
    let mut fx = fixture_with_library(rec, NIDS + 4, ADDRS + 4);

    // The fill sorts the exports by (kind, at) and writes them to the record's
    // tables in that order: functions first, then variables.  Lay the tables
    // out to match: export i occupies NID word i and address word i.
    for i in 0..exports.len() {
        wr_u32(&mut fx.elf.data, (NIDS + 4 + 4 * i as u64) as usize, 0);
        wr_u32(&mut fx.elf.data, (ADDRS + 4 + 4 * i as u64) as usize, (OPD + 8 + 8 * i as u64) as u32);
    }

    // The section lists the exports in the order a compiler would emit them;
    // the at/addr_at fields must be where the SORTED order puts them.
    let mut sorted: Vec<(u32, u32, &str)> = exports
        .iter()
        .enumerate()
        .map(|(i, &(kind, name))| (kind, i as u32, name))
        .collect();
    sorted.sort_by_key(|&(kind, idx, _)| (kind, idx));

    let mut section = Vec::new();
    section.extend_from_slice(&entry(KIND_LIBRARY, rec as u32, 0, lib, lib));
    for &(kind, idx, name) in &sorted {
        let at = (NIDS + 4 + 4 * idx as u64) as u32;
        let addr_at = (ADDRS + 4 + 4 * idx as u64) as u32;
        section.extend_from_slice(&entry(kind, at, addr_at, name, lib));
    }

    let mut fx = fx.with_section(&section);
    fx.fill().expect("fill should succeed");
    // read_exports names a library from its export record's name string, which
    // the fixture's synth_elf fixes to "demo"; patch it to the library under
    // test so the read-back matches the declared name.
    let mut name = lib.as_bytes().to_vec();
    name.push(0);
    fx.elf.data[NAME_STR as usize..NAME_STR as usize + name.len()].copy_from_slice(&name);
    // read_exports reads a BUILT module: run the filled bytes through build()
    // the way build_fixture does, so the header, identity and p_paddr are real.
    let input = dir.join("in.elf");
    std::fs::write(&input, &fx.elf.data).unwrap();
    let out = dir.join("module.prx");
    crate::build::build(
        &input,
        &out,
        &crate::build::BuildOptions {
            name: Some(lib.to_string()),
            version: Some((1, 0)),
            attributes: Some(0),
            allow_unrelocated_module_info: false,
            quiet: true,
        },
    )
    .expect("build should succeed");
    (dir, out)
}

#[test]
fn read_exports_reports_functions_then_the_variable_with_its_kind() {
    let (_dir, out) = filled_module(
        "exp-var",
        "liba",
        &[
            (KIND_FUNCTION, "fa1"),
            (KIND_FUNCTION, "fa2"),
            (KIND_VARIABLE, "va1"),
        ],
    );
    let libs = crate::exports::read_exports(&out).expect("extraction");
    assert_eq!(libs.len(), 1);
    assert_eq!(libs[0].name, "liba");
    assert_eq!(
        libs[0].functions,
        vec![("fa1".to_string(), nid("fa1")), ("fa2".to_string(), nid("fa2"))]
    );
    assert_eq!(libs[0].variables, vec![("va1".to_string(), nid("va1"))]);

    let yaml = crate::exports::render_yaml(&libs[0]).unwrap();
    // Functions first, then the variable, which carries its kind.
    let f1 = yaml.find("name: fa1").expect("fa1");
    let f2 = yaml.find("name: fa2").expect("fa2");
    let v1 = yaml.find("name: va1").expect("va1");
    assert!(f1 < f2 && f2 < v1, "order: {yaml}");
    assert!(yaml.contains("kind: variable"), "the variable must carry its kind: {yaml}");
    // The functions carry no kind line (serde default).
    let fa1_block = &yaml[f1..f2];
    assert!(!fa1_block.contains("kind:"), "a function must not carry a kind: {fa1_block}");
}

#[test]
fn render_yaml_round_trips_through_nidgen() {
    let (_dir, out) = filled_module(
        "exp-roundtrip",
        "liba",
        &[(KIND_FUNCTION, "fa1"), (KIND_VARIABLE, "va1")],
    );
    let libs = crate::exports::read_exports(&out).unwrap();
    let yaml = crate::exports::render_yaml(&libs[0]).unwrap();

    let dir = TempDir::new("exp-roundtrip-load");
    let path = dir.join("lib.yml");
    std::fs::write(&path, &yaml).unwrap();
    let lib = nidgen::db::load_library(&path).expect("nidgen must parse the YAML");
    assert_eq!(lib.library, "liba");
    assert_eq!(lib.exports.len(), 2);
    let kinds: Vec<(&str, nidgen::db::ExportKind)> =
        lib.exports.iter().map(|e| (e.name.as_str(), e.kind)).collect();
    assert_eq!(
        kinds,
        vec![("fa1", nidgen::db::ExportKind::Function), ("va1", nidgen::db::ExportKind::Variable)]
    );
    assert_eq!(lib.exports[0].nid, nid("fa1"));
    assert_eq!(lib.exports[1].nid, nid("va1"));
}

#[test]
fn a_library_with_a_tls_variable_is_refused() {
    let dir = TempDir::new("exp-tls");
    let input = dir.join("in.elf");
    // A module whose library record counts one TLS variable.
    std::fs::write(&input, synth_elf((module::LIB_ATTR_MANAGEMENT, module::LIB_ATTR_LIBRARY), &[])).unwrap();
    let mut data = std::fs::read(&input).unwrap();
    // The second record (the library) is at LIBENT + 28.
    let rec = (LIBENT + 28) as usize;
    // num_tlsvar lives at LR_NUM_TLSVAR inside the record.
    let tls = module::LR_NUM_TLSVAR as u16;
    let cur = ((data[rec + tls as usize] as u16) << 8) | data[rec + tls as usize + 1] as u16;
    let want = cur + 1;
    data[rec + tls as usize] = (want >> 8) as u8;
    data[rec + tls as usize + 1] = (want & 0xFF) as u8;
    crate::elf::wr_u16(&mut data, 16, crate::elf::ET_SCE_PPURELEXEC);
    // A built module carries the module-info offset in PHDR[0].p_paddr (build()
    // stamps it); the fixture's raw image has 0, which read_exports refuses as
    // "no module info" before it ever sees the TLS count.  Patch it the way the
    // tool would: PHDR[0].p_paddr = MI_ADDR for this fixture's layout.
    let phoff = crate::elf::rd_u64(&data, 32) as usize;
    crate::elf::wr_u64(&mut data, phoff + 24, super::tests::MI_ADDR);
    let prx = dir.join("m.prx");
    std::fs::write(&prx, &data).unwrap();
    let err = crate::exports::read_exports(&prx).unwrap_err().to_string();
    assert!(err.contains("TLS variable"), "got: {err}");
}

#[test]
fn a_symbol_at_the_same_address_does_not_rename_a_declared_export() {
    // The fixture's symtab already names the address OPD+8 as "prx_add"; the
    // source-declared section names the same NID word "fa1".  The declared
    // name must win.
    let (_dir, out) = filled_module("exp-shadow", "liba", &[(KIND_FUNCTION, "fa1")]);
    let libs = crate::exports::read_exports(&out).unwrap();
    assert_eq!(libs[0].functions, vec![("fa1".to_string(), nid("fa1"))]);
}
