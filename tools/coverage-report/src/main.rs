//! coverage-report — platform ABI vs our install tree API coverage.
//!
//! Takes (a) the NID database under `tools/nidgen/nids/extracted/`, which is
//! the ground truth of what symbols the system stub archives export per
//! library; and (b) our install tree (`stage/ps3dev/{ppu,psl1ght}/lib/*.a`,
//! optionally `stage/ps3dev/ppu/powerpc64-ps3-elf/lib/*.a`).  Emits a
//! Markdown report comparing the two.
//!
//! The comparison is by symbol name, with an optional alias table for
//! PSL1GHT-style renames (`sys_lwmutex_lock` → `sysLwMutexLock`,
//! `cellMsgDialogOpen` → `msgDialogOpen`, ...).  The alias YAML at
//! `tools/nidgen/nids/aliases.yaml` is authoritative; `--suggest-aliases`
//! regenerates a candidate YAML from the current install tree by applying
//! the rename rules described in `suggest_aliases()` below.

use anyhow::{Context, Result};
use clap::Parser;
use object::elf::FileHeader64;
use object::read::elf::{ElfFile, FileHeader};
use object::{Endianness, Object, ObjectSymbol};
use serde::{Deserialize, Serialize};
use std::collections::{BTreeMap, BTreeSet};
use std::fs::File;
use std::io::Read;
use std::path::{Path, PathBuf};
use walkdir::WalkDir;

#[derive(Parser)]
#[command(
    name = "coverage-report",
    version = ps3dk_version::VERSION,
    about = "Platform ABI vs our install tree coverage matrix"
)]
struct Cli {
    /// Directory of extracted reference NID YAMLs (tools/nidgen/nids/extracted/).
    #[arg(long)]
    nid_db: PathBuf,

    /// Install tree root to scan for .a archives (typically stage/ps3dev).
    #[arg(long)]
    install: PathBuf,

    /// Output Markdown path.
    #[arg(long, default_value = "docs/coverage.md")]
    output: PathBuf,

    /// List this many missing symbols per library (default 500, 0 = unlimited).
    #[arg(long, default_value = "500")]
    list_missing: usize,

    /// Optional alias map YAML (PSL1GHT-rename → the platform ABI-name).  If the file
    /// is absent the tool runs without aliases.
    #[arg(long, default_value = "tools/nidgen/nids/aliases.yaml")]
    alias_map: PathBuf,

    /// If set, ignore --output and instead write a candidate alias YAML to
    /// this path by applying algorithmic PSL1GHT-rename rules.  Used to
    /// bootstrap or refresh the alias map.
    #[arg(long)]
    suggest_aliases: Option<PathBuf>,
}

/// YAML form of the alias map.  One entry per reference-the platform ABI symbol
/// that a PSL1GHT-style rename resolves for.  A single canonical name may
/// have multiple aliases.
#[derive(Debug, Default, Serialize, Deserialize)]
struct AliasMap {
    /// Canonical the platform ABI name → list of names that satisfy its coverage.
    #[serde(default)]
    aliases: BTreeMap<String, Vec<String>>,
}

impl AliasMap {
    fn load(path: &Path) -> Result<Option<Self>> {
        if !path.exists() {
            return Ok(None);
        }
        let text = std::fs::read_to_string(path)
            .with_context(|| format!("reading {}", path.display()))?;
        let map: AliasMap = serde_yaml::from_str(&text)
            .with_context(|| format!("parsing {}", path.display()))?;
        Ok(Some(map))
    }

    /// Returns the first alias that is defined in `ours`, if any.
    fn resolve<'a>(&'a self, cell_sdk_name: &str, ours: &BTreeMap<String, Vec<PathBuf>>) -> Option<&'a str> {
        self.aliases
            .get(cell_sdk_name)?
            .iter()
            .find(|alias| ours.contains_key(alias.as_str()))
            .map(String::as_str)
    }
}

fn main() -> Result<()> {
    let cli = Cli::parse();

    let cell_sdk_libs = load_cell_sdk_db(&cli.nid_db)?;
    let our_symbols = scan_install_tree(&cli.install)?;

    if let Some(path) = cli.suggest_aliases.as_ref() {
        let suggestions = suggest_aliases(&cell_sdk_libs, &our_symbols);
        let yaml = serde_yaml::to_string(&suggestions)?;
        if let Some(parent) = path.parent() {
            if !parent.as_os_str().is_empty() {
                std::fs::create_dir_all(parent)
                    .with_context(|| format!("creating {}", parent.display()))?;
            }
        }
        std::fs::write(path, yaml)
            .with_context(|| format!("writing {}", path.display()))?;
        eprintln!(
            "wrote {} ({} candidate aliases)",
            path.display(),
            suggestions.aliases.len()
        );
        return Ok(());
    }

    let aliases = AliasMap::load(&cli.alias_map)?;
    if aliases.is_none() {
        eprintln!("note: alias map {} not found — running raw-name coverage", cli.alias_map.display());
    }

    let report = render_report(&cell_sdk_libs, &our_symbols, aliases.as_ref(), cli.list_missing);
    if let Some(parent) = cli.output.parent() {
        if !parent.as_os_str().is_empty() {
            std::fs::create_dir_all(parent)
                .with_context(|| format!("creating {}", parent.display()))?;
        }
    }
    std::fs::write(&cli.output, report)
        .with_context(|| format!("writing {}", cli.output.display()))?;
    eprintln!("wrote {}", cli.output.display());
    Ok(())
}

/// Generate algorithmic PSL1GHT-style rename candidates for every the platform ABI
/// symbol and check them against the install tree.  Rules applied:
///
///   R1. `_sys_<snake>` → `sys<CamelSnake>`   (drop leading `_`, `_x` → `X`)
///   R2. `sys_<snake>`  → `sys<CamelSnake>`
///   R3. `cell<CamelRest>` → `<camelRest>`    (strip `cell`, lower first letter)
///   R4. `cell_<snake>`  → `<CamelSnake>`
///
/// Emits only aliases that match at least one symbol in `ours`.  The caller
/// reviews the output before committing.
fn suggest_aliases(cell_sdk_libs: &[CellSdkLibrary], ours: &BTreeMap<String, Vec<PathBuf>>) -> AliasMap {
    let mut map = AliasMap::default();

    for lib in cell_sdk_libs {
        for cell_sdk_name in lib.exports.keys() {
            if ours.contains_key(cell_sdk_name.as_str()) {
                continue; // already matches by exact name
            }
            let candidates = rename_candidates(cell_sdk_name);
            let resolved: Vec<String> = candidates
                .into_iter()
                .filter(|c| ours.contains_key(c.as_str()))
                .collect();
            if !resolved.is_empty() {
                map.aliases.insert(cell_sdk_name.clone(), resolved);
            }
        }
    }

    map
}

fn rename_candidates(cell_sdk_name: &str) -> Vec<String> {
    let mut out = Vec::new();

    // R1 / R2: sys prefix variants → lowerCamelCase starting with "sys".
    let trimmed = cell_sdk_name.strip_prefix('_').unwrap_or(cell_sdk_name);
    if let Some(rest) = trimmed.strip_prefix("sys_") {
        let camel = snake_to_upper_camel(rest);
        out.push(format!("sys{camel}"));
    }

    // R3: cell prefix → lower-first-letter.
    if let Some(rest) = cell_sdk_name.strip_prefix("cell") {
        if let Some(c) = rest.chars().next() {
            if c.is_ascii_uppercase() {
                let mut s = String::with_capacity(rest.len());
                s.push(c.to_ascii_lowercase());
                s.extend(rest.chars().skip(1));
                out.push(s);
            }
        }
    }

    // R4: cell_snake_case → CamelCase (uppercase first letter).
    if let Some(rest) = cell_sdk_name.strip_prefix("cell_") {
        out.push(snake_to_upper_camel(rest));
    }

    out
}

fn snake_to_upper_camel(snake: &str) -> String {
    let mut out = String::with_capacity(snake.len());
    let mut up = true;
    for c in snake.chars() {
        if c == '_' {
            up = true;
            continue;
        }
        if up {
            out.extend(c.to_uppercase());
            up = false;
        } else {
            out.push(c);
        }
    }
    out
}

#[derive(Clone)]
/// A single the platform ABI library loaded from an extracted YAML.
struct CellSdkLibrary {
    name: String,                          // e.g. "audio"
    archive_filename: String,              // e.g. "libaudio_stub"
    exports: BTreeMap<String, u32>,        // name -> NID
    variables: BTreeSet<String>,           // exports that are module variables
    impl_counts: ImplCounts,               // how many of each status across exports
}

#[derive(Debug, Default, Clone, Copy)]
struct ImplCounts {
    unknown: usize,
    stub: usize,
    r#impl: usize,
    verified: usize,
}

impl ImplCounts {
    fn tally(&mut self, status: nidgen::db::ImplStatus) {
        use nidgen::db::ImplStatus::*;
        match status {
            Unknown => self.unknown += 1,
            Stub => self.stub += 1,
            Impl => self.r#impl += 1,
            Verified => self.verified += 1,
        }
    }

    fn add(&mut self, other: &ImplCounts) {
        self.unknown += other.unknown;
        self.stub += other.stub;
        self.r#impl += other.r#impl;
        self.verified += other.verified;
    }
}

/// Load all YAMLs under `dir`, one CellSdkLibrary per file.
fn load_cell_sdk_db(dir: &Path) -> Result<Vec<CellSdkLibrary>> {
    let mut libs = Vec::new();

    for entry in std::fs::read_dir(dir)
        .with_context(|| format!("reading {}", dir.display()))?
    {
        let entry = entry?;
        let path = entry.path();
        if path.extension().and_then(|s| s.to_str()) != Some("yaml") {
            continue;
        }
        let lib = nidgen::db::load_library(&path)
            .with_context(|| format!("parsing {}", path.display()))?;

        let exports: BTreeMap<String, u32> = lib
            .exports
            .iter()
            .map(|e| (e.name.clone(), e.nid))
            .collect();

        // Module variables are imported through a slot: the stub defines
        // `<name>_vslot` and the header reads the variable through it.
        let variables: BTreeSet<String> = lib
            .exports
            .iter()
            .filter(|e| e.kind == nidgen::db::ExportKind::Variable)
            .map(|e| e.name.clone())
            .collect();

        let mut impl_counts = ImplCounts::default();
        for e in &lib.exports {
            impl_counts.tally(e.impl_status);
        }

        let archive_filename = path
            .file_stem()
            .and_then(|s| s.to_str())
            .unwrap_or(&lib.library)
            .to_owned();

        libs.push(CellSdkLibrary {
            name: lib.library,
            archive_filename,
            exports,
            variables,
            impl_counts,
        });
    }

    // Sort by (library name, archive filename).  name alone is not a key: the
    // platform-ABI database carries several duplicate library names across
    // distinct stub archives (cellPhotoUtility is libsysutil_photo_stub AND
    // libsysutil_photo_export_stub; cellSysutil is libsysutil_stub AND
    // libsysutil_audio_out_stub; cell_FreeType2 is libfreetypeTT_stub AND
    // libfreetype_stub).  With a name-only sort the tie order depended on
    // read_dir() / filesystem walk order, so two builds of the same tree
    // emitted different row orderings.  archive_filename is the second key,
    // making the order a pure function of the tree.
    libs.sort_unstable_by(|a, b| compare_cell_libs(a, b));
    Ok(libs)
}

fn compare_cell_libs(a: &CellSdkLibrary, b: &CellSdkLibrary) -> std::cmp::Ordering {
    a.name
        .cmp(&b.name)
        .then_with(|| a.archive_filename.cmp(&b.archive_filename))
}

/// Every global defined symbol from every `.a` archive under `root`, with the
/// archive path that defined it (for debugging / reverse lookup).
type OurSymbols = BTreeMap<String, Vec<PathBuf>>;

fn scan_install_tree(root: &Path) -> Result<OurSymbols> {
    let mut out: OurSymbols = BTreeMap::new();

    for entry in WalkDir::new(root).follow_links(true).into_iter().filter_map(Result::ok) {
        let path = entry.path();
        if !path.is_file() {
            continue;
        }
        if path.extension().and_then(|s| s.to_str()) != Some("a") {
            continue;
        }

        let syms = match scan_archive(path) {
            Ok(s) => s,
            Err(e) => {
                eprintln!("warn: skipping {}: {e}", path.display());
                continue;
            }
        };
        for s in syms {
            out.entry(s).or_default().push(path.to_owned());
        }
    }

    Ok(out)
}

/// Global defined symbols from every ELF member of one `.a` archive.
fn scan_archive(archive_path: &Path) -> Result<BTreeSet<String>> {
    let file = File::open(archive_path)
        .with_context(|| format!("opening {}", archive_path.display()))?;
    let mut archive = ar::Archive::new(file);

    let mut symbols = BTreeSet::new();

    while let Some(entry) = archive.next_entry() {
        let mut entry = entry.with_context(|| format!("reading member of {}", archive_path.display()))?;

        // Archive symbol table / file index / strtab members start with `/`.
        let id = std::str::from_utf8(entry.header().identifier()).unwrap_or("");
        if id.starts_with('/') || id == "//" {
            let _ = entry.read_to_end(&mut Vec::new());
            continue;
        }

        let mut data = Vec::with_capacity(entry.header().size() as usize);
        if entry.read_to_end(&mut data).is_err() {
            continue;
        }
        if data.len() < 16 {
            continue;
        }

        // Archive may contain non-ELF members (e.g. .specs, .ld scripts in some
        // toolchains).  Try ELF parse; on any error, silently skip the member.
        let Ok(header) = FileHeader64::<Endianness>::parse(data.as_slice()) else {
            continue;
        };
        let Ok(endian) = header.endian() else { continue };
        if endian != Endianness::Big {
            continue;
        }
        let Ok(elf) = ElfFile::<'_, FileHeader64<Endianness>>::parse(data.as_slice()) else {
            continue;
        };

        for sym in elf.symbols() {
            if !sym.is_global() {
                continue;
            }
            if sym.is_undefined() {
                continue;
            }
            let Ok(name) = sym.name() else { continue };
            if name.is_empty() {
                continue;
            }
            // PPC64 ELFv1: the function-descriptor form of each function has a
            // dot-prefixed alias (e.g. `.cellPadInit`).  Skip those; the
            // descriptor form (`cellPadInit`) is the canonical exported name.
            if name.starts_with('.') {
                continue;
            }
            symbols.insert(name.to_owned());
        }
    }

    Ok(symbols)
}

// ---- rendering ----------------------------------------------------------

/// A module variable counts as covered when our install defines its import
/// slot (`<name>_vslot`): nidgen's stubs import a variable through that slot
/// and the SDK header reads the variable through it.  Functions never match.
fn variable_slot_covered(
    name: &str,
    variables: &BTreeSet<String>,
    our: &BTreeMap<String, Vec<PathBuf>>,
) -> bool {
    variables.contains(name) && our.contains_key(&format!("{name}_vslot"))
}

fn render_report(
    cell_sdk_libs: &[CellSdkLibrary],
    our: &OurSymbols,
    aliases: Option<&AliasMap>,
    list_missing: usize,
) -> String {
    use std::fmt::Write;

    // Whether a name is a variable is a property of the export in ITS
    // library: a same-named function elsewhere never matches through a slot.
    let is_covered = |lib: &CellSdkLibrary, name: &str| -> bool {
        if our.contains_key(name) {
            return true;
        }
        if variable_slot_covered(name, &lib.variables, our) {
            return true;
        }
        if let Some(a) = aliases {
            if a.resolve(name, our).is_some() {
                return true;
            }
        }
        false
    };

    let mut out = String::new();

    // Totals.
    let cell_sdk_total: usize = cell_sdk_libs.iter().map(|l| l.exports.len()).sum();
    let exact_total: usize = cell_sdk_libs
        .iter()
        .map(|l| l.exports.keys().filter(|n| our.contains_key(n.as_str())).count())
        .sum();
    let covered_total: usize = cell_sdk_libs
        .iter()
        .map(|l| l.exports.keys().filter(|n| is_covered(l, n)).count())
        .sum();
    let pct = if cell_sdk_total == 0 { 0.0 } else { 100.0 * covered_total as f64 / cell_sdk_total as f64 };
    let via_alias = covered_total.saturating_sub(exact_total);

    writeln!(out, "# PS3 SDK Coverage Report").ok();
    writeln!(out).ok();
    writeln!(
        out,
        "Platform ABI symbols vs our install tree.  Primary diff is by \
         exact symbol name, backed by `tools/nidgen/nids/aliases.yaml` for \
         PSL1GHT-style renames (`sys_lwmutex_lock` → `sysLwMutexLock`, \
         `cellMsgDialogOpen` → `msgDialogOpen`, ...).  Alias entries are \
         regenerated by `coverage-report --suggest-aliases` and are \
         load-bearing: a candidate only commits if it actually resolves to a \
         symbol in the install tree."
    )
    .ok();
    writeln!(out).ok();
    let mut impl_total = ImplCounts::default();
    for lib in cell_sdk_libs {
        impl_total.add(&lib.impl_counts);
    }

    writeln!(out, "## Summary").ok();
    writeln!(out, "- Libraries tracked: **{}**", cell_sdk_libs.len()).ok();
    writeln!(out, "- platform ABI exports total: **{cell_sdk_total}**").ok();
    writeln!(
        out,
        "- Covered by our install tree: **{covered_total}** ({pct:.1}%) — \
         {exact_total} by exact name, {via_alias} via alias or variable slot"
    )
    .ok();
    writeln!(out, "- Our install tree exports: **{}** (all archives, deduplicated)", our.len()).ok();
    if let Some(a) = aliases {
        writeln!(out, "- Alias map entries loaded: **{}**", a.aliases.len()).ok();
    } else {
        writeln!(out, "- Alias map: *not loaded*").ok();
    }
    writeln!(
        out,
        "- Impl status (per YAML annotations): unknown {} · stub {} · impl {} · verified {}",
        impl_total.unknown, impl_total.stub, impl_total.r#impl, impl_total.verified
    )
    .ok();
    writeln!(out).ok();

    // Per-library matrix.
    writeln!(out, "## Per-library coverage").ok();
    writeln!(out).ok();
    writeln!(out, "| Library | platform ABI exports | Exact | Alias | Total | % |").ok();
    writeln!(out, "|---|---:|---:|---:|---:|---:|").ok();
    for lib in cell_sdk_libs {
        let exact = lib.exports.keys().filter(|n| our.contains_key(n.as_str())).count();
        let covered = lib.exports.keys().filter(|n| is_covered(lib, n)).count();
        let alias_only = covered.saturating_sub(exact);
        let pct = if lib.exports.is_empty() {
            0.0
        } else {
            100.0 * covered as f64 / lib.exports.len() as f64
        };
        writeln!(
            out,
            "| `{}` | {} | {} | {} | {} | {:.1}% |",
            lib.archive_filename,
            lib.exports.len(),
            exact,
            alias_only,
            covered,
            pct
        )
        .ok();
    }
    writeln!(out).ok();

    // Missing by library.
    writeln!(out, "## Missing symbols by library").ok();
    writeln!(out).ok();
    for lib in cell_sdk_libs {
        let missing: Vec<(&String, u32)> = lib
            .exports
            .iter()
            .filter(|(name, _)| !is_covered(lib, name))
            .map(|(name, nid)| (name, *nid))
            .collect();
        if missing.is_empty() {
            continue;
        }
        writeln!(
            out,
            "### `{}` ({} / {} missing)",
            lib.archive_filename,
            missing.len(),
            lib.exports.len()
        )
        .ok();
        writeln!(out).ok();
        writeln!(out, "```").ok();
        let cap = if list_missing == 0 { missing.len() } else { list_missing.min(missing.len()) };
        for (name, nid) in &missing[..cap] {
            writeln!(out, "0x{:08x}  {}", nid, name).ok();
        }
        if cap < missing.len() {
            writeln!(out, "... ({} more)", missing.len() - cap).ok();
        }
        writeln!(out, "```").ok();
        writeln!(out).ok();
    }

    out
}

#[cfg(test)]
mod tests {
    use super::*;

    fn lib(name: &str, archive: &str) -> CellSdkLibrary {
        CellSdkLibrary {
            name: name.to_string(),
            archive_filename: archive.to_string(),
            exports: BTreeMap::new(),
            variables: BTreeSet::new(),
            impl_counts: ImplCounts::default(),
        }
    }

    #[test]
    fn variable_is_covered_by_its_slot_only() {
        let mut ours: BTreeMap<String, Vec<PathBuf>> = BTreeMap::new();
        ours.insert("sys_prx_version_vslot".to_string(), vec![]);
        ours.insert("plainFunc_vslot".to_string(), vec![]);
        let vars: BTreeSet<String> = ["sys_prx_version", "gMissing"].iter().map(|s| s.to_string()).collect();
        assert!(variable_slot_covered("sys_prx_version", &vars, &ours));
        // A variable whose slot is not in the install is not covered.
        assert!(!variable_slot_covered("gMissing", &vars, &ours));
        // A function never counts through a _vslot symbol.
        assert!(!variable_slot_covered("plainFunc", &vars, &ours));
    }

    #[test]
    fn variable_status_is_per_library() {
        // Library A exports `dup` as a variable, library B as a function; the
        // install defines only dup_vslot.  Only A's export is covered.
        let mut ours: BTreeMap<String, Vec<PathBuf>> = BTreeMap::new();
        ours.insert("dup_vslot".to_string(), vec![]);
        let mut a = lib("a", "liba_stub");
        a.exports.insert("dup".to_string(), 1);
        a.variables.insert("dup".to_string());
        let mut b = lib("b", "libb_stub");
        b.exports.insert("dup".to_string(), 2);
        assert!(variable_slot_covered("dup", &a.variables, &ours));
        assert!(!variable_slot_covered("dup", &b.variables, &ours));
        let report = render_report(&[a, b], &ours, None, 100);
        assert!(report.contains("| `liba_stub` | 1 | 0 | 1 | 1 | 100.0% |"), "{report}");
        assert!(report.contains("| `libb_stub` | 1 | 0 | 0 | 0 | 0.0% |"), "{report}");
    }

    use std::cmp::Ordering;

    /// The real duplicate-name cases in the platform-ABI database
    /// (cellPhotoUtility, cellSysutil, cell_FreeType2) must sort by archive
    /// filename within a name, and by name across names.  The comparator is
    /// the single function the sort key goes through, so asserting on it
    /// directly is the guarantee.
    #[test]
    fn duplicate_name_ties_sort_by_archive_filename() {
        let photo_a = lib("cellPhotoUtility", "libsysutil_photo_export_stub");
        let photo_b = lib("cellPhotoUtility", "libsysutil_photo_stub");
        let sys_a = lib("cellSysutil", "libsysutil_audio_out_stub");
        let sys_b = lib("cellSysutil", "libsysutil_stub");
        let ft_a = lib("cell_FreeType2", "libfreetypeTT_stub");
        let ft_b = lib("cell_FreeType2", "libfreetype_stub");

        // Within a name, archive filename is the tie-breaker (byte order):
        //   photo_export_stub < photo_stub      ('_' 95 < 'e' 101)
        //   audio_out_stub    < stub            ('a' < 's')
        //   freetypeTT_stub   < freetype_stub   ('T' 84 < '_' 95)
        assert_eq!(compare_cell_libs(&photo_a, &photo_b), Ordering::Less);
        assert_eq!(compare_cell_libs(&photo_b, &photo_a), Ordering::Greater);
        assert_eq!(compare_cell_libs(&sys_a, &sys_b), Ordering::Less);
        assert_eq!(compare_cell_libs(&sys_b, &sys_a), Ordering::Greater);
        assert_eq!(compare_cell_libs(&ft_a, &ft_b), Ordering::Less);
        assert_eq!(compare_cell_libs(&ft_b, &ft_a), Ordering::Greater);

        // Across names, name dominates archive filename:
        //   cellPhotoUtility < cellSysutil < cell_FreeType2
        //   ('P' 80 < 'S' 83 < '_' 95)
        assert_eq!(compare_cell_libs(&photo_a, &sys_a), Ordering::Less);
        assert_eq!(compare_cell_libs(&sys_a, &ft_a), Ordering::Less);
        assert_eq!(compare_cell_libs(&photo_a, &ft_a), Ordering::Less);
        assert_eq!(compare_cell_libs(&sys_b, &photo_b), Ordering::Greater);

        // A whole family sorts by name even when its archive filename is
        // lexicographically before/after the other family's.
        let high_name = lib("cell_FreeType2", "aa_zz");
        let low_name = lib("cellPhotoUtility", "zz_aa");
        assert_eq!(compare_cell_libs(&high_name, &low_name), Ordering::Greater);

        // The key guarantee: tie order is a pure function of the tree,
        // independent of input (walk/read) order.  Feed the same libraries in
        // one direction, then reversed; the resulting order must be identical.
        let base: Vec<CellSdkLibrary> = vec![
            lib("cellSysutil", "libsysutil_stub"),
            lib("cellPhotoUtility", "libsysutil_photo_export_stub"),
            lib("cell_FreeType2", "libfreetypeTT_stub"),
            lib("cellSysutil", "libsysutil_audio_out_stub"),
            lib("cellPhotoUtility", "libsysutil_photo_stub"),
            lib("cell_FreeType2", "libfreetype_stub"),
        ];
        let mut forward = base.clone();
        forward.sort_unstable_by(compare_cell_libs);
        let mut backward = base.clone();
        backward.reverse();
        backward.sort_unstable_by(compare_cell_libs);

        let keys_of = |v: &Vec<CellSdkLibrary>| {
            v.iter().map(|l| format!("{}/{}", l.name, l.archive_filename)).collect::<Vec<_>>()
        };
        let keys = keys_of(&forward);
        assert_eq!(keys, keys_of(&backward), "forward vs reversed input must sort identically");
        assert_eq!(
            keys,
            vec![
                "cellPhotoUtility/libsysutil_photo_export_stub",
                "cellPhotoUtility/libsysutil_photo_stub",
                "cellSysutil/libsysutil_audio_out_stub",
                "cellSysutil/libsysutil_stub",
                "cell_FreeType2/libfreetypeTT_stub",
                "cell_FreeType2/libfreetype_stub",
            ]
        );
    }
}
