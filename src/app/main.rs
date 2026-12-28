//! moonzero: streams games and the desktop from a PC to the M5Stack
//! CardputerZero, over Moonlight's GameStream protocol (Sunshine, Apollo).
//!
//! An SDK v1 app in Rust. The pages:
//!
//!   home      the PCs; Enter opens one, 5 adds one
//!   pair      shows the PIN to type on the PC
//!   apps      the PC's apps; Enter streams one
//!   stream    the stream; the helper draws it, Esc ends it
//!   settings  size, frame rate, bitrate, picture, sound, start mode
//!
//! The network work and the stream run in moonzero-gs, the C++ helper in
//! src/gs, which the pages start as jobs.
//
// Copyright (C) 2026 Tri Nguyen
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

mod apps;
mod find;
mod home;
mod pair;
mod settings;
mod store;
mod stream;
mod wifi;

fn main() {
    gh0st_app::run(home::Home::new());
}
