//! pamftool: read, inspect and extract PAMF (PlayStation Advanced Media Format)
//! files.
//!
//! Usage:
//!   pamftool info IN.pam
//!   pamftool extract IN.pam OUTDIR
//!   pamftool --version
//!
//! `info` prints the header, the stream table (type, channel, parameters), the
//! presentation times, the mux rate and the entry-point tables.  `extract`
//! writes each elementary stream to its own file under OUTDIR.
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
         \x20 pamftool --version\n",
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
/// file under OUTDIR.  Not implemented yet (step 2 of the card).
fn extract_cmd(args: &[String]) -> ExitCode {
    if args.len() != 2 {
        eprintln!("{}", usage());
        return ExitCode::FAILURE;
    }
    let _data = match read_input(&args[0]) {
        Ok(d) => d,
        Err(code) => return code,
    };
    fail("extract is not implemented yet (step 2 of the card)".to_string())
}
