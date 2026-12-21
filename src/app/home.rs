//! The first page: the user's PCs.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later

use crate::apps::Apps;
use crate::pair::Pair;
use crate::settings::SettingsPage;
use crate::store::{self, Reach, Shared};
use gh0st_app::prelude::*;
use std::collections::HashMap;

const ADD: u32 = 1;
const CHECK: u32 = 2;
const FORGET: u32 = 3;
const SETTINGS: u32 = 4;
const ASK_ADDRESS: u32 = 10;

pub struct Home {
    st: Shared,
    list: List,
    /// The checks in flight, and the PC each one asks.
    checks: HashMap<Job, String>,
}

impl Home {
    pub fn new() -> Home {
        Home {
            st: store::shared(),
            list: List::new(),
            checks: HashMap::new(),
        }
    }

    fn any(&self) -> bool {
        !self.st.borrow().pcs.list.is_empty()
    }

    fn selected(&self) -> Option<String> {
        let st = self.st.borrow();
        st.pcs.list.get(self.list.selected()).map(|p| p.address.clone())
    }

    fn open(&mut self, address: String, cx: &mut Cx) {
        let paired = self.st.borrow().pcs.find(&address).is_some_and(|p| p.paired);
        if paired {
            cx.push(Apps::new(self.st.clone(), address));
        } else {
            cx.push(Pair::new(self.st.clone(), address));
        }
    }

    fn add(&self, cx: &mut Cx) {
        let d = Dialog::text("Add a PC", "IP address or name")
            .line("The PC runs Sunshine or Apollo, on this network.")
            .yes("add");
        cx.ask(ASK_ADDRESS, d);
    }

    fn added(&mut self, text: &str, cx: &mut Cx) {
        let address = text.trim().to_string();
        if !plausible_address(&address) {
            cx.toast_tone(Tone::Warning, "That isn't an address");
            return;
        }
        {
            let mut st = self.st.borrow_mut();
            if st.pcs.find(&address).is_none() {
                st.pcs.add(&address);
                st.pcs.save_or_warn(cx);
            }
            let n = st.pcs.list.len();
            self.list.set_len(n);
            if let Some(i) = st.pcs.list.iter().position(|p| p.address == address) {
                self.list.select(i);
            }
        }
        cx.push(Pair::new(self.st.clone(), address));
    }

    fn forget(&mut self, cx: &mut Cx) {
        let Some(address) = self.selected() else {
            return;
        };
        let label = self.st.borrow().pcs.label(&address);
        // The helper deletes the PC's pinned certificate.
        let helper = store::helper_path();
        cx.spawn(&[&helper, "forget", "--host", &address]);
        let mut st = self.st.borrow_mut();
        st.pcs.remove(&address);
        st.pcs.save_or_warn(cx);
        self.list.set_len(st.pcs.list.len());
        cx.toast(&format!("Forgot {label}"));
    }

    fn check_all(&mut self, cx: &mut Cx) {
        let helper = store::helper_path();
        let addresses: Vec<String> = self.st.borrow().pcs.list.iter().map(|p| p.address.clone()).collect();
        for address in addresses {
            if self.checks.values().any(|a| *a == address) {
                continue;
            }
            if let Some(pc) = self.st.borrow_mut().pcs.find_mut(&address)
                && pc.reach == Reach::Unknown
            {
                pc.reach = Reach::Checking;
            }
            let job = cx.spawn(&[&helper, "info", "--host", &address]);
            self.checks.insert(job, address);
        }
    }

    fn checked(&mut self, address: &str, event: JobEvent, cx: &mut Cx) {
        let mut st = self.st.borrow_mut();
        let Some(pc) = st.pcs.find_mut(address) else {
            return;
        };
        let line = match event {
            JobEvent::Done(_) => {
                if pc.reach == Reach::Checking {
                    pc.reach = Reach::Offline;
                }
                return;
            }
            JobEvent::Line(l) => l,
            _ => return,
        };
        let Some((verb, args)) = store::parse_line(&line) else {
            store::log_line(&line);
            return;
        };
        let mut changed = false;
        match verb {
            "online" => pc.reach = if args == "1" { Reach::Online } else { Reach::Offline },
            "host" if !args.is_empty() && args != pc.name => {
                pc.name = args.to_string();
                changed = true;
            }
            // "?": the PC didn't say; keep what we knew.
            "paired" if args == "1" || args == "0" => {
                let p = args == "1";
                changed = p != pc.paired;
                pc.paired = p;
            }
            "running" => pc.running = args.parse().unwrap_or(0),
            _ => {}
        }
        if changed {
            st.pcs.save_or_warn(cx);
        }
    }
}

/// An address as typed: a name, an IPv4 or IPv6 address, maybe a port.
fn plausible_address(s: &str) -> bool {
    !s.is_empty()
        && s.len() <= 253
        && s.chars()
            .all(|c| c.is_ascii_alphanumeric() || matches!(c, '.' | '-' | ':' | '[' | ']' | '_' | '%'))
}

impl Page for Home {
    fn title(&self) -> &str {
        "moonzero"
    }

    fn icon(&self) -> &str {
        "gamepad-2"
    }

    fn about(&self) -> &str {
        "Plays games and the desktop from your PC on this screen, with Moonlight's \
         GameStream protocol. The PC needs Sunshine or Apollo.\n\n\
         Add the PC by its IP address, then pair: moonzero shows a PIN that you type \
         into Sunshine's web page on the PC.\n\n\
         moonzero talks only to the PCs you add, on your network. It keeps their \
         addresses and its pairing keys in ~/.config/moonzero, readable only by you. \
         Nothing else leaves this device.\n\n\
         moonzero is free software under the GPL, version 3 or later. It is built on \
         moonlight-common-c by the Moonlight project."
    }

    fn bars(&self) -> Bars {
        let bars = Bars::top().chip(5, Chip::new("plus", "Add").runs(ADD));
        if !self.any() {
            return bars;
        }
        bars.chip(6, Chip::new("refresh-cw", "Check").runs(CHECK))
            .chip(7, Chip::new("trash-2", "Forget").runs(FORGET).danger().hold())
    }

    fn commands(&self, c: &mut Commands) {
        let any = self.any();
        c.group("PCs");
        c.add(Command::action(ADD, "Add a PC").keys("a").opens());
        c.add(Command::action(CHECK, "Check the PCs again").keys("r").enabled(any));
        c.add(Command::action(FORGET, "Forget this PC").keys("Del").enabled(any));
        c.group("Streaming");
        c.add(Command::action(SETTINGS, "Stream settings").keys("s").opens());
    }

    fn start(&mut self, cx: &mut Cx) {
        {
            let mut st = self.st.borrow_mut();
            st.pcs.load();
            st.stream.load(cx);
            self.list.set_len(st.pcs.list.len());
        }
        self.check_all(cx);
    }

    fn uncovered(&mut self, cx: &mut Cx) {
        let next = {
            let mut st = self.st.borrow_mut();
            self.list.set_len(st.pcs.list.len());
            st.pcs.open_after_pairing.take()
        };
        if let Some(address) = next
            && self.st.borrow().pcs.find(&address).is_some()
        {
            cx.push(Apps::new(self.st.clone(), address));
            return;
        }
        self.check_all(cx);
    }

    fn network_changed(&mut self, cx: &mut Cx) {
        self.check_all(cx);
    }

    fn command(&mut self, id: u32, _: Step, cx: &mut Cx) {
        match id {
            ADD => self.add(cx),
            CHECK => self.check_all(cx),
            FORGET => self.forget(cx),
            SETTINGS => cx.push(SettingsPage::new(self.st.clone())),
            _ => {}
        }
    }

    fn answer(&mut self, id: u32, answer: Answer, cx: &mut Cx) {
        if let (ASK_ADDRESS, Answer::Yes(text)) = (id, answer) {
            self.added(&text, cx);
        }
    }

    fn job(&mut self, job: Job, event: JobEvent, cx: &mut Cx) {
        let Some(address) = self.checks.get(&job).cloned() else {
            return;
        };
        if matches!(event, JobEvent::Done(_)) {
            self.checks.remove(&job);
        }
        self.checked(&address, event, cx);
    }

    fn key(&mut self, key: Key, cx: &mut Cx) {
        if let Some(Action::Open(i)) = self.list.key(key) {
            let address = self.st.borrow().pcs.list.get(i).map(|p| p.address.clone());
            if let Some(address) = address {
                self.open(address, cx);
            }
        }
    }

    fn draw(&self, ui: &mut Ui) {
        let st = self.st.borrow();
        if st.pcs.list.is_empty() {
            ui.notice(
                "monitor",
                None,
                "No PCs yet",
                "Add the PC you play on.\nIt needs Sunshine or Apollo.",
                &[("5", "add a PC")],
            );
            return;
        }
        let rows: Vec<Row> = st
            .pcs
            .list
            .iter()
            .map(|pc| {
                let row = match pc.reach {
                    Reach::Unknown | Reach::Checking => Row::tag(pc.label(), "...", Tone::Info),
                    Reach::Offline => Row::tag(pc.label(), "Offline", Tone::Info).dim(),
                    Reach::Online if !pc.paired => Row::tag(pc.label(), "Pair", Tone::Warning),
                    Reach::Online if pc.running != 0 => Row::tag(pc.label(), "In a game", Tone::Ok),
                    Reach::Online => Row::tag(pc.label(), "Ready", Tone::Ok),
                };
                let row = row.icon("monitor");
                if !pc.name.is_empty() && pc.name != pc.address {
                    row.note(&pc.address)
                } else {
                    row
                }
            })
            .collect();
        ui.list(&self.list, &rows);
    }
}
