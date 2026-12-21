//! Pairing. moonzero picks a PIN and shows it; the user types it into
//! Sunshine's web page on the PC. The PIN proves to both sides that they
//! talk to each other, and the helper keeps the PC's certificate from then
//! on.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later

use crate::store::{self, Reach, Shared};
use gh0st_app::prelude::*;

const RETRY: u32 = 1;

#[derive(Clone, Copy, PartialEq, Eq)]
enum Phase {
    Starting,
    Waiting,
    Failed,
}

pub struct Pair {
    st: Shared,
    address: String,
    label: String,
    pin: String,
    phase: Phase,
    stage: String,
    error: String,
    paired: bool,
    job: Option<Job>,
}

impl Pair {
    pub fn new(st: Shared, address: String) -> Pair {
        let label = st.borrow().pcs.label(&address);
        Pair {
            st,
            address,
            label,
            pin: String::new(),
            phase: Phase::Starting,
            stage: String::new(),
            error: String::new(),
            paired: false,
            job: None,
        }
    }

    fn run(&mut self, cx: &mut Cx) {
        self.pin = new_pin();
        self.phase = Phase::Starting;
        self.stage.clear();
        self.error.clear();
        self.paired = false;
        let helper = store::helper_path();
        self.job = Some(cx.spawn(&[&helper, "pair", "--host", &self.address, "--pin", &self.pin]));
    }

    fn done(&mut self, cx: &mut Cx) {
        self.job = None;
        if self.paired {
            {
                let mut st = self.st.borrow_mut();
                if let Some(pc) = st.pcs.find_mut(&self.address) {
                    pc.paired = true;
                    pc.reach = Reach::Online;
                }
                st.pcs.save_or_warn(cx);
                st.pcs.open_after_pairing = Some(self.address.clone());
            }
            cx.toast_tone(Tone::Ok, "Paired");
            cx.sound(Sound::Notice);
            cx.done();
            return;
        }
        self.phase = Phase::Failed;
        if self.error.is_empty() {
            self.error = "Pairing stopped".into();
        }
        cx.sound(Sound::Error);
    }
}

/// Four random digits, from the kernel's random source.
fn new_pin() -> String {
    let mut b = [0u8; 8];
    // SAFETY: getrandom fills the buffer it is given, up to its length.
    let n = unsafe { libc::getrandom(b.as_mut_ptr().cast(), b.len(), 0) };
    if n != b.len() as isize {
        // Never seen; fall back on the clock rather than fail.
        let t = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map_or(0, |d| d.subsec_nanos());
        b = u64::from(t).wrapping_mul(0x9E37_79B9_7F4A_7C15).to_le_bytes();
    }
    format!("{:04}", u64::from_le_bytes(b) % 10_000)
}

impl Page for Pair {
    fn title(&self) -> &str {
        "Pair"
    }

    fn icon(&self) -> &str {
        "key-round"
    }

    fn context(&self) -> Option<&str> {
        Some(&self.label)
    }

    fn about(&self) -> &str {
        "Pairing lets this device stream from the PC.\n\n\
         On the PC, open Sunshine's web page (https://localhost:47990), choose PIN, \
         and type the PIN shown here with any name for this device. Apollo has the same \
         page.\n\nEsc stops pairing."
    }

    fn bars(&self) -> Bars {
        if self.phase == Phase::Failed {
            Bars::top().chip(5, Chip::new("rotate-cw", "Retry").runs(RETRY))
        } else {
            Bars::top()
        }
    }

    fn commands(&self, c: &mut Commands) {
        c.add(Command::action(RETRY, "Try again").keys("r").enabled(self.phase == Phase::Failed));
    }

    fn start(&mut self, cx: &mut Cx) {
        self.run(cx);
    }

    fn command(&mut self, id: u32, _: Step, cx: &mut Cx) {
        if id == RETRY && self.phase == Phase::Failed {
            self.run(cx);
        }
    }

    fn job(&mut self, job: Job, event: JobEvent, cx: &mut Cx) {
        if self.job != Some(job) {
            return;
        }
        let line = match event {
            JobEvent::Done(_) => return self.done(cx),
            JobEvent::Line(l) => l,
            _ => return,
        };
        let Some((verb, args)) = store::parse_line(&line) else {
            store::log_line(&line);
            return;
        };
        match verb {
            "stage" => self.stage = args.to_string(),
            "pairing" => self.phase = Phase::Waiting,
            "paired" => self.paired = true,
            "error" => self.error = args.to_string(),
            "host" if !args.is_empty() => {
                self.label = args.to_string();
                let mut st = self.st.borrow_mut();
                if let Some(pc) = st.pcs.find_mut(&self.address)
                    && pc.name != args
                {
                    pc.name = args.to_string();
                    st.pcs.save_or_warn(cx);
                }
            }
            _ => {}
        }
    }

    fn draw(&self, ui: &mut Ui) {
        match self.phase {
            Phase::Starting => {
                let note = if self.stage.is_empty() { "Asking the PC" } else { &self.stage };
                ui.notice("key-round", None, "Getting ready", note, &[]);
            }
            Phase::Waiting => {
                ui.text("Type this PIN in Sunshine's web page on the PC, under PIN:");
                let spaced: Vec<String> = self.pin.chars().map(String::from).collect();
                ui.big(&spaced.join(" "));
            }
            Phase::Failed => {
                ui.notice(
                    "triangle-alert",
                    Some(Tone::Warning),
                    "Pairing didn't work",
                    &self.error,
                    &[("5", "try again")],
                );
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_pin_is_four_digits() {
        for _ in 0..50 {
            let p = new_pin();
            assert_eq!(p.len(), 4);
            assert!(p.chars().all(|c| c.is_ascii_digit()));
        }
    }
}
