//! The PCs the user added, the stream settings, and how the app talks to
//! its helper.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later

use gh0st_app::prelude::*;
use std::cell::RefCell;
use std::io::{self, Write};
use std::os::unix::fs::{OpenOptionsExt, PermissionsExt};
use std::path::PathBuf;
use std::rc::Rc;

/// What the pages share. One thread, so a `RefCell` is enough.
pub type Shared = Rc<RefCell<State>>;

pub struct State {
    pub pcs: Pcs,
    pub stream: StreamSettings,
    /// The user left a stream of this PC and wants its game quit.
    pub quit_game: Option<String>,
}

pub fn shared() -> Shared {
    Rc::new(RefCell::new(State {
        pcs: Pcs::default(),
        stream: StreamSettings::default(),
        quit_game: None,
    }))
}

/// The helper's answers: `mz <verb> <args>`. Other lines are its log.
pub fn parse_line(raw: &str) -> Option<(&str, &str)> {
    let rest = raw.strip_prefix("mz ")?;
    let (verb, args) = rest.split_once(' ').unwrap_or((rest, ""));
    (!verb.is_empty()).then_some((verb, args))
}

/// A helper line that isn't an answer goes to the journal, as the helper's
/// own log.
pub fn log_line(line: &str) {
    if !line.is_empty() {
        eprintln!("{line}");
    }
}

/// moonzero-gs, beside this program.
pub fn helper_path() -> String {
    std::env::current_exe()
        .ok()
        .and_then(|p| p.parent().map(|d| d.join("moonzero-gs")))
        .map(|p| p.to_string_lossy().into_owned())
        .unwrap_or_else(|| "/usr/share/APPLaunch/bin/moonzero-gs".into())
}

/// Starts the helper on a PC, by whichever of its addresses answers.
pub fn spawn_for(st: &Shared, address: &str, verb: &str, more: &[&str], cx: &mut Cx) -> Job {
    let (helper, host) = (helper_path(), st.borrow().pcs.host_args(address));
    let mut argv = vec![helper.as_str(), verb];
    argv.extend(host.iter().map(String::as_str));
    argv.extend(more);
    cx.spawn(&argv)
}

/// ~/.config/moonzero, or $XDG_CONFIG_HOME/moonzero.
pub fn config_dir() -> PathBuf {
    if let Some(x) = std::env::var_os("XDG_CONFIG_HOME").filter(|x| x.to_string_lossy().starts_with('/')) {
        return PathBuf::from(x).join("moonzero");
    }
    let home = std::env::var_os("HOME").unwrap_or_else(|| "/tmp".into());
    PathBuf::from(home).join(".config/moonzero")
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Reach {
    Unknown,
    Checking,
    Offline,
    Online,
}

pub struct Pc {
    /// As the user typed it: "192.168.1.20" or "gamer-pc:47989".
    pub address: String,
    /// The PC's own name, once it told us.
    pub name: String,
    /// Last known.
    pub paired: bool,
    pub reach: Reach,
    /// The app id running on it, 0 for none.
    pub running: i64,
    /// Its other addresses: away from home, say. The helper uses the best
    /// that answers. The certificate stays kept by `address`.
    pub others: Vec<String>,
    /// The PC's own id, to know it by at any address.
    pub id: String,
    /// The address that last answered.
    pub via: String,
}

impl Pc {
    fn new(address: &str) -> Pc {
        Pc {
            address: address.to_string(),
            name: String::new(),
            paired: false,
            reach: Reach::Unknown,
            running: 0,
            others: Vec::new(),
            id: String::new(),
            via: String::new(),
        }
    }

    /// The address to show, and how many more there are.
    pub fn addresses(&self) -> String {
        let shown = if self.via.is_empty() { &self.address } else { &self.via };
        match self.others.len() {
            0 => shown.clone(),
            n => format!("{shown} +{n} more"),
        }
    }

    pub fn label(&self) -> &str {
        if self.name.is_empty() { &self.address } else { &self.name }
    }
}

const HEADER: &str = "moonzero hosts 1";

/// `~/.config/moonzero/hosts`: a version line, then one PC a line, tab
/// separated. Written to a temp file beside it and renamed over it.
#[derive(Default)]
pub struct Pcs {
    pub list: Vec<Pc>,
    /// Set by the pair page: the PC whose apps to show once it closes.
    pub open_after_pairing: Option<String>,
    /// Set by the find page as it closes: the PC just added, for the home
    /// page to select and open (pairing, or its apps).
    pub open_next: Option<String>,
}

impl Pcs {
    pub fn load(&mut self) {
        self.list.clear();
        let Ok(text) = std::fs::read_to_string(config_dir().join("hosts")) else {
            return;
        };
        let mut lines = text.lines();
        // A later version's file: leave it alone and start fresh beside it.
        if lines.next() != Some(HEADER) {
            return;
        }
        for line in lines.take(64) {
            let mut f = line.split('\t');
            let address = f.next().unwrap_or("").to_string();
            if address.is_empty() || self.find(&address).is_some() {
                continue;
            }
            let name = f.next().unwrap_or("").to_string();
            let paired = f.next() == Some("1");
            // Since 0.11; earlier versions stop at the three before.
            let id = f.next().unwrap_or("").to_string();
            let others = f.next().unwrap_or("").split(',').filter(|a| !a.is_empty()).map(String::from).collect();
            self.list.push(Pc {
                name,
                paired,
                id,
                others,
                ..Pc::new(&address)
            });
        }
    }

    pub fn save(&self) -> io::Result<()> {
        let dir = config_dir();
        std::fs::create_dir_all(&dir)?;
        let _ = std::fs::set_permissions(&dir, std::fs::Permissions::from_mode(0o700));
        let path = dir.join("hosts");
        let tmp = dir.join("hosts.tmp");
        let mut out = String::from(HEADER);
        out.push('\n');
        let clean = |s: &str| s.replace(['\t', '\n', '\r'], " ");
        for pc in &self.list {
            out.push_str(&format!(
                "{}\t{}\t{}\t{}\t{}\n",
                clean(&pc.address),
                clean(&pc.name),
                if pc.paired { 1 } else { 0 },
                clean(&pc.id),
                clean(&pc.others.join(","))
            ));
        }
        let mut f = std::fs::OpenOptions::new()
            .write(true)
            .create(true)
            .truncate(true)
            .mode(0o600)
            .open(&tmp)?;
        f.write_all(out.as_bytes())?;
        f.sync_all()?;
        std::fs::rename(&tmp, &path)
    }

    pub fn find(&self, address: &str) -> Option<&Pc> {
        self.list.iter().find(|p| p.address == address)
    }

    pub fn find_mut(&mut self, address: &str) -> Option<&mut Pc> {
        self.list.iter_mut().find(|p| p.address == address)
    }

    pub fn add(&mut self, address: &str) {
        if self.find(address).is_none() {
            self.list.push(Pc::new(address));
        }
    }

    /// The PC that has this address, first or not.
    pub fn having(&self, address: &str) -> Option<&Pc> {
        self.list.iter().find(|p| p.address == address || p.others.iter().any(|a| a == address))
    }

    /// `--host` and the rest, for the helper to reach this PC by.
    pub fn host_args(&self, address: &str) -> Vec<String> {
        let mut v = vec!["--host".to_string(), address.to_string()];
        if let Some(pc) = self.find(address)
            && !pc.others.is_empty()
        {
            v.extend(["--also".into(), pc.others.join(","), "--id".into(), pc.id.clone()]);
        }
        v
    }

    /// The PC at `address` turned out to have this id. If another entry is
    /// the same PC, the two become one: the paired one, or the older, gets
    /// the other's addresses. Returns the address of the one left, and of
    /// the one gone.
    pub fn know(&mut self, address: &str, id: &str) -> Option<(String, String)> {
        let me = self.list.iter().position(|p| p.address == address)?;
        self.list[me].id = id.to_string();
        let twin = self.list.iter().enumerate().position(|(i, p)| i != me && p.id == id)?;
        let (a, b) = (me.min(twin), me.max(twin));
        let (keep, drop) = if self.list[b].paired && !self.list[a].paired { (b, a) } else { (a, b) };
        let gone = self.list.remove(drop);
        let left = &mut self.list[if drop < keep { keep - 1 } else { keep }];
        for x in std::iter::once(&gone.address).chain(&gone.others) {
            if *x != left.address && !left.others.contains(x) && left.others.len() < 7 {
                left.others.push(x.clone());
            }
        }
        if left.name.is_empty() {
            left.name = gone.name;
        }
        Some((left.address.clone(), gone.address))
    }

    pub fn remove(&mut self, address: &str) {
        self.list.retain(|p| p.address != address);
    }

    pub fn label(&self, address: &str) -> String {
        self.find(address).map_or(address, |p| p.label()).to_string()
    }

    /// Saves, and says so if it couldn't.
    pub fn save_or_warn(&self, cx: &mut Cx) {
        if let Err(e) = self.save() {
            eprintln!("moonzero: saving the list of PCs: {e}");
            cx.toast_tone(Tone::Warning, "Couldn't save the list of PCs");
        }
    }
}

/// The 16:9 sizes the PC can send. The panel is 320x170: a bigger stream is
/// sharper scaled down, and costs more to decode. 1600x900 and 1920x1080 are
/// for a TV, with the hardware decoder, which keeps up with about 1920x1080
/// at 30 fps: 1280x720 at 60 is as many pixels a second.
pub const SIZES: [(u32, u32, &str); 6] = [
    (320, 180, "320 x 180"),
    (640, 360, "640 x 360"),
    (854, 480, "854 x 480"),
    (1280, 720, "1280 x 720"),
    (1600, 900, "1600 x 900"),
    (1920, 1080, "1920 x 1080"),
];
/// Frames a second. Below 30 is for a desktop, not for games or video.
pub const FPS: [u32; 5] = [10, 15, 20, 30, 60];
/// Bitrates in kbps; 0 is automatic.
pub const RATES: [u32; 8] = [0, 500, 1000, 2000, 4000, 8000, 12000, 20000];

/// What the keys are when a stream starts. Fn+Space goes through them.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Start {
    Keyboard,
    Mouse,
    Air,
}

impl Start {
    pub const ALL: [Start; 3] = [Start::Keyboard, Start::Mouse, Start::Air];

    /// The helper's word, and the settings file's.
    pub fn word(self) -> &'static str {
        match self {
            Start::Keyboard => "keyboard",
            Start::Mouse => "mouse",
            Start::Air => "air",
        }
    }

    pub fn text(self) -> &'static str {
        match self {
            Start::Keyboard => "Keyboard",
            Start::Mouse => "Mouse",
            Start::Air => "Air mouse",
        }
    }
}

/// The most screens to go round.
pub const MAX_SCREENS: usize = 4;

/// The air mouse's speeds: the helper's word, and what the user sees.
pub const AIR: [(&str, &str); 4] = [("off", "Off"), ("slow", "Slow"), ("normal", "Normal"), ("fast", "Fast")];

/// Where the stream's sound plays: the helper's word, and what the user
/// sees. Auto follows the picture: the TV's sound on HDMI, else the
/// system's default. Built-in is the speaker, or headphones in the jack,
/// which the sound driver switches to by itself.
pub const OUTS: [(&str, &str); 5] = [
    ("auto", "Auto"),
    ("builtin", "Speaker / jack"),
    ("hdmi", "HDMI"),
    ("usb", "USB-C / USB"),
    ("bluetooth", "Bluetooth"),
];

/// Whether this CardputerZero has a gyro, for the air mouse. Linux shows
/// it as IIO files that anyone may read; the Lite has none.
pub fn has_gyro() -> bool {
    let root = std::env::var_os("MOONZERO_IIO").unwrap_or_else(|| "/sys/bus/iio/devices".into());
    std::fs::read_dir(root)
        .map(|d| d.flatten().any(|e| e.path().join("in_anglvel_x_raw").exists()))
        .unwrap_or(false)
}

/// Kept in the shared settings file, under "moonzero.".
pub struct StreamSettings {
    pub size: usize,
    pub fps: u32,
    /// Zoom where the pointer is, or where the last zoom was.
    pub zoom_pointer: bool,
    /// How many screens the PC has, and whether its first is the rightmost.
    pub screens: usize,
    pub first_right: bool,
    pub rate: usize,
    pub fill: bool,
    pub sound: bool,
    pub pc_sound: bool,
    /// An index into OUTS.
    pub out: usize,
    /// The VideoCore's decoder, where it answers; else software.
    pub hw: bool,
    /// Start on the TV through HDMI, when one is plugged in.
    pub hdmi: bool,
    /// The stream's numbers over the picture.
    pub stats: bool,
    /// Nothing goes to the PC.
    pub watch_only: bool,
    /// Leaving a stream quits its game on the PC.
    pub quit_on_leave: bool,
    pub start: Start,
    /// An index into AIR.
    pub air: usize,
}

impl Default for StreamSettings {
    fn default() -> Self {
        StreamSettings {
            size: 1,
            fps: 30,
            rate: 0,
            fill: true,
            sound: true,
            pc_sound: false,
            out: 0,
            hw: true,
            hdmi: false,
            stats: false,
            watch_only: false,
            quit_on_leave: false,
            start: Start::Keyboard,
            air: 2,
            zoom_pointer: true,
            screens: 2,
            first_right: false,
        }
    }
}

impl StreamSettings {
    pub fn load(&mut self, cx: &mut Cx) {
        let s = cx.settings();
        if let Some(v) = s.get_str("moonzero.size")
            && let Some(i) = SIZES.iter().position(|(w, h, _)| v == format!("{w}x{h}"))
        {
            self.size = i;
        }
        if let Some(v) = s.get_int("moonzero.fps") {
            self.fps = FPS.into_iter().find(|&f| i64::from(f) == v).unwrap_or(30);
        }
        if let Some(v) = s.get_int("moonzero.bitrate") {
            self.rate = RATES.iter().position(|&r| i64::from(r) == v).unwrap_or(0);
        }
        if let Some(v) = s.get_bool("moonzero.fill") {
            self.fill = v;
        }
        if let Some(v) = s.get_bool("moonzero.sound") {
            self.sound = v;
        }
        if let Some(v) = s.get_bool("moonzero.pc_sound") {
            self.pc_sound = v;
        }
        if let Some(v) = s.get_str("moonzero.sound_out") {
            self.out = OUTS.iter().position(|(w, _)| *w == v).unwrap_or(0);
        }
        if let Some(v) = s.get_bool("moonzero.hdmi") {
            self.hdmi = v;
        }
        if let Some(v) = s.get_bool("moonzero.stats") {
            self.stats = v;
        }
        if let Some(v) = s.get_bool("moonzero.watch_only") {
            self.watch_only = v;
        }
        if let Some(v) = s.get_bool("moonzero.quit_on_leave") {
            self.quit_on_leave = v;
        }
        if let Some(v) = s.get_bool("moonzero.hw") {
            self.hw = v;
        }
        if let Some(v) = s.get_str("moonzero.start") {
            self.start = Start::ALL.into_iter().find(|m| m.word() == v).unwrap_or(Start::Keyboard);
        } else if s.get_bool("moonzero.mouse") == Some(true) {
            self.start = Start::Mouse; // 0.1's setting
        }
        if let Some(v) = s.get_bool("moonzero.zoom_pointer") {
            self.zoom_pointer = v;
        }
        if let Some(v) = s.get_str("moonzero.screens") {
            self.screens = v.parse().unwrap_or(2).clamp(1, MAX_SCREENS);
        }
        if let Some(v) = s.get_bool("moonzero.first_screen_right") {
            self.first_right = v;
        }
        if let Some(v) = s.get_str("moonzero.air") {
            self.air = AIR.iter().position(|(w, _)| *w == v).unwrap_or(2);
        }
    }

    pub fn save(&self, cx: &mut Cx) {
        let (w, h, _) = SIZES[self.size];
        let s = cx.settings();
        s.set_str("moonzero.size", &format!("{w}x{h}"));
        s.set_int("moonzero.fps", i64::from(self.fps));
        s.set_int("moonzero.bitrate", i64::from(RATES[self.rate]));
        s.set_bool("moonzero.fill", self.fill);
        s.set_bool("moonzero.sound", self.sound);
        s.set_bool("moonzero.pc_sound", self.pc_sound);
        s.set_str("moonzero.sound_out", OUTS[self.out].0);
        s.set_bool("moonzero.hdmi", self.hdmi);
        s.set_bool("moonzero.stats", self.stats);
        s.set_bool("moonzero.watch_only", self.watch_only);
        s.set_bool("moonzero.quit_on_leave", self.quit_on_leave);
        s.set_bool("moonzero.hw", self.hw);
        s.set_str("moonzero.start", self.start.word());
        s.set_bool("moonzero.zoom_pointer", self.zoom_pointer);
        s.set_str("moonzero.screens", &self.screens.to_string());
        s.set_bool("moonzero.first_screen_right", self.first_right);
        s.set_str("moonzero.air", AIR[self.air].0);
    }

    pub fn size_text(&self) -> &'static str {
        SIZES[self.size].2
    }

    pub fn rate_text(&self) -> String {
        match RATES[self.rate] {
            0 => "Auto".into(),
            r if r < 1000 => format!("{r} kbps"),
            r => format!("{} Mbps", r / 1000),
        }
    }
}

/// The tests' stand-in helper is one file: one test at a time.
#[cfg(test)]
pub fn helper_lock() -> std::sync::MutexGuard<'static, ()> {
    static HELPER: std::sync::Mutex<()> = std::sync::Mutex::new(());
    HELPER.lock().unwrap_or_else(|e| e.into_inner())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn pcs(rows: &[(&str, &str, bool)]) -> Pcs {
        let mut p = Pcs::default();
        for (address, id, paired) in rows {
            p.list.push(Pc { id: id.to_string(), paired: *paired, ..Pc::new(address) });
        }
        p
    }

    #[test]
    fn one_pc_at_two_addresses_becomes_one_entry() {
        let mut p = pcs(&[("192.168.1.5", "A", false), ("10.0.0.9", "B", true), ("100.64.0.5", "", true)]);
        // The paired one stays, whichever came first: its key is kept by it.
        assert_eq!(p.know("100.64.0.5", "A"), Some(("100.64.0.5".into(), "192.168.1.5".into())));
        assert_eq!(p.list.len(), 2);
        assert_eq!(p.having("192.168.1.5").unwrap().address, "100.64.0.5");
        assert_eq!(
            p.host_args("100.64.0.5"),
            ["--host", "100.64.0.5", "--also", "192.168.1.5", "--id", "A"]
        );
        assert_eq!(p.host_args("10.0.0.9"), ["--host", "10.0.0.9"]);
        assert_eq!(p.know("100.64.0.5", "A"), None, "once is enough");
        // A name joins too, and the unpaired newcomer goes.
        p.add("gamer.local");
        assert_eq!(p.know("gamer.local", "A"), Some(("100.64.0.5".into(), "gamer.local".into())));
        assert_eq!(p.find("100.64.0.5").unwrap().others, ["192.168.1.5", "gamer.local"]);
    }

    #[test]
    fn helper_lines_split_into_verb_and_args() {
        assert_eq!(parse_line("mz app 1\tDesktop"), Some(("app", "1\tDesktop")));
        assert_eq!(parse_line("mz ready"), Some(("ready", "")));
        assert_eq!(parse_line("moonzero-gs: a log line"), None);
        assert_eq!(parse_line("mz "), None);
    }
}
