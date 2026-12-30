//! Batch mode (`--out-dir DIR`) for `vagconv encode` and `vagconv decode`.

use std::collections::HashMap;
use std::ffi::OsString;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::ExitCode;

use project_file::{place, VagLoop};
use vagconv::{decode_vag, write_wav, VagError};

use vagconv::encoding::{
    encode_sound_with_channel, read_sound, stereo_path, ChannelChoice, EncodeErr, LoopOrigin,
};

use crate::{fail, loop_note, output};

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum ExistingMode {
    Refuse,
    Force,
    Skip,
}

enum PlanItem {
    Ready { input: PathBuf, input_id: place::FileId, targets: Vec<PathBuf> },
    Failed { err: EncodeErr },
}

/// Iterative O(N*M) wildcard match supporting `*` (0+ chars) and `?` (1 char).
#[cfg(any(windows, test))]
pub fn glob_match(pattern: &str, text: &str) -> bool {
    let p: Vec<char> = pattern.chars().collect();
    let t: Vec<char> = text.chars().collect();
    let (mut pi, mut ti) = (0usize, 0usize);
    let (mut star_pi, mut star_ti) = (None, 0usize);
    while ti < t.len() {
        if pi < p.len() && (p[pi] == '?' || p[pi] == t[ti]) {
            pi += 1;
            ti += 1;
        } else if pi < p.len() && p[pi] == '*' {
            star_pi = Some(pi);
            pi += 1;
            star_ti = ti;
        } else if let Some(sp) = star_pi {
            pi = sp + 1;
            star_ti += 1;
            ti = star_ti;
        } else {
            return false;
        }
    }
    while pi < p.len() && p[pi] == '*' {
        pi += 1;
    }
    pi == p.len()
}

/// Split a path on its last `/` or `\` (or drive prefix `C:`) so Windows wildcards
/// in the last component can be expanded without `Path` normalizing trailing components.
#[cfg(any(windows, test))]
fn split_last_component(raw: &Path) -> (String, String) {
    let s = raw.to_string_lossy();
    match s.rfind(['/', '\\']) {
        Some(idx) => (s[..=idx].to_string(), s[idx + 1..].to_string()),
        None if s.as_bytes().get(1) == Some(&b':') => (s[..2].to_string(), s[2..].to_string()),
        None => (String::new(), s.into_owned()),
    }
}

/// Expand `*` and `?` in the last path component (case-insensitive, sorted by name).
/// Directories are skipped during wildcard expansion; directly named paths pass through.
/// Patterns with no matching files return an error naming the pattern.
#[cfg(any(windows, test))]
pub fn expand_windows_globs(raw: &[PathBuf]) -> Result<Vec<PathBuf>, String> {
    let mut out = Vec::with_capacity(raw.len());
    for path in raw {
        let (dir_prefix, last) = split_last_component(path);
        if !last.contains(['*', '?']) {
            out.push(path.clone());
            continue;
        }
        let search_dir = if dir_prefix.is_empty() { Path::new(".") } else { Path::new(&dir_prefix) };
        let entries = fs::read_dir(search_dir)
            .map_err(|e| format!("no files matched pattern {}: {e}", path.display()))?;
        let pat_lower = last.to_lowercase();
        let mut matched: Vec<(String, OsString)> = Vec::new();
        for entry in entries {
            let entry = entry.map_err(|e| format!("cannot read {}: {e}", search_dir.display()))?;
            if entry.file_type().map(|t| t.is_dir()).unwrap_or(false)
                || fs::metadata(entry.path()).map(|m| m.is_dir()).unwrap_or(false)
            {
                continue;
            }
            let name = entry.file_name();
            let name_str = name.to_string_lossy();
            let name_lower = name_str.to_lowercase();
            if glob_match(&pat_lower, &name_lower) {
                matched.push((name_lower, name));
            }
        }
        if matched.is_empty() {
            return Err(format!("no files matched pattern {}", path.display()));
        }
        matched.sort_by(|a, b| a.0.cmp(&b.0).then_with(|| a.1.cmp(&b.1)));
        for (_, name) in matched {
            if dir_prefix.is_empty() {
                out.push(PathBuf::from(name));
            } else {
                out.push(Path::new(&dir_prefix).join(name));
            }
        }
    }
    Ok(out)
}

fn expand_inputs(raw: &[PathBuf]) -> Result<Vec<PathBuf>, String> {
    #[cfg(windows)]
    {
        expand_windows_globs(raw)
    }
    #[cfg(not(windows))]
    {
        Ok(raw.to_vec())
    }
}

fn input_stem(input: &Path) -> Result<OsString, String> {
    output::check_file_name(input)?;
    input
        .file_stem()
        .filter(|s| !s.is_empty())
        .map(std::ffi::OsStr::to_owned)
        .ok_or_else(|| format!("{}: cannot determine output file name", input.display()))
}

fn check_out_dir_kind(out_dir: &Path) -> Result<(), String> {
    match fs::symlink_metadata(out_dir) {
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(()),
        Err(e) => Err(format!("cannot access output folder {}: {e}", out_dir.display())),
        Ok(_) => match fs::metadata(out_dir) {
            Ok(md) if md.is_dir() => Ok(()),
            Ok(_) => Err(format!("cannot use output folder {}: it is not a directory", out_dir.display())),
            Err(e) => Err(format!("cannot use output folder {}: {e}", out_dir.display())),
        },
    }
}

fn target_key(path: &Path) -> OsString {
    #[cfg(windows)]
    {
        OsString::from(path.to_string_lossy().to_lowercase())
    }
    #[cfg(not(windows))]
    {
        path.as_os_str().to_os_string()
    }
}

/// Inspect all batch inputs once, indexing every existing regular file (including
/// corrupt files and symlinks to regular files) without opening non-regular files.
/// Any metadata/identity error other than `NotFound` aborts immediately.
fn build_sources(inputs: &[PathBuf]) -> Result<(place::Sources, Vec<place::SourceKind>), String> {
    let mut sources = place::Sources::new();
    let mut kinds = Vec::with_capacity(inputs.len());
    for input in inputs {
        let kind = sources
            .add_source(input)
            .map_err(|e| format!("cannot inspect {}: {e}", input.display()))?;
        kinds.push(kind);
    }
    Ok((sources, kinds))
}

fn collision_or_duplicate(
    prev_item_idx: usize,
    prev_in: &Path,
    prev_in_id: place::FileId,
    item_idx: usize,
    input: &Path,
    input_id: place::FileId,
    prev_target: &Path,
    target: &Path,
) -> String {
    if prev_item_idx == item_idx {
        format!(
            "the two outputs {} and {} are the same file",
            prev_target.display(),
            target.display()
        )
    } else if prev_in_id == input_id {
        if prev_in == input {
            format!("input given twice: {}", input.display())
        } else {
            format!("input given twice: {} and {}", prev_in.display(), input.display())
        }
    } else {
        format!(
            "output collision: {} and {} both write to {}",
            prev_in.display(),
            input.display(),
            prev_target.display()
        )
    }
}

/// Check every planned target in O(N):
/// 1. Lexical output collisions and duplicate inputs.
/// 2. Target validity (`may_write` refuses non-regular targets BEFORE opening!) and O(1)
///    input-output overlap via `sources`.
/// 3. Physical output identity collisions (e.g. hard-linked outputs) in O(1).
/// 4. In `Refuse` mode, collect all existing outputs and report the first 10 + remainder.
fn check_targets_and_collisions(
    items: &[PlanItem],
    sources: &place::Sources,
    mode: ExistingMode,
) -> Result<(), String> {
    let mut seen_names: HashMap<OsString, (usize, &Path, place::FileId, &Path)> = HashMap::new();
    let mut seen_ids: HashMap<place::FileId, (usize, &Path, place::FileId, &Path)> = HashMap::new();
    let mut existing: Vec<&Path> = Vec::new();

    for (item_idx, item) in items.iter().enumerate() {
        let PlanItem::Ready { input, input_id, targets } = item else { continue };
        for target in targets {
            let key = target_key(target);
            if let Some(&(prev_idx, prev_in, prev_in_id, prev_target)) = seen_names.get(&key) {
                return Err(collision_or_duplicate(
                    prev_idx,
                    prev_in,
                    prev_in_id,
                    item_idx,
                    input,
                    *input_id,
                    prev_target,
                    target,
                ));
            }
            let target_id = place::check_with_sources(target, target, sources, &[], true)?;
            if let Some(tid) = target_id {
                if let Some(&(prev_idx, prev_in, prev_in_id, prev_target)) = seen_ids.get(&tid) {
                    return Err(collision_or_duplicate(
                        prev_idx,
                        prev_in,
                        prev_in_id,
                        item_idx,
                        input,
                        *input_id,
                        prev_target,
                        target,
                    ));
                }
                seen_ids.insert(tid, (item_idx, input.as_path(), *input_id, target.as_path()));
                if mode == ExistingMode::Refuse {
                    existing.push(target.as_path());
                }
            }
            seen_names.insert(key, (item_idx, input.as_path(), *input_id, target.as_path()));
        }
    }

    if mode == ExistingMode::Refuse && !existing.is_empty() {
        let mut msg = String::from("refusing to overwrite existing output(s) (pass --force or --skip-existing):");
        for path in existing.iter().take(10) {
            msg.push_str(&format!("\n  {}", path.display()));
        }
        if existing.len() > 10 {
            msg.push_str(&format!("\n  ... and {} more", existing.len() - 10));
        }
        return Err(msg);
    }
    Ok(())
}

/// Verify that a planned input is still a regular file with the same identity before
/// re-reading it (guards against a source being swapped or replaced by a FIFO/file).
fn verify_input_unchanged(input: &Path, expected_id: place::FileId) -> Result<(), EncodeErr> {
    match place::inspect_regular_file(input) {
        Ok(place::SourceKind::Regular(id)) if id == expected_id => Ok(()),
        Ok(place::SourceKind::Regular(_)) => Err(EncodeErr::Io(format!(
            "{}: input file changed while running",
            input.display()
        ))),
        Ok(place::SourceKind::NonRegular) => {
            Err(EncodeErr::Io(format!("{}: not a regular file", input.display())))
        }
        Ok(place::SourceKind::Missing(e)) => {
            Err(EncodeErr::Io(format!("cannot read {}: {e}", input.display())))
        }
        Err(e) => Err(EncodeErr::Io(format!("cannot read {}: {e}", input.display()))),
    }
}

fn decode_one(input: &Path) -> Result<(Vec<u8>, usize, u32), EncodeErr> {
    let vag_data = fs::read(input)
        .map_err(|e| EncodeErr::Io(format!("cannot read {}: {e}", input.display())))?;
    let (samples, sample_rate) = decode_vag(&vag_data).map_err(|err| match err {
        VagError::NotVag | VagError::VagTruncated | VagError::VagDataTooLarge(_, _) => {
            EncodeErr::Format(format!("{}: not a supported VAG file", input.display()))
        }
        err @ (VagError::IncompleteData(_, _) | VagError::InvalidRate(_)) => {
            EncodeErr::Format(format!("{}: {err}", input.display()))
        }
        e => EncodeErr::Io(format!("{}: {e}", input.display())),
    })?;
    let wav_data = write_wav(&samples, 1, sample_rate).map_err(|err| match err {
        err @ VagError::InvalidRate(_) => EncodeErr::Format(format!("{}: {err}", input.display())),
        e => EncodeErr::Io(format!("{}: {e}", input.display())),
    })?;
    Ok((wav_data, samples.len(), sample_rate))
}

pub fn encode_batch(
    raw_inputs: &[PathBuf],
    out_dir: &Path,
    mode: ExistingMode,
    loop_spec: Option<VagLoop>,
    rate: Option<u32>,
    channel: Option<ChannelChoice>,
) -> ExitCode {
    encode_batch_with_hook(raw_inputs, out_dir, mode, loop_spec, rate, channel, || {})
}

fn encode_batch_with_hook(
    raw_inputs: &[PathBuf],
    out_dir: &Path,
    mode: ExistingMode,
    loop_spec: Option<VagLoop>,
    rate: Option<u32>,
    channel: Option<ChannelChoice>,
    before_work: impl FnOnce(),
) -> ExitCode {
    let inputs = match expand_inputs(raw_inputs) {
        Ok(v) => v,
        Err(why) => return fail(why),
    };
    if let Err(why) = check_out_dir_kind(out_dir) {
        return fail(why);
    }

    let (sources, kinds) = match build_sources(&inputs) {
        Ok(v) => v,
        Err(why) => return fail(why),
    };

    let mut items = Vec::with_capacity(inputs.len());
    for (input, kind) in inputs.iter().zip(kinds) {
        let input_id = match kind {
            place::SourceKind::Missing(e) => {
                items.push(PlanItem::Failed {
                    err: EncodeErr::Io(format!("cannot read {}: {e}", input.display())),
                });
                continue;
            }
            place::SourceKind::NonRegular => {
                items.push(PlanItem::Failed {
                    err: EncodeErr::Io(format!("{}: not a regular file", input.display())),
                });
                continue;
            }
            place::SourceKind::Regular(id) => id,
        };
        let stem = match input_stem(input) {
            Ok(s) => s,
            Err(why) => {
                items.push(PlanItem::Failed { err: EncodeErr::Io(why) });
                continue;
            }
        };
        match read_sound(input) {
            Err(err) => items.push(PlanItem::Failed { err }),
            Ok(sound) if channel.is_some() && sound.channels != 2 => items.push(PlanItem::Failed {
                err: EncodeErr::Format(format!(
                    "{}: --channel requires a stereo input (file has {} channel)",
                    input.display(),
                    sound.channels
                )),
            }),
            Ok(sound) if sound.samples.is_empty() => items.push(PlanItem::Failed {
                err: EncodeErr::Format(format!("{}: the sound file has no samples", input.display())),
            }),
            Ok(sound) => {
                let mut base_name = stem;
                base_name.push(".vag");
                let base = out_dir.join(base_name);
                let targets = match channel {
                    Some(ChannelChoice::Left) => vec![stereo_path(&base, "L")],
                    Some(ChannelChoice::Right) => vec![stereo_path(&base, "R")],
                    None if sound.channels == 2 => vec![stereo_path(&base, "L"), stereo_path(&base, "R")],
                    None => vec![base],
                };
                items.push(PlanItem::Ready { input: input.clone(), input_id, targets });
            }
        }
    }

    run_planned(
        &inputs,
        sources,
        &items,
        out_dir,
        mode,
        before_work,
        |input, input_id, targets, sources, force| {
            verify_input_unchanged(input, input_id)?;
            let sound = read_sound(input)?;
            let channels_out = encode_sound_with_channel(
                input,
                &sound,
                loop_spec.clone(),
                LoopOrigin::Cli,
                None,
                rate,
                channel,
                |note| loop_note(input, LoopOrigin::Cli, note),
            )
            .map_err(|err| with_input_name(input, err))?;
            if channels_out.len() != targets.len() {
                return Err(EncodeErr::Io(format!(
                    "{}: channel count changed while running",
                    input.display()
                )));
            }
            let pairs: Vec<(&Path, &[u8])> = targets
                .iter()
                .zip(&channels_out)
                .map(|(p, data)| (p.as_path(), data.as_slice()))
                .collect();
            place::write_all_with_sources(&pairs, sources, &[input], force).map_err(EncodeErr::Io)?;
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
        },
    )
}

pub fn decode_batch(raw_inputs: &[PathBuf], out_dir: &Path, mode: ExistingMode) -> ExitCode {
    let inputs = match expand_inputs(raw_inputs) {
        Ok(v) => v,
        Err(why) => return fail(why),
    };
    if let Err(why) = check_out_dir_kind(out_dir) {
        return fail(why);
    }

    let (sources, kinds) = match build_sources(&inputs) {
        Ok(v) => v,
        Err(why) => return fail(why),
    };

    let mut items = Vec::with_capacity(inputs.len());
    for (input, kind) in inputs.iter().zip(kinds) {
        let input_id = match kind {
            place::SourceKind::Missing(e) => {
                items.push(PlanItem::Failed {
                    err: EncodeErr::Io(format!("cannot read {}: {e}", input.display())),
                });
                continue;
            }
            place::SourceKind::NonRegular => {
                items.push(PlanItem::Failed {
                    err: EncodeErr::Io(format!("{}: not a regular file", input.display())),
                });
                continue;
            }
            place::SourceKind::Regular(id) => id,
        };
        let stem = match input_stem(input) {
            Ok(s) => s,
            Err(why) => {
                items.push(PlanItem::Failed { err: EncodeErr::Io(why) });
                continue;
            }
        };
        let mut out_name = stem;
        out_name.push(".wav");
        items.push(PlanItem::Ready {
            input: input.clone(),
            input_id,
            targets: vec![out_dir.join(out_name)],
        });
    }

    run_planned(
        &inputs,
        sources,
        &items,
        out_dir,
        mode,
        || {},
        |input, input_id, targets, sources, force| {
            verify_input_unchanged(input, input_id)?;
            let (wav_data, samples_len, sample_rate) = decode_one(input)?;
            place::write_all_with_sources(
                &[(targets[0].as_path(), wav_data.as_slice())],
                sources,
                &[input],
                force,
            )
            .map_err(EncodeErr::Io)?;
            eprintln!(
                "vagconv: wrote {} ({} bytes, {} samples, {} Hz)",
                targets[0].display(),
                wav_data.len(),
                samples_len,
                sample_rate
            );
            Ok(())
        },
    )
}

fn run_planned(
    inputs: &[PathBuf],
    mut sources: place::Sources,
    items: &[PlanItem],
    out_dir: &Path,
    mode: ExistingMode,
    before_work: impl FnOnce(),
    mut process_one: impl FnMut(&Path, place::FileId, &[PathBuf], &place::Sources, bool) -> Result<(), EncodeErr>,
) -> ExitCode {
    if let Err(why) = check_targets_and_collisions(items, &sources, mode) {
        return fail(why);
    }

    let has_ready = items.iter().any(|item| matches!(item, PlanItem::Ready { .. }));
    if has_ready && !out_dir.is_dir() {
        if let Err(e) = fs::create_dir_all(out_dir) {
            return fail(format!("cannot create {}: {e}", out_dir.display()));
        }
        // Rebuild Sources from ALL original input names after mkdir (paths like
        // out/new/../a.vag may resolve to existing files only now), and re-check
        // both targets and output collisions.
        let (refreshed_sources, _) = match build_sources(inputs) {
            Ok(v) => v,
            Err(why) => return fail(why),
        };
        sources = refreshed_sources;
        if let Err(why) = check_targets_and_collisions(items, &sources, mode) {
            return fail(why);
        }
    }

    before_work();

    let mut written = 0usize;
    let mut skipped = 0usize;
    let mut failed_io = 0usize;
    let mut failed_format = 0usize;

    for item in items {
        match item {
            PlanItem::Failed { err } => match err {
                EncodeErr::Io(why) => {
                    eprintln!("vagconv: {why}");
                    failed_io += 1;
                }
                EncodeErr::Format(why) => {
                    eprintln!("vagconv: {why}");
                    failed_format += 1;
                }
            },
            PlanItem::Ready { input, input_id, targets } => {
                if mode == ExistingMode::Skip {
                    let mut exist_flags = Vec::with_capacity(targets.len());
                    let mut check_err = None;
                    for target in targets {
                        match place::check_with_sources(target, target, &sources, &[input.as_path()], true) {
                            Ok(tid) => exist_flags.push(tid.is_some()),
                            Err(why) => {
                                check_err = Some(why);
                                break;
                            }
                        }
                    }
                    if let Some(why) = check_err {
                        eprintln!("vagconv: {why}");
                        failed_io += 1;
                        continue;
                    }
                    if exist_flags.iter().all(|&e| e) {
                        if targets.len() == 2 {
                            eprintln!(
                                "vagconv: skipping {} ({} and {} already exist)",
                                input.display(),
                                targets[0].display(),
                                targets[1].display()
                            );
                        } else {
                            eprintln!("vagconv: skipping {} ({} already exists)", input.display(), targets[0].display());
                        }
                        skipped += 1;
                        continue;
                    }
                    if exist_flags.iter().any(|&e| e) {
                        let (present, missing) = if exist_flags[0] {
                            (&targets[0], &targets[1])
                        } else {
                            (&targets[1], &targets[0])
                        };
                        eprintln!(
                            "vagconv: {}: only one half of the stereo output exists ({} exists, {} is missing); pass --force to replace both",
                            input.display(),
                            present.display(),
                            missing.display()
                        );
                        failed_io += 1;
                        continue;
                    }
                }

                match process_one(input, *input_id, targets, &sources, mode == ExistingMode::Force) {
                    Ok(()) => written += 1,
                    Err(EncodeErr::Io(why)) => {
                        eprintln!("vagconv: {why}");
                        failed_io += 1;
                    }
                    Err(EncodeErr::Format(why)) => {
                        eprintln!("vagconv: {why}");
                        failed_format += 1;
                    }
                }
            }
        }
    }

    let failed = failed_io + failed_format;
    eprintln!("vagconv: {written} written, {skipped} skipped, {failed} failed");
    if failed_io > 0 {
        ExitCode::from(1)
    } else if failed_format > 0 {
        ExitCode::from(4)
    } else {
        ExitCode::SUCCESS
    }
}

fn with_input_name(input: &Path, err: EncodeErr) -> EncodeErr {
    let prefix = format!("{}: ", input.display());
    match err {
        EncodeErr::Io(why) if why.starts_with(&prefix) => EncodeErr::Io(why),
        EncodeErr::Io(why) => EncodeErr::Io(format!("{prefix}{why}")),
        EncodeErr::Format(why) if why.starts_with(&prefix) => EncodeErr::Format(why),
        EncodeErr::Format(why) => EncodeErr::Format(format!("{prefix}{why}")),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn minimal_mono_wav() -> Vec<u8> {
        let frames = 56usize;
        let pcm = vec![0u8; frames * 2];
        let mut body = Vec::new();
        body.extend_from_slice(b"WAVEfmt ");
        body.extend_from_slice(&16u32.to_le_bytes());
        body.extend_from_slice(&1u16.to_le_bytes());
        body.extend_from_slice(&1u16.to_le_bytes());
        body.extend_from_slice(&44100u32.to_le_bytes());
        body.extend_from_slice(&(44100u32 * 2).to_le_bytes());
        body.extend_from_slice(&2u16.to_le_bytes());
        body.extend_from_slice(&16u16.to_le_bytes());
        body.extend_from_slice(b"data");
        body.extend_from_slice(&(pcm.len() as u32).to_le_bytes());
        body.extend_from_slice(&pcm);
        let mut wav = Vec::with_capacity(8 + body.len());
        wav.extend_from_slice(b"RIFF");
        wav.extend_from_slice(&(body.len() as u32).to_le_bytes());
        wav.extend_from_slice(&body);
        wav
    }

    #[test]
    fn glob_matcher_handles_stars_questions_and_unicode() {
        assert!(glob_match("*.wav", "bgm.wav"));
        assert!(!glob_match("*.wav", "bgm.aiff"));
        assert!(glob_match("s?.wav", "s1.wav"));
        assert!(!glob_match("s?.wav", "s10.wav"));
        assert!(glob_match("*_*.*", "track_01_L.vag"));
        assert!(glob_match("****", "anything"));
        assert!(glob_match("ä?ü.wav", "äöü.wav"));
        assert!(!glob_match("ä?ü.wav", "äü.wav"));
    }

    #[test]
    fn expand_windows_globs_sorts_matches_case_insensitively_and_refuses_no_match() {
        let dir = std::env::temp_dir().join(format!("vagconv-glob-unit-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join("B.wav"), b"b").unwrap();
        fs::write(dir.join("a.WAV"), b"a").unwrap();
        fs::write(dir.join("c1.wav"), b"c").unwrap();
        fs::write(dir.join("readme.txt"), b"r").unwrap();

        let pat = dir.join("*.wav");
        let got = expand_windows_globs(&[pat]).unwrap();
        let names: Vec<String> = got.iter().map(|p| p.file_name().unwrap().to_string_lossy().into_owned()).collect();
        assert_eq!(names, vec!["a.WAV", "B.wav", "c1.wav"]);

        let qpat = dir.join("c?.wav");
        let qgot = expand_windows_globs(&[qpat]).unwrap();
        assert_eq!(qgot.len(), 1);
        assert_eq!(qgot[0].file_name().unwrap(), "c1.wav");

        let miss = dir.join("*.aiff");
        let err = expand_windows_globs(&[miss]).unwrap_err();
        assert!(err.contains("*.aiff"), "{err}");

        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn expand_windows_globs_skips_directories() {
        let dir = std::env::temp_dir().join(format!("vagconv-glob-dirs-unit-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(dir.join("sub")).unwrap();
        fs::create_dir_all(dir.join("dir.wav")).unwrap();
        fs::write(dir.join("a.wav"), b"a").unwrap();

        let got = expand_windows_globs(&[dir.join("*")]).unwrap();
        let names: Vec<String> = got.iter().map(|p| p.file_name().unwrap().to_string_lossy().into_owned()).collect();
        assert_eq!(names, vec!["a.wav"]);

        let err = expand_windows_globs(&[dir.join("sub*")]).unwrap_err();
        assert!(err.contains("no files matched pattern"), "{err}");

        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn encode_batch_refuses_source_replaced_between_planning_and_second_read() {
        let dir = std::env::temp_dir().join(format!("vagconv-src-swap-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        let out_dir = dir.join("out");
        fs::create_dir_all(&out_dir).unwrap();

        let a_wav = dir.join("a.wav");
        let b_wav = dir.join("b.wav");
        let replacement = dir.join("replacement.wav");
        let out_a = out_dir.join("a.vag");
        let out_b = out_dir.join("b.vag");
        let orig_bytes = minimal_mono_wav();
        let mut repl_bytes = minimal_mono_wav();
        // Distinct payload byte so we prove a.wav keeps the replacement bytes untouched.
        *repl_bytes.last_mut().unwrap() = 0x5A;
        fs::write(&a_wav, &orig_bytes).unwrap();
        fs::write(&b_wav, &orig_bytes).unwrap();
        fs::write(&replacement, &repl_bytes).unwrap();
        fs::write(&out_a, b"KEEP-OLD").unwrap();

        // Case 1: a.wav is replaced with a different file between planning and its second read.
        // a.wav must fail (not silently encoded as the replacement, a.wav keeps replacement,
        // out/a.vag untouched), while b.wav still succeeds.
        let code = encode_batch_with_hook(
            &[a_wav.clone(), b_wav.clone()],
            &out_dir,
            ExistingMode::Force,
            None,
            None,
            None,
            || {
                fs::remove_file(&a_wav).unwrap();
                fs::rename(&replacement, &a_wav).unwrap();
            },
        );
        assert_eq!(code, ExitCode::from(1));
        assert_eq!(fs::read(&a_wav).unwrap(), repl_bytes);
        assert_eq!(fs::read(&out_a).unwrap(), b"KEEP-OLD");
        assert!(fs::read(&out_b).unwrap().starts_with(b"VAGp"), "other inputs must continue");

        // Case 2: a.wav is replaced with a hard link to out/a.vag between planning and second read.
        let _ = fs::remove_file(&out_b);
        let code2 = encode_batch_with_hook(
            &[a_wav.clone(), b_wav.clone()],
            &out_dir,
            ExistingMode::Force,
            None,
            None,
            None,
            || {
                fs::remove_file(&a_wav).unwrap();
                fs::hard_link(&out_a, &a_wav).unwrap();
            },
        );
        assert_eq!(code2, ExitCode::from(1));
        assert_eq!(fs::read(&out_a).unwrap(), b"KEEP-OLD");
        assert!(fs::read(&out_b).unwrap().starts_with(b"VAGp"), "other inputs must continue");

        let _ = fs::remove_dir_all(&dir);
    }
}
