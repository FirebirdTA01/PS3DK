//! The program: `pamf-gui [FILE]`.

use std::path::PathBuf;
use std::process::ExitCode;

use clap::{ArgAction, Parser};

#[derive(Parser)]
#[command(name = "pamf-gui", about = "Make, inspect and rebuild PAMF files in a window", disable_version_flag = true)]
struct Cli {
    /// Print the version and exit
    #[arg(short = 'v', long = "version", action = ArgAction::SetTrue)]
    version: bool,

    /// A .pamfproj to open, a PAMF to inspect, or an H.264 file to make one from
    file: Option<PathBuf>,
}

fn main() -> ExitCode {
    let cli = Cli::parse();
    if cli.version {
        println!("pamf-gui {}", ps3dk_version::VERSION);
        return ExitCode::SUCCESS;
    }
    match pamf_gui::gui::run(cli.file) {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("pamf-gui: {e}");
            ExitCode::from(2)
        }
    }
}
