//! A saved project describes an export from the original PCM file. It never
//! stands for edited samples, or for an export which has already happened.

use super::{output_paths, Format, Level, Model, Sound};
use project_file::{input_path, output_path, place, VagLoop, VagProject};
use std::path::{Path, PathBuf};
use vagconv::encoding::{output_names, read_sound, resolve_sound, LoopNote, LoopOrigin};

pub(super) struct Project {
    pub file: PathBuf,
    bytes: Vec<u8>,
    pub settings: VagProject,
    pub folder: PathBuf,
    pub stem: String,
    pub range: Option<(u64, u64)>,
}

// Also compare names before either file exists. A directory link can give one
// output two names even when the file itself cannot yet be opened.
pub(super) fn same_target(a: &Path, b: &Path) -> bool {
    let parent = |p: &Path| p.parent().filter(|p| !p.as_os_str().is_empty()).unwrap_or(Path::new(".")).to_owned();
    let same_name = match (a.file_name(), b.file_name()) {
        (Some(x), Some(y)) => x == y || (cfg!(windows) && x.to_string_lossy().to_lowercase() == y.to_string_lossy().to_lowercase()),
        _ => false,
    };
    a == b || (same_name && same_file::is_same_file(parent(a), parent(b)).unwrap_or(false))
        || (a.is_file() && b.is_file() && same_file::is_same_file(a, b).unwrap_or(false))
}

impl Project {
    // Validate the actual channel paths, not only the unsuffixed name in the JSON.
    fn checked(file: &Path, settings: VagProject, channels: u16, range: Option<(u64, u64)>) -> Result<Self, String> {
        let input = input_path(file, &settings.input)?;
        let output = output_path(file, None, &settings.output)?;
        let folder = output.parent().unwrap_or(Path::new("")).to_owned();
        let stem = output.file_stem().and_then(|s| s.to_str()).ok_or("invalid output name")?.to_owned();
        let paths = output_paths(&folder, &stem, "vag", channels.into())?;
        let names = output_names(&settings.output, channels);
        for (path, name) in paths.iter().zip(names) {
            if *path != output_path(file, None, &name)? {
                return Err(format!("the editor writes names ending in .vag and cannot export {name:?}"));
            }
            place::may_write(path, path, true)?;
            if same_target(file, path) || same_target(&input, path) {
                return Err(format!("output {} is the project or the source file", path.display()));
            }
        }
        Ok(Self { file: file.to_owned(), bytes: Vec::new(), settings, folder, stem, range })
    }

    pub fn open(file: &Path) -> Result<(Sound, Self, String), String> {
        let (settings, bytes) = VagProject::read_with_bytes(file)?;
        let input = input_path(file, &settings.input)?;
        let pcm = read_sound(&input).map_err(|e| e.to_string())?;
        let mut note = String::new();
        let resolved = resolve_sound(&input, &pcm, settings.loop_mode.clone(), LoopOrigin::Project, settings.rate, |message| {
            note = match message {
                LoopNote::Unused(description) => format!("This project leaves the stored loop off ({description})."),
                LoopNote::Limited(n) => format!("The stored loop repeats {n} times. A VAG loop repeats forever."),
            };
        })
            .map_err(|e| e.to_string())?;
        let mut project = Self::checked(file, settings, pcm.channels, resolved.loop_range)?;
        project.bytes = bytes;
        let sound = Sound::from_pcm(&input, pcm, Some(resolved.sample_rate))?;
        Ok((sound, project, note))
    }
}

impl Model {
    pub(crate) fn unchanged_on_disk(&self) -> bool {
        self.project.as_ref().is_some_and(|p| {
            VagProject::read_with_bytes(&p.file).is_ok_and(|(_, bytes)| bytes == p.bytes)
        })
    }

    pub fn project_path(&self) -> Option<&Path> {
        self.project.as_ref().map(|p| p.file.as_path())
    }

    pub fn source_rate(&self) -> Option<u32> {
        Some(self.sound.as_ref()?.pcm.as_ref()?.rate)
    }

    pub fn project_changed(&self) -> bool {
        self.project.as_ref().is_some_and(|p| {
            self.name != p.settings.name.as_deref().unwrap_or_default()
                || self.folder != p.folder
                || self.stem.trim() != p.stem
                || self.loop_range() != Ok(p.range)
                || self.sound.as_ref().is_none_or(|s| s.rate != self.opened_rate)
        })
    }

    /// A project can be opened before its output folder exists. Wait until
    /// encoding has succeeded and use the paths captured for this export.
    pub(super) fn prepare_project_export(&self, paths: &[PathBuf]) -> Result<(), String> {
        let (Some(p), Some(sound)) = (&self.project, &self.sound) else { return Ok(()) };
        let dir = &p.folder;
        if dir.as_os_str().is_empty() || !paths.iter().all(|path| path.parent() == Some(dir.as_path())) {
            return Ok(());
        }
        let check = || {
            for path in paths {
                place::check(path, path, &[&sound.path, &p.file], true)?;
            }
            Ok::<_, String>(())
        };
        check()?;
        if !dir.is_dir() {
            let root = p.file.parent().filter(|p| !p.as_os_str().is_empty()).unwrap_or(Path::new("."));
            let root = root.canonicalize().map_err(|e| format!("cannot find the project folder: {e}"))?;
            let parent = dir.ancestors().find(|path| path.is_dir()).unwrap_or(Path::new("."));
            if !parent.canonicalize().is_ok_and(|path| path.starts_with(&root)) {
                return Err(format!("{} leaves the project folder", dir.display()));
            }
            std::fs::create_dir_all(dir).map_err(|e| format!("cannot create {}: {e}", dir.display()))?;
            check()?;
        }
        Ok(())
    }

    /// Refuse edits before asking for a file name or permission to replace a file.
    pub(crate) fn project_source(&self) -> Result<&Sound, String> {
        if self.is_working() || self.confirm.is_some() {
            return Err("finish the current operation before saving the project".into());
        }
        let sound = self.sound.as_ref().ok_or("open a sound first")?;
        if sound.pcm.is_none() {
            return Err("a project needs a WAV or AIFF input. Export a WAV and reopen it first".into());
        }
        if self.format() != Format::Vag {
            return Err("a project builds VAG files. Select VAG output first".into());
        }
        if self.is_edited() {
            let what = self.undo_name().unwrap_or("sample edit");
            return Err(format!("The project cannot store changed samples ({what}). Undo the edits or export a new WAV and reopen it."));
        }
        Ok(sound)
    }

    pub fn save_project(&mut self, file: &Path, replace: bool) -> Result<(), String> {
        self.save_checked(file, replace, None)
    }

    pub(crate) fn save_checked(&mut self, file: &Path, replace: bool, old: Option<&super::Existing>) -> Result<(), String> {
        let sound = self.project_source()?;
        let info = sound.pcm.as_ref().expect("checked project source");
        let (name, range) = self.key()?;
        let paths = self.outputs()?;
        let base = self.folder.join(format!("{}.vag", self.stem.trim()));
        let mut settings = VagProject::new(file, &sound.path, &base)?;
        let previous = self.project.as_ref();
        if !name.is_empty() || previous.is_some_and(|p| p.settings.name.is_some()) {
            settings.name = Some(name);
        }
        settings.rate = previous.and_then(|p| p.settings.rate);
        settings.loop_mode = match previous {
            Some(p) if p.range == range => p.settings.loop_mode.clone(),
            _ => Some(match range {
                Some((start, end)) => VagLoop::Range { start, end },
                None => VagLoop::None,
            }),
        };

        let mut project = Project::checked(file, settings, sound.channels.len() as u16, range)?;
        let input = input_path(file, &project.settings.input)?;
        let changed = format!("the source {} changed on disk. Please reload it before saving", input.display());
        if !input.is_file() {
            return Err(changed);
        }
        let pcm = read_sound(&input).map_err(|e| format!("{changed}. {e}"))?;
        let count = usize::from(pcm.channels);
        if info.rate != pcm.sample_rate || info.format != pcm.format || info.stored_loop != pcm.stored_loop
            || count != sound.channels.len()
            || sound.channels.iter().enumerate().any(|(side, data)| {
                data.iter().ne(pcm.samples.iter().skip(side).step_by(count))
            })
        {
            return Err(changed);
        }
        let resolved = resolve_sound(&input, &pcm, project.settings.loop_mode.clone(), LoopOrigin::Project, project.settings.rate, |_| {})
            .map_err(|e| e.to_string())?;
        if resolved.sample_rate != sound.rate || resolved.loop_range != range {
            return Err("the project would encode a different rate or loop".into());
        }
        // Protect both spellings of the input, existing exports and the project
        // we started from when saving a copy elsewhere.
        let mut protect = vec![sound.path.as_path()];
        protect.extend(self.project_path().filter(|old| *old != file));
        protect.extend(paths.iter().filter(|p| p.exists()).map(PathBuf::as_path));
        // The source comparison may take time. Verify the file that was
        // observed (or confirmed) again just before writing.
        if let Some(old) = old {
            old.check_again()?;
        }
        project.bytes = project.settings.write_with_bytes(file, &protect, replace)?;
        // The editor can name the same directory with a different drive prefix
        // or capitalization than the portable path written by the library.
        project.folder = self.folder.clone();
        self.stem_typed = true;
        self.project = Some(project);
        self.status = (Level::Good, format!("Saved {}", file.display()));
        Ok(())
    }
}
