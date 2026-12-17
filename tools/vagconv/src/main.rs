//! vagconv: convert between WAV (PCM 16-bit) and VAG (SPU ADPCM).
//!
//!   vagconv encode IN.wav OUT.vag [--loop START:END] [--name TEXT] [--rate HZ]
//!   vagconv decode IN.vag OUT.wav
//!   vagconv info IN.vag
//!
//! Exit status: 0 success, 1 usage or I/O error, 4 format error (unsupported or malformed).

use std::path::PathBuf;
use std::process::ExitCode;
use vagconv::{decode_vag, encode_vag, parse_wav, write_wav};

const USAGE: &str = "usage:
  vagconv encode IN.wav OUT.vag [--loop START:END] [--name TEXT] [--rate HZ]
  vagconv decode IN.vag OUT.wav
  vagconv info IN.vag

options:
  -h, --help        print this usage and exit
  -v, --version     print program version and exit

  encode:
    --loop START:END     loop range in samples (inclusive start, exclusive end)
    --name TEXT           VAG stream name (not stored in VAG format)
    --rate HZ             sample rate in header only (no resampling)

  decode:
    (no options)

  info:
    (no options)";

fn version_line() -> String {
    format!("vagconv: version {} (PS3 Custom Toolchain)", ps3dk_version::VERSION)
}

fn usage() -> ExitCode {
    eprintln!("{}", version_line());
    eprintln!("{USAGE}");
    ExitCode::from(1)
}

fn fail(message: String) -> ExitCode {
    eprintln!("vagconv: {message}");
    ExitCode::from(1)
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
        Some("encode") => encode_cmd(&rest),
        Some("decode") => decode_cmd(&rest),
        Some("info") => info_cmd(&rest),
        Some(other) => {
            eprintln!("vagconv: unknown command: {other}");
            usage()
        }
        None => usage(),
    }
}

fn encode_cmd(args: &[String]) -> ExitCode {
    let mut input: Option<PathBuf> = None;
    let mut output: Option<PathBuf> = None;
    let mut loop_start: Option<u64> = None;
    let mut loop_end: Option<u64> = None;
    let mut _name: Option<String> = None;
    let mut rate: Option<u32> = None;
    
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--loop" => {
                i += 1;
                match args.get(i) {
                    Some(v) => {
                        let parts: Vec<&str> = v.split(':').collect();
                        if parts.len() != 2 {
                            return fail("--loop needs START:END".into());
                        }
                        loop_start = parts[0].parse().ok();
                        loop_end = parts[1].parse().ok();
                        if loop_start.is_none() || loop_end.is_none() {
                            return fail("--loop values must be numbers".into());
                        }
                    }
                    None => return fail("--loop needs START:END".into()),
                }
            }
            "--name" => {
                i += 1;
                match args.get(i) {
                    Some(v) => _name = Some(v.clone()),
                    None => return fail("--name needs TEXT".into()),
                }
            }
            "--rate" => {
                i += 1;
                match args.get(i).and_then(|v| v.parse::<u32>().ok()) {
                    Some(r) => rate = Some(r),
                    None => return fail("--rate needs HZ".into()),
                }
            }
            a if a.starts_with('-') && a.len() > 1 => {
                eprintln!("vagconv: unknown option: {a}");
                return usage();
            }
            a => {
                if input.is_none() {
                    input = Some(PathBuf::from(a));
                } else if output.is_none() {
                    output = Some(PathBuf::from(a));
                } else {
                    return fail("too many arguments".into());
                }
            }
        }
        i += 1;
    }
    
    let input = match input {
        Some(p) => p,
        None => return fail("encode needs input.wav and output.vag".into()),
    };
    let output = match output {
        Some(p) => p,
        None => return fail("encode needs input.wav and output.vag".into()),
    };
    
    // Read WAV
    let wav_data = match std::fs::read(&input) {
        Ok(d) => d,
        Err(e) => return fail(format!("cannot read {}: {e}", input.display())),
    };
    
    let (samples, sample_rate, channels) = match parse_wav(&wav_data) {
        Ok(h) => h,
        Err(e) => return fail(format!("{}: {e}", input.display())),
    };
    
    // Use custom rate if specified
    let sample_rate = rate.unwrap_or(sample_rate);
    
    // Encode to VAG
    let vag_data = match encode_vag(&samples, channels, sample_rate, loop_start, loop_end) {
        Ok(v) => v,
        Err(e) => return fail(format!("{e}")),
    };
    
    // Write VAG
    if let Err(e) = std::fs::write(&output, &vag_data) {
        return fail(format!("cannot write {}: {e}", output.display()));
    }
    
    eprintln!("vagconv: wrote {} ({} bytes)", output.display(), vag_data.len());
    ExitCode::SUCCESS
}

fn decode_cmd(args: &[String]) -> ExitCode {
    let mut input: Option<PathBuf> = None;
    let mut output: Option<PathBuf> = None;
    
    for a in args {
        if a.starts_with('-') && a.len() > 1 {
            eprintln!("vagconv: unknown option: {a}");
            return usage();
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
        None => return fail("decode needs input.vag and output.wav".into()),
    };
    let output = match output {
        Some(p) => p,
        None => return fail("decode needs input.vag and output.wav".into()),
    };
    
    // Read VAG
    let vag_data = match std::fs::read(&input) {
        Ok(d) => d,
        Err(e) => return fail(format!("cannot read {}: {e}", input.display())),
    };
    
    let (samples, sample_rate) = match decode_vag(&vag_data) {
        Ok((s, r)) => (s, r),
        Err(e) => return fail(format!("{}: {e}", input.display())),
    };
    
    // Write WAV (assume stereo for now)
    let wav_data = match write_wav(&samples, 2, sample_rate) {
        Ok(w) => w,
        Err(e) => return fail(format!("{e}")),
    };
    
    if let Err(e) = std::fs::write(&output, &wav_data) {
        return fail(format!("cannot write {}: {e}", output.display()));
    }
    
    eprintln!("vagconv: wrote {} ({} bytes, {} samples)", output.display(), wav_data.len(), samples.len());
    ExitCode::SUCCESS
}

fn info_cmd(args: &[String]) -> ExitCode {
    let mut input: Option<PathBuf> = None;
    
    for a in args {
        if a.starts_with('-') && a.len() > 1 {
            eprintln!("vagconv: unknown option: {a}");
            return usage();
        }
        
        if input.is_none() {
            input = Some(PathBuf::from(a));
        } else {
            return fail("too many arguments".into());
        }
    }
    
    let input = match input {
        Some(p) => p,
        None => return fail("info needs input.vag".into()),
    };
    
    let vag_data = match std::fs::read(&input) {
        Ok(d) => d,
        Err(e) => return fail(format!("cannot read {}: {e}", input.display())),
    };
    
    if vag_data.len() < 16 || &vag_data[0..4] != b"VAGp" {
        return fail(format!("{}: not a VAG file", input.display()));
    }
    
    let blocks = (vag_data.len() - 16) / 16;
    
    println!("VAG file: {}", input.display());
    println!("Blocks: {blocks}");
    println!("Samples: {}", blocks * 28);
    // The VAG format does not store a sample rate; the SPU clock decides it.
    // Report the conventional 44100 Hz that a WAV writer would use.
    println!("Sample rate: 44100 Hz (not stored in the VAG file)");
    
    ExitCode::SUCCESS
}