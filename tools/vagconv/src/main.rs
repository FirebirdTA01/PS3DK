//! vagconv: convert between WAV/AIFF (PCM 16-bit) and VAG (SPU ADPCM).
//!
//!   vagconv encode IN OUT.vag [--loop START:END | --file-loop | --whole-loop] [--name TEXT] [--rate HZ]
//!   vagconv decode IN.vag OUT.wav
//!   vagconv info IN
//!
//! A VAG file holds one channel.  A stereo WAV or AIFF is written as two files,
//! OUT_L.vag and OUT_R.vag.
//!
//! Exit status: 0 success, 1 usage or I/O error, 4 format error (unsupported
//! or malformed input).

mod output;

use std::path::PathBuf;
use std::process::ExitCode;
use vagconv::{
    count_sound_samples, decode_vag, encode_vag, nearest_block_values, parse_sound, write_wav,
    SoundFormat, StoredLoop, VagError,
};

const USAGE: &str = "usage:
  vagconv encode IN OUT.vag [--loop START:END | --file-loop | --whole-loop] [--name TEXT] [--rate HZ]
  vagconv decode IN.vag OUT.wav
  vagconv info IN

options:
  -h, --help        print this usage and exit
  -v, --version     print program version and exit

  encode:
    --loop START:END     loop range in samples; both must be multiples of 28
    --file-loop          use the loop stored in the input WAV (smpl) or AIFF (INST/MARK)
    --whole-loop         loop the entire sound (0 to length; length must be a multiple of 28)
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

fn format_nearest(values: &[u64]) -> String {
    match values {
        [] => "none (sound is shorter than 28 samples)".into(),
        [a] => format!("{a}"),
        [a, b] => format!("{a} or {b}"),
        many => many.iter().map(|v| v.to_string()).collect::<Vec<_>>().join(", "),
    }
}

fn validate_loop_range(start: u64, end: u64, frames: u64) -> Result<(u64, u64), String> {
    let last = (frames / 28) * 28;
    if end <= start {
        return Err(format!("loop END ({end}) must be after START ({start})"));
    }
    if last == 0 {
        return Err(format!(
            "the sound has {frames} samples; a loop needs at least 28 samples (one block)"
        ));
    }
    if end > frames {
        return Err(format!(
            "loop END ({end}) is beyond the end of the sound ({frames} samples; last valid end is {last})"
        ));
    }
    if start % 28 != 0 {
        let max_start = if end % 28 == 0 && end >= 28 {
            end - 28
        } else {
            last.saturating_sub(28)
        };
        let near = nearest_block_values(start, 0, max_start);
        return Err(format!(
            "loop START ({start}) is not a multiple of 28 samples (one block); nearest valid: {}",
            format_nearest(&near)
        ));
    }
    if end % 28 != 0 {
        let min_end = start.saturating_add(28);
        let near = nearest_block_values(end, min_end, last);
        return Err(format!(
            "loop END ({end}) is not a multiple of 28 samples (one block); nearest valid: {}",
            format_nearest(&near)
        ));
    }
    Ok((start, end))
}

fn describe_stored_loop(loop_info: &StoredLoop) -> String {
    match loop_info {
        StoredLoop::Forward { start, end, limited_repeats: None } => format!("{start}:{end} (forward)"),
        StoredLoop::Forward { start, end, limited_repeats: Some(n) } => {
            format!("{start}:{end} (forward, {n} repeats)")
        }
        StoredLoop::Unsupported(why) => format!("unsupported ({why})"),
    }
}

fn encode_cmd(args: &[String]) -> ExitCode {
    let mut input: Option<PathBuf> = None;
    let mut output: Option<PathBuf> = None;
    let mut explicit_loop: Option<(u64, u64)> = None;
    let mut file_loop = false;
    let mut whole_loop = false;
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
                        explicit_loop = Some((start, end));
                    }
                    None => return fail("--loop needs START:END".into()),
                }
            }
            "--file-loop" => {
                file_loop = true;
            }
            "--whole-loop" => {
                whole_loop = true;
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

    let loop_modes = usize::from(explicit_loop.is_some()) + usize::from(file_loop) + usize::from(whole_loop);
    if loop_modes > 1 {
        return fail("--loop, --file-loop and --whole-loop cannot be combined".into());
    }

    let input = match input {
        Some(p) => p,
        None => return fail("encode needs input sound file and output.vag".into()),
    };
    let output = match output {
        Some(p) => p,
        None => return fail("encode needs input sound file and output.vag".into()),
    };

    let sound_data = match std::fs::read(&input) {
        Ok(d) => d,
        Err(e) => return fail(format!("cannot read {}: {e}", input.display())),
    };

    let sound = match parse_sound(&sound_data) {
        Ok(s) => s,
        Err(VagError::Io(e)) => return fail(format!("{}: {e}", input.display())),
        Err(e) => return format_error(format!("{}: {e}", input.display())),
    };

    // An empty sound (0 samples) has no sound to encode.
    if sound.samples.is_empty() {
        return format_error(format!("{}: the sound file has no samples", input.display()));
    }

    let channels = sound.channels;
    let frames = (sound.samples.len() / usize::from(channels)) as u64;

    let loop_range = if let Some((start, end)) = explicit_loop {
        match validate_loop_range(start, end, frames) {
            Ok(r) => Some(r),
            Err(why) => return format_error(why),
        }
    } else if whole_loop {
        if frames < 28 {
            return format_error(format!(
                "--whole-loop needs at least 28 samples (one block), file has {frames}"
            ));
        }
        if frames % 28 != 0 {
            let below = (frames / 28) * 28;
            return format_error(format!(
                "--whole-loop: sound length {frames} is not a multiple of 28 samples (one block); cut it to {below} samples"
            ));
        }
        Some((0, frames))
    } else if file_loop {
        match &sound.stored_loop {
            None => return format_error(format!("{}: no loop stored in file", input.display())),
            Some(StoredLoop::Unsupported(why)) => {
                return format_error(format!("{}: {why}", input.display()))
            }
            Some(StoredLoop::Forward { start, end, limited_repeats }) => {
                let checked = match validate_loop_range(*start, *end, frames) {
                    Ok(r) => r,
                    Err(why) => return format_error(format!("{}: {why}", input.display())),
                };
                if let Some(n) = limited_repeats {
                    eprintln!(
                        "vagconv: note: {}: file loop specifies {n} repeats, but a VAG loop repeats for ever",
                        input.display()
                    );
                }
                Some(checked)
            }
        }
    } else {
        if let Some(stored) = &sound.stored_loop {
            eprintln!(
                "vagconv: note: {} has a stored loop ({}), not used; pass --file-loop to use it",
                input.display(),
                describe_stored_loop(stored)
            );
        }
        None
    };

    let sample_rate = rate.unwrap_or(sound.sample_rate);
    // The effective rate must be valid: not 0, and rate * channels * 2 must
    // fit 32 bits.  This covers the file's own rate and --rate alike.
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

    let channels_out = match encode_vag(&sound.samples, channels, sample_rate, &name_str, loop_range) {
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
        if let Err(why) = output::check_file_name(&output) {
            return fail(why);
        }
        let l_path = stereo_path(&output, "L");
        let r_path = stereo_path(&output, "R");
        if let Err(why) = output::write(&[(&l_path, &channels_out[0]), (&r_path, &channels_out[1])], &input) {
            return fail(why);
        }
        eprintln!(
            "vagconv: wrote {} ({} bytes) and {} ({} bytes)",
            l_path.display(),
            channels_out[0].len(),
            r_path.display(),
            channels_out[1].len()
        );
    } else {
        if let Err(why) = output::write(&[(&output, &channels_out[0])], &input) {
            return fail(why);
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

    if let Err(why) = output::write(&[(&output, &wav_data)], &input) {
        return fail(why);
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
        None => return fail("info needs an input file".into()),
    };

    let data = match std::fs::read(&input) {
        Ok(d) => d,
        Err(e) => return fail(format!("cannot read {}: {e}", input.display())),
    };

    if data.len() >= 4 && &data[0..4] == b"VAGp" {
        if data.len() < 0x30 {
            return format_error(format!("{}: not a VAG file", input.display()));
        }
        let version = u32::from_be_bytes(data[0x04..0x08].try_into().unwrap());
        let sound_size = u32::from_be_bytes(data[0x0C..0x10].try_into().unwrap());
        let sample_rate = u32::from_be_bytes(data[0x10..0x14].try_into().unwrap());
        let name = &data[0x20..0x30];
        let name_len = name.iter().position(|&b| b == 0).unwrap_or(16);
        let name_str = String::from_utf8_lossy(&name[..name_len]);

        // The sample count is the same one decode yields: blocks up to and with
        // the one whose bit 0 is set, without the zero block.  A file that does
        // not hold what its header claims is an error.
        let samples = match count_sound_samples(&data) {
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
        return ExitCode::SUCCESS;
    }

    match parse_sound(&data) {
        Ok(sound) => {
            let fmt_name = match sound.format {
                SoundFormat::Wav => "WAV",
                SoundFormat::Aiff => "AIFF",
                SoundFormat::AiffC => "AIFF-C",
            };
            let frames = sound.samples.len() / usize::from(sound.channels);
            let loop_text = match &sound.stored_loop {
                None => "none".to_string(),
                Some(stored) => describe_stored_loop(stored),
            };
            println!("{fmt_name} file: {}", input.display());
            println!("Sample rate: {} Hz", sound.sample_rate);
            println!("Channels: {}", sound.channels);
            println!("Samples: {frames}");
            println!("Stored loop: {loop_text}");
            ExitCode::SUCCESS
        }
        Err(VagError::Io(e)) => fail(format!("{}: {e}", input.display())),
        Err(e) => format_error(format!("{}: {e}", input.display())),
    }
}