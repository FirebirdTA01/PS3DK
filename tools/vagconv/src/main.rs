//! vagconv: convert between WAV/AIFF (PCM 16-bit) and VAG (SPU ADPCM).
//!
//!   vagconv encode IN OUT.vag [--loop START:END | --file-loop | --whole-loop] [--name TEXT] [--rate HZ | --exact-loop]
//!   vagconv build [--out-dir DIR] [--force] PROJECT.vagproj
//!   vagconv decode IN.vag OUT.wav
//!   vagconv info IN
//!
//! A VAG file holds one channel.  A stereo WAV or AIFF is written as two files,
//! OUT_L.vag and OUT_R.vag.
//!
//! Exit status: 0 success, 1 usage or I/O error, 4 format error (unsupported
//! or malformed input).

mod batch;
mod output;

use project_file::VagLoop;
use vagconv::encoding::{
    describe_stored_loop, encode_exact_loop, LoopFit, encode_sound, encode_sound_with_channel, read_sound, stereo_path,
    ChannelChoice, EncodeErr, LoopNote, LoopOrigin,
};
use std::path::{Path, PathBuf};
use std::process::ExitCode;
use vagconv::{
    count_sound_samples, decode_vag, parse_sound, write_wav,
    SoundFormat, VagError,
};

const USAGE: &str = "usage:
  vagconv encode IN OUT.vag [--channel left|right] [--loop START:END | --file-loop | --whole-loop] [--name TEXT] [--rate HZ | --exact-loop]
  vagconv encode --out-dir DIR [--force | --skip-existing] [--channel left|right] [--loop START:END | --file-loop | --whole-loop] [--rate HZ | --exact-loop] IN...
  vagconv build [--out-dir DIR] [--force] PROJECT.vagproj
  vagconv decode IN.vag OUT.wav
  vagconv decode --out-dir DIR [--force | --skip-existing] IN.vag...
  vagconv info IN

options:
  -h, --help        print this usage and exit
  -v, --version     print program version and exit

  encode:
    --out-dir DIR        encode one or more inputs into DIR (named from each input stem)
    -f, --force          replace existing regular output files (with --out-dir)
    --skip-existing      skip inputs whose outputs already exist (with --out-dir)
    --channel left|right encode only the left or right channel of a stereo input
    --loop START:END     loop range in samples; both must be multiples of 28
    --file-loop          use the loop stored in the input WAV (smpl) or AIFF (INST/MARK)
    --whole-loop         loop the entire sound (0 to length; length must be a multiple of 28)
    --exact-loop         fit to 28-frame blocks with one of the loop options (instead of --rate)
    --name TEXT           VAG stream name (up to 16 bytes; single-file mode only)
    --rate HZ             sample rate written into the VAG header

  build:
    --out-dir DIR        write outputs below DIR instead of beside the project file
    -f, --force          replace existing regular output files

  decode:
    --out-dir DIR        decode one or more VAG files into DIR (named from each input stem)
    -f, --force          replace existing regular output files (with --out-dir)
    --skip-existing      skip inputs whose output already exists (with --out-dir)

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
    let mut literal = false;

    for a in &args {
        if literal {
            rest.push(a.clone());
            continue;
        }
        match a.as_str() {
            "--" => {
                literal = true;
                rest.push(a.clone());
            }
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

fn loop_note(input: &Path, origin: LoopOrigin, note: LoopNote) {
    let (entry, use_file) = match origin {
        LoopOrigin::Cli => ("", "pass --file-loop"),
        LoopOrigin::Project => ("\"loop\": ", "set \"loop\": \"file\""),
    };
    let path = input.display();
    match note {
        LoopNote::Unused(description) => {
            eprintln!("vagconv: note: {path} has a stored loop ({description}), not used; {use_file} to use it");
        }
        LoopNote::Limited(n) => {
            eprintln!("vagconv: note: {path}: {entry}file loop specifies {n} repeats, but a VAG loop repeats for ever");
        }
    }
}

#[derive(Default)]
struct EncodeOptions {
    loop_spec: Option<VagLoop>,
    rate: Option<u32>,
    channel: Option<ChannelChoice>,
    exact: bool,
}

impl EncodeOptions {
    fn encode(&self, input: &Path, sound: &vagconv::PcmSound, name: Option<&str>)
        -> Result<(Vec<Vec<u8>>, Option<LoopFit>), EncodeErr>
    {
        let note = |note| loop_note(input, LoopOrigin::Cli, note);
        if self.exact {
            let spec = self.loop_spec.clone().expect("exact loop checked at argument parsing");
            let (data, fit) = encode_exact_loop(input, sound, spec, name, self.channel, note)?;
            Ok((data, Some(fit)))
        } else {
            let data = encode_sound_with_channel(input, sound, self.loop_spec.clone(), LoopOrigin::Cli,
                name, self.rate, self.channel, note)?;
            Ok((data, None))
        }
    }
}

fn encode_cmd(args: &[String]) -> ExitCode {
    let mut positional: Vec<PathBuf> = Vec::new();
    let mut out_dir: Option<PathBuf> = None;
    let mut force = false;
    let mut skip_existing = false;
    let mut explicit_loop: Option<(u64, u64)> = None;
    let mut file_loop = false;
    let mut whole_loop = false;
    let mut exact = false;
    let mut loop_options = 0;
    let mut name: Option<String> = None;
    let mut rate: Option<u32> = None;
    let mut channel: Option<ChannelChoice> = None;
    let mut literal = false;

    let mut i = 0;
    while i < args.len() {
        let arg = args[i].as_str();
        if literal {
            positional.push(PathBuf::from(arg));
            i += 1;
            continue;
        }
        match arg {
            "--" => literal = true,
            "--out-dir" => {
                if out_dir.is_some() {
                    return fail("encode: --out-dir given twice".into());
                }
                i += 1;
                match args.get(i) {
                    Some(dir) if !dir.is_empty() && !dir.starts_with('-') => {
                        out_dir = Some(PathBuf::from(dir));
                    }
                    _ => return fail("encode: --out-dir needs a value".into()),
                }
            }
            "--force" | "-f" => force = true,
            "--skip-existing" => skip_existing = true,
            "--loop" => {
                loop_options += 1;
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
            "--exact-loop" => {
                if exact {
                    return fail("--exact-loop given twice".into());
                }
                exact = true;
            }
            "--file-loop" => {
                loop_options += 1;
                file_loop = true;
            }
            "--whole-loop" => {
                loop_options += 1;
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
            "--channel" => {
                if channel.is_some() {
                    return fail("--channel given twice".into());
                }
                i += 1;
                match args.get(i).map(String::as_str) {
                    Some("left") => channel = Some(ChannelChoice::Left),
                    Some("right") => channel = Some(ChannelChoice::Right),
                    Some(other) => return fail(format!("--channel must be left or right, got '{other}'")),
                    None => return fail("--channel needs left or right".into()),
                }
            }
            a if a.starts_with('-') && a.len() > 1 => {
                eprintln!("vagconv: unknown option: {a}");
                return usage();
            }
            a => positional.push(PathBuf::from(a)),
        }
        i += 1;
    }

    let loop_modes = usize::from(explicit_loop.is_some()) + usize::from(file_loop) + usize::from(whole_loop);
    if loop_modes > 1 {
        return fail("--loop, --file-loop and --whole-loop cannot be combined".into());
    }

    if exact && loop_options != 1 {
        return fail("--exact-loop needs exactly one of --loop, --file-loop or --whole-loop".into());
    }
    if exact && rate.is_some() {
        return fail("--exact-loop and --rate cannot be combined".into());
    }
    let loop_spec = if let Some((start, end)) = explicit_loop {
        Some(VagLoop::Range { start, end })
    } else if whole_loop {
        Some(VagLoop::Whole)
    } else if file_loop {
        Some(VagLoop::File)
    } else {
        None
    };

    let options = EncodeOptions { loop_spec, rate, channel, exact };
    if let Some(out_dir) = out_dir {
        if force && skip_existing {
            return fail("--force and --skip-existing cannot be combined".into());
        }
        if name.is_some() {
            return fail("--name cannot be used with --out-dir".into());
        }
        if positional.is_empty() {
            return fail("encode --out-dir needs at least one input file".into());
        }
        let mode = if force {
            batch::ExistingMode::Force
        } else if skip_existing {
            batch::ExistingMode::Skip
        } else {
            batch::ExistingMode::Refuse
        };
        return batch::encode_batch(&positional, &out_dir, mode, options);
    }

    if force {
        return fail("--force is only valid with --out-dir".into());
    }
    if skip_existing {
        return fail("--skip-existing is only valid with --out-dir".into());
    }
    if positional.len() > 2 {
        return fail("too many arguments".into());
    }
    if positional.len() < 2 {
        return fail("encode needs input sound file and output.vag".into());
    }
    let output = positional.pop().unwrap();
    let input = positional.pop().unwrap();

    let sound = match read_sound(&input) {
        Ok(sound) => sound,
        Err(EncodeErr::Io(why)) => return fail(why),
        Err(EncodeErr::Format(why)) => return format_error(why),
    };

    let channels = sound.channels;
    let (channels_out, fit) = match options.encode(&input, &sound, name.as_deref()) {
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

    if let Some(fit) = fit {
        eprintln!("vagconv: {}: {fit}", input.display());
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

    let out_rels = vagconv::encoding::output_names(&project.output, sound.channels);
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
        |note| loop_note(&input_path, LoopOrigin::Project, note),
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

fn decode_cmd(args: &[String]) -> ExitCode {
    let mut positional: Vec<PathBuf> = Vec::new();
    let mut out_dir: Option<PathBuf> = None;
    let mut force = false;
    let mut skip_existing = false;
    let mut literal = false;

    let mut i = 0;
    while i < args.len() {
        let arg = args[i].as_str();
        if literal {
            positional.push(PathBuf::from(arg));
            i += 1;
            continue;
        }
        match arg {
            "--" => literal = true,
            "--out-dir" => {
                if out_dir.is_some() {
                    return fail("decode: --out-dir given twice".into());
                }
                i += 1;
                match args.get(i) {
                    Some(dir) if !dir.is_empty() && !dir.starts_with('-') => {
                        out_dir = Some(PathBuf::from(dir));
                    }
                    _ => return fail("decode: --out-dir needs a value".into()),
                }
            }
            "--force" | "-f" => force = true,
            "--skip-existing" => skip_existing = true,
            a if a.starts_with('-') && a.len() > 1 => {
                eprintln!("vagconv: unknown option: {a}");
                return usage();
            }
            a => positional.push(PathBuf::from(a)),
        }
        i += 1;
    }

    if let Some(out_dir) = out_dir {
        if force && skip_existing {
            return fail("--force and --skip-existing cannot be combined".into());
        }
        if positional.is_empty() {
            return fail("decode --out-dir needs at least one input file".into());
        }
        let mode = if force {
            batch::ExistingMode::Force
        } else if skip_existing {
            batch::ExistingMode::Skip
        } else {
            batch::ExistingMode::Refuse
        };
        return batch::decode_batch(&positional, &out_dir, mode);
    }

    if force {
        return fail("--force is only valid with --out-dir".into());
    }
    if skip_existing {
        return fail("--skip-existing is only valid with --out-dir".into());
    }
    if positional.len() > 2 {
        return fail("too many arguments".into());
    }
    if positional.len() < 2 {
        return fail("decode needs input.vag and output.wav".into());
    }
    let output = positional.pop().unwrap();
    let input = positional.pop().unwrap();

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
