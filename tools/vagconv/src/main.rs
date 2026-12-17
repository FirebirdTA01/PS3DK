//! vagconv: convert between WAV (PCM 16-bit) and VAG (SPU ADPCM).
//!
//!   vagconv encode IN.wav OUT.vag [--loop START:END] [--name TEXT] [--rate HZ]
//!   vagconv decode IN.vag OUT.wav
//!   vagconv info IN.vag
//!
//! A VAG file holds one channel.  A stereo WAV is written as two files,
//! OUT_L.vag and OUT_R.vag.
//!
//! Exit status: 0 success, 1 usage or I/O error, 4 format error (unsupported
//! or malformed input).

use std::path::PathBuf;
use std::process::ExitCode;
use vagconv::{count_sound_samples, decode_vag, encode_vag, parse_wav, write_wav, VagError};

const USAGE: &str = "usage:
  vagconv encode IN.wav OUT.vag [--loop START:END] [--name TEXT] [--rate HZ]
  vagconv decode IN.vag OUT.wav
  vagconv info IN.vag

options:
  -h, --help        print this usage and exit
  -v, --version     print program version and exit

  encode:
    --loop START:END     loop range in samples; both must be multiples of 28
    --name TEXT           VAG stream name (up to 16 bytes)
    --rate HZ             sample rate written into the VAG header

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

/// The exit code for a format error (unsupported or malformed input) is 4.
fn format_error(message: String) -> ExitCode {
    eprintln!("vagconv: {message}");
    ExitCode::from(4)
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
    let mut loop_range: Option<(u64, u64)> = None;
    let mut name: Option<String> = None;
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
                        let start = match parts[0].parse::<u64>() {
                            Ok(s) => s,
                            Err(_) => return fail("--loop START must be a number".into()),
                        };
                        let end = match parts[1].parse::<u64>() {
                            Ok(e) => e,
                            Err(_) => return fail("--loop END must be a number".into()),
                        };
                        // END must be after START.
                        if end <= start {
                            return format_error(format!(
                                "loop END ({end}) must be after START ({start})"
                            ));
                        }
                        // Both ends must be multiples of 28 (one block).
                        if start % 28 != 0 || end % 28 != 0 {
                            return format_error(format!(
                                "loop range {start}:{end} is not a multiple of 28 samples (one block)"
                            ));
                        }
                        loop_range = Some((start, end));
                    }
                    None => return fail("--loop needs START:END".into()),
                }
            }
            "--name" => {
                i += 1;
                match args.get(i) {
                    Some(v) => name = Some(v.clone()),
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

    let wav_data = match std::fs::read(&input) {
        Ok(d) => d,
        Err(e) => return fail(format!("cannot read {}: {e}", input.display())),
    };

    let (samples, wav_rate, channels) = match parse_wav(&wav_data) {
        Ok(h) => h,
        Err(VagError::NotWav) | Err(VagError::Truncated) | Err(VagError::WavDataTooLarge(_, _))
        | Err(VagError::UnsupportedFormat(_)) | Err(VagError::UnsupportedChannels(_)) => {
            return format_error(format!("{}: not a supported WAV file", input.display()))
        }
        // IncompleteData and InvalidRate are format errors too: status 4.
        Err(err @ (VagError::IncompleteData(_, _) | VagError::InvalidRate(_))) => {
            return format_error(format!("{}: {err}", input.display()))
        }
        Err(e) => return fail(format!("{}: {e}", input.display())),
    };

    // An empty WAV (0 samples) has no sound to encode.
    if samples.is_empty() {
        return format_error(format!("{}: the WAV file has no samples", input.display()));
    }

    let sample_rate = rate.unwrap_or(wav_rate);
    // The effective rate must be valid: not 0, and rate * channels * 2 must
    // fit 32 bits.  This covers the WAV's own rate and --rate alike.
    let valid_rate = sample_rate != 0
        && (sample_rate as u64)
            .checked_mul(channels as u64)
            .and_then(|v| v.checked_mul(2))
            .map(|v| v <= u32::MAX as u64)
            .unwrap_or(false);
    if !valid_rate {
        return format_error(format!("{}: invalid sample rate {sample_rate}", input.display()));
    }
    let name_str = name.unwrap_or_default();

    let channels_out = match encode_vag(&samples, channels, sample_rate, &name_str, loop_range) {
        Ok(v) => v,
        Err(VagError::LoopNotBlockAligned(_, _)) => {
            return format_error("loop range is not a multiple of 28 samples (one block)".into())
        }
        Err(VagError::InvalidLoop(_, _)) => return format_error("invalid loop range".into()),
        Err(err @ (VagError::IncompleteData(_, _) | VagError::InvalidRate(_))) => {
            return format_error(format!("{err}"))
        }
        Err(e) => return fail(format!("{e}")),
    };

    // A VAG file holds one channel.  A stereo WAV is written as two files.
    if channels == 2 && channels_out.len() == 2 {
        let l_path = stereo_path(&output, "L");
        let r_path = stereo_path(&output, "R");
        if let Err(e) = std::fs::write(&l_path, &channels_out[0]) {
            return fail(format!("cannot write {}: {e}", l_path.display()));
        }
        if let Err(e) = std::fs::write(&r_path, &channels_out[1]) {
            return fail(format!("cannot write {}: {e}", r_path.display()));
        }
        eprintln!(
            "vagconv: wrote {} ({} bytes) and {} ({} bytes)",
            l_path.display(),
            channels_out[0].len(),
            r_path.display(),
            channels_out[1].len()
        );
    } else {
        if let Err(e) = std::fs::write(&output, &channels_out[0]) {
            return fail(format!("cannot write {}: {e}", output.display()));
        }
        eprintln!("vagconv: wrote {} ({} bytes)", output.display(), channels_out[0].len());
    }

    ExitCode::SUCCESS
}

/// The path for a stereo channel file: OUT_L.vag or OUT_R.vag, replacing the
/// extension of the given output path.
fn stereo_path(output: &std::path::Path, channel: &str) -> PathBuf {
    // Replace the extension with _L or _R.
    if let Some(stem) = output.file_stem() {
        let mut s = stem.to_os_string();
        s.push(format!("_{channel}"));
        s.push(".vag");
        if let Some(parent) = output.parent() {
            return parent.join(s);
        }
        return PathBuf::from(s);
    }
    output.to_path_buf()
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

    let vag_data = match std::fs::read(&input) {
        Ok(d) => d,
        Err(e) => return fail(format!("cannot read {}: {e}", input.display())),
    };

    let (samples, sample_rate) = match decode_vag(&vag_data) {
        Ok((s, r)) => (s, r),
        Err(VagError::NotVag) | Err(VagError::VagTruncated) | Err(VagError::VagDataTooLarge(_, _)) => {
            return format_error(format!("{}: not a supported VAG file", input.display()))
        }
        // IncompleteData and InvalidRate are format errors too: status 4.
        Err(err @ (VagError::IncompleteData(_, _) | VagError::InvalidRate(_))) => {
            return format_error(format!("{}: {err}", input.display()))
        }
        Err(e) => return fail(format!("{}: {e}", input.display())),
    };

    // A VAG file holds one channel; write a mono WAV with the header's rate.
    let wav_data = match write_wav(&samples, 1, sample_rate) {
        Ok(w) => w,
        // The WAV the decoder writes can only fail on an invalid rate, which
        // is a format error: status 4.
        Err(err @ VagError::InvalidRate(_)) => return format_error(format!("{err}")),
        Err(e) => return fail(format!("{e}")),
    };

    if let Err(e) = std::fs::write(&output, &wav_data) {
        return fail(format!("cannot write {}: {e}", output.display()));
    }

    eprintln!(
        "vagconv: wrote {} ({} bytes, {} samples, {} Hz)",
        output.display(),
        wav_data.len(),
        samples.len(),
        sample_rate
    );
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

    if vag_data.len() < 0x30 || &vag_data[0..4] != b"VAGp" {
        return format_error(format!("{}: not a VAG file", input.display()));
    }

    let version = u32::from_be_bytes(vag_data[0x04..0x08].try_into().unwrap());
    let sound_size = u32::from_be_bytes(vag_data[0x0C..0x10].try_into().unwrap());
    let sample_rate = u32::from_be_bytes(vag_data[0x10..0x14].try_into().unwrap());
    let name = &vag_data[0x20..0x30];
    let name_len = name.iter().position(|&b| b == 0).unwrap_or(16);
    let name_str = String::from_utf8_lossy(&name[..name_len]);

    // The sample count is the same one decode yields: blocks up to and with
    // the one whose bit 0 is set, without the zero block.  A file that does
    // not hold what its header claims is an error.
    let samples = match count_sound_samples(&vag_data) {
        Some(n) => n,
        None => return format_error(format!("{}: not a supported VAG file", input.display())),
    };
    let blocks = sound_size as usize / 16;

    println!("VAG file: {}", input.display());
    println!("Version: 0x{version:08x}");
    println!("Sample rate: {sample_rate} Hz");
    println!("Sound data: {sound_size} bytes ({blocks} blocks)");
    println!("Samples: {samples}");
    println!("Name: {name_str}");

    ExitCode::SUCCESS
}