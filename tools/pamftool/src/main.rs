//! pamftool: read, inspect, extract and mux PAMF (PlayStation Advanced Media
//! Format) files.
//!
//! Usage:
//!   pamftool info IN.pam
//!   pamftool extract IN.pam OUTDIR
//!   pamftool mux --like TEMPLATE.pam OUT.pam STREAM...
//!   pamftool --version
//!
//! `info` prints the header, the stream table (type, channel, parameters), the
//! presentation times, the mux rate and the entry-point tables.  `extract`
//! writes each elementary stream to its own file under OUTDIR.  `mux` puts
//! finished elementary streams back together into a PAMF, taking the fields
//! that are not established from a template file.
//!
//! The PAMF header layout was measured from existing files; see the library
//! module note for the field table and what is still open.

use std::process::ExitCode;

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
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
    match args[0].as_str() {
        "info" => info_cmd(&args[1..]),
        "extract" => extract_cmd(&args[1..]),
        "mux" => mux_cmd(&args[1..]),
        "version" | "-v" | "--version" => {
            println!("{}", version_line());
            ExitCode::SUCCESS
        }
        other => {
            eprintln!("pamftool: unknown command: {other}");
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
         \x20 pamftool extract IN.pam OUTDIR\n\
         \x20 pamftool mux --like TEMPLATE.pam OUT.pam STREAM...\n\
         \x20 pamftool --version\n\
         \n\
         mux takes the fields that are not established (which cellPamf checks,\n\
         the STD delay, the entry point index bits, the unknown parameter bits)\n\
         from the template file named by --like; it refuses to run without it.\n",
        version_line()
    )
}

fn fail(message: String) -> ExitCode {
    eprintln!("pamftool: {message}");
    ExitCode::from(1)
}

fn read_input(path: &str) -> Result<Vec<u8>, ExitCode> {
    std::fs::read(path).map_err(|e| fail(format!("cannot read {path}: {e}")))
}

/// `pamftool info IN.pam`: print the header, the stream table, the presentation
/// times, the mux rate and the entry-point tables.
fn info_cmd(args: &[String]) -> ExitCode {
    if args.len() != 1 {
        eprintln!("{}", usage());
        return ExitCode::FAILURE;
    }
    let data = match read_input(&args[0]) {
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

/// Print the parsed file.  The fields whose meaning is not established (the
/// stream-entry parameter bits the card marks open, the rate codes other than
/// 1, the low bits of an entry point) are printed raw as hex, never guessed.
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
    // it is not, as the card asks.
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
            print!("    video:      profile={} level={} flags/frc={:02x} aspect={} {}x{}",
                v.profile, v.level, v.flags_and_frc, v.aspect_code, v.width, v.height);
            // MPEG-2 carries the exact size at +28/+30; print it too.
            if let Some((w, h)) = v.exact_size {
                print!(" (exact {w}x{h})");
            }
            println!();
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
                println!("      [{j}] index/offset={:04x} time={} position={}",
                    ep.index_and_offset, ep.time, ep.position_2048);
            }
        }
    }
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
fn extract_cmd(args: &[String]) -> ExitCode {
    // Options: --force overwrites existing output files.
    let mut force = false;
    let mut positional: Vec<String> = Vec::new();
    for a in args {
        match a.as_str() {
            "--force" | "-f" => force = true,
            other => positional.push(other.to_string()),
        }
    }
    if positional.len() != 2 {
        eprintln!("{}", usage());
        return ExitCode::FAILURE;
    }
    let data = match read_input(&positional[0]) {
        Ok(d) => d,
        Err(code) => return code,
    };
    let file = match pamftool::parse_pamf(&data) {
        Ok(f) => f,
        Err(e) => return fail(e.to_string()),
    };
    let outdir = std::path::Path::new(&positional[1]);
    if let Err(e) = std::fs::create_dir_all(outdir) {
        return fail(format!("cannot create {outdir:?}: {e}"));
    }
    // The output paths, one per stream, named by index and type.  An existing
    // output file is refused unless --force was given.
    let mut out_paths: Vec<std::path::PathBuf> = Vec::new();
    for (i, stream) in file.streams.iter().enumerate() {
        let path = outdir.join(format!("stream-{i}.{}", stream_extension(stream)));
        if path.exists() && !force {
            return fail(format!("{} exists; pass --force to overwrite it", path.display()));
        }
        out_paths.push(path);
    }
    // Check every pack FIRST, collecting each stream's payload, so that a
    // refused file leaves no partial output behind.  Only after every pack has
    // checked out are the files written.
    let pack_size = 2048usize;
    let packs = file.data.len() / pack_size;
    let mut payloads: Vec<Vec<u8>> = vec![Vec::new(); file.streams.len()];
    for p in 0..packs {
        let pack = &file.data[p * pack_size..(p + 1) * pack_size];
        // Every pack begins with the 14-byte pack header 00 00 01 BA.
        if pack.len() < 14 || pack[0..4] != [0x00, 0x00, 0x01, 0xBA] {
            return fail(format!("pack {p} has no pack header 00 00 01 BA at offset 0"));
        }
        // The low 3 bits of byte 13 are the stuffing length.
        let stuffing = (pack[13] & 0x07) as usize;
        let mut off = 14 + stuffing;
        // Walk the pack by the lengths until the end.
        while off < pack.len() {
            // A start code 00 00 01 must be here.
            if off + 4 > pack.len() || pack[off] != 0x00 || pack[off + 1] != 0x00 || pack[off + 2] != 0x01 {
                return fail(format!("pack {p}: no start code at offset {off}"));
            }
            let stream_id = pack[off + 3];
            // BB (system header), BF (private stream 2) and BE (padding) have no
            // 9-byte header: skip 6 + length.
            if stream_id == 0xBB || stream_id == 0xBF || stream_id == 0xBE {
                if off + 6 > pack.len() {
                    return fail(format!("pack {p}: truncated header at offset {off}"));
                }
                let length = u16::from_be_bytes([pack[off + 4], pack[off + 5]]) as usize;
                let end = off + 6 + length;
                if end > pack.len() {
                    return fail(format!("pack {p}: length {length} leaves the pack at offset {off}"));
                }
                off = end;
                continue;
            }
            // A PES: start code 3, stream id 1, length 2, two flag bytes, one
            // byte header length H, then H bytes.  Payload at +9+H, end at
            // +6+length.
            if off + 9 > pack.len() {
                return fail(format!("pack {p}: truncated PES header at offset {off}"));
            }
            let length = u16::from_be_bytes([pack[off + 4], pack[off + 5]]) as usize;
            let h = pack[off + 8] as usize;
            let payload_start = off + 9 + h;
            let payload_end = off + 6 + length;
            if payload_end > pack.len() {
                return fail(format!("pack {p}: PES length {length} leaves the pack at offset {off}"));
            }
            if payload_start > payload_end {
                return fail(format!("pack {p}: PES header length {h} exceeds the PES length {length}"));
            }
            // Route the payload to the stream's list.
            let idx = match stream_id {
                0xBD => {
                    // The private stream: route by the pair (BD, private id).
                    // Byte 0 of the payload is the private id; the next 3 bytes
                    // are not part of the stream.
                    let private_id = pack[payload_start];
                    file.streams.iter().position(|s| s.stream_id == 0xBD && s.private_id == private_id)
                }
                _ => {
                    // Video (E0, E1, ...) and any other stream: route by the
                    // stream id.
                    file.streams.iter().position(|s| s.stream_id == stream_id)
                }
            };
            match idx {
                Some(idx) => {
                    let payload = if stream_id == 0xBD {
                        // Strip the 4 private-id bytes.
                        &pack[payload_start + 4..payload_end]
                    } else {
                        &pack[payload_start..payload_end]
                    };
                    payloads[idx].extend_from_slice(payload);
                }
                None => {
                    return fail(format!("pack {p}: a packet with stream id {stream_id:02x} belongs to no stream of the table"));
                }
            }
            off = payload_end;
        }
    }
    // Every pack checked out: write the files.
    use std::io::Write;
    for (i, path) in out_paths.iter().enumerate() {
        let mut f = match std::fs::File::create(path) {
            Ok(f) => f,
            Err(e) => return fail(format!("cannot create {}: {e}", path.display())),
        };
        if let Err(e) = f.write_all(&payloads[i]) {
            return fail(format!("write error: {e}"));
        }
    }
    println!("extracted {} packs to {} streams under {}", packs, file.streams.len(), outdir.display());
    ExitCode::SUCCESS
}

/// The file extension for a stream's elementary stream, by type.  LPCM is
/// written raw, so it is named .pcm, not .wav (a .wav needs a RIFF header,
/// which the raw LPCM does not have); the channels, rate and sample size are
/// documented in docs/tools/pamftool.md.
fn stream_extension(stream: &pamftool::Stream) -> &'static str {
    match stream.stream_type {
        pamftool::StreamType::Avc => "h264",
        pamftool::StreamType::M2v => "m2v",
        pamftool::StreamType::Atrac3Plus => "at3",
        pamftool::StreamType::Lpcm => "pcm",
        pamftool::StreamType::Ac3 => "ac3",
        pamftool::StreamType::UserData => "bin",
        pamftool::StreamType::Unknown(_) => "bin",
    }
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
fn mux_cmd(args: &[String]) -> ExitCode {
    let mut like: Option<String> = None;
    let mut force = false;
    let mut positional: Vec<String> = Vec::new();
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--like" => {
                if i + 1 >= args.len() {
                    eprintln!("{}", usage());
                    return ExitCode::FAILURE;
                }
                like = Some(args[i + 1].clone());
                i += 2;
            }
            "--force" | "-f" => {
                force = true;
                i += 1;
            }
            other => {
                positional.push(other.to_string());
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
    let template = match read_input(&like) {
        Ok(d) => d,
        Err(code) => return code,
    };
    // The remaining positionals are the output file (first) and the input ES
    // files (the rest), in zero-based stream-table order.
    if positional.len() < 2 {
        eprintln!("{}", usage());
        return ExitCode::FAILURE;
    }
    let out_path = std::path::Path::new(&positional[0]);
    let inputs: Vec<Vec<u8>> = match positional[1..].iter().map(|p| read_input(p)).collect::<Result<Vec<_>, _>>() {
        Ok(v) => v,
        Err(code) => return code,
    };
    // An existing output file is refused unless --force was given.
    if out_path.exists() && !force {
        return fail(format!("{} exists; pass --force to overwrite it", out_path.display()));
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
    if let Err(e) = std::fs::write(out_path, &out) {
        return fail(format!("cannot write {}: {e}", out_path.display()));
    }
    println!("muxed {} input streams into {}", inputs.len(), out_path.display());
    ExitCode::SUCCESS
}
