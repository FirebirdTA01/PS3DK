//! The program: `vag-gui [FILE]`.

use std::path::PathBuf;
use std::process::ExitCode;

use clap::{ArgAction, Parser};

#[derive(Parser)]
#[command(name = "vag-gui", about = "Make VAG sounds in a window, with a preview of the loop", disable_version_flag = true)]
struct Cli {
    /// Print the version and exit
    #[arg(short = 'v', long = "version", action = ArgAction::SetTrue)]
    version: bool,

    /// A WAV, AIFF, VAG or .vagproj file to open
    file: Option<PathBuf>,
}

fn main() -> ExitCode {
    let cli = Cli::parse();
    if cli.version {
        println!("vag-gui {}", ps3dk_version::VERSION);
        return ExitCode::SUCCESS;
    }
    match vag_gui::gui::run(cli.file) {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("vag-gui: {e}");
            ExitCode::from(2)
        }
    }
}
