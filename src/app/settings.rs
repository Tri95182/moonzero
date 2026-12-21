//! Stream settings. Left and Right change a row; each change is kept at
//! once, in the shared settings file under "moonzero.".
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later

use crate::store::{RATES, SIZES, Shared};
use gh0st_app::prelude::*;
use gh0st_app::cycle;

pub struct SettingsPage {
    st: Shared,
    list: List,
}

impl SettingsPage {
    pub fn new(st: Shared) -> SettingsPage {
        SettingsPage {
            st,
            list: List::stopping(),
        }
    }
}

impl Page for SettingsPage {
    fn title(&self) -> &str {
        "Stream settings"
    }

    fn icon(&self) -> &str {
        "sliders-horizontal"
    }

    fn about(&self) -> &str {
        "Size: what the PC sends. Bigger is sharper, and harder for this device to \
         decode: 640 x 360 suits most games.\n\n\
         Bitrate: Auto picks one for the size. Lower it if the picture stutters on \
         weak Wi-Fi.\n\n\
         Picture: Fill crops the sides of a picture wider than the screen; Whole shows \
         it all with bars.\n\n\
         Start in: whether keys start as a keyboard or a mouse. Fn+Space switches in a \
         stream."
    }

    fn key(&mut self, key: Key, cx: &mut Cx) {
        let (i, d) = match self.list.key(key) {
            Some(Action::Change(i, d)) => (i, d),
            Some(Action::Open(i)) => (i, 1),
            _ => return,
        };
        let mut st = self.st.borrow_mut();
        let s = &mut st.stream;
        match i {
            0 => s.size = cycle(s.size, d, SIZES.len()),
            1 => s.fps = if s.fps == 60 { 30 } else { 60 },
            2 => s.rate = cycle(s.rate, d, RATES.len()),
            3 => s.fill = !s.fill,
            4 => s.sound = !s.sound,
            5 => s.pc_sound = !s.pc_sound,
            6 => s.mouse = !s.mouse,
            _ => return,
        }
        s.save(cx);
    }

    fn draw(&self, ui: &mut Ui) {
        let st = self.st.borrow();
        let s = &st.stream;
        let fps = format!("{} fps", s.fps);
        let rate = s.rate_text();
        ui.list(
            &self.list,
            &[
                Row::choice("Size", s.size_text()).icon("maximize"),
                Row::choice("Frame rate", &fps).icon("film"),
                Row::choice("Bitrate", &rate).icon("wifi"),
                Row::choice("Picture", if s.fill { "Fill" } else { "Whole" }).icon("images"),
                Row::toggle("Sound", s.sound).icon("volume-2"),
                Row::toggle("Sound on the PC too", s.pc_sound).icon("laptop"),
                Row::choice("Start in", if s.mouse { "Mouse" } else { "Keyboard" }).icon("keyboard"),
            ],
        );
    }
}
