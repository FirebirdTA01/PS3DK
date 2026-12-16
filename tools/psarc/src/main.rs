//! psarc: create, list and extract PSARC archives.
//!
//!   psarc create [-o out.psarc] [--no-compress] [--block-size N]
//!                [--strip PREFIX] [--absolute] [--ignore-case] <files or folders>
//!   psarc list <archive.psarc>
//!   psarc extract <archive.psarc> [-C folder] [--force]
//!
//! Exit status: 0 success, 1 usage or I/O error, 4 the archive is not a PSARC
//! file this tool can read, or a name is not safe to extract.

use std::path::PathBuf;
use std::process::ExitCode;

use psarc::{collect_inputs, create, extract, list, name_md5_matches, parse, CreateOptions, PsarcError};

const USAGE: &str = "usage:
  psarc create [-o out.psarc] [--no-compress] [--block-size N] [--strip PREFIX]
               [--absolute] [--ignore-case] <files or folders>
  psarc list <archive.psarc>
  psarc extract <archive.psarc> [-C folder] [--force]

options:
  -h, --help        print this usage and exit
  -v, --version     print program version and exit

  create:
    -o, --output F  write the archive to F (default: out.psarc)
        --no-compress   store every block plain
        --block-size N  decompressed block size (default 65536, max 2 MiB)
        --strip PREFIX  drop this leading path component from every name
        --absolute      store absolute paths (a leading \"/\" in every name)
        --ignore-case   compare names without case (MD5 of the upper-case name)

  extract:
    -C, --directory D  extract into D (default: the archive's base name)
        --force         overwrite existing files";

fn version_line() -> String {
    format!("psarc: version {} (PS3 Custom Toolchain)", ps3dk_version::VERSION)
}

fn usage() -> ExitCode {
    eprintln!("{}", version_line());
    eprintln!("{USAGE}");
    ExitCode::from(1)
}

fn fail(message: String) -> ExitCode {
    eprintln!("psarc: {message}");
    ExitCode::from(1)
}

fn format_error(e: PsarcError) -> ExitCode {
    eprintln!("psarc: {e}");
    match e {
        PsarcError::NotPsarc
        | PsarcError::UnsupportedMethod(_)
        | PsarcError::BadEntrySize(_)
        | PsarcError::BadBlockSize(_)
        | PsarcError::BadFlags(_)
        | PsarcError::Truncated
        | PsarcError::EntryBeyondEnd(_)
        | PsarcError::UnsafeName(_)
        | PsarcError::BlockLengthMismatch(_)
        | PsarcError::EmptyName
        | PsarcError::NameMd5Mismatch(_, _)
        | PsarcError::DuplicateName(_)
        | PsarcError::NameCountMismatch(_, _)
        | PsarcError::IsLink(_) => ExitCode::from(4),
        PsarcError::Exists(_) => ExitCode::from(1),
    }
}

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let mut cmd: Option<&str> = None;
    let mut rest: Vec<String> = Vec::new();
    for a in &args {
        match a.as_str() {
            "-h" | "--help" => {
                println!("{}", version_line());
                println!("{USAGE}");
                return ExitCode::SUCCESS;
            }
            "-v" | "--version" => {
                println!("{}", version_line());
                return ExitCode::SUCCESS;
            }
            _ => {
                if cmd.is_none() && !a.starts_with('-') {
                    cmd = Some(a.as_str());
                } else {
                    rest.push(a.clone());
                }
            }
        }
    }
    match cmd {
        Some("create") => create_cmd(&rest),
        Some("list") => list_cmd(&rest),
        Some("extract") => extract_cmd(&rest),
        Some(other) => {
            eprintln!("psarc: unknown command: {other}");
            usage()
        }
        None => usage(),
    }
}

fn create_cmd(args: &[String]) -> ExitCode {
    let mut opts = CreateOptions::default();
    let mut output = PathBuf::from("out.psarc");
    let mut inputs: Vec<PathBuf> = Vec::new();
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "-o" | "--output" => {
                i += 1;
                match args.get(i) {
                    Some(v) => output = PathBuf::from(v),
                    None => return fail("-o needs a path".into()),
                }
            }
            "--no-compress" => opts.no_compress = true,
            "--block-size" => {
                i += 1;
                match args.get(i).and_then(|v| v.parse::<u32>().ok()) {
                    Some(n) => opts.block_size = n,
                    None => return fail("--block-size needs a number".into()),
                }
            }
            "--strip" => {
                i += 1;
                match args.get(i) {
                    Some(v) => opts.strip = Some(v.clone()),
                    None => return fail("--strip needs a prefix".into()),
                }
            }
            "--absolute" => opts.absolute = true,
            "--ignore-case" => opts.ignore_case = true,
            a if a.starts_with('-') && a.len() > 1 => {
                eprintln!("psarc: unknown option: {a}");
                return usage();
            }
            a => inputs.push(PathBuf::from(a)),
        }
        i += 1;
    }
    if inputs.is_empty() {
        return fail("create needs at least one file or folder".into());
    }
    let files = match collect_inputs(&inputs) {
        Ok(f) => f,
        Err(e) => return format_error(e),
    };
    let bytes = match create(&files, &opts) {
        Ok(b) => b,
        Err(e) => return format_error(e),
    };
    if let Err(e) = std::fs::write(&output, &bytes) {
        return fail(format!("cannot write {}: {e}", output.display()));
    }
    eprintln!("psarc: wrote {} ({} bytes)", output.display(), bytes.len());
    ExitCode::SUCCESS
}

fn list_cmd(args: &[String]) -> ExitCode {
    let [input] = args else {
        return fail("list needs one archive".into());
    };
    let bytes = match std::fs::read(input) {
        Ok(b) => b,
        Err(e) => return fail(format!("cannot open {input}: {e}")),
    };
    let arc = match parse(&bytes) {
        Ok(a) => a,
        Err(e) => return format_error(e),
    };
    println!("version: {}.{}", arc.version_major, arc.version_minor);
    println!("method:  zlib");
    println!("block size: {}", arc.block_size);
    println!("flags:   {:#06x}", arc.flags);
    println!("entries: {}", arc.num_entries);
    for (idx, e) in list(&arc).into_iter().enumerate() {
        // A visible mark when the MD5 of the name does not fit the name.
        let mark = if name_md5_matches(&arc, idx + 1) { "" } else { "  [MD5 MISMATCH]" };
        println!("{:>6}  {}{mark}", e.size, e.name);
    }
    ExitCode::SUCCESS
}

fn extract_cmd(args: &[String]) -> ExitCode {
    let mut input: Option<PathBuf> = None;
    let mut target = PathBuf::new();
    let mut force = false;
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "-C" | "--directory" => {
                i += 1;
                match args.get(i) {
                    Some(v) => target = PathBuf::from(v),
                    None => return fail("-C needs a folder".into()),
                }
            }
            "--force" => force = true,
            a if a.starts_with('-') && a.len() > 1 => {
                eprintln!("psarc: unknown option: {a}");
                return usage();
            }
            a => {
                if input.is_none() {
                    input = Some(PathBuf::from(a));
                } else {
                    return fail("extract takes one archive".into());
                }
            }
        }
        i += 1;
    }
    let Some(input) = input else {
        return fail("extract needs one archive".into());
    };
    let bytes = match std::fs::read(&input) {
        Ok(b) => b,
        Err(e) => return fail(format!("cannot open {}: {e}", input.display())),
    };
    let arc = match parse(&bytes) {
        Ok(a) => a,
        Err(e) => return format_error(e),
    };
    let target = if target.as_os_str().is_empty() {
        // Default: the archive's base name, without a .psarc suffix.
        let mut name = input.file_stem().map(|s| s.to_string_lossy().into_owned()).unwrap_or_default();
        if name.is_empty() {
            name = "extracted".into();
        }
        PathBuf::from(name)
    } else {
        target
    };
    match extract(&arc, &target, force) {
        Ok(n) => {
            eprintln!("psarc: extracted {n} files into {}", target.display());
            ExitCode::SUCCESS
        }
        Err(e) => format_error(e),
    }
}