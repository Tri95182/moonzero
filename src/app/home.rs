//! The first page: the user's PCs.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later

use crate::apps::Apps;
use crate::find::Find;
use crate::pair::Pair;
use crate::settings::SettingsPage;
use crate::store::{self, Reach, Shared};
use gh0st_app::prelude::*;
use std::collections::HashMap;

const ADD: u32 = 1;
const CHECK: u32 = 2;
const FORGET: u32 = 3;
const SETTINGS: u32 = 4;

pub struct Home {
    /// "moonzero 0.11.0", and "ci20" for one of GitHub's builds.
    title: String,
    st: Shared,
    list: List,
    /// The checks in flight, and the PC each one asks.
    checks: HashMap<Job, String>,
    /// The PC just added, to open once it says who it is: it may be one
    /// that's here already, by another address.
    opening: Option<String>,
}

impl Home {
    pub fn new() -> Home {
        let build = option_env!("DEB_VERSION_SUFFIX").unwrap_or("").replace('+', " ");
        Home {
            title: format!("moonzero {}{build}", env!("CARGO_PKG_VERSION")),
            st: store::shared(),
            list: List::new(),
            checks: HashMap::new(),
            opening: None,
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
        cx.push(Find::new(self.st.clone()));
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
            self.check(&helper, address, cx);
        }
    }

    fn check(&mut self, helper: &str, address: String, cx: &mut Cx) {
        let host = self.st.borrow().pcs.host_args(&address);
        let mut argv = vec![helper, "info"];
        argv.extend(host.iter().map(String::as_str));
        let job = cx.spawn(&argv);
        self.checks.insert(job, address);
    }

    /// The PC says who it is. The same one as another entry: one from here.
    fn known(&mut self, address: &str, id: &str, cx: &mut Cx) {
        let mut st = self.st.borrow_mut();
        let Some(pc) = st.pcs.find_mut(address) else {
            return;
        };
        if pc.id == id {
            return;
        }
        // Some other PC, at one of this one's addresses on another network.
        if !pc.id.is_empty() && !pc.others.is_empty() {
            pc.reach = Reach::Offline;
            return;
        }
        if let Some((left, gone)) = st.pcs.know(address, id) {
            // Its own pairing, if it had one, isn't needed any more.
            let helper = store::helper_path();
            cx.spawn(&[&helper, "forget", "--host", &gone]);
            for a in self.checks.values_mut().chain(&mut self.opening) {
                if *a == gone {
                    *a = left.clone();
                }
            }
            let i = st.pcs.list.iter().position(|p| p.address == left).unwrap_or(0);
            self.list.set_len(st.pcs.list.len());
            self.list.select(i);
            let text = format!("{} now has {} addresses", st.pcs.label(&left), st.pcs.list[i].others.len() + 1);
            cx.toast_tone(Tone::Ok, &text);
        }
        st.pcs.save_or_warn(cx);
    }

    fn checked(&mut self, address: &str, event: JobEvent, cx: &mut Cx) {
        if let JobEvent::Line(l) = &event
            && let Some(("id", id)) = store::parse_line(l)
        {
            return self.known(address, id, cx);
        }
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
            "via" => pc.via = args.to_string(),
            // Another PC answered at its address (see `known`).
            "paired" | "running" if pc.reach == Reach::Offline => {}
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

impl Page for Home {
    fn title(&self) -> &str {
        &self.title
    }

    fn icon(&self) -> &str {
        "gamepad-2"
    }

    fn about(&self) -> &str {
        "Plays games and the desktop from your PC on this screen, with Moonlight's \
         GameStream protocol. The PC needs Sunshine or Apollo.\n\n\
         Add the PC: moonzero looks for it on this network, or you type its address. \
         Then pair: moonzero shows a PIN that you type into Sunshine's web page, on \
         the PC or on your phone with the QR code.\n\n\
         A PC with two addresses, like its own at home and its Tailscale one, is one \
         entry: add it by each, and moonzero uses the best that answers.\n\n\
         moonzero talks only to the PCs you add, on your network, and to those that \
         answer when you look for PCs. It keeps their \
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
        let (next, added) = {
            let mut st = self.st.borrow_mut();
            self.list.set_len(st.pcs.list.len());
            (st.pcs.open_after_pairing.take(), st.pcs.open_next.take())
        };
        if let Some(address) = added {
            let i = self.st.borrow().pcs.list.iter().position(|p| p.address == address);
            if let Some(i) = i {
                self.list.select(i);
                cx.busy("Asking the PC");
                self.opening = Some(address.clone());
                self.check(&store::helper_path(), address, cx);
                return;
            }
        }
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

    fn job(&mut self, job: Job, event: JobEvent, cx: &mut Cx) {
        let Some(address) = self.checks.get(&job).cloned() else {
            return;
        };
        if matches!(event, JobEvent::Done(_)) {
            self.checks.remove(&job);
        }
        let done = matches!(event, JobEvent::Done(_));
        self.checked(&address, event, cx);
        if done && self.opening.as_ref() == Some(&address) {
            self.opening = None;
            cx.idle();
            self.open(address, cx);
        }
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
                "Add the PC you play on: moonzero finds it\non this network. It needs Sunshine or Apollo.",
                &[("5", "find PCs")],
            );
            return;
        }
        let addresses: Vec<String> = st.pcs.list.iter().map(|pc| pc.addresses()).collect();
        let rows: Vec<Row> = st
            .pcs
            .list
            .iter()
            .zip(&addresses)
            .map(|(pc, addresses)| {
                let row = match pc.reach {
                    Reach::Unknown | Reach::Checking => Row::tag(pc.label(), "...", Tone::Info),
                    Reach::Offline => Row::tag(pc.label(), "Offline", Tone::Info).dim(),
                    Reach::Online if !pc.paired => Row::tag(pc.label(), "Pair", Tone::Warning),
                    Reach::Online if pc.running != 0 => Row::tag(pc.label(), "In a game", Tone::Ok),
                    Reach::Online => Row::tag(pc.label(), "Ready", Tone::Ok),
                };
                let row = row.icon("monitor");
                if !pc.name.is_empty() && pc.name != pc.address {
                    row.note(addresses)
                } else {
                    row
                }
            })
            .collect();
        ui.list(&self.list, &rows);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use gh0st_app::testing::Driver;

    #[test]
    fn the_top_bar_has_the_version() {
        let home = Home::new();
        assert!(home.title().contains(env!("CARGO_PKG_VERSION")));
        let mut d = Driver::new(home);
        d.frame();
        if let Some(p) = std::env::var_os("MOONZERO_SHOT") {
            d.save(std::path::Path::new(&p)).unwrap();
        }
    }
}
