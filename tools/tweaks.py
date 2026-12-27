#!/usr/bin/env python3
"""tweaks.py split BUILD.BIN OUT --plugins DIR    a build as pieces to choose from
tweaks.py make BUILD.BIN FILE.BIN [TWEAK...]     the build with only these tweaks

The tweaks are in tweaks.toml. Every byte BUILD changes in the stock firmware
belongs to the base or to one tweak, by the addresses patch.py gives for its
patches, so any mix of tweaks is BUILD with the others' bytes put back to stock.
A patch the build doesn't have, two tweaks that share a byte and a change nobody
owns are errors.

split writes, for the download page (patcher.js in the wiki):

  base.gz, TWEAK.gz   {u32 offset in the file, u32 length, bytes to XOR in} runs,
                      gzipped, without the block checksums
  tweaks.json         the names and texts, the plugins with what the .EMP files
                      in DIR say about themselves, and the SHA-256 of the finished
                      file for every mix. Each one is packed here and goes through
                      the checks of the camera's card updater.

Needs unpacked/ and orig/ (setup.sh), mn10300-elf-gcc in xbin/, em10-plugins next to
this repo, and the loader and guide pictures the build was made with (plugins/build,
build/guides)."""
import gzip, hashlib, json, multiprocessing, struct, sys, tempfile, tomllib
from itertools import combinations
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import blocks, patch, swaploader, theme  # noqa: E402

ROOT = patch.ROOT
STOCK = ROOT / 'orig/OLY_E_113_1400_0000_0000.BIN'
CODE, LANG = '00.main-code-01.bin', '01.main-lang.bin'
WHOLE = {'plugins': swaploader.SLOTS, 'web-ui': [(patch.WEB_NEW, 0x7DD00000)]}
PALETTES = (theme.FIRST_DESC - patch.BASE, theme.FIRST_DESC + theme.RECORD * len(theme.IDS) - patch.BASE)
GAP = 8             # a run's header: shorter gaps than this are cheaper inside a run
JOBS = 6            # each one holds about 300 MB


def spots(name, every):
    """(block, offset, length, stock bytes) of everything a patch writes"""
    for lo, hi in WHOLE.get(name, []):      # a newer loader or page can be longer than the build's
        yield CODE, lo - patch.BASE, hi - lo, None
    for p in patch.DYNAMIC[name](every) if name in patch.DYNAMIC else patch.PATCHES[name]:
        old = bytes.fromhex(p[-2])
        block, at = (LANG, p[1]) if p[0] == 'lang' else (CODE, p[0] - patch.BASE)
        if not any(lo - patch.BASE <= at < hi - patch.BASE for lo, hi in WHOLE.get(name, [])):
            yield block, at, len(old), old


def owners(conf, stock, build):
    """which piece every byte of every block belongs to: 0 nobody, 1 the base, 2... the tweaks"""
    own = {b: np.zeros(len(d), 'u1') for b, d in stock.items()}
    pieces = [{'id': 'base', 'patches': conf['base']}, *conf['tweak']]
    every = [n for p in pieces for n in p['patches']]
    for k, piece in enumerate(pieces, 1):
        for name in piece['patches']:
            for block, at, n, old in spots(name, every):
                if old and build[block][at:at + n].tobytes() == old:
                    sys.exit(f'{name}: the build has stock bytes at {block} +{at:#x}')
                part = own[block][at:at + n]
                if (part & (part != k)).any():
                    sys.exit(f'{name}: {block} +{at:#x} belongs to {pieces[part.max() - 1]["id"]} too')
                part[:] = k
    art = [k for k, p in enumerate(pieces, 1) if p.get('art')]
    for block, o in own.items():
        left = (o == 0) & (stock[block] != build[block])
        where = np.flatnonzero(left)
        inside = block == LANG or (block == CODE and len(where) and PALETTES[0] <= where[0] and where[-1] < PALETTES[1])
        if len(where) and not (len(art) == 1 and inside):
            sys.exit(f'{block} +{where[0]:#x}: {len(where)} changed bytes that no tweak has')
        o[left] = art[0] if art else 0
    return [p['id'] for p in pieces], own


class Build:
    def __init__(self, path):
        self.conf = tomllib.loads((ROOT / 'tools/tweaks.toml').read_text())
        self.image = STOCK.read_bytes()
        self.whole = Path(path).read_bytes()
        read = lambda data: {n: np.frombuffer(bytes(b[0x20:-0x20]), 'u1') for n, b in blocks.blocks(data)}
        self.stock, self.build = read(self.image), read(self.whole)
        self.ids, self.own = owners(self.conf, self.stock, self.build)

    def make(self, chosen):
        """the finished file with these tweaks, checked the way the camera does"""
        keep = [k for k, i in enumerate(self.ids, 1) if i in chosen]
        with tempfile.TemporaryDirectory() as t:
            for name, stock in self.stock.items():
                np.where(np.isin(self.own[name], keep), self.build[name], stock).tofile(Path(t) / name)
            return bytes(blocks.pack(self.image, t))

    def runs(self, image):
        """the bytes that differ from stock, without the checksum words"""
        diff = np.frombuffer(self.image, 'u1') ^ np.frombuffer(image, 'u1')
        end = 0
        for _, b in blocks.blocks(self.image):
            end += len(b)
            diff[end - 4:end] = 0
        at = np.flatnonzero(diff)
        cuts = np.flatnonzero(np.diff(at) > GAP)
        out = bytearray()
        for a, z in zip(at[np.r_[0, cuts + 1]], at[np.r_[cuts, len(at) - 1]]):
            out += struct.pack('<II', a, z + 1 - a) + diff[a:z + 1].tobytes()
        return bytes(out)


def plugin(path, extra):
    sys.path += [str(p / 'sdk') for p in (ROOT / 'plugins', ROOT / 'em10-plugins', ROOT.parent / 'em10-plugins')]
    import emp
    f = emp.INFO.unpack_from(path.read_bytes(), 32)
    text = lambda b: b.rstrip(b'\0').decode()
    if text(f[3]) != extra['id']:
        sys.exit(f'{path} says it is {text(f[3])}')
    return {**extra, 'name': text(f[4]), 'text': text(f[11])}


def piece(i):
    return gzip.compress(BUILD.runs(BUILD.make([i])), 9, mtime=0)


def checksum(mix):
    return hashlib.sha256(BUILD.make(['base', *mix])).hexdigest()


def split(b, name, out, plugins):
    global BUILD
    BUILD = b               # the forked workers share it
    out.mkdir(parents=True, exist_ok=True)
    tweaks = sorted(b.ids[1:])
    mixes = [m for n in range(len(tweaks) + 1) for m in combinations(tweaks, n)]
    with multiprocessing.get_context('fork').Pool(JOBS) as pool:
        pieces = pool.map_async(piece, b.ids, 1)
        sums = {','.join(m): s for m, s in zip(mixes, pool.map(checksum, mixes, 1))}
        for i, data in zip(b.ids, pieces.get()):
            (out / f'{i}.gz').write_bytes(data)
            print(f'{i}.gz: {len(data)} bytes')
    if sums[','.join(tweaks)] != hashlib.sha256(b.whole).hexdigest():
        sys.exit('all the tweaks together are not the build')
    known = {p['id'] for p in b.conf['plugin']}
    if known != {p.stem for p in plugins.glob('*.EMP')}:
        sys.exit(f'{plugins} and tweaks.toml do not have the same plugins')
    (out / 'tweaks.json').write_text(json.dumps({
        'build': name,
        'tweaks': [{k: v for k, v in t.items() if k not in ('patches', 'art')} for t in b.conf['tweak']],
        'plugins': [plugin(plugins / f'{p["id"]}.EMP', p) for p in b.conf['plugin']],
        'sha256': sums}, indent=1) + '\n')
    print(f'{len(sums)} mixes of {len(tweaks)} tweaks pass the card updater\'s checks, all of them together are {name}')


def main(args):
    if args[:1] == ['split'] and len(args) == 5 and args[3] == '--plugins':
        split(Build(args[1]), Path(args[1]).stem.rsplit('_', 1)[1], Path(args[2]), Path(args[4]))
    elif args[:1] == ['make'] and len(args) >= 3:
        b = Build(args[1])
        if set(args[3:]) - set(b.ids[1:]):
            sys.exit(f'the tweaks are {", ".join(b.ids[1:])}')
        Path(args[2]).write_bytes(b.make(['base', *args[3:]]))
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main(sys.argv[1:])
