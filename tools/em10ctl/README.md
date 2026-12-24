# em10ctl — the real menu

A Magic Lantern-style menu that **actually drives the camera**, over the OM-D
E-M10's own OI.Share Wi-Fi HTTP API — the one extracted and verified from
firmware v1.4 (`../../notes/oishare-capability.xml`). It reads and sets live
settings, fires the shutter, runs a Live Bulb / intervalometer, grabs the last
frame and lists the card. It speaks only the documented remote-control CGI, so
**it never flashes firmware and cannot brick the body** — which is why this,
not a native on-camera overlay, is the "real" menu that's safe to run.

```
# join the camera's own Wi-Fi AP (its SSID is E-M10-P-XXXXXXXX, shown on the
# camera under Wi-Fi settings; the camera is at 192.168.0.10). A second
# adapter keeps your normal network up while you're on the camera's AP, then:
./em10ctl.py                 # live
./em10ctl.py --host 10.0.0.9 # different address
./em10ctl.py --sim           # offline demo — no camera needed
```

Keys: `↑/↓` move · `←/→` change value or switch tab · `Tab` next tab ·
`↵` activate · `r` refresh · `q` quit.

## What it controls (live, over Wi-Fi)

- **Expose** — take mode, ISO, shutter, aperture, exposure comp, white balance,
  art filter, drive mode. Each reads its allowed values from the camera
  (`get_camprop com=desc`) and writes with `set_camprop`.
- **Shoot** — take a picture, half-press AF, start a **Live Bulb** capped at the
  bulb-time limit (`exec_takemotion starttake&upperlimit=`), and an
  **intervalometer** built on repeated takes.
- **Lens** — drive the powered EZ zoom (`ctrlzoom`), digital teleconverter,
  and on the adabit firmware step the focus by lens motor pulses
  (`exec_focus.cgi?move=N`, `../../notes/focus.md`) and shoot a focus
  bracket with it: take, step, take, then back to the start. Lens in MF.
- **Files** — free space, frame count, grab the last JPEG, list the card.
- **Info** — connect mode, model, firmware, power off, plus the service-menu
  shutter-count recipe.

## What it deliberately does *not* do

Firmware-only findings are shown greyed with a note, not performed here,
because they need a flash this tool won't do:

- the movie 29-min → 9 h patch (`video-29min`),
- raising the Bulb/Time menu ceiling past 30 min (array at `0x7DC473F8`).

Those live in the firmware notes. A native on-camera ML overlay would mean
grafting code into the image and flashing it — the infeasible, brick-risky
path documented throughout `../../notes/`. This tool gets the same menu and
real control without that risk.

## Layout

- `oishare.py` — the HTTP client: the exact CGI the firmware serves, plus a
  `transport=` hook so a fake can stand in for the camera.
- `sim.py` — an offline fake of those endpoints with a little state, so the
  menu runs and is testable before the camera arrives.
- `em10ctl.py` — the curses UI (tabs, selection bar, help line, popups).

Tested live on the body (2026-10-05, firmware 1.4) and against the simulator,
which mirrors the camera's real value lists, XML shapes and mode rules:
properties, free space and file count, card listing, remote shutter, EZ zoom,
last-JPEG grab and the UI's live cells. The camera answers property, shutter,
zoom and live-view calls only in rec mode and free space / file count only in
play (HTTP 520 otherwise); `Camera` switches mode on its own. Free space
saturates at 4 GiB. Live view streams 640×480 JPEG over RTP/UDP at ~21 fps.
Not exercised live yet: Live Bulb, the intervalometer, and the focus steps
and bracket (simulator only).
