# qunub-pen

A macOS userspace driver that gives the **Qunub 14" OLED touch monitor** (and
other panels using the same **ILITEK-2901** digitizer, USB `VID 0x056A /
PID 0x0001`) real **pen pressure and tilt** — plus proper hover, palm rejection,
a working side button, and finger multitouch.

No kernel extension, no SIP changes, no special Apple entitlements. It reads the
pen's raw HID reports and re-emits proper Core Graphics tablet events.

> **Heads up — this is fully vibecoded.** It was built by iterating with an AI
> against a single physical unit until the pen worked, and tested on exactly one
> setup (one Qunub panel, Apple Silicon, recent macOS, Krita). Nothing is
> guaranteed. It made *mine* work well enough that I stopped looking inside too
> hard. Use at your own risk — read the source, and PRs/fixes are very welcome.

## Why this exists

macOS has no built-in support for pen pressure from generic external touch
displays. Out of the box the pen is just a mouse: it moves the cursor but there's
no pressure, tilt, or clean pen-up/down, and it draws while merely hovering.
This driver fixes that entirely, in userspace.

## What works

- **Pressure** (calibrated from the pen's raw 0–4095 range)
- **Tilt** (X/Y)
- **Hover** — the app cursor tracks the pen before it touches
- **Clean contact** — draws only on real tip contact, releases instantly on lift
- **Accurate display mapping** (with a calibration mode)
- **Side button** → right-click
- **Palm rejection** while drawing
- **Finger multitouch preserved** when the pen is away (single-finger cursor,
  two-finger scroll, and the panel's built-in gesture shortcuts — Exposé,
  desktop switch, zoom)
- **Auto-attach** — runs as a login service and grabs the monitor whenever it's
  plugged in

Tested on Apple Silicon, recent macOS, in Krita.

## Will this work with my monitor?

This targets any touch/pen monitor whose stylus digitizer is an **ILITEK-2901**
controller — USB vendor `0x056A`, product `0x0001`. Many inexpensive portable
"OLED 4K touch monitor with stylus/pen" panels (sold as **Qunub** and various
rebrands) use it.

To check yours: **About This Mac → System Information → USB**, look for
`ILITEK` — or run `make tools && ./hiddump` and confirm a `usagePage=13`
digitizer. If your pen currently shows up on macOS as a plain mouse with no
pressure, this is very likely your fix.

**Symptoms this solves** (i.e. what you probably searched for):

- pen / stylus acts like a mouse on macOS — no pressure sensitivity
- touchscreen monitor stylus has no pressure or tilt in Krita / Photoshop on Mac
- portable USB-C touch monitor pen works on Windows but not on Mac
- generic / ILITEK / non-Wacom tablet pressure on macOS; a Wacom-driver alternative
- pen draws while hovering / no clean pen-up-down on a Mac touch display

## Build

```sh
make
```

Requires the Xcode command-line tools (`clang`).

## Run

```sh
./qunub-pen --tablet
```

No `sudo`. Flags:

- `--tablet` — full pressure-tablet mode (omit for a plain, well-behaved pointer)
- `--calibrate` — capture your panel's X/Y and pressure ranges to `~/.pendriver.cal`
- `--debug` — stream decoded pen reports
- `PEN_BASELINE=0.2 ./qunub-pen --tablet` — tune the pressure floor (0–1)

### Calibrate (recommended)

```sh
./qunub-pen --calibrate
```
Drag the pen into all four corners/edges and press from light to hard a few
times, then Ctrl-C. Saved and loaded automatically.

## Install as a login service

```sh
./install.sh      # builds, signs, installs + starts the LaunchAgent
./uninstall.sh    # removes everything, cleanly
```

After installing, grant the two permissions below, then:
`launchctl kickstart -k gui/$(id -u)/com.qunub-pen.driver`

## Security & permissions

This is a driver: it reads an input device and synthesizes input events, so
macOS requires two permissions. You should understand exactly what they cover
before granting them — please read the source (`qunub-pen.c` is a single file).

**Input Monitoring** — required to read the pen's HID reports.
macOS phrases this grant as *"would like to receive keystrokes from any
application."* That wording is macOS's generic label for low-level input access;
it does **not** mean this tool logs your keyboard. The driver opens **only** the
ILITEK device, matched by USB vendor/product ID (`0x056A`/`0x0001`) in
`attachDevices()`, and reads only that device's pen/touch reports. It never
opens, taps, or inspects your keyboard or any other device.

**Accessibility** — required to post the corrected pen and cursor events
(pressure/tilt tablet events, clicks, and — when the pen is away — the panel's
own finger-gesture shortcuts like Exposé and zoom).

What it does **not** do:

- No `sudo`/root, no kernel extension, no system extension, no SIP changes.
- No network access, no telemetry, no analytics.
- The only file it writes is your calibration (`~/.pendriver.cal`).
- It ignores every device except the matched ILITEK panel.

Both permissions are revocable at any time in System Settings → Privacy &
Security, and `./uninstall.sh` removes everything else the tool installed.

## How it works

The panel exposes the pen on two HID interfaces: a fake Generic-Desktop **Mouse**
(`usagePage 1 / usage 2`) that macOS binds to (why the pen "acts like a mouse"),
and a **Digitizer** (`usagePage 13 / usage 4`) carrying the real pen report
(`0x0d`, with pressure + tilt), the finger report (`0x04`), and firmware
gesture→keyboard reports (`0x0b`).

`qunub-pen`:

1. **Seizes both interfaces** via direct IOKit `IOHIDDeviceOpen(...SeizeDevice)`
   (not `IOHIDManager`, whose non-exclusive open makes the seize a no-op), so
   macOS stops generating its own conflicting mouse/touch/gesture events.
2. **Parses the pen report** (layout below).
3. **Re-emits Core Graphics tablet events**: a real `kCGEventTabletProximity`
   event, then mouse events tagged `kCGEventMouseSubtypeTabletPoint`. Two details
   are essential for apps (Qt/Krita) to treat them as a tablet:
   - the point events' `kCGTabletEventDeviceID` must match the proximity event's
     (Qt correlates points to a proximity-registered device by id), and
   - pressure must be set on `kCGMouseEventPressure` (what `[NSEvent pressure]`
     reads), not only `kCGTabletEventPointPressure`.
4. **Forwards finger gestures** (mouse `0x05` + keyboard `0x0b`) back to the
   system, but only while the pen is out of range, so drawing always wins.

### Pen report `0x0d` (12 bytes)

| byte | field |
|------|-------|
| 0 | report id (`0x0d`) |
| 1 | buttons: bit0 TipSwitch, bit1 Barrel, bit2 Eraser, bit3 Invert, bit4 InRange, bit5 2ndBarrel |
| 2–3 | X (16-bit LE, 0–16384) |
| 4–5 | Y (16-bit LE, 0–16384) |
| 6–7 | Tip Pressure (16-bit LE, 0–4095) |
| 8–9 | X tilt (int16, ±900 = ±90°) |
| 10–11 | Y tilt (int16) |

## Reverse-engineering tools

Utilities used to work out the protocol (handy for other panels): `make tools`

- `hiddump.c` — dump each HID interface's report descriptor + live reports
- `hidcapture.c` — passively log every report from every interface (deduped)
- `eventmon.m` — monitor the NSEvent stream (subtype/pressure) reaching apps
- `parse_hid.py` — fully decode a HID report descriptor
- `vhidtest.c` — probes whether virtual-HID (`IOHIDUserDevice`) is allowed;
  it isn't without an Apple entitlement, which is why this uses event re-emission

## Limitations

- The pen tip has a physical **activation force**: very light touches send no
  data, so you must press slightly to engage. Once engaged, pressure is smooth.
- Pressure resolution is whatever the panel reports; `--calibrate` remaps its
  usable band to a full 0–100% curve.

## Credits

- [LukeLogix/android-display](https://github.com/LukeLogix/android-display) — the
  `CGEvent` tablet-injection recipe
- Qt's `qnsview_tablet.mm` — revealed the deviceID-correlation requirement

## License

MIT
