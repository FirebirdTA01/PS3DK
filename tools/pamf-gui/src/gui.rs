//! The window: draws the three tasks and passes clicks on.

use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU8, Ordering};
use std::sync::Arc;
use std::time::Duration;

use eframe::egui::{self, RichText};
use pamftool::{FRAME_RATES, MAX_MUX_RATE};
use project_file::replace::Existing;
use ps3dk_ui as ui;

use crate::create::{Create, Place, Video};
use crate::export;
use crate::inspect::{Entry, Fact, Inspect, Pamf, StreamInfo};
use crate::rebuild::{Rebuild, StreamFile, SAME_SIZE_NOTE};
use crate::sound::Sound;
use crate::task::Task;

mod project;
use project::{Opening, Project, Question};

const APP_NAME: &str = "PAMF Video";
const MONOGRAM: &str = "PM";

const STAGE_MAKING: u8 = 0;
const STAGE_WRITING: u8 = 1;

pub const CHECKED_WITH: &str = "Checked with H.264 video and LPCM sound. Other kinds are shown and copied, but were not tried with real files.";
pub const NO_MARK: &str = "Raw sound has no mark that tells its kind. An ATRAC3plus file in the place of an AC-3 stream, for example, is not noticed.";
pub const NOT_PLAYED: &str = "Playback of these files on a PS3 was not tested yet.";
pub const ONE_PAMF: &str = "Drop one PAMF alone first, then the other files.";
const RATE_NOTE: &str = "Whether the mux rate is high enough shows only when the file is made.";

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Tab {
    Create,
    Inspect,
    Rebuild,
}

/// What the user wants with a file of the window.
#[derive(Clone, Copy, PartialEq)]
enum Pick {
    Choose,
    /// Also ends the reading.
    Remove,
}

/// Snapshot of an input slot: holds both its path and a strong `Arc` to the loaded
/// buffer so the allocator cannot reuse the address while a question is open.
struct SlotSnapshot<T>(Option<PathBuf>, Option<Arc<T>>);

impl<T> PartialEq for SlotSnapshot<T> {
    fn eq(&self, other: &Self) -> bool {
        self.0 == other.0
            && match (&self.1, &other.1) {
                (Some(a), Some(b)) => Arc::ptr_eq(a, b),
                (None, None) => true,
                _ => false,
            }
    }
}

impl<T> Eq for SlotSnapshot<T> {}

/// Snapshot of the inputs, settings, and target paths when a write was requested,
/// so any change before clicking Replace is caught and rejected.
#[derive(PartialEq, Eq)]
enum RequestSnapshot {
    Create {
        video: SlotSnapshot<Video>,
        sound: SlotSnapshot<Sound>,
        frame_rate: Option<String>,
        mux_rate: Option<u32>,
        output: String,
    },
    Inspect {
        pamf: SlotSnapshot<Pamf>,
        targets: Vec<PathBuf>,
    },
    Rebuild {
        template: SlotSnapshot<Pamf>,
        files: Vec<SlotSnapshot<StreamFile>>,
    },
}

/// A write that waits for the replace question.
struct PendingWrite {
    tab: Tab,
    /// Target file (Create, Rebuild) or target folder (Inspect).
    dest: PathBuf,
    /// Every file path that will be written.
    targets: Vec<PathBuf>,
    /// Input file paths that must never be overwritten.
    sources: Vec<PathBuf>,
    /// Existing regular files (with their file identity) that the replace question named.
    existing: Vec<Existing>,
    /// Snapshot of model inputs/settings at question time.
    snapshot: RequestSnapshot,
}

/// Background make + disk write currently running.
struct ActiveWrite {
    tab: Tab,
    dest: PathBuf,
    targets: Vec<PathBuf>,
    stage: Arc<AtomicU8>,
}

/// Open the window, with `file` in it when there is one.
pub fn run(file: Option<PathBuf>) -> Result<(), String> {
    let mut app = App::default();
    if let Some(file) = file {
        app.take(vec![file]);
    }
    let options = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_title(APP_NAME)
            .with_app_id("ps3dk-pamf-gui")
            .with_inner_size([960.0, 860.0])
            .with_min_inner_size([680.0, 480.0])
            .with_drag_and_drop(true),
        ..Default::default()
    };
    eframe::run_native(
        APP_NAME,
        options,
        Box::new(move |cc| {
            ui::install(&cc.egui_ctx);
            Ok(Box::new(app))
        }),
    )
    .map_err(|e| e.to_string())
}

/// The window's content.
pub struct App {
    pub tab: Tab,
    pub create: Create,
    pub inspect: Inspect,
    pub rebuild: Rebuild,
    project: Option<Project>,
    output: String,
    mux_typed: bool,
    opening: Option<Opening>,
    question: Option<Question>,
    may_close: bool,
    /// Stands in the status bar until the user changes something.
    message: Option<String>,
    /// Last successful write, until the user changes something.
    saved: Option<String>,
    /// Write or check error; stays visible until dismissed or a new write is tried.
    error: Option<String>,
    /// Existing file(s) waiting for confirmation in the replace dialog.
    confirm: Option<PendingWrite>,
    /// Active background make + write.
    writing: Option<ActiveWrite>,
    /// Background thread that builds bytes and writes them to disk.
    write_task: Task<Result<String, String>>,
    /// Optional one-shot barrier run inside the next write job (tests only).
    write_hold: Option<Box<dyn FnOnce() + Send>>,
    /// Where the next file dialog starts.
    folder: PathBuf,
    title: String,
}

impl Default for App {
    fn default() -> Self {
        App {
            tab: Tab::Create,
            create: Create::default(),
            inspect: Inspect::default(),
            rebuild: Rebuild::default(),
            project: None,
            output: String::new(),
            mux_typed: false,
            opening: None,
            question: None,
            may_close: false,
            message: None,
            saved: None,
            error: None,
            confirm: None,
            writing: None,
            write_task: Task::default(),
            write_hold: None,
            folder: PathBuf::new(),
            title: String::new(),
        }
    }
}

impl eframe::App for App {
    fn update(&mut self, ctx: &egui::Context, _frame: &mut eframe::Frame) {
        self.show(ctx);
    }
}

impl App {
    /// Draw one frame and act on its input.
    pub fn show(&mut self, ctx: &egui::Context) {
        // Remember whether the frame started locked so a Close requested on the exact
        // frame a write result arrives is cancelled and does not hide a failure.
        let was_locked = self.locked();
        // Work goes on in the tasks that are not shown, too.
        let reading = self.reading().is_some();
        self.create.poll();
        self.inspect.poll();
        self.rebuild.poll();
        self.poll_write();
        if reading && self.reading().is_none() {
            self.message = None;
        }
        self.poll_project();
        self.input(ctx, was_locked);
        self.window_title(ctx);
        self.bars(ctx);
        let locked = self.locked();
        ui::page(ctx, |ui| {
            ui.add_enabled_ui(!locked, |ui| {
                let tabs = [(Tab::Create, "Create"), (Tab::Inspect, "Inspect and extract"), (Tab::Rebuild, "Rebuild")];
                if ui::segmented(ui, &mut self.tab, &tabs) {
                    self.clear_transient();
                }
                ui.add_space(ui::SPACE_MD);
                if let Some(err) = self.error.clone() {
                    ui::card(ui, |ui| {
                        ui::card_header(ui, "Could not write", None, |ui| {
                            if ui::quiet_button(ui, "Dismiss").clicked() {
                                self.error = None;
                            }
                        });
                        ui::field_message(ui, ui::Tone::Danger, &err);
                    });
                }
                match self.tab {
                    Tab::Create => self.create_page(ui),
                    Tab::Inspect => self.inspect_page(ui),
                    Tab::Rebuild => self.rebuild_page(ui),
                }
            });
        });
        self.replace_dialog(ctx);
        self.project_dialog(ctx);
        self.drop_overlay(ctx);
        if self.is_busy() {
            ctx.request_repaint_after(Duration::from_millis(30));
        }
    }

    fn locked(&self) -> bool {
        self.writing.is_some() || self.confirm.is_some() || self.question.is_some() || self.opening.is_some()
    }

    pub fn is_busy(&self) -> bool {
        self.opening.is_some() || self.writing.is_some() || self.create.is_busy() || self.inspect.is_busy() || self.rebuild.is_busy()
    }

    pub fn is_writing(&self) -> bool {
        self.writing.is_some()
    }

    /// Whether a background write has finished and is waiting to be polled.
    pub fn has_write_result(&self) -> bool {
        self.write_task.has_result()
    }

    /// Hold the next background write job until `wait` returns, so tests can interact
    /// with the window deterministically while a write is in flight.
    #[doc(hidden)]
    pub fn hold_next_write(&mut self, wait: impl FnOnce() + Send + 'static) {
        self.write_hold = Some(Box::new(wait));
    }

    pub fn has_replace_dialog(&self) -> bool {
        self.confirm.is_some()
    }

    pub fn error(&self) -> Option<&str> {
        self.error.as_deref()
    }

    pub fn last_written(&self) -> Option<&str> {
        self.saved.as_deref()
    }

    fn clear_transient(&mut self) {
        self.message = None;
        self.saved = None;
    }

    fn current_sources(&self, tab: Tab) -> Vec<PathBuf> {
        let mut sources = match tab {
            Tab::Create => return self.project_sources(None),
            Tab::Inspect => self.inspect.sources(),
            Tab::Rebuild => self.rebuild.sources(),
        };
        if self.project.is_some() {
            sources.extend(self.project_sources(None));
        }
        sources
    }

    fn snapshot(&self, tab: Tab, dest: &Path) -> RequestSnapshot {
        fn slot<T: Send + Sync + 'static>(input: &crate::input::Input<T>) -> SlotSnapshot<T> {
            SlotSnapshot(input.path().map(Path::to_owned), input.ready().cloned())
        }
        match tab {
            Tab::Create => RequestSnapshot::Create {
                video: slot(self.create.video()),
                sound: slot(self.create.sound()),
                frame_rate: self.create.frame_rate.clone(),
                mux_rate: self.create.mux_rate,
                output: self.output.clone(),
            },
            Tab::Inspect => RequestSnapshot::Inspect {
                pamf: slot(self.inspect.pamf()),
                targets: self.inspect.outputs(dest),
            },
            Tab::Rebuild => RequestSnapshot::Rebuild {
                template: slot(self.rebuild.template()),
                files: self.rebuild.files().iter().map(slot).collect(),
            },
        }
    }

    fn can_write(&self) -> bool {
        if self.locked() {
            return false;
        }
        match self.tab {
            Tab::Create => self.create.is_ready(),
            Tab::Inspect => self.inspect.is_ready(),
            Tab::Rebuild => self.rebuild.is_ready(),
        }
    }

    fn not_ready_reason(&self) -> &'static str {
        if self.writing.is_some() {
            return "A write is already running.";
        }
        match self.tab {
            Tab::Create => "Choose a valid H.264 video first.",
            Tab::Inspect => "Open a PAMF and choose at least one stream.",
            Tab::Rebuild => "Open a template and choose a valid file for every stream.",
        }
    }

    /// Start writing a new PAMF from Create to `path` (or open the replace question).
    /// A file name without an extension gets `.pam` before checking.
    pub fn export_create(&mut self, path: PathBuf) {
        if self.locked() {
            return;
        }
        if !self.create.is_ready() {
            self.error = Some(self.not_ready_reason().into());
            return;
        }
        let path = export::with_default_pam(path);
        self.remember(&path);
        let targets = vec![path.clone()];
        let sources = self.current_sources(Tab::Create);
        self.request_write(Tab::Create, path, targets, sources);
    }

    /// Start extracting chosen streams from Inspect into `folder` (or open the replace question).
    pub fn export_extract(&mut self, folder: PathBuf) {
        if self.locked() {
            return;
        }
        if !self.inspect.is_ready() {
            self.error = Some(self.not_ready_reason().into());
            return;
        }
        if folder.is_dir() {
            self.folder = folder.clone();
        }
        let targets = self.inspect.outputs(&folder);
        let sources = self.current_sources(Tab::Inspect);
        self.request_write(Tab::Inspect, folder, targets, sources);
    }

    /// Start writing a rebuilt PAMF from Rebuild to `path` (or open the replace question).
    /// A file name without an extension gets `.pam` before checking.
    pub fn export_rebuild(&mut self, path: PathBuf) {
        if self.locked() {
            return;
        }
        if !self.rebuild.is_ready() {
            self.error = Some(self.not_ready_reason().into());
            return;
        }
        let path = export::with_default_pam(path);
        self.remember(&path);
        let targets = vec![path.clone()];
        let sources = self.current_sources(Tab::Rebuild);
        self.request_write(Tab::Rebuild, path, targets, sources);
    }

    fn request_write(&mut self, tab: Tab, dest: PathBuf, targets: Vec<PathBuf>, sources: Vec<PathBuf>) {
        self.clear_transient();
        self.error = None;
        let snapshot = self.snapshot(tab, &dest);
        match export::prepare(&targets, &sources) {
            Err(why) => self.error = Some(why),
            Ok(existing) if existing.is_empty() => {
                let pending = PendingWrite { tab, dest, targets, sources, existing, snapshot };
                self.begin_write(pending);
            }
            Ok(existing) => {
                self.confirm = Some(PendingWrite { tab, dest, targets, sources, existing, snapshot });
            }
        }
    }

    /// Answer the replace question: `true` re-checks and writes, `false` cancels.
    pub fn answer_replace(&mut self, replace: bool) {
        let Some(pending) = self.confirm.take() else { return };
        if !replace {
            self.message = Some("Nothing was written.".into());
            return;
        }
        self.begin_write(pending);
    }

    fn begin_write(&mut self, pending: PendingWrite) {
        self.error = None;
        // Reject if any input, setting, source path, or selected output path changed
        // while the question was open.
        if self.snapshot(pending.tab, &pending.dest) != pending.snapshot
            || self.current_sources(pending.tab) != pending.sources
        {
            self.error = Some("The inputs changed while the question was open; nothing was written.".into());
            return;
        }
        // Re-check sources/links/non-regular targets right before launching the background job.
        if let Err(why) = export::check_sources(&pending.targets, &pending.sources) {
            self.error = Some(why);
            return;
        }

        let stage = Arc::new(AtomicU8::new(STAGE_MAKING));
        let stage_bg = stage.clone();
        let sources = pending.sources;
        let replace = pending.existing;
        let targets = pending.targets.clone();
        let dest = pending.dest.clone();
        let hold = self.write_hold.take();

        match pending.tab {
            Tab::Create => {
                let Some(job) = self.create.job() else {
                    self.error = Some("The inputs are no longer ready; nothing was written.".into());
                    return;
                };
                let target = targets[0].clone();
                let project = self.project_path().map(|file| (file.to_owned(), self.output.clone()));
                self.write_task.start(move |_| {
                    if let Some(wait) = hold {
                        wait();
                    }
                    let bytes = job.run().map_err(|p| p.text)?;
                    let len = bytes.len();
                    stage_bg.store(STAGE_WRITING, Ordering::Relaxed);
                    if let Some((file, name)) = project {
                        if project_file::output_path(&file, None, &name)? == target {
                            if let Some(parent) = target.parent() {
                                std::fs::create_dir_all(parent).map_err(|e| format!("cannot create {}: {e}", parent.display()))?;
                                project_file::output_path(&file, None, &name)?;
                            }
                        }
                    }
                    export::write_checked(&[(target.clone(), bytes)], &sources, &replace)?;
                    Ok(format!("Wrote {} ({len} bytes).", file_name(&target)))
                });
            }
            Tab::Inspect => {
                let Some(job) = self.inspect.job(&dest) else {
                    self.error = Some("The streams are no longer ready; nothing was written.".into());
                    return;
                };
                let expected_targets = targets.clone();
                let folder = dest.clone();
                self.write_task.start(move |wanted| {
                    if let Some(wait) = hold {
                        wait();
                    }
                    let files = job.run(wanted)?;
                    let got_paths: Vec<&Path> = files.iter().map(|(p, _)| p.as_path()).collect();
                    let exp_paths: Vec<&Path> = expected_targets.iter().map(PathBuf::as_path).collect();
                    if got_paths != exp_paths {
                        return Err("the extracted files did not match what was confirmed; nothing was written".into());
                    }
                    let count = files.len();
                    stage_bg.store(STAGE_WRITING, Ordering::Relaxed);
                    export::write_checked(&files, &sources, &replace)?;
                    let word = if count == 1 { "stream" } else { "streams" };
                    Ok(format!("Extracted {count} {word} to {}.", folder.display()))
                });
            }
            Tab::Rebuild => {
                let Some(job) = self.rebuild.job() else {
                    self.error = Some("The rebuild inputs are no longer ready; nothing was written.".into());
                    return;
                };
                let target = targets[0].clone();
                self.write_task.start(move |wanted| {
                    if let Some(wait) = hold {
                        wait();
                    }
                    let bytes = job.run(wanted)?;
                    let len = bytes.len();
                    stage_bg.store(STAGE_WRITING, Ordering::Relaxed);
                    export::write_checked(&[(target.clone(), bytes)], &sources, &replace)?;
                    Ok(format!("Wrote {} ({len} bytes).", file_name(&target)))
                });
            }
        }
        self.writing = Some(ActiveWrite { tab: pending.tab, dest, targets, stage });
    }

    fn poll_write(&mut self) {
        if self.writing.is_none() {
            return;
        }
        match self.write_task.poll() {
            None => {
                if !self.write_task.is_running() {
                    self.writing = None;
                    self.error = Some("writing the file ended without a result".into());
                }
            }
            Some(Some(Ok(saved))) => {
                self.writing = None;
                self.error = None;
                self.saved = Some(saved);
            }
            Some(Some(Err(why))) => {
                self.writing = None;
                self.error = Some(why);
            }
            Some(None) => {
                self.writing = None;
                self.error = Some("writing the file has stopped".into());
            }
        }
    }

    fn input(&mut self, ctx: &egui::Context, was_locked: bool) {
        if ctx.input(|i| i.viewport().close_requested()) && !self.may_close {
            if was_locked || self.locked() || self.project_changed() {
                ctx.send_viewport_cmd(egui::ViewportCommand::CancelClose);
                if !was_locked && !self.locked() {
                    self.question = Some(Question::Close);
                }
                return;
            }
        }
        if self.question.is_some() || self.opening.is_some() {
            return;
        }
        if self.confirm.is_some() {
            if ctx.input_mut(|i| i.consume_key(egui::Modifiers::NONE, egui::Key::Escape)) {
                self.answer_replace(false);
            }
            return;
        }
        if self.writing.is_some() {
            return;
        }
        let dropped: Vec<PathBuf> = ctx.input(|i| i.raw.dropped_files.iter().filter_map(|f| f.path.clone()).collect());
        if !dropped.is_empty() {
            self.take(dropped);
            return;
        }
        use egui::{Key, KeyboardShortcut, Modifiers};
        if ctx.input_mut(|i| i.consume_shortcut(&KeyboardShortcut::new(Modifiers::COMMAND, Key::O))) {
            self.open_dialog();
        }
        if ctx.input_mut(|i| i.consume_shortcut(&KeyboardShortcut::new(Modifiers::COMMAND, Key::S))) {
            if self.can_write() {
                self.save_dialog();
            } else {
                self.message = Some(self.not_ready_reason().into());
            }
        }
    }

    /// Files that were dropped together, or the one named at the start, go where they
    /// fit.  Either all of them are taken, or nothing changes.
    pub fn take(&mut self, paths: Vec<PathBuf>) {
        if self.locked() {
            return;
        }
        if paths.iter().any(|p| project::is_project(p)) {
            if paths.len() == 1 {
                self.open_project(paths[0].clone());
            } else {
                self.message = Some("Drop one PAMF project by itself.".into());
            }
            return;
        }
        if let Err(why) = self.place(&paths) {
            self.saved = None;
            self.message = Some(why);
        } else if let Some(path) = paths.first() {
            self.clear_transient();
            self.remember(path);
        }
    }

    fn place(&mut self, paths: &[PathBuf]) -> Result<(), String> {
        let is = |path: &Path, names: &[&str]| path.extension().is_some_and(|e| names.iter().any(|n| e.eq_ignore_ascii_case(n)));
        let pamf = |path: &PathBuf| is(path, &["pam", "pamf"]);
        if paths.iter().any(pamf) || self.tab == Tab::Inspect {
            let [path] = paths else { return Err(ONE_PAMF.into()) };
            if self.tab == Tab::Rebuild {
                self.rebuild.open(path.clone());
            } else {
                self.tab = Tab::Inspect;
                self.inspect.open(path.clone());
            }
        } else if self.tab == Tab::Create {
            let (sounds, videos): (Vec<&PathBuf>, Vec<&PathBuf>) = paths.iter().partition(|path| is(path, &["wav", "pcm", "lpcm"]));
            if sounds.len() > 1 || videos.len() > 1 {
                return Err("Drop at most one video and one sound.".into());
            }
            videos.into_iter().for_each(|path| self.create.choose_video(path.clone()));
            sounds.into_iter().for_each(|path| self.create.choose_sound(path.clone()));
        } else {
            if self.rebuild.template().ready().is_none() {
                return Err("Open a template first, then its files.".into());
            }
            let rows = self.rebuild.missing();
            if rows.is_empty() {
                return Err("Every stream has a file already. Remove one first.".into());
            }
            if paths.len() > rows.len() {
                return Err(format!("{} files were dropped, but only {} can be taken. Nothing was changed.", paths.len(), rows.len()));
            }
            rows.into_iter().zip(paths).for_each(|(stream, path)| self.rebuild.choose(stream, path.clone()));
        }
        Ok(())
    }

    fn remember(&mut self, path: &Path) {
        if let Some(folder) = path.parent() {
            if !folder.as_os_str().is_empty() {
                self.folder = folder.to_owned();
            }
        }
    }

    fn ask_file(&mut self, name: &str, extensions: &[&str]) -> Option<PathBuf> {
        let mut dialog = rfd::FileDialog::new().add_filter(name, extensions).add_filter("All files", &["*"]);
        if self.folder.is_dir() {
            dialog = dialog.set_directory(&self.folder);
        }
        let path = dialog.pick_file()?;
        self.remember(&path);
        Some(path)
    }

    fn save_dialog(&mut self) {
        match self.tab {
            Tab::Create => {
                if self.project.is_some() {
                    self.create_project_output();
                    return;
                }
                let default_name = self
                    .create
                    .video()
                    .path()
                    .and_then(Path::file_stem)
                    .map(|s| format!("{}.pam", s.to_string_lossy()))
                    .unwrap_or_else(|| "output.pam".into());
                let mut dialog = rfd::FileDialog::new()
                    .add_filter("PAMF", &["pam", "pamf"])
                    .add_filter("All files", &["*"])
                    .set_file_name(&default_name);
                if self.folder.is_dir() {
                    dialog = dialog.set_directory(&self.folder);
                }
                if let Some(path) = dialog.save_file() {
                    self.export_create(path);
                }
            }
            Tab::Inspect => {
                let mut dialog = rfd::FileDialog::new();
                if self.folder.is_dir() {
                    dialog = dialog.set_directory(&self.folder);
                }
                if let Some(folder) = dialog.pick_folder() {
                    self.export_extract(folder);
                }
            }
            Tab::Rebuild => {
                let default_name = self
                    .rebuild
                    .template()
                    .path()
                    .and_then(Path::file_stem)
                    .map(|s| format!("{}-rebuilt.pam", s.to_string_lossy()))
                    .unwrap_or_else(|| "rebuilt.pam".into());
                let mut dialog = rfd::FileDialog::new()
                    .add_filter("PAMF", &["pam", "pamf"])
                    .add_filter("All files", &["*"])
                    .set_file_name(&default_name);
                if self.folder.is_dir() {
                    dialog = dialog.set_directory(&self.folder);
                }
                if let Some(path) = dialog.save_file() {
                    self.export_rebuild(path);
                }
            }
        }
    }

    fn open_dialog(&mut self) {
        match self.tab {
            Tab::Create => {
                if let Some(path) = self.ask_file("H.264 video or PAMF project", &["h264", "264", "avc", "pamfproj"]) {
                    self.take(vec![path]);
                }
            }
            Tab::Inspect => self.pick_pamf(Pick::Choose),
            Tab::Rebuild => self.pick_template(Pick::Choose),
        }
    }

    fn pick_video(&mut self, pick: Pick) {
        self.clear_transient();
        if pick == Pick::Remove {
            self.create.remove_video();
        } else if let Some(path) = self.ask_file("H.264 video", &["h264", "264", "avc", "H264"]) {
            self.create.choose_video(path);
        }
    }

    fn pick_sound(&mut self, pick: Pick) {
        self.clear_transient();
        if pick == Pick::Remove {
            self.create.remove_sound();
        } else if let Some(path) = self.ask_file("Sound", &["wav", "pcm", "lpcm", "WAV", "PCM"]) {
            self.create.choose_sound(path);
        }
    }

    fn pick_pamf(&mut self, pick: Pick) {
        self.clear_transient();
        if pick == Pick::Remove {
            self.inspect.close();
        } else if let Some(path) = self.ask_file("PAMF", &["pam", "pamf", "PAM"]) {
            self.inspect.open(path);
        }
    }

    fn pick_template(&mut self, pick: Pick) {
        self.clear_transient();
        if pick == Pick::Remove {
            self.rebuild.close();
        } else if let Some(path) = self.ask_file("PAMF", &["pam", "pamf", "PAM"]) {
            self.rebuild.open(path);
        }
    }

    fn pick_stream(&mut self, stream: usize, pick: Pick) {
        self.clear_transient();
        if pick == Pick::Remove {
            self.rebuild.remove(stream);
        } else if let Some(path) = self.ask_file("Stream", &["h264", "264", "m2v", "at3", "pcm", "lpcm", "ac3", "bin"]) {
            self.rebuild.choose(stream, path);
        }
    }

    /// The file that the shown task is about.
    fn document(&self) -> Option<String> {
        let path = match self.tab {
            Tab::Create => self.project_path().or_else(|| self.create.video().path()),
            Tab::Inspect => self.inspect.pamf().path(),
            Tab::Rebuild => self.rebuild.template().path(),
        };
        path.map(|path| {
            let mut name = file_name(path);
            if self.tab == Tab::Create && self.project_changed() {
                name.push_str(" (unsaved)");
            }
            name
        })
    }

    fn window_title(&mut self, ctx: &egui::Context) {
        let title = self.document().map_or(APP_NAME.to_owned(), |file| format!("{file} - {APP_NAME}"));
        if title != self.title {
            ctx.send_viewport_cmd(egui::ViewportCommand::Title(title.clone()));
            self.title = title;
        }
    }

    fn bars(&mut self, ctx: &egui::Context) {
        let document = self.document().unwrap_or_else(|| "No file open".into());
        let action = match self.tab {
            Tab::Create => "Create PAMF",
            Tab::Inspect => "Extract",
            Tab::Rebuild => "Rebuild PAMF",
        };
        let can_write = self.can_write();
        let why_not = self.not_ready_reason();
        let locked = self.locked();
        ui::app_bar(
            ctx,
            |ui| {
                ui::app_title(ui, MONOGRAM, APP_NAME, Some(RichText::new(document).small().into()));
            },
            |ui| {
                let clicked = ui
                    .add_enabled_ui(can_write, |ui| ui::primary_button(ui, action).on_disabled_hover_text(why_not).clicked())
                    .inner;
                if clicked {
                    self.save_dialog();
                }
                if ui.add_enabled(!locked, egui::Button::new("Open...")).clicked() {
                    self.open_dialog();
                }
                let settings = ui::icon_button(ui, "\u{2699}", "Settings");
                ui::popover(ui, &settings, 260.0, |ui| {
                    ui::section_label(ui, "Theme");
                    ui::theme_picker(ui);
                    ui::section_label(ui, "Shortcuts");
                    for (keys, what) in [("Ctrl+O", "Open"), ("Ctrl+S", action)] {
                        ui.horizontal(|ui| {
                            ui::kbd(ui, keys);
                            ui.label(what);
                        });
                    }
                });
            },
        );
        let (tone, text) = self.status();
        let detail = match self.tab {
            Tab::Create => format!("{} bytes per second", self.create.bytes_per_second()),
            Tab::Inspect => self.inspect.pamf().ready().map_or(String::new(), |p| format!("{} bytes", p.data.len())),
            Tab::Rebuild => self.rebuild.template().ready().map_or(String::new(), |p| format!("{} bytes", p.data.len())),
        };
        ui::status_bar(ctx, tone, &text, &detail);
    }

    /// The file of the shown task that is being read.
    fn reading(&self) -> Option<String> {
        let (create, rebuild) = (&self.create, &self.rebuild);
        let path = match self.tab {
            Tab::Create if create.video().is_reading() => create.video().path(),
            Tab::Create if create.sound().is_reading() => create.sound().path(),
            Tab::Inspect if self.inspect.pamf().is_reading() => self.inspect.pamf().path(),
            Tab::Rebuild if rebuild.template().is_reading() => rebuild.template().path(),
            Tab::Rebuild => rebuild.files().iter().find(|file| file.is_reading())?.path(),
            _ => None,
        };
        path.map(file_name)
    }

    fn status(&self) -> (ui::Tone, String) {
        use ui::Tone::{Danger, Neutral, Success, Warning};
        if let Some(err) = &self.error {
            return (Danger, err.clone());
        }
        if let Some(active) = &self.writing {
            let writing = active.stage.load(Ordering::Relaxed) == STAGE_WRITING;
            let text = match (active.tab, writing) {
                (Tab::Create, false) => format!("Making {}...", file_name(&active.targets[0])),
                (Tab::Inspect, false) => format!("Extracting to {}...", active.dest.display()),
                (Tab::Rebuild, false) => format!("Rebuilding {}...", file_name(&active.targets[0])),
                (Tab::Inspect, true) => format!("Writing to {}...", active.dest.display()),
                (_, true) => format!("Writing {}...", file_name(&active.targets[0])),
            };
            return (Neutral, text);
        }
        if self.opening.is_some() {
            return (Neutral, "Reading project inputs...".into());
        }
        if let Some(message) = &self.message {
            return (Warning, message.clone());
        }
        if let Some(saved) = &self.saved {
            return (Success, saved.clone());
        }
        if let Some(name) = self.reading() {
            return (Neutral, format!("Reading {name}..."));
        }
        let problem = match self.tab {
            Tab::Create => self.create.problems().into_iter().next().map(|p| p.text),
            Tab::Inspect => self.inspect.pamf().refusal().map(String::from),
            Tab::Rebuild => self.rebuild.problems().into_iter().next().map(|p| p.text),
        };
        if let Some(problem) = problem {
            return (Danger, problem);
        }
        match self.tab {
            Tab::Create if self.create.is_ready() => (Success, "The inputs can be used.".into()),
            Tab::Create => (Neutral, "Choose or drop an H.264 file.".into()),
            Tab::Inspect => match self.inspect.pamf().ready() {
                Some(pamf) => (Success, format!("{} streams, all packs read.", pamf.streams.len())),
                None => (Neutral, "Open or drop a PAMF.".into()),
            },
            Tab::Rebuild if self.rebuild.is_ready() => (Success, "Every file has the size that the template needs.".into()),
            Tab::Rebuild => match self.rebuild.missing().len() {
                0 => (Neutral, "Open or drop a PAMF as the template.".into()),
                1 => (Neutral, "One stream needs a file.".into()),
                n => (Neutral, format!("{n} streams need a file.")),
            },
        }
    }

    fn replace_dialog(&mut self, ctx: &egui::Context) {
        let Some(pending) = &self.confirm else { return };
        let title = if pending.existing.len() == 1 {
            "Replace existing file?".to_string()
        } else {
            format!("Replace {} existing files?", pending.existing.len())
        };
        let paths: Vec<PathBuf> = pending.existing.iter().map(|e| e.path.clone()).collect();
        let answer = ui::modal(ctx, "replace", &title, Some("The old content is lost."), |ui| {
            egui::ScrollArea::vertical()
                .id_salt("replace_files")
                .max_height(200.0)
                .show(ui, |ui| {
                    for path in &paths {
                        ui.label(RichText::new(file_name(path)).monospace());
                        ui.add(
                            egui::Label::new(
                                RichText::new(path.display().to_string()).small().color(ui::Palette::of(ui).text_muted),
                            )
                            .wrap(),
                        );
                    }
                });
            let mut choice = None;
            ui::dialog_buttons(ui, |ui| {
                if ui::danger_button(ui, "Replace").clicked() {
                    choice = Some(true);
                }
                if ui.button("Cancel").clicked() {
                    choice = Some(false);
                }
            });
            choice
        });
        if let Some(replace) = answer {
            self.answer_replace(replace);
        }
    }

    fn create_page(&mut self, ui: &mut egui::Ui) {
        self.project_controls(ui);
        ui.add_space(ui::SPACE_SM);
        let problems = self.create.problems();
        let show_problems = |ui: &mut egui::Ui, place: Place| {
            for problem in problems.iter().filter(|p| p.place == place) {
                ui::field_message(ui, ui::Tone::Danger, &problem.text);
            }
        };
        let (mut video, mut sound) = (None, None);
        ui::card(ui, |ui| {
            ui::card_header(ui, "Video", Some("H.264, Main or High profile, progressive, 4:2:0."), |_| {});
            let input = self.create.video();
            video = file_row(ui, input.path(), input.is_reading());
            show_problems(ui, Place::Video);
            if let Some(video) = input.ready() {
                facts(ui, &video.shown_facts());
            }
        });
        ui::card(ui, |ui| {
            ui::card_header(ui, "Sound", Some("Not needed. 48000 Hz, 16 bit, stereo: a WAV file, or raw LPCM with the high byte first."), |_| {});
            let input = self.create.sound();
            sound = file_row(ui, input.path(), input.is_reading());
            show_problems(ui, Place::Sound);
            if let Some(sound) = input.ready() {
                facts(ui, &crate::sound::facts(sound));
            }
        });
        if let Some(pick) = video {
            self.pick_video(pick);
        }
        if let Some(pick) = sound {
            self.pick_sound(pick);
        }
        ui::card(ui, |ui| {
            ui::card_header(ui, "Settings", None, |_| {});
            let mut rate = self.create.frame_rate.clone();
            ui.horizontal(|ui| {
                label(ui, "Pictures per second");
                let text = rate.as_deref().unwrap_or("From the video");
                egui::ComboBox::from_id_salt("frame rate").selected_text(text).show_ui(ui, |ui| {
                    ui.selectable_value(&mut rate, None, "From the video");
                    for choice in FRAME_RATES {
                        ui.selectable_value(&mut rate, Some(choice.name().to_owned()), choice.name());
                    }
                });
            });
            if rate != self.create.frame_rate {
                self.clear_transient();
                self.create.frame_rate = rate;
            }
            show_problems(ui, Place::FrameRate);
            let mut mux = self.create.mux_rate();
            ui.horizontal_wrapped(|ui| {
                label(ui, "Mux rate");
                // The widget calls its setter for accepted edits, including the same
                // number. Only a typed default is explicit. Escape cancels the edit.
                let mut accepted = false;
                let value = egui::DragValue::from_get_set(|next| {
                    if let Some(rate) = next {
                        accepted = true;
                        mux = rate as u32;
                    }
                    f64::from(mux)
                });
                let edit = ui.add(value.range(1..=MAX_MUX_RATE).max_decimals(0)
                    .clamp_existing_to_range(false).speed(100.0).update_while_editing(false));
                if edit.gained_focus() {
                    self.mux_typed = false;
                }
                if edit.has_focus() && ui.input(|i| i.events.iter().any(|e|
                    matches!(e, egui::Event::Text(_) | egui::Event::Paste(_))))
                {
                    self.mux_typed = true;
                }
                let explicit = accepted && self.mux_typed;
                if !edit.has_focus() {
                    self.mux_typed = false;
                }
                if explicit || mux != self.create.mux_rate() {
                    self.clear_transient();
                    self.create.set_mux_rate(mux);
                }
                if ui.add_enabled(self.create.mux_rate.is_some(), egui::Button::new("Use default")).clicked() {
                    self.clear_transient();
                    self.create.use_default_mux_rate();
                }
                ui.label(format!("{} bytes per second", self.create.bytes_per_second()));
            });
            show_problems(ui, Place::MuxRate);
            ui::field_message(ui, ui::Tone::Neutral, RATE_NOTE);
        });
        ui::card(ui, |ui| {
            ui::card_header(ui, "Export", Some("Writes a new PAMF with the bytes of pamftool create."), |_| {});
            notes(ui, &[NOT_PLAYED]);
        });
    }

    fn inspect_page(&mut self, ui: &mut egui::Ui) {
        let mut pick = None;
        ui::card(ui, |ui| {
            ui::card_header(ui, "PAMF", None, |_| {});
            let input = self.inspect.pamf();
            pick = file_row(ui, input.path(), input.is_reading());
            if let Some(why) = input.refusal() {
                ui::field_message(ui, ui::Tone::Danger, why);
            }
            if let Some(pamf) = input.ready() {
                facts(ui, &pamf.facts);
            }
        });
        if let Some(pamf) = self.inspect.pamf().ready().cloned() {
            for (i, stream) in pamf.streams.iter().enumerate() {
                ui::card(ui, |ui| self.stream_card(ui, i, stream));
            }
            ui::card(ui, |ui| {
                ui::card_header(ui, "Extract", Some("Each stream keeps its number, also when others are left out."), |_| {});
                let names = self.inspect.outputs(Path::new(""));
                if names.is_empty() {
                    ui.label("No stream is chosen.");
                }
                for name in names {
                    ui.label(RichText::new(file_name(&name)).monospace());
                }
                notes(ui, &[CHECKED_WITH]);
            });
        }
        if let Some(pick) = pick {
            self.pick_pamf(pick);
        }
    }

    fn stream_card(&mut self, ui: &mut egui::Ui, index: usize, stream: &StreamInfo) {
        let mut on = self.inspect.is_chosen(index);
        ui.horizontal(|ui| {
            ui.checkbox(&mut on, RichText::new(&stream.file_name).strong());
            ui::badge(ui, stream.kind, ui::Tone::Neutral);
            ui.label(format!("{} bytes", stream.size));
        });
        if on != self.inspect.is_chosen(index) {
            self.clear_transient();
            self.inspect.choose(index, on);
        }
        facts(ui, &stream.facts);
        if !stream.entries.is_empty() {
            let title = format!("Entry points ({})", stream.entries.len());
            egui::CollapsingHeader::new(title).id_salt(("entries", index)).show(ui, |ui| entries(ui, index, &stream.entries));
        }
    }

    fn rebuild_page(&mut self, ui: &mut egui::Ui) {
        let problems = self.rebuild.problems();
        let show_problems = |ui: &mut egui::Ui, stream: Option<usize>| {
            for problem in problems.iter().filter(|p| p.stream == stream) {
                ui::field_message(ui, ui::Tone::Danger, &problem.text);
            }
        };
        let mut template = None;
        ui::card(ui, |ui| {
            let subtitle = "The new file gets the times, the packs and the entry points of this PAMF. Only the streams are replaced.";
            ui::card_header(ui, "Template", Some(subtitle), |_| {});
            let input = self.rebuild.template();
            template = file_row(ui, input.path(), input.is_reading());
            show_problems(ui, None);
        });
        if let Some(pamf) = self.rebuild.template().ready().cloned() {
            let (mut picked, mut swap) = (None, None);
            ui::card(ui, |ui| {
                ui::card_header(ui, "Streams", Some("The streams of the template keep their places. Up and Down move only the files."), |_| {});
                let last = pamf.streams.len().saturating_sub(1);
                for (i, (stream, file)) in pamf.streams.iter().zip(self.rebuild.files()).enumerate() {
                    if i > 0 {
                        ui::divider(ui);
                    }
                    ui.horizontal(|ui| {
                        ui.label(RichText::new(&stream.file_name).strong());
                        ui::badge(ui, stream.kind, ui::Tone::Neutral);
                        ui.label(format!("needs {} bytes", stream.size));
                        if let Some(file) = file.ready() {
                            ui.label(format!("has {} bytes", file.data.len()));
                        }
                    });
                    ui.horizontal(|ui| {
                        if ui.add_enabled(i > 0, egui::Button::new("Up")).clicked() {
                            swap = Some((i, i - 1));
                        }
                        if ui.add_enabled(i < last, egui::Button::new("Down")).clicked() {
                            swap = Some((i, i + 1));
                        }
                        if let Some(pick) = file_row(ui, file.path(), file.is_reading()) {
                            picked = Some((i, pick));
                        }
                    });
                    show_problems(ui, Some(i));
                }
            });
            if let Some((a, b)) = swap {
                self.clear_transient();
                self.rebuild.swap(a, b);
            }
            if let Some((stream, pick)) = picked {
                self.pick_stream(stream, pick);
            }
            ui::card(ui, |ui| {
                ui::card_header(ui, "Export", Some("Writes a rebuilt PAMF with the bytes of pamftool mux --like."), |_| {});
                notes(ui, &[SAME_SIZE_NOTE, NO_MARK, CHECKED_WITH]);
            });
        }
        if let Some(pick) = template {
            self.pick_template(pick);
        }
    }

    fn drop_overlay(&self, ctx: &egui::Context) {
        if self.locked() || ctx.input(|i| i.raw.hovered_files.is_empty()) {
            return;
        }
        let text = match self.tab {
            Tab::Create => "Drop a video or a sound",
            Tab::Inspect => "Drop to open this PAMF",
            Tab::Rebuild => "Drop a template or its files",
        };
        let p = ui::Palette::of_ctx(ctx);
        let screen = ctx.screen_rect();
        let painter = ctx.layer_painter(egui::LayerId::new(egui::Order::Foreground, egui::Id::new("drop_overlay")));
        painter.rect_filled(screen, egui::Rounding::ZERO, egui::Color32::from_black_alpha(170));
        painter.rect_stroke(screen.shrink(16.0), egui::Rounding::same(ui::RADIUS_LG), ui::stroke(2.0, p.accent));
        painter.text(screen.center(), egui::Align2::CENTER_CENTER, text, egui::FontId::proportional(20.0), egui::Color32::WHITE);
    }
}

fn file_name(path: &Path) -> String {
    path.file_name().unwrap_or(path.as_os_str()).to_string_lossy().into_owned()
}

/// The name of a chosen file, with the buttons to change it.  While it is read the
/// user can end that.
fn file_row(ui: &mut egui::Ui, path: Option<&Path>, reading: bool) -> Option<Pick> {
    let mut pick = None;
    ui.horizontal(|ui| {
        if ui.button("Choose...").clicked() {
            pick = Some(Pick::Choose);
        }
        if path.is_some() && ui.button(if reading { "Cancel" } else { "Remove" }).clicked() {
            pick = Some(Pick::Remove);
        }
        if reading {
            ui.spinner();
        }
        match path {
            Some(path) => ui.add(egui::Label::new(RichText::new(file_name(path)).monospace()).truncate()).on_hover_text(path.display().to_string()),
            None => ui.label(RichText::new("No file").color(ui::Palette::of(ui).text_muted)),
        };
    });
    pick
}

/// The left column of a row.
fn label(ui: &mut egui::Ui, text: &str) {
    let size = egui::vec2(190.0, ui.spacing().interact_size.y);
    ui.allocate_ui_with_layout(size, egui::Layout::left_to_right(egui::Align::Center), |ui| {
        ui.set_min_width(size.x);
        ui.label(RichText::new(text).color(ui::Palette::of(ui).text_muted));
    });
}

fn facts(ui: &mut egui::Ui, facts: &[Fact]) {
    ui.add_space(ui::SPACE_SM);
    ui.scope(|ui| {
        // Many short rows: lower than those with buttons.
        ui.spacing_mut().item_spacing.y = 2.0;
        ui.spacing_mut().interact_size.y = 22.0;
        for fact in facts {
            ui.horizontal(|ui| {
                label(ui, fact.label);
                if !fact.known {
                    let mark = RichText::new("not known").small().color(ui::Palette::of(ui).warning);
                    ui.label(mark).on_hover_text("What this value means is not known. It is shown as it is in the file.");
                }
                ui.add(egui::Label::new(&fact.value).truncate()).on_hover_text(&fact.value);
            });
        }
    });
}

/// Only the visible rows are drawn: a long film has thousands.
fn entries(ui: &mut egui::Ui, index: usize, entries: &[Entry]) {
    let height = ui.text_style_height(&egui::TextStyle::Monospace);
    egui::ScrollArea::vertical().id_salt(("rows", index)).max_height(180.0).show_rows(ui, height, entries.len(), |ui, rows| {
        for i in rows {
            let entry = entries[i];
            ui.label(RichText::new(format!("{i:>5}  {:>10.3} s  at byte {}", entry.time, entry.position)).monospace());
        }
    });
}

fn notes(ui: &mut egui::Ui, texts: &[&str]) {
    for text in texts {
        ui::field_message(ui, ui::Tone::Neutral, text);
    }
}
