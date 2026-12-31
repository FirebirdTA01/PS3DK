//! `prx-gen link` — the linker behind `gcc -mprx`.
//!
//! The compiler driver runs this in place of `collect2`, with the arguments
//! `collect2` would get.  One call then does what a module needs:
//!
//!   1. `collect2` links a fixed image and keeps its relocations (`-q`),
//!   2. `build` turns it into the module and `check` reads it back,
//!   3. with `-z genstub`, every library the module declares with
//!      `SYS_LIB_DECLARE` gets a stub archive `<library>_stub.a` in the
//!      current folder.
//!
//! `-z genstub` without `-z genprx` writes only the archives.  Two modules
//! that call each other are built that way: the archives exist before either
//! module does, so undefined symbols are accepted in that link.

use anyhow::{bail, Context, Result};
use std::path::{Path, PathBuf};
use std::process::Command;

use crate::build::{self, BuildOptions};
use crate::check;
use crate::elf::Elf;
use crate::libexports::{self, Kind};
use nidgen::db::{Export, ExportKind, ImplStatus, Library};
use nidgen::AbiMode;

/// The arguments, divided into what is ours and what the linker gets.
#[derive(Debug, Default, PartialEq, Eq)]
pub struct Request {
    pub output: Option<PathBuf>,
    pub module: bool,
    pub stubs: bool,
    pub linker: Vec<String>,
}

pub fn parse(args: &[String]) -> Result<Request> {
    let mut r = Request::default();
    let mut gen_module = false;
    let mut it = args.iter();
    while let Some(a) = it.next() {
        let keyword = match a.as_str() {
            "-o" => {
                r.output = Some(it.next().context("-o needs a file name")?.into());
                continue;
            }
            "-z" => it.next().context("-z needs a keyword")?.as_str(),
            _ if a.starts_with("-z") && !a.starts_with("-z=") => &a[2..],
            _ => {
                r.linker.push(a.clone());
                continue;
            }
        };
        match keyword {
            "genprx" => gen_module = true,
            "genstub" => r.stubs = true,
            "genentry" => bail!(
                "-zgenentry is not supported: an executable that exports functions needs \
                 no separate entry table source in this SDK"
            ),
            "gc-sections" => r.linker.push("--gc-sections".into()),
            // Every export goes into the archive, so there is no level to
            // choose, and the linked branches are right already.
            "fix-rel24" => {}
            _ if keyword.starts_with("level=") => {}
            _ => r.linker.extend(["-z".to_string(), keyword.to_string()]),
        }
    }
    r.module = gen_module || !r.stubs;
    Ok(r)
}

/// Expand `@file` the way the GNU tools do: white space separates, quotes
/// group, a backslash takes the next character as it is.
pub fn expand(args: Vec<String>) -> Result<Vec<String>> {
    let mut out = Vec::new();
    for a in args {
        match a.strip_prefix('@') {
            Some(file) if Path::new(file).is_file() => {
                let text = std::fs::read_to_string(file).with_context(|| format!("reading {file}"))?;
                out.extend(expand(split(&text))?);
            }
            _ => out.push(a),
        }
    }
    Ok(out)
}

fn split(text: &str) -> Vec<String> {
    let mut out = Vec::new();
    let mut word: Option<String> = None;
    let mut quote = None;
    let mut chars = text.chars();
    while let Some(c) = chars.next() {
        match (quote, c) {
            (_, '\\') => {
                if let Some(next) = chars.next() {
                    word.get_or_insert_with(String::new).push(next);
                }
            }
            (Some(q), _) if c == q => quote = None,
            (Some(_), _) => word.get_or_insert_with(String::new).push(c),
            (None, '"' | '\'') => {
                quote = Some(c);
                word.get_or_insert_with(String::new);
            }
            (None, _) if c.is_whitespace() => out.extend(word.take()),
            (None, _) => word.get_or_insert_with(String::new).push(c),
        }
    }
    out.extend(word);
    out
}

/// One library per `SYS_LIB_DECLARE`, for the stub generator.
pub fn libraries(elf: &Elf) -> Result<Vec<Library>> {
    let entries = libexports::read_entries(elf)?;
    for e in entries.iter().filter(|e| e.kind != Kind::Library) {
        if !entries.iter().any(|l| l.kind == Kind::Library && l.library == e.library) {
            bail!(
                "'{}' is exported from library '{}', but no source has SYS_LIB_DECLARE({}, ...)",
                e.name, e.library, e.library
            );
        }
    }
    Ok(entries
        .iter()
        .filter(|e| e.kind == Kind::Library)
        .map(|lib| {
            let mut exports: Vec<_> = entries
                .iter()
                .filter(|e| e.kind != Kind::Library && e.library == lib.library)
                .collect();
            exports.sort_by_key(|e| (e.kind, e.at));
            Library {
                library: lib.library.clone(),
                version: 1,
                module: lib.library.clone(),
                archive_name: None,
                import_attributes: None,
                exports: exports
                    .into_iter()
                    .map(|e| Export {
                        name: e.name.clone(),
                        nid: nidgen::nid::fnid(&e.name),
                        fnid: None,
                        signature: String::new(),
                        kind: if e.kind == Kind::Variable { ExportKind::Variable } else { ExportKind::Function },
                        ordinal: None,
                        notes: None,
                        aliases: Vec::new(),
                        impl_status: ImplStatus::Unknown,
                    })
                    .collect(),
                imports: Vec::new(),
            }
        })
        .collect())
}

/// The folders the driver searches for its programs.
fn program_dirs() -> Vec<PathBuf> {
    let mut dirs: Vec<PathBuf> = std::env::var_os("COMPILER_PATH")
        .map(|p| std::env::split_paths(&p).collect())
        .unwrap_or_default();
    if let Some(own) = std::env::current_exe().ok().as_deref().and_then(Path::parent) {
        dirs.push(own.to_path_buf());
    }
    dirs
}

fn find_program(dirs: &[PathBuf], name: &str) -> Result<PathBuf> {
    let file = format!("{name}{}", std::env::consts::EXE_SUFFIX);
    dirs.iter()
        .map(|d| d.join(&file))
        .find(|p| p.is_file())
        .with_context(|| format!("'{file}' not found; run this through the compiler (gcc -mprx)"))
}

/// Removes the folder with the intermediate files in every case.
struct Scratch(PathBuf);
impl Scratch {
    fn new() -> Result<Self> {
        let dir = std::env::temp_dir().join(format!("prx-gen-link-{}", std::process::id()));
        std::fs::create_dir_all(&dir).with_context(|| format!("creating {}", dir.display()))?;
        Ok(Self(dir))
    }
}
impl Drop for Scratch {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

pub fn link(args: Vec<String>, abi: AbiMode) -> Result<()> {
    let request = parse(&expand(args)?)?;
    let output = request.output.clone().unwrap_or_else(|| "a.out".into());
    let dirs = program_dirs();
    let scratch = Scratch::new()?;
    let image = scratch.0.join("image.elf");

    let mut linker = Command::new(find_program(&dirs, "collect2")?);
    linker.args(&request.linker).arg("-o").arg(&image);
    if !request.module {
        linker.arg("--unresolved-symbols=ignore-all");
    }
    let status = linker.status().context("running collect2")?;
    if !status.success() {
        // The linker has said why.  exit() runs no destructor.
        drop(scratch);
        std::process::exit(status.code().unwrap_or(1));
    }

    if request.module {
        let options = BuildOptions {
            name: None,
            version: None,
            attributes: None,
            allow_unrelocated_module_info: false,
            quiet: true,
        };
        build::build(&image, &output, &options)?;
        let report = check::errors(&output)?;
        if !report.is_empty() {
            let _ = std::fs::remove_file(&output);
            bail!("the linked module is not loadable:\n  {}", report.join("\n  "));
        }
    }

    if request.stubs {
        let data = std::fs::read(&image).with_context(|| format!("reading {}", image.display()))?;
        let libs = libraries(&Elf::parse(data)?)?;
        if libs.is_empty() {
            if !request.module {
                bail!("-zgenstub: the module exports no library (SYS_LIB_DECLARE)");
            }
            // Stub names come from the library, so the output stem is only a hint.
            // Leave any previous archive alone, including one from another build.
            let mut name = output.file_stem().unwrap_or_default().to_owned();
            name.push("_stub.a");
            let archive = Path::new(&name);
            if archive.is_file() {
                eprintln!("note: the module exports no library, no stub made. Old archive {} is unchanged.", archive.display());
            } else {
                eprintln!("note: the module exports no library, no stub made.");
            }
            return Ok(());
        }
        let tools = find_program(&dirs, "as")?;
        let tools = tools.parent().context("the assembler has no folder")?;
        for lib in &libs {
            let source = scratch.0.join(format!("{}.s", lib.library));
            std::fs::write(&source, nidgen::stubgen::render_library(lib, abi))?;
            nidgen::archive::build_stub_archive(
                tools, "as", "ar", &lib.library, &source, &scratch.0, abi,
            )?;
            let made = scratch.0.join(format!("lib{}_stub.a", lib.library));
            let wanted = PathBuf::from(format!("{}_stub.a", lib.library));
            std::fs::copy(&made, &wanted).with_context(|| format!("writing {}", wanted.display()))?;
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn words(s: &str) -> Vec<String> {
        s.split(' ').map(String::from).collect()
    }

    #[test]
    fn the_module_keywords_do_not_reach_the_linker() {
        let r = parse(&words("-q x.o -zgenprx -z genstub -zlevel=all -z gc-sections -z noexecstack -o m.prx -lc")).unwrap();
        assert_eq!(r.output, Some("m.prx".into()));
        assert!(r.module && r.stubs);
        assert_eq!(r.linker, words("-q x.o --gc-sections -z noexecstack -lc"));
    }

    #[test]
    fn a_module_is_the_default_and_stubs_alone_make_none() {
        assert!(parse(&words("x.o")).unwrap().module);
        let r = parse(&words("x.o -zgenstub")).unwrap();
        assert!(!r.module && r.stubs);
        assert!(parse(&words("x.o -zgenentry -o x.s")).is_err());
        assert!(parse(&words("x.o -o")).is_err());
    }

    #[test]
    fn argument_files_are_split_like_the_gnu_tools_do() {
        assert_eq!(split("-o \"a b\" 'c\"d' e\\ f\n g\\\\h \"\""), ["-o", "a b", "c\"d", "e f", "g\\h", ""]);
    }
}
