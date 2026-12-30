//! What a project file may hold, and how the rest is refused.

use project_file::{input_path, output_path, PamfProject, VagLoop, VagProject};
use std::path::{Path, PathBuf};

struct Folder(PathBuf);

impl Folder {
    fn new(test: &str) -> Folder {
        let path = std::env::temp_dir().join(format!("project-file-{test}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&path);
        std::fs::create_dir_all(&path).unwrap();
        Folder(path)
    }

    fn read(&self, text: impl AsRef<[u8]>) -> Result<PamfProject, String> {
        let file = self.0.join("p.pamfproj");
        std::fs::write(&file, text).unwrap();
        PamfProject::read(&file)
    }

    fn read_vag(&self, text: impl AsRef<[u8]>) -> Result<VagProject, String> {
        let file = self.0.join("p.vagproj");
        std::fs::write(&file, text).unwrap();
        VagProject::read(&file)
    }
}

impl Drop for Folder {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

/// A project with these entries behind the kind and the version.
fn project(entries: &str) -> String {
    format!("{{\"project\": \"pamf\", \"version\": 1,\n{entries}}}")
}

#[test]
fn every_entry_is_read() {
    let dir = Folder::new("entries");
    let all = r#""video": "../in/film.h264", "sound": "./tone.wav", "output": "video/film.pam", "frame_rate": "29.97", "mux_rate": 60000"#;
    // Windows PowerShell 5.1 writes the byte order mark.
    for text in [project(all), format!("\u{feff}{}", project(all)), format!("\r\n {}\r\n", project(all))] {
        let p = dir.read(text).unwrap();
        assert_eq!((&p.video[..], p.sound.as_deref(), &p.output[..]), ("../in/film.h264", Some("./tone.wav"), "video/film.pam"));
        assert_eq!((p.frame_rate.as_deref(), p.mux_rate), (Some("29.97"), Some(60_000)));
    }
    let p = dir.read(project(r#""output": "o.pam", "video": "v.h264""#)).unwrap();
    assert_eq!((p.sound, p.frame_rate, p.mux_rate), (None, None, None));
}

#[test]
fn what_is_not_understood_is_refused_with_its_place() {
    let dir = Folder::new("refused");
    let files = r#""video": "v.h264", "output": "o.pam""#;
    for (text, want) in [
        (project(&format!("{files}, \"soud\": \"a.wav\"")), &["unknown field `soud`", "`sound`", "line 2"][..]),
        (project(&format!("{files}, \"video\": \"w.h264\"")), &["duplicate field `video`", "line 2"]),
        (project(r#""video": "v.h264""#), &["missing field `output`"]),
        (project(&format!("{files}, \"frame_rate\": 29.97")), &["29.97", "\"frame_rate\" as a text in quotes, such as \"29.97\"", "line 2"]),
        (project(&format!("{files}, \"frame_rate\": 25")), &["\"frame_rate\" as a text in quotes"]),
        (project(&format!("{files}, \"mux_rate\": \"60000\"")), &["\"mux_rate\" as a whole number without quotes", "line 2"]),
        (project(&format!("{files}, \"mux_rate\": 1.5")), &["\"mux_rate\" as a whole number"]),
        (project(&format!("{files}, \"mux_rate\": -1")), &["\"mux_rate\" as a whole number"]),
        (project(&format!("{files}, \"mux_rate\": 4294967296")), &["\"mux_rate\": 4294967296 is too large"]),
        (project(&format!("{files}, \"sound\": null")), &["null", "\"sound\" as a text"]),
        (project(r#""video": 5, "output": "o.pam""#), &["\"video\" as a text"]),
        (project(r#""video": "v.h264", "output": ["o.pam"]"#), &["\"output\" as a text"]),
        (project(files) + "x", &["trailing characters"]),
        (project(&format!("{files},")), &["trailing comma"]),
        (format!("{{\"version\": 1, {files}}}"), &["missing field `project`"]),
        (format!("{{\"project\": \"pamf\", {files}}}"), &["missing field `version`"]),
        (format!("{{\"project\": \"pamf\", \"version\": \"1\", {files}}}"), &["\"version\" as a whole number"]),
        (format!("{{\"project\": \"vag\", \"version\": 1, {files}}}"), &["kind \"vag\", not \"pamf\""]),
        // Entries of a newer version are not called unknown.
        ("{\"project\": \"pamf\", \"version\": 2, \"new\": 1}".into(), &["version 2", "only version 1"]),
        ("{\"project\": \"pamf\", \"version\": 0}".into(), &["no version 0"]),
        (r#"["pamf", 1, "v.h264", "a.wav", "o.pam", "25", 1]"#.into(), &["does not start with {"]),
        (String::new(), &["does not start with {"]),
        (" ".repeat((1 << 20) + 1), &["more than 1 MiB"]),
    ] {
        let got = dir.read(&text).unwrap_err();
        assert!(want.iter().all(|w| got.contains(w)), "{want:?} in {got:?}");
    }
    // Windows PowerShell 5.1 writes UTF-16 with >.
    let wide: Vec<u8> = "\u{feff}{}".encode_utf16().flat_map(u16::to_le_bytes).collect();
    assert!(dir.read(wide).unwrap_err().contains("save it as UTF-8"));
    assert!(PamfProject::read(&dir.0.join("none.pamfproj")).unwrap_err().contains("cannot read it"));
}

#[test]
fn paths_mean_the_same_on_every_system() {
    let dir = Folder::new("paths");
    let read = |video: &str, output: &str| dir.read(project(&format!("\"video\": {video:?}, \"output\": {output:?}")));
    for (path, want) in [
        ("a\\b.x", "backslash"),
        ("/a.x", "absolute"),
        ("C:/a.x", "absolute"),
        ("c:a.x", "absolute"),
        ("a//b.x", "empty name"),
        ("", "empty name"),
        ("a/", "empty name"),
        ("a/.", "names a folder"),
        ("a?.x", "'?'"),
        ("a.x:b", "':'"),
        ("a\tb", "'\\t'"),
        ("a./b", "ends with a dot"),
        ("a ", "ends with a dot or a space"),
        ("nul", "a device"),
        ("a/Com1.x", "a device"),
        ("COM\u{b9}", "a device"),
        ("lpt\u{b2}.x", "a device"),
        ("a/com\u{b3}.tar.x", "a device"),
    ] {
        for (got, entry) in [(read(path, "o.pam"), "\"video\""), (read("v.h264", path), "\"output\"")] {
            let got = got.unwrap_err();
            assert!(got.contains(want) && got.contains(entry) && got.contains("line 2"), "{path:?}: {want:?} in {got:?}");
        }
    }
    for output in ["../o.pam", "a/../o.pam", "a/../../o.pam"] {
        assert!(read("v.h264", output).unwrap_err().contains("leaves the output folder"), "{output}");
    }
    assert!(read("a/..", "o.pam").unwrap_err().contains("names a folder"));
    for good in ["a/../v.h264", "../../v.h264", "com10.x", "com\u{b9}1.x", "com0", "com", "console.x", ".hidden", "a b/\u{e4}.x"] {
        assert!(read(good, "o.pam").is_ok(), "{good}");
    }
    for (video, output) in [("o.pam", "o.pam"), ("./O.pam", "o.pam"), ("a/o.pam", "./a/./o.pam")] {
        assert!(read(video, output).unwrap_err().contains("is an input and the output"), "{video} {output}");
    }
    assert!(read("v.h264", "P.pamfproj").unwrap_err().contains("the project file itself"));
    assert!(read("v.h264", "a/p.pamfproj").is_ok());
}

#[test]
fn files_are_found_from_the_folder_of_the_project() {
    let dir = Folder::new("found");
    std::fs::create_dir_all(dir.0.join("In")).unwrap();
    std::fs::create_dir_all(dir.0.join("p")).unwrap();
    std::fs::write(dir.0.join("In/Tone.wav"), "x").unwrap();
    let file = dir.0.join("p/p.pamfproj");
    assert_eq!(std::fs::read(input_path(&file, "../In/Tone.wav").unwrap()).unwrap(), b"x");
    for (name, part, right) in [("../In/tone.wav", "tone.wav", "Tone.wav"), ("../in/Tone.wav", "in", "In")] {
        let got = input_path(&file, name).unwrap_err();
        assert!(got.contains(name) && got.contains(&format!("{part} is spelled {right} on the disk")), "{got}");
    }
    // One that is not there is left to the reading.
    assert!(input_path(&file, "none/a.wav").is_ok());
    assert_eq!(output_path(&file, None, "a/o.pam").unwrap(), dir.0.join("p").join("a/o.pam"));
    assert_eq!(output_path(&file, Some(Path::new("out")), "a/o.pam").unwrap(), Path::new("out/a/o.pam"));
    assert_eq!(output_path(Path::new("p.pamfproj"), None, "o.pam").unwrap(), Path::new("o.pam"));
    // An output has the spelling of what is there, in the folder that it really goes to.
    for (name, wrong) in [("In/Tone.wav", None), ("In/new.pam", None), ("New/o.pam", None), ("in/new.pam", Some("in is spelled In")), ("In/tone.wav", Some("tone.wav is spelled Tone.wav"))] {
        let got = output_path(&file, Some(&dir.0), name);
        assert_eq!(got.is_err(), wrong.is_some(), "{got:?}");
        assert!(got.err().is_none_or(|e| e.contains(wrong.unwrap())), "{name}");
        assert!(output_path(&file, None, name).is_ok());
    }
}

fn vag_project(entries: &str) -> String {
    format!("{{\"project\": \"vag\", \"version\": 1,\n{entries}}}")
}

#[test]
fn vag_every_entry_is_read() {
    let dir = Folder::new("vag-entries");
    let all = r#""input": "../in/tone.wav", "output": "audio/tone.vag", "name": "1234567890123456", "rate": 44100, "loop": {"start": 28, "end": 84}"#;
    for text in [vag_project(all), format!("\u{feff}{}", vag_project(all)), format!("\r\n {}\r\n", vag_project(all))] {
        let p = dir.read_vag(text).unwrap();
        assert_eq!((&p.input[..], &p.output[..]), ("../in/tone.wav", "audio/tone.vag"));
        assert_eq!(p.name.as_deref(), Some("1234567890123456"));
        assert_eq!(p.rate, Some(44_100));
        assert_eq!(p.loop_mode, Some(VagLoop::Range { start: 28, end: 84 }));
    }
    let min = dir.read_vag(vag_project(r#""input": "a.wav", "output": "a.vag""#)).unwrap();
    assert_eq!((min.name, min.rate, min.loop_mode), (None, None, None));

    for (val, want) in [
        ("\"none\"", VagLoop::None),
        ("\"file\"", VagLoop::File),
        ("\"whole\"", VagLoop::Whole),
    ] {
        let p = dir
            .read_vag(vag_project(&format!(r#""input": "a.wav", "output": "a.vag", "loop": {val}"#)))
            .unwrap();
        assert_eq!(p.loop_mode, Some(want));
    }
}

#[test]
fn vag_range_errors_name_the_loop_and_the_bad_key() {
    let dir = Folder::new("vag-range-keys");
    for (range, key) in [
        (r#"{"start":0}"#, "end"),
        (r#"{"start":0,"end":28,"end":56}"#, "end"),
        (r#"{"start":0,"end":28,"extra":1}"#, "extra"),
        (r#"{"start":"0","end":28}"#, "start"),
    ] {
        let text = vag_project(&format!(r#""input":"a.wav","output":"a.vag","loop":{range}"#));
        let why = dir.read_vag(&text).unwrap_err();
        for part in ["\"loop\"", key, "line 2", "column"] {
            assert!(why.contains(part), "{range}: missing {part} in {why}");
        }
    }
}

#[test]
fn vag_what_is_not_understood_is_refused_with_its_place() {
    let dir = Folder::new("vag-refused");
    let files = r#""input": "a.wav", "output": "a.vag""#;
    for (text, want) in [
        (vag_project(&format!("{files}, \"loop\": null")), &["\"loop\"", "line 2", "column"][..]),
        (vag_project(&format!("{files}, \"loop\": \"backward\"")), &["\"loop\": \"backward\" is not \"none\", \"file\" or \"whole\"", "line 2", "column"]),
        (vag_project(&format!("{files}, \"loop\": {{}}")), &["\"loop\": range needs \"start\" and \"end\"", "line 2", "column"]),
        (vag_project(&format!("{files}, \"loop\": {{\"start\": 0}}")), &["missing field `end`", "line 2", "column"]),
        (vag_project(&format!("{files}, \"loop\": {{\"end\": 28}}")), &["missing field `start`", "line 2", "column"]),
        (vag_project(&format!("{files}, \"loop\": {{\"start\": 0, \"end\": 28, \"kind\": \"forward\"}}")), &["unknown field `kind`", "line 2", "column"]),
        (vag_project(&format!("{files}, \"loop\": {{\"start\": 0, \"start\": 28, \"end\": 56}}")), &["duplicate field `start`", "line 2", "column"]),
        (vag_project(&format!("{files}, \"loop\": {{\"start\": 0, \"end\": 28, \"end\": 56}}")), &["duplicate field `end`", "line 2", "column"]),
        (vag_project(&format!("{files}, \"loop\": {{\"start\": -1, \"end\": 28}}")), &["\"start\" as a whole number", "line 2", "column"]),
        (vag_project(&format!("{files}, \"loop\": {{\"start\": 0, \"end\": 28.5}}")), &["\"end\" as a whole number", "line 2", "column"]),
        (vag_project(&format!("{files}, \"loop\": {{\"start\": \"0\", \"end\": 28}}")), &["\"start\" as a whole number", "line 2", "column"]),
        (vag_project(&format!("{files}, \"loop\": {{\"start\": null, \"end\": 28}}")), &["\"start\" as a whole number", "line 2", "column"]),
        (vag_project(&format!("{files}, \"loop\": [0, 28]")), &["\"loop\"", "line 2", "column"]),
        (vag_project(&format!("{files}, \"loop\": 28")), &["\"loop\"", "line 2", "column"]),
        (vag_project(&format!("{files}, \"name\": \"12345678901234567\"")), &["17 bytes", "16", "line 2", "column"]),
        (vag_project(&format!("{files}, \"name\": \"éééééééé!\"")), &["17 bytes", "16", "line 2", "column"]),
        (vag_project(&format!("{files}, \"name\": \"a\\u0000b\"")), &["control character", "line 2", "column"]),
        (vag_project(&format!("{files}, \"name\": null")), &["\"name\" as a text", "line 2", "column"]),
        (vag_project(&format!("{files}, \"rate\": \"44100\"")), &["\"rate\" as a whole number", "line 2", "column"]),
        (vag_project(&format!("{files}, \"rate\": -1")), &["\"rate\" as a whole number", "line 2", "column"]),
        (vag_project(&format!("{files}, \"rate\": 4294967296")), &["\"rate\": 4294967296 is too large", "line 2", "column"]),
        (vag_project(&format!("{files}, \"rate\": null")), &["\"rate\" as a whole number", "line 2", "column"]),
        (vag_project(&format!("{files}, \"unknown\": 1")), &["unknown field `unknown`", "line 2", "column"]),
        (format!("{{\"project\": \"pamf\", \"version\": 1, {files}}}"), &["kind \"pamf\", not \"vag\""]),
        ("{\"project\": \"vag\", \"version\": 2, \"future\": 1}".into(), &["version 2", "only version 1"]),
        ("{\"project\": \"vag\", \"version\": 0}".into(), &["no version 0"]),
        (vag_project(r#""input": "a.wav", "output": "a.wav""#), &["is an input and the output"]),
        (vag_project(r#""input": "a.wav", "output": "P.vagproj""#), &["the project file itself"]),
        (vag_project(r#""input": "a.wav", "output": "../a.vag""#), &["leaves the output folder", "line 2"]),
    ] {
        let got = dir.read_vag(&text).unwrap_err();
        assert!(want.iter().all(|w| got.contains(w)), "{want:?} in {got:?}");
    }
    assert!(VagProject::read(&dir.0.join("none.vagproj")).unwrap_err().contains("cannot read it"));
}

#[test]
fn an_edited_output_must_still_be_a_portable_file_below_the_project() {
    let project = Path::new("project/film.pamfproj");
    for name in ["../escape.pam", "/tmp/absolute", "C:/clip.pam", "some\\clip.pam",
                 "clip/", "clip/.", "dir//file", "CON.pam", "dir/file."] {
        let error = output_path(project, None, name).unwrap_err();
        assert!(error.contains("\"output\""), "{name}: {error}");
    }
    assert_eq!(output_path(project, None, "temp/clip.pam").unwrap(), Path::new("project/temp/clip.pam"));
}
