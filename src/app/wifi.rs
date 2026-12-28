//! Wi-Fi power saving, which Gh0st OS owns: its Settings changes it for the
//! whole device (Settings > Wi-Fi > Power saving). An app has no right to,
//! so moonzero shows what it is and opens Settings when the user asks.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later

use std::collections::BTreeMap;
use std::ffi::OsString;
use std::path::{Path, PathBuf};

/// Gh0st's Settings: its desktop file's name, for `Cx::open`.
pub const SETTINGS: &str = "settings";
const PROGRAM: &str = "/usr/bin/gh0st-settings";
const MAIN: &str = "/etc/NetworkManager/NetworkManager.conf";
/// NetworkManager's folders: a file in a later one hides its namesake.
const DIRS: [&str; 3] = [
    "/usr/lib/NetworkManager/conf.d",
    "/run/NetworkManager/conf.d",
    "/etc/NetworkManager/conf.d",
];

/// Whether power saving is set to on; `None` off Gh0st OS.
pub fn power_saving() -> Option<bool> {
    Path::new(PROGRAM).exists().then(|| {
        let main = std::fs::read_to_string(MAIN).unwrap_or_default();
        let dirs: Vec<PathBuf> = DIRS.iter().map(PathBuf::from).collect();
        is_on(&main, &dirs)
    })
}

/// NetworkManager reads its main file, then every `.conf` by file name
/// across the folders. The last value wins; 2 is off, and unset leaves the
/// driver's own, which is on.
fn is_on(main: &str, dirs: &[PathBuf]) -> bool {
    let mut files: BTreeMap<OsString, PathBuf> = BTreeMap::new();
    for e in dirs.iter().filter_map(|d| std::fs::read_dir(d).ok()).flatten().flatten() {
        if e.path().extension().is_some_and(|x| x == "conf") {
            files.insert(e.file_name(), e.path());
        }
    }
    let mut on = value(main);
    for p in files.values() {
        on = std::fs::read_to_string(p).ok().and_then(|t| value(&t)).or(on);
    }
    on.unwrap_or(true)
}

/// The last `wifi.powersave` in a `[connection]` section.
fn value(text: &str) -> Option<bool> {
    let (mut inside, mut on) = (false, None);
    for l in text.lines().map(str::trim) {
        if l.starts_with('[') {
            inside = l == "[connection]";
        } else if inside
            && let Some((k, v)) = l.split_once('=')
            && k.trim() == "wifi.powersave"
        {
            on = Some(v.trim() != "2");
        }
    }
    on
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_last_file_by_name_wins() {
        let root = std::env::temp_dir().join(format!("moonzero-wifi-{}", std::process::id()));
        let (lib, etc) = (root.join("lib"), root.join("etc"));
        for d in [&lib, &etc] {
            std::fs::create_dir_all(d).unwrap();
        }
        let dirs = [lib.clone(), etc.clone()];
        let conf = |v: u8| format!("# Settings > Wi-Fi.\n[connection]\nwifi.powersave={v}\n");
        assert!(is_on("", &dirs), "unset is on");
        assert!(!is_on(&conf(2), &dirs), "the main file counts");
        std::fs::write(etc.join("90-gh0st-wifi-powersave.conf"), conf(2)).unwrap();
        assert!(!is_on("", &dirs));
        std::fs::write(lib.join("95-x.conf"), conf(3)).unwrap();
        assert!(is_on("", &dirs), "a later name wins from any folder");
        std::fs::write(etc.join("95-x.conf"), "[device]\nwifi.powersave=2\n").unwrap();
        assert!(!is_on("", &dirs), "/etc hides its namesake; other sections don't count");
        std::fs::remove_dir_all(root).unwrap();
    }
}
