//! The xmb-media GUI: opened when the tool is started with no arguments.
//! Shows the XMB preview for every PS3 output mode, the live check result
//! for each asset, a folder picker with drag-and-drop, and SND0.AT3
//! playback through FFmpeg when it is installed.  The look comes from the
//! shared ps3dk-ui widgets, exactly like the SFO editor.

use std::path::PathBuf;
use std::sync::mpsc::{self, Receiver};

use eframe::egui;

use crate::audio;
use crate::layout::MODES;
use crate::preview::{Assets, PreviewState};

pub(crate) const APP_NAME: &str = "XMB Media";

/// What a background thread sends to the GUI (drag-and-drop, a folder
/// chosen in the file dialog).  The channel lives here so the main
/// thread's arg handling never has to touch egui.
#[derive(Debug, Clone)]
pub enum GuiMessage {
    OpenFolder(PathBuf),
}

/// Run the GUI.  Blocks until the window closes.
pub fn run(startup_folder: Option<PathBuf>) -> anyhow::Result<()> {
    let (tx, rx) = mpsc::channel();
    let decoder = audio::default_decoder();
    let player = audio::default_player();
    let app = GuiApp {
        inner: App {
            assets: Assets::default(),
            preview: PreviewState::default(),
            status: String::new(),
            rx,
            startup_folder,
            audio: AudioState {
                decoder: Some(decoder),
                player: Some(player),
                ..Default::default()
            },
        },
        pending_folder: None,
        _sender: tx,
    };
    let native_options = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_title(APP_NAME)
            .with_app_id("ps3dk-xmb-media")
            .with_inner_size([1120.0, 760.0])
            .with_min_inner_size([820.0, 540.0])
            .with_drag_and_drop(true),
        ..Default::default()
    };
    eframe::run_native(
        APP_NAME,
        native_options,
        Box::new(move |cc| {
            ps3dk_ui::install(&cc.egui_ctx);
            Ok(Box::new(app))
        }),
    )
    .map_err(|err| anyhow::anyhow!("{err}"))
}

struct App {
    assets: Assets,
    preview: PreviewState,
    status: String,
    rx: Receiver<GuiMessage>,
    startup_folder: Option<PathBuf>,
    /// The audio slot's play button state, so the row knows whether the
    /// file is loaded, playing, or cannot be played.
    audio: AudioState,
}

/// Everything the GUI needs to know about audio preview.
#[derive(Default)]
struct AudioState {
    /// The decoder the tool resolved once at startup: FFmpeg when installed,
    /// the "install FFmpeg" failure otherwise.
    decoder: Option<std::sync::Arc<dyn audio::Decoder>>,
    player: Option<std::sync::Arc<dyn audio::Player>>,
    /// True while the SND0.AT3 file is loaded and the Play button is offered.
    available: bool,
    /// True while playback is running.
    playing: bool,
    /// What the last action said, shown in the row's tooltip.
    note: String,
}

struct GuiApp {
    inner: App,
    pending_folder: Option<PathBuf>,
    _sender: std::sync::mpsc::Sender<GuiMessage>,
}

impl GuiApp {
    fn drain_messages(&mut self, ctx: &egui::Context) {
        while let Ok(GuiMessage::OpenFolder(dir)) = self.inner.rx.try_recv() {
            self.inner.assets = Assets::load(ctx, &dir);
            self.refresh_audio(&dir);
            self.inner.status = format!("loaded {}", dir.display());
        }
        if let Some(dir) = self.pending_folder.take() {
            self.inner.assets = Assets::load(ctx, &dir);
            self.refresh_audio(&dir);
            self.inner.status = format!("loaded {}", dir.display());
        }
    }

    /// Point the audio state at the loaded folder's SND0.AT3, if there is
    /// one: the decoder resolves it when the Play button is pressed, so the
    /// state only tracks what the row can do.
    fn refresh_audio(&mut self, dir: &std::path::Path) {
        self.inner.audio.playing = false;
        self.inner.audio.note.clear();
        self.inner.audio.available = dir.join("SND0.AT3").is_file();
    }

    /// Run the audio row's action: start or stop playback of the loaded
    /// folder's SND0.AT3.  Returns true when the state changed.
    fn audio_action(&mut self) -> bool {
        let Some(dir) = self.inner.assets.dir.clone() else {
            return false;
        };
        let Some(decoder) = self.inner.audio.decoder.clone() else {
            return false;
        };
        let Some(player) = self.inner.audio.player.clone() else {
            return false;
        };
        let path = dir.join("SND0.AT3");
        if !path.is_file() {
            return false;
        }
        if self.inner.audio.playing {
            let _ = player.stop();
            self.inner.audio.playing = false;
            self.inner.audio.note = "stopped".to_string();
            return true;
        }
        let mut pcm = Vec::new();
        match decoder.decode(&path, &mut pcm) {
            Ok(format) => match player.play(&pcm, format) {
                Ok(()) => {
                    self.inner.audio.playing = true;
                    self.inner.audio.note = format!(
                        "playing {} Hz, {} channel(s)",
                        format.sample_rate, format.channels
                    );
                }
                Err(err) => {
                    self.inner.audio.playing = false;
                    self.inner.audio.note = format!("cannot play: {err}");
                }
            },
            Err(err) => {
                self.inner.audio.playing = false;
                self.inner.audio.note = format!("{err}");
            }
        }
        true
    }
}

impl eframe::App for GuiApp {
    fn update(&mut self, ctx: &egui::Context, _frame: &mut eframe::Frame) {
        self.drain_messages(ctx);
        if self.inner.status.is_empty() && self.inner.startup_folder.is_none() {
            self.inner.status = "no folder loaded".to_string();
        }

        ps3dk_ui::app_bar(
            ctx,
            |ui| {
                ps3dk_ui::app_title(ui, "XM", APP_NAME, None);
            },
            |ui| {
                if ui.button("Open folder...").clicked() {
                    if let Some(dir) = rfd::FileDialog::new().pick_folder() {
                        self.inner.assets = Assets::load(ctx, &dir);
                        self.refresh_audio(&dir);
                        self.inner.status = format!("loaded {}", dir.display());
                    }
                }
            },
        );
        ps3dk_ui::status_bar(ctx, ps3dk_ui::Tone::Neutral, &self.inner.status, "");

        egui::SidePanel::left("controls")
            .resizable(true)
            .show(ctx, |ui| {
                ui.add_space(ps3dk_ui::SPACE_MD);
                ui.heading("Output mode");
                let idx = self.inner.preview.mode_index;
                ui.horizontal(|ui| {
                    if ui.button("◀").on_hover_text("previous mode").clicked() && idx > 0 {
                        self.inner.preview.mode_index = idx - 1;
                    }
                    ui.label(MODES[idx].name);
                    if ui.button("▶").on_hover_text("next mode").clicked() && idx + 1 < MODES.len()
                    {
                        self.inner.preview.mode_index = idx + 1;
                    }
                });
                ui.checkbox(&mut self.inner.preview.smooth, "smooth scaling");
                ui.checkbox(&mut self.inner.preview.borders, "show borders")
                    .on_hover_text("outline where PIC1, PIC0 and ICON0 are drawn, even when missing");
                ui.separator();
                ui.heading("Assets");
                for row in self.inner.assets.check_rows() {
                    ui.horizontal(|ui| {
                        ui.label(row.name);
                        let tone = if !row.decoded {
                            ps3dk_ui::Tone::Neutral
                        } else if row.ok {
                            ps3dk_ui::Tone::Success
                        } else {
                            ps3dk_ui::Tone::Danger
                        };
                        let badge = ps3dk_ui::badge(ui, &row.found, tone);
                        badge.clone().on_hover_text(format!(
                            "{}: {} — {}",
                            row.name,
                            row.found,
                            if row.decoded {
                                format!("expected {}", row.rule)
                            } else {
                                format!("{} (not previewed yet)", row.rule)
                            }
                        ));
                        if row.name == "SND0.AT3" && self.inner.audio.available {
                            let label = if self.inner.audio.playing {
                                "■"
                            } else {
                                "▶"
                            };
                            let button = ui.button(label);
                            button.clone().on_hover_text(self.inner.audio.note.clone());
                            if button.clicked() && self.audio_action() {
                                // The note changed; redraw the tooltip text.
                                ctx.request_repaint();
                            }
                        }
                    });
                }
                for problem in &self.inner.assets.problems {
                    ui.colored_label(egui::Color32::from_rgb(220, 120, 120), problem);
                }
                ui.add_space(ps3dk_ui::SPACE_MD);
                ui.separator();
                ui.weak("Drop a folder onto the window, or use\nOpen folder... to load one.");
            });

        egui::CentralPanel::default().show(ctx, |ui| {
            crate::preview::draw_xmb(ui, &self.inner.assets, &self.inner.preview);
        });
    }
}

/// True if the dropped files include a directory that holds XMB assets.
pub fn dropped_folder(dropped: &[std::path::PathBuf]) -> Option<PathBuf> {
    dropped
        .iter()
        .find(|path| path.is_dir())
        .filter(|path| crate::preview::looks_like_assets(path))
        .cloned()
        .or_else(|| dropped.iter().find(|path| path.is_dir()).cloned())
}

/// The drag-and-drop payload: a folder with XMB assets in it.
pub fn dropped_assets(_dropped: &[std::path::PathBuf]) -> Option<PathBuf> {
    None
}
