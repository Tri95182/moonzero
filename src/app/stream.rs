//! The stream page.
//!
//! moonzero-gs, the C++ helper, runs the stream as this page's job: it
//! decodes the PC's video onto the panel and plays its sound. This page
//! gives it the screen (`hold_screen`) once the stream is up, and passes it
//! every key, its press, repeat and release, over a socket pair: the SDK
//! owns the keyboard, and a raw-key page gets every key as it is. Esc ends
//! the stream: the page closes, and the SDK sends the helper SIGTERM.
//!
//! The helper also reads keyboards, mice and gamepads plugged in (the
//! `keyboard` permission on Gh0st OS), and takes Ctrl+Alt+M (mode),
//! Ctrl+Alt+= and - (zoom), Ctrl+Alt+V (move the zoomed part), Ctrl+Alt+S
//! (next screen), Ctrl+Alt+I (its numbers), Ctrl+Alt+E (follow the mouse to the next), Ctrl+Alt+N
//! (the panel or HDMI) and Ctrl+Alt+Shift+Q (end) from any keyboard. It says
//! `mz input K M P` (how many keyboards, mice, pads), `mz mouse-back` (a
//! mouse's middle or side button) and `mz hdmi 1|0`.
//!
//! The lines it sends, one a key:
//!
//! ```text
//! d CODE CHAR   pressed: Linux input code, and the character it types (0: none)
//! r CODE CHAR   repeated while held
//! u CODE        released
//! x             let go of every key and button
//! mode          keyboard -> mouse -> air mouse (if on) -> keyboard
//! zoom in|out   closer by a step (3:1, 2:1, 1:1), or back by one
//! pan           the direction keys move the zoomed part while Fn is held, as
//!               they do after a zoom; without Fn, until the next pan
//! hdmi          the panel or a TV through HDMI
//! show 1|0      draw the stream on the panel, or stop while the app draws
//! ```
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later

use crate::store::{self, AIR, SIZES, RATES, Shared};
use gh0st_app::prelude::*;
use gh0st_app::{KeyState, RawKey, codes};
use std::os::fd::{AsRawFd, FromRawFd, OwnedFd};
use std::time::{Duration, Instant};

const MODE: u32 = 1;
const ZOOM_IN: u32 = 2;
const ZOOM_OUT: u32 = 3;
const PAN: u32 = 4;

#[derive(Clone, Copy, PartialEq, Eq)]
enum Phase {
    Connecting,
    Streaming,
    Failed,
}

pub struct Stream {
    st: Shared,
    address: String,
    app_id: i64,
    title: String,
    phase: Phase,
    stage: String,
    error: String,
    end: String,
    /// The helper draws on the panel.
    held: bool,
    /// Fn is down, from its own press and release: the SDK stops saying so
    /// after 10 s.
    fn_down: bool,
    unpaired: bool,
    job: Option<Job>,
    /// Ours: keys and commands to the helper.
    keys: Option<OwnedFd>,
    /// The helper's end, until it has started with its own copy.
    theirs: Option<OwnedFd>,
    /// Mice plugged in, as the helper counts them.
    mice: u32,
    /// When a mouse's middle or side button last went down.
    mouse_back: Option<Instant>,
    /// An Esc waiting to see whether it was the mouse's (see `back`).
    esc: Option<(Timer, Instant)>,
}

impl Stream {
    pub fn new(st: Shared, address: String, app_id: i64, title: String) -> Stream {
        Stream {
            st,
            address,
            app_id,
            title,
            phase: Phase::Connecting,
            stage: String::new(),
            error: String::new(),
            end: String::new(),
            held: false,
            fn_down: false,
            unpaired: false,
            job: None,
            keys: None,
            theirs: None,
            mice: 0,
            mouse_back: None,
            esc: None,
        }
    }

    /// Whether an Esc at `at` came with a mouse's middle or side button:
    /// one went down shortly before it, or any time since.
    fn esc_was_mouse(&self, at: Instant) -> bool {
        self.mouse_back
            .is_some_and(|m| m >= at || at.duration_since(m) < Duration::from_millis(500))
    }

    fn fail(&mut self, why: &str) {
        self.error = why.to_string();
        self.phase = Phase::Failed;
        self.keys = None;
        self.theirs = None;
    }

    /// A line to the helper. A full socket drops it: the helper is behind,
    /// and a late key would be worse than a lost one.
    fn send(&self, line: &str) {
        let Some(fd) = &self.keys else {
            return;
        };
        loop {
            // SAFETY: sends from a live buffer on our own socket.
            let r = unsafe {
                libc::send(
                    fd.as_raw_fd(),
                    line.as_ptr().cast(),
                    line.len(),
                    libc::MSG_NOSIGNAL | libc::MSG_DONTWAIT,
                )
            };
            if r >= 0 || std::io::Error::last_os_error().kind() != std::io::ErrorKind::Interrupted {
                return;
            }
        }
    }

    /// The user ends the stream, rather than the connection or the OS.
    fn leaving(&self) {
        let mut st = self.st.borrow_mut();
        if st.stream.quit_on_leave && self.phase == Phase::Streaming {
            st.quit_game = Some(self.address.clone());
        }
    }

    fn show(&mut self, cx: &mut Cx) {
        cx.hold_screen(true);
        self.held = true;
        self.send("show 1\n");
    }

    /// Takes the screen back, so Help can show, and lets go of the PC's keys.
    fn hide(&mut self, cx: &mut Cx) {
        self.send("x\n");
        self.send("show 0\n");
        cx.hold_screen(false);
        self.held = false;
        self.fn_down = false;
    }

    fn ended(&mut self, code: Option<i32>, cx: &mut Cx) {
        self.job = None;
        if self.held {
            cx.hold_screen(false);
        }
        self.held = false;
        self.fn_down = false;
        cx.keep_awake(false);
        self.keys = None;
        self.theirs = None;
        if self.unpaired {
            let mut st = self.st.borrow_mut();
            if let Some(pc) = st.pcs.find_mut(&self.address) {
                pc.paired = false;
            }
            st.pcs.save_or_warn(cx);
        }
        if self.error.is_empty() && code != Some(0) && self.end.is_empty() {
            self.error = if self.phase == Phase::Streaming {
                "The stream stopped unexpectedly".into()
            } else {
                "The stream helper didn't start".into()
            };
        }
        if !self.error.is_empty() {
            self.phase = Phase::Failed;
            cx.sound(Sound::Error);
            return;
        }
        // It ended by itself (the app quit on the PC): say why and go back
        // to the apps.
        if !self.end.is_empty() && self.end != "stopped" {
            let why = self.end.clone();
            cx.toast(&why);
        }
        if self.end == "stopped" {
            self.leaving(); // Ctrl+Alt+Shift+Q
        }
        cx.back();
    }
}

/// A connected pair of stream sockets, both close-on-exec.
fn socket_pair() -> std::io::Result<(OwnedFd, OwnedFd)> {
    let mut fds = [0; 2];
    // SAFETY: socketpair fills two fds we then own.
    let r = unsafe { libc::socketpair(libc::AF_UNIX, libc::SOCK_STREAM | libc::SOCK_CLOEXEC, 0, fds.as_mut_ptr()) };
    if r != 0 {
        return Err(std::io::Error::last_os_error());
    }
    // SAFETY: both fds are new and ours alone.
    Ok(unsafe { (OwnedFd::from_raw_fd(fds[0]), OwnedFd::from_raw_fd(fds[1])) })
}

impl Page for Stream {
    fn title(&self) -> &str {
        &self.title
    }

    fn icon(&self) -> &str {
        "play"
    }

    fn about(&self) -> &str {
        "Esc ends the stream, and so do Ctrl+Alt+Shift+Q on any keyboard and \
         Start+Select+LB+RB on a gamepad.\n\n\
         Keyboard: every key goes to the PC, held as long as you hold it. Fn+Esc \
         sends Esc. Fn and F Z X C are the arrows, Fn and 1 to 0 are F1 to F10.\n\n\
         Mouse: the arrows (Fn and F Z X C), or F Z X C alone, move the pointer while \
         held, faster with Shift. Space or Enter is the left button (hold it to drag), \
         Bksp the right one, P the middle one. R and V scroll.\n\n\
         Air mouse: turn the CardputerZero to move the pointer, as you'd point a \
         remote. Hold D to keep the pointer still while you turn back. The buttons \
         and keys are the mouse's. It needs the standard CardputerZero's gyro.\n\n\
         Fn+Space or Ctrl+Alt+M switches: keyboard, mouse, air mouse.\n\n\
         Fn+T zooms in a step, Fn+G zooms out (Ctrl+Alt+= and Ctrl+Alt+- on other \
         keyboards). The picture follows the pointer, so move it in a mouse mode. Keep \
         Fn held after Fn+T, Fn+G or Fn+V, and F Z X C move only the picture, in any \
         mode, until you let go of Fn. A bigger Size in Stream settings shows more detail.\n\n\
         A PC with more than one screen: Ctrl+Alt+S shows the next one and puts \
         the pointer on it. Ctrl+Alt+E follows the mouse: push the pointer on past \
         the left or right edge, and the next screen comes. Ctrl+Alt+E again stops that; games \
         that turn the view with the mouse want it off. Needs Sunshine on the PC, and PC \
         screens set in Stream settings. A screen Sunshine gets no picture of is left out.\n\n\
         Ctrl+Alt+I shows the stream's numbers: frames a second of those asked for and \
         the data they take; NET, the time to the PC and back, and the frames lost on the \
         way; PC and DECODE, the time a frame takes there and here.\n\n\
         Ctrl+Alt+N moves the picture to a TV on the HDMI port, and back. With Sound \
         out on Auto, the sound goes with it.\n\n\
         A keyboard, mouse or gamepad plugged in goes to the PC as it is, Esc \
         included. On Gh0st OS, allow moonzero every input device when asked."
    }

    // The whole screen, no menu: every key but Esc goes to the PC.
    // None while connecting too: from "ready" on nothing is drawn here, so a
    // bar the shell lays over the app would never be told to go, and would
    // cover the top of the picture.
    fn bars(&self) -> Bars {
        if matches!(self.phase, Phase::Connecting | Phase::Streaming) {
            Bars::none().no_menu()
        } else {
            Bars::top().no_menu()
        }
    }

    fn raw_keys(&self) -> bool {
        self.phase == Phase::Streaming && self.held
    }

    fn commands(&self, c: &mut Commands) {
        c.group("Stream");
        c.add(Command::action(MODE, "Keyboard, mouse or air mouse").keys("Fn+Space").keys_only());
        c.add(Command::action(ZOOM_IN, "Zoom in").keys("Fn+t").keys_only());
        c.add(Command::action(ZOOM_OUT, "Zoom out").keys("Fn+g").keys_only());
        c.add(Command::action(PAN, "Move the zoomed part").keys("Fn+v").keys_only());
    }

    fn start(&mut self, cx: &mut Cx) {
        let (ours, theirs) = match socket_pair() {
            Ok(p) => p,
            Err(_) => return self.fail("Couldn't start the stream"),
        };
        // The helper inherits its end. The SDK starts the job once this hook
        // returns, so ours closes at the job's first word.
        // SAFETY: clears close-on-exec on an fd we own.
        unsafe { libc::fcntl(theirs.as_raw_fd(), libc::F_SETFD, 0) };
        let st = self.st.borrow();
        let s = &st.stream;
        let (w, h, _) = SIZES[s.size];
        let mut args = vec![store::helper_path(), "stream".to_string()];
        args.extend(st.pcs.host_args(&self.address));
        args.extend([
            "--app".into(),
            self.app_id.to_string(),
            "--size".into(),
            format!("{w}x{h}"),
            "--fps".into(),
            s.fps.to_string(),
            "--bitrate".into(),
            RATES[s.rate].to_string(),
            "--fit".into(),
            if s.fill { "fill" } else { "whole" }.into(),
            "--sound".into(),
            if s.sound { "1" } else { "0" }.into(),
            "--pc-sound".into(),
            if s.pc_sound { "1" } else { "0" }.into(),
            "--mode".into(),
            s.start.word().into(),
            "--air".into(),
            AIR[s.air].0.into(),
            "--zoom-at".into(),
            if s.zoom_pointer { "pointer" } else { "last" }.into(),
            "--screens".into(),
            s.screens.to_string(),
            "--first-screen".into(),
            if s.first_right { "right" } else { "left" }.into(),
            "--hdmi".into(),
            if s.hdmi { "1" } else { "0" }.into(),
            "--sound-out".into(),
            store::OUTS[s.out].0.into(),
            "--hw".into(),
            if s.hw { "1" } else { "0" }.into(),
            "--stats".into(),
            if s.stats { "1" } else { "0" }.into(),
            "--watch-only".into(),
            if s.watch_only { "1" } else { "0" }.into(),
            "--keys-fd".into(),
            theirs.as_raw_fd().to_string(),
        ]);
        drop(st);
        let argv: Vec<&str> = args.iter().map(String::as_str).collect();
        self.job = Some(cx.spawn(&argv));
        self.keys = Some(ours);
        self.theirs = Some(theirs);
        cx.keep_awake(true);
    }

    fn stop(&mut self, cx: &mut Cx) {
        self.send("x\n");
        if self.held {
            cx.hold_screen(false);
        }
        self.held = false;
        self.fn_down = false;
        cx.keep_awake(false);
        self.keys = None;
        self.theirs = None;
    }

    // Going behind (Fn+Tab, the lock, a dark screen) ends the stream: the OS
    // stops the app there, and the PC would drop it anyway.
    fn front(&mut self, front: bool, cx: &mut Cx) {
        if !front && matches!(self.phase, Phase::Connecting | Phase::Streaming) {
            self.send("x\n");
            cx.back();
        }
    }

    // Esc. With a mouse plugged in on Gh0st OS, the shell taps Esc for the
    // mouse's middle and side buttons, which belong to the PC: the helper
    // reads the mouse too and says when one went down. So an Esc waits a
    // moment, and ends the stream only if no such press came with it.
    fn back(&mut self, cx: &mut Cx) -> bool {
        if self.fn_down && self.raw_keys() {
            // Fn+Esc, the Esc key itself, after 10 s of Fn: see `raw`.
            self.send(&format!("d {0} 0\nu {0}\n", codes::ESC));
            return false;
        }
        if self.phase != Phase::Streaming || self.mice == 0 {
            self.leaving();
            return true;
        }
        let now = Instant::now();
        if self.esc_was_mouse(now) {
            return false;
        }
        if self.esc.is_none() {
            self.esc = Some((cx.after(150), now));
        }
        false
    }

    fn timer(&mut self, timer: Timer, cx: &mut Cx) {
        let Some((t, at)) = self.esc else {
            return;
        };
        if t != timer {
            return;
        }
        self.esc = None;
        if !self.esc_was_mouse(at) {
            self.send("x\n");
            self.leaving();
            cx.back();
        }
    }

    // The shell's mouse over the page, on Gh0st OS: a click or the wheel
    // here would act as keys. The PC has the mouse; the page takes them.
    fn pointer(&mut self, _: &Pointer, _: &mut Cx) -> bool {
        self.phase == Phase::Streaming
    }

    // Help comes over the page: let go of the PC's keys and show it.
    fn covered(&mut self, cx: &mut Cx) {
        if self.phase == Phase::Streaming && self.held {
            self.hide(cx);
        }
    }

    fn raw(&mut self, key: &RawKey, cx: &mut Cx) {
        if matches!(key.code, codes::FN | codes::FN_M5) {
            self.fn_down = key.state != KeyState::Release;
        } else if self.fn_down && !key.fn_ && key.state != KeyState::Release {
            // Held for 10 s, Fn no longer counts for the SDK, and its
            // shortcuts come here as plain keys.
            let id = match key.code {
                codes::SPACE => Some(MODE),
                20 => Some(ZOOM_IN),  // T
                34 => Some(ZOOM_OUT), // G
                47 => Some(PAN),      // V
                _ => None,
            };
            if let Some(id) = id {
                if key.state == KeyState::Press {
                    self.command(id, Step::Run, cx);
                }
                return;
            }
        }
        let ch = key.text.map_or(0, u32::from);
        let line = match key.state {
            KeyState::Press => format!("d {} {ch}\n", key.code),
            KeyState::Repeat => format!("r {} {ch}\n", key.code),
            KeyState::Release => format!("u {}\n", key.code),
        };
        self.send(&line);
    }

    // Keys while the stream is behind Help: the first one brings it back.
    fn key(&mut self, _: Key, cx: &mut Cx) {
        if self.phase == Phase::Streaming && !self.held {
            self.show(cx);
        }
    }

    fn command(&mut self, id: u32, _: Step, cx: &mut Cx) {
        if self.phase != Phase::Streaming {
            return;
        }
        if !self.held {
            self.show(cx);
        }
        match id {
            MODE => self.send("mode\n"),
            ZOOM_IN => self.send("zoom in\n"),
            ZOOM_OUT => self.send("zoom out\n"),
            PAN => self.send("pan\n"),
            _ => {}
        }
    }

    fn job(&mut self, job: Job, event: JobEvent, cx: &mut Cx) {
        if self.job != Some(job) {
            return;
        }
        self.theirs = None; // the helper runs, with its own copy
        let line = match event {
            JobEvent::Done(code) => return self.ended(code, cx),
            JobEvent::Line(l) => l,
            _ => return,
        };
        let Some((verb, args)) = store::parse_line(&line) else {
            store::log_line(&line);
            return;
        };
        match verb {
            "stage" => self.stage = args.to_string(),
            "ready" => {
                self.phase = Phase::Streaming;
                self.show(cx);
            }
            "error" => self.error = args.to_string(),
            "end" => self.end = args.to_string(),
            "unpaired" => self.unpaired = true,
            "input" => self.mice = args.split(' ').nth(1).and_then(|m| m.parse().ok()).unwrap_or(0),
            "mouse-back" => self.mouse_back = Some(Instant::now()),
            "note" => eprintln!("moonzero: {args}"),
            _ => {}
        }
    }

    fn draw(&self, ui: &mut Ui) {
        match self.phase {
            Phase::Connecting => {
                let note = if self.stage.is_empty() { "Connecting to the PC" } else { &self.stage };
                ui.notice("monitor", None, &format!("Starting {}", self.title), note, &[("Esc", "cancel")]);
            }
            Phase::Streaming => {
                ui.notice("pause", None, "Stream paused", "Any key goes back to it.", &[("Esc", "end it")]);
            }
            Phase::Failed => {
                ui.notice(
                    "triangle-alert",
                    Some(Tone::Warning),
                    "The stream stopped",
                    &self.error,
                    &[("Esc", "back")],
                );
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use gh0st_app::testing::Driver;
    use std::os::unix::fs::PermissionsExt;
    use store::helper_lock;

    /// The shell lays the top bar over the app until the app says it is gone.
    #[test]
    fn the_shells_bar_is_off_the_stream() {
        let _one = helper_lock();
        let helper = store::helper_path();
        std::fs::write(&helper, "#!/bin/sh\necho 'mz ready'\nexec sleep 5\n").unwrap();
        std::fs::set_permissions(&helper, std::fs::Permissions::from_mode(0o755)).unwrap();

        let mut d = Driver::new(Stream::new(store::shared(), "pc".into(), 1, "Desktop".into()));
        // A shell that draws the top bar over the app.
        d.listen().shell_hello(&["5", "bar"]);
        d.wait(100).jobs(1000).wait(500);
        let bars: Vec<String> = d.heard().into_iter().filter(|m| m.starts_with("bar")).collect();
        assert_eq!(bars.last().map(String::as_str), Some("bar 0"), "{bars:?}");
    }

    /// A stream whose helper is a script that writes down what it is told.
    #[test]
    fn a_long_held_fn_still_zooms() {
        let _one = helper_lock();
        let helper = store::helper_path();
        let heard = format!("{helper}.heard");
        let script = format!(
            "#!/bin/bash\necho 'mz ready'\nexec timeout 20 cat <&\"${{@: -1}}\" > '{heard}'\n"
        );
        std::fs::write(&helper, script).unwrap();
        std::fs::set_permissions(&helper, std::fs::Permissions::from_mode(0o755)).unwrap();

        let mut d = Driver::new(Stream::new(store::shared(), "pc".into(), 1, "Desktop".into()));
        d.wait(100).jobs(1000).wait(500);

        d.keys("down fn\nt").wait(11_000).keys("t\ng\nv\nspace\nx\nup fn\nt");
        d.jobs(300);
        let got = std::fs::read_to_string(&heard).unwrap();
        // Not the releases: those of the shortcuts go along, to no effect.
        let got: Vec<&str> = got.lines().filter(|l| !l.starts_with("u ")).collect();
        let want = ["show 1", "d 464 0", "zoom in", "zoom in", "zoom out", "pan", "mode", "d 45 120", "d 20 116"];
        assert_eq!(got, want);
    }
}
