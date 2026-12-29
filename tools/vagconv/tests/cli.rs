//! CLI tests: exit statuses of the built vagconv program.

use std::process::Command;

/// A fresh temp folder for one test run, named with the process id so that
/// concurrent runs never share or delete each other's files.
fn temp_dir(test: &str) -> std::path::PathBuf {
    let dir = std::env::temp_dir().join(format!("vagconv-cli-{test}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    dir
}

fn vagconv() -> Command {
    let program: std::path::PathBuf = match std::env::var_os("PS3DK_TEST_PROGRAM_DIR").filter(|dir| !dir.is_empty()) {
        Some(dir) => std::env::current_dir().unwrap().join(dir).join(format!("vagconv{}", std::env::consts::EXE_SUFFIX)),
        None => env!("CARGO_BIN_EXE_vagconv").into(),
    };
    Command::new(program)
}

fn run(args: &[&str]) -> std::process::Output {
    vagconv().args(args).output().expect("failed to run vagconv")
}

/// Build a minimal mono PCM WAV in memory; `data_size` is the value written
/// into the data chunk header.
fn wav_bytes(channels: u16, sample_rate: u32, data_size: u32, payload: &[u8]) -> Vec<u8> {
    let mut wav = Vec::new();
    wav.extend_from_slice(b"RIFF");
    wav.extend_from_slice(&0u32.to_le_bytes()); // filled in below
    wav.extend_from_slice(b"WAVE");
    wav.extend_from_slice(b"fmt ");
    wav.extend_from_slice(&16u32.to_le_bytes());
    wav.extend_from_slice(&1u16.to_le_bytes()); // format PCM
    wav.extend_from_slice(&channels.to_le_bytes());
    wav.extend_from_slice(&sample_rate.to_le_bytes());
    let byte_rate = sample_rate
        .checked_mul(channels as u32)
        .and_then(|v| v.checked_mul(2))
        .unwrap_or(u32::MAX);
    wav.extend_from_slice(&byte_rate.to_le_bytes());
    wav.extend_from_slice(&(channels * 2).to_le_bytes());
    wav.extend_from_slice(&16u16.to_le_bytes());
    wav.extend_from_slice(b"data");
    wav.extend_from_slice(&data_size.to_le_bytes());
    wav.extend_from_slice(payload);
    let riff = 4 + 8 + 16 + 8 + data_size; // file size - 8
    wav[4..8].copy_from_slice(&riff.to_le_bytes());
    wav
}

/// A stereo WAV whose data chunk claims 6 bytes (6 % 4 != 0): incomplete data.
#[test]
fn incomplete_data_wav_exits_4() {
    let dir = temp_dir("incomplete-wav");
    let in_path = dir.join("in.wav");
    let out_path = dir.join("out.vag");
    // 6 data bytes: not a multiple of 2 * channels.
    std::fs::write(&in_path, wav_bytes(2, 44100, 6, &[0u8; 6])).unwrap();
    let out = run(&["encode", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "incomplete data must exit 4, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    let _ = std::fs::remove_dir_all(&dir);
}

/// A VAG whose size field is 17 bytes (not a multiple of 16): incomplete data.
#[test]
fn incomplete_data_vag_exits_4() {
    let dir = temp_dir("incomplete-vag");
    let in_path = dir.join("in.vag");
    let out_path = dir.join("out.wav");
    let mut vag = vec![0u8; 48 + 32];
    vag[0..4].copy_from_slice(b"VAGp");
    vag[0x0C..0x10].copy_from_slice(&17u32.to_be_bytes()); // 17: not a multiple of 16
    vag[0x10..0x14].copy_from_slice(&44100u32.to_be_bytes());
    std::fs::write(&in_path, &vag).unwrap();
    let out = run(&["decode", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "incomplete data must exit 4, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    let _ = std::fs::remove_dir_all(&dir);
}

/// A VAG whose rate field is 2147483648 (0x80000000): invalid rate.
#[test]
fn invalid_rate_vag_exits_4() {
    let dir = temp_dir("invalid-rate");
    let in_path = dir.join("in.vag");
    let out_path = dir.join("out.wav");
    let mut vag = vec![0u8; 48 + 16];
    vag[0..4].copy_from_slice(b"VAGp");
    vag[0x0C..0x10].copy_from_slice(&16u32.to_be_bytes());
    vag[0x10..0x14].copy_from_slice(&0x8000_0000u32.to_be_bytes()); // rate 2147483648
    std::fs::write(&in_path, &vag).unwrap();
    let out = run(&["decode", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "invalid rate must exit 4, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    let _ = std::fs::remove_dir_all(&dir);
}

/// A WAV with rate 0: the decoder writes no output when the rate is invalid.
#[test]
fn invalid_rate_wav_exits_4() {
    let dir = temp_dir("invalid-rate-wav");
    let in_path = dir.join("in.wav");
    let out_path = dir.join("out.vag");
    std::fs::write(&in_path, wav_bytes(1, 0, 8, &[0u8; 8])).unwrap();
    let out = run(&["encode", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "invalid rate must exit 4, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    let _ = std::fs::remove_dir_all(&dir);
}

/// A WAV whose rate is 2147483648 (0x80000000): rate * channels * 2 does not
/// fit 32 bits, so the encode refuses it with status 4.
#[test]
fn rate_2147483648_wav_exits_4() {
    let dir = temp_dir("rate-2147483648");
    let in_path = dir.join("in.wav");
    let out_path = dir.join("out.vag");
    // 0x80000000 * 1 channel * 2 = 2^32, does not fit 32 bits.
    std::fs::write(&in_path, wav_bytes(1, 0x8000_0000, 8, &[0u8; 8])).unwrap();
    let out = run(&["encode", in_path.to_str().unwrap(), out_path.to_str().unwrap()]);
    assert_eq!(out.status.code(), Some(4), "invalid rate must exit 4, got {:?}", out.status.code());
    assert!(!out_path.exists(), "no output file may be written after an error");
    let _ = std::fs::remove_dir_all(&dir);
}

/// Run in `dir`: the exit status and what was said.
fn run_in(dir: &std::path::Path, args: &[&str]) -> (i32, String) {
    let out = vagconv().current_dir(dir).args(args).output().unwrap();
    (out.status.code().unwrap(), String::from_utf8_lossy(&out.stderr).into_owned())
}

/// A folder with m.wav (mono), s.wav (stereo) and m.vag.
fn sounds(test: &str) -> std::path::PathBuf {
    let dir = temp_dir(test);
    let payload: Vec<u8> = (0..56 * 4).map(|i| (i * 3) as u8).collect();
    std::fs::write(dir.join("m.wav"), wav_bytes(1, 48_000, payload.len() as u32, &payload)).unwrap();
    std::fs::write(dir.join("s.wav"), wav_bytes(2, 48_000, payload.len() as u32, &payload)).unwrap();
    assert_eq!(run_in(&dir, &["encode", "m.wav", "m.vag"]).0, 0);
    dir
}

fn names(dir: &std::path::Path) -> Vec<std::ffi::OsString> {
    let mut all: Vec<_> = std::fs::read_dir(dir).unwrap().map(|e| e.unwrap().file_name()).collect();
    all.sort();
    all
}

#[test]
fn the_input_is_never_the_output() {
    let dir = sounds("input");
    std::fs::copy(dir.join("s.wav"), dir.join("a_L.vag")).unwrap();
    std::fs::copy(dir.join("s.wav"), dir.join("b_R.vag")).unwrap();
    std::fs::hard_link(dir.join("m.wav"), dir.join("hard.vag")).unwrap();
    std::fs::hard_link(dir.join("m.vag"), dir.join("hard.wav")).unwrap();
    std::fs::hard_link(dir.join("s.wav"), dir.join("c_R.vag")).unwrap();
    let mut cases = vec![
        (["encode", "m.wav", "m.wav"], "m.wav"),
        (["encode", "m.wav", "./m.wav"], "./m.wav"),
        (["encode", "m.wav", "hard.vag"], "hard.vag"),
        (["encode", "a_L.vag", "a.vag"], "a_L.vag"),
        (["encode", "b_R.vag", "b.vag"], "b_R.vag"),
        (["encode", "s.wav", "c.vag"], "c_R.vag"),
        (["decode", "m.vag", "m.vag"], "m.vag"),
        (["decode", "m.vag", "hard.wav"], "hard.wav"),
    ];
    #[cfg(unix)] // uses POSIX symlinks (Windows symlinks require elevated privileges)
    {
        std::os::unix::fs::symlink("m.wav", dir.join("link.vag")).unwrap();
        cases.push((["encode", "m.wav", "link.vag"], "link.vag"));
    }
    let before = names(&dir);
    for (args, output) in cases {
        let source = std::fs::read(dir.join(args[1])).unwrap();
        let (code, err) = run_in(&dir, &args);
        assert!(code == 1 && err.contains(&format!("{output} is the input and the output: it is the same file as {}", args[1])), "{args:?}: {err}");
        assert!(std::fs::read(dir.join(args[1])).unwrap() == source, "{args:?}");
        // Of a pair the other file is not written either.
        assert_eq!(names(&dir), before, "{args:?}");
    }
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn outputs_take_their_places_when_they_are_complete() {
    let dir = sounds("places");
    let read = |name: &str| std::fs::read(dir.join(name)).unwrap();
    // An old file is replaced without a question, as before.  Its other name keeps it.
    std::fs::write(dir.join("o.vag"), "old").unwrap();
    std::fs::hard_link(dir.join("o.vag"), dir.join("o2.vag")).unwrap();
    let (code, err) = run_in(&dir, &["encode", "m.wav", "o.vag"]);
    assert!(code == 0 && read("o.vag") == read("m.vag") && read("o2.vag") == b"old", "{err}");
    assert_eq!(run_in(&dir, &["encode", "s.wav", "p.vag"]).0, 0);
    assert!(read("p_L.vag").starts_with(b"VAGp") && read("p_R.vag").starts_with(b"VAGp"));

    // When the right one cannot be written, the left one stays as it was.
    std::fs::write(dir.join("q_L.vag"), "old").unwrap();
    std::fs::create_dir(dir.join("q_R.vag")).unwrap();
    // Two outputs that are one file.
    std::fs::write(dir.join("r_L.vag"), "old").unwrap();
    std::fs::hard_link(dir.join("r_L.vag"), dir.join("r_R.vag")).unwrap();
    let mut protected = std::fs::metadata(dir.join("o2.vag")).unwrap().permissions();
    protected.set_readonly(true);
    std::fs::set_permissions(dir.join("o2.vag"), protected).unwrap();
    let before = names(&dir);
    for (args, want) in [
        (["encode", "s.wav", "q.vag"], "q_R.vag: it is a folder"),
        (["encode", "s.wav", "r.vag"], "the two outputs r_L.vag and r_R.vag are the same file"),
        (["encode", "m.wav", "o2.vag"], "o2.vag: it is write-protected"),
        (["encode", "m.wav", "new/"], "names a folder"),
        (["decode", "m.vag", "new/."], "names a folder"),
        (["decode", "m.vag", "new/o.wav"], "cannot write new/o.wav"),
    ] {
        let (code, err) = run_in(&dir, &args);
        assert!(code == 1 && err.contains(want), "{want:?} in {err:?}");
        assert!(names(&dir) == before && read("q_L.vag") == b"old" && read("r_L.vag") == b"old" && read("o2.vag") == b"old", "{args:?}");
    }
    let _ = std::fs::remove_dir_all(&dir);
}

/// What the system does with an output that is no plain file stays as it was.
#[cfg(unix)] // uses POSIX symlinks, Unix file mode bits, and /dev/stdout
#[test]
fn links_devices_and_rights_are_kept() {
    use std::os::unix::fs::PermissionsExt;
    let dir = sounds("unix");
    let read = |name: &str| std::fs::read(dir.join(name)).unwrap();
    let mode = |name: &str| std::fs::metadata(dir.join(name)).unwrap().permissions().mode() & 0o777;
    // A link stays a link, and the file behind it is written.
    std::fs::write(dir.join("behind.vag"), "old").unwrap();
    std::fs::set_permissions(dir.join("behind.vag"), std::fs::Permissions::from_mode(0o640)).unwrap();
    std::os::unix::fs::symlink("behind.vag", dir.join("link.vag")).unwrap();
    assert_eq!(run_in(&dir, &["encode", "m.wav", "link.vag"]).0, 0);
    assert!(std::fs::symlink_metadata(dir.join("link.vag")).unwrap().is_symlink());
    assert!(read("behind.vag") == read("m.vag"));
    assert_eq!(mode("behind.vag"), 0o640);
    // A new file has the usual rights.
    std::fs::File::create(dir.join("usual")).unwrap();
    assert_eq!(mode("m.vag"), mode("usual"));
    std::os::unix::fs::symlink("none.vag", dir.join("nowhere.vag")).unwrap();
    let (code, err) = run_in(&dir, &["encode", "m.wav", "nowhere.vag"]);
    assert!(code == 1 && err.contains("a link that leads nowhere") && !dir.join("none.vag").exists(), "{err}");
    // The left file is complete when the right one fails: the name beside this long one is
    // too long.  Nothing of either is left.
    let long = "r".repeat(250);
    std::fs::write(dir.join(&long), "old").unwrap();
    std::os::unix::fs::symlink(&long, dir.join("t_R.vag")).unwrap();
    std::fs::write(dir.join("t_L.vag"), "old").unwrap();
    let before = names(&dir);
    let (code, err) = run_in(&dir, &["encode", "s.wav", "t.vag"]);
    assert!(code == 1 && err.contains("cannot write t_R.vag"), "{err}");
    assert!(names(&dir) == before && read("t_L.vag") == b"old" && read(&long) == b"old");
    let out = vagconv().current_dir(&dir).args(["encode", "m.wav", "/dev/stdout"]).output().unwrap();
    assert!(out.status.success() && out.stdout == read("m.vag"));
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn stereo_output_naming_a_folder_is_refused() {
    let dir = sounds("stereo-folder");
    let read = |name: &str| std::fs::read(dir.join(name)).unwrap();
    std::fs::write(dir.join("new_L.vag"), "old").unwrap();
    std::fs::write(dir.join("new_R.vag"), "old").unwrap();
    let before = names(&dir);
    #[cfg(windows)]
    let cases = [
        ["encode", "s.wav", "new/"],
        ["encode", "s.wav", "new/."],
        ["encode", "s.wav", "new\\"],
        ["encode", "s.wav", "new\\."],
    ];
    #[cfg(not(windows))]
    let cases = [
        ["encode", "s.wav", "new/"],
        ["encode", "s.wav", "new/."],
    ];
    for args in cases {
        let (code, err) = run_in(&dir, &args);
        assert!(code == 1 && err.contains("names a folder"), "{args:?}: code={code} err={err:?}");
        assert_eq!(read("new_L.vag"), b"old", "{args:?}");
        assert_eq!(read("new_R.vag"), b"old", "{args:?}");
        assert_eq!(names(&dir), before, "{args:?}");
    }
    let _ = std::fs::remove_dir_all(&dir);
}
