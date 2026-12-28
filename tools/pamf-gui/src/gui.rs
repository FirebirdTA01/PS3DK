//! The window: draws the three tasks and passes clicks on.

use std::path::{Path, PathBuf};
use std::time::Duration;

use eframe::egui::{self, RichText};
use pamftool::{FrameRate, FRAME_RATES, MAX_MUX_RATE};
use ps3dk_ui as ui;

use crate::create::{Create, Place};
use crate::inspect::{Entry, Fact, Inspect, StreamInfo};
use crate::rebuild::{Rebuild, SAME_SIZE_NOTE};

const APP_NAME: &str = "PAMF Video";
const MONOGRAM: &str = "PM";

/// Why the main button is grey.
pub const NOT_WRITTEN: &str = "This version cannot write files yet.";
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
    /// Stands in the status bar until the user changes something.
    message: Option<String>,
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
            message: None,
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
        // Work goes on in the tasks that are not shown, too.
        let reading = self.reading().is_some();
        self.create.poll();
        self.inspect.poll();
        self.rebuild.poll();
        if reading && self.reading().is_none() {
            self.message = None;
        }
        self.input(ctx);
        self.window_title(ctx);
        self.bars(ctx);
        ui::page(ctx, |ui| {
            let tabs = [(Tab::Create, "Create"), (Tab::Inspect, "Inspect and extract"), (Tab::Rebuild, "Rebuild")];
            if ui::segmented(ui, &mut self.tab, &tabs) {
                self.message = None;
            }
            ui.add_space(ui::SPACE_MD);
            match self.tab {
                Tab::Create => self.create_page(ui),
                Tab::Inspect => self.inspect_page(ui),
                Tab::Rebuild => self.rebuild_page(ui),
            }
        });
        self.drop_overlay(ctx);
        if self.is_busy() {
            ctx.request_repaint_after(Duration::from_millis(30));
        }
    }

    pub fn is_busy(&self) -> bool {
        self.create.is_busy() || self.inspect.is_busy() || self.rebuild.is_busy()
    }

    fn input(&mut self, ctx: &egui::Context) {
        let dropped: Vec<PathBuf> = ctx.input(|i| i.raw.dropped_files.iter().filter_map(|f| f.path.clone()).collect());
        if !dropped.is_empty() {
            self.take(dropped);
        }
        use egui::{Key, KeyboardShortcut, Modifiers};
        if ctx.input_mut(|i| i.consume_shortcut(&KeyboardShortcut::new(Modifiers::COMMAND, Key::O))) {
            self.open_dialog();
        }
        if ctx.input_mut(|i| i.consume_shortcut(&KeyboardShortcut::new(Modifiers::COMMAND, Key::S))) {
            self.message = Some(NOT_WRITTEN.into());
        }
    }

    /// Files that were dropped together, or the one named at the start, go where they
    /// fit.  Either all of them are taken, or nothing changes.
    pub fn take(&mut self, paths: Vec<PathBuf>) {
        if let Err(why) = self.place(&paths) {
            self.message = Some(why);
        } else if let Some(path) = paths.first() {
            self.message = None;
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
            self.folder = folder.to_owned();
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

    fn open_dialog(&mut self) {
        match self.tab {
            Tab::Create => self.pick_video(Pick::Choose),
            Tab::Inspect => self.pick_pamf(Pick::Choose),
            Tab::Rebuild => self.pick_template(Pick::Choose),
        }
    }

    fn pick_video(&mut self, pick: Pick) {
        self.message = None;
        if pick == Pick::Remove {
            self.create.remove_video();
        } else if let Some(path) = self.ask_file("H.264 video", &["h264", "264", "avc", "H264"]) {
            self.create.choose_video(path);
        }
    }

    fn pick_sound(&mut self, pick: Pick) {
        self.message = None;
        if pick == Pick::Remove {
            self.create.remove_sound();
        } else if let Some(path) = self.ask_file("Sound", &["wav", "pcm", "lpcm", "WAV", "PCM"]) {
            self.create.choose_sound(path);
        }
    }

    fn pick_pamf(&mut self, pick: Pick) {
        self.message = None;
        if pick == Pick::Remove {
            self.inspect.close();
        } else if let Some(path) = self.ask_file("PAMF", &["pam", "pamf", "PAM"]) {
            self.inspect.open(path);
        }
    }

    fn pick_template(&mut self, pick: Pick) {
        self.message = None;
        if pick == Pick::Remove {
            self.rebuild.close();
        } else if let Some(path) = self.ask_file("PAMF", &["pam", "pamf", "PAM"]) {
            self.rebuild.open(path);
        }
    }

    fn pick_stream(&mut self, stream: usize, pick: Pick) {
        self.message = None;
        if pick == Pick::Remove {
            self.rebuild.remove(stream);
        } else if let Some(path) = self.ask_file("Stream", &["h264", "264", "m2v", "at3", "pcm", "lpcm", "ac3", "bin"]) {
            self.rebuild.choose(stream, path);
        }
    }

    /// The file that the shown task is about.
    fn document(&self) -> Option<String> {
        let path = match self.tab {
            Tab::Create => self.create.video().path(),
            Tab::Inspect => self.inspect.pamf().path(),
            Tab::Rebuild => self.rebuild.template().path(),
        };
        path.map(file_name)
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
        ui::app_bar(
            ctx,
            |ui| {
                ui::app_title(ui, MONOGRAM, APP_NAME, Some(RichText::new(document).small().into()));
            },
            |ui| {
                ui.add_enabled_ui(false, |ui| ui::primary_button(ui, action).on_disabled_hover_text(NOT_WRITTEN));
                if ui.button("Open...").clicked() {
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
        if let Some(message) = &self.message {
            return (Warning, message.clone());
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

    fn create_page(&mut self, ui: &mut egui::Ui) {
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
                facts(ui, &sound.facts());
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
            let name = |rate: Option<FrameRate>| rate.map_or("From the video", FrameRate::name);
            let mut rate = self.create.frame_rate();
            ui.horizontal(|ui| {
                label(ui, "Pictures per second");
                egui::ComboBox::from_id_salt("frame rate").selected_text(name(rate)).show_ui(ui, |ui| {
                    for choice in std::iter::once(None).chain(FRAME_RATES.map(Some)) {
                        ui.selectable_value(&mut rate, choice, name(choice));
                    }
                });
            });
            if rate != self.create.frame_rate() {
                self.message = None;
                self.create.set_frame_rate(rate);
            }
            show_problems(ui, Place::FrameRate);
            let mut mux = self.create.mux_rate();
            ui.horizontal(|ui| {
                label(ui, "Mux rate");
                ui.add(egui::DragValue::new(&mut mux).range(1..=MAX_MUX_RATE).speed(100.0).update_while_editing(false));
                ui.label(format!("{} bytes per second", self.create.bytes_per_second()));
            });
            if mux != self.create.mux_rate() {
                self.message = None;
                self.create.set_mux_rate(mux);
            }
            show_problems(ui, Place::MuxRate);
            ui::field_message(ui, ui::Tone::Neutral, RATE_NOTE);
        });
        ui::card(ui, |ui| {
            ui::card_header(ui, "Export", None, |_| {});
            notes(ui, &[NOT_WRITTEN, NOT_PLAYED]);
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
                notes(ui, &[NOT_WRITTEN, CHECKED_WITH]);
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
            self.message = None;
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
                self.message = None;
                self.rebuild.swap(a, b);
            }
            if let Some((stream, pick)) = picked {
                self.pick_stream(stream, pick);
            }
            ui::card(ui, |ui| {
                ui::card_header(ui, "Export", None, |_| {});
                notes(ui, &[NOT_WRITTEN, SAME_SIZE_NOTE, NO_MARK, CHECKED_WITH]);
            });
        }
        if let Some(pick) = template {
            self.pick_template(pick);
        }
    }

    fn drop_overlay(&self, ctx: &egui::Context) {
        if ctx.input(|i| i.raw.hovered_files.is_empty()) {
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
