"""Offline fake of the E-M10 OI.Share endpoints.

Lets em10ctl run and be exercised without the camera. Returns the same XML/text
shapes and mode rules the real firmware does, with a small
in-memory state so set_camprop and the shutter actually change something you
can see. Pass `Camera(transport=Sim())`.
"""
from __future__ import annotations
import re, time
from oishare import CameraError

REC_ONLY = {"/get_camprop.cgi", "/set_camprop.cgi", "/exec_shutter.cgi",
            "/exec_takemotion.cgi", "/exec_takemisc.cgi"}
PLAY_ONLY = {"/get_unusedcapacity.cgi", "/get_dcffilenum.cgi"}

# current value + value list, as the E-M10 v1.4 reports them (com=desc)
PROPS = {
    "takemode":      ("P",      "iAuto P A S M ART".split()),
    "drivemode":     ("normal", "normal continuous-H continuous-L selftimer customselftimer".split()),
    "focalvalue":    ("5.6",    "3.5 4.0 4.5 5.0 5.6 6.3 7.1 8.0 9.0 10 11 13 14 16 18 20 22".split()),
    "expcomp":       ("0.0",    "-5.0 -4.7 -4.3 -4.0 -3.7 -3.3 -3.0 -2.7 -2.3 -2.0 -1.7 -1.3 -1.0 "
                                "-0.7 -0.3 0.0 +0.3 +0.7 +1.0 +1.3 +1.7 +2.0 +2.3 +2.7 +3.0 +3.3 "
                                "+3.7 +4.0 +4.3 +4.7 +5.0".split()),
    "shutspeedvalue":("250",    'livetime livebulb 60" 50" 40" 30" 25" 20" 15" 13" 10" 8" 6" 5" 4" '
                                '3.2" 2.5" 2" 1.6" 1.3" 1" 1.3 1.6 2 2.5 3 4 5 6 8 10 13 15 20 25 30 '
                                '40 50 60 80 100 125 160 200 250 320 400 500 640 800 1000 1250 1600 '
                                '2000 2500 3200 4000'.split()),
    "isospeedvalue": ("Auto",   "Auto Low 200 250 320 400 500 640 800 1000 1250 1600 2000 2500 3200 "
                                "4000 5000 6400 8000 10000 12800 16000 20000 25600".split()),
    "wbvalue":       ("0",      "0 18 16 17 20 35 64 23 256 257 258 259 512".split()),
    "artfilter":     ("ART01",  "ART01 ART02 ART03 ART04 ART05 ART06 ART07 ART08 ART09 ART10 ART11 "
                                "ART12 ARTBKT".split()),
    "bulbtimelimit": ("8",      "1 2 4 8 15 20 25 30".split()),
    "digitaltelecon":("off",    ["on", "off"]),
    "noisereduction":("off",    ["off", "on", "auto"]),
    "lowvibtime":    ("0",      "0 1 125 250 500 1000 2000 4000 8000 15000 30000".split()),
    "touchactiveframe":("0048-0036_0224x0168", []),
}


class Sim:
    def __init__(self):
        self.state = {k: v[0] for k, v in PROPS.items()}
        self.mode = "play"
        self.shots = 5878                       # the seller's stated count
        self.focus = 0                          # pulses moved through exec_focus.cgi
        self.files = [{"dir": "/DCIM/100OLYMP", "name": f"P10{n:05d}.JPG",
                       "size": 6_200_000 + n * 1000} for n in range(1, 25)]

    def __call__(self, path, body=None):
        p, _, qs = path.partition("?")
        q = dict(kv.split("=", 1) for kv in qs.split("&") if "=" in kv)
        if (p in REC_ONLY and self.mode != "rec") or (p in PLAY_ONLY and self.mode != "play"):
            raise CameraError(f"{p}: HTTP Error 520 (camera in {self.mode} mode)")
        r = self._route(p, q, body)
        return r.encode() if isinstance(r, str) else r

    def _route(self, p, q, body):
        if p == "/get_connectmode.cgi":
            return "<?xml version=\"1.0\"?><connectmode>private</connectmode>"
        if p == "/switch_cammode.cgi":
            self.mode = q.get("mode", "rec"); return ""
        if p == "/get_caminfo.cgi":
            return "<?xml version=\"1.0\"?><caminfo><model>E-M10</model></caminfo>"
        if p == "/get_unusedcapacity.cgi":
            return "<?xml version=\"1.0\"?><unused>4294967295</unused>"
        if p == "/get_dcffilenum.cgi":
            return f"<?xml version=\"1.0\"?><dcffile>{len(self.files)}</dcffile>"
        if p == "/get_camprop.cgi":
            name = q.get("propname", "")
            cur = self.state.get(name, "")
            if q.get("com") == "desc":
                vals = PROPS.get(name, (None, []))[1]
                enum = f"<enum>{' '.join(vals)}</enum>" if vals else ""
                return (f"<?xml version=\"1.0\"?><desc><propname>{name}</propname>"
                        f"<attribute>getset</attribute><value>{cur}</value>{enum}</desc>")
            return f"<?xml version=\"1.0\"?><get><value>{cur}</value></get>"
        if p == "/set_camprop.cgi":
            name = q.get("propname", "")
            m = re.search(rb"<value>(.*?)</value>", body or b"")
            if m and name in self.state:
                self.state[name] = m.group(1).decode()
            return ""
        if p == "/exec_shutter.cgi":
            self.shots += 1; return ""
        if p == "/exec_takemotion.cgi":
            if q.get("com") == "starttake":
                self.shots += 1
            return ""
        if p == "/exec_takemisc.cgi":
            if q.get("com") == "getlastjpg":
                return b"\xff\xd8\xff\xe0SIMJPEG\xff\xd9"
            return ""
        if p == "/get_imglist.cgi":
            if q.get("DIR", "/DCIM") == "/DCIM":     # attribute 16 = directory
                return "VER_100\n/DCIM,100OLYMP,0,16,23877,32172"
            lines = ["VER_100"] + [f"{f['dir']},{f['name']},{f['size']},0,23877,32172"
                                   for f in self.files]
            return "\n".join(lines)
        if p == "/get_resizeimg.cgi":
            return b"\xff\xd8\xff\xe0SIMJPEG\xff\xd9"
        if p == "/exec_pwoff.cgi":
            return ""
        if p == "/exec_focus.cgi":              # the adabit firmware's; answered as get_connectmode
            self.focus += int(q.get("move", "0"))
            return "<?xml version=\"1.0\"?><connectmode>private</connectmode>"
        return "<?xml version=\"1.0\"?><ok/>"
