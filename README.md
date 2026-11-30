# LocalSend for Nintendo Switch

A native Switch homebrew app (`.nro`) that speaks the [LocalSend protocol](https://github.com/localsend/protocol)
v2.2, so a Switch can swap files and text messages with the [LocalSend](https://localsend.org) apps on phones and
computers. It is an independent C++ implementation on libnx, with mbedtls for TLS and a small SDL2 interface in the
style of LocalSend's (rail with Receive, Send and Settings; teal Material 3 colours in dark or light; the Inter font,
plus the console's fonts for names in other scripts).

This is an unofficial client: it is not made or endorsed by the LocalSend project, and contains none of its code or
artwork.

| Receive | Send |
|---|---|
| ![Receive tab](docs/screenshots/receive.png) | ![Send tab with two screenshots picked and a device found](docs/screenshots/send.png) |

![Settings in the light theme](docs/screenshots/settings-light.png)

## What it does

- **Receive** files and text messages. The Switch appears in other devices' LocalSend lists. Received files go to
  `sdmc:/LocalSend` (you can change this). Each request asks you to accept, unless Quick Save is on. You can also set a
  PIN that senders must enter.
- **Send** files from the SD card or a typed message to any device LocalSend finds. The Media card opens the
  screenshot and video album (`sdmc:/Nintendo/Album`, or any folder you set). If the receiver asks for a PIN, the
  Switch keyboard opens.
- **Discovery** works like the official app: multicast announcements on `224.0.0.167:53317`, answered with an HTTP
  register request. "Scan network" (Y) also asks every address of the local /24 directly, for networks that drop
  multicast.
- **Encryption** is on by default, as in the official app: HTTPS with a self-signed RSA-2048 certificate. Peers
  identify the Switch by the certificate's SHA-256 fingerprint, and it presents the certificate as a client
  certificate, which current LocalSend versions require. It also checks each peer's certificate against the
  fingerprint the peer announced. The key is generated on first start, which takes a few seconds, and is kept in
  `sdmc:/config/localsend`.
- **Updates** come from this repository's GitHub releases. At start (unless turned off) the app asks GitHub for the
  newest release; Settings › Updates shows it, downloads `localsend.nro`, checks its size and SHA-256, puts it in place
  of the running copy and restarts. GitHub is reached over HTTPS with certificates checked against the Mozilla CA list
  in `resources/certs`.
- **Theme**: dark or light, or the same as the console's (Basic Black or Basic White).

Not included: the browser download link ("share via link"), WebRTC, IPv6, and sending whole folders. Only one
transfer runs at a time, as in the official app.

## Running it

Download `localsend.nro` from the [releases](https://github.com/JohnUzoka/localsend-nx/releases), copy it to
`sdmc:/switch/localsend/` and start it from the homebrew menu; later versions install from inside the app. Launch the
menu through a game (hold R while starting one) rather than the album: applet mode gives homebrew only a small share
of the network sockets and memory. The console doesn't dim or sleep while a transfer runs.

Controls: the D-pad or left stick moves, A selects, B goes back, L/R switch tabs, + quits. The touch screen works
too (tap to select, drag lists). In the file picker, Y picks every file in the folder and X finishes.

The app writes `sdmc:/config/localsend/log.txt` on each start, for troubleshooting.

### Switch 2 (untested)

`localsend-switch2.nro` is a native Switch 2 build for [kaiHEN](https://github.com/ouncebrew/kaihen) (ounce-hbmenu):
the same app built with libounce (kaiHEN's libnx) and drawing through OunceVK's EGL. It has not been run on a Switch 2
yet; reports are welcome. It updates itself only to a release's `localsend-switch2.nro`, and the Switch build only to
`localsend.nro`.

## Building

Everything builds in Docker; nothing gets installed on the host.

```sh
scripts/build.sh switch    # -> build_switch/localsend.nro (devkitpro/devkita64 image)
scripts/build.sh switch2   # -> build_switch2/localsend-switch2.nro (docker/switch2.Dockerfile)
scripts/build.sh desktop   # -> build/localsend, a Linux build for trying it without a console
```

The Switch 2 image is devkitPro's with the Switch 2 devkit installed by
[ounce-devkit](https://github.com/ouncebrew/ounce-devkit) at a pinned commit, plus SDL2 2.28.5 built for it (the
Switch 2 devkit has none) from devkitPro's Switch patch, pointed at libounce and OunceVK. No emulator runs kaiHEN
homebrew, so the build ends by checking what files can tell: libounce's OUN0 mark in the `.nro` (ounce-hbmenu warns
about programs without it) and that the link map has libounce, OunceVK and the Switch 2 SDL2, and nothing from libnx
or Switch 1 Mesa.

The desktop build uses the same code; keys stand in for buttons (arrows, Enter = A, Esc = B, X, Y, Q/E = L/R,
P = +) and the terminal for the keyboard. It keeps its settings in `~/.config/localsend-switch`, and its Docker image
builds mbedtls 2.28 from source to match the version devkitPro ships.

## Layout

- `src/core/`: the protocol, with no UI dependency. It has TLS and identity (`net`), a minimal HTTP/1.1 client and
  server (`http`), DTOs and settings (`protocol`), multicast and scan discovery (`discovery`), the receiving server
  (`server`), and the send job (`sender`).
- `src/ui/`: the interface. `gfx` draws (shapes, text with font fallback, Material icons, the logo), `ui` handles
  input, focus and scrolling for immediate-mode pages, `app` runs the loop and holds the state, and `pages` has every
  screen: the main rail and tabs, the file picker, the transfer screens and the dialogs.
- `resources/`: the romfs: Inter, Material Icons, the CA certificates and the homebrew menu icon.
- `docs/screenshots/`: the pictures above, from the desktop build.
- `assets/`: the logo and the menu icon as SVG, the sources of `Gfx::logo` and `resources/icon/icon.jpg`.

## License

MIT, see [LICENSE](LICENSE). Bundled third-party files keep their own licenses: Inter (SIL Open Font License,
`resources/font/Inter-LICENSE.txt`), Material Icons (Apache 2.0, `resources/material/LICENSE.txt`), nlohmann/json
(MIT, `third_party/nlohmann/LICENSE.MIT`) and the CA certificates (from Mozilla via curl.se, MPL 2.0).
