#!/usr/bin/env python3
"""The camera's web pages (web/), cut into the pieces its HTTP server sends.

    webui.py                         sizes of the built pieces
    webui.py serve CARD [options]    stand in for the camera on localhost

The server (httpd_sub, 0x7E6FDF37 on) builds a folder page from two fixed
strings with the listing between them, one `wlansd[n]="dir,name,size,attr,
date,time";` line per entry: /DCIM gets head + folders + root tail, a DCF
folder head + files + folder tail. .../FILE.html is a third fixed string and
/WEB_PARTS/{bg_1px,btn,title}* three GIFs, matched by substring and always
sent as image/gif. Every piece is copied into the connection's 0x4040-byte
send buffer in one go and its length is a constant in the code (LEN, PTR,
FONT below), so a piece is at most 0x4000 bytes, the largest send the stock
code makes. Head and tails go through strcpy and cannot hold a NUL.

Here one page serves both listings (the two tails are the same string),
FILE.html forwards to it, and the title GIF's slot carries Space Mono.
patch.py's web-ui writes the pieces into the firmware.

`serve` answers like the camera: the same pieces, the listing in the
firmware's format, requests one at a time, thumbnails that are never turned
upright with the orientation in X-Rotation-Info, and get_resizeimg only in
play mode. CARD is a directory holding DCIM/, or just pictures. With
--image it serves whatever a firmware code block (stock or patched) holds.
"""
import io, re, struct, subprocess, sys, time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WEB = ROOT / 'web'
TTF = Path.home() / '.local/share/fonts/adabit/SpaceMono-Regular.ttf'
BASE = 0x7D991020           # load address of 00.main-code-01.bin
LIMIT = 0x4000

# mov imm16,d0 (2c lo hi) per piece in the length function 0x7E6FD83B, and the
# mov imm32,a1 (fc dd ..) that hands each string to strcpy / memcpy
LEN = {'head': 0x7E6FD840, 'root': 0x7E6FD849, 'dir': 0x7E6FD852, 'file': 0x7E6FD85B}
PTR = {'head': 0x7E6FE41B, 'root': 0x7E6FE45F, 'dir': 0x7E6FE46C, 'file': 0x7E6FE66E}
# /WEB_PARTS/*title*: mov imm16,d2 (2e lo hi) length, mov imm32,d0 (fc cc ..) pointer
FONT = (0x7E6FE52B, 0x7E6FE52E)
GIFS = {'bg_1px': (0x7E7769AC, 0x46), 'btn': (0x7E7769F2, 0x22EC)}

# Space Mono is cut down to what the page can show: ASCII and its separators
GLYPHS = [*range(0x20, 0x7F), 0xB7, 0xD7, 0x2026, 0x2190, 0x2192, 0x2197]


def css_min(s):
    s = re.sub(r'/\*.*?\*/', '', s, flags=re.S)
    s = re.sub(r'\s+', ' ', s)
    s = re.sub(r' ?([{};,]) ?', r'\1', s)
    return re.sub(r': ', ':', s).replace(';}', '}').strip()


def lines_min(s):
    """Indentation, blank lines and whole-line // comments go; nothing else."""
    out = (l.strip() for l in s.splitlines())
    return '\n'.join(l for l in out if l and not l.startswith('//'))


def font():
    from fontTools import subset
    opts = subset.Options(flavor='woff2', layout_features=[], hinting=False, desubroutinize=True)
    f = subset.load_font(str(TTF), opts)
    sub = subset.Subsetter(opts)
    sub.populate(unicodes=GLYPHS)
    sub.subset(f)
    out = io.BytesIO()
    subset.save_font(f, out, opts)
    return out.getvalue()


def build():
    css = css_min((WEB / 'tokens.css').read_text() + (WEB / 'app.css').read_text())
    page = lines_min((WEB / 'page.html').read_text())
    page = page.replace('/*CSS*/', css).replace('/*JS*/', lines_min((WEB / 'app.js').read_text()))
    head, tail = page.split('/*LIST*/\n')
    parts = {'head': head.encode(), 'root': tail.encode(), 'dir': tail.encode(),
             'file': lines_min((WEB / 'file.html').read_text()).encode(), 'title': font()}
    for k, v in parts.items():
        assert len(v) <= LIMIT, f'{k} is {len(v)} bytes, over the {LIMIT} the send buffer takes'
        assert k in ('file', 'title') or 0 not in v, f'{k} holds a NUL'
    return parts


def from_image(path):
    """The pieces a code block would send, read through its own constants."""
    img = Path(path).read_bytes()
    at = lambda a, n: img[a - BASE:a - BASE + n]
    u16 = lambda a: struct.unpack('<H', at(a + 1, 2))[0]
    u32 = lambda a: struct.unpack('<I', at(a + 2, 4))[0]
    parts = {k: at(u32(PTR[k]), u16(LEN[k])) for k in LEN}
    parts['title'] = at(u32(FONT[1]), u16(FONT[0]))
    parts.update({k: at(a, n) for k, (a, n) in GIFS.items()})
    return parts


# ------------------------------------------------------------------ serve

MIME = {'.JPG': 'image/jpeg', '.MOV': 'video/quicktime', '.AVI': 'video/x-msvideo',
        '.HTM': 'text/html', '.HTML': 'text/html'}


def serve(argv):
    import argparse
    from http.server import BaseHTTPRequestHandler, HTTPServer
    from urllib.parse import urlsplit, unquote
    from PIL import Image

    ap = argparse.ArgumentParser(prog='webui.py serve')
    ap.add_argument('card', type=Path)
    ap.add_argument('--image', help='serve the pages a firmware code block holds')
    ap.add_argument('--port', type=int, default=8010)
    ap.add_argument('--mode', default='play', choices=['play', 'rec'], help='camera mode at start')
    ap.add_argument('--delay', type=float, default=0.0, help='seconds each CGI answer takes')
    ap.add_argument('--strip-exif', action='store_true', help='resized pictures carry no orientation')
    args = ap.parse_args(argv)

    dcim = args.card / 'DCIM'
    folders = ({d.name: d for d in sorted(dcim.iterdir()) if d.is_dir()} if dcim.is_dir()
               else {'100OLYMP': args.card})
    state = {'mode': args.mode}
    cache = {}

    def fat(path):
        t = time.localtime(path.stat().st_mtime)
        return ((t.tm_year - 1980) << 9 | t.tm_mon << 5 | t.tm_mday,
                t.tm_hour << 11 | t.tm_min << 5 | t.tm_sec // 2)

    def entry(n, parent, name, path):
        size, attr = (0, 16) if path.is_dir() else (path.stat().st_size, 32)
        return f'wlansd[{n}]="{parent},{name},{size},{attr},{"%d,%d" % fat(path)}";\r\n'

    def resolve(url):
        p = url.strip('/').split('/')
        if len(p) == 3 and p[0] == 'DCIM' and p[1] in folders:
            f = folders[p[1]] / p[2]
            return f if f.is_file() else None

    def jpeg(im, exif=None):
        out = io.BytesIO()
        im.convert('RGB').save(out, 'JPEG', quality=85, **({'exif': exif} if exif else {}))
        return out.getvalue()

    def frame(path):
        raw = subprocess.run(['ffmpeg', '-v', 'quiet', '-i', path, '-frames:v', '1', '-f', 'image2pipe',
                              '-vcodec', 'png', '-'], capture_output=True).stdout
        return Image.open(io.BytesIO(raw))

    def thumbnail(path):
        """160x120, letterboxed, never turned: (jpeg, orientation, seconds)."""
        if path not in cache:
            movie = path.suffix.upper() in ('.MOV', '.AVI')
            im = frame(path) if movie else Image.open(path)
            turn = 0 if movie else im.getexif().get(0x112, 0)
            secs = 0
            if movie:
                secs = round(float(subprocess.run(
                    ['ffprobe', '-v', 'quiet', '-show_entries', 'format=duration', '-of', 'csv=p=0', path],
                    capture_output=True, text=True).stdout or 0))
            im.thumbnail((160, 120))
            box = Image.new('RGB', (160, 120))
            box.paste(im, ((160 - im.width) // 2, (120 - im.height) // 2))
            cache[path] = jpeg(box), turn, secs
        return cache[path]

    def resized(path, edge):
        if (path, edge) not in cache:
            im = Image.open(path)
            exif = None if args.strip_exif else im.getexif().tobytes()
            im.thumbnail((edge, edge))
            cache[path, edge] = jpeg(im, exif)
        return cache[path, edge]

    parts = from_image(args.image) if args.image else None

    class Camera(BaseHTTPRequestHandler):
        def reply(self, code, mime, body=b'', headers=()):
            self.send_response(code)
            if mime:
                self.send_header('Content-Type', mime)
            for h in headers:
                self.send_header(*h)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            url = urlsplit(self.path)
            path, query = unquote(url.path), unquote(url.query)
            p = (parts or build())      # sources are re-read on every request
            name = path.strip('/').split('/')
            if path.endswith('.cgi'):
                return self.cgi(name[-1][:-4], dict(q.split('=', 1) for q in query.split('&') if '=' in q))
            if path == '/':
                return self.reply(301, 'text/html', headers=[('Location', '/DCIM')])
            if 'WEB_PARTS' in path:
                for k in ('bg_1px', 'btn', 'title'):
                    if k in path and k in p:
                        return self.reply(200, 'image/gif', p[k])
                return self.reply(400, 'text/html')
            if 'FILE.html' in path:
                return self.reply(200, 'text/html', p['file'])
            if name == ['DCIM']:
                rows = [entry(n, '/DCIM', k, d) for n, (k, d) in enumerate(folders.items())]
                return self.reply(200, 'text/html', p['head'] + ''.join(rows).encode() + p['root'])
            if len(name) == 2 and name[0] == 'DCIM' and name[1] in folders:
                files = sorted(f for f in folders[name[1]].iterdir() if f.is_file())
                rows = [entry(n, path.rstrip('/'), f.name, f) for n, f in enumerate(files)]
                return self.reply(200, 'text/html', p['head'] + ''.join(rows).encode() + p['dir'])
            f = resolve(path)
            if not f:
                return self.reply(404, 'text/html')
            self.reply(200, MIME.get(f.suffix.upper(), 'text/plain'), f.read_bytes())

        def cgi(self, name, q):
            time.sleep(args.delay)
            f = resolve(q.get('DIR', ''))
            if name == 'switch_cammode':
                state['mode'] = q.get('mode', 'play')
                return self.reply(200, 'text/xml', b'<?xml version="1.0"?><result>OK</result>')
            if name == 'get_thumbnail' and f:
                body, turn, secs = thumbnail(f)
                extra = [('X-Rotation-Info', str(turn))] * bool(turn) + [('X-Movie-Sec', str(secs))] * bool(secs)
                return self.reply(200, 'image/jpeg', body, extra)
            if name == 'get_resizeimg' and f and state['mode'] == 'play' and f.suffix.upper() == '.JPG':
                return self.reply(200, 'image/jpeg', resized(f, int(q.get('size', 1024))))
            self.reply(520, 'text/xml')

        def log_message(self, fmt, *a):
            print(self.address_string(), fmt % a, flush=True)

    print(f'http://localhost:{args.port}/  ({state["mode"]} mode, {len(folders)} folder(s))', flush=True)
    HTTPServer(('127.0.0.1', args.port), Camera).serve_forever()


if __name__ == '__main__':
    if sys.argv[1:2] == ['serve']:
        serve(sys.argv[2:])
    else:
        for k, v in build().items():
            print(f'{k:6} {len(v):5} bytes')
