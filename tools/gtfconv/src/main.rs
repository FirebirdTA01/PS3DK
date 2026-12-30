//! gtfconv: convert between GTF texture files and DDS.
//!
//! Usage:
//!   gtfconv dds2gtf [--linear] [--texture N] IN.dds... OUT.gtf
//!   gtfconv gtf2dds [--texture N] IN.gtf OUT.dds
//!   gtfconv info [--texture N] IN.gtf
//!   gtfconv --version
//!
//! --linear asks for a linear GTF texture (rows out to the level 0 pitch)
//! instead of the default (swizzled for a texture with power-of-two sides,
//! linear otherwise).  --texture N names the texture of a multi-texture GTF
//! file; without it a file with more than one texture is refused.

use std::io::Write;
use std::path::PathBuf;
use std::process::ExitCode;

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.is_empty() {
        eprintln!("{}", usage());
        return ExitCode::FAILURE;
    }
    // -h / --help print to stdout and exit 0, as the other tools of the
    // workspace do.
    if args[0] == "-h" || args[0] == "--help" {
        println!("{}", usage());
        return ExitCode::SUCCESS;
    }
    match args[0].as_str() {
        "dds2gtf" => dds2gtf_cmd(&args[1..]),
        "gtf2dds" => gtf2dds_cmd(&args[1..]),
        "info" => info_cmd(&args[1..]),
        "version" | "-v" | "--version" => {
            println!("{}", version_line());
            ExitCode::SUCCESS
        }
        other => {
            eprintln!("gtfconv: unknown command: {other}");
            eprintln!("{}", usage());
            ExitCode::FAILURE
        }
    }
}

fn version_line() -> String {
    format!("gtfconv: version {} (PS3 Custom Toolchain)", ps3dk_version::VERSION)
}

fn usage() -> String {
    format!(
        "{}\n\
         \n\
         Usage:\n\
         \x20 gtfconv dds2gtf [--linear] [--texture N] IN.dds... OUT.gtf\n\
         \x20 gtfconv gtf2dds [--texture N] IN.gtf OUT.dds\n\
         \x20 gtfconv info [--texture N] IN.gtf\n\
         \x20 gtfconv --version\n",
        version_line()
    )
}

fn fail(message: String) -> ExitCode {
    eprintln!("gtfconv: {message}");
    ExitCode::from(1)
}

fn format_error(message: String) -> ExitCode {
    eprintln!("gtfconv: {message}");
    ExitCode::from(4)
}

/// Write the output file atomically: the bytes go to a sibling temporary file
/// named `<output>.gtfconv-<pid>-tmp` (same directory, so the rename stays on
/// one filesystem), and the temporary is renamed onto the output only once
/// every byte is written.  The temporary is opened with `create_new`, so a file
/// that name already refers to is never truncated: the write fails instead.  A
/// failure halfway through leaves the temporary deleted and the output
/// untouched — no partial file is ever left behind, whatever the error (a full
/// disk, a file size limit, a read-only directory).
fn write_output(output: &std::path::Path, bytes: &[u8]) -> std::io::Result<()> {
    let mut tmp = output.as_os_str().to_os_string();
    tmp.push(".gtfconv-");
    tmp.push(std::process::id().to_string());
    tmp.push("-tmp");
    let tmp = std::path::PathBuf::from(tmp);
    let created = std::fs::OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(&tmp);
    let made_temp = created.is_ok();
    let result = match created {
        Ok(file) => (|| -> std::io::Result<()> {
            let mut file = file;
            file.write_all(bytes)?;
            file.sync_all()?;
            drop(file);
            std::fs::rename(&tmp, output)?;
            Ok(())
        })(),
        Err(e) => Err(e),
    };
    // The temporary is removed only when this process created it: an already
    // existing file of that name is left exactly as it was.
    if result.is_err() && made_temp {
        let _ = std::fs::remove_file(&tmp);
    }
    result
}

/// The option words the commands accept.
struct Options {
    linear: bool,
    texture: Option<usize>,
}

/// Split the arguments into options and positionals.  An unknown option is
/// refused with the usage.
fn parse_options(args: &[String]) -> Result<(Options, Vec<String>), ExitCode> {
    let mut linear = false;
    let mut texture: Option<usize> = None;
    let mut positional: Vec<String> = Vec::new();
    let mut i = 0;
    while i < args.len() {
        let a = &args[i];
        if a == "--linear" {
            linear = true;
        } else if let Some(rest) = a.strip_prefix("--texture=") {
            match rest.parse::<usize>() {
                Ok(n) => texture = Some(n),
                Err(_) => {
                    eprintln!("gtfconv: --texture needs a number: {a}");
                    eprintln!("{}", usage());
                    return Err(ExitCode::FAILURE);
                }
            }
        } else if a == "--texture" {
            if i + 1 >= args.len() {
                eprintln!("gtfconv: --texture needs a number");
                eprintln!("{}", usage());
                return Err(ExitCode::FAILURE);
            }
            match args[i + 1].parse::<usize>() {
                Ok(n) => texture = Some(n),
                Err(_) => {
                    eprintln!("gtfconv: --texture needs a number: {}", args[i + 1]);
                    eprintln!("{}", usage());
                    return Err(ExitCode::FAILURE);
                }
            }
            i += 1;
        } else if a.starts_with('-') && a.len() > 1 {
            eprintln!("gtfconv: unknown option: {a}");
            eprintln!("{}", usage());
            return Err(ExitCode::FAILURE);
        } else {
            positional.push(a.clone());
        }
        i += 1;
    }
    Ok((Options { linear, texture }, positional))
}

fn dds2gtf_cmd(args: &[String]) -> ExitCode {
    let (opts, positional) = match parse_options(args) {
        Ok(v) => v,
        Err(code) => return code,
    };
    if positional.is_empty() {
        return fail("dds2gtf needs at least one IN.dds".into());
    }
    // The last positional is the output; anything before it is an input.
    let output = PathBuf::from(positional.last().unwrap());
    let inputs: Vec<PathBuf> = positional[..positional.len() - 1]
        .iter()
        .map(PathBuf::from)
        .collect();
    if inputs.is_empty() {
        return fail("dds2gtf needs at least one IN.dds".into());
    }
    let layout = if opts.linear {
        gtfconv::DdsToGtfLayout::Linear
    } else {
        gtfconv::DdsToGtfLayout::Default
    };
    let mut textures = Vec::new();
    for input in &inputs {
        let data = match std::fs::read(input) {
            Ok(d) => d,
            Err(e) => return fail(format!("cannot read {}: {e}", input.display())),
        };
        match gtfconv::parse_dds(&data) {
            Ok(header) => {
                let tex = match gtfconv::dds_to_gtf_texture(&header, layout) {
                    Ok(t) => t,
                    Err(e) => return format_error(format!("{}: {e}", input.display())),
                };
                textures.push(tex);
            }
            Err(e) => return format_error(format!("{}: {e}", input.display())),
        }
    }
    match gtfconv::write_gtf(&textures) {
        Ok(out) => {
            if let Err(e) = write_output(&output, &out) {
                return fail(format!("cannot write {}: {e}", output.display()));
            }
            eprintln!(
                "gtfconv: wrote {} ({} bytes, {} texture(s))",
                output.display(),
                out.len(),
                textures.len()
            );
            ExitCode::SUCCESS
        }
        Err(e) => format_error(format!("{e}")),
    }
}

fn gtf2dds_cmd(args: &[String]) -> ExitCode {
    let (opts, positional) = match parse_options(args) {
        Ok(v) => v,
        Err(code) => return code,
    };
    if positional.len() != 2 {
        return fail("gtf2dds needs IN.gtf and OUT.dds".into());
    }
    let input = PathBuf::from(&positional[0]);
    let output = PathBuf::from(&positional[1]);
    let data = match std::fs::read(&input) {
        Ok(d) => d,
        Err(e) => return fail(format!("cannot read {}: {e}", input.display())),
    };
    let file = match gtfconv::parse_gtf(&data) {
        Ok(f) => f,
        Err(e) => return format_error(format!("{}: {e}", input.display())),
    };
    // A file with more than one texture is refused unless one is named.
    let tex = match select_texture(&file, opts.texture) {
        Ok(t) => t,
        Err(e) => return format_error(format!("{}: {e}", input.display())),
    };
    let dds = match gtfconv::gtf_to_dds(&gtfconv::GtfFile { textures: vec![tex] }) {
        Ok(d) => d,
        Err(e) => return format_error(format!("{}: {e}", input.display())),
    };
    if let Err(e) = write_output(&output, &dds) {
        return fail(format!("cannot write {}: {e}", output.display()));
    }
    eprintln!(
        "gtfconv: wrote {} ({} bytes)",
        output.display(),
        dds.len()
    );
    ExitCode::SUCCESS
}

fn info_cmd(args: &[String]) -> ExitCode {
    let (opts, positional) = match parse_options(args) {
        Ok(v) => v,
        Err(code) => return code,
    };
    if positional.len() != 1 {
        return fail("info needs IN.gtf".into());
    }
    let input = PathBuf::from(&positional[0]);
    let data = match std::fs::read(&input) {
        Ok(d) => d,
        Err(e) => return fail(format!("cannot read {}: {e}", input.display())),
    };
    let file = match gtfconv::parse_gtf(&data) {
        Ok(f) => f,
        Err(e) => return format_error(format!("{}: {e}", input.display())),
    };
    println!("GTF file: {}", input.display());
    println!("Textures: {}", file.textures.len());
    for (i, tex) in file.textures.iter().enumerate() {
        println!(
            "  [{i}] format 0x{:02x} {}x{} mipmaps={} dim={} cube={} remap={:#010x} pitch={} size={}",
            tex.format,
            tex.width,
            tex.height,
            tex.mipmaps,
            tex.dimension,
            tex.cube,
            tex.remap,
            tex.pitch,
            tex.data.len()
        );
    }
    // --texture N with info prints just that texture's line.
    if let Some(n) = opts.texture {
        if n >= file.textures.len() {
            return format_error(format!("the file holds {} texture(s)", file.textures.len()));
        }
        let tex = &file.textures[n];
        println!(
            "  selected [{n}] format 0x{:02x} {}x{} mipmaps={} dim={} cube={} remap={:#010x} pitch={} size={}",
            tex.format,
            tex.width,
            tex.height,
            tex.mipmaps,
            tex.dimension,
            tex.cube,
            tex.remap,
            tex.pitch,
            tex.data.len()
        );
    }
    ExitCode::SUCCESS
}

/// Pick the texture the command works on: the one named with --texture, or the
/// only one when the file holds exactly one.  A file with more than one texture
/// and no --texture is refused.
fn select_texture<'a>(file: &'a gtfconv::GtfFile<'_>, selected: Option<usize>) -> Result<gtfconv::GtfTexture<'a>, gtfconv::GtfError> {
    match selected {
        Some(n) => file
            .textures
            .get(n)
            .cloned()
            .ok_or(gtfconv::GtfError::MultipleTextures(file.textures.len())),
        None => {
            if file.textures.len() == 1 {
                Ok(file.textures[0].clone())
            } else {
                Err(gtfconv::GtfError::MultipleTextures(file.textures.len()))
            }
        }
    }
}