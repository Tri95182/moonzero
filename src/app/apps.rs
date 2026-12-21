//! A PC's apps, as Sunshine lists them (Desktop, Steam Big Picture, and
//! what the user added).
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later

use crate::pair::Pair;
use crate::store::{self, Reach, Shared};
use crate::stream::Stream;
use gh0st_app::prelude::*;

const RELOAD: u32 = 1;
const QUIT: u32 = 2;
const PAIR: u32 = 3;

#[derive(Clone, Copy, PartialEq, Eq)]
enum Phase {
    Loading,
    Ready,
    Failed,
    Unpaired,
}

struct App {
    id: i64,
    title: String,
}

pub struct Apps {
    st: Shared,
    address: String,
    label: String,
    list: List,
    phase: Phase,
    apps: Vec<App>,
    fresh: Vec<App>,
    running: i64,
    running_next: i64,
    error: String,
    unpaired: bool,
    load_job: Option<Job>,
    quit_job: Option<Job>,
    quit_error: String,
}

impl Apps {
    pub fn new(st: Shared, address: String) -> Apps {
        let label = st.borrow().pcs.label(&address);
        Apps {
            st,
            address,
            label,
            list: List::new(),
            phase: Phase::Loading,
            apps: Vec::new(),
            fresh: Vec::new(),
            running: 0,
            running_next: 0,
            error: String::new(),
            unpaired: false,
            load_job: None,
            quit_job: None,
            quit_error: String::new(),
        }
    }

    fn load(&mut self, cx: &mut Cx) {
        if self.load_job.is_some() {
            return;
        }
        if self.phase != Phase::Ready {
            self.phase = Phase::Loading;
        }
        self.fresh.clear();
        self.error.clear();
        self.unpaired = false;
        self.running_next = 0;
        let helper = store::helper_path();
        self.load_job = Some(cx.spawn(&[&helper, "apps", "--host", &self.address]));
    }

    fn loaded(&mut self, code: Option<i32>) {
        self.load_job = None;
        if self.unpaired {
            self.phase = Phase::Unpaired;
            let mut st = self.st.borrow_mut();
            if let Some(pc) = st.pcs.find_mut(&self.address) {
                pc.paired = false;
            }
            if let Err(e) = st.pcs.save() {
                eprintln!("moonzero: saving the list of PCs: {e}");
            }
            return;
        }
        if code == Some(0) {
            let keep = self.list.selected();
            self.apps = std::mem::take(&mut self.fresh);
            self.running = self.running_next;
            self.list.set_len(self.apps.len());
            if keep < self.apps.len() {
                self.list.select(keep);
            }
            self.phase = Phase::Ready;
            if let Some(pc) = self.st.borrow_mut().pcs.find_mut(&self.address) {
                pc.running = self.running;
                pc.reach = Reach::Online;
            }
        } else if self.phase != Phase::Ready || !self.error.is_empty() {
            self.phase = Phase::Failed;
            if self.error.is_empty() {
                self.error = "Couldn't get the apps".into();
            }
        }
    }

    fn line(&mut self, line: &str) {
        let Some((verb, args)) = store::parse_line(line) else {
            store::log_line(line);
            return;
        };
        match verb {
            "app" => {
                if let Some((id, title)) = args.split_once('\t')
                    && let Ok(id) = id.parse::<i64>()
                    && id != 0
                    && self.fresh.len() < 200
                {
                    self.fresh.push(App {
                        id,
                        title: title.to_string(),
                    });
                }
            }
            "running" => self.running_next = args.parse().unwrap_or(0),
            "unpaired" => self.unpaired = true,
            "error" => self.error = args.to_string(),
            "host" if !args.is_empty() => {
                self.label = args.to_string();
                let mut st = self.st.borrow_mut();
                if let Some(pc) = st.pcs.find_mut(&self.address)
                    && pc.name != args
                {
                    pc.name = args.to_string();
                    if let Err(e) = st.pcs.save() {
                        eprintln!("moonzero: saving the list of PCs: {e}");
                    }
                }
            }
            _ => {}
        }
    }

    fn quit(&mut self, cx: &mut Cx) {
        if self.running == 0 || self.quit_job.is_some() {
            return;
        }
        cx.busy("Quitting the app on the PC");
        self.quit_error.clear();
        let helper = store::helper_path();
        self.quit_job = Some(cx.spawn(&[&helper, "quit", "--host", &self.address]));
    }
}

impl Page for Apps {
    fn title(&self) -> &str {
        &self.label
    }

    fn icon(&self) -> &str {
        "monitor"
    }

    fn about(&self) -> &str {
        "The apps the PC offers. Enter streams one.\n\n\
         A game left running on the PC carries on where it was when you stream it \
         again. 7, held, quits it on the PC."
    }

    fn bars(&self) -> Bars {
        if self.phase == Phase::Unpaired {
            return Bars::top().chip(5, Chip::new("key-round", "Pair").runs(PAIR));
        }
        let bars = Bars::top().chip(6, Chip::new("refresh-cw", "Reload").runs(RELOAD));
        if self.phase == Phase::Ready && self.running != 0 {
            bars.chip(7, Chip::new("power", "Quit app").runs(QUIT).danger().hold())
        } else {
            bars
        }
    }

    fn commands(&self, c: &mut Commands) {
        c.add(Command::action(RELOAD, "Reload the apps").keys("r"));
        c.add(Command::action(QUIT, "Quit the app running on the PC").keys("q").enabled(self.running != 0));
        c.add(Command::action(PAIR, "Pair again").keys("p").opens());
    }

    fn start(&mut self, cx: &mut Cx) {
        self.load(cx);
    }

    // Back from a stream: what runs on the PC may have changed.
    fn uncovered(&mut self, cx: &mut Cx) {
        if self.phase != Phase::Unpaired {
            self.load(cx);
        }
    }

    fn command(&mut self, id: u32, _: Step, cx: &mut Cx) {
        match id {
            RELOAD => self.load(cx),
            QUIT => self.quit(cx),
            PAIR => {
                cx.done();
                cx.push(Pair::new(self.st.clone(), self.address.clone()));
            }
            _ => {}
        }
    }

    fn job(&mut self, job: Job, event: JobEvent, cx: &mut Cx) {
        if self.load_job == Some(job) {
            match event {
                JobEvent::Line(l) => self.line(&l),
                JobEvent::Done(code) => self.loaded(code),
                _ => {}
            }
            return;
        }
        if self.quit_job == Some(job) {
            match event {
                JobEvent::Line(l) => {
                    if let Some(("error", why)) = store::parse_line(&l) {
                        self.quit_error = why.to_string();
                    }
                }
                JobEvent::Done(code) => {
                    self.quit_job = None;
                    cx.idle();
                    if code == Some(0) {
                        cx.toast_tone(Tone::Ok, "Quit the app");
                    } else if self.quit_error.is_empty() {
                        cx.toast_tone(Tone::Warning, "Couldn't quit the app");
                    } else {
                        let why = self.quit_error.clone();
                        cx.toast_tone(Tone::Warning, &why);
                    }
                    self.load(cx);
                }
                _ => {}
            }
        }
    }

    fn key(&mut self, key: Key, cx: &mut Cx) {
        if self.phase != Phase::Ready {
            return;
        }
        if let Some(Action::Open(i)) = self.list.key(key)
            && let Some(app) = self.apps.get(i)
        {
            cx.push(Stream::new(self.st.clone(), self.address.clone(), app.id, app.title.clone()));
        }
    }

    fn draw(&self, ui: &mut Ui) {
        match self.phase {
            Phase::Loading => {
                ui.notice("refresh-cw", None, "Asking for the apps", &self.label, &[]);
                return;
            }
            Phase::Failed => {
                ui.notice(
                    "triangle-alert",
                    Some(Tone::Warning),
                    "Couldn't get the apps",
                    &self.error,
                    &[("6", "try again")],
                );
                return;
            }
            Phase::Unpaired => {
                ui.notice(
                    "key-round",
                    Some(Tone::Warning),
                    "Not paired any more",
                    "The PC doesn't know this device.",
                    &[("5", "pair")],
                );
                return;
            }
            Phase::Ready => {}
        }
        if self.apps.is_empty() {
            ui.notice(
                "monitor",
                None,
                "No apps",
                "Add some in Sunshine's web page,\nunder Applications.",
                &[],
            );
            return;
        }
        let rows: Vec<Row> = self
            .apps
            .iter()
            .map(|a| {
                let row = if a.id == self.running {
                    Row::tag(&a.title, "Running", Tone::Ok)
                } else {
                    Row::link(&a.title)
                };
                row.icon(if a.title == "Desktop" { "monitor" } else { "gamepad-2" })
            })
            .collect();
        ui.list(&self.list, &rows);
    }
}
