#!/usr/bin/env python3
"""Run the firmware with the loader and the plugins in em10emu and check it.

  ci.py fetch                 the stock 1.4 file into orig/, from a mirror
  ci.py build                 a firmware with the loader in it, and the plugins
  ci.py test [GROUP...]       boot it and check it; every group by default
  ci.py all                   the three of them

  boot       the stock firmware's menu, the Homebrew page against its reference
             pictures, and every plugin loaded by itself
  loader     plugins/test/loadtest.py: damaged files, on and off, a crash, a FAT card
  callbacks  what the plugins do to pictures and registers against the same code
             built for this computer, and the focus and Flat paths
  shots      plugins/test/shoottest.py: whole pictures, plain and through the plugins

  --work DIR      where everything goes (build/ci); nothing else is written to
  --loader DIR    em10-loader     } found in this repo or next to it
  --plugins DIR   em10-plugins    }
  --jobs N        emulators at a time (4 at most by default)
  --update        test boot: make this run's pictures the references

Every file `build` and `test` use is copied to DIR/tree first, laid out like
em10-fw with the plugins in plugins/. DIR/pictures gets the pictures that differ.
Only that folder is fit to publish: the rest holds Olympus's firmware, and the
emulator's core files are its memory.

Needs a C compiler, libjpeg, mn10300-elf-gcc on PATH or in xbin/, mtools,
dosfstools, Pillow and numpy."""
import argparse, hashlib, lzma, os, shutil, subprocess, sys, time, urllib.error, urllib.request
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REF = ROOT / 'tools/ci-ref'
MIRROR = 'http://xdel.ru/downloads/olympus-firmware/original/em10/'
FW = 'OLY_E_113_1400_0000_0000.BIN'
SHA = {FW: '84d81b2dbd80ea2e94ec70e35acbba0e3193ccee8b51db14976fd0d9c4e3590c',
       f'{FW}.lzma': 'ee7704cebb3f66517a39ceff17a07fee5c51fab65247858ae516ea409339bca6'}
WAITS = [15, 60, 180]
# the Homebrew page needs the first three. picture-modes has the Flat mode hooktest.py opens
PATCHES = ['load-padding', 'homebrew-menu', 'plugins', 'picture-modes']
LOADER = ['loader.text', 'loader.data', 'loader.hbui', 'loader.sym']
NAND_SIZE = (2048 + 128) * 64 * 2048        # nand.c: RAW * NPAGES
SCREEN = (0, 0, 720, 480)                   # all of it is the loader's while its page is open


def sh(*cmd, **kw):
    r = subprocess.run([str(c) for c in cmd], text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, **kw)
    if r.returncode:
        sys.exit(f'{r.stdout[-6000:]}\nfailed: {" ".join(map(str, cmd))}')
    return r.stdout


def good(path):
    return path.exists() and hashlib.sha256(path.read_bytes()).hexdigest() == SHA[path.name]


def fetch():
    out = ROOT / 'orig' / f'{FW}.lzma'
    if good(ROOT / 'orig' / FW) or good(out):
        print('the stock firmware is here already')
        return
    out.parent.mkdir(exist_ok=True)
    for wait in WAITS + [None]:
        try:
            with urllib.request.urlopen(MIRROR + out.name, timeout=60) as r:
                data = r.read()
            got = hashlib.sha256(data).hexdigest()
            if got == SHA[out.name]:
                out.write_bytes(data)
                print(f'{MIRROR}{out.name}: {len(data)} bytes, SHA-256 ok')
                return
            why = f'SHA-256 {got}, expected {SHA[out.name]}'
        except urllib.error.HTTPError as e:
            why = str(e)
            if e.code < 500 and e.code != 429:
                wait = None
        except OSError as e:
            why = str(e)
        print(f'{MIRROR}{out.name}: {why}' + (f', trying again in {wait} s' if wait else ''), flush=True)
        if wait is None:
            sys.exit('no stock firmware: the mirror did not give the right file')
        time.sleep(wait)


def stock():
    if good(ROOT / 'orig' / FW):
        return (ROOT / 'orig' / FW).read_bytes()
    if not good(ROOT / 'orig' / f'{FW}.lzma'):
        sys.exit('orig/ does not have the stock 1.4 firmware (or its SHA-256 is wrong): run ci.py fetch')
    data = lzma.decompress((ROOT / 'orig' / f'{FW}.lzma').read_bytes(), lzma.FORMAT_ALONE)
    if hashlib.sha256(data).hexdigest() != SHA[FW]:
        sys.exit(f'{FW}.lzma does not unpack to the stock 1.4 firmware')
    return data


def find(given, inside, *places):
    for p in [given] if given else places:
        if p and (Path(p) / inside).exists():
            return Path(p).resolve()
    sys.exit(f'no folder with {inside} in it: give --loader and --plugins')


def build(a, tree):
    plug = find(a.plugins, 'sdk/emp.py', ROOT / 'plugins', ROOT / 'em10-plugins', ROOT.parent / 'em10-plugins')
    load = find(a.loader, 'loader/loader.c', plug, ROOT / 'em10-loader', ROOT.parent / 'em10-loader')
    data = stock()
    if tree.exists():
        if not (tree / '.ci').exists():
            sys.exit(f'{tree} is not one of mine, delete it yourself')
        shutil.rmtree(tree)
    tree.mkdir(parents=True)
    (tree / '.ci').touch()
    skip = shutil.ignore_patterns
    shutil.copytree(ROOT / 'tools', tree / 'tools', ignore=skip('oly_fw_tools*', '*.pdf', '__pycache__'))
    shutil.copytree(ROOT / 'emu', tree / 'emu', ignore=skip('*.o', 'em10emu', 'isa.inc', '__pycache__'))
    shutil.copytree(plug, tree / 'plugins', ignore=skip('.git', 'build', 'out', '__pycache__', 'immich', 'third_party'))
    if (ROOT / 'xbin').exists():
        (tree / 'xbin').symlink_to((ROOT / 'xbin').resolve())
    env = dict(os.environ, PATH=f'{tree / "xbin/bin"}:{os.environ["PATH"]}')
    built = tree / 'plugins/build'
    built.mkdir()

    names = sorted(p.parent.name for p in (tree / 'plugins').glob('*/plugin.toml') if p.parent.name != 'template')

    def emulator():
        # a fifth faster than the Makefile's -O2, and runs come out the same
        sh('make', '-s', '-C', tree / 'emu', '-j2', 'CFLAGS=-O3 -flto=2 -w', env=env)

    def loader():
        if load == plug:
            src = tree / 'plugins'
            if (plug / 'build/hbui_assets.h').exists():     # redrawing it needs the fonts and resvg
                shutil.copy(plug / 'build/hbui_assets.h', built)
        else:
            src = tree / 'em10-loader'
            shutil.copytree(load, src, ignore=skip('.git', 'build'))
        sh('make', '-s', '-C', src, 'BUILD=ci', *(f'build/{f}' for f in LOADER), env=env)
        if load != plug:
            for f in LOADER:
                shutil.copy(src / 'build' / f, built)

    def plugins():
        d = tree / 'plugins'
        sh('make', '-s', '-C', d, '-j2', 'build/template.elf', *(f'build/{n.upper()}.EMP' for n in names), env=env)
        sh(sys.executable, 'sdk/emp.py', 'build/template.elf', 'template/plugin.toml', 'build/TEMPLATE.EMP', cwd=d)

    with ThreadPoolExecutor(3) as pool:
        for j in [pool.submit(f) for f in (emulator, loader, plugins)]:
            j.result()
    print(f'built em10emu, the loader from {load} and {len(names)} plugins from {plug}')

    sys.path.insert(0, str(tree / 'tools'))
    import blocks
    (tree / 'orig').mkdir()
    (tree / 'orig' / FW).write_bytes(data)
    blocks.unpack(data, tree / 'unpacked')
    sh(sys.executable, 'tools/patch.py', *PATCHES, cwd=tree)
    sh(sys.executable, 'tools/theme.py', cwd=tree)          # the colors of the released build
    image = blocks.pack(data, tree / 'patched/OLY_E_113_1400.dissected')
    (tree / 'patched/OLY_E_113_1400_ci.BIN').write_bytes(image)
    print(f'patched the stock firmware ({", ".join(PATCHES)}): {len(image)} bytes, the card updater\'s checks pass')
    (tree / 'emu-state').mkdir()
    with open(tree / 'emu-state/nand.img', 'wb') as f:      # an erased chip
        for _ in range(NAND_SIZE >> 20):
            f.write(b'\xff' * (1 << 20))


class Tests:
    def __init__(self, a, tree):
        self.a, self.tree = a, tree
        self.pictures = a.work / 'pictures'
        shutil.rmtree(self.pictures, ignore_errors=True)
        shutil.rmtree(tree / 'plugins/test/out', ignore_errors=True)
        os.environ['EM10_BIN'] = str(tree / 'patched/OLY_E_113_1400_ci.BIN')
        os.environ['EM10_DIS'] = str(tree / 'patched/OLY_E_113_1400.dissected')
        os.environ['PATH'] = f'{tree / "xbin/bin"}:{os.environ["PATH"]}'
        sys.dont_write_bytecode = True
        sys.path.insert(0, str(tree / 'plugins/test'))
        import emurun, hwtest, loadtest
        self.e, self.hw, self.load = emurun, hwtest, loadtest
        emurun.OUT.mkdir()
        try:
            emurun.firmware()
        except SystemExit:
            why = ('the patched firmware does not have the loader that was built in it: '
                   'plugins/build/loader.text is not at 0x7DCA0000. See patch.py plugins, then ci.py build')
            sys.exit(f'::error title=no loader::{why}' if os.environ.get('GITHUB_ACTIONS') else why)

    def picture(self, ck, name, png):
        """the page in png against ci-ref/name.png, pixel for pixel"""
        from PIL import Image, ImageChops
        got, ref = Image.open(png).convert('RGB').crop(SCREEN), REF / f'{name}.png'
        if self.a.update:
            got.save(ref, optimize=True)
            ck.lines.append(f'  new  {ref}')
            return
        want = Image.open(ref).convert('RGB') if ref.exists() else Image.new('RGB', got.size)
        diff = ImageChops.difference(got, want).convert('L').point(lambda v: 255 if v else 0)
        n = diff.histogram()[255]
        ck(f'the page is the one in tools/ci-ref/{name}.png', f'{n} pixels differ, in {diff.getbbox()}' if n else 'same', 'same')
        if n:
            self.pictures.mkdir(exist_ok=True)
            got.save(self.pictures / f'{name}.png')
            side = Image.new('RGB', (got.width * 3, got.height))
            for i, im in enumerate((want, got, diff)):
                side.paste(im, (got.width * i, 0))
            side.save(self.pictures / f'{name}-expected-got-diff.png')
            ck.lines.append(f'       if the change is meant, put pictures/{name}.png in tools/ci-ref/ (or run ci.py test boot --update)')

    def page(self, name, keys, files, damage=False):
        """the Homebrew page as the loader draws it"""
        def f(ck):
            e = self.e
            sd = e.folder(f'page-{name}', files)
            if damage:
                p = sd / 'PLUGINS' / f'{files[0]}.EMP'
                b = bytearray(p.read_bytes())
                b[-200] ^= 1
                p.write_bytes(b)
            _, log = e.run(f'page-{name}', e.timeline(e.HOMEBREW + keys), sd)
            self.load.sane(ck, log)
            self.picture(ck, name, e.OUT / f'page-{name}.png')
        f.__name__ = f'page {name}'
        return f

    def plugin(self, name):
        """one plugin by itself, switched on, with its settings open"""
        def f(ck):
            e = self.e
            sd = e.folder(f'plugin-{name}', [name], [f'{name}=On'])
            c, log = e.run(f'plugin-{name}', e.timeline(e.HOMEBREW + ['o']), sd)
            self.load.sane(ck, log)
            ck('PLUGINS.LOG', self.load.outcome(self.load.plog(sd)), {f'{name}.EMP': 'loaded'})
            ck('running', c.u32(e.symbols()['_nplugins']), 1)
        f.__name__ = f'plugin {name}'
        return f

    def stock(self, ck):
        """the untouched firmware's menu. It is Olympus's drawing, so only its hash is kept"""
        from PIL import Image
        t, out = self.tree, self.e.OUT
        (out / 'stock.txt').write_text('10 :\n10.5 app key m\n')
        shutil.copy(t / 'emu-state/nand.img', out / 'stock.nand')
        sh(t / 'emu/em10emu', '-s', '13', '-i', out / 'stock.txt', '-m', out / 'stock.core', '-N', out / 'stock.nand',
           t / 'unpacked/OLY_E_113_1400.dissected', t / 'orig' / FW)
        sh(sys.executable, t / 'emu/shot.py', out / 'stock.core', out / 'stock.png')
        got = hashlib.sha256(Image.open(out / 'stock.png').convert('RGB').crop(SCREEN).tobytes()).hexdigest()
        ref = REF / 'stock-menu.sha256'
        if self.a.update:
            ref.write_text(got + '\n')
        same = ref.exists() and ref.read_text().strip() == got
        ck('the screen after MENU has the hash in tools/ci-ref/stock-menu.sha256', 'same' if same else got, 'same')
        if not same:
            self.pictures.mkdir(exist_ok=True)
            shutil.copy(out / 'stock.png', self.pictures / 'stock-menu.png')

    def script(self, *args):
        """selftest.py and hooktest.py run as they are"""
        def f(ck):
            r = subprocess.run([sys.executable, self.tree / 'plugins/test' / args[0], *args[1:]],
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace')
            if r.returncode:
                ck.lines += ['  | ' + l for l in r.stdout.splitlines()[-40:]]
            ck('exit status', r.returncode, 0)
        f.__name__ = ' '.join(args)
        return f

    def register(self, fn, arg, name):
        def f(ck):
            ok, text = fn(arg)
            ck.ok &= ok
            ck.lines.append('  ' + text)
        f.__name__ = f'hwtest {name}'
        return f

    def groups(self):
        L, H = self.load, self.hw
        every = sorted(p.stem for p in self.e.BUILD.glob('*.EMP'))
        listed = [p for p in every if p != 'TEMPLATE']
        return {
            'boot': [self.stock,
                     self.page('list', [], listed),
                     self.page('settings', ['d', 'd', 'd', 'o', 'r'], listed),
                     self.page('damaged', ['u', 'u'], ['HWCOL'], damage=True)]
                    + [self.plugin(p) for p in every],
            # the slow ones first, so they do not end up alone at the end
            'loader': sorted(L.SCENARIOS, key=lambda f: f.__name__ not in ('toggle', 'crash', 'numbers', 'fat')),
            'callbacks': [self.script('hooktest.py', 'focus'), self.script('hooktest.py', 'flat')]
                         + [self.script('selftest.py', '--plugin', p)
                            for p in ('partcol', 'filmsim', 'rawmono', 'template', 'rawmono+filmsim',
                                      'keystone', 'negative', 'rawexpo')]
                         + [self.register(H.dump, s, f'SYSDUMP {s}') for s in H.DUMPS]
                         + [self.register(H.hw, i, ' '.join(map(str, H.CASES[i][:2]))) for i in range(len(H.CASES))],
            'shots': [self.script('shoottest.py')],
        }

    def run(self, which):
        groups = self.groups()
        fs = [f for g in which or groups for f in groups[g]]
        failed = []

        def timed(f):
            t = time.time()
            ck = self.load.one(f)
            log = self.e.OUT / ((ck.name if ' ' in ck.name else f'load-{ck.name}').replace(' ', '-') + '.log')
            if not ck.ok and log.exists():
                lines = [l[:160] for l in log.read_text(errors='replace').splitlines()]
                bad = [l for l in lines if 'misaligned' in l or 'abort' in l][:4]
                # em10emu writes no core when it stops there, and all the test sees is the missing file
                if any('misaligned access: stopping' in l for l in lines):
                    ck.lines = ['  FAIL em10emu stopped at a misaligned access, which the camera cannot do: ' + bad[0]]
                ck.lines += [f'  | {l}' for l in bad]
            return ck, time.time() - t

        with ThreadPoolExecutor(self.a.jobs) as pool:
            for ck, took in pool.map(timed, fs):
                print(f'{"ok  " if ck.ok else "FAIL"} {ck.name}  ({took:.0f} s)')
                print('\n'.join(ck.lines), flush=True)
                if not ck.ok:
                    failed.append(ck)
        print(f'\n{len(fs) - len(failed)} of {len(fs)} passed')
        for ck in failed:
            why = '; '.join(l.strip()[5:] for l in ck.lines if l.startswith('  FAIL')) or 'see above'
            print(f'FAILED {ck.name}: {why}')
            if os.environ.get('GITHUB_ACTIONS'):
                print(f'::error title={ck.name}::{why}')
        if self.pictures.exists():
            print(f'pictures: {self.pictures}')
        return not failed


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('step', choices=['fetch', 'build', 'test', 'all'])
    # [] because argparse checks an empty list against choices too
    p.add_argument('group', nargs='*', choices=['boot', 'loader', 'callbacks', 'shots', []])
    p.add_argument('--work', type=Path, default=ROOT / 'build/ci')
    p.add_argument('--loader')
    p.add_argument('--plugins')
    p.add_argument('--jobs', type=int, default=min(4, os.cpu_count() or 1))
    p.add_argument('--update', action='store_true')
    a = p.parse_args()
    a.work = a.work.resolve()
    tree = a.work / 'tree'
    if a.step in ('fetch', 'all'):
        fetch()
    if a.step in ('build', 'all'):
        build(a, tree)
    if a.step in ('test', 'all'):
        if not (tree / 'emu-state/nand.img').exists():
            sys.exit(f'nothing built in {tree}: run ci.py build')
        sys.exit(0 if Tests(a, tree).run(a.group) else 1)


if __name__ == '__main__':
    main()
