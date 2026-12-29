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
  `sdk-v1`). One loop, no threads. Pages: home (PCs), find (adding a PC),
  pair, apps, stream, settings. Built as a static musl binary. A page
  can't open another as it closes (the SDK drops requests after `back`):
  find sets `Pcs::open_next` and closes, and home opens it when uncovered.
- `src/gs/`: `moonzero-gs`, the C++ helper the app runs as SDK jobs. It owns
  the network and the stream, and may use threads (Moonlight's own). It
  answers on stdout in lines that start with `mz `; other lines are logs.
  Built against Debian trixie's libraries.
- The stream page is a raw-key page. It gives the helper the screen with
  `hold_screen(true)` and sends it every key over a socket pair
  (`--keys-fd`): `d CODE CHAR`, `r CODE CHAR`, `u CODE`, `x` (let go of
  everything), `mode` (keyboard, mouse, air mouse), `zoom in|out`, `pan`,
  `hdmi`, `show 0|1`
  (the list is at the top of `src/app/stream.rs`). Esc closes the page; the SDK sends the helper
  SIGTERM, and it must exit within 3 s.
- The air mouse (`src/gs/gyro.*`) reads the BMI270 through IIO files
  under `/sys/bus/iio/devices` (no permission needed; the Lite has none)
  on its own thread, at 83 Hz, only while its mode is on and the stream is
  shown: the I2C bus is the keyboard's too. `AirMath` is the motion, with
  no files or threads, for `tests/gyro_test.cpp`. `moonzero-gs gyro`
  checks a device by hand.
- Shortcuts (`Shortcut` in `input.hpp`): Ctrl+Alt+M mode, Ctrl+Alt+=
  and - zoom, Ctrl+Alt+V pan, Ctrl+Alt+N HDMI, Ctrl+Alt+Shift+Q
  end, from the raw keys and any USB keyboard; their letter never reaches the PC.
- USB and Bluetooth keyboards, mice and gamepads (`src/gs/devices.*`) are
  read by the helper from `/dev/input`, bus USB or Bluetooth only, so the
  built-in keyboard (I2C) is never opened; never grabbed. Gh0st OS shows
  them to the app only with `X-Gh0st-Permissions=keyboard`. Gh0st's shell
  reads mice too and taps Esc for the middle and side buttons: the helper
  says `mz mouse-back`, and the stream page's `back` waits 150 ms before
  taking an Esc as the user's. `Pad` maps evdev pads to Xbox-style
  controller events; `tests/devices_test.cpp` feeds it by hand.
- Zoom (`src/gs/zoom.*`): the panel shows a part of the picture that
  follows the pointer. The PC never says where its pointer is, so from
  the first zoom on `Zoom` keeps it and sends absolute positions. Panning
  (Fn kept held after a zoom key or Fn+V; `Input::pan_while_fn`) moves the
  part without the pointer; with `--zoom-at last` only panning does, and
  moves stay relative. Every relative move goes through
  `Zoom::move_pointer`. While panning, `Devices` passes a USB keyboard's
  keys to `Input::pan_press` first. `tests/zoom_test.cpp` checks it.
- The PC's screens (`src/gs/screens.*`): Sunshine changes screen on
  Ctrl+Alt+Shift+F1 to F12, clamped to its last, and never says how many
  there are or which shows; count and order are settings. After a change
  `run_stream` waits for the next key frame (Sunshine sets the new
  screen's pointer area before it), 2.5 s at most, and only then places
  the pointer: sooner, it would land on the old screen. Following the
  mouse is `Zoom::set_edges`: absolute positions, and a push past the
  side. `tests/zoom_test.cpp` checks both against a model of Sunshine.
- A screen Sunshine can't capture it retries for good, sending nothing.
  `SwitchWatch` (`switchwatch.hpp`) tells that from a still screen (key
  frame and picture came, then nothing) and from a stuck hardware decoder
  (frames, no picture: opened afresh once). `Screens::give_up` goes back.
- One entry per PC: `Pc::id` is Sunshine's `uniqueid`, `Pcs::know` merges two
  with the same. The helper gets `--host FIRST --also A,B --id ID` and picks
  (`choose_address`, `mz::reachable`). The certificate is kept by the first
  address (`Address::pin`): the id comes over plain HTTP and proves nothing,
  the certificate does.
- `--keys-fd` stays the helper's last argument: a test's stand-in reads it.
- Delay: Sunshine already writes the "no reordering" limits into its H.264
  (max_num_reorder_frames 0), so Moonlight PC's SPS patch for the Pi's
  decoder isn't needed. DECODE in Ctrl+Alt+I shows if that changes.
- Don't add Fn shortcuts: the keyboard's driver turns some Fn pairs into
  media keys (Fn+S is volume down), and the user needs them. Ctrl+Alt+letter
  works on every keyboard.
- HDMI (`src/gs/hdmi.*`) drives the DRM card whose driver is `vc4`
  (libdrm): the decoded YUV 4:2:0 frames on the primary plane, which the
  display hardware scales, handed over by a thread of its own: software
  frames copied into our own buffers, hardware ones as the decoder's
  dma-bufs. Close HDMI before the decoder goes (`run_stream`'s end). Keep it
  one layer: vc4's load tracker refuses more than 240 M HVS cycles a
  second, a scaled YUV plane costs 3 x screen area x refresh / 2, and a
  YUV overlay over a black primary at 1920x1200@60 is past it (0.3.0's
  black TV, ENOSPC). Modes are chosen within the budget
  (`Hdmi::modes_to_try`), and an ENOSPC tries a smaller one. The panel
  shows a note (`src/gs/hdminote.*`, no FFmpeg, tested in
  `devices_test.cpp`): the stream's size and frames a second against
  those asked for (`stream_line`, `measured_fps`), the TV's mode and any
  refusal, the decoder, the keys' mode. `run_stream`'s `stats` feeds it
  once a second.
  `moonzero-gs hdmi` shows colour bars by the same path, from a terminal.
- Hardware decoding (`src/gs/v4l2dec.*`): a stateful V4L2 M2M client of
  the VideoCore's H.264 decoder (`bcm2835-codec`, found by abilities, not
  by /dev/video10). Access units in on OUTPUT, I420 pictures out on
  CAPTURE, set up as soon as OUTPUT starts, at the stream's size:
  bcm2835-codec copies OUTPUT's size to CAPTURE and sends
  `V4L2_EVENT_SOURCE_CHANGE` only when the stream's differs, so waiting
  for the event at the right size waits forever (0.4.0: no input buffer
  ever came back). A differing size sends it, and CAPTURE is set up
  again. Each picture's
  buffer is also exported as a dma-buf, which HDMI shows without a copy
  (`Hdmi::put_shared`) and hands back with `HwDecoder::release(key)`.
  `Video` falls back to FFmpeg on any failure, or with no picture in 90
  frames. `moonzero-gs decode-test` decodes the built-in second of 1080p
  (`src/gs/testclip.bin`, `.incbin`ed by `testclip.cpp`) both ways.
- The panel's picture (`Video::scale`): the decoder's buffers are mapped
  uncached, and swscale reading them took 150 ms for a 1080p picture, so
  `scale` copies the part it needs into plain memory first, every other
  row when four or more go to one of the panel's (about 30 ms). When two
  or more frames wait to be decoded, `Video::behind` skips the drawing:
  the library's queue holds 15, and an overflow counts as frames lost on
  the network, which shows as WEAK CONNECTION.
- Sound out (`src/gs/sinks.*`, `audio.*`): the helper lists the sound
  server's sinks with libpulse's async API and sorts them by name and
  properties: built-in (the ES8389, `alsa_output.platform-sound.*`; the
  jack switches speaker and headphones in its driver, so there is no
  speaker-only choice), HDMI (vc4-hdmi), USB (`device.bus` usb),
  Bluetooth (bluez), other (null sinks, Gh0st's parked apps'). The
  stream's `pa_simple` opens on the picked sink; the system default never
  changes. Auto follows the picture: `set_hdmi` calls
  `audio::set_on_hdmi`, and the sound thread opens again on the TV's
  sink. A wanted sink that isn't there is looked for once a second for 5
  s (HDMI's comes after the TV's picture), then the panel shows `NO ...
  SOUND`. `tests/run-sound-test.sh` checks the choices by hand and, with
  PulseAudio installed, plays through a private server's null sinks;
  `moonzero-gs sound` lists a device's.
- Adding a PC: `moonzero-gs find` (`src/gs/finder.*`, `mdns.*`) asks
  multicast DNS for `_nvstream._tcp.local` (one-shot queries from our own
  port, so nothing binds 5353) and, side by side, knocks on port 47989
  at every address of the /24 around each of this device's IPv4
  addresses; each candidate's `/serverinfo` confirms it, and one PC on
  two addresses is reported once (its `uniqueid`). A typed name DNS can't
  find is looked up as `NAME.local` by multicast DNS
  (`Address::connect`; pins stay keyed by the name as typed). The pair
  page shows a QR code of `https://IP:PORT+1/pin`, IP being where the
  helper reached the PC (`mz ip`). `tests/run-find-test.sh` checks
  packets by hand, then finds `tests/mock_host.py` by knock and through
  `tests/fake_mdns.py`.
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
`tests/run-devices-test.sh`, `tests/run-sound-test.sh`,
`tests/run-find-test.sh`, `tests/run-mock-test.sh` (see README.md,
Testing on a PC).

GitHub builds every push with `.github/workflows/build.yml`: the same
Docker build on a native arm64 runner, with `RUN_TESTS=1` (cargo test, the
key, air mouse, devices, sound, find and mock-host tests, and a checker error fails the run). Builds of
`main` replace the `latest` release's `moonzero_arm64.deb` and its
`.sha256`, which `tools/install.sh` installs on the device. Keep that
asset name: devices already use the install line.
