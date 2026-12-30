//! Project state belongs to Create. Inspect and Rebuild stay independent.

use super::*;
use project_file::{input_path, output_path, unchanged_on_disk, PamfProject};

#[derive(PartialEq, Eq)]
pub(super) struct Settings {
    video: Option<PathBuf>,
    sound: Option<PathBuf>,
    frame_rate: Option<String>,
    mux_rate: Option<u32>,
    output: String,
}

impl Settings {
    fn capture(create: &Create, output: &str) -> Self {
        Self {
            video: create.video().path().map(Path::to_owned),
            sound: create.sound().path().map(Path::to_owned),
            frame_rate: create.frame_rate.clone(),
            mux_rate: create.mux_rate,
            output: output.to_owned(),
        }
    }

    fn matches(&self, create: &Create, output: &str) -> bool {
        self.video.as_deref() == create.video().path()
            && self.sound.as_deref() == create.sound().path()
            && self.frame_rate == create.frame_rate
            && self.mux_rate == create.mux_rate
            && self.output == output
    }
}

pub(super) struct Project {
    pub(super) file: PathBuf,
    bytes: Vec<u8>,
    document: PamfProject,
    saved: Settings,
}

pub(super) struct Opening {
    project: Project,
    create: Create,
}

impl Opening {
    fn start(file: PathBuf) -> Result<Self, String> {
        let meta = std::fs::metadata(&file).map_err(|e| format!("cannot read it: {e}"))?;
        if !meta.is_file() {
            return Err("The project must be a regular file.".into());
        }
        let (doc, bytes) = PamfProject::read_with_bytes(&file)?;
        let video = input_path(&file, &doc.video)?;
        let sound = doc.sound.as_deref().map(|name| input_path(&file, name)).transpose()?;
        let mut create = Create::default();
        create.choose_video(video);
        if let Some(sound) = sound {
            create.choose_sound(sound);
        }
        create.frame_rate = doc.frame_rate.clone();
        create.mux_rate = doc.mux_rate;
        let saved = Settings::capture(&create, &doc.output);
        Ok(Self { project: Project { file, bytes, document: doc, saved }, create })
    }
}

pub(super) enum Question {
    Open(PathBuf),
    Close,
    Replace { old: Existing, changed: bool, settings: Settings },
}

pub(super) fn is_project(path: &Path) -> bool {
    path.extension().is_some_and(|ext| ext.eq_ignore_ascii_case("pamfproj"))
}

impl App {
    pub fn project_path(&self) -> Option<&Path> {
        self.project.as_ref().map(|p| p.file.as_path())
    }

    pub fn project_changed(&self) -> bool {
        self.project.as_ref().is_some_and(|p| !p.saved.matches(&self.create, &self.output))
    }

    // Until the edits are saved, the project on disk still needs its original inputs.
    pub(super) fn project_sources(&self, saving: Option<&Path>) -> Vec<PathBuf> {
        let mut sources = self.create.sources();
        if let Some(project) = &self.project {
            if saving != Some(project.file.as_path()) {
                sources.push(project.file.clone());
            }
            for input in project.saved.video.iter().chain(&project.saved.sound) {
                if !sources.contains(input) && input.try_exists().unwrap_or(true) {
                    sources.push(input.clone());
                }
            }
        }
        sources
    }

    pub(super) fn open_project(&mut self, file: PathBuf) {
        if self.project_changed() {
            self.question = Some(Question::Open(file));
        } else {
            self.start_open(file);
        }
    }

    fn start_open(&mut self, file: PathBuf) {
        self.clear_transient();
        match Opening::start(file.clone()) {
            Ok(opening) => self.opening = Some(opening),
            Err(e) => self.message = Some(format!("Cannot open {}. {e}", file.display())),
        }
    }

    // Do not displace the current work until both media files have been read.
    pub(super) fn poll_project(&mut self) {
        let Some(pending) = self.opening.as_mut() else { return };
        pending.create.poll();
        if pending.create.is_busy() {
            return;
        }
        let Opening { project, create } = self.opening.take().unwrap();
        let failed = |path: Option<&Path>, error: Option<&str>| {
            Some(format!("Cannot open {}. {}: {}", project.file.display(), path?.display(), error?))
        };
        if let Some(error) = failed(create.video().path(), create.video().refusal())
            .or_else(|| failed(create.sound().path(), create.sound().refusal()))
        {
            self.message = Some(error);
            return;
        }
        self.remember(&project.file);
        self.tab = Tab::Create;
        self.create = create;
        self.output = project.saved.output.clone();
        self.project = Some(project);
        self.clear_transient();
    }

    fn output_name(&self) -> String {
        if self.output.is_empty() && self.project.is_none() {
            self.create.video().path().map(|p| file_name(&p.with_extension("pam"))).unwrap_or_else(|| "film.pam".into())
        } else {
            self.output.clone()
        }
    }

    pub(super) fn create_project_output(&mut self) {
        let Some(file) = self.project_path() else { return };
        match output_path(file, None, &self.output) {
            Ok(path) => self.request_write(Tab::Create, path.clone(), vec![path], self.current_sources(Tab::Create)),
            Err(e) => self.error = Some(e),
        }
    }

    pub(super) fn project_controls(&mut self, ui: &mut egui::Ui) {
        ui.horizontal_wrapped(|ui| {
            if ui.button("Open project...").clicked() {
                if let Some(path) = self.ask_file("PAMF project", &["pamfproj"]) {
                    self.open_project(path);
                }
            }
            let ready = self.create.video().ready().is_some() && !self.create.is_busy()
                && self.create.sound().refusal().is_none();
            if ui.add_enabled(ready, egui::Button::new("Save project")).clicked() {
                if let Some(file) = self.project_path() {
                    self.request_save(file.to_owned(), false);
                } else {
                    self.save_copy_dialog();
                }
            }
            if self.project.is_some() && ui.add_enabled(ready, egui::Button::new("Save as...")).clicked() {
                self.save_copy_dialog();
            }
            ui.label("Project output");
            let hint = self.output_name();
            if ui.add(egui::TextEdit::singleline(&mut self.output).hint_text(hint).desired_width(190.0))
                .on_hover_text("Relative to the project folder. Use / between folders.").changed()
            {
                self.clear_transient();
            }
        });
    }

    fn save_copy_dialog(&mut self) {
        let Some(base) = self.project_path().or_else(|| self.create.video().path()) else { return };
        let base = base.with_extension("pamfproj");
        let mut dialog = rfd::FileDialog::new().add_filter("PAMF project", &["pamfproj"]).set_file_name(file_name(&base));
        if let Some(folder) = base.parent() {
            dialog = dialog.set_directory(folder);
        }
        if let Some(file) = dialog.save_file() {
            self.save_project_as(file);
        }
    }

    pub fn save_project_as(&mut self, mut file: PathBuf) {
        if !is_project(&file) {
            if let Err(e) = project_file::place::may_write(&file, &file, true) {
                self.error = Some(e);
                return;
            }
            file.as_mut_os_string().push(".pamfproj");
        }
        self.request_save(file, true);
    }

    fn request_save(&mut self, file: PathBuf, copy: bool) {
        if self.locked() {
            return;
        }
        self.error = None;
        self.clear_transient();
        if self.create.is_busy() || self.create.video().ready().is_none() || self.create.sound().refusal().is_some() {
            self.error = Some("Choose a video and wait for the inputs to finish loading.".into());
            return;
        }
        let sources = self.project_sources(Some(&file));
        let old = match export::prepare(std::slice::from_ref(&file), &sources) {
            Ok(mut files) => files.pop(),
            Err(e) => {
                self.error = Some(e);
                return;
            }
        };
        if let Some(old) = old {
            if copy || !self.project.as_ref().is_some_and(|p| unchanged_on_disk(&file, &p.bytes)) {
                self.question = Some(Question::Replace {
                    old, changed: !copy, settings: Settings::capture(&self.create, &self.output),
                });
                return;
            }
            if !self.project_changed() {
                self.saved = Some("The project is up to date.".into());
                return;
            }
            self.finish_save(&file, Some(&old));
        } else {
            self.finish_save(&file, None);
        }
    }

    fn finish_save(&mut self, file: &Path, old: Option<&Existing>) {
        match self.write_project(file, old) {
            Ok(()) => self.saved = Some(format!("Saved {}.", file_name(file))),
            Err(e) => self.error = Some(e),
        }
    }

    fn write_project(&mut self, file: &Path, old: Option<&Existing>) -> Result<(), String> {
        let output = self.output_name();
        let dest = output_path(file, None, &output)?;
        let video = self.create.video().path().ok_or("Choose an H.264 video.")?;
        let sound = self.create.sound().path();
        let mut doc = PamfProject::new(file, video, sound, &dest)?;
        // Save As rebases the inputs. A plain save keeps untouched names as written,
        // including an explicit ./ and the spelling of a path through a directory link.
        if let Some(old) = self.project.as_ref().filter(|p| p.file == file) {
            if old.saved.video.as_deref() == Some(video) {
                doc.video.clone_from(&old.document.video);
            }
            if old.saved.sound.as_deref() == sound {
                doc.sound.clone_from(&old.document.sound);
            }
        }
        doc.output = output;
        doc.frame_rate = self.create.frame_rate.clone();
        doc.mux_rate = self.create.mux_rate;
        let sources = self.project_sources(Some(file));
        let mut protect: Vec<_> = sources.iter().map(PathBuf::as_path).collect();
        if dest.exists() {
            protect.push(&dest);
        }
        if let Some(old) = old {
            old.check_again()?;
        }
        let bytes = doc.write_with_bytes(file, &protect, old.is_some())?;
        self.output.clone_from(&doc.output);
        self.project = Some(Project {
            file: file.to_owned(), bytes, document: doc, saved: Settings::capture(&self.create, &self.output),
        });
        self.remember(file);
        Ok(())
    }

    pub(super) fn project_dialog(&mut self, ctx: &egui::Context) {
        let Some(question) = self.question.take() else { return };
        let text = "Changes to the project settings are not saved and will be lost.";
        let answer = match &question {
            Question::Open(_) => ui::discard_changes(ctx, "Open another project?", text, "Discard and open"),
            Question::Close => ui::discard_changes(ctx, "Close the window?", text, "Discard and close"),
            Question::Replace { old, changed, .. } => ui::replace_project(ctx, &old.path, *changed),
        };
        match (answer, question) {
            (None, q) => self.question = Some(q),
            (Some(false), _) => {}
            (Some(true), Question::Open(file)) => self.start_open(file),
            (Some(true), Question::Close) => {
                self.may_close = true;
                ctx.send_viewport_cmd(egui::ViewportCommand::Close);
            }
            (Some(true), Question::Replace { old, settings, .. }) => {
                if settings.matches(&self.create, &self.output) {
                    self.finish_save(&old.path, Some(&old));
                } else {
                    self.error = Some("The project settings changed while the question was open.".into());
                }
            }
        }
    }
}
