//! gtfconv: convert between GTF texture files and DDS.
//!
//! Usage:
//!   gtfconv dds2gtf IN.dds... OUT.gtf
//!   gtfconv gtf2dds IN.gtf OUT.dds
//!   gtfconv info IN.gtf

use std::path::PathBuf;
use std::process::ExitCode;

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.is_empty() || args[0] == "-h" || args[0] == "--help" {
        eprintln!("{}", usage());
        return ExitCode::FAILURE;
    }
    match args[0].as_str() {
        "dds2gtf" => dds2gtf_cmd(&args[1..]),
        "gtf2dds" => gtf2dds_cmd(&args[1..]),
        "info" => info_cmd(&args[1..]),
        "version" => {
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
         \x20 gtfconv dds2gtf IN.dds... OUT.gtf\n\
         \x20 gtfconv gtf2dds IN.gtf OUT.dds\n\
         \x20 gtfconv info IN.gtf\n",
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

fn dds2gtf_cmd(args: &[String]) -> ExitCode {
    let mut inputs: Vec<PathBuf> = Vec::new();
    let mut output: Option<PathBuf> = None;
    for a in args {
        if a.starts_with('-') && a.len() > 1 {
            eprintln!("gtfconv: unknown option: {a}");
            eprintln!("{}", usage());
            return ExitCode::FAILURE;
        }
        if output.is_none() {
            output = Some(PathBuf::from(a));
        } else if inputs.is_empty() {
            inputs.push(PathBuf::from(a));
        } else {
            // The last argument is the output; anything after it is an input.
            inputs.push(PathBuf::from(a));
        }
    }
    if inputs.is_empty() {
        return fail("dds2gtf needs at least one IN.dds".into());
    }
    let output = match output {
        Some(p) => p,
        None => return fail("dds2gtf needs OUT.gtf".into()),
    };
    let mut textures = Vec::new();
    for input in &inputs {
        let data = match std::fs::read(input) {
            Ok(d) => d,
            Err(e) => return fail(format!("cannot read {}: {e}", input.display())),
        };
        match gtfconv::parse_dds(&data) {
            Ok(header) => {
                let tex = match gtfconv::dds_to_gtf_texture(&header, gtfconv::DdsToGtfLayout::Default) {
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
            if let Err(e) = std::fs::write(&output, &out) {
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
    let mut input: Option<PathBuf> = None;
    let mut output: Option<PathBuf> = None;
    for a in args {
        if a.starts_with('-') && a.len() > 1 {
            eprintln!("gtfconv: unknown option: {a}");
            eprintln!("{}", usage());
            return ExitCode::FAILURE;
        }
        if input.is_none() {
            input = Some(PathBuf::from(a));
        } else if output.is_none() {
            output = Some(PathBuf::from(a));
        } else {
            return fail("too many arguments".into());
        }
    }
    let input = match input {
        Some(p) => p,
        None => return fail("gtf2dds needs IN.gtf".into()),
    };
    let output = match output {
        Some(p) => p,
        None => return fail("gtf2dds needs OUT.dds".into()),
    };
    let data = match std::fs::read(&input) {
        Ok(d) => d,
        Err(e) => return fail(format!("cannot read {}: {e}", input.display())),
    };
    let file = match gtfconv::parse_gtf(&data) {
        Ok(f) => f,
        Err(e) => return format_error(format!("{}: {e}", input.display())),
    };
    let dds = match gtfconv::gtf_to_dds(&file) {
        Ok(d) => d,
        Err(e) => return format_error(format!("{}: {e}", input.display())),
    };
    if let Err(e) = std::fs::write(&output, &dds) {
        return fail(format!("cannot write {}: {e}", output.display()));
    }
    eprintln!(
        "gtfconv: wrote {} ({} bytes, {} texture(s))",
        output.display(),
        dds.len(),
        file.textures.len()
    );
    ExitCode::SUCCESS
}

fn info_cmd(args: &[String]) -> ExitCode {
    let mut input: Option<PathBuf> = None;
    for a in args {
        if a.starts_with('-') && a.len() > 1 {
            eprintln!("gtfconv: unknown option: {a}");
            eprintln!("{}", usage());
            return ExitCode::FAILURE;
        }
        if input.is_none() {
            input = Some(PathBuf::from(a));
        } else {
            return fail("too many arguments".into());
        }
    }
    let input = match input {
        Some(p) => p,
        None => return fail("info needs IN.gtf".into()),
    };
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
    ExitCode::SUCCESS
}