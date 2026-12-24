"""OI.Share HTTP client for the Olympus OM-D E-M10 (and OM-D siblings).

Speaks the exact CGI the E-M10 v1.4 firmware serves (verified against the
camera's own embedded capability descriptor, notes/oishare-capability.xml):
mode switch, camera-property get/describe/set, remote shutter + Live Bulb,
live view, and file listing/download. Default host is the camera's AP address.

Nothing here flashes or modifies firmware — it only drives the documented
remote-control API, so it cannot brick the camera.
"""
from __future__ import annotations
import socket, urllib.request, urllib.error, xml.etree.ElementTree as ET

HOST = "192.168.0.10"
UA = "OlympusCameraKit"            # the camera checks for an OI.Share-style UA
TIMEOUT = 8

# property name -> whether set_camprop accepts it (from the <set_camprop> block)
SETTABLE = {"takemode", "drivemode", "focalvalue", "expcomp", "shutspeedvalue",
            "isospeedvalue", "wbvalue", "artfilter"}
# get/describe also covers these read-mostly props
READABLE = SETTABLE | {"touchactiveframe", "noisereduction", "lowvibtime",
                       "bulbtimelimit", "digitaltelecon"}


class CameraError(RuntimeError):
    pass


class Camera:
    """Thin, synchronous client. Pass transport=... to inject a fake for tests."""

    def __init__(self, host=HOST, transport=None):
        self.host = host
        self.base = f"http://{host}"
        self._t = transport or self._http
        self.mode = None

    # --- transport -------------------------------------------------------
    def _http(self, path, body=None):
        url = self.base + path
        req = urllib.request.Request(url, data=body,
                                     headers={"User-Agent": UA, "Host": self.host,
                                              "Connection": "close"})
        try:
            with urllib.request.urlopen(req, timeout=TIMEOUT) as r:
                return r.read()
        except (urllib.error.URLError, socket.error, OSError) as e:
            raise CameraError(f"{url}: {e}") from e

    def _get(self, path):
        return self._t(path)

    def _text(self, path):
        return self._get(path).decode("utf-8", "replace")

    def _xml(self, path):
        raw = self._text(path)
        try:
            return ET.fromstring(raw)
        except ET.ParseError as e:
            raise CameraError(f"bad XML from {path}: {e}\n{raw[:200]}") from e

    @staticmethod
    def _scalar(root, tag):
        """Value of <tag> whether it's the root element itself or a child."""
        if root.tag == tag:
            return (root.text or "").strip()
        return (root.findtext(tag) or "").strip()

    # --- session ---------------------------------------------------------
    def connect_mode(self):
        return self._scalar(self._xml("/get_connectmode.cgi"), "connectmode")

    def switch_mode(self, mode):               # 'rec' | 'play' | 'shutter'
        self._get(f"/switch_cammode.cgi?mode={mode}")
        self.mode = mode

    def _need(self, mode):
        """Camera props, shutter, zoom and live view answer only in rec mode;
        free space and file count only in play. The wrong mode gets HTTP 520."""
        if self.mode != mode:
            self.switch_mode(mode)

    def caminfo(self):
        root = self._xml("/get_caminfo.cgi")
        return {c.tag: c.text for c in root}

    def unused_capacity(self):
        """Bytes free; the camera saturates this at 0xFFFFFFFF (4 GiB)."""
        self._need("play")
        return int(self._scalar(self._xml("/get_unusedcapacity.cgi"), "unused") or "0")

    def dcf_filenum(self):
        self._need("play")
        return int(self._scalar(self._xml("/get_dcffilenum.cgi"), "dcffile") or "0")

    # --- camera properties ----------------------------------------------
    def get_prop(self, name):
        self._need("rec")
        root = self._xml(f"/get_camprop.cgi?com=get&propname={name}")
        v = root.findtext("value")
        return (v or "").strip()

    def describe_prop(self, name):
        """Return (current_value, [allowed values]) for a property."""
        self._need("rec")
        root = self._xml(f"/get_camprop.cgi?com=desc&propname={name}")
        cur = (root.findtext(".//value") or "").strip()
        # the E-M10 sends one <enum> holding every value, space-separated
        vals = [v for e in root.iter() if e.tag == "enum" and e.text
                for v in e.text.split()]
        if not vals:                       # some props describe as attributes
            vals = [e.get("value") for e in root.iter() if e.get("value")]
        return cur, [v for v in vals if v]

    def set_prop(self, name, value):
        self._need("rec")
        if name not in SETTABLE:
            raise CameraError(f"{name} is not settable over Wi-Fi")
        body = (f"<?xml version=\"1.0\"?><set><value>{value}</value></set>"
                ).encode()
        # the camera takes set_camprop as POST
        req = urllib.request.Request(
            f"{self.base}/set_camprop.cgi?com=set&propname={name}", data=body,
            headers={"User-Agent": UA, "Content-Type": "text/plain"})
        if self._t is self._http:
            try:
                urllib.request.urlopen(req, timeout=TIMEOUT).read()
            except (urllib.error.URLError, OSError) as e:
                raise CameraError(str(e)) from e
        else:
            self._t(f"/set_camprop.cgi?com=set&propname={name}", body)

    # --- shutter ---------------------------------------------------------
    def shutter(self, com="1st2ndpush"):
        """com in: 1stpush 2ndpush 1st2ndpush 2nd1strelease 2ndrelease 1strelease"""
        self._need("rec")
        self._get(f"/exec_shutter.cgi?com={com}")

    def take(self):
        self._need("rec")
        self._get("/exec_takemotion.cgi?com=starttake")
        self._get("/exec_takemotion.cgi?com=stoptake")

    def live_bulb(self, seconds, point=None):
        """Start a Live Bulb/Composite exposure capped at `seconds`, then stop.
        upperlimit is in seconds; this is the remote form of the bulb timer."""
        self._need("rec")
        q = f"/exec_takemotion.cgi?com=starttake&upperlimit={int(seconds)}"
        if point:
            q += f"&point={point[0]},{point[1]}"
        self._get(q)
        return seconds

    def stop_take(self):
        self._need("rec")
        self._get("/exec_takemotion.cgi?com=stoptake")

    def assign_af(self, x, y):
        self._need("rec")
        self._get(f"/exec_takemotion.cgi?com=assignafframe&point={x},{y}")

    def ctrl_zoom(self, move):                 # widemove/telemove/off/wideterm/teleterm
        self._need("rec")
        self._get(f"/exec_takemisc.cgi?com=ctrlzoom&move={move}")

    def focus_step(self, pulses):              # adabit firmware (plugin loader) only
        # moves the focus by a number of lens motor pulses; the answer is
        # get_connectmode's. Stock firmware knows no such CGI (HTTP 520).
        self._need("rec")
        self._get(f"/exec_focus.cgi?move={int(pulses)}")

    # --- live view / images ---------------------------------------------
    def start_liveview(self, port=5555):
        self._need("rec")
        self._get(f"/exec_takemisc.cgi?com=startliveview&port={port}")

    def stop_liveview(self):
        self._need("rec")
        self._get("/exec_takemisc.cgi?com=stopliveview")

    def last_jpeg(self):
        self._need("rec")
        return self._get("/exec_takemisc.cgi?com=getlastjpg")

    def imglist(self, directory="/DCIM"):
        txt = self._text(f"/get_imglist.cgi?DIR={directory}")
        out = []
        for line in txt.splitlines():
            parts = line.split(",")
            if len(parts) >= 3 and not line.startswith("VER"):
                out.append({"dir": parts[0], "name": parts[1],
                            "size": int(parts[2]) if parts[2].isdigit() else 0})
        return out

    def resized(self, path, size=1920):
        return self._get(f"/get_resizeimg.cgi?DIR={path}&size={size}")

    def power_off(self):
        self._get("/exec_pwoff.cgi")
