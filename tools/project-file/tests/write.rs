//! Saving a VAG project must preserve the build and all its sources.
use project_file::{VagLoop, VagProject};
use std::fs;
use std::path::Path;

#[test]
fn save_and_read_every_loop() {
    let dir = tempfile::tempdir().unwrap();
    let root = dir.path();
    let input = root.join("a sound.wav");
    fs::write(&input, b"source").unwrap();
    let folder = root.join("project");
    fs::create_dir(&folder).unwrap();
    let file = folder.join("a.vagproj");
    let mut p = VagProject::new(&file, &input, &folder.join("out/a.vag")).unwrap();
    p.write(&file, &[], false).unwrap();
    let text = fs::read_to_string(&file).unwrap();
    for key in ["name", "rate", "loop"] {
        assert!(!text.contains(&format!("\"{key}\"")));
    }
    assert_eq!(p.input, "../a sound.wav");
    assert_eq!(p.output, "out/a.vag");
    assert_eq!(VagProject::read(&file).unwrap(), p);
    p.rate = Some(48000);
    p.name = Some("a \"sound\"".into());
    for mode in [VagLoop::None, VagLoop::File, VagLoop::Whole, VagLoop::Range { start: 28, end: 112 }] {
        p.loop_mode = Some(mode);
        p.write(&file, &[], true).unwrap();
        assert_eq!(VagProject::read(&file).unwrap(), p);
    }
    assert_eq!(fs::read(input).unwrap(), b"source");
}

#[test]
fn a_bad_setting_or_a_refused_replacement_leaves_the_old_file() {
    let dir = tempfile::tempdir().unwrap();
    let input = dir.path().join("a.wav");
    fs::write(&input, b"sound").unwrap();
    let file = dir.path().join("a.vagproj");
    fs::write(&file, b"old").unwrap();
    let mut p = VagProject::new(&file, &input, &dir.path().join("a.vag")).unwrap();
    assert!(p.write(&file, &[], false).is_err());
    p.name = Some("too long for the header".into());
    assert!(p.write(&file, &[], true).unwrap_err().contains("name"));
    p.name = None;
    p.output = "../out.vag".into();
    assert!(p.write(&file, &[], true).unwrap_err().contains("output"));
    p.output = "a.vagproj".into();
    assert!(p.write(&file, &[], true).unwrap_err().contains("project file"));
    assert_eq!(fs::read(&file).unwrap(), b"old");
    assert_eq!(fs::read_dir(dir.path()).unwrap().count(), 2);
}

#[test]
fn save_as_protects_input_and_open_project_even_through_links() {
    let dir = tempfile::tempdir().unwrap();
    let input = dir.path().join("a.wav");
    let old = dir.path().join("old.vagproj");
    let out = dir.path().join("a.vag");
    for source in [&input, &old] {
        fs::write(source, b"original").unwrap();
        let link = source.with_extension("link");
        fs::hard_link(source, &link).unwrap();
        for file in [source, &link] {
            let p = VagProject::new(file, &input, &out).unwrap();
            assert!(p.write(file, &[&old], true).unwrap_err().contains("same file"));
            assert_eq!(fs::read(file).unwrap(), b"original");
        }
    }
}

#[test]
fn a_project_cannot_move_its_output_outside_its_folder() {
    let base = Path::new("projects/song.vagproj");
    let err = VagProject::new(base, Path::new("a.wav"), Path::new("out/song.vag")).unwrap_err();
    assert!(err.contains("output"), "{err}");
}

#[cfg(windows)]
#[test]
fn no_relative_input_on_another_drive() {
    let err = VagProject::new(Path::new(r"C:\song.vagproj"), Path::new(r"D:\a.wav"), Path::new(r"C:\a.vag")).unwrap_err();
    assert!(err.contains("another drive"), "{err}");
}

#[cfg(windows)]
#[test]
fn folder_spelling_on_disk_wins() {
    let dir = tempfile::tempdir().unwrap();
    let music = dir.path().join("Music");
    fs::create_dir(&music).unwrap();
    fs::write(music.join("a.wav"), b"sound").unwrap();
    let lower = dir.path().join("music");
    let p = VagProject::new(&music.join("song.vagproj"), &lower.join("a.wav"), &lower.join("out/a.vag")).unwrap();
    assert_eq!((p.input.as_str(), p.output.as_str()), ("a.wav", "out/a.vag"));
}

#[cfg(windows)]
#[test]
fn long_and_plain_windows_paths_can_share_a_folder() {
    let dir = tempfile::tempdir().unwrap();
    let plain = dir.path();
    let long = plain.canonicalize().unwrap();
    fs::write(plain.join("a.wav"), b"sound").unwrap();
    for (base, other) in [(plain, long.as_path()), (long.as_path(), plain)] {
        let p = VagProject::new(&base.join("song.vagproj"), &other.join("a.wav"), &other.join("a.vag")).unwrap();
        assert_eq!((p.input.as_str(), p.output.as_str()), ("a.wav", "a.vag"));
    }
}

#[cfg(unix)]
#[test]
fn a_parent_through_a_directory_link_must_still_reach_the_source() {
    let dir = tempfile::tempdir().unwrap();
    let root = dir.path();
    fs::create_dir_all(root.join("other/projects")).unwrap();
    std::os::unix::fs::symlink(root.join("other/projects"), root.join("link")).unwrap();
    fs::write(root.join("a.wav"), b"source").unwrap();
    fs::write(root.join("other/a.wav"), b"different").unwrap();
    let file = root.join("link/song.vagproj");
    let err = VagProject::new(&file, &root.join("a.wav"), &root.join("link/song.vag")).unwrap_err();
    assert!(err.contains("source"), "{err}");
}
