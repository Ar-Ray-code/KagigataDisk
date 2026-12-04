//! GUI for KagigataDisk example/003: live view of the four capacitive touch
//! channels (raw counts, untouched level, threshold, touch durations) and
//! tuning of every parameter on the device, plus a way back to another firmware.
mod device;
mod proto;

use std::collections::VecDeque;
use std::path::PathBuf;
use std::sync::mpsc::{channel, Receiver, Sender};
use std::time::{Duration, Instant};

use eframe::egui::{self, Color32, RichText};
use egui_plot::{Line, Plot, PlotPoints};

use proto::{ChannelConfig, Config, Event, EventKind, Frame, Info, Message, Stats, CHANNELS};

const HISTORY_S: f64 = 120.0;
const LOG_MAX: usize = 1000;
const SEND_INTERVAL: Duration = Duration::from_millis(80);
// Okabe-Ito colours: distinguishable on a dark background and for most colour vision.
const COLORS: [Color32; CHANNELS] = [
    Color32::from_rgb(230, 159, 0),
    Color32::from_rgb(86, 180, 233),
    Color32::from_rgb(0, 158, 115),
    Color32::from_rgb(204, 121, 167),
];
const FLASH_HINT: &str = "./tools/kagigata_flash.sh 002 --build   # or 001 / 003";

#[derive(Clone, Copy)]
struct Sample {
    t: f64,
    raw: [u16; CHANNELS],
    base: [u16; CHANNELS],
    thr: [u16; CHANNELS],
    touched: u8,
}

#[derive(PartialEq, Clone, Copy)]
enum PlotMode {
    Delta,
    Raw,
}

struct App {
    tx: Sender<Message>,
    rx: Receiver<Message>,
    dev: Option<device::Device>,
    last_scan: Instant,
    status: String,

    info: Option<Info>,
    /// What the device runs now, as last confirmed by it.
    running: Config,
    /// What the sliders show.
    edit: Config,
    /// What is in the device's flash (as far as we know).
    saved: Config,
    dirty_since: Option<Instant>,
    last_send: Instant,
    stats: [Stats; CHANNELS],
    last_stats_poll: Instant,
    poll_ch: u8,

    samples: VecDeque<Sample>,
    t0_ms: Option<u32>,
    last_frame: Option<Frame>,
    log: VecDeque<(f64, Event)>,

    sel: usize,
    window_s: f64,
    mode: PlotMode,
    paused: bool,
    live: bool,
    all_channels: bool,
    confirm_boot: bool,
    show_settings: bool,
}

impl App {
    fn new(cc: &eframe::CreationContext<'_>) -> Self {
        cc.egui_ctx.set_visuals(egui::Visuals::dark());
        cc.egui_ctx.style_mut(|st| {
            use egui::{FontId, TextStyle::*};
            st.text_styles.insert(Body, FontId::proportional(15.0));
            st.text_styles.insert(Button, FontId::proportional(15.0));
            st.text_styles.insert(Monospace, FontId::monospace(14.5));
            st.text_styles.insert(Heading, FontId::proportional(22.0));
            st.text_styles.insert(Small, FontId::proportional(12.5));
            st.spacing.item_spacing = egui::vec2(8.0, 6.0);
        });
        let (tx, rx) = channel();
        App {
            tx,
            rx,
            dev: None,
            last_scan: Instant::now() - Duration::from_secs(10),
            status: String::new(),
            info: None,
            running: Config::default(),
            edit: Config::default(),
            saved: Config::default(),
            dirty_since: None,
            last_send: Instant::now(),
            stats: [Stats::default(); CHANNELS],
            last_stats_poll: Instant::now(),
            poll_ch: 0,
            samples: VecDeque::new(),
            t0_ms: None,
            last_frame: None,
            log: VecDeque::new(),
            sel: 0,
            window_s: 10.0,
            mode: PlotMode::Delta,
            paused: false,
            live: true,
            all_channels: false,
            confirm_boot: false,
            show_settings: false,
        }
    }

    fn send(&mut self, cmd: u8, args: &[u8]) {
        if let Some(d) = self.dev.as_mut() {
            if let Err(e) = d.send(cmd, args) {
                self.disconnect(format!("write failed: {e}"));
            }
        }
    }

    fn disconnect(&mut self, why: String) {
        self.dev = None;
        self.info = None;
        self.last_frame = None;
        self.status = format!("disconnected ({why})");
    }

    fn try_connect(&mut self, ctx: &egui::Context) {
        self.last_scan = Instant::now();
        let Some(path) = device::find() else {
            self.status = "touch firmware (cafe:4005) not found - plug in the KagigataDisk".into();
            return;
        };
        let c = ctx.clone();
        match device::Device::open(&path, self.tx.clone(), move || c.request_repaint()) {
            Ok(d) => {
                self.dev = Some(d);
                self.status = format!("connected: {}", path.display());
                self.samples.clear();
                self.t0_ms = None;
                self.send(proto::CMD_INFO, &[]);
                self.send(proto::CMD_GET_CONFIG, &[]);
                self.send(proto::CMD_STREAM, &[1]);
            }
            Err(e) => {
                self.status = format!(
                    "cannot open {}: {e} (run ./tools/install.sh once, then re-plug)",
                    path.display()
                );
            }
        }
    }

    fn handle(&mut self, m: Message) {
        match m {
            Message::Frame(f) => {
                let t0 = *self.t0_ms.get_or_insert(f.t_ms);
                let t = f.t_ms.wrapping_sub(t0) as f64 / 1000.0;
                self.last_frame = Some(f);
                if !self.paused {
                    self.samples.push_back(Sample {
                        t,
                        raw: f.raw,
                        base: f.base,
                        thr: f.thr,
                        touched: f.touched,
                    });
                    while self.samples.front().is_some_and(|s| t - s.t > HISTORY_S) {
                        self.samples.pop_front();
                    }
                }
            }
            Message::Event(e) => {
                let t0 = self.t0_ms.unwrap_or(e.t_ms);
                let t = e.t_ms.wrapping_sub(t0) as f64 / 1000.0;
                self.log.push_front((t, e));
                self.log.truncate(LOG_MAX);
            }
            Message::Info(i) => {
                if i.proto != proto::PROTO_VERSION {
                    self.status = format!(
                        "firmware speaks protocol {} but this GUI speaks {}",
                        i.proto,
                        proto::PROTO_VERSION
                    );
                }
                self.info = Some(i);
            }
            Message::Config(c) => {
                let first = self.info.is_some() && self.running == Config::default() && self.saved == Config::default();
                self.running = c;
                // Right after connecting the running config is the saved one.
                if first || self.dirty_since.is_none() {
                    self.edit = c;
                }
                if first {
                    self.saved = c;
                }
            }
            Message::Stats(ch, s) => {
                if (ch as usize) < CHANNELS {
                    self.stats[ch as usize] = s;
                }
            }
            Message::Ack(cmd, status) => {
                if status != 0 {
                    self.status = format!("command 0x{cmd:02X} failed (status {status})");
                } else if cmd == proto::CMD_SAVE {
                    self.status = "saved to the device's flash".into();
                }
            }
            Message::Disconnected(why) => self.disconnect(why),
        }
    }

    fn push_config(&mut self) {
        let args = self.edit.encode();
        self.send(proto::CMD_SET_CONFIG, &args);
        self.last_send = Instant::now();
        self.dirty_since = None;
    }

    /// Standard deviation of the raw counts of a channel over the last second
    /// while it is not touched: the noise the threshold has to clear.
    fn noise(&self, ch: usize) -> Option<f64> {
        let Some(last) = self.samples.back() else { return None };
        let v: Vec<f64> = self
            .samples
            .iter()
            .rev()
            .take_while(|s| last.t - s.t <= 1.0)
            .filter(|s| s.touched & (1 << ch) == 0)
            .map(|s| s.raw[ch] as f64)
            .collect();
        if v.len() < 5 {
            return None;
        }
        let mean = v.iter().sum::<f64>() / v.len() as f64;
        Some((v.iter().map(|x| (x - mean).powi(2)).sum::<f64>() / v.len() as f64).sqrt())
    }

    fn export_csv(&mut self) {
        let path = PathBuf::from(format!(
            "kagigata_touch_log_{}.csv",
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .map(|d| d.as_secs())
                .unwrap_or(0)
        ));
        let mut s = String::from("time_s,channel,event,duration_ms,peak_delta,count\n");
        for (t, e) in self.log.iter().rev() {
            let (name, dur, peak) = match e.kind {
                EventKind::Down => ("down", String::new(), String::new()),
                EventKind::Long => ("long", e.dur_ms.to_string(), String::new()),
                EventKind::Up => ("up", e.dur_ms.to_string(), e.peak.to_string()),
            };
            s += &format!("{t:.3},{},{name},{dur},{peak},{}\n", e.ch, e.count);
        }
        self.status = match std::fs::write(&path, s) {
            Ok(()) => format!("log written to {}", path.display()),
            Err(e) => format!("cannot write {}: {e}", path.display()),
        };
    }
}

impl App {
    /// One channel's tile: state, the signal against its threshold, statistics.
    fn tile(&self, ui: &mut egui::Ui, i: usize) {
        let f = self.last_frame;
        let touched = f.is_some_and(|f| f.touched & (1 << i) != 0);
        let long = f.is_some_and(|f| f.long & (1 << i) != 0);
        let enabled = self.running.ch[i].enabled;
        let fill = if touched { COLORS[i].gamma_multiply(0.30) } else { ui.visuals().faint_bg_color };
        egui::Frame::group(ui.style())
            .fill(fill)
            .stroke(egui::Stroke::new(1.0, COLORS[i]))
            .show(ui, |ui| {
                ui.set_width(ui.available_width());
                ui.horizontal(|ui| {
                    ui.label(RichText::new(format!("CH{i}")).color(COLORS[i]).strong().size(20.0));
                    if let Some(n) = &self.info {
                        ui.label(RichText::new(format!("GPIO{}", n.gpios[i])).weak());
                    }
                    ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                        let (text, color) = if !enabled {
                            ("OFF", Color32::GRAY)
                        } else if long {
                            ("LONG", Color32::from_rgb(240, 228, 66))
                        } else if touched {
                            ("TOUCH", Color32::from_rgb(0, 200, 140))
                        } else {
                            ("idle", Color32::GRAY)
                        };
                        ui.label(RichText::new(text).color(color).strong().size(22.0));
                    });
                });
                if let Some(f) = f {
                    let raw = f.raw[i] as i32;
                    let base = f.base[i] as i32;
                    let delta = raw - base;
                    let thr = f.thr[i] as i32;
                    ui.horizontal(|ui| {
                        ui.label(RichText::new(format!("{delta}")).monospace().size(30.0).strong());
                        ui.label(RichText::new(format!("/ {thr}")).weak().size(18.0))
                            .on_hover_text("delta (counts above the untouched level) / touch threshold");
                    });
                    // The bar's centre mark is the threshold; full scale is twice that.
                    let (rect, _) = ui.allocate_exact_size(egui::vec2(ui.available_width(), 14.0), egui::Sense::hover());
                    let p = ui.painter();
                    p.rect_filled(rect, 3.0, ui.visuals().extreme_bg_color);
                    let frac = (delta as f32 / (2 * thr.max(1)) as f32).clamp(0.0, 1.0);
                    let mut fr = rect;
                    fr.set_right(rect.left() + rect.width() * frac);
                    p.rect_filled(fr, 3.0, if touched { Color32::from_rgb(0, 200, 140) } else { COLORS[i] });
                    let x = rect.center().x;
                    p.line_segment([egui::pos2(x, rect.top()), egui::pos2(x, rect.bottom())], egui::Stroke::new(2.0, Color32::WHITE));
                    let mut info = format!("raw {raw}  base {base}");
                    if let Some(n) = self.noise(i) {
                        info += &format!("  σ {n:.1}");
                    }
                    if self.stats[i].last_peak > 0 {
                        info += &format!("  peak {}", self.stats[i].last_peak);
                    }
                    ui.add(egui::Label::new(RichText::new(info).weak().small()).truncate());
                }
                let s = &self.stats[i];
                let avg = if s.count > 0 { s.total_ms / s.count } else { 0 };
                ui.add_space(2.0);
                egui::Grid::new(format!("stats{i}")).num_columns(2).spacing([14.0, 2.0]).show(ui, |ui| {
                    let mut row = |k: &str, v: String| {
                        ui.label(RichText::new(k).weak());
                        ui.monospace(v);
                        ui.end_row();
                    };
                    row("touches", s.count.to_string());
                    row("last", format!("{} ms", s.last_ms));
                    row("longest", format!("{} ms", s.max_ms));
                    row("average", format!("{avg} ms"));
                    if self.running.ch[i].long_press_ms > 0 {
                        row("long presses", s.long_count.to_string());
                    }
                });
            });
    }

    fn plot_channel(&self, ui: &mut egui::Ui, i: usize, height: f32) {
        let last_t = self.samples.back().map(|s| s.t).unwrap_or(0.0);
        let mode = self.mode;
        let vis = || self.samples.iter().filter(|s| last_t - s.t <= self.window_s);
        let k = &self.running.ch[i];
        let color = COLORS[i];

        // The trace in two weights: thick while touched, thin otherwise.
        let value = |s: &Sample| match mode {
            PlotMode::Raw => s.raw[i] as f64,
            PlotMode::Delta => s.raw[i] as f64 - s.base[i] as f64,
        };
        let mut segs: Vec<(bool, Vec<[f64; 2]>)> = Vec::new();
        for s in vis() {
            let on = s.touched & (1 << i) != 0;
            let pt = [s.t - last_t, value(s)];
            match segs.last_mut() {
                Some((state, v)) if *state == on => v.push(pt),
                Some((_, v)) => {
                    let prev = *v.last().unwrap();
                    segs.push((on, vec![prev, pt]));
                }
                None => segs.push((on, vec![pt])),
            }
        }
        let base_add = if mode == PlotMode::Raw { 1.0 } else { 0.0 };
        let level = |scale: f64| -> PlotPoints {
            vis().map(|s| [s.t - last_t, s.thr[i] as f64 * scale + s.base[i] as f64 * base_add]).collect()
        };
        let thr_now = self.samples.back().map(|s| s.thr[i] as f64).unwrap_or(10.0);

        let mut plot = Plot::new(format!("ch{i}"))
            .height(height)
            .link_axis("time", [true, false])
            .link_cursor("time", [true, false])
            .show_axes([i == CHANNELS - 1, true])
            .y_axis_label(format!("CH{i}"))
            .y_axis_min_width(46.0)
            .allow_scroll(false);
        if mode == PlotMode::Delta {
            plot = plot.include_y(0.0).include_y(thr_now * 2.0);
        }
        if !self.paused {
            plot = plot.reset();
        }
        plot.show(ui, |p| {
            if k.enabled {
                p.line(
                    Line::new("touch threshold", level(1.0))
                        .color(Color32::from_rgb(255, 255, 255))
                        .style(egui_plot::LineStyle::dashed_loose())
                        .width(1.2),
                );
                p.line(
                    Line::new("release level", level(k.release_pct as f64 / 100.0))
                        .color(Color32::GRAY)
                        .style(egui_plot::LineStyle::dotted_dense())
                        .width(1.0),
                );
                for (on, pts) in segs {
                    p.line(Line::new("signal", PlotPoints::from(pts)).color(color).width(if on { 4.0 } else { 1.6 }));
                }
            }
        });
    }
}

fn slider_u8(ui: &mut egui::Ui, v: &mut u8, range: std::ops::RangeInclusive<u8>, label: &str, tip: &str) -> bool {
    ui.add(egui::Slider::new(v, range).text(label)).on_hover_text(tip).changed()
}

fn channel_editor(ui: &mut egui::Ui, c: &mut ChannelConfig, period_ms: u8) -> bool {
    let mut ch = false;
    ch |= ui.checkbox(&mut c.enabled, "enabled").changed();
    ui.add_space(4.0);
    ui.label(RichText::new("Sensitivity").strong());
    ch |= slider_u8(ui, &mut c.on_pct, 1..=250, "touch threshold (% of base)",
        "Touch when the charge time exceeds the untouched level by this percentage ...");
    ch |= ui
        .add(egui::Slider::new(&mut c.min_delta, 1..=2000).logarithmic(true).text("minimum threshold (counts)"))
        .on_hover_text("... or by this many counts, whichever is more. Raise it if the channel false-triggers.")
        .changed();
    ch |= slider_u8(ui, &mut c.release_pct, 10..=100, "release level (% of thr.)",
        "Hysteresis: a touch ends when the signal falls under this share of the threshold.");
    ui.add_space(4.0);
    ui.label(RichText::new("Timing").strong());
    ch |= slider_u8(ui, &mut c.on_samples, 1..=50, "debounce: touch (samples)", "Consecutive samples over the threshold before a touch counts.");
    ch |= slider_u8(ui, &mut c.off_samples, 1..=50, "debounce: release (samples)", "Consecutive samples under the release level before it ends.");
    ui.label(
        RichText::new(format!(
            "= {} ms to detect, {} ms to release",
            c.on_samples as u32 * period_ms as u32,
            c.off_samples as u32 * period_ms as u32
        ))
        .weak(),
    );
    ui.add_space(4.0);
    ui.label(RichText::new("Baseline").strong());
    ch |= slider_u8(ui, &mut c.drift_shift, 0..=12, "drift tracking (0 = off)",
        "How fast the untouched level follows slow drift (temperature, humidity). Smaller = faster.");
    ch |= ui
        .add(egui::Slider::new(&mut c.max_hold_ms, 0..=60000).text("stuck timeout (ms, 0 = off)"))
        .on_hover_text("A touch longer than this is treated as an object resting on the contacts: the level is re-learned.")
        .changed();
    ui.add_space(4.0);
    ui.label(RichText::new("Long press").strong());
    ch |= ui
        .add(egui::Slider::new(&mut c.long_press_ms, 0..=5000).text("long press (ms, 0 = off)"))
        .on_hover_text("A touch held this long reports one long-press event (the tile shows LONG).")
        .changed();
    ch
}

impl eframe::App for App {
    fn update(&mut self, ctx: &egui::Context, _frame: &mut eframe::Frame) {
        while let Ok(m) = self.rx.try_recv() {
            self.handle(m);
        }
        if self.dev.is_none() && self.last_scan.elapsed() > Duration::from_secs(1) {
            self.try_connect(ctx);
        }
        // Per-channel statistics, one request every 125 ms.
        if self.dev.is_some() && self.last_stats_poll.elapsed() > Duration::from_millis(125) {
            self.last_stats_poll = Instant::now();
            let ch = self.poll_ch;
            self.poll_ch = (self.poll_ch + 1) % CHANNELS as u8;
            self.send(proto::CMD_GET_STATS, &[ch]);
        }
        if self.live && self.dirty_since.is_some() && self.last_send.elapsed() > SEND_INTERVAL {
            self.push_config();
        }
        ctx.request_repaint_after(Duration::from_millis(33));

        let connected = self.dev.is_some();

        egui::TopBottomPanel::top("top").show(ctx, |ui| {
            ui.horizontal(|ui| {
                ui.heading("KagigataDisk Touch");
                ui.separator();
                match (&self.info, connected) {
                    (Some(i), true) => {
                        ui.label(RichText::new("● connected").color(Color32::from_rgb(0, 158, 115)));
                        ui.label(format!(
                            "fw {}  GPIO {}",
                            i.fw,
                            i.gpios.iter().map(|g| g.to_string()).collect::<Vec<_>>().join("/")
                        ));
                    }
                    (None, true) => {
                        ui.label("● connecting...");
                    }
                    _ => {
                        ui.label(RichText::new("● not connected").color(Color32::from_rgb(213, 94, 0)));
                    }
                }
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    if ui.button(RichText::new("⚙").size(20.0)).on_hover_text("Settings").clicked() {
                        self.show_settings = !self.show_settings;
                    }
                });
            });
            ui.label(RichText::new(&self.status).weak());
        });

        let mut settings_open = self.show_settings;
        egui::Window::new("Settings")
            .open(&mut settings_open)
            .default_width(430.0)
            .default_height(620.0)
            .resizable(true)
            .collapsible(false)
            .show(ctx, |ui| {
            egui::ScrollArea::vertical().auto_shrink([false, true]).show(ui, |ui| {
                let mut changed = false;
                ui.horizontal(|ui| {
                    for i in 0..CHANNELS {
                        let t = RichText::new(format!("CH{i}")).color(COLORS[i]).strong();
                        ui.selectable_value(&mut self.sel, i, t);
                    }
                });
                ui.checkbox(&mut self.all_channels, "edit all channels together");
                ui.separator();
                let period = self.edit.period_ms;
                let sel = self.sel;
                let before = self.edit.ch[sel];
                if channel_editor(ui, &mut self.edit.ch[sel], period) {
                    changed = true;
                }
                if self.all_channels && self.edit.ch[sel] != before {
                    let src = self.edit.ch[sel];
                    for c in self.edit.ch.iter_mut() {
                        *c = src;
                    }
                }
                ui.separator();
                ui.label(RichText::new("Measurement (all channels)").strong());
                changed |= slider_u8(ui, &mut self.edit.period_ms, 1..=100, "sampling period (ms)",
                    "Time between measurement rounds. Shorter = faster response, more USB traffic.");
                changed |= slider_u8(ui, &mut self.edit.reps, 1..=128, "charge cycles per sample",
                    "More cycles = finer counts and less noise, but a longer measurement. Re-learns the untouched level.");
                if changed {
                    self.dirty_since = Some(Instant::now());
                }
                ui.separator();
                ui.checkbox(&mut self.live, "apply changes immediately");
                ui.add_enabled_ui(connected, |ui| {
                    ui.horizontal(|ui| {
                        if !self.live && ui.button("Apply").clicked() {
                            self.push_config();
                        }
                        if ui.button("Defaults").clicked() {
                            self.dirty_since = None;
                            self.send(proto::CMD_DEFAULTS, &[]);
                            self.edit = Config::default();
                        }
                        if ui.button("Reload from device").clicked() {
                            self.dirty_since = None;
                            self.send(proto::CMD_GET_CONFIG, &[]);
                            self.edit = self.running;
                        }
                    });
                    let unsaved = self.edit != self.saved;
                    let save = ui.add(egui::Button::new(
                        RichText::new(if unsaved { "Save to device (keeps after unplug) ●" } else { "Save to device" }).strong(),
                    ));
                    if save.clicked() {
                        if self.dirty_since.is_some() || self.edit != self.running {
                            self.push_config();
                        }
                        self.send(proto::CMD_SAVE, &[]);
                        self.saved = self.edit;
                    }
                });
                ui.separator();
                ui.label(RichText::new("Device").strong());
                ui.add_enabled_ui(connected, |ui| {
                    ui.horizontal_wrapped(|ui| {
                        if ui
                            .button("Recalibrate")
                            .on_hover_text("Re-measure the untouched level of all channels (keep fingers off)")
                            .clicked()
                        {
                            self.send(proto::CMD_RECALIBRATE, &[]);
                        }
                        if ui.button("Clear stats").clicked() {
                            self.send(proto::CMD_CLEAR_STATS, &[]);
                        }
                        if ui.button("Flash other firmware...").clicked() {
                            self.confirm_boot = true;
                        }
                    });
                });
            });
        });

        self.show_settings = settings_open;

        egui::TopBottomPanel::bottom("log").resizable(true).default_height(170.0).show(ctx, |ui| {
            ui.horizontal(|ui| {
                ui.strong("Touch log");
                if ui.button("Clear").clicked() {
                    self.log.clear();
                }
                if ui.button("Export CSV").clicked() {
                    self.export_csv();
                }
            });
            egui::ScrollArea::vertical().auto_shrink([false, false]).show(ui, |ui| {
                egui::Grid::new("loggrid").striped(true).num_columns(5).show(ui, |ui| {
                    for h in ["time (s)", "ch", "event", "duration (ms)", "peak (counts)"] {
                        ui.label(RichText::new(h).weak());
                    }
                    ui.end_row();
                    for (t, e) in self.log.iter() {
                        ui.monospace(format!("{t:.3}"));
                        ui.label(RichText::new(format!("CH{}", e.ch)).color(COLORS[(e.ch as usize) % CHANNELS]));
                        ui.label(match e.kind {
                            EventKind::Down => "down",
                            EventKind::Up => "up",
                            EventKind::Long => "LONG",
                        });
                        ui.monospace(if e.kind == EventKind::Down { "".into() } else { e.dur_ms.to_string() });
                        ui.monospace(if e.kind == EventKind::Up { e.peak.to_string() } else { "".into() });
                        ui.end_row();
                    }
                });
            });
        });

        egui::CentralPanel::default().show(ctx, |ui| {
            // Channel tiles.
            ui.columns(CHANNELS, |cols| {
                for (i, ui) in cols.iter_mut().enumerate() {
                    self.tile(ui, i);
                }
            });
            ui.add_space(6.0);
            ui.horizontal(|ui| {
                ui.selectable_value(&mut self.mode, PlotMode::Delta, "delta (raw − base)");
                ui.selectable_value(&mut self.mode, PlotMode::Raw, "raw");
                ui.separator();
                ui.add(egui::Slider::new(&mut self.window_s, 1.0..=HISTORY_S).logarithmic(true).text("window (s)"));
                ui.checkbox(&mut self.paused, "pause");
            });
            ui.add_space(2.0);
            // One plot per channel, stacked, sharing the time axis.
            let h = (ui.available_height() - 4.0 * CHANNELS as f32) / CHANNELS as f32;
            for i in 0..CHANNELS {
                self.plot_channel(ui, i, h.max(60.0));
            }
        });

        if self.confirm_boot {
            egui::Window::new("Flash other firmware")
                .collapsible(false)
                .resizable(false)
                .anchor(egui::Align2::CENTER_CENTER, [0.0, 0.0])
                .show(ctx, |ui| {
                    ui.label("The KagigataDisk reboots into the UF2 bootloader (a USB drive named RP2350), and this touch firmware stops.");
                    ui.label("Then write the firmware you want, for example:");
                    ui.monospace(FLASH_HINT);
                    ui.label(RichText::new("Your tuning stays in flash and is used again when 003 is flashed back.").weak());
                    ui.horizontal(|ui| {
                        if ui.button("Reboot into bootloader").clicked() {
                            self.send(proto::CMD_BOOTSEL, &[]);
                            self.confirm_boot = false;
                            self.dev = None;
                            self.info = None;
                            self.last_frame = None;
                            self.last_scan = Instant::now() + Duration::from_secs(10);
                            self.status = format!("rebooting into the bootloader. Next: {FLASH_HINT}");
                        }
                        if ui.button("Cancel").clicked() {
                            self.confirm_boot = false;
                        }
                    });
                });
        }
    }
}

fn main() -> eframe::Result {
    let opts = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default().with_inner_size([1180.0, 820.0]).with_min_inner_size([900.0, 640.0]).with_title("KagigataDisk Touch"),
        ..Default::default()
    };
    eframe::run_native("KagigataDisk Touch", opts, Box::new(|cc| Ok(Box::new(App::new(cc)))))
}
