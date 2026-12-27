//! The window: draws the model and passes clicks on.

use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::time::Duration;

use eframe::egui::{self, RichText};
use ps3dk_ui as ui;

use crate::audio::Device;
use crate::export::exists;
use crate::model::{Level, Mode, Model};
use crate::sound::{check_name, LoopError, LoopField};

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
            .with_inner_size([900.0, 780.0])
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

/// The lowest and highest sample behind each column, per channel.
struct Wave {
    /// The samples it was made from, held so that no other sound gets their place.
    channels: Arc<Vec<Vec<i16>>>,
    columns: usize,
    lanes: Vec<Vec<(i16, i16)>>,
}

/// The window's content.
pub struct App {
    pub model: Model,
    wave: Option<Wave>,
    title: String,
}

impl eframe::App for App {
    fn update(&mut self, ctx: &egui::Context, _frame: &mut eframe::Frame) {
        self.show(ctx);
    }
}

impl App {
    pub fn new(model: Model) -> App {
        App { model, wave: None, title: String::new() }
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
            self.sound_card(ui);
            self.loop_card(ui);
            self.preview_card(ui);
            self.export_card(ui);
        });
        self.replace_dialog(ctx);
        drop_overlay(ctx);
        if self.model.is_busy() || self.model.playing().is_some() {
            ctx.request_repaint_after(Duration::from_millis(30));
        }
    }

    fn input(&mut self, ctx: &egui::Context) {
        if self.model.confirm.is_some() {
            return;
        }
        if let Some(path) = ctx.input(|i| i.raw.dropped_files.iter().find_map(|f| f.path.clone())) {
            self.model.open(&path);
        }
        use egui::{Key, KeyboardShortcut, Modifiers};
        if ctx.input_mut(|i| i.consume_shortcut(&KeyboardShortcut::new(Modifiers::COMMAND, Key::O))) {
            self.open_dialog();
        }
        if ctx.input_mut(|i| i.consume_shortcut(&KeyboardShortcut::new(Modifiers::COMMAND, Key::S))) {
            self.model.export();
        }
    }

    fn open_dialog(&mut self) {
        let mut dialog = rfd::FileDialog::new().add_filter("Sound", &["wav", "vag", "WAV", "VAG"]).add_filter("All files", &["*"]);
        if self.model.folder.is_dir() {
            dialog = dialog.set_directory(&self.model.folder);
        }
        if let Some(path) = dialog.pick_file() {
            self.model.open(&path);
        }
    }

    fn file_name(&self) -> Option<String> {
        let path = &self.model.sound.as_ref()?.path;
        Some(path.file_name().unwrap_or_default().to_string_lossy().into_owned())
    }

    fn window_title(&mut self, ctx: &egui::Context) {
        let title = self.file_name().map_or(APP_NAME.to_owned(), |f| format!("{f} - {APP_NAME}"));
        if title != self.title {
            ctx.send_viewport_cmd(egui::ViewportCommand::Title(title.clone()));
            self.title = title;
        }
    }

    fn bars(&mut self, ctx: &egui::Context) {
        let document = self.file_name().unwrap_or_else(|| "No file open".into());
        ui::app_bar(
            ctx,
            |ui| {
                ui::app_title(ui, "VG", APP_NAME, Some(RichText::new(document).small().into()));
            },
            |ui| {
                if self.model.sound.is_some() {
                    ui.add_enabled_ui(self.model.can_export(), |ui| {
                        if ui::primary_button(ui, "Export").clicked() {
                            self.model.export();
                        }
                    });
                }
                if ui.button("Open...").clicked() {
                    self.open_dialog();
                }
                let settings = ui::icon_button(ui, "\u{2699}", "Settings");
                ui::popover(ui, &settings, 260.0, |ui| {
                    ui::section_label(ui, "Theme");
                    ui::theme_picker(ui);
                    ui::section_label(ui, "Shortcuts");
                    for (keys, what) in [("Ctrl+O", "Open"), ("Ctrl+S", "Export")] {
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
        ui::empty_state(ui, "Make a VAG sound", "Open or drop a WAV file to encode it, or a VAG file to hear it.");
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
        let len = sound.len();
        let facts = format!(
            "{}  \u{2022}  {} Hz  \u{2022}  {} samples  \u{2022}  {:.3} s",
            if sound.channels.len() == 2 { "Stereo" } else { "Mono" },
            sound.rate,
            len,
            len as f64 / f64::from(sound.rate)
        );
        let range = self.model.loop_range().ok().flatten();
        let at = self.model.playing().map(|(_, at)| at);
        let columns = (ui.available_width() - 40.0).max(50.0) as usize;
        if self.wave.as_ref().is_none_or(|w| w.columns != columns || !Arc::ptr_eq(&w.channels, &sound.channels)) {
            let lane = |c: &Vec<i16>| (0..columns).map(|x| {
                let (a, b) = (x * len / columns, ((x + 1) * len / columns).max(x * len / columns + 1).min(len));
                c[a..b].iter().fold((i16::MAX, i16::MIN), |(lo, hi), &s| (lo.min(s), hi.max(s)))
            }).collect();
            self.wave = Some(Wave { channels: sound.channels.clone(), columns, lanes: sound.channels.iter().map(lane).collect() });
        }
        let lanes = &self.wave.as_ref().expect("made above").lanes;
        let kind = if sound.vag.is_some() { "VAG" } else { "WAV" };
        ui::card(ui, |ui| {
            ui::card_header(ui, "Sound", Some(&facts), |ui| {
                ui::badge(ui, kind, ui::Tone::Accent);
            });
            let p = ui::Palette::of(ui);
            let height = 60.0;
            for lane in lanes {
                let (rect, _) = ui.allocate_exact_size(egui::vec2(ui.available_width(), height), egui::Sense::hover());
                let painter = ui.painter_at(rect);
                painter.rect_filled(rect, egui::Rounding::same(ui::RADIUS_SM), p.surface_alt);
                let x = |sample: f64| rect.left() + (sample / len as f64) as f32 * rect.width();
                if let Some((start, end)) = range {
                    let area = egui::Rect::from_x_y_ranges(x(start as f64)..=x(end as f64), rect.y_range());
                    painter.rect_filled(area, egui::Rounding::ZERO, p.accent_soft);
                }
                let y = |s: i16| rect.center().y - f32::from(s) / 32768.0 * (height / 2.0 - 3.0);
                for (n, &(lo, hi)) in lane.iter().enumerate() {
                    let x = rect.left() + (n as f32 + 0.5) * rect.width() / lane.len() as f32;
                    painter.line_segment([egui::pos2(x, y(hi) - 0.5), egui::pos2(x, y(lo) + 0.5)], ui::stroke(1.0, p.text_muted));
                }
                if let Some((start, end)) = range {
                    for edge in [start, end] {
                        painter.vline(x(edge as f64), rect.y_range(), ui::stroke(2.0, p.accent));
                    }
                }
                if let Some(at) = at {
                    painter.vline(x(at as f64), rect.y_range(), ui::stroke(1.5, p.warning));
                }
            }
        });
    }

    fn loop_card(&mut self, ui: &mut egui::Ui) {
        let vag = self.model.is_vag();
        let len = self.model.sound.as_ref().map_or(0, |s| s.len());
        ui::card(ui, |ui| {
            let subtitle = if vag { "As the file has it. A VAG file is not encoded again." } else { "In samples; both ends are multiples of 28, one block." };
            ui::card_header(ui, "Loop", Some(subtitle), |_| {});
            if vag {
                let text = match self.model.loop_range() {
                    Ok(Some((start, end))) => format!("{start} to {end}  (blocks {} to {})", start / 28, end / 28 - 1),
                    _ => "No loop".into(),
                };
                ui.label(text);
                return;
            }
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
                if behind > 0 {
                    text += &format!(" The {behind} samples behind the end are not written.");
                }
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
            ui.add_enabled_ui(!self.model.is_exporting(), |ui| {
                ui.horizontal(|ui| {
                    let modes = [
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
        let vag = self.model.is_vag();
        let stereo = self.model.sound.as_ref().is_some_and(|s| s.channels.len() == 2);
        ui::card(ui, |ui| {
            let subtitle = match (vag, stereo) {
                (true, _) => "Write the decoded sound as a WAV file, one pass.",
                (_, true) => "A VAG file holds one channel, so stereo gives two files.",
                _ => "Write the sound as a VAG file.",
            };
            ui::card_header(ui, "Export", Some(subtitle), |_| {});
            egui::Grid::new("export").num_columns(2).spacing([ui::SPACE_LG, ui::SPACE_SM]).show(ui, |ui| {
                if !vag {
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
                text_field(ui, "stem", &mut self.model.stem, 260.0, false);
                ui.end_row();
                ui::field_label(ui, "Folder", None, None);
                ui.horizontal(|ui| {
                    if ui.button("Choose...").clicked() {
                        if let Some(folder) = rfd::FileDialog::new().set_directory(&self.model.folder).pick_folder() {
                            self.model.folder = folder;
                        }
                    }
                    let folder = self.model.folder.display().to_string();
                    ui.add(egui::Label::new(RichText::new(if folder.is_empty() { ".".into() } else { folder })).truncate());
                });
                ui.end_row();
            });
            ui.add_space(ui::SPACE_SM);
            match self.model.outputs() {
                Ok(paths) => paths.iter().for_each(|p| output_row(ui, p)),
                Err(e) => ui::field_message(ui, ui::Tone::Danger, &e),
            }
        });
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

fn output_row(ui: &mut egui::Ui, path: &Path) {
    ui.horizontal(|ui| {
        ui.label(RichText::new(path.file_name().unwrap_or_default().to_string_lossy()).monospace());
        if exists(path) {
            ui::badge(ui, "exists", ui::Tone::Warning);
        }
    });
}

/// A one-line input.  Esc puts back what was there when the user entered it.
fn text_field(ui: &mut egui::Ui, id: &str, text: &mut String, width: f32, wrong: bool) {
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
    if response.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Escape)) {
        if let Some(old) = ui.data_mut(|d| d.get_temp::<String>(before)) {
            *text = old;
        }
    }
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
    painter.text(screen.center(), egui::Align2::CENTER_CENTER, "Drop to open this sound", egui::FontId::proportional(20.0), egui::Color32::WHITE);
}
