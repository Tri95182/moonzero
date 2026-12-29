//! Stream settings. Left and Right change a row; each change is kept at
//! once, in the shared settings file under "moonzero.".
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later

use crate::store::{self, AIR, FPS, MAX_SCREENS, OUTS, RATES, SIZES, Shared, Start};
use gh0st_app::prelude::*;
use gh0st_app::cycle;

pub struct SettingsPage {
    st: Shared,
    list: List,
    gyro: bool,
}

impl SettingsPage {
    pub fn new(st: Shared) -> SettingsPage {
        SettingsPage {
            st,
            list: List::stopping(),
            gyro: store::has_gyro(),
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
        "Size and frame rate: what the PC sends. Bigger is sharper, and harder for \
         this device to decode: 640 x 360 suits the screen here. For a TV, 1280 x 720 \
         at 60 fps is the smoothest, for games; 1920 x 1080 at 30 the sharpest, for a \
         desktop; 1600 x 900 at 30 between. 1600 x 900 or 1920 x 1080 at 60 fps is \
         more than the decoder keeps up with. On HDMI the screen here shows the frames \
         that arrive each second.\n\n\
         For a desktop, 10 to 20 fps is plenty: the picture stays as sharp with less to \
         send, which helps on weak Wi-Fi. Games and video want 30 or more.\n\n\
         Bitrate: Auto picks one for the size and frame rate. Lower it if the picture \
         stutters on weak Wi-Fi.\n\n\
         Hardware decoding: the chip's own video decoder, up to about 1920 x 1080 at \
         30 fps or 1280 x 720 at 60, with the processor free. Off decodes in software, \
         which manages about 1280 x 720 at 30 fps. Where the hardware doesn't answer, \
         software takes over by itself.\n\n\
         Picture: Fill crops the sides of a picture wider than the screen; Whole shows \
         it all with bars.\n\n\
         Sound out: where the PC's sound plays. Auto follows the picture: the TV's \
         speakers on HDMI, else this device's usual output, as Settings picks it. \
         Speaker / jack is this device's speaker, or headphones in its jack, which \
         take over by themselves when plugged in. HDMI is the TV, USB-C / USB a USB \
         headset or sound card, Bluetooth a connected speaker or headphones. If it \
         isn't there, the sound plays as usual and the screen says so.\n\n\
         Show on: the screen here, or a TV on the HDMI port. Ctrl+Alt+N switches in a \
         stream, and Auto's sound goes with the picture.\n\n\
         Start in: whether the keys start as a keyboard, a mouse or the air mouse. \
         Fn+Space or Ctrl+Alt+M switches in a stream.\n\n\
         Zoom at: Pointer zooms in where the pointer is and follows it. Last place opens \
         where you last looked, first the middle, and leaves the pointer alone: move the \
         picture with Fn+V, Fn still held, and F Z X C.\n\n\
         Air mouse: how far the pointer goes as you turn the CardputerZero. Off leaves \
         it out of the switch. It needs the gyro of the standard CardputerZero; the Lite \
         has none.\n\n\
         PC screens: how many the PC has. Ctrl+Alt+S shows the next one, Ctrl+Alt+E makes the \
         stream follow the mouse past the side of one. Screen 1 is: where the first \
         stands, for that. If they come in the wrong order, change it.\n\n\
         Show numbers: frames a second, delay and lost frames over the picture. \
         Ctrl+Alt+I switches in a stream.\n\n\
         Watch only: no key, mouse or gamepad reaches the PC. moonzero's own shortcuts \
         still work, from the keys here.\n\n\
         Quit the game on Esc: leaving a stream also quits what runs on the PC. Save \
         first: the PC isn't asked. Off leaves it running, to go on with later."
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
            1 => {
                let i = FPS.iter().position(|&f| f == s.fps).unwrap_or(0);
                s.fps = FPS[cycle(i, d, FPS.len())];
            }
            2 => s.rate = cycle(s.rate, d, RATES.len()),
            3 => s.hw = !s.hw,
            4 => s.fill = !s.fill,
            5 => s.sound = !s.sound,
            6 => s.pc_sound = !s.pc_sound,
            7 => s.out = cycle(s.out, d, OUTS.len()),
            8 => s.hdmi = !s.hdmi,
            9 => {
                let i = Start::ALL.iter().position(|&m| m == s.start).unwrap_or(0);
                s.start = Start::ALL[cycle(i, d, Start::ALL.len())];
            }
            10 => s.zoom_pointer = !s.zoom_pointer,
            11 if self.gyro => s.air = cycle(s.air, d, AIR.len()),
            12 => s.screens = cycle(s.screens - 1, d, MAX_SCREENS) + 1,
            13 => s.first_right = !s.first_right,
            14 => s.stats = !s.stats,
            15 => s.watch_only = !s.watch_only,
            16 => s.quit_on_leave = !s.quit_on_leave,
            _ => return,
        }
        s.save(cx);
    }

    fn draw(&self, ui: &mut Ui) {
        let st = self.st.borrow();
        let s = &st.stream;
        let fps = format!("{} fps", s.fps);
        let rate = s.rate_text();
        let screens = s.screens.to_string();
        ui.list(
            &self.list,
            &[
                Row::choice("Size", s.size_text()).icon("maximize"),
                Row::choice("Frame rate", &fps).icon("film"),
                Row::choice("Bitrate", &rate).icon("wifi"),
                Row::toggle("Hardware decoding", s.hw).icon("cpu"),
                Row::choice("Picture", if s.fill { "Fill" } else { "Whole" }).icon("images"),
                Row::toggle("Sound", s.sound).icon("volume-2"),
                Row::toggle("Sound on the PC too", s.pc_sound).icon("laptop"),
                Row::choice("Sound out", OUTS[s.out].1).icon("music"),
                Row::choice("Show on", if s.hdmi { "HDMI" } else { "Screen" }).icon("monitor"),
                Row::choice("Start in", s.start.text()).icon("keyboard"),
                Row::choice("Zoom at", if s.zoom_pointer { "Pointer" } else { "Last place" }).icon("maximize"),
                Row::choice("Air mouse", if self.gyro { AIR[s.air].1 } else { "No gyro" }).icon("mouse-pointer-2"),
                Row::choice("PC screens", &screens).icon("monitor"),
                Row::choice("Screen 1 is", if s.first_right { "Rightmost" } else { "Leftmost" }).icon("monitor"),
                Row::toggle("Show numbers", s.stats).icon("cpu"),
                Row::toggle("Watch only", s.watch_only).icon("monitor"),
                Row::toggle("Quit the game on Esc", s.quit_on_leave).icon("power"),
            ],
        );
    }
}
