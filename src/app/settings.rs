//! Stream settings. Left and Right change a row; each change is kept at
//! once, in the shared settings file under "moonzero.".
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later

use crate::store::{self, AIR, OUTS, RATES, SIZES, Shared, Start};
use gh0st_app::prelude::*;
use gh0st_app::cycle;
use crate::wifi;

/// The dialog that offers Gh0st's Settings.
const WIFI: u32 = 1;

pub struct SettingsPage {
    st: Shared,
    list: List,
    gyro: bool,
    /// Wi-Fi power saving, as Gh0st OS has it; `None` on stock.
    saving: Option<bool>,
}

impl SettingsPage {
    pub fn new(st: Shared) -> SettingsPage {
        SettingsPage {
            st,
            list: List::stopping(),
            gyro: store::has_gyro(),
            saving: wifi::power_saving(),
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
         Air mouse: how far the pointer goes as you turn the CardputerZero. Off leaves \
         it out of the switch. It needs the gyro of the standard CardputerZero; the Lite \
         has none.\n\n\
         Wi-Fi power saving: Off can make a stream steadier, for some battery. It is \
         Gh0st OS's setting, for every app: Enter opens its Settings, where Wi-Fi has \
         Power saving. moonzero never changes it by itself."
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
            10 if self.gyro => s.air = cycle(s.air, d, AIR.len()),
            11 => {
                if self.saving.is_some() {
                    cx.ask(
                        WIFI,
                        Dialog::confirm("Wi-Fi power saving", "In Settings: Wi-Fi, Power saving").yes("open"),
                    );
                } else {
                    cx.toast("Needs Gh0st OS");
                }
                return;
            }
            _ => return,
        }
        s.save(cx);
    }

    fn answer(&mut self, id: u32, answer: Answer, cx: &mut Cx) {
        if id == WIFI && matches!(answer, Answer::Yes(_)) {
            cx.open(wifi::SETTINGS);
        }
    }

    // Back from Settings: show what it is now.
    fn front(&mut self, front: bool, cx: &mut Cx) {
        if front {
            self.saving = wifi::power_saving();
            cx.redraw();
        }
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
                Row::toggle("Hardware decoding", s.hw).icon("cpu"),
                Row::choice("Picture", if s.fill { "Fill" } else { "Whole" }).icon("images"),
                Row::toggle("Sound", s.sound).icon("volume-2"),
                Row::toggle("Sound on the PC too", s.pc_sound).icon("laptop"),
                Row::choice("Sound out", OUTS[s.out].1).icon("music"),
                Row::choice("Show on", if s.hdmi { "HDMI" } else { "Screen" }).icon("monitor"),
                Row::choice("Start in", s.start.text()).icon("keyboard"),
                Row::choice("Air mouse", if self.gyro { AIR[s.air].1 } else { "No gyro" }).icon("mouse-pointer-2"),
                Row::link("Wi-Fi power saving")
                    .value(match self.saving {
                        Some(true) => "On",
                        Some(false) => "Off",
                        None => "Gh0st OS only",
                    })
                    .icon("battery-full"),
            ],
        );
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use gh0st_app::testing::Driver;

    fn at_wifi(saving: Option<bool>) -> Driver {
        let mut page = SettingsPage::new(store::shared());
        page.saving = saving;
        let mut d = Driver::new(page);
        d.frame(); // the list learns its rows as it draws
        for _ in 0..11 {
            d.keys("down");
        }
        d
    }

    #[test]
    fn wifi_power_saving_asks_before_opening_settings() {
        let mut d = at_wifi(Some(true));
        if let Some(p) = std::env::var_os("MOONZERO_SHOT") {
            d.save(&std::path::Path::new(&p).join("row.png")).unwrap();
        }
        d.keys("enter");
        assert_eq!(d.dialog(), Some(("Wi-Fi power saving", None)));
        if let Some(p) = std::env::var_os("MOONZERO_SHOT") {
            d.save(&std::path::Path::new(&p).join("ask.png")).unwrap();
        }
        assert_eq!(d.lint(), Vec::<String>::new());
        d.keys("esc");
        assert_eq!(d.dialog(), None);
    }

    #[test]
    fn stock_firmware_is_told_it_needs_gh0st() {
        let mut d = at_wifi(None);
        d.keys("enter");
        assert_eq!(d.dialog(), None);
        assert_eq!(d.toast(), Some("Needs Gh0st OS"));
    }
}
