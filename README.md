# moonzero

Streams games and the desktop from your PC to the M5Stack CardputerZero,
with Moonlight's GameStream protocol. The PC runs
[Sunshine](https://github.com/LizardByte/Sunshine) or
[Apollo](https://github.com/ClassicOldSong/Apollo). moonzero shows the PC's
picture on the 320x170 screen, plays its sound, and turns the keyboard into
the PC's keyboard or mouse.

It is an app on the Gh0st app SDK v1, written in Rust, with a streaming
helper in C++. It runs on M5's stock firmware and on Gh0st OS. Version
0.11.0, GPL-3.0-or-later, by Tri Nguyen.

> **Status:** streams a PC's desktop from Sunshine on a real
> CardputerZero, with the keyboard, on the panel and on HDMI. Hardware
> decoding (0.4.0) opened on the device but decoded nothing; 0.4.1 fixed
> how it starts and isn't tried there yet. New in 0.5.0: 1600 x 900, and
> the stream's size and frame rate on the panel while on HDMI. New in
> 0.6.0, not yet tried on the device: Sound out (speaker, HDMI, USB,
> Bluetooth). New in 0.7.0: finding PCs on the network, PC names, and a
> QR code for pairing from a phone. New in 0.9.0, by jose1711: zoom and
> pan, 10 to 20 fps, and 1080p drawn in time on the panel. New in 0.11.0, not yet tried with a PC:
> changing between the PC's screens. USB devices (0.3.0) and the air
> mouse (0.2.0) are tested only on a PC.

## What you need

- A PC with Sunshine or Apollo, on the same network as the CardputerZero.
  Sunshine's installer opens its firewall ports; if yours doesn't, allow
  TCP 47984 to 47990 and 48010, and UDP 47998 to 48000.
- Sunshine's LAN encryption mode (Configuration, Network) left at its
  default, not Mandatory. The CardputerZero's CPU has no AES instructions,
  so moonzero asks for an unencrypted picture and sound on the local
  network; your key presses are always encrypted.
- The CardputerZero on Wi-Fi (2.4 GHz) or Ethernet.

## Install

On the CardputerZero, in a terminal (or over SSH):

```sh
curl -fsSL https://raw.githubusercontent.com/Tri95182/moonzero/main/tools/install.sh | bash
```

It downloads the newest build from this repository's
[latest release](https://github.com/Tri95182/moonzero/releases/tag/latest),
checks its SHA-256, and installs it with apt, which asks for your password
and brings FFmpeg's decoder libraries, Opus and the PulseAudio client if
the system lacks them. Run the same line again to update. moonzero appears
on the home screen.

To install a `.deb` you built or downloaded yourself, copy it to the
CardputerZero, then:

```sh
sudo apt install ./moonzero_0.11.0_arm64.deb
```

## Build

**On GitHub.** Every push builds the `.deb` on a native arm64 runner, in
a Debian trixie container, runs the tests and `gh0st-app-check`
(`.github/workflows/build.yml`). The `.deb` is in each run's Artifacts,
and every build of `main` replaces the files of the `latest` release,
which the install line above downloads. Each build's version ends in
`+ci` and the run number, so apt always sees it as newer.

The app is two programs: `moonzero`, the menus, in Rust on the SDK, built
as a static binary; and `moonzero-gs`, the C++ helper that pairs, lists
apps and runs the stream, built against Debian trixie's libraries for
arm64.

**With Docker** (Windows, Mac or Linux). On Windows, in PowerShell, in this
folder:

```powershell
docker run --rm --platform linux/arm64 -v "${PWD}:/app" -w /app debian:trixie sh scripts/build-in-container.sh
```

On a Mac or Linux: `scripts/build-in-docker.sh`. The first run installs
Rust and builds the SDK under arm64 emulation, which takes a while; Rust
and the build are kept in `.build-cache/` for later runs. You get
`moonzero_0.11.0_arm64.deb`, checked with `gh0st-app-check`.

**On arm64 Debian trixie** (a Raspberry Pi, a cloud box, the device):

```sh
sudo apt install g++ pkg-config git libssl-dev libavcodec-dev libavutil-dev \
  libswscale-dev libopus-dev libpulse-dev libexpat1-dev dpkg-dev
rustup target add aarch64-unknown-linux-musl   # Rust 1.98 or newer
./build.sh
./build-deb.sh
```

`build.sh` fetches moonlight-common-c at a pinned commit into
`third_party/` the first time, and gives cargo the device's linker and CPU
settings (the Rust starter keeps them in `.cargo/config.toml`). `rm -rf
build` after changing a C++ header.

## Use

1. Press **5**: moonzero looks for PCs running Sunshine or Apollo on
   this network and lists them as it finds them. Pick yours. Not there?
   **6** (Type) takes its address, with this network's first numbers
   already typed: its IP address, `address:port` if Sunshine uses another
   port, or its name, like `DESKTOP-ABC123` or `my-pc.local`.
2. moonzero shows a 4-digit PIN and a QR code. Scan the code with a
   phone on the same network: it opens Sunshine's PIN page on the PC
   (sign in, and pass the browser's warning about the PC's own
   certificate). Or on the PC, open `https://localhost:47990` and choose
   **PIN**. Type the PIN there.
3. Pick an app (Desktop, Steam Big Picture, ...). Enter streams it.

**Finding PCs.** moonzero asks for them by multicast DNS
(`_nvstream._tcp`), as Moonlight does, and knocks on GameStream's port,
47989, at each address of this network (the /24 around the
CardputerZero's own), for PCs whose announcements don't get through.
Each one that answers is asked for its name before it's listed. To try
it from a terminal: `/usr/share/APPLaunch/bin/moonzero-gs find`.

**One PC, several addresses.** Add a PC by its address at home and by its
Tailscale one, and once it has answered at both (at home, with Tailscale
on), the two become one entry, with one pairing. moonzero then asks all of
its addresses at once and takes the best that answers: this network's own
first, then others, then Tailscale's, then names. The list shows the one in
use, and `+1 more`.

On the PC list: **5** adds a PC, **6** checks them again, **7** held
forgets one, **8** is the menu, with Stream settings. On a PC's apps:
**6** reloads, **7** held quits the game running on the PC.

While streaming, keys reach the PC as they are pressed and released, so a
key held down stays held, as for walking in a game:

| Keys | What they do |
|---|---|
| Esc | Ends the stream |
| Ctrl+Alt+Space, or Ctrl+Alt+M | Switches: keyboard, mouse, air mouse |
| Fn+T, or Ctrl+Alt+= | Zooms in a step (see Zoom below) |
| Fn+G, or Ctrl+Alt+- | Zooms out a step |
| Fn kept held after Fn+T, Fn+G or Fn+V, with F Z X C | While zoomed: moves the picture, not the pointer, until Fn is let go. Without an Fn key: Ctrl+Alt+V |
| Ctrl+Alt+N | Moves the picture to a TV on the HDMI port, and back |
| Ctrl+Alt+Shift+Q | Ends the stream, from any keyboard |
| Ctrl+Alt+S | The PC's next screen (see The PC's screens below) |
| Ctrl+Alt+I | The stream's numbers over the picture, or not (see The numbers below) |
| Ctrl+Alt+E | Follow the mouse to the next screen, or stop that |
| Fn+H | Help; any key afterwards goes back to the stream |
| **Keyboard mode** | Every key goes to the PC, held as long as you hold it |
| Fn+Esc | Esc on the PC |
| Fn+F Z X C | The arrows |
| Fn+1 to 0, O, P | F1 to F12 |
| **Mouse mode** | |
| The arrows (Fn+F Z X C), or F Z X C alone | Move the pointer while held, speeding up; faster with Shift |
| Space or Enter | The left button; hold it to drag |
| Bksp | The right button |
| P | The middle button |
| R, V | Scroll up, down |
| Ctrl, Alt, Tab, Fn+Esc, F keys | Still go to the PC, for Ctrl+click and the like |
| **Air mouse mode** | The keys of mouse mode, and: |
| Turning the CardputerZero | Moves the pointer, as you'd point a TV remote: turn left or right, tip up or down |
| D, held | Keeps the pointer still while you turn back, as you'd lift a mouse |

The air mouse reads the gyro of the standard CardputerZero (the Lite has
none, and Ctrl+Alt+Space skips it there). It works however you hold the device,
flat or upright: left is left. Keep it still for a moment after switching
to it, while it learns the gyro's resting point. To check the gyro, run
this in a terminal on the CardputerZero and turn it about:

```sh
/usr/share/APPLaunch/bin/moonzero-gs gyro
```

It prints where the pointer would go: left, right, up or down.

Ctrl+Alt+M, N and Shift+Q work on the built-in keyboard and on a USB one,
in every mode; their letter never reaches the PC. On the built-in
keyboard, hold Alt, then press Ctrl and the letter.

Hold Esc for 3 seconds to close moonzero, as any app.

### Zoom

A desktop squeezed onto 320 x 170 is hard to read. **Fn+T** shows a part of
it bigger: 3, 2, then 1 of the stream's pixels to one of the screen's.
**Fn+G** goes back a step, up to the whole screen. The part follows the
pointer, so switch to mouse or air mouse (Ctrl+Alt+Space) to look around. A small
map in the corner shows where the part is.

To look around without the pointer, in any mode, **keep Fn held** after Fn+T
or Fn+G: F, Z, X and C now move the part itself. Let go of Fn, and the keys
do what they did before. **Fn+V**, with Fn kept held, does the same without
zooming. If the pointer is then out of view, it comes to the middle of what
you see. On a keyboard without this Fn, Ctrl+Alt+V starts it, for the arrows
too, and Enter or Ctrl+Alt+V again ends it.

The detail comes from the stream: at 640 x 360 there is one step, 1:1. For
text, set **Size** to 1280 x 720 or 1920 x 1080 in Stream settings.

The PC never says where its pointer is, so the first zoom puts it in the
middle. From then on moonzero sends it as a place on the screen, not as a
move, and the next zoom finds it, unless the PC's own mouse moved it. Games
that want relative moves need a stream that hasn't been zoomed, or **Zoom
at: Last place** in Stream settings, which never touches the pointer. HDMI
always shows the whole screen.

### The PC's screens

With more than one screen on the PC, **Ctrl+Alt+S** shows the next one and puts
the pointer in its middle. **Ctrl+Alt+E** makes the stream follow the mouse: push
the pointer on past the left or right edge, and the next screen comes, with
the pointer at its near side. A change takes a moment. Ctrl+Alt+E again stops it.

It needs Sunshine on the PC, which has the shortcut moonzero presses
(Ctrl+Alt+Shift+F1 to F12). Sunshine doesn't say how many screens there are
or how they stand, so set **PC screens** in Stream settings, and **Screen 1
is: Rightmost** if they come the wrong way round. Screens side by side work,
one above the other only with Ctrl+Alt+S. If Sunshine is set to start on another
screen than its first, the first Ctrl+Alt+S may seem to do nothing.

While it follows, the pointer is sent as a place, not as a move, so switch
it off for games that turn the view with the mouse.

Some screens Sunshine can't capture: one on another graphics chip, often, as
a laptop's own panel beside screens on its other chip. It then sends nothing.
After 4 seconds moonzero says `NO PICTURE FROM SCREEN 2` and goes back, and
from then on leaves that screen out. Once no other is left, it tries them
all again. Sunshine's log on the PC says why it can't.

### The numbers

**Ctrl+Alt+I**, or **Show numbers** in Stream settings:

```
29/30 FPS  3.8 MBPS       frames that arrived each second, of those asked
                          for, and the data they took
NET 58 MS  LOST 1%        to the PC and back, and the frames lost on the way
PC 5 MS  DECODE 12 MS     a frame's time in the PC's encoder, and here
```

A high NET or LOST is the network's doing (Wi-Fi, a VPN, a relay), a high
DECODE this device's: a smaller Size or Frame rate helps.

### A TV, and USB keyboards, mice and gamepads

**HDMI.** Plug a TV into the HDMI port and press **Ctrl+Alt+N** while
streaming: the picture moves to the TV, scaled to it by the display
hardware, and the panel says how to bring it back. Ctrl+Alt+N again
returns it. **Show on: HDMI** in Stream settings starts there. With
**Sound out: Auto** the sound goes with the picture, to the TV's speakers
(see Sound below). The stream keeps its size: for a
TV, 1280 x 720 at 60 fps is the smoothest, for games; 1920 x 1080 at 30
the sharpest, for a desktop; 1600 x 900 at 30 between. If Gh0st's Desktop
is open on the TV, close it first: one program drives the TV at a time.

On HDMI the panel shows what's going on:

```
        ON HDMI
PC 1920X1080 29/30 FPS     the stream's size; frames that arrived each
                           second, of those asked for
   TV 1920X1200 60HZ       the TV's mode, and its error if it's black
 HARDWARE DECODE  8 MS     the decoder, and its time a frame
       KEYBOARD            the keys' mode, when it changes
 CTRL+ALT+N: BACK HERE
```

Fewer frames than asked for means Wi-Fi, the PC or the decoder isn't
keeping up; a still desktop sends fewer too, as the PC sends a frame only
when something changes.

If the TV stays black, the panel shows the TV's mode and the display's
error. To test the TV without a stream, run this in a terminal on the
CardputerZero; it shows colour bars and says what the display did:

```sh
/usr/share/APPLaunch/bin/moonzero-gs hdmi
```

**Hardware decoding.** The CardputerZero's chip has its own H.264
decoder, good for about 1920 x 1080 at 30 fps, or as many pixels a
second at another size (1280 x 720 at 60), which moonzero uses when it
answers; on HDMI its pictures go to the TV without a copy. Where it
doesn't answer, software decoding takes over by itself, which manages
about 1280 x 720 at 30 fps. To see what this device does, run this in a
terminal with moonzero closed: it decodes a second of 1080p both ways and
says how fast each went (`--hdmi 1` shows the hardware's pictures on a TV):

```sh
/usr/share/APPLaunch/bin/moonzero-gs decode-test
```

**Sound.** Stream settings' **Sound out** picks where the PC's sound
plays:

| Sound out | Plays on |
|---|---|
| Auto | The TV while the picture is on HDMI, else this device's usual output (the one Gh0st's Settings picks) |
| Speaker / jack | The built-in speaker, or headphones in the 3.5 mm jack: the sound driver switches to them by itself when they're plugged in |
| HDMI | The TV's speakers |
| USB-C / USB | A USB-C headset or adapter, or any USB sound card |
| Bluetooth | A connected Bluetooth speaker or headphones (pair it in Settings first) |

Only moonzero's sound moves: the system's own output stays as it is. If
the one picked isn't there, the sound plays as usual and, after looking
for a few seconds, the screen says so (`NO BLUETOOTH SOUND`). To see the
outputs and which one each choice picks, run this in a terminal:

```sh
/usr/share/APPLaunch/bin/moonzero-gs sound
```

**USB and Bluetooth devices** go to the PC as they are, while the stream
runs, plugged in before it starts or during it:

| Device | On the PC |
|---|---|
| Keyboard | Every key, Esc and the F keys included |
| Mouse | Its moves, buttons and wheel, at full speed |
| Gamepad | An Xbox-style controller, up to four, with rumble where the pad has it. Start+Select+LB+RB held ends the stream |

Xbox, PlayStation, Nintendo Switch Pro and most USB pads work. On Gh0st
OS, moonzero asks for every input device (`keyboard` permission) the first
time it opens: allow it, or USB devices stay unseen. On M5's stock
firmware the user must be in the `input` group, as the default user is.

On Gh0st OS the shell reads a mouse too: a middle or side button held 3 s
closes the app there, as Esc held does.

### Stream settings

| Setting | Default | |
|---|---|---|
| Size | 640 x 360 | What the PC sends: 320 x 180 to 1920 x 1080. Bigger is sharper and costs more to decode |
| Frame rate | 30 fps | 10, 15 or 20 is plenty for a desktop, as sharp with less to send; games and video want 30 or more. 60 is smoother on a strong Wi-Fi link. The decoder keeps up with 1280 x 720 at 60, not 1600 x 900 or 1920 x 1080 at 60 |
| Bitrate | Auto | About 1 Mbps at 640 x 360, 5 at 1280 x 720, 7.5 at 1600 x 900, 10 at 1920 x 1080, at 30 fps; twice that at 60, half at 15. Lower it on weak Wi-Fi |
| Hardware decoding | On | The chip's video decoder; software takes over where it doesn't answer |
| Picture | Fill | Fill crops the sides of a wide picture; Whole shows it all with bars |
| Sound | On | |
| Sound on the PC too | Off | |
| Sound out | Auto | Where the sound plays: Auto (with the picture), Speaker / jack, HDMI, USB-C / USB, Bluetooth |
| Show on | Screen | The screen here, or a TV on the HDMI port. Ctrl+Alt+N switches in a stream |
| Start in | Keyboard | Keyboard, mouse or air mouse. Ctrl+Alt+Space or Ctrl+Alt+M switches in a stream |
| Zoom at | Pointer | Pointer: zooms in where the pointer is, and follows it. Last place: where you last looked, first the middle; only you move it (see Zoom), and the pointer is left alone |
| Air mouse | Normal | How far the pointer goes as you turn: Slow, Normal, Fast. Off leaves it out of Ctrl+Alt+Space |
| PC screens | 2 | How many screens the PC has, for Ctrl+Alt+S and Ctrl+Alt+E |
| Screen 1 is | Leftmost | Where the first of them stands, for Ctrl+Alt+E |
| Show numbers | Off | Frames a second, delay and lost frames over the picture. Ctrl+Alt+I switches in a stream |
| Watch only | Off | No key, mouse or gamepad reaches the PC. moonzero's own shortcuts work from the CardputerZero's keys |
| Quit the game on Esc | Off | Leaving a stream also quits what runs on the PC, unsaved work and all. Not when the connection is lost or you go to another app |

## What moonzero keeps, and sends

- It talks only to the PCs you add, on ports Sunshine listens on, and,
  when you add a PC, asks this network for GameStream PCs (multicast DNS,
  and a knock on port 47989 at each address around). No analytics, no
  other servers.
- `~/.config/moonzero/hosts`: the PCs you added.
- `~/.config/moonzero/client/`: this device's pairing certificate and key.
- `~/.config/moonzero/pins/`: each PC's certificate, learnt while pairing.
  Every HTTPS request accepts that certificate and no other.
- All of it is readable only by you (mode 0600 in 0700 folders). The
  settings are in `~/.config/cardputerzero/config.json`, under `moonzero`.

## Limits of 0.11.0

- No HEVC, AV1 or HDR. Finding PCs looks on IPv4 networks only (a PC's
  IPv6 address can still be typed).
- On HDMI the stream keeps the size it started with.
- Sound out can't play on the speaker while headphones are in the jack:
  the sound driver switches between them by the jack alone.
- A gamepad's touchpad, gyro and lights don't reach the PC.
- Going behind another app (Fn+Tab) or the screen going dark ends the
  stream; the game keeps running on the PC and resumes when you stream it
  again.

## How it's built

```
src/app/      moonzero, in Rust: the pages (PCs, pairing, apps, stream,
              settings)
src/gs/       moonzero-gs, in C++: GameStream HTTP with certificate
              pinning, pairing, the stream, H.264 to the panel, Opus to
              PulseAudio, keys to keyboard and mouse events, the gyro
              to the air mouse, USB devices (devices.cpp), HDMI (hdmi.cpp,
              and the panel's note, hdminote.cpp)
tests/        a pretend GameStream host, a decoding test, a key test,
              an air mouse test, a USB devices test
scripts/      the Docker build, which GitHub runs too
tools/        install.sh, the one-line install for the CardputerZero
.github/      the GitHub build and release
skills/       the Gh0st app skills (see AGENTS.md)
```

The stream page starts `moonzero-gs stream` as its job, gives it the screen
with `hold_screen` once the stream is up, and passes it every key's press,
repeat and release over a socket pair: it is a raw-key page, which only
the Rust SDK offers. Esc closes the page, and the SDK sends the helper
SIGTERM.

### Testing on a PC

```sh
ONLY=gs ./build.sh                                # the helper alone
python3 tests/mock_host.py --pin 4321 &           # needs Python's cryptography
build/moonzero-gs info --host 127.0.0.1
build/moonzero-gs pair --host 127.0.0.1 --pin 4321
build/moonzero-gs apps --host 127.0.0.1
tests/run-mock-test.sh                            # all of the above, checked
tests/run-decode-test.sh                          # H.264 to the panel, as PNGs
tests/run-input-test.sh                           # keys to the PC
tests/run-gyro-test.sh                            # the air mouse, on a pretend gyro
tests/run-devices-test.sh                         # USB keyboards, mice, gamepads, the TV's layout
tests/run-sound-test.sh                           # which output the sound plays on
tests/run-find-test.sh                            # finding the mock PC, by knock and by multicast DNS
TARGET=host ./build.sh                            # the app too, for this PC
build/moonzero --sim frames < keys.txt            # each frame as a PNG
```

## Licence

GPL-3.0-or-later (`LICENSE`). moonzero-gs is built on
[moonlight-common-c](https://github.com/moonlight-stream/moonlight-common-c)
(GPL-3.0), with ENet and nanors (MIT). The app is built on the Gh0st SDK,
whose fonts, icons and code are listed in `gh0st-app-NOTICES.txt`, shipped
in the package. If you share the `.deb`, share this source with it.
