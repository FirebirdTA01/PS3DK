//! xmb-media — command-line front end for the XMB asset rules in the
//! library: `check`, `convert` and `layout`.  With no arguments at all
//! the same binary opens the GUI preview instead (see `gui`).

use std::path::{Path, PathBuf};
use std::process::ExitCode;

use anyhow::{Context, Result};
use clap::{Parser, Subcommand};

use xmb_media::{asset_rule, check_dir, convert, image_rows, inspect, layout};

/// The GUI, compiled in on desktop targets; on a bare target the tool is
/// command line only.
#[cfg(feature = "gui")]
fn gui_main() -> ExitCode {
    match xmb_media::gui::run(None) {
        Ok(()) => ExitCode::SUCCESS,
        Err(err) => {
            eprintln!("xmb-media: error: {:?}", err);
            ExitCode::FAILURE
        }
    }
}

#[cfg(not(feature = "gui"))]
fn gui_main() -> ExitCode {
    eprintln!("xmb-media: this build has no GUI");
    ExitCode::FAILURE
}

/// No arguments at all on Windows: attach to the parent console so that
/// CLI output shows in the calling terminal even though the binary is a
/// GUI-subsystem program on Windows.
#[cfg(windows)]
fn attach_parent_console() {
    use windows_sys::Win32::System::Console::{AttachConsole, ATTACH_PARENT_PROCESS};
    unsafe {
        AttachConsole(ATTACH_PARENT_PROCESS);
    }
}

#[derive(Parser)]
#[command(
    name = "xmb-media",
    version = ps3dk_version::VERSION,
    about = "Validate and convert the XMB image assets of a PS3 package"
)]
struct Cli {
    #[command(subcommand)]
    command: Command,
}

#[derive(Subcommand)]
enum Command {
    /// Report each present XMB asset against its expected size.
    /// Exits 0 only when every present asset conforms.
    Check {
        /// A directory of assets, or explicit asset files.
        #[arg(required = true)]
        paths: Vec<PathBuf>,
    },
    /// Convert an input image (PNG, JPEG or BMP) to a conforming XMB asset.
    /// The source's alpha state is kept (RGB in, RGB out; RGBA in, RGBA out);
    /// --force-alpha upgrades an RGB source to RGBA.
    Convert {
        /// Input image file.
        input: PathBuf,
        /// Which XMB asset to produce: ICON0, PIC0, PIC1 or PIC2.
        #[arg(long)]
        r#as: String,
        /// Output PNG path.
        #[arg(short, long)]
        out: PathBuf,
        /// Write RGBA (colour type 6) even when the source has no alpha.
        #[arg(long)]
        force_alpha: bool,
    },
    /// Place assets in the package root, next to PARAM.SFO (PS3_GAME/ or the
    /// title directory — NOT its USRDIR).  Refuses to overwrite an existing
    /// file unless --force is given.
    Layout {
        /// Directory holding the source assets.
        dir: PathBuf,
        /// Package root: the directory PARAM.SFO sits in.
        #[arg(long)]
        package_root: PathBuf,
        /// Overwrite files that already exist in the package root.
        #[arg(long)]
        force: bool,
    },
}

fn main() -> ExitCode {
    // No arguments at all opens the GUI (desktop builds); arguments run
    // the CLI, so `xmb-media.exe check .` keeps working in a terminal.
    let no_args = std::env::args_os().count() == 1;
    if no_args && cfg!(feature = "gui") {
        #[cfg(windows)]
        attach_parent_console();
        return gui_main();
    }
    let cli = Cli::parse();
    match run(cli) {
        Ok(code) => code,
        Err(err) => {
            eprintln!("xmb-media: error: {:?}", err);
            ExitCode::FAILURE
        }
    }
}

fn run(cli: Cli) -> Result<ExitCode> {
    match cli.command {
        Command::Check { paths } => cmd_check(paths),
        Command::Convert {
            input,
            r#as,
            out,
            force_alpha,
        } => cmd_convert(&input, &r#as, &out, force_alpha),
        Command::Layout {
            dir,
            package_root,
            force,
        } => cmd_layout(&dir, &package_root, force),
    }
}

fn cmd_check(paths: Vec<PathBuf>) -> Result<ExitCode> {
    let mut all_ok = true;
    let mut checked = 0usize;
    for path in &paths {
        let meta = path.metadata();
        let is_dir = meta.as_ref().map(|m| m.is_dir()).unwrap_or(false);
        if is_dir {
            let reports =
                check_dir(path).with_context(|| format!("cannot check {}", path.display()))?;
            // Every slot the tool checks against an exact size is listed,
            // whether present or not; a file that is there but wrong fails
            // the run.  A missing one is reported, not failed.
            for row in image_rows(path) {
                println!("{}", row);
                if row.present && !row.ok {
                    all_ok = false;
                }
            }
            for report in reports {
                checked += 1;
                print_report(&report);
                if !report.ok() {
                    all_ok = false;
                }
            }
        } else {
            let report =
                inspect(path).with_context(|| format!("cannot check {}", path.display()))?;
            checked += 1;
            print_report(&report);
            if !report.ok() {
                all_ok = false;
            }
        }
    }
    if checked == 0 {
        println!("no XMB image assets given");
    }
    Ok(if all_ok {
        ExitCode::SUCCESS
    } else {
        ExitCode::FAILURE
    })
}

fn print_report(report: &xmb_media::AssetReport) {
    if report.ok() {
        println!(
            "{}: OK ({}x{}, colour type {}, {}-bit, alpha={})",
            report.name,
            report.width,
            report.height,
            report.color_type,
            report.bit_depth,
            report.has_alpha
        );
    } else {
        for problem in &report.problems {
            println!("{}", problem);
        }
    }
}

fn cmd_convert(input: &Path, r#as: &str, out: &Path, force_alpha: bool) -> Result<ExitCode> {
    let (name, w, h) = asset_rule(r#as).with_context(|| format!("unknown asset '{}'", r#as))?;
    convert(input, name, out, force_alpha)?;
    println!("{}: wrote {}x{} {}", out.display(), w, h, name);
    Ok(ExitCode::SUCCESS)
}

fn cmd_layout(dir: &Path, package_root: &Path, force: bool) -> Result<ExitCode> {
    let placed = layout(dir, package_root, force).with_context(|| {
        format!(
            "cannot layout {} into {}",
            dir.display(),
            package_root.display()
        )
    })?;
    for path in &placed {
        println!("{}", path.display());
    }
    println!(
        "{} file(s) placed in {}",
        placed.len(),
        package_root.display()
    );
    Ok(ExitCode::SUCCESS)
}
