//! Saving VAG and PAMF projects must preserve the build and all their sources.
use project_file::{PamfProject, VagLoop, VagProject};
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

#[test]
fn pamf_save_and_read_with_and_without_sound() {
    let dir = tempfile::tempdir().unwrap();
    let root = dir.path();
    let video = root.join("my film.h264");
    let sound = root.join("voice.wav");
    fs::write(&video, b"video-src").unwrap();
    fs::write(&sound, b"sound-src").unwrap();
    let folder = root.join("project");
    fs::create_dir(&folder).unwrap();
    let file = folder.join("film.pamfproj");

    let p = PamfProject::new(&file, &video, None, &folder.join("out/film.pam")).unwrap();
    let wrote = p.write_with_bytes(&file, &[], false).unwrap();
    let text = fs::read_to_string(&file).unwrap();
    assert_eq!(wrote, text.as_bytes());
    for key in ["sound", "frame_rate", "mux_rate"] {
        assert!(!text.contains(&format!("\"{key}\"")), "unexpected {key} in {text}");
    }
    assert_eq!(p.video, "../my film.h264");
    assert_eq!(p.sound, None);
    assert_eq!(p.output, "out/film.pam");
    assert_eq!(PamfProject::read_with_bytes(&file).unwrap(), (p.clone(), wrote));

    // Preserve exact bytes (including BOM and CRLF) in read_with_bytes.
    let mut with_bom = b"\xEF\xBB\xBF".to_vec();
    with_bom.extend_from_slice(text.replace('\n', "\r\n").as_bytes());
    fs::write(&file, &with_bom).unwrap();
    assert_eq!(PamfProject::read_with_bytes(&file).unwrap(), (p, with_bom));

    let mut full = PamfProject::new(&file, &video, Some(&sound), &folder.join("out/film.pam")).unwrap();
    full.frame_rate = Some("29.97".into());
    full.mux_rate = Some(60_000);
    full.write(&file, &[], true).unwrap();
    assert_eq!(PamfProject::read(&file).unwrap(), full);
    assert_eq!(fs::read(&video).unwrap(), b"video-src");
    assert_eq!(fs::read(&sound).unwrap(), b"sound-src");
}

#[test]
fn pamf_bad_setting_or_refused_replacement_leaves_old_file() {
    let dir = tempfile::tempdir().unwrap();
    let video = dir.path().join("v.h264");
    fs::write(&video, b"video").unwrap();
    let file = dir.path().join("film.pamfproj");
    fs::write(&file, b"old").unwrap();
    let mut p = PamfProject::new(&file, &video, None, &dir.path().join("film.pam")).unwrap();
    assert!(p.write(&file, &[], false).is_err());
    assert_eq!(fs::read(&file).unwrap(), b"old");
    p.output = "../out.pam".into();
    assert!(p.write(&file, &[], true).unwrap_err().contains("output"));
    assert_eq!(fs::read(&file).unwrap(), b"old");
    p.output = "film.pamfproj".into();
    assert!(p.write(&file, &[], true).unwrap_err().contains("project file"));
    assert_eq!(fs::read(&file).unwrap(), b"old");
    p.output = "film.pam".into();
    p.sound = Some("C:/abs.wav".into());
    assert!(p.write(&file, &[], true).unwrap_err().contains("sound"));
    assert_eq!(fs::read(&file).unwrap(), b"old");
    p.sound = None;
    p.frame_rate = Some("x".repeat(1 << 20));
    assert!(p.write(&file, &[], true).unwrap_err().contains("1 MiB"));
    assert_eq!(fs::read(&file).unwrap(), b"old");
    assert_eq!(fs::read_dir(dir.path()).unwrap().count(), 2);
}

#[test]
fn pamf_save_as_protects_video_sound_and_open_project_even_through_links() {
    let dir = tempfile::tempdir().unwrap();
    let video = dir.path().join("v.h264");
    let sound = dir.path().join("a.wav");
    let old = dir.path().join("old.pamfproj");
    let out = dir.path().join("film.pam");
    for source in [&video, &sound, &old] {
        fs::write(source, b"original").unwrap();
    }
    for source in [&video, &sound, &old] {
        let link = source.with_extension("link");
        fs::hard_link(source, &link).unwrap();
        for file in [source, &link] {
            let p = PamfProject::new(file, &video, Some(&sound), &out).unwrap();
            assert!(p.write(file, &[&old], true).unwrap_err().contains("same file"), "{file:?}");
            assert_eq!(fs::read(file).unwrap(), b"original");
        }
    }
}

#[test]
fn pamf_cannot_move_its_output_outside_its_folder() {
    let base = Path::new("projects/film.pamfproj");
    let err = PamfProject::new(base, Path::new("v.h264"), None, Path::new("out/film.pam")).unwrap_err();
    assert!(err.contains("output"), "{err}");
}

#[cfg(windows)]
#[test]
fn pamf_windows_drive_and_spelling_rules() {
    let err = PamfProject::new(Path::new(r"C:\film.pamfproj"), Path::new(r"D:\v.h264"), None, Path::new(r"C:\film.pam")).unwrap_err();
    assert!(err.contains("another drive"), "{err}");
    let err_s = PamfProject::new(Path::new(r"C:\film.pamfproj"), Path::new(r"C:\v.h264"), Some(Path::new(r"D:\a.wav")), Path::new(r"C:\film.pam")).unwrap_err();
    assert!(err_s.contains("another drive"), "{err_s}");

    let dir = tempfile::tempdir().unwrap();
    let media = dir.path().join("Media");
    fs::create_dir(&media).unwrap();
    fs::write(media.join("v.h264"), b"v").unwrap();
    fs::write(media.join("a.wav"), b"a").unwrap();
    let lower = dir.path().join("media");
    let p = PamfProject::new(&media.join("film.pamfproj"), &lower.join("v.h264"), Some(&lower.join("a.wav")), &lower.join("out/film.pam")).unwrap();
    assert_eq!((p.video.as_str(), p.sound.as_deref(), p.output.as_str()), ("v.h264", Some("a.wav"), "out/film.pam"));

    let long = media.canonicalize().unwrap();
    let p2 = PamfProject::new(&long.join("film.pamfproj"), &media.join("v.h264"), Some(&media.join("a.wav")), &media.join("film.pam")).unwrap();
    assert_eq!((p2.video.as_str(), p2.sound.as_deref(), p2.output.as_str()), ("v.h264", Some("a.wav"), "film.pam"));
}

#[cfg(unix)]
#[test]
fn pamf_parent_through_a_directory_link_must_still_reach_the_source() {
    let dir = tempfile::tempdir().unwrap();
    let root = dir.path();
    fs::create_dir_all(root.join("other/projects")).unwrap();
    std::os::unix::fs::symlink(root.join("other/projects"), root.join("link")).unwrap();
    fs::write(root.join("v.h264"), b"source").unwrap();
    fs::write(root.join("other/v.h264"), b"different").unwrap();
    fs::write(root.join("a.wav"), b"sound").unwrap();
    fs::write(root.join("other/a.wav"), b"different-sound").unwrap();
    let file = root.join("link/film.pamfproj");
    let err = PamfProject::new(&file, &root.join("v.h264"), None, &root.join("link/film.pam")).unwrap_err();
    assert!(err.contains("source"), "{err}");
    let err_s = PamfProject::new(&file, &root.join("link/v.h264"), Some(&root.join("a.wav")), &root.join("link/film.pam")).unwrap_err();
    assert!(err_s.contains("source"), "{err_s}");
}

#[cfg(unix)]
#[test]
fn pamf_refuses_a_project_link_to_an_input() {
    let dir = tempfile::tempdir().unwrap();
    let video = dir.path().join("clip.h264");
    let sound = dir.path().join("voice.wav");
    fs::write(&video, b"picture").unwrap();
    fs::write(&sound, b"sound").unwrap();
    for (name, input) in [("v.pamfproj", &video), ("a.pamfproj", &sound)] {
        let file = dir.path().join(name);
        std::os::unix::fs::symlink(input, &file).unwrap();
        let p = PamfProject::new(&file, &video, Some(&sound), &dir.path().join("clip.pam")).unwrap();
        assert!(p.write(&file, &[], true).is_err());
        assert_eq!(fs::read_link(&file).unwrap(), *input);
        assert_eq!(fs::read(&video).unwrap(), b"picture");
        assert_eq!(fs::read(&sound).unwrap(), b"sound");
    }
}
