//! pamftool: read, inspect, extract and mux PAMF (PlayStation Advanced Media
//! Format) files.
//!
//! Usage:
//!   pamftool info IN.pam
//!   pamftool extract IN.pam OUTDIR
//!   pamftool create --video IN.h264 [--lpcm IN.pcm] OUT.pam
//!   pamftool build PROJECT.pamfproj [--out-dir DIR]
//!   pamftool mux --like TEMPLATE.pam OUT.pam STREAM...
//!   pamftool --version
//!
//! `info` prints the header, the stream table (type, channel, parameters), the
//! presentation times, the mux rate and the entry-point tables.  `extract`
//! writes each elementary stream to its own file under OUTDIR.  `create` makes
//! a new PAMF from separate streams, without a template.  `build` does the same with
//! the inputs and settings of a project file.  `mux` puts
//! finished elementary streams back together into a PAMF, taking the fields
//! that are not established from a template file.
//!
//! The PAMF header layout was measured from existing files; see the library
//! module note for the field table and what is still open.

use project_file::place;

use std::process::ExitCode;

fn main() -> ExitCode {
    let args: Vec<std::ffi::OsString> = std::env::args_os().skip(1).collect();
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
    match args[0].to_str() {
        Some("info") => info_cmd(&args[1..]),
        Some("extract") => extract_cmd(&args[1..]),
        Some("create") => create_cmd(&args[1..]),
        Some("build") => build_cmd(&args[1..]),
        Some("mux") => mux_cmd(&args[1..]),
        Some("version") | Some("-v") | Some("--version") => {
            println!("{}", version_line());
            ExitCode::SUCCESS
        }
        other => {
            eprintln!("pamftool: unknown command: {}", other.unwrap_or("<non-UTF-8>"));
            eprintln!("{}", usage());
            ExitCode::FAILURE
        }
    }
}

fn version_line() -> String {
    format!("pamftool: version {} (PS3 Custom Toolchain)", ps3dk_version::VERSION)
}

fn usage() -> String {
    format!(
        "{}\n\
         \n\
         Usage:\n\
         \x20 pamftool info IN.pam\n\
         \x20 pamftool extract [--force] IN.pam OUTDIR\n\
         \x20 pamftool create --video IN.h264 [--lpcm IN.pcm] [--fps RATE]\n\
         \x20                 [--mux-rate N] [--force] OUT.pam\n\
         \x20 pamftool build [--out-dir DIR] [--force] PROJECT.pamfproj\n\
         \x20 pamftool mux --like TEMPLATE.pam [--force] OUT.pam STREAM...\n\
         \x20 pamftool --version\n\
         \n\
         --force replaces an existing output file; without it an existing\n\
         output file is refused.\n\
         \n\
         create makes a new PAMF from one progressive H.264 stream and at most\n\
         one raw LPCM stream (48 kHz, 16 bit, stereo, big-endian).  --fps is\n\
         needed when the video states no fixed frame rate: {}.\n\
         --mux-rate is the highest data rate in units of 50 bytes per second\n\
         (default {}, which is {} bytes per second).\n\
         \n\
         build makes the PAMF of a project file, as create does.  The output\n\
         goes beside the project file, or into DIR.\n\
         \n\
         mux takes the fields that are not established\n\
         (some stream-entry parameter bits, the rate codes other than 1, the low\n\
         bits of an entry point) from the template file named by --like; it\n\
         refuses to run without it.\n",
        version_line(),
        pamftool::FRAME_RATES.map(|r| r.name()).join(", "),
        pamftool::DEFAULT_MUX_RATE,
        u64::from(pamftool::DEFAULT_MUX_RATE) * 50
    )
}

fn fail(message: String) -> ExitCode {
    eprintln!("pamftool: {message}");
    ExitCode::from(1)
}

fn read_input(path: &std::path::Path) -> Result<Vec<u8>, ExitCode> {
    pamftool::read_file(path).map_err(|e| fail(format!("cannot read {}: {e}", path.display())))
}

/// `pamftool info IN.pam`: print the header, the stream table, the presentation
/// times, the mux rate and the entry-point tables.
fn info_cmd(args: &[std::ffi::OsString]) -> ExitCode {
    for a in args {
        if a.to_string_lossy().starts_with('-') {
            return fail(format!("unknown option: {}", a.to_string_lossy()));
        }
    }
    if args.len() != 1 {
        eprintln!("{}", usage());
        return ExitCode::FAILURE;
    }
    let data = match read_input(std::path::Path::new(&args[0])) {
        Ok(d) => d,
        Err(code) => return code,
    };
    let file = match pamftool::parse_pamf(&data) {
        Ok(f) => f,
        Err(e) => return fail(e.to_string()),
    };
    print_info(&file);
    ExitCode::SUCCESS
}

/// Print the parsed file.  The fields whose meaning is not established (some
/// stream-entry parameter bits, the rate codes other than 1, the low bits of an
/// entry point) are printed raw as hex, never guessed.
fn print_info(file: &pamftool::PamfFile) {
    println!("PAMF file");
    // The version is ASCII in the measured files ('0041'); print it as text
    // when every byte is printable, and as raw hex otherwise.
    if file.version.iter().all(|b| b.is_ascii_graphic()) {
        println!("  version:        '{}'", String::from_utf8_lossy(&file.version));
    } else {
        println!("  version:        {:02x?}", file.version);
    }
    println!("  header size:    {} bytes ({} x 2048)", file.header_size_2048 as u64 * 2048, file.header_size_2048);
    println!("  data size:      {} bytes ({} x 2048)", file.data_size_2048 as u64 * 2048, file.data_size_2048);
    println!("  sequence time:  {} .. {} (90 kHz)", file.sequence.start, file.sequence.end);
    println!("  period time:    {} .. {} (90 kHz)", file.period.start, file.period.end);
    println!("  mux rate bound: {} (raw)", file.mux_rate_bound);
    println!("  STD delay:      {} (90 kHz)", file.std_delay_bound);
    println!("  streams:        {}", file.stream_count);
    println!("  grouping periods: {}", file.grouping_periods);
    println!("  groups:         {}", file.group_count);

    // The reserved 0x10..0x4F block: zero in every measured file; print it if
    // it is not.
    if !file.reserved_zero_block.iter().all(|&b| b == 0) {
        println!("  reserved 0x10..0x4F (non-zero, raw):");
        for chunk in file.reserved_zero_block.chunks(16) {
            println!("    {:02x?}", chunk);
        }
    }

    for (i, stream) in file.streams.iter().enumerate() {
        println!("  stream {i}:");
        println!("    type:       {:02x} ({})", stream.stream_type.byte(), stream.stream_type.name());
        println!("    stream id:  {:02x}", stream.stream_id);
        println!("    private id: {:02x}", stream.private_id);
        println!("    P-STD buf:  {:04x} (scale={}, size={})",
            stream.pstd_buffer,
            (stream.pstd_buffer >> 13) & 1,
            stream.pstd_buffer & 0x1FFF);
        println!("    EP table:   offset={} count={}", stream.ep_table_offset, stream.ep_count);
        if let Some(v) = &stream.params.video {
            match v {
                pamftool::VideoParams::Avc(a) => {
                    println!("    video:      profile={} level={} flags/frc={:02x} aspect={} {}x{}",
                        a.profile, a.level, a.flags_and_frc, a.aspect_code, a.width, a.height);
                    println!("    avc bits:   frameMbsOnly={} videoSignalInfo={} frameRateCode={}",
                        a.frame_mbs_only_flag, a.video_signal_info_flag, a.frame_rate_code);
                    println!("    avc bits:   entropyCodingMode={} deblockingFilter={} minNumSlicePerPictureIdc={} nfwIdc={} maxMeanBitrate={}",
                        a.entropy_coding_mode_flag, a.deblocking_filter_flag,
                        a.min_num_slice_per_picture_idc, a.nfw_idc, a.max_mean_bitrate);
                    if let Some((sw, sh)) = a.sar {
                        println!("    avc sar:    sarWidth={} sarHeight={}", sw, sh);
                    }
                    println!("    avc crop:   left={} right={} top={} bottom={}", a.frame_crop.0, a.frame_crop.1, a.frame_crop.2, a.frame_crop.3);
                    if let Some(sig) = a.signal {
                        println!("    avc signal: videoFormat={} videoFullRange={} colourPrimaries={} transferCharacteristics={} matrixCoefficients={}",
                            sig.video_format, sig.video_full_range_flag, sig.colour_primaries,
                            sig.transfer_characteristics, sig.matrix_coefficients);
                    }
                }
                pamftool::VideoParams::M2v(m) => {
                    println!("    video:      profileAndLevel={:02x} flags/frc={:02x} aspect={} {}x{} (exact {}x{})",
                        m.profile_and_level, m.flags_and_frc, m.aspect_code, m.width, m.height,
                        m.exact_size.0, m.exact_size.1);
                    println!("    m2v bits:   progressiveSequence={} videoSignalInfo={} frameRateCode={}",
                        m.progressive_sequence, m.video_signal_info_flag, m.frame_rate_code);
                    if let Some((sw, sh)) = m.sar {
                        println!("    m2v sar:    sarWidth={} sarHeight={}", sw, sh);
                    }
                    if let Some(sig) = m.signal {
                        println!("    m2v signal: videoFormat={} videoFullRange={} colourPrimaries={} transferCharacteristics={} matrixCoefficients={}",
                            sig.video_format, sig.video_full_range_flag, sig.colour_primaries,
                            sig.transfer_characteristics, sig.matrix_coefficients);
                    }
                }
            }
        }
        if let Some(a) = &stream.params.audio {
            println!("    audio:      channels={} rate-code={}{}",
                a.channels, a.rate_code,
                match a.sample_size_byte {
                    Some(b) => format!(" sample-size-byte={:02x}", b),
                    None => String::new(),
                });
        }
        // The raw parameter block, so the open bits are visible and never guessed.
        println!("    params raw: {:02x?}", stream.params.raw);

        let eps = &file.entry_points[i];
        if !eps.is_empty() {
            println!("    entry points ({}):", eps.len());
            for (j, ep) in eps.iter().enumerate() {
                println!("      [{j}] index/offset={:04x} indexN={} nThRefOffset={} time={} position={}",
                    ep.index_and_offset, ep.index_n,
                    ep.n_th_ref_picture_offset,
                    ep.time, ep.position_2048);
            }
        }
    }
}

/// Check that an output path is free to write: it must not exist, or must be a
/// regular file that --force may replace.  A dangling symlink, a directory, a
/// symlink to a regular file, or any other non-regular file is refused, with or
/// without --force; only the NotFound error kind means "free".  The first
/// check of extract and create; place::check, which every command runs before it writes,
/// also refuses an output that is one of the inputs.
fn check_output_path(path: &std::path::Path, force: bool) -> Result<(), ExitCode> {
    place::may_write(path, path, force).map_err(fail)
}

/// Open an output path for writing: with --force an existing regular file is
/// removed and a new one written in its place (so a hard link to it is not
/// written into); without it the file must not exist (create_new).
fn open_output(path: &std::path::Path, force: bool) -> Result<std::fs::File, ExitCode> {
    use std::fs::OpenOptions;
    // With --force the old file is removed first, so that a hard link to it is
    // not written into (both links would otherwise end up holding the new
    // content).  Only NotFound is fine; any other error is a refusal.  Then the
    // file is created anew, the same as without --force, so the old file is never
    // written into.
    if force {
        if let Err(e) = std::fs::remove_file(path) {
            if e.kind() != std::io::ErrorKind::NotFound {
                return Err(fail(format!("cannot remove {}: {e}", path.display())));
            }
        }
    }
    OpenOptions::new().write(true).create_new(true).open(path)
        .map_err(|e| fail(format!("cannot write {}: {e}", path.display())))
}

/// `pamftool extract IN.pam OUTDIR`: write each elementary stream to its own
/// file under OUTDIR.
///
/// The data is packs of 2048 bytes.  Every pack begins with a 14-byte pack
/// header `00 00 01 BA` (MPEG-2 form); the low 3 bits of byte 13 are the
/// stuffing length (0 in the measured files, but added).  The first PES or
/// system header is at 14 + stuffing.  Each pack holds one sound or picture PES
/// plus, sometimes, a padding stream (BE) and the system header (BB) / private
/// stream 2 (BF) of an entry-point pack; the lengths always end exactly at 2048.
///
/// A PES header is: start code 3 (`00 00 01`), stream id 1, length 2 (big-
/// endian, counts everything after it), two flag bytes, one byte header length H,
/// then H bytes.  The payload is at PES start + 9 + H and ends at PES start + 6
/// + length.  H is read, never derived from the flags (stuffing occurs).  BB, BF
/// and BE have no 9-byte header: skip 6 + length.
///
/// Routing: video by the stream id (E0, E1, ...), private streams by the pair
/// (BD, private id) against the stream table.  A file where a length leaves the
/// pack, a pack has no BA header, or a packet belongs to no stream of the table
/// is refused.  The LPCM and user data are written as they are, without a
/// container.  For the private stream (BD) exactly 4 bytes at the start of the
/// payload are not part of the stream (byte 0 is the private id); they are
/// stripped.
fn extract_cmd(args: &[std::ffi::OsString]) -> ExitCode {
    // Options: --force overwrites existing output files.
    let mut force = false;
    let mut positional: Vec<std::ffi::OsString> = Vec::new();
    for a in args {
        let text = a.to_string_lossy();
        match text.as_ref() {
            "--force" | "-f" => force = true,
            other if other.starts_with('-') => return fail(format!("unknown option: {other}")),
            _ => positional.push(a.clone()),
        }
    }
    if positional.len() != 2 {
        eprintln!("{}", usage());
        return ExitCode::FAILURE;
    }
    let data = match read_input(std::path::Path::new(&positional[0])) {
        Ok(d) => d,
        Err(code) => return code,
    };
    let file = match pamftool::parse_pamf(&data) {
        Ok(f) => f,
        Err(e) => return fail(e.to_string()),
    };
    let outdir = std::path::Path::new(&positional[1]);
    // Check every pack FIRST, collecting each stream's payload, so that a
    // refused file leaves no partial output behind.
    let payloads = match pamftool::extract_streams(&file) {
        Ok(p) => p,
        Err(e) => return fail(e.to_string()),
    };
    // Check ALL output paths before the first write: whatever exists there and
    // is not a regular file (directory, symlink, device) is refused, with or
    // without --force.  A dangling symlink is refused too: only NotFound means
    // "free".  With --force a regular file is replaced.
    let mut out_paths: Vec<std::path::PathBuf> = Vec::new();
    for (i, stream) in file.streams.iter().enumerate() {
        let path = outdir.join(stream.file_name(i));
        if let Err(code) = check_output_path(&path, force) {
            return code;
        }
        out_paths.push(path);
    }
    // Every pack checked out and every output path free: only now is the output
    // directory created, so a refused file leaves no empty directory behind.
    // A path like "in/new/.." leads to "in" only now, so every output path and
    // its inputs are checked again here before anything is written.
    if let Err(e) = std::fs::create_dir_all(outdir) {
        return fail(format!("cannot create {}: {e}", outdir.display()));
    }
    for path in &out_paths {
        if let Err(why) = place::check(path, path, &[std::path::Path::new(&positional[0])], force) {
            return fail(why);
        }
    }
    // Write the files.  A real write error halfway (disk full) may leave a part
    // of the files behind; that is the one case where partial output can appear.
    use std::io::Write;
    for (i, path) in out_paths.iter().enumerate() {
        let mut f = match open_output(path, force) {
            Ok(f) => f,
            Err(code) => return code,
        };
        if let Err(e) = f.write_all(&payloads[i]) {
            return fail(format!("write error: {e}"));
        }
    }
    println!("extracted {} packs to {} streams under {}", file.data.len() / 2048, file.streams.len(), outdir.display());
    ExitCode::SUCCESS
}

/// `pamftool create --video IN.h264 [--lpcm IN.pcm] OUT.pam`: make a new PAMF.
///
/// Everything is read, built and checked in memory first; an existing output is
/// touched only when the new file is complete.
fn create_cmd(args: &[std::ffi::OsString]) -> ExitCode {
    let mut video: Option<&std::ffi::OsString> = None;
    let mut lpcm: Option<&std::ffi::OsString> = None;
    let mut fps: Option<&std::ffi::OsString> = None;
    let mut mux_rate: Option<&std::ffi::OsString> = None;
    let mut force = false;
    let mut positional: Vec<&std::ffi::OsString> = Vec::new();
    let mut it = args.iter();
    while let Some(arg) = it.next() {
        let text = arg.to_string_lossy();
        let slot = match text.as_ref() {
            "--video" => &mut video,
            "--lpcm" => &mut lpcm,
            "--fps" => &mut fps,
            "--mux-rate" => &mut mux_rate,
            "--force" | "-f" => {
                force = true;
                continue;
            }
            other if other.starts_with('-') => return fail(format!("unknown option: {other}")),
            _ => {
                positional.push(arg);
                continue;
            }
        };
        if slot.is_some() {
            return fail(format!("create: {text} given twice"));
        }
        match it.next() {
            Some(value) if !value.to_string_lossy().starts_with('-') => *slot = Some(value),
            _ => return fail(format!("create: {text} needs a value")),
        }
    }
    let Some(video) = video else {
        return fail("create: --video IN.h264 is needed".to_string());
    };
    let [out_path] = positional[..] else {
        return fail(format!("create: exactly one output file is needed, {} given", positional.len()));
    };
    let mut options = pamftool::CreateOptions::default();
    if let Some(value) = fps {
        let text = value.to_string_lossy();
        options.frame_rate = pamftool::FrameRate::from_name(&text);
        if options.frame_rate.is_none() {
            let names = pamftool::FRAME_RATES.map(|r| r.name()).join(", ");
            return fail(format!("create: --fps {text} is not one of {names}"));
        }
    }
    if let Some(value) = mux_rate {
        let text = value.to_string_lossy();
        options.mux_rate = match text.parse() {
            Ok(rate) => rate,
            Err(_) => return fail(format!("create: --mux-rate {text} is not a number from 1 to {}", pamftool::MAX_MUX_RATE)),
        };
    }
    let out_path = std::path::Path::new(out_path);
    if let Err(code) = check_output_path(out_path, force) {
        return code;
    }
    let sources: Vec<&std::path::Path> = [Some(video), lpcm].into_iter().flatten().map(std::path::Path::new).collect();
    let video = match read_input(std::path::Path::new(video)) {
        Ok(d) => d,
        Err(code) => return code,
    };
    let lpcm = match lpcm.map(|p| read_input(std::path::Path::new(p))).transpose() {
        Ok(d) => d,
        Err(code) => return code,
    };
    // --force must not replace one of the inputs.
    if let Err(why) = place::check(out_path, out_path, &sources, force) {
        return fail(format!("create: {why}"));
    }
    let out = match pamftool::create_pamf(&video, lpcm.as_deref(), &options) {
        Ok(v) => v,
        Err(e) => return fail(e.to_string()),
    };
    if let Err(why) = place::write(out_path, &out, &sources, force) {
        return fail(why);
    }
    println!("created {} ({} bytes)", out_path.display(), out.len());
    ExitCode::SUCCESS
}

/// `pamftool build PROJECT.pamfproj`: make the PAMF of a project file.  It has the bytes
/// that `create` gives with the same inputs and settings.
fn build_cmd(args: &[std::ffi::OsString]) -> ExitCode {
    let mut out_dir: Option<&std::path::Path> = None;
    let mut force = false;
    let mut positional: Vec<&std::path::Path> = Vec::new();
    let mut it = args.iter();
    while let Some(arg) = it.next() {
        match arg.to_string_lossy().as_ref() {
            "--out-dir" if out_dir.is_some() => return fail("build: --out-dir given twice".into()),
            "--out-dir" => match it.next() {
                Some(dir) if !dir.is_empty() && !dir.to_string_lossy().starts_with('-') => out_dir = Some(dir.as_ref()),
                _ => return fail("build: --out-dir needs a value".into()),
            },
            "--force" | "-f" => force = true,
            other if other.starts_with('-') => return fail(format!("unknown option: {other}")),
            _ => positional.push(arg.as_ref()),
        }
    }
    let [file] = positional[..] else {
        return fail(format!("build: exactly one project file is needed, {} given", positional.len()));
    };
    match build(file, out_dir, force) {
        Ok(()) => ExitCode::SUCCESS,
        Err(why) => fail(format!("{}: {why}", file.display())),
    }
}

fn build(file: &std::path::Path, out_dir: Option<&std::path::Path>, force: bool) -> Result<(), String> {
    let project = project_file::PamfProject::read(file)?;
    let mut options = pamftool::CreateOptions::default();
    if let Some(name) = &project.frame_rate {
        options.frame_rate = Some(pamftool::FrameRate::from_name(name).ok_or_else(|| {
            let names = pamftool::FRAME_RATES.map(|r| format!("{:?}", r.name())).join(", ");
            format!("\"frame_rate\": {name:?} is not one of {names}")
        })?);
    }
    options.mux_rate = project.mux_rate.unwrap_or(options.mux_rate);
    let video_path = project_file::input_path(file, &project.video)?;
    let sound_path = project.sound.as_ref().map(|name| project_file::input_path(file, name)).transpose()?;
    let out_path = project_file::output_path(file, out_dir, &project.output)?;
    let sources: Vec<&std::path::Path> = [Some(&video_path), sound_path.as_ref()].into_iter().flatten().map(|p| p.as_path()).chain([file]).collect();
    place::may_write(&out_path, &out_path, force)?;
    let read = |path: &std::path::Path| pamftool::read_file(path).map_err(|e| format!("cannot read {}: {e}", path.display()));
    let video = read(&video_path)?;
    let sound = match &sound_path {
        None => None,
        Some(path) => {
            let named_wav = path.extension().is_some_and(|e| e.eq_ignore_ascii_case("wav"));
            Some(pamftool::Sound::read(read(path)?, named_wav).map_err(|e| format!("{}: {e}", path.display()))?)
        }
    };
    // Now that the inputs are there, and before the work.
    place::check(&out_path, &out_path, &sources, force)?;
    // The library names the options of create.
    let in_project = |e: pamftool::CreateError| match e {
        pamftool::CreateError::MuxRateOutOfRange(_) => format!("\"mux_rate\": {e}"),
        _ => e.to_string().replace("--fps", "\"frame_rate\"").replace("--mux-rate", "\"mux_rate\""),
    };
    let out = pamftool::create_pamf(&video, sound.as_ref().map(|s| &s.lpcm[..]), &options).map_err(in_project)?;
    let make = |folder: &std::path::Path| std::fs::create_dir_all(folder).map_err(|e| format!("cannot create {}: {e}", folder.display()));
    if let Some(dir) = out_dir {
        make(dir)?;
        // Only now is it certain what is in it.
        project_file::output_path(file, out_dir, &project.output)?;
    }
    if let Some(folder) = out_path.parent().filter(|folder| !folder.as_os_str().is_empty()) {
        make(folder)?;
    }
    place::write(&out_path, &out, &sources, force)?;
    println!("created {} ({} bytes)", out_path.display(), out.len());
    Ok(())
}

/// `pamftool mux --like TEMPLATE.pam OUT.pam STREAM...`: put finished
/// elementary streams back together into a PAMF.
///
/// The fields that are not established (which cellPamf checks, the STD delay,
/// the entry point index bits, the unknown parameter bits) are taken from the
/// template file named by --like; mux refuses to run without it.  The packs are
/// regenerated: the comparison is by meaning, not by bytes (extract of the muxed
/// file gives the same bytes for each stream as extract of the original; info
/// shows the same streams, parameters and times; every entry point has its
/// time).  Sizes, positions, SCR and padding may differ.
fn mux_cmd(args: &[std::ffi::OsString]) -> ExitCode {
    let mut like: Option<std::ffi::OsString> = None;
    let mut force = false;
    let mut positional: Vec<std::ffi::OsString> = Vec::new();
    let mut i = 0;
    while i < args.len() {
        let text = args[i].to_string_lossy();
        match text.as_ref() {
            "--like" => {
                if like.is_some() {
                    return fail("mux: --like given twice".to_string());
                }
                if i + 1 >= args.len() {
                    return fail("mux: --like needs a value (the template file)".to_string());
                }
                let value = &args[i + 1];
                if value.to_string_lossy().starts_with('-') {
                    return fail(format!("mux: --like needs a value, not an option: {}", value.to_string_lossy()));
                }
                like = Some(value.clone());
                i += 2;
            }
            "--force" | "-f" => {
                force = true;
                i += 1;
            }
            other if other.starts_with('-') => return fail(format!("unknown option: {other}")),
            _ => {
                positional.push(args[i].clone());
                i += 1;
            }
        }
    }
    // mux OUT.pam STREAM...  needs at least the output and one stream.
    if positional.len() < 2 {
        eprintln!("{}", usage());
        return ExitCode::FAILURE;
    }
    let like = match like {
        Some(p) => p,
        None => {
            eprintln!("pamftool: mux needs --like TEMPLATE.pam: the fields that are not established (which cellPamf checks, the STD delay, the entry point index bits, the unknown parameter bits) are taken from the template; mux refuses to run without it");
            return ExitCode::FAILURE;
        }
    };
    let template = match read_input(std::path::Path::new(&like)) {
        Ok(d) => d,
        Err(code) => return code,
    };
    let out_path = std::path::Path::new(&positional[0]);
    let inputs: Vec<Vec<u8>> = match positional[1..].iter().map(|p| read_input(std::path::Path::new(p))).collect::<Result<Vec<_>, _>>() {
        Ok(v) => v,
        Err(code) => return code,
    };
    // The output path must be free to write: not a dangling symlink, not a
    // directory, not any other non-regular file, and none of the inputs.  Checked
    // with the same helper extract uses, before anything is written.
    let sources: Vec<&std::path::Path> = std::iter::once(&like).chain(&positional[1..]).map(std::path::Path::new).collect();
    if let Err(why) = place::check(out_path, out_path, &sources, force) {
        return fail(why);
    }
    let out = match pamftool::mux_pamf(&template, &inputs) {
        Ok(v) => v,
        Err(e) => return fail(e.to_string()),
    };
    // Check the rebuilt file: every entry point must point at a pack whose first
    // video PES has the expected stream id.
    let checked = match pamftool::parse_pamf(&out) {
        Ok(f) => f,
        Err(e) => return fail(e.to_string()),
    };
    if let Err(e) = pamftool::check_ep_tables(&checked) {
        return fail(e.to_string());
    }
    let mut f = match open_output(out_path, force) {
        Ok(f) => f,
        Err(code) => return code,
    };
    use std::io::Write;
    if let Err(e) = f.write_all(&out) {
        return fail(format!("write error: {e}"));
    }
    println!("muxed {} input streams into {}", inputs.len(), out_path.display());
    ExitCode::SUCCESS
}
