//! Too little memory gives a message and not a crash.  Only Linux lets a test take the
//! memory away.
#![cfg(target_os = "linux")]

mod h264;
mod program;

use std::ffi::OsStr;
use std::fs;
use std::path::Path;
use std::process::{Command, Output};

use h264::*;

/// Run pamftool with at most `mib` MiB of address space.
fn limited(mib: usize, args: &[&OsStr]) -> Output {
    let script = "ulimit -v $0 && exec \"$@\"";
    Command::new("sh").arg("-c").arg(script).arg((mib * 1024).to_string()).arg(program::pamftool()).args(args).output().unwrap()
}

/// The command must fail with this message, and leave no file behind.
fn refused(mib: usize, args: &[&OsStr], out: &Path, text: &str) {
    let run = limited(mib, args);
    let said = String::from_utf8_lossy(&run.stderr);
    assert_eq!(run.status.code(), Some(1), "{args:?} with {mib} MiB: {} {said}", run.status);
    assert!(said.contains(text), "{args:?} with {mib} MiB: {said}");
    assert!(!out.exists(), "{args:?} with {mib} MiB left a file");
}

/// The program itself takes 3 MiB and each large buffer 18 to 19.  The limits are in the
/// middle between two of them, so that it is always the next large one that fails.
#[test]
fn every_command_says_that_the_memory_is_missing() {
    let dir = Path::new(env!("CARGO_TARGET_TMPDIR")).join("pamftool-memory");
    let _ = fs::remove_dir_all(&dir);
    fs::create_dir_all(&dir).unwrap();
    let at = |name: &str| dir.join(name);
    let (video, sound, pamf) = (at("v.h264"), at("s.pcm"), at("o.pam"));
    fs::write(&video, Video::default().stream(&pictures(2, 15, false, |_| 3000))).unwrap();
    // 100 s, about 20 MB.
    fs::write(&sound, vec![7; 20_000 * 960]).unwrap();
    let arg = |text: &'static str| OsStr::new(text);
    let works = |args: &[&OsStr]| assert!(limited(200, args).status.success(), "{args:?}");
    // Reading a file and making a buffer give the same text, with the size.
    const READ: &str = ": there is not enough memory: 19";
    const MADE: &str = "pamftool: there is not enough memory: 19";

    let create = [arg("create"), arg("--video"), video.as_ref(), arg("--lpcm"), sound.as_ref(), pamf.as_ref()];
    refused(13, &create, &pamf, READ);
    refused(34, &create, &pamf, MADE);
    // Between the two large buffers are the lists of the sound units and the packs.
    (14..34).for_each(|mib| refused(mib, &create, &pamf, "there is not enough memory: "));
    works(&create);
    let (streams, again) = (at("streams"), at("again.pam"));
    refused(13, &[arg("info"), pamf.as_ref()], &streams, READ);
    works(&[arg("info"), pamf.as_ref()]);
    let extract = [arg("extract"), pamf.as_ref(), streams.as_ref()];
    refused(13, &extract, &streams, READ);
    refused(34, &extract, &streams, MADE);
    works(&extract);
    let mux = [arg("mux"), arg("--like"), pamf.as_ref(), again.as_ref(), video.as_ref(), sound.as_ref()];
    refused(13, &mux, &again, READ);
    refused(32, &mux, &again, READ);
    refused(53, &mux, &again, MADE);
    works(&mux);
    assert!(fs::read(again).unwrap() == fs::read(pamf).unwrap());
    fs::remove_dir_all(dir).unwrap();
}
