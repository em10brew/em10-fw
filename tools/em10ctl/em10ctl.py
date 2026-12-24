#!/usr/bin/env python3
"""em10ctl — a Magic Lantern-style menu that actually drives the camera.

This is the "real" menu: a curses UI over the OM-D E-M10's own OI.Share Wi-Fi
API (the one extracted and verified from firmware v1.4). It reads and sets the
camera's live settings, fires the shutter, runs a Live Bulb / intervalometer,
streams the last frame and lists the card — all over HTTP, so it never touches
firmware and cannot brick the body.

  Connect the laptop to the camera's Wi-Fi, then:
      ./em10ctl.py                 # live, talks to 192.168.0.10
      ./em10ctl.py --host 1.2.3.4  # another address
      ./em10ctl.py --sim           # offline demo (camera not needed)

Keys:  ↑/↓ move   ←/→ change value / switch tab (Tab too)   ↵ activate
       r rear-sync refresh    q quit
Firmware-only findings (the movie-limit patch, the bulb-array edit) are shown
greyed with a note; they need a flash and are not done here. The focus steps
and the focus bracket on the Lens tab need the adabit firmware's
exec_focus.cgi. See ../../notes/ for those.
"""
from __future__ import annotations
import argparse, curses, sys, time
from oishare import Camera, CameraError, SETTABLE
from sim import Sim

# ---- menu model --------------------------------------------------------
# A page is a list of rows. A row is one of:
#   ("prop", label, propname)                 live, settable enum from camera
#   ("ro",   label, getter)                   read-only live value (callable)
#   ("act",  label, fn)                        an action (callable(cam,ui))
#   ("note", label, text)                      greyed info / firmware-only
PAGES = []   # filled in build_pages() once we have a camera


def build_pages(cam: "Ui"):
    c = cam.cam
    def cap(_c, _u):
        try:
            free = c.unused_capacity()
            return "> 4 GB free" if free >= 0xFFFFFFFF else f"{free//(1024*1024)} MB free"
        except CameraError as e: return f"err: {e}"
    return [
        ("Expose", [
            ("prop", "Take Mode",      "takemode"),
            ("prop", "ISO",            "isospeedvalue"),
            ("prop", "Shutter",        "shutspeedvalue"),
            ("prop", "Aperture",       "focalvalue"),
            ("prop", "Exp. Comp",      "expcomp"),
            ("prop", "White Balance",  "wbvalue"),
            ("prop", "Art Filter",     "artfilter"),
            ("prop", "Drive",          "drivemode"),
        ]),
        ("Shoot", [
            ("act",  "Take Picture",      act_take),
            ("act",  "Half-press (AF)",   lambda c, u: c.shutter("1stpush") or "AF"),
            ("ival", "Live Bulb limit",   "bulbtimelimit"),
            ("act",  "Live Bulb now",     act_bulb),
            ("act",  "Intervalometer…",   act_interval),
            ("note", "Bulb max > 30 min", "firmware edit (0x7DC473F8) — not done here"),
        ]),
        ("Lens", [
            ("act",  "Zoom Wide",   lambda c, u: c.ctrl_zoom("widemove") or "wide"),
            ("act",  "Zoom Tele",   lambda c, u: c.ctrl_zoom("telemove") or "tele"),
            ("act",  "Zoom Stop",   lambda c, u: c.ctrl_zoom("off") or "stop"),
            ("prop", "Digital Tele","digitaltelecon"),
            ("act",  "Focus +10",   lambda c, u: c.focus_step(10) or "focus +10"),
            ("act",  "Focus -10",   lambda c, u: c.focus_step(-10) or "focus -10"),
            ("act",  "Focus +100",  lambda c, u: c.focus_step(100) or "focus +100"),
            ("act",  "Focus -100",  lambda c, u: c.focus_step(-100) or "focus -100"),
            ("act",  "Focus bracket…", act_bracket),
        ]),
        ("Files", [
            ("ro",   "Free space",  cap),
            ("ro",   "Frames",      lambda _c, _u: _count(c)),
            ("act",  "Grab last JPEG", act_grab),
            ("act",  "List card",      act_list),
        ]),
        ("Info", [
            ("ro",   "Connect mode", lambda _c, _u: _try(c.connect_mode)),
            ("ro",   "Model",        lambda _c, _u: _try(lambda: c.caminfo().get("model", "?"))),
            ("ro",   "Firmware",     lambda _c, _u: _try(lambda: c.caminfo().get("firmware", "not over Wi-Fi"))),
            ("note", "Shutter count","service menu: power+MENU, spanner▸Brightness▸INFO▸OK, U D L R Shutter U, pg2 MS row R"),
            ("note", "Movie 29min",  "firmware patch video-29min — flash required"),
            ("act",  "Power Off",    lambda c, u: (c.power_off(), "bye")[1]),
        ]),
    ]


def _try(fn):
    try: return str(fn())
    except CameraError as e: return f"err"
def _count(c):
    try: return str(c.dcf_filenum())
    except CameraError: return "?"


# ---- actions -----------------------------------------------------------
def act_take(c, u):
    c.switch_mode("rec"); c.take(); return "shot taken"

def act_bulb(c, u):
    try: secs = int(u.cam.describe_prop("bulbtimelimit")[0] or 30) * 60
    except CameraError: secs = 1800
    c.switch_mode("rec")
    u.flash(f"Live Bulb {secs//60} min — Enter again to stop early")
    c.live_bulb(secs)
    return f"bulb {secs//60}m started"

def act_interval(c, u):
    n = u.ask_int("Frames", 10); gap = u.ask_int("Interval sec", 5)
    if not n: return "cancelled"
    c.switch_mode("rec")
    for i in range(n):
        c.take(); u.flash(f"interval {i+1}/{n}"); u.refresh_now()
        if i < n - 1: time.sleep(max(0, gap))
    return f"interval done ({n})"

def act_bracket(c, u):
    # lens in MF, or the half-press refocuses; the steps are motor pulses
    n = u.ask_int("Frames", 10); step = u.ask_int("Pulses per frame", 20)
    if not n or not step: return "cancelled"
    c.switch_mode("rec")
    for i in range(n):
        c.take(); u.flash(f"bracket {i+1}/{n}"); u.refresh_now()
        if i < n - 1:
            c.focus_step(step); time.sleep(2)
    c.focus_step(-step * (n - 1))
    return f"bracket done ({n} x {step:+d}), focus back at the start"

def act_grab(c, u):
    data = c.last_jpeg()
    path = f"/tmp/em10-last-{int(time.time())}.jpg"
    open(path, "wb").write(data)
    return f"saved {len(data)}B -> {path}"

def act_list(c, u):
    try: files = [f for d in c.imglist() for f in c.imglist(f"{d['dir']}/{d['name']}")]
    except CameraError as e: return f"err {e}"
    u.popup("Card", [f"{f['name']:16s} {f['size']//1024:>7} KB" for f in files[:30]] or ["(empty)"])
    return f"{len(files)} files"


# ---- curses UI (Magic Lantern look) ------------------------------------
class Ui:
    def __init__(self, cam, live):
        self.cam = cam; self.live = live
        self.tab = 0; self.row = 0; self.msg = ""; self.cache = {}
        self.pages = build_pages(self)

    # colour pairs: 1 title/accent, 2 selected, 3 value, 4 dim, 5 warn, 6 ok
    def run(self, scr):
        curses.curs_set(0); scr.nodelay(False); scr.keypad(True)
        if curses.has_colors():
            curses.start_color(); curses.use_default_colors()
            curses.init_pair(1, curses.COLOR_CYAN, -1)
            curses.init_pair(2, curses.COLOR_BLACK, curses.COLOR_CYAN)
            curses.init_pair(3, curses.COLOR_YELLOW, -1)
            curses.init_pair(4, 8 if curses.COLORS > 8 else curses.COLOR_WHITE, -1)
            curses.init_pair(5, curses.COLOR_RED, -1)
            curses.init_pair(6, curses.COLOR_GREEN, -1)
        self.scr = scr
        self.draw()
        while True:
            k = scr.getch()
            page = self.pages[self.tab][1]
            if k in (ord("q"), 27): break
            elif k in (curses.KEY_DOWN, ord("j")): self.row = (self.row + 1) % len(page)
            elif k in (curses.KEY_UP, ord("k")): self.row = (self.row - 1) % len(page)
            elif k in (ord("\t"),): self.tab = (self.tab + 1) % len(self.pages); self.row = 0
            elif k == curses.KEY_RIGHT: self.change(+1)
            elif k == curses.KEY_LEFT: self.change(-1)
            elif k in (curses.KEY_ENTER, 10, 13, ord(" ")): self.activate()
            elif k in (ord("r"),): self.cache.clear(); self.flash("refreshed")
            self.draw()

    def change(self, d):
        kind, label, arg = self.pages[self.tab][1][self.row]
        if kind in ("prop", "ival"):
            self.step_prop(arg, d)
        else:   # left/right on a non-prop row switches tabs
            self.tab = (self.tab + d) % len(self.pages); self.row = 0

    def step_prop(self, name, d):
        try:
            cur, vals = self.cam.describe_prop(name)
        except CameraError as e:
            self.flash(f"err {e}"); return
        if not vals: self.flash("no options"); return
        i = vals.index(cur) if cur in vals else 0
        nv = vals[(i + d) % len(vals)]
        if name in SETTABLE:
            try: self.cam.set_prop(name, nv); self.cache.pop(name, None); self.flash(f"{name} = {nv}")
            except CameraError as e: self.flash(f"err {e}")
        else:
            self.flash(f"{name}: read-only over Wi-Fi")

    def activate(self):
        kind, label, arg = self.pages[self.tab][1][self.row]
        if kind == "act":
            try: self.flash(str(arg(self.cam, self)))
            except CameraError as e: self.flash(f"err {e}")
        elif kind == "note":
            self.popup(label, [arg])

    # --- value fetch with tiny cache ---
    def value(self, kind, arg):
        if kind == "prop" or kind == "ival":
            if arg in self.cache: return self.cache[arg]
            try: v = self.cam.get_prop(arg)
            except CameraError: v = "—"
            self.cache[arg] = v; return v
        if kind == "ro":
            return arg(self.cam, self)
        if kind == "note":
            return "flash"
        return ""

    # --- drawing ---
    def draw(self):
        s = self.scr; s.erase(); h, w = s.getmaxyx()
        A = curses.A_BOLD
        title = " Olympus OM-D E-M10  ·  fw 1.4  ·  em10ctl "
        tagself = "[SIM]" if not self.live else "[LIVE]"
        s.addstr(0, 0, title.ljust(w - len(tagself) - 1)[:w - len(tagself) - 1],
                 curses.color_pair(1) | A)
        s.addstr(0, max(0, w - len(tagself) - 1), tagself,
                 curses.color_pair(6 if self.live else 3) | A)
        # tab bar
        x = 1
        for ti, (name, _) in enumerate(self.pages):
            lab = f" {name} "
            s.addstr(1, x, lab, curses.color_pair(2) | A if ti == self.tab
                     else curses.color_pair(4))
            x += len(lab) + 1
        s.hline(2, 0, curses.ACS_HLINE, w)
        # rows
        page = self.pages[self.tab][1]
        for ri, (kind, label, arg) in enumerate(page):
            y = 4 + ri
            if y >= h - 3: break
            sel = ri == self.row
            dim = kind == "note"
            attr = curses.color_pair(2) | A if sel else (curses.color_pair(4) if dim else 0)
            s.addstr(y, 2, label.ljust(22)[:22], attr)
            if kind in ("prop", "ival"):
                v = self.value(kind, arg)
                arrows = "◂ %s ▸" % v if sel else v
                s.addstr(y, 26, arrows[:w - 28],
                         curses.color_pair(2) | A if sel else curses.color_pair(3))
            elif kind == "ro":
                s.addstr(y, 26, str(self.value(kind, arg))[:w - 28],
                         curses.color_pair(2) if sel else curses.color_pair(4))
            elif kind == "act":
                s.addstr(y, 26, "▶", curses.color_pair(6))
            elif kind == "note":
                s.addstr(y, 26, "flash only", curses.color_pair(5))
        # help / status
        s.hline(h - 3, 0, curses.ACS_HLINE, w)
        kind, label, arg = page[self.row]
        hlp = {"prop": "◂ ▸ change value (set on camera)",
               "ival": "◂ ▸ change the bulb/interval limit",
               "ro": "live value from the camera",
               "act": "↵ run this",
               "note": "↵ details — firmware/flash, not done over Wi-Fi"}[kind]
        s.addstr(h - 2, 2, hlp[:w - 4], curses.color_pair(4))
        if self.msg:
            s.addstr(h - 1, 2, ("» " + self.msg)[:w - 4], curses.color_pair(1) | A)
        s.addstr(h - 1, max(0, w - 26), "↑↓ move  ←→ val  q quit"[:24], curses.color_pair(4))
        s.refresh()

    def flash(self, m): self.msg = m
    def refresh_now(self): self.draw()

    def popup(self, title, lines):
        s = self.scr; h, w = s.getmaxyx()
        bw = min(w - 4, max(len(title) + 4, *(len(x) for x in lines), 20) + 4)
        bh = min(h - 4, len(lines) + 4)
        y0 = (h - bh) // 2; x0 = (w - bw) // 2
        win = curses.newwin(bh, bw, y0, x0); win.box()
        win.addstr(0, 2, f" {title} ", curses.color_pair(1) | curses.A_BOLD)
        for i, ln in enumerate(lines[:bh - 4]):
            win.addstr(2 + i, 2, ln[:bw - 4])
        win.addstr(bh - 1, 2, " any key ", curses.color_pair(4))
        win.refresh(); win.getch()

    def ask_int(self, prompt, default):
        s = self.scr; h, w = s.getmaxyx()
        curses.echo(); s.addstr(h - 1, 2, f"{prompt} [{default}]: ".ljust(w - 4))
        s.refresh()
        try: raw = s.getstr(h - 1, 2 + len(prompt) + 4, 6).decode().strip()
        except Exception: raw = ""
        curses.noecho()
        return int(raw) if raw.isdigit() else default


def main():
    ap = argparse.ArgumentParser(description="Magic Lantern-style menu over the E-M10 Wi-Fi API")
    ap.add_argument("--host", default="192.168.0.10")
    ap.add_argument("--sim", action="store_true", help="offline demo, no camera")
    a = ap.parse_args()
    cam = Camera(host=a.host, transport=Sim() if a.sim else None)
    if not a.sim:
        try: cam.connect_mode()
        except CameraError as e:
            print(f"Can't reach the camera at {a.host}: {e}\n"
                  f"Join the camera's Wi-Fi first, or run with --sim.", file=sys.stderr)
            return 1
    curses.wrapper(Ui(cam, live=not a.sim).run)
    return 0


if __name__ == "__main__":
    sys.exit(main())
