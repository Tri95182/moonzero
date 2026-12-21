# Notes for AI agents

moonzero is a CardputerZero app: a Moonlight (GameStream) client for PCs
that run Sunshine or Apollo. The menu app is Rust on the Gh0st app SDK v1;
the stream runs in a C++ helper. It must run on M5's stock firmware and on
Gh0st OS.

Before you work on this app, read skills/gh0st-app/SKILL.md and follow it.
To fix an existing app, read skills/gh0st-app-port/SKILL.md.
To check an app, read skills/gh0st-app-audit/SKILL.md.

(`skills` may sit in `.claude/skills` instead.) They aren't in git: if
`skills` is missing, download
https://github.com/therezor/CardPuterZeroOS/releases/latest/download/gh0st-app-skills.zip
and unzip it here.

## The app

- `src/app/`: `moonzero`, in Rust, on `gh0st-app` (a git dependency, branch
  `sdk-v1`). One loop, no threads. Pages: home (PCs), pair, apps, stream,
  settings. Built as a static musl binary.
- `src/gs/`: `moonzero-gs`, the C++ helper the app runs as SDK jobs. It owns
  the network and the stream, and may use threads (Moonlight's own). It
  answers on stdout in lines that start with `mz `; other lines are logs.
  Built against Debian trixie's libraries.
- The stream page is a raw-key page. It gives the helper the screen with
  `hold_screen(true)` and sends it every key over a socket pair
  (`--keys-fd`): `d CODE CHAR`, `r CODE CHAR`, `u CODE`, `x` (let go of
  everything), `mode` (keyboard, mouse, air mouse), `show 0|1` (the list is at the top of
  `src/app/stream.rs`). Esc closes the page; the SDK sends the helper
  SIGTERM, and it must exit within 3 s.
- The air mouse (`src/gs/gyro.*`) reads the BMI270 through IIO files
  under `/sys/bus/iio/devices` (no permission needed; the Lite has none)
  on its own thread, at 83 Hz, only while its mode is on and the stream is
  shown: the I2C bus is the keyboard's too. `AirMath` is the motion, with
  no files or threads, for `tests/gyro_test.cpp`. `moonzero-gs gyro`
  checks a device by hand.
- moonlight-common-c is fetched at a pinned commit by `build.sh`.

## Rules for this app

- Ask the user what is theirs to decide: keys, maintainer, licence,
  permissions. The maintainer is Tri Nguyen <treeespam@gmail.com>; the
  licence is GPL-3.0-or-later (moonlight-common-c is GPL-3.0).
- HTTPS to a PC accepts only the certificate pinned while pairing
  (`src/gs/http.cpp`). Never turn certificate checks off.
- Keys, certificates and pins stay in `~/.config/moonzero`, mode 0600.
- Sound goes through PulseAudio (`pa_simple`), never ALSA `hw:`.
- The screen comes from `$LV_LINUX_FBDEV_DEVICE`, else `/dev/fb_lcd`.
- Every library the helper links is in `Depends:` in `DEBIAN/control`.
  The Rust app is static and links none.
- The device builds take `.cargo/config.toml`'s settings from `build.sh`
  as environment: rust-lld, `-C target-cpu=cortex-a53 -C
  target-feature=-aes,-sha2`.

## Build and check

```sh
./build.sh && ./build-deb.sh
python3 skills/gh0st-app/tools/gh0st-app-check . moonzero_<version>_arm64.deb
```

Or `scripts/build-in-docker.sh`, which does all of it in a Debian trixie
arm64 container. The checker's warning that `build.sh` runs git is about
the build, not the app: git is not needed on the device.

On a PC: `ONLY=gs ./build.sh`, `TARGET=host ./build.sh`,
`build/moonzero --sim frames < keys.txt`, `cargo test`, and
`tests/mock_host.py`, `tests/run-decode-test.sh`,
`tests/run-input-test.sh`, `tests/run-gyro-test.sh`,
`tests/run-mock-test.sh` (see README.md, Testing on a PC).

GitHub builds every push with `.github/workflows/build.yml`: the same
Docker build on a native arm64 runner, with `RUN_TESTS=1` (cargo test, the
key, air mouse and mock-host tests, and a checker error fails the run). Builds of
`main` replace the `latest` release's `moonzero_arm64.deb` and its
`.sha256`, which `tools/install.sh` installs on the device. Keep that
asset name: devices already use the install line.
