//! Adding a PC: the GameStream PCs this device finds on its networks, as
//! they're found, and a row to type an address instead, with this
//! network's first three numbers already there.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later

use crate::store::{self, Shared};
use gh0st_app::prelude::*;

const AGAIN: u32 = 1;
const TYPE: u32 = 2;
const ASK_ADDRESS: u32 = 10;

pub struct Find {
    st: Shared,
    list: List,
    /// Address and name of each PC found, in the order they came.
    found: Vec<(String, String)>,
    job: Option<Job>,
}

impl Find {
    pub fn new(st: Shared) -> Find {
        Find {
            st,
            list: List::new(),
            found: Vec::new(),
            job: None,
        }
    }

    fn search(&mut self, cx: &mut Cx) {
        if self.job.is_some() {
            return;
        }
        let helper = store::helper_path();
        self.job = Some(cx.spawn(&[&helper, "find", "--ms", "2000"]));
    }

    fn ask_address(&self, cx: &mut Cx) {
        let d = Dialog::text("Add a PC", "IP address or name")
            .line("Its IP address, or its name: a Windows PC's is in Settings, System, About.")
            .value(&network_prefix())
            .yes("add");
        cx.ask(ASK_ADDRESS, d);
    }

    /// Adds the PC if it's new, and closes: the home page goes on to it,
    /// pairing or its apps. (A page can't open another as it closes.)
    fn take(&mut self, address: &str, name: &str, cx: &mut Cx) {
        {
            let mut st = self.st.borrow_mut();
            let known = st.pcs.having(address).map(|p| p.address.clone());
            if let Some(known) = known {
                st.pcs.open_next = Some(known);
                drop(st);
                cx.back();
                return;
            }
            if st.pcs.find(address).is_none() {
                st.pcs.add(address);
                if let Some(pc) = st.pcs.find_mut(address)
                    && !name.is_empty()
                    && name != address
                {
                    pc.name = name.to_string();
                }
                st.pcs.save_or_warn(cx);
            }
            st.pcs.open_next = Some(address.to_string());
        }
        cx.back();
    }
}

/// An address as typed: a name, an IPv4 or IPv6 address, maybe a port.
pub fn plausible_address(s: &str) -> bool {
    !s.is_empty()
        && s.len() <= 253
        && s.chars()
            .all(|c| c.is_ascii_alphanumeric() || matches!(c, '.' | '-' | ':' | '[' | ']' | '_' | '%'))
}

/// "192.168.1." for this device's network, to type a PC's last number
/// after; empty off a private IPv4 network. Asks the routing table which
/// address this device would send from: a UDP socket's connect sends
/// nothing.
fn network_prefix() -> String {
    let addr = std::net::UdpSocket::bind("0.0.0.0:0")
        .and_then(|s| s.connect("192.0.2.1:9").map(|()| s))
        .and_then(|s| s.local_addr());
    match addr {
        Ok(std::net::SocketAddr::V4(a)) => prefix_of(*a.ip()),
        _ => String::new(),
    }
}

fn prefix_of(ip: std::net::Ipv4Addr) -> String {
    if !ip.is_private() {
        return String::new();
    }
    let [a, b, c, _] = ip.octets();
    format!("{a}.{b}.{c}.")
}

impl Page for Find {
    fn title(&self) -> &str {
        "Add a PC"
    }

    fn icon(&self) -> &str {
        "search"
    }

    fn about(&self) -> &str {
        "moonzero looks for PCs running Sunshine or Apollo on the networks this \
         device is on: it asks for them by multicast DNS, as Moonlight does, and \
         knocks on GameStream's port, 47989, at each address of this network, for \
         PCs whose announcements don't get through. Each one found is asked for its \
         name before it's listed.\n\n\
         Not there? Check that Sunshine is running and that the PC is on the same \
         network, then look again, or type its address: its IP address, or its name, \
         like DESKTOP-ABC123 or my-pc.local.\n\n\
         Choosing a PC adds it, then pairs with it."
    }

    fn bars(&self) -> Bars {
        Bars::top()
            .chip(5, Chip::new("refresh-cw", "Again").runs(AGAIN))
            .chip(6, Chip::new("keyboard", "Type").runs(TYPE))
    }

    fn commands(&self, c: &mut Commands) {
        c.add(Command::action(AGAIN, "Look again").keys("r").enabled(self.job.is_none()));
        c.add(Command::action(TYPE, "Type an address").keys("t").opens());
    }

    fn start(&mut self, cx: &mut Cx) {
        self.list.set_len(1);
        self.search(cx);
    }

    fn command(&mut self, id: u32, _: Step, cx: &mut Cx) {
        match id {
            AGAIN => {
                if self.job.is_none() {
                    self.found.clear();
                    self.list.set_len(1);
                    self.search(cx);
                }
            }
            TYPE => self.ask_address(cx),
            _ => {}
        }
    }

    fn answer(&mut self, id: u32, answer: Answer, cx: &mut Cx) {
        if let (ASK_ADDRESS, Answer::Yes(text)) = (id, answer) {
            let address = text.trim().to_string();
            if !plausible_address(&address) || address.ends_with('.') {
                cx.toast_tone(Tone::Warning, "That isn't an address");
                return;
            }
            self.take(&address, "", cx);
        }
    }

    fn job(&mut self, job: Job, event: JobEvent, cx: &mut Cx) {
        if self.job != Some(job) {
            return;
        }
        let line = match event {
            JobEvent::Done(_) => {
                self.job = None;
                if self.found.is_empty() {
                    cx.sound(Sound::Error);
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
        if verb == "found" {
            let (address, name) = args.split_once(' ').unwrap_or((args, args));
            if plausible_address(address) && !self.found.iter().any(|(a, _)| a == address) {
                self.found.push((address.to_string(), name.to_string()));
                self.list.set_len(self.found.len() + 1);
                if self.found.len() == 1 {
                    self.list.select(0);
                    cx.sound(Sound::Notice);
                }
            }
        }
    }

    fn key(&mut self, key: Key, cx: &mut Cx) {
        if let Some(Action::Open(i)) = self.list.key(key) {
            if let Some((address, name)) = self.found.get(i).cloned() {
                self.take(&address, &name, cx);
            } else {
                self.ask_address(cx);
            }
        }
    }

    fn draw(&self, ui: &mut Ui) {
        let n = self.found.len();
        let line = match (self.job.is_some(), n) {
            (true, 0) => "Looking for PCs on this network...".to_string(),
            (true, _) => format!("Found {n} so far. Still looking..."),
            (false, 0) => "No PCs found. Is Sunshine running on the PC?".to_string(),
            (false, 1) => "Found 1 PC.".to_string(),
            (false, _) => format!("Found {n} PCs."),
        };
        ui.note(&line);
        let st = self.st.borrow();
        let mut rows: Vec<Row> = self
            .found
            .iter()
            .map(|(address, name)| {
                let known = st.pcs.having(address);
                let row = match known {
                    Some(pc) if pc.paired => Row::tag(name, "Paired", Tone::Ok),
                    Some(_) => Row::tag(name, "Added", Tone::Info),
                    None => Row::tag(name, "Add", Tone::Warning),
                };
                let row = row.icon("monitor");
                if name != address { row.note(address) } else { row }
            })
            .collect();
        rows.push(Row::link("Type an address").icon("keyboard"));
        ui.list(&self.list, &rows);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::net::Ipv4Addr;

    #[test]
    fn a_private_network_gives_its_first_three_numbers() {
        assert_eq!(prefix_of(Ipv4Addr::new(192, 168, 1, 20)), "192.168.1.");
        assert_eq!(prefix_of(Ipv4Addr::new(10, 0, 5, 5)), "10.0.5.");
        assert_eq!(prefix_of(Ipv4Addr::new(8, 8, 8, 8)), "");
    }

    #[test]
    fn addresses_as_typed() {
        for ok in ["192.168.1.20", "my-pc.local", "DESKTOP-ABC123", "[fe80::1%wlan0]:47989", "pc:48010"] {
            assert!(plausible_address(ok), "{ok}");
        }
        for bad in ["", "my pc", "a/b", "x;rm"] {
            assert!(!plausible_address(bad), "{bad}");
        }
    }
}
