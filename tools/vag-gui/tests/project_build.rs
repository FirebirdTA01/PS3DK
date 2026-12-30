//! A project saved by the window reproduces each exported VAG, including the
//! complete header and the end and loop flags. CI also runs the built program.
use project_file::{input_path, VagProject};
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::time::{Duration, Instant};
use vag_gui::audio::{Output, Playing, Source};
use vag_gui::model::{Level, Model};
use vagconv::encoding::{encode_sound, read_sound, LoopOrigin};

struct Silent;
impl Output for Silent {
    fn start(&self, _: Source, _: u32) -> Result<Playing, String> {
        Err("no device".into())
    }
}

mod pcm;
use pcm::source;

fn compare(kind: &str, channels: u16, mode: &str, cli: Option<&Path>) {
    let dir = tempfile::tempdir().unwrap();
    let root = dir.path();
    let input = format!("a sound.{kind}");
    fs::write(root.join(&input), source(kind, channels)).unwrap();
    let folder = root.join("mix");
    fs::create_dir_all(folder.join("out")).unwrap();
    let original = folder.join("original.vagproj");
    let saved = folder.join("saved.vagproj");
    let settings = if mode.is_empty() {
        String::new()
    } else {
        format!(r#","name":"song","rate":32000,"loop":{mode}"#)
    };
    fs::write(&original, format!(r#"{{"project":"vag","version":1,"input":"../{input}","output":"out/tone.vag"{settings}}}"#)).unwrap();
    let mut model = Model::new(Box::new(Silent));
    model.open(&original);
    assert_eq!(model.status.0, Level::Good, "{kind} {channels} {mode} {:?}", model.status);
    model.save_project(&saved, false).unwrap();
    let p = VagProject::read(&saved).unwrap();
    assert_eq!(p, VagProject::read(&original).unwrap());
    let input = input_path(&saved, &p.input).unwrap();
    let pcm = read_sound(&input).unwrap();
    let encoded = encode_sound(&input, &pcm, p.loop_mode, LoopOrigin::Project, p.name.as_deref(), p.rate, |_| {}).unwrap();

    model.export();
    let start = Instant::now();
    while model.is_exporting() {
        assert!(start.elapsed() < Duration::from_secs(10));
        std::thread::sleep(Duration::from_millis(2));
        model.poll();
    }
    assert_eq!(model.status.0, Level::Good, "{:?}", model.status);
    let built = root.join("built");
    if let Some(exe) = cli {
        let output = Command::new(exe).current_dir(root).args(["build", "--out-dir"]).arg(&built).arg(&saved).output()
            .unwrap_or_else(|e| panic!("cannot run {}: {e}", exe.display()));
        assert!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
        assert_eq!(fs::read_dir(built.join("out")).unwrap().count(), channels as usize);
    }
    let names: &[&str] = if channels == 1 { &["out/tone.vag"] } else { &["out/tone_L.vag", "out/tone_R.vag"] };
    assert_eq!(encoded.len(), names.len());
    assert_eq!(fs::read_dir(folder.join("out")).unwrap().count(), names.len());
    for (&name, bytes) in names.iter().zip(encoded) {
        let exported = fs::read(folder.join(name)).unwrap();
        assert_eq!(exported, bytes, "{kind} {mode} {name}");
        if cli.is_some() {
            assert_eq!(exported, fs::read(built.join(name)).unwrap(), "{kind} {mode} {name}");
        }
    }
}

#[test]
fn window_export_matches_build() {
    let dir = std::env::var_os("PS3DK_TEST_PROGRAM_DIR");
    let exe = dir.map(|dir| {
        assert!(!dir.is_empty(), "PS3DK_TEST_PROGRAM_DIR is empty");
        std::env::current_dir().unwrap().join(PathBuf::from(dir)).join(format!("vagconv{}", std::env::consts::EXE_SUFFIX))
    });
    if let Some(path) = &exe {
        assert!(path.is_file(), "missing vagconv program at {}", path.display());
    } else {
        eprintln!("PS3DK_TEST_PROGRAM_DIR is unset. Comparing with the library only. The program was not run.");
    }
    for kind in ["wav", "aiff", "aifc"] {
        for channels in [1, 2] {
            for mode in ["", r#""none""#, r#""file""#, r#""whole""#, r#"{"start":0,"end":56}"#] {
                compare(kind, channels, mode, exe.as_deref());
            }
        }
    }
}
