//! The window: draws the model and passes clicks on.

use std::ops::Range;
use std::path::{Path, PathBuf};
use std::time::Duration;

use eframe::egui::{self, RichText};
use ps3dk_ui as ui;
use ps3dk_ui::wave::{snap, Marks, Peaks, WaveView};
use sound_edit::Effect;

use crate::audio::Device;
use crate::export::{existing, exists, Existing};
use crate::model::{Format, Level, Mode, Model};
use crate::sound::{check_name, LoopError, LoopField, Sound};

const APP_NAME: &str = "VAG Sound";

/// Open the window, with `file` in it when there is one.
pub fn run(file: Option<PathBuf>) -> Result<(), String> {
    let mut model = Model::new(Box::new(Device));
    if let Some(file) = file {
        model.open(&file);
    }
    let options = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_title(APP_NAME)
            .with_app_id("ps3dk-vag-gui")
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
            Ok(Box::new(App::new(model)))
        }),
    )
    .map_err(|e| e.to_string())
}

struct Wave {
    /// The number of the opened file; an edit of the same file keeps the view.
    opened: u64,
    peaks: Peaks,
    view: WaveView,
}

/// What waits until the user has said that unsaved changes can go.
enum Ask {
    Open(PathBuf),
    Close,
}

/// The window's content.
pub struct App {
    pub model: Model,
    /// The waveform of the open sound and the part of it that is visible.
    wave: Option<Wave>,
    title: String,
    ask: Option<Ask>,
    replace_project: Option<(Existing, bool)>,
    /// The user has said that the window can close.
    may_close: bool,
}

impl eframe::App for App {
    fn update(&mut self, ctx: &egui::Context, _frame: &mut eframe::Frame) {
        self.show(ctx);
    }
}

impl App {
    pub fn new(model: Model) -> App {
        App { model, wave: None, title: String::new(), ask: None, replace_project: None, may_close: false }
    }

    /// The visible part of the waveform, in samples.
    pub fn shown(&self) -> Option<Range<f64>> {
        self.wave.as_ref().map(|wave| wave.view.shown())
    }

    /// Draw one frame and act on its input.
    pub fn show(&mut self, ctx: &egui::Context) {
        self.model.poll();
        self.input(ctx);
        self.window_title(ctx);
        self.bars(ctx);
        ui::page(ctx, |ui| {
            self.export_errors(ui);
            if self.model.sound.is_none() {
                self.welcome(ui);
                return;
            }
            // Other fields for each file: what is typed in one, and what Esc puts back,
            // must not reach the next file.
            ui.push_id(self.model.opened, |ui| {
                self.sound_card(ui);
                self.edit_card(ui);
                self.effects_card(ui);
                self.loop_card(ui);
                self.preview_card(ui);
                self.export_card(ui);
            });
        });
        // One question at a time.
        if self.ask.is_some() {
            self.unsaved_dialog(ctx);
        } else if self.replace_project.is_some() {
            self.project_dialog(ctx);
        } else {
            self.replace_dialog(ctx);
        }
        drop_overlay(ctx);
        if self.model.is_busy() || self.model.playing().is_some() {
            ctx.request_repaint_after(Duration::from_millis(30));
        }
    }

    fn input(&mut self, ctx: &egui::Context) {
        // Before anything else: the window also closes while a question is open.
        if ctx.input(|i| i.viewport().close_requested()) && !self.may_close {
            let lost = self.model.unsaved().is_some();
            if lost {
                self.ask = Some(Ask::Close);
            }
            if lost || self.model.confirm.is_some() || self.replace_project.is_some() {
                ctx.send_viewport_cmd(egui::ViewportCommand::CancelClose);
            }
        }
        if self.model.confirm.is_some() || self.ask.is_some() || self.replace_project.is_some() {
            return;
        }
        if let Some(path) = ctx.input(|i| i.raw.dropped_files.iter().find_map(|f| f.path.clone())) {
            self.open(path);
            // The question is about the sound as it is now; no key may change it.
            if self.ask.is_some() {
                return;
            }
        }
        use egui::{Key, KeyboardShortcut, Modifiers};
        if ctx.input_mut(|i| i.consume_shortcut(&KeyboardShortcut::new(Modifiers::COMMAND, Key::O))) {
            self.open_dialog();
            if self.ask.is_some() {
                return;
            }
        }
        if ctx.input_mut(|i| i.consume_shortcut(&KeyboardShortcut::new(Modifiers::COMMAND, Key::S))) {
            self.model.export();
        }
        // These belong to a field while the user types in it.
        if ctx.wants_keyboard_input() {
            return;
        }
        self.edit_keys(ctx);
        let Some(Wave { view, .. }) = &mut self.wave else { return };
        // Not from the picture: a file that was dropped now is not drawn yet.
        let len = self.model.sound.as_ref().map_or(0, Sound::len);
        let pressed = |modifiers, key| ctx.input_mut(|i| i.consume_shortcut(&KeyboardShortcut::new(modifiers, key)));
        if pressed(Modifiers::COMMAND, Key::A) {
            self.model.select_all();
        }
        if pressed(Modifiers::COMMAND, Key::Num1) {
            view.zoom_at(2.0, &self.model.selection);
        }
        if pressed(Modifiers::COMMAND, Key::Num3) {
            view.zoom_at(0.5, &self.model.selection);
        }
        if pressed(Modifiers::COMMAND, Key::E) && !self.model.selection.is_empty() {
            view.show_range(&self.model.selection);
        }
        if pressed(Modifiers::COMMAND, Key::F) {
            view.show_all();
        }
        if pressed(Modifiers::NONE, Key::Home) {
            self.model.selection = 0..0;
            view.reveal(0);
        }
        if pressed(Modifiers::NONE, Key::End) {
            self.model.selection = len..len;
            view.reveal(len);
        }
        if pressed(Modifiers::NONE, Key::Space) {
            self.model.play_or_stop();
        }
    }

    fn edit_keys(&mut self, ctx: &egui::Context) {
        use egui::{Event, Key, KeyboardShortcut, Modifiers};
        if self.model.sound.is_none() {
            return;
        }
        // Ctrl+X, C and V arrive as events of their own.
        let (mut cut, mut copy, mut paste) = (false, false, false);
        ctx.input(|i| {
            for event in &i.events {
                match event {
                    Event::Cut => cut = true,
                    Event::Copy => copy = true,
                    Event::Paste(_) => paste = true,
                    _ => {}
                }
            }
        });
        if cut {
            self.cut(ctx);
        } else if copy && !self.model.selection.is_empty() {
            // Without a selection the key can be meant for a marked message.
            self.copy(ctx);
        } else if paste {
            self.model.paste();
        }
        let pressed = |modifiers, key| ctx.input_mut(|i| i.consume_shortcut(&KeyboardShortcut::new(modifiers, key)));
        if pressed(Modifiers::NONE, Key::Delete) || pressed(Modifiers::NONE, Key::Backspace) {
            self.model.delete();
        }
        if pressed(Modifiers::COMMAND, Key::T) {
            self.model.trim();
        }
        // The longer one first, because the shorter one matches it too.
        if pressed(Modifiers::COMMAND | Modifiers::SHIFT, Key::Z) || pressed(Modifiers::COMMAND, Key::Y) {
            self.model.redo();
        }
        if pressed(Modifiers::COMMAND, Key::Z) {
            self.model.undo();
        }
    }

    /// Ctrl+V arrives only when the clipboard of the system holds a text, so
    /// one goes there with the samples.
    fn announce(&self, ctx: &egui::Context) {
        ctx.copy_text(self.model.status.1.clone());
    }

    fn copy(&mut self, ctx: &egui::Context) {
        if self.model.copy() {
            self.announce(ctx);
        }
    }

    fn cut(&mut self, ctx: &egui::Context) {
        if self.model.cut() {
            self.announce(ctx);
        }
    }

    fn edit_row(&mut self, ui: &mut egui::Ui) {
        let ctx = ui.ctx().clone();
        let selected = !self.model.selection.is_empty();
        ui.horizontal_wrapped(|ui| {
            ui.add_enabled_ui(!self.model.is_working(), |ui| {
                let button = |ui: &mut egui::Ui, on: bool, label: &str, keys: &str| {
                    ui.add_enabled(on, egui::Button::new(label)).on_hover_text(keys).clicked()
                };
                ui::section_label(ui, "Edit");
                if button(ui, selected, "Cut", "Ctrl+X") {
                    self.cut(&ctx);
                }
                if button(ui, selected, "Copy", "Ctrl+C") {
                    self.copy(&ctx);
                }
                if button(ui, self.model.has_clip(), "Paste", "Ctrl+V. In the place of the selection, or at the cursor") {
                    self.model.paste();
                }
                if button(ui, selected, "Delete", "Del") {
                    self.model.delete();
                }
                if button(ui, selected, "Trim", "Ctrl+T. Keep only the selection") {
                    self.model.trim();
                }
                ui.add_space(ui::SPACE_LG);
                let name = |what: Option<&str>, keys: &str| what.map_or(keys.to_owned(), |what| format!("{what} ({keys})"));
                let undo = self.model.undo_name();
                if button(ui, undo.is_some(), "Undo", &name(undo, "Ctrl+Z")) {
                    self.model.undo();
                }
                let redo = self.model.redo_name();
                if button(ui, redo.is_some(), "Redo", &name(redo, "Ctrl+Y")) {
                    self.model.redo();
                }
                ui.add_space(ui::SPACE_LG);
                if button(ui, true, "Insert silence", "In the place of the selection, or at the cursor") {
                    self.model.insert_silence();
                }
                let most = sound_edit::MAX_LEN;
                let (step, mut count) = (self.model.step(), self.model.silence_len());
                let field = egui::DragValue::new(&mut count).range(step..=most).speed(step as f64);
                if ui.add(field.update_while_editing(false).suffix(" samples")).changed() {
                    self.model.silence = count;
                }
            });
        });
    }

    fn open_dialog(&mut self) {
        let mut dialog = rfd::FileDialog::new()
            .add_filter("Sounds and projects", &["wav", "aiff", "aif", "aifc", "vag", "vagproj", "WAV", "AIFF", "AIF", "AIFC", "VAG", "VAGPROJ"])
            .add_filter("All files", &["*"]);
        if self.model.folder.is_dir() {
            dialog = dialog.set_directory(&self.model.folder);
        }
        if let Some(path) = dialog.pick_file() {
            self.open(path);
        }
    }

    /// Open a file, or ask first when changes would be lost.
    fn open(&mut self, path: PathBuf) {
        // While it works the model refuses, so there is nothing to ask.
        if self.model.unsaved().is_some() && !self.model.is_working() {
            self.ask = Some(Ask::Open(path));
        } else {
            self.model.open(&path);
        }
    }

    fn file_name(&self) -> Option<String> {
        let path = self.model.project_path().unwrap_or(&self.model.sound.as_ref()?.path);
        Some(path.file_name().unwrap_or_default().to_string_lossy().into_owned())
    }

    fn window_title(&mut self, ctx: &egui::Context) {
        let edited = if self.model.project_changed() { " (unsaved)" } else if self.model.is_edited() { " (edited)" } else { "" };
        let title = self.file_name().map_or(APP_NAME.to_owned(), |f| format!("{f}{edited} - {APP_NAME}"));
        if title != self.title {
            ctx.send_viewport_cmd(egui::ViewportCommand::Title(title.clone()));
            self.title = title;
        }
    }

    fn bars(&mut self, ctx: &egui::Context) {
        let mut document = self.file_name().unwrap_or_else(|| "No file open".into());
        if self.model.project_changed() {
            document += " (unsaved)";
        } else if self.model.is_edited() {
            document += " (edited)";
        }
        ui::app_bar(
            ctx,
            |ui| {
                ui::app_title(ui, "VG", APP_NAME, Some(RichText::new(document).small().into()));
            },
            |ui| {
                if self.model.sound.is_some() {
                    let blocked = self.model.export_blocked();
                    let button = ui.add_enabled_ui(blocked.is_none(), |ui| ui::primary_button(ui, "Export")).inner;
                    match blocked {
                        Some(why) => drop(button.on_disabled_hover_text(format!("Not possible now: {why}"))),
                        None if button.clicked() => self.model.export(),
                        None => {}
                    }
                    if ui.button("Save project").clicked() {
                        self.save_as(false);
                    }
                }
                if ui.button("Open...").clicked() {
                    self.open_dialog();
                }
                let settings = ui::icon_button(ui, "\u{2699}", "Settings");
                ui::popover(ui, &settings, 260.0, |ui| {
                    ui::section_label(ui, "Theme");
                    ui::theme_picker(ui);
                    ui::section_label(ui, "Shortcuts");
                    for (keys, what) in [
                        ("Ctrl+O", "Open"),
                        ("Ctrl+S", "Export"),
                        ("Space", "Play or stop"),
                        ("Ctrl+X, C, V", "Cut, copy, paste"),
                        ("Del", "Delete"),
                        ("Ctrl+T", "Trim"),
                        ("Ctrl+Z, Ctrl+Y", "Undo, redo"),
                        ("Ctrl+A", "Select all"),
                        ("Home, End", "Cursor to the start or end"),
                        ("Ctrl+1, Ctrl+3", "Zoom in, out"),
                        ("Ctrl+E", "Zoom to the selection"),
                        ("Ctrl+F", "Whole sound"),
                    ] {
                        ui.horizontal(|ui| {
                            ui::kbd(ui, keys);
                            ui.label(what);
                        });
                    }
                });
            },
        );
        let tone = match self.model.status.0 {
            Level::Info => ui::Tone::Neutral,
            Level::Good => ui::Tone::Success,
            Level::Bad => ui::Tone::Danger,
        };
        let detail = self.model.sound.as_ref().map_or(String::new(), |s| format!("{} Hz", s.rate));
        ui::status_bar(ctx, tone, &self.model.status.1, &detail);
    }

    fn welcome(&mut self, ui: &mut egui::Ui) {
        ui.vertical_centered(|ui| {
            ui.add_space(90.0);
            ui::brand_mark(ui, "VG", 56.0);
        });
        ui::empty_state(ui, "Make a VAG sound", "Open or drop a WAV, AIFF, VAG or .vagproj file.");
        ui.vertical_centered(|ui| {
            if ui::primary_button(ui, "Open...").clicked() {
                self.open_dialog();
            }
        });
    }

    fn export_errors(&mut self, ui: &mut egui::Ui) {
        if self.model.export_errors.is_empty() {
            return;
        }
        let mut dismiss = false;
        ui::card(ui, |ui| {
            ui::card_header(ui, "The export failed", None, |ui| dismiss = ui.button("Dismiss").clicked());
            for error in &self.model.export_errors {
                // Wrapped and selectable: it can name the copy of an old file.
                let text = RichText::new(error).color(ui::Palette::of(ui).danger);
                ui.add(egui::Label::new(text).wrap().selectable(true));
            }
        });
        if dismiss {
            self.model.export_errors.clear();
        }
    }

    fn sound_card(&mut self, ui: &mut egui::Ui) {
        let Some(sound) = &self.model.sound else { return };
        let (len, rate) = (sound.len(), sound.rate);
        let seconds = |samples: usize| samples as f64 / f64::from(rate);
        let facts = format!(
            "{}  \u{2022}  {rate} Hz  \u{2022}  {len} samples  \u{2022}  {:.3} s",
            if sound.channels.len() == 2 { "Stereo" } else { "Mono" },
            seconds(len)
        );
        let kind = match sound.pcm.as_ref().map(|info| info.format) {
            Some(vagconv::SoundFormat::Wav) => "WAV",
            Some(vagconv::SoundFormat::Aiff) => "AIFF",
            Some(vagconv::SoundFormat::AiffC) => "AIFF-C",
            None => "VAG",
        };
        let source = self.model.project_path().and_then(|_| self.model.source_rate()).map(|hz| {
            format!("Source {} at {hz} Hz. Playback and VAG header at {rate} Hz.", sound.path.display())
        });
        let step = self.model.step();
        let marks = Marks {
            loop_range: self.model.loop_range().ok().flatten().map(|(start, end)| start as usize..end as usize),
            loop_movable: !self.model.is_converting(),
            play: self.model.play_mark(),
            rate,
            step,
        };
        let opened = self.model.opened;
        if self.wave.as_ref().is_none_or(|wave| wave.opened != opened || !wave.peaks.is_of(&sound.channels)) {
            let mut view = WaveView::new(len);
            if let Some(old) = self.wave.take().filter(|wave| wave.opened == opened) {
                view = old.view;
                view.resize(len);
                view.reveal(self.model.selection.start);
            }
            self.wave = Some(Wave { opened, peaks: Peaks::new(sound.channels.clone()), view });
        }
        let lane_height = if sound.channels.len() == 2 { 72.0 } else { 110.0 };
        let Wave { peaks, view, .. } = self.wave.as_mut().expect("made above");
        let selection = &mut self.model.selection;
        let mut moved = None;
        ui::card(ui, |ui| {
            ui::card_header(ui, "Sound", Some(&facts), |ui| {
                ui::badge(ui, kind, ui::Tone::Accent);
            });
            if let Some(text) = source {
                ui::field_message(ui, ui::Tone::Neutral, &text);
            }
            ui.horizontal(|ui| {
                ui::section_label(ui, "Zoom");
                if ui.button("In").on_hover_text("Ctrl+1, or Ctrl with the wheel").clicked() {
                    view.zoom_at(2.0, selection);
                }
                if ui.button("Out").on_hover_text("Ctrl+3, or Ctrl with the wheel").clicked() {
                    view.zoom_at(0.5, selection);
                }
                if ui.add_enabled(!Range::is_empty(selection), egui::Button::new("Selection")).on_hover_text("Ctrl+E").clicked() {
                    view.show_range(selection);
                }
                if ui.button("Whole sound").on_hover_text("Ctrl+F").clicked() {
                    view.show_all();
                }
                ui.add_space(ui::SPACE_LG);
                ui::section_label(ui, "Height");
                if ui.button("Taller").on_hover_text("Alt with the wheel").clicked() {
                    view.zoom_height(2.0);
                }
                if ui.button("Flatter").on_hover_text("Alt with the wheel").clicked() {
                    view.zoom_height(0.5);
                }
                if view.gain() > 1.0 {
                    ui::badge(ui, &format!("{:.1} x", view.gain()), ui::Tone::Neutral);
                }
            });
            moved = view.show(ui, peaks, lane_height, selection, &marks);
            ui.horizontal(|ui| {
                ui.label("From");
                let (mut start, mut end) = (selection.start, selection.end);
                // The other end too: an undo can have brought back an uneven one.
                let snapped = |start, end| snap(start, step, len)..snap(end, step, len);
                // Only a finished number counts, not each digit on the way to it.
                fn field(value: &mut usize, len: usize, step: usize) -> egui::DragValue<'_> {
                    egui::DragValue::new(value).range(0..=len).speed(step as f64).update_while_editing(false)
                }
                if ui.add(field(&mut start, len, step)).changed() {
                    *selection = snapped(start, end.max(start));
                }
                ui.label("to");
                if ui.add(field(&mut end, len, step)).changed() {
                    *selection = snapped(start.min(end), end);
                }
                let text = match selection.len() {
                    0 => format!("cursor at {:.4} s", seconds(selection.start)),
                    n => format!("{n} samples selected, {:.4} s", seconds(n)),
                };
                ui.label(text);
                if let Some(at) = view.pointer() {
                    let values: Vec<_> = (0..peaks.channels()).map(|c| peaks.range(c, at..at + 1).0.to_string()).collect();
                    let text = format!("pointer: sample {at}, {:.4} s, value {}", seconds(at), values.join(" / "));
                    ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                        ui.label(RichText::new(text).color(ui::Palette::of(ui).text_faint));
                    });
                }
            });
        });
        if let Some((edge, to)) = moved {
            self.model.move_loop(edge, to);
        }
    }

    /// The lowest and highest sample that an effect would change.  Not known in the
    /// frame of an edit, before the waveform is made again.
    fn extremes(&self) -> Option<(i16, i16)> {
        let (sound, wave, part) = (self.model.sound.as_ref()?, self.wave.as_ref()?, self.model.effect_range());
        if part.is_empty() || !wave.peaks.is_of(&sound.channels) {
            return None;
        }
        let sides = (0..wave.peaks.channels()).map(|c| wave.peaks.range(c, part.clone()));
        sides.reduce(|a, b| (a.0.min(b.0), a.1.max(b.1)))
    }

    fn effects_card(&mut self, ui: &mut egui::Ui) {
        ui::card(ui, |ui| {
            ui.add_enabled_ui(!self.model.is_working(), |ui| {
                ui::section_label(ui, "Effects");
                let selected = self.model.selection.len();
                let on = if selected == 0 { "On the whole sound".to_owned() } else { format!("On {selected} selected samples") };
                ui::field_message(ui, ui::Tone::Neutral, &on);
                let mut run = None;
                ui.horizontal_wrapped(|ui| {
                    for (effect, hint) in [
                        (Effect::FadeIn, "From silence to the full sound"),
                        (Effect::FadeOut, "From the full sound to silence"),
                        (Effect::Reverse, "Play it backwards"),
                        (Effect::Mute, "Silence in its place; the length stays"),
                        (Effect::Invert, "Turn the waveform upside down"),
                        (Effect::RemoveOffset, "Move each channel so that its mean is 0"),
                    ] {
                        if ui.button(effect.name()).on_hover_text(hint).clicked() {
                            run = Some(effect);
                        }
                    }
                });
                let stereo = self.model.sound.as_ref().is_some_and(|sound| sound.channels.len() > 1);
                if stereo {
                    ui.horizontal_wrapped(|ui| {
                        let hint = "Both channels become their middle. A VAG export is then one file instead of two";
                        if ui.button("Stereo to mono").on_hover_text(hint).clicked() {
                            self.model.to_mono();
                        }
                        ui.label("Always the whole sound");
                    });
                }
                let rate = self.model.sound.as_ref().map_or(0, |sound| sound.rate);
                let blocked = self.model.rate_blocked();
                ui.horizontal_wrapped(|ui| {
                    let button = ui.add_enabled(self.model.new_rate != rate && blocked.is_none(), egui::Button::new("Change sample rate"));
                    if button.on_hover_text("The same sound with more or fewer samples").clicked() {
                        self.model.change_rate();
                    }
                    let field = egui::DragValue::new(&mut self.model.new_rate).range(1000..=192_000).clamp_existing_to_range(false).speed(10.0).suffix(" Hz");
                    ui.add(field.update_while_editing(false));
                    ui.label("The whole sound, whatever is selected");
                });
                if let Some(why) = &blocked {
                    ui::field_message(ui, ui::Tone::Danger, &format!("Not possible: {why}."));
                }
                if let Some((old, moved)) = self.model.rated_loop().filter(|_| self.model.new_rate != rate && blocked.is_none()) {
                    let (tone, text) = match moved.range {
                        None => (ui::Tone::Warning, format!("The loop {} to {} goes off: both ends would land on the same block.", old.start, old.end)),
                        Some(r) if moved.exact => (ui::Tone::Neutral, format!("The loop {} to {} becomes {} to {}, exactly the same place.", old.start, old.end, r.start, r.end)),
                        Some(r) => (ui::Tone::Warning, format!("The loop {} to {} becomes {} to {}, the nearest blocks. It no longer fits its wave exactly, so the join can click.", old.start, old.end, r.start, r.end)),
                    };
                    ui::field_message(ui, tone, &text);
                }
                if self.model.new_rate < rate && blocked.is_none() {
                    let text = format!("Tones above {} Hz get lost.", self.model.new_rate / 2);
                    ui::field_message(ui, ui::Tone::Neutral, &text);
                }
                let decibels = |ui: &mut egui::Ui, value: &mut f64, range: std::ops::RangeInclusive<f64>| {
                    let field = egui::DragValue::new(value).range(range).speed(0.1).fixed_decimals(1).suffix(" dB");
                    if ui.add(field.update_while_editing(false)).changed() {
                        // What is shown is what is done.
                        *value = (*value * 10.0).round() / 10.0;
                    }
                };
                let known = self.extremes();
                let clips = known.is_some_and(|(low, high)| sound_edit::clips(low, high, self.model.volume));
                ui.horizontal_wrapped(|ui| {
                    let ready = known.is_some() && (!clips || self.model.allow_clipping);
                    let button = ui.add_enabled(ready, egui::Button::new("Change volume"));
                    if button.on_disabled_hover_text("It would be too loud. Take a lower value, or switch on \"Allow clipping\"").clicked() {
                        run = Some(Effect::Volume(self.model.volume));
                    }
                    decibels(ui, &mut self.model.volume, sound_edit::VOLUME_DB);
                    let most = known.and_then(|(low, high)| sound_edit::loudest_volume(low, high));
                    if ui.add_enabled(most.is_some(), egui::Button::new("Loudest without clipping")).on_hover_text("Puts in the value, changes no sample").clicked() {
                        self.model.volume = most.unwrap_or(0.0);
                    }
                    ui.add_space(ui::SPACE_LG);
                    if ui.button("Normalize").on_hover_text("The loudest sample gets this level. The balance of the channels stays").clicked() {
                        run = Some(Effect::Normalize(self.model.peak));
                    }
                    decibels(ui, &mut self.model.peak, sound_edit::PEAK_DB);
                });
                if let Some((low, high)) = known {
                    let (tone, text) = match sound_edit::level(low, high) {
                        None => (ui::Tone::Neutral, "Silence".to_owned()),
                        Some(now) => {
                            let text = format!("Loudest now {}, with this volume {}", shown_db(now), shown_db(now + self.model.volume));
                            if clips { (ui::Tone::Warning, text + ": too loud, the peaks are cut off") } else { (ui::Tone::Neutral, text) }
                        }
                    };
                    ui::field_message(ui, tone, &text);
                }
                ui::toggle_row(ui, &mut self.model.allow_clipping, "Allow clipping", |_| {})
                    .on_hover_text("Effects may cut off what gets louder than 16 bits can hold");
                if let Some(effect) = run {
                    self.model.apply_effect(effect);
                }
            });
        });
    }

    fn edit_card(&mut self, ui: &mut egui::Ui) {
        ui::card(ui, |ui| {
            self.edit_row(ui);
            if self.model.from_vag() {
                let mut on = self.model.whole_blocks();
                let hint = "Selections and silence go to multiples of 28 samples, one block of the VAG";
                if ui::toggle_row(ui, &mut on, "Whole blocks", |_| {}).on_hover_text(hint).changed() {
                    self.model.set_whole_blocks(on);
                }
            }
            if self.model.is_edited() {
                let text = "The opened file is not changed. Export writes the edited sound.";
                ui::field_message(ui, ui::Tone::Neutral, text);
            }
            // A WAV is not encoded, so it loses nothing.
            if self.model.from_vag() && !self.model.is_vag() && self.model.format() == Format::Vag {
                let (tone, text) = if self.model.is_shifted() {
                    (ui::Tone::Warning, "An edit has moved the sound off the blocks of the VAG file. Everything after it is compressed a second time and loses some quality. Undo it, or open the file again to get it as it was.")
                } else if self.model.is_treated() {
                    (ui::Tone::Warning, "An effect has changed samples of this VAG. They are compressed a second time and lose some quality.")
                } else {
                    (ui::Tone::Neutral, "Whole blocks: almost no quality is lost. The sound after an edit can change very slightly, mostly right behind it.")
                };
                ui::field_message(ui, tone, text);
            }
        });
    }

    fn loop_card(&mut self, ui: &mut egui::Ui) {
        let len = self.model.sound.as_ref().map_or(0, |s| s.len());
        let wav = self.model.format() == Format::Wav;
        ui::card(ui, |ui| {
            // The loop that was shown before the click is the one that comes out.
            if self.model.is_converting() {
                ui.disable();
            }
            ui::card_header(ui, "Loop", Some("In samples; both ends are multiples of 28, one block."), |_| {});
            ui.horizontal(|ui| {
                ui::toggle(ui, &mut self.model.loop_on);
                ui.label("The sound repeats");
            });
            if !self.model.loop_on {
                return;
            }
            let error = self.model.loop_range().err();
            ui.horizontal_top(|ui| {
                for (label, field) in [("Start", LoopField::Start), ("End", LoopField::End)] {
                    ui.vertical(|ui| {
                        ui.set_width(300.0);
                        let text = if field == LoopField::Start { &mut self.model.loop_start } else { &mut self.model.loop_end };
                        loop_field(ui, label, field, text, error.as_ref());
                    });
                }
            });
            if let Ok(Some((start, end))) = self.model.loop_range() {
                let behind = len as u64 - end;
                let mut text = format!("Blocks {} to {}, {} samples.", start / 28, end / 28 - 1, end - start);
                if behind > 0 && !wav {
                    text += &format!(" The {behind} samples behind the end are not written.");
                }
                ui::field_message(ui, ui::Tone::Neutral, &text);
            }
            let Some(most) = self.model.longest_crossfade() else { return };
            ui.horizontal_wrapped(|ui| {
                let ready = !self.model.is_working() && self.model.crossfade() <= most;
                let button = ui.add_enabled(ready, egui::Button::new("Crossfade the join"));
                if button.on_hover_text("Mixes the last samples of the loop with as many before its start. The start and end numbers of the loop stay").clicked() {
                    self.model.crossfade_loop();
                }
                let mut count = self.model.crossfade();
                let field = egui::DragValue::new(&mut count).range(1..=sound_edit::MAX_LEN).suffix(" samples");
                if ui.add(field.update_while_editing(false)).changed() {
                    self.model.set_crossfade(count);
                }
            });
            if self.model.crossfade() > most {
                let text = match most {
                    0 => "A crossfade needs samples before the loop start.".to_owned(),
                    _ => format!("This loop can have a crossfade of at most {most} samples: they must be there before its start and inside of it."),
                };
                ui::field_message(ui, ui::Tone::Neutral, &text);
            }
        });
    }

    fn preview_card(&mut self, ui: &mut egui::Ui) {
        let playing = self.model.playing();
        ui::card(ui, |ui| {
            let subtitle = "The encoded sound is decoded block by block and goes on through the loop as our player library does it. The sound hardware was not measured.";
            ui::card_header(ui, "Preview", None, |ui| {
                if let Some((_, at)) = playing {
                    ui::badge(ui, &format!("sample {at}"), ui::Tone::Warning);
                }
            });
            ui::field_message(ui, ui::Tone::Neutral, subtitle);
            let loops = matches!(self.model.loop_range(), Ok(Some(_)));
            ui.add_enabled_ui(!self.model.is_working(), |ui| {
                ui.horizontal(|ui| {
                    let selection = if self.model.selection.is_empty() { "Play from cursor" } else { "Play selection" };
                    let modes = [
                        (Mode::Selection, selection, true),
                        (Mode::Source, "Play source", !self.model.is_vag()),
                        (Mode::Encoded, "Play encoded", true),
                        (Mode::Loop, "Play loop join", true),
                    ];
                    for (mode, label, shown) in modes {
                        let on = playing.is_some_and(|(m, _)| m == mode);
                        let enabled = mode != Mode::Loop || loops;
                        if shown && ui.add_enabled(enabled, egui::Button::new(label).selected(on)).clicked() {
                            self.model.play(mode);
                        }
                    }
                    if ui.add_enabled(playing.is_some() || self.model.is_busy(), egui::Button::new("Stop")).clicked() {
                        self.model.stop();
                    }
                    if self.model.is_busy() {
                        ui.spinner();
                    }
                });
            });
        });
    }

    fn export_card(&mut self, ui: &mut egui::Ui) {
        let format = self.model.format();
        let stereo = self.model.sound.as_ref().is_some_and(|s| s.channels.len() == 2);
        ui::card(ui, |ui| {
            let subtitle = match (format, stereo) {
                (Format::Wav, _) => "Write all samples as they are, in one WAV file. Nothing is encoded.",
                (_, true) => "A VAG file holds one channel, so stereo gives two files.",
                _ => "Write the sound as a VAG file.",
            };
            ui::card_header(ui, "Export", Some(subtitle), |_| {});
            egui::Grid::new("export").num_columns(2).spacing([ui::SPACE_LG, ui::SPACE_SM]).show(ui, |ui| {
                ui::field_label(ui, "Format", None, None);
                ui.horizontal(|ui| {
                    for (kind, label) in [(Format::Vag, "VAG"), (Format::Wav, "WAV")] {
                        if ui.add(egui::Button::new(label).selected(format == kind)).clicked() {
                            self.model.set_format(kind);
                        }
                    }
                });
                ui.end_row();
                if format == Format::Vag {
                    ui::field_label(ui, "Name in the file", None, Some("Up to 16 bytes in the VAG header."));
                    ui.vertical(|ui| {
                        let wrong = check_name(&self.model.name).is_err();
                        text_field(ui, "name", &mut self.model.name, 260.0, wrong);
                        if let Err(e) = check_name(&self.model.name) {
                            ui::field_message(ui, ui::Tone::Danger, &e);
                        }
                    });
                    ui.end_row();
                }
                ui::field_label(ui, "File name", None, None);
                let old = self.model.stem_state();
                let mut stem = old.0.clone();
                let field = text_field(ui, "stem", &mut stem, 260.0, false);
                let before = field.id.with("state before");
                if field.gained_focus() {
                    ui.data_mut(|d| d.insert_temp(before, old));
                }
                if escaped(ui, &field) {
                    if let Some(before) = ui.data_mut(|d| d.get_temp(before)) {
                        self.model.restore_stem(before);
                    }
                } else if field.changed() {
                    // Also when the same text was typed again.
                    self.model.set_stem(stem);
                }
                ui.end_row();
                ui::field_label(ui, "Folder", None, None);
                ui.horizontal(|ui| {
                    if ui.button("Choose...").clicked() {
                        if let Some(folder) = rfd::FileDialog::new().set_directory(&self.model.folder).pick_folder() {
                            self.model.set_folder(folder);
                        }
                    }
                    let folder = self.model.folder.display().to_string();
                    ui.add(egui::Label::new(RichText::new(if folder.is_empty() { ".".into() } else { folder })).truncate());
                });
                ui.end_row();
            });
            if format == Format::Wav && self.model.loop_on {
                ui::field_message(ui, ui::Tone::Neutral, "The loop is not written into a WAV. Export as VAG to keep it.");
            }
            ui.add_space(ui::SPACE_SM);
            match self.model.outputs() {
                Ok(paths) => paths.iter().for_each(|p| output_row(ui, p)),
                Err(e) => ui::field_message(ui, ui::Tone::Danger, &e),
            }
            ui.horizontal_wrapped(|ui| {
                if self.model.project_path().is_some() && ui.button("Save as...").clicked() {
                    self.save_as(true);
                }
                if ui.button("Reload").clicked() {
                    if let Some(sound) = &self.model.sound {
                        self.open(self.model.project_path().unwrap_or(&sound.path).to_owned());
                    }
                }
            });
        });
    }

    fn save_as(&mut self, copy: bool) {
        let sound = match self.model.project_source() {
            Ok(sound) => sound,
            Err(e) => {
                self.model.status = (Level::Bad, e);
                return;
            }
        };
        let current = self.model.project_path();
        let file = match current.filter(|_| !copy) {
            Some(path) => path.to_owned(),
            None => {
                let base = current.unwrap_or(&sound.path).with_extension("vagproj");
                let mut dialog = rfd::FileDialog::new().add_filter("VAG project", &["vagproj"]);
                if let Some(dir) = base.parent() {
                    dialog = dialog.set_directory(dir);
                }
                if let Some(name) = base.file_name() {
                    dialog = dialog.set_file_name(name.to_string_lossy().into_owned());
                }
                let Some(path) = dialog.save_file() else { return };
                project_name(path)
            }
        };
        match existing(std::slice::from_ref(&file)) {
            Err(e) => self.model.status = (Level::Bad, e),
            Ok(mut files) => match files.pop() {
                None => self.save_to(&file, None),
                Some(old) if !copy && self.model.unchanged_on_disk() => self.save_to(&file, Some(&old)),
                Some(old) => {
                    let changed = !copy && self.model.project_path() == Some(file.as_path());
                    self.replace_project = Some((old, changed));
                }
            },
        }
    }

    fn save_to(&mut self, file: &Path, old: Option<&Existing>) {
        if let Err(e) = self.model.save_checked(file, old.is_some(), old) {
            self.model.status = (Level::Bad, e);
        }
    }

    fn project_dialog(&mut self, ctx: &egui::Context) {
        let Some((old, changed)) = self.replace_project.take() else { return };
        let answer = ui::modal(ctx, "replace-project", "Replace this project?", None, |ui| {
            if changed {
                ui.label(format!("{} has changed on the disk since you opened it.", old.path.display()));
            } else {
                ui.label(old.path.display().to_string());
            }
            let mut answer = None;
            ui::dialog_buttons(ui, |ui| {
                if ui::danger_button(ui, "Replace").clicked() {
                    answer = Some(true);
                }
                if ui.button("Cancel").clicked() || ui.input(|i| i.key_pressed(egui::Key::Escape)) {
                    answer = Some(false);
                }
            });
            answer
        });
        match answer {
            None => self.replace_project = Some((old, changed)),
            Some(false) => {}
            Some(true) => self.save_to(&old.path, Some(&old)),
        }
    }

    fn unsaved_dialog(&mut self, ctx: &egui::Context) {
        let Some(ask) = self.ask.take() else { return };
        // An export can have ended since the question came.
        let Some(what) = self.model.unsaved() else { return };
        let (title, discard) = match &ask {
            Ask::Open(path) if path.extension().is_some_and(|ext| ext.eq_ignore_ascii_case("vagproj")) => {
                ("Open another project?", "Discard and open")
            }
            Ask::Open(_) => ("Open another sound?", "Discard and open"),
            Ask::Close => ("Close the window?", "Discard and close"),
        };
        let text = if self.model.project_changed() {
            if self.model.is_edited() {
                "The edits and the changes to the project settings are not saved and will be lost.".to_owned()
            } else {
                "Changes to the project settings are not saved and will be lost.".to_owned()
            }
        } else {
            format!("Not exported yet, and lost when you go on: {what}.")
        };
        let answer = ui::modal(ctx, "unsaved", title, Some(&text), |ui| {
            let mut answer = None;
            ui::dialog_buttons(ui, |ui| {
                if ui::danger_button(ui, discard).clicked() {
                    answer = Some(true);
                }
                if ui.button("Cancel").clicked() || ui.input(|i| i.key_pressed(egui::Key::Escape)) {
                    answer = Some(false);
                }
            });
            answer
        });
        match (answer, ask) {
            (None, ask) => self.ask = Some(ask),
            (Some(false), _) => {}
            (Some(true), Ask::Open(path)) => self.model.open(&path),
            (Some(true), Ask::Close) => {
                self.may_close = true;
                ctx.send_viewport_cmd(egui::ViewportCommand::Close);
            }
        }
    }

    fn replace_dialog(&mut self, ctx: &egui::Context) {
        let Some(old) = self.model.confirm.clone() else { return };
        let title = if old.len() == 1 { "Replace this file?" } else { "Replace these files?" };
        let answer = ui::modal(ctx, "replace", title, Some("The old content is lost."), |ui| {
            for file in &old {
                ui.label(file.path.file_name().unwrap_or_default().to_string_lossy());
            }
            let mut answer = None;
            ui::dialog_buttons(ui, |ui| {
                if ui::danger_button(ui, "Replace").clicked() {
                    answer = Some(true);
                }
                if ui.button("Cancel").clicked() || ui.input(|i| i.key_pressed(egui::Key::Escape)) {
                    answer = Some(false);
                }
            });
            answer
        });
        if let Some(answer) = answer {
            self.model.answer(answer);
        }
    }
}

fn project_name(mut path: PathBuf) -> PathBuf {
    if !path.extension().is_some_and(|ext| ext.eq_ignore_ascii_case("vagproj")) {
        path.as_mut_os_string().push(".vagproj");
    }
    path
}

#[test]
fn project_dialog_keeps_the_project_extension() {
    for (chosen, saved) in [("song", "song.vagproj"), ("song.wav", "song.wav.vagproj"), ("a.VAGPROJ", "a.VAGPROJ")] {
        assert_eq!(project_name(chosen.into()), Path::new(saved));
    }
}

fn output_row(ui: &mut egui::Ui, path: &Path) {
    ui.horizontal(|ui| {
        ui.label(RichText::new(path.file_name().unwrap_or_default().to_string_lossy()).monospace());
        if exists(path) {
            ui::badge(ui, "exists", ui::Tone::Warning);
        }
    });
}

/// A one-line input.  Esc puts back what was there when the user entered it.
fn text_field(ui: &mut egui::Ui, id: &str, text: &mut String, width: f32, wrong: bool) -> egui::Response {
    let p = ui::Palette::of(ui);
    let id = ui.make_persistent_id(id);
    let response = ui
        .scope(|ui| {
            if wrong {
                let widgets = &mut ui.visuals_mut().widgets;
                for state in [&mut widgets.inactive, &mut widgets.hovered] {
                    state.bg_stroke = ui::stroke(1.0, p.danger);
                }
                ui.visuals_mut().selection.stroke = ui::stroke(1.0, p.danger);
            }
            ui.add(egui::TextEdit::singleline(text).id(id).desired_width(width).margin(egui::Margin::symmetric(8.0, 5.0)))
        })
        .inner;
    let before = id.with("before");
    if response.gained_focus() {
        ui.data_mut(|d| d.insert_temp(before, text.clone()));
    }
    if escaped(ui, &response) {
        if let Some(old) = ui.data_mut(|d| d.get_temp::<String>(before)) {
            *text = old;
        }
    }
    response
}

/// Whether the user has left the field with Escape.
fn escaped(ui: &egui::Ui, field: &egui::Response) -> bool {
    field.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Escape))
}

fn loop_field(ui: &mut egui::Ui, label: &str, field: LoopField, text: &mut String, error: Option<&LoopError>) {
    let error = error.filter(|e| e.field == field);
    ui.label(label);
    text_field(ui, label, text, 180.0, error.is_some());
    let Some(error) = error else { return };
    ui::field_message(ui, ui::Tone::Danger, &error.message);
    ui.horizontal(|ui| {
        for near in &error.nearest {
            if ui::quiet_button(ui, &format!("Use {near}")).clicked() {
                *text = near.to_string();
            }
        }
    });
}

fn drop_overlay(ctx: &egui::Context) {
    if ctx.input(|i| i.raw.hovered_files.is_empty()) {
        return;
    }
    let p = ui::Palette::of_ctx(ctx);
    let screen = ctx.screen_rect();
    let painter = ctx.layer_painter(egui::LayerId::new(egui::Order::Foreground, egui::Id::new("drop_overlay")));
    painter.rect_filled(screen, egui::Rounding::ZERO, egui::Color32::from_black_alpha(170));
    painter.rect_stroke(screen.shrink(16.0), egui::Rounding::same(ui::RADIUS_LG), ui::stroke(2.0, p.accent));
    painter.text(screen.center(), egui::Align2::CENTER_CENTER, "Drop to open a sound or project", egui::FontId::proportional(20.0), egui::Color32::WHITE);
}

/// Never "-0.0".
fn shown_db(value: f64) -> String {
    format!("{:+.1} dB", (value * 10.0).round() / 10.0 + 0.0)
}
