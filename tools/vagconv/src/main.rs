//! vagconv: convert between WAV/AIFF (PCM 16-bit) and VAG (SPU ADPCM).
//!
//!   vagconv encode IN OUT.vag [--loop START:END | --file-loop | --whole-loop] [--name TEXT] [--rate HZ]
//!   vagconv build [--out-dir DIR] [--force] PROJECT.vagproj
//!   vagconv decode IN.vag OUT.wav
//!   vagconv info IN
//!
//! A VAG file holds one channel.  A stereo WAV or AIFF is written as two files,
//! OUT_L.vag and OUT_R.vag.
//!
//! Exit status: 0 success, 1 usage or I/O error, 4 format error (unsupported
//! or malformed input).

mod output;

use project_file::VagLoop;
use std::path::{Path, PathBuf};
use std::process::ExitCode;
use vagconv::{
    count_sound_samples, decode_vag, encode_vag, nearest_loop_ranges, parse_sound, write_wav,
    SoundFormat, StoredLoop, VagError,
};

const USAGE: &str = "usage:
  vagconv encode IN OUT.vag [--loop START:END | --file-loop | --whole-loop] [--name TEXT] [--rate HZ]
  vagconv build [--out-dir DIR] [--force] PROJECT.vagproj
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

  build:
    --out-dir DIR        write outputs below DIR instead of beside the project file
    -f, --force          replace existing regular output files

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
        Some("build") => build_cmd(&rest),
        Some("decode") => decode_cmd(&rest),
        Some("info") => info_cmd(&rest),
        Some(other) => {
            eprintln!("vagconv: unknown command: {other}");
            usage()
        }
        None => usage(),
    }
}

fn format_ranges(ranges: &[(u64, u64)]) -> String {
    match ranges {
        [] => String::new(),
        [(s, e)] => format!("{s}:{e}"),
        [(s1, e1), (s2, e2)] => format!("{s1}:{e1} or {s2}:{e2}"),
        many => many.iter().map(|(s, e)| format!("{s}:{e}")).collect::<Vec<_>>().join(", "),
    }
}

fn validate_loop_range(start: u64, end: u64, frames: u64) -> Result<(u64, u64), String> {
    if frames < 28 {
        return Err(format!(
            "the sound is shorter than 28 samples ({frames} samples); a loop needs at least 28 samples (one block)"
        ));
    }
    if end <= start {
        let near = nearest_loop_ranges(start, end, frames);
        return Err(format!(
            "loop END ({end}) must be after START ({start}); nearest valid: {}",
            format_ranges(&near)
        ));
    }
    if end > frames {
        let near = nearest_loop_ranges(start, end, frames);
        return Err(format!(
            "loop END ({end}) is beyond the end of the sound ({frames} samples); nearest valid: {}",
            format_ranges(&near)
        ));
    }
    if start % 28 != 0 || end % 28 != 0 {
        let near = nearest_loop_ranges(start, end, frames);
        return Err(format!(
            "loop range {start}:{end} is not a multiple of 28 samples (one block); nearest valid: {}",
            format_ranges(&near)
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

#[derive(Clone, Copy, PartialEq, Eq)]
enum LoopOrigin {
    Cli,
    Project,
}

enum EncodeErr {
    Io(String),
    Format(String),
}

fn read_sound(input: &Path) -> Result<vagconv::PcmSound, EncodeErr> {
    let data = std::fs::read(input)
        .map_err(|e| EncodeErr::Io(format!("cannot read {}: {e}", input.display())))?;
    parse_sound(&data).map_err(|err| match err {
        VagError::Io(e) => EncodeErr::Io(format!("{}: {e}", input.display())),
        e => EncodeErr::Format(format!("{}: {e}", input.display())),
    })
}

fn encode_sound(
    input: &Path,
    sound: &vagconv::PcmSound,
    loop_spec: Option<VagLoop>,
    origin: LoopOrigin,
    name: Option<&str>,
    rate: Option<u32>,
) -> Result<Vec<Vec<u8>>, EncodeErr> {
    // An empty sound (0 samples) has no sound to encode.
    if sound.samples.is_empty() {
        return Err(EncodeErr::Format(format!("{}: the sound file has no samples", input.display())));
    }

    let channels = sound.channels;
    let frames = (sound.samples.len() / usize::from(channels)) as u64;

    let (entry, whole, use_file) = match origin {
        LoopOrigin::Cli => ("", "--whole-loop", "pass --file-loop"),
        LoopOrigin::Project => ("\"loop\": ", "\"loop\": \"whole\"", "set \"loop\": \"file\""),
    };
    let loop_range = match loop_spec {
        Some(VagLoop::Range { start, end }) => Some(
            validate_loop_range(start, end, frames)
                .map_err(|why| EncodeErr::Format(format!("{entry}{why}")))?,
        ),
        Some(VagLoop::Whole) => {
            if frames < 28 {
                return Err(EncodeErr::Format(format!(
                    "{whole} needs at least 28 samples (one block), file has {frames}"
                )));
            }
            if frames % 28 != 0 {
                let below = (frames / 28) * 28;
                return Err(EncodeErr::Format(format!(
                    "{whole}: sound length {frames} is not a multiple of 28 samples (one block); cut it to {below} samples"
                )));
            }
            Some((0, frames))
        }
        Some(VagLoop::File) => {
            let problem = |why: &str| EncodeErr::Format(format!("{}: {entry}{why}", input.display()));
            let (start, end, repeats) = match &sound.stored_loop {
                None => return Err(problem("no loop stored in file")),
                Some(StoredLoop::Unsupported(why)) => return Err(problem(why)),
                Some(StoredLoop::Forward { start, end, limited_repeats }) => (*start, *end, *limited_repeats),
            };
            let checked = validate_loop_range(start, end, frames).map_err(|why| problem(&why))?;
            if let Some(n) = repeats {
                eprintln!(
                    "vagconv: note: {}: {entry}file loop specifies {n} repeats, but a VAG loop repeats for ever",
                    input.display()
                );
            }
            Some(checked)
        }
        None => {
            if let Some(stored) = &sound.stored_loop {
                eprintln!(
                    "vagconv: note: {} has a stored loop ({}), not used; {use_file} to use it",
                    input.display(),
                    describe_stored_loop(stored)
                );
            }
            None
        }
        Some(VagLoop::None) => None,
    };

    let sample_rate = rate.unwrap_or(sound.sample_rate);
    // The effective rate must be valid: not 0, and rate * channels * 2 must
    // fit 32 bits.  This covers the file's own rate and --rate / "rate" alike.
    let valid_rate = sample_rate != 0
        && (sample_rate as u64)
            .checked_mul(channels as u64)
            .and_then(|v| v.checked_mul(2))
            .map(|v| v <= u32::MAX as u64)
            .unwrap_or(false);
    if !valid_rate {
        return Err(EncodeErr::Format(format!(
            "{}: invalid sample rate {sample_rate}",
            input.display()
        )));
    }
    let name_str = name.unwrap_or_default();

    match encode_vag(&sound.samples, channels, sample_rate, name_str, loop_range) {
        Ok(v) => Ok(v),
        Err(VagError::LoopNotBlockAligned(_, _)) => Err(EncodeErr::Format(
            "loop range is not a multiple of 28 samples (one block)".into(),
        )),
        Err(VagError::InvalidLoop(_, _)) => Err(EncodeErr::Format("invalid loop range".into())),
        Err(err @ (VagError::IncompleteData(_, _) | VagError::InvalidRate(_))) => {
            Err(EncodeErr::Format(format!("{err}")))
        }
        Err(e) => Err(EncodeErr::Io(format!("{e}"))),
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

    let sound = match read_sound(&input) {
        Ok(sound) => sound,
        Err(EncodeErr::Io(why)) => return fail(why),
        Err(EncodeErr::Format(why)) => return format_error(why),
    };

    let loop_spec = if let Some((start, end)) = explicit_loop {
        Some(VagLoop::Range { start, end })
    } else if whole_loop {
        Some(VagLoop::Whole)
    } else if file_loop {
        Some(VagLoop::File)
    } else {
        None
    };

    let channels = sound.channels;
    let channels_out = match encode_sound(&input, &sound, loop_spec, LoopOrigin::Cli, name.as_deref(), rate) {
        Ok(v) => v,
        Err(EncodeErr::Io(why)) => return fail(why),
        Err(EncodeErr::Format(why)) => return format_error(why),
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

/// `vagconv build [--out-dir DIR] [--force] PROJECT.vagproj`: encode the VAG
/// file(s) of a project file.  The bytes are those of `encode` with the same
/// inputs and settings.
fn build_cmd(args: &[String]) -> ExitCode {
    let mut out_dir: Option<&Path> = None;
    let mut force = false;
    let mut positional: Vec<&Path> = Vec::new();
    let mut it = args.iter();
    while let Some(arg) = it.next() {
        match arg.as_str() {
            "--out-dir" if out_dir.is_some() => return fail("build: --out-dir given twice".into()),
            "--out-dir" => match it.next() {
                Some(dir) if !dir.is_empty() && !dir.starts_with('-') => {
                    out_dir = Some(Path::new(dir));
                }
                _ => return fail("build: --out-dir needs a value".into()),
            },
            "--force" | "-f" => force = true,
            other if other.starts_with('-') => return fail(format!("unknown option: {other}")),
            _ => positional.push(Path::new(arg)),
        }
    }
    let [file] = positional[..] else {
        return fail(format!("build: exactly one project file is needed, {} given", positional.len()));
    };
    match build(file, out_dir, force) {
        Ok(()) => ExitCode::SUCCESS,
        Err(EncodeErr::Io(why)) => fail(format!("{}: {why}", file.display())),
        Err(EncodeErr::Format(why)) => format_error(format!("{}: {why}", file.display())),
    }
}

fn build(file: &Path, out_dir: Option<&Path>, force: bool) -> Result<(), EncodeErr> {
    let project = project_file::VagProject::read(file).map_err(EncodeErr::Io)?;
    let input_path = project_file::input_path(file, &project.input).map_err(EncodeErr::Io)?;
    let sound = read_sound(&input_path)?;

    let out_rels: Vec<String> = if sound.channels == 2 {
        ["L", "R"].into_iter()
            .map(|side| stereo_path(Path::new(&project.output), side).to_string_lossy().into_owned())
            .collect()
    } else {
        vec![project.output.clone()]
    };
    let out_paths: Vec<PathBuf> = out_rels
        .iter()
        .map(|rel| project_file::output_path(file, out_dir, rel))
        .collect::<Result<_, _>>()
        .map_err(EncodeErr::Io)?;

    let sources = [input_path.as_path(), file];
    for p in &out_paths {
        project_file::place::check(p, p, &sources, force).map_err(EncodeErr::Io)?;
    }

    let channels_out = encode_sound(
        &input_path,
        &sound,
        project.loop_mode,
        LoopOrigin::Project,
        project.name.as_deref(),
        project.rate,
    )?;

    let make = |folder: &Path| {
        std::fs::create_dir_all(folder)
            .map_err(|e| EncodeErr::Io(format!("cannot create {}: {e}", folder.display())))
    };
    if let Some(dir) = out_dir {
        make(dir)?;
        // Only now is it certain what is in it.
        for rel in &out_rels {
            project_file::output_path(file, out_dir, rel).map_err(EncodeErr::Io)?;
        }
    }
    for p in &out_paths {
        if let Some(folder) = p.parent().filter(|f| !f.as_os_str().is_empty()) {
            make(folder)?;
        }
    }

    let pairs: Vec<(&Path, &[u8])> = out_paths
        .iter()
        .zip(&channels_out)
        .map(|(p, data)| (p.as_path(), data.as_slice()))
        .collect();
    project_file::place::write_all(&pairs, &sources, force).map_err(EncodeErr::Io)?;

    if pairs.len() == 2 {
        eprintln!(
            "vagconv: wrote {} ({} bytes) and {} ({} bytes)",
            pairs[0].0.display(),
            pairs[0].1.len(),
            pairs[1].0.display(),
            pairs[1].1.len()
        );
    } else {
        eprintln!("vagconv: wrote {} ({} bytes)", pairs[0].0.display(), pairs[0].1.len());
    }
    Ok(())
}

/// The path for a stereo channel file: OUT_L.vag or OUT_R.vag, replacing the
/// extension of the given output path.
fn stereo_path(output: &Path, channel: &str) -> PathBuf {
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
        Err(VagError::NotSound) => format_error(format!(
            "{}: not a supported VAG, WAV or AIFF/AIFF-C file",
            input.display()
        )),
        Err(VagError::Io(e)) => fail(format!("{}: {e}", input.display())),
        Err(e) => format_error(format!("{}: {e}", input.display())),
    }
}
