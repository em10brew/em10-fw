#!/usr/bin/env python3
"""Apply byte patches to the E-M10 (Mark I) v1.4 main code block.

Every patch names the address, the bytes expected there and the bytes to write;
the script refuses to touch anything that does not match, so it cannot be run
against the wrong firmware. Output goes to patched/, never over unpacked/.
"""
import shutil, struct, sys
from pathlib import Path

BASE = 0x7D991020   # load address of 00.main-code-01.bin (see notes/README.md)
ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / 'unpacked/OLY_E_113_1400.dissected'
DST = ROOT / 'patched/OLY_E_113_1400.dissected'

PATCHES = {
    # c_start copies block 00 into RAM by the section table at 0x7d9988e8
    # ({end, start, flash, dst} per entry) and skips the 0xFF padding between
    # sections; the first entry ends where the padding 0x7dc9d800-0x7dd00000
    # begins. Ending it at 0x7dd00000 loads that padding too, which is where
    # menu-bg-paint's stub and the plugin loader live (the .data image that
    # follows is copied separately, to 0xa044a140).
    'load-padding': [(0x7D9988E8, '00 d8 c9 7d', '00 00 d0 7d')],
    # movie limits fn @0x7de72204: modes 3/6 (1080p, 720p) store 1740 s (29 min)
    # into (8,a0). mov imm16,d0 is sign-extended, so 0x7fff = 32767 s = 9h06m.
    'video-29min': [(0x7DE7225B, '2c cc 06', '2c ff 7f')],
    # C-AF with a Four Thirds lens (an EF adapter answers as one). The
    # restriction engine (notes/autofocus.md) keeps a rule per setting at
    # 0x7dc1700c: condition groups of {u16 camprop, u16 value, fn}, and for the
    # group that matches, a map of {u16 from, u16 to} whose `to` values are the
    # only ones the menu leaves selectable (menuvalues_load 0x7e2d3613 greys the
    # rest). AF mode is setting 0x122 and its group 10 fires on camprop
    # 0x26b == 3, which OlyHfwOpeShoot::setAfAreaType (0x7dfde39f) writes when
    # isFtsLensMount is true, i.e. when Judge_Fourthirds_Lens (0x7dba1f75) sees
    # bit 0x400 in the lens type word at 0xa0a650e6: a Four Thirds lens, which
    # is what a smart EF -> mFT adapter reports. Its map 0x7dc06a58 is
    # {0->0, 1->0, 2->2, 3->3, 5->0}, so S-AF, MF and S-AF+MF stay and C-AF (1)
    # and C-AF+TR (5) go grey. Point that group (and the movie AF-mode setting
    # 0x123's own 0x26b == 3 group) at a private identity map instead, so every
    # AF mode stays selectable and a mounted adapter no longer moves the setting.
    # 0x7dc06a58 itself is left alone: its other eight users are Time Lapse,
    # HDR1/HDR2 and five take modes, which this is not about.
    'caf-fourthirds': [
        (0x7DC9E000, 'ff ' * 20, '00 00 00 00 01 00 01 00 02 00 02 00 03 00 03 00 05 00 05 00'),
        (0x7DC06B14, '58 6a c0 7d', '00 e0 c9 7d'),   # setting 0x122 group 10
        (0x7DC06B6C, '58 6a c0 7d', '00 e0 c9 7d'),   # setting 0x123 group 2
    ],
    # All-target AF with a Four Thirds lens. Group 0 of the AF target mode
    # setting 0xa3 fires on the same 0x26b == 3 and maps {0->1, 1->1, 2->2,
    # 3->1}, which turns All (0, MODE_AF_AREA_TYPE_ALL) into a single target.
    # It comes first, so an identity map there would shadow the movie groups
    # behind it: start the rule at group 1, which leaves it as it is for an mFT
    # lens. The condition list 0x7dc0265c is shared with 0x122 and 0x62.
    'aftarget-fourthirds': [
        (0x7DC17128, '84 26 c0 7d', '94 26 c0 7d'),   # rule 0xa3: groups
        (0x7DC1712C, '03 00', '02 00'),               # rule 0xa3: ngroups
    ],
    # The rest of the Four Thirds lens gates. Setting 0x62 (it switches
    # api_rec_dummy_Start_Continuous_Distance; unnamed, likely Full-time AF)
    # has the lens as group 0 of 5, the others HDR, Time Lapse and 0x10f: start
    # its rule at group 1. Movie AF mode 0x123's group 1 (lens and 0x3b6a == 1,
    # MF only) takes caf-fourthirds' identity map; group 2 behind it already
    # has it, so nothing is shadowed. At movie start (0x7e0eff41) the body
    # calls pCtrLVZoomController->dispNormal() only for a non-Four Thirds lens;
    # the bne after Judge_Fourthirds_Lens becomes two nops so it does for both.
    'fourthirds-rest': [
        (0x7DC17B78, '08 58 c1 7d', '18 58 c1 7d'),   # rule 0x62: groups
        (0x7DC17B7C, '05 00', '04 00'),               # rule 0x62: ngroups
        (0x7DC06B5C, '60 69 c0 7d', '00 e0 c9 7d'),   # setting 0x123 group 1
        (0x7E0F004B, 'c9 53', 'cb cb'),
    ],
    # Setup > Firmware: the screen's component (0x7e287598) passes the body
    # version as data+0x12c, an 8-byte "%X.%X" buffer too small for more
    # text. Point that one argument at a static UTF-16 "1.4-ada" instead (the value box fits 7 chars)
    # (mov (8,sp),a1; add 300,a1 -> mov imm32,a1, both 6 bytes). The string
    # overwrites the start of a debug-only printf message (used at
    # 0x7db8c966 / 0x7db8c976 for the UART log).
    'version-adabit': [
        (0x7DC540E6, '69 73 70 5f 4f 73 64 55 70 64 61 74 65 43 6f 6c 6f 72 50 61 6c 6c',
                     ' '.join(f'{b:02x}' for b in '1.4-ada\0'.encode('utf-16le')) + ' 6f 6c 6f 72 50 61 6c 6c'),
        (0x7E287691, '5d 08 fa d1 2c 01', 'fc dd e6 40 c5 7d'),
    ],
    # Setup > Firmware title: the screen's title descriptor (type 4, string
    # id 0x87 "Firmware", shared with the Setup menu item) is pointed at id
    # 0x5f4 ("Body Battery", for the HLD grips the E-M10 doesn't take), whose
    # English pointer (block 01 entry 8, table at +0x1afd8) is aimed at a
    # UTF-16 "Firmware hax :3" written over a second debug-only message.
    'firmware-title': [
        (0x7E59E5EA, '87 00', 'f4 05'),
        (0x7DC54112, '44 69 73 70 5f 4f 73 64 55 70 64 61 74 65 43 6f 6c 6f 72 50 61 6c 6c 65 74 20 64 73 70 5f 6f 73',
                     ' '.join(f'{b:02x}' for b in 'Firmware hax :3\0'.encode('utf-16le'))),
        ('lang', 0x492000 + 0x1C7A8, '26 a7 d3 bf', '12 41 c5 7d'),
    ],
}

# Text the homebrew page needs lives over the Disp_ImgUpdateScreen trace
# messages; their printf (0x7DB8FA88) only runs at UI debug level >= 2.
STR_AREA = (0x7DC5416C, 0x7DC54333)
LITERAL = '01 00 00 00'   # text descriptor type 1, unit string 0 (''): 8-bit literal at ptr


def homebrew_menu(names):
    """Setup > Firmware becomes Setup > Homebrew, and its screen a homebrew page.

    Menu item and screen text are {u16 type, u16 string id, u32 ptr}
    descriptors; type 4 looks the id up in block 01, type 1 shows the 8-bit
    literal at ptr followed by the unit string id (0 = none). (Screen values
    set through the component's own text calls are UTF-16 instead.) The Setup page's
    Firmware record (item 0x824) and its help record get literals, so the
    shared "Firmware" string (also used by the updater screens) is untouched.
    The Firmware screen (component 0x7E2873AF, layout 0x87 at 0x7E59E5C8)
    keeps its Lens row; Body/Flash/Acc become Build/Clip/By with static
    values (mov (8,sp),a1; add off,a1 -> mov imm32,a1, as version-adabit).
    A row's label, value and visibility byte come from the screen's data
    provider (0x7E2DB3B7), which fills them only for hardware that answers
    its version query (body 1, lens 7, flash 12, accessory 9): the two
    branches that skip the flash and accessory rows are removed, so those
    rows are always filled, and the Lens row still shows only with a lens.
    Replaces version-adabit and firmware-title, which patch the same
    bytes. With `plugins`, rows 2 and 3 show the plugin loader's status
    and settings instead of Clip and By."""
    stock = (SRC / '00.main-code-01.bin').read_bytes()
    a0, a1 = STR_AREA
    area = stock[a0 - BASE:a1 - BASE]
    assert area.startswith(b'api_disp_Disp_ImgUpdateScreen\0'), 'string area moved'
    texts = {
        'item': 'Homebrew',
        'help': 'adabit firmware mods\r\nand build info.',
        'title': 'Homebrew :3',
        'build': 'Build', 'build_v': '1.4-ada',
        'clip': 'Clip', 'clip_v': '9h06m' if 'video-29min' in names else '29min',
        'by': 'By', 'by_v': 'ada',
    }
    wide = {'build_v', 'clip_v', 'by_v'}   # values go through the UTF-16 text calls
    blob, at = bytearray(), {}
    for k, t in texts.items():
        blob += b'\0' * (len(blob) & 1)
        at[k] = a0 + len(blob)
        blob += t.encode('utf-16le') + b'\0\0' if k in wide else t.encode('ascii') + b'\0'
    assert len(blob) <= len(area), 'homebrew text does not fit'
    le = lambda v: ' '.join(f'{b:02x}' for b in v.to_bytes(4, 'little'))
    lit = lambda k: f'{LITERAL} {le(at[k])}'
    patches = [
        (a0, area[:len(blob)].hex(' '), blob.hex(' ')),
        (0x7E5B1E0C, '04 00 87 00 94 19 5b 7e', lit('item')),    # Setup page item 0x824 label
        (0x7E5B1FEC, '04 00 ee 01 94 19 5b 7e', lit('help')),    # its help text
        (0x7E59E5E8, '04 00 87 00 c4 e5 59 7e', lit('title')),   # screen title
        (0x7E59E5C8, '04 00 90 06 c4 e5 59 7e', lit('build')),   # row 0 label (Body)
        (0x7E59E5D8, '04 00 92 06 c4 e5 59 7e', lit('clip')),    # row 2 label (Flash)
        (0x7E59E5E0, '04 00 93 06 c4 e5 59 7e', lit('by')),      # row 3 label (Acc)
        (0x7E2DB51F, 'c9 3d', 'cb cb'),                          # flash row: bne (no flash) -> nop nop
        (0x7E2DB570, 'c9 3d', 'cb cb'),                          # accessory row likewise
        (0x7E287691, '5d 08 fa d1 2c 01', 'fc dd ' + le(at['build_v'])),
        (0x7E2876BD, '5d 08 fa d1 3c 01', 'fc dd ' + le(at['clip_v'])),
        (0x7E2876D3, '5d 08 fa d1 44 01', 'fc dd ' + le(at['by_v'])),
    ]
    if 'plugins' in names:
        sym = loader_syms()
        override = {
            0x7E59E5D8: f"{LITERAL} {le(sym['_hb_label2'])}",
            0x7E59E5E0: f"{LITERAL} {le(sym['_hb_label3'])}",
            0x7E2876BD: 'fc dd ' + le(sym['_hb_value2']),
            0x7E2876D3: 'fc dd ' + le(sym['_hb_value3']),
        }
        patches = [(a, old, override.get(a, new)) for a, old, new in patches]
    return patches


LOADER = ROOT / 'plugins/build'


def loader_syms():
    syms = {}
    for line in (LOADER / 'loader.sym').read_text().splitlines():
        v, _, n = line.split()
        syms[n] = int(v, 16)
    return syms


def plugins(names):
    """Homebrew plugin loader (plugins/, built by its Makefile).

    The loader's text goes into the 0xFF padding at 0x7DCA0000 and its data
    at 0x7DCC0000 (linked at the uncached view 0xBDCC0000; the padding runs
    0x7DC9D803-0x7DD00000 and nothing refers to it), the Homebrew page's
    glyphs and icons after the data, through the cached view. Hooks replace the first
    instructions of a function with a jmp into fw.S, which re-executes them
    and jumps back:
      rec_ImgPro_Bayer2Ycc 0x7DE40DFB   a picture is being developed
      rec_ImgPro_Ycc2Jpeg  0x7DE40EF9   its YCbCr image is done: plugins run
      Homebrew provider    0x7E2DB3B7   page data is filled: show status
      Homebrew ctor        0x7E2873AF   page opens (its base-ctor call moves)
      FILEFGND loop head   0x7DE9A297   between file requests: all card I/O
      rec trace call       0x7DE3E19C   each rec_* function: capture diagnostics
      e-Portrait route     0x7DE46534   while a plugin is active, ordinary stills
      face detect          0x7DE3EDAA     are developed to a YCbCr image first;
      skin correction      0x7DE3EE5D     faces and skin smoothing skipped for them
      YC stage chroma      0x7DE10D0B   the colour stage's register image is built:
                                        plugins' on_hw may edit it (cpu2)
      mode change notify   0x7DBA0D3C   Picture Mode changed: re-read property 0x2A5
      GUI frame shown      0x7E226D52   while the Homebrew page is open, the loader
                                        paints it (plugins/loader/hbui.c)
    The HTTP server's dispatcher (0x7E6F98B9) starts from do_cgi_not_support_cgi
    as the handler and replaces it when the name is in the mode's table; that
    default becomes _tr_cgi, which takes exec_focus.cgi and passes the rest on.
    Pointers change: the page component's vtable slot 0 (page
    closes), the Setup list controller's Up/Down/Left/Right in its key table
    (0x7DD14314) and the other-key (OK, MENU) handler its list class
    installs (0x7E2D1489), which only act while the page is open. Needs
    homebrew-menu."""
    assert 'homebrew-menu' in names, 'plugins needs homebrew-menu'
    sym = loader_syms()
    text = (LOADER / 'loader.text').read_bytes()
    data = (LOADER / 'loader.data').read_bytes()
    hbui = (LOADER / 'loader.hbui').read_bytes()
    hbui_at = sym['_hbui_end'] - len(hbui)
    assert sym['_text_end'] <= MENU_BG_STUB and sym['_data_end'] <= 0xBDCD0000
    assert sym['_data_end'] - 0x40000000 <= hbui_at and sym['_hbui_end'] <= 0x7DCD0000
    le = lambda v: ' '.join(f'{b:02x}' for b in (v & 0xffffffff).to_bytes(4, 'little'))
    jmp = lambda at, to: 'dc ' + le(to - at)
    return [
        (0x7DCA0000, 'ff ' * len(text), text.hex(' ')),
        (0x7DCC0000, 'ff ' * len(data), data.hex(' ')),
        (hbui_at, 'ff ' * len(hbui), hbui.hex(' ')),
        (0x7DE40DFB, '93 00 f8 93 10', jmp(0x7DE40DFB, sym['_tr_develop'])),
        (0x7DE40EF9, 'fa fe 78 fe 92', jmp(0x7DE40EF9, sym['_tr_jpeg'])),
        (0x7E2DB3B7, 'cf f0 f8 fe bc', jmp(0x7E2DB3B7, sym['_tr_fill'])),
        (0x7E2873AF, 'dd 54 61 fd ff 00 04', jmp(0x7E2873AF, sym['_tr_hb_ctor']) + ' cb cb'),
        (0x7DE9A297, '00 fc 81 1c f7 74 60', jmp(0x7DE9A297, sym['_tr_file_idle']) + ' cb cb'),
        (0x7DE3E19C, '92 82 cd de 07 00 08', jmp(0x7DE3E19C, sym['_tr_rectrace']) + ' cb cb'),
        (0x7DE46534, '9a 40 f1 72 f0 66', jmp(0x7DE46534, sym['_tr_epsel']) + ' cb'),
        (0x7DE3EDAA, '47 04 93 fa 0f b0 00', jmp(0x7DE3EDAA, sym['_tr_face']) + ' cb cb'),
        (0x7DE3EE5D, 'f1 d3 9f b0 f1 6f', jmp(0x7DE3EE5D, sym['_tr_corr']) + ' cb'),
        (0x7DE10D0B, '93 8a 0c f1 5e', jmp(0x7DE10D0B, sym['_tr_chroma'])),
        (0x7DDE0D09, 'f0 04 f8 44 15', jmp(0x7DDE0D09, sym['_tr_ipdisp'])),
        (0x7D9CA2A2, 'fc a4 a8 00 f0 8f', jmp(0x7D9CA2A2, sym['_tr_idle1']) + ' cb'),  # cpu1's idle loop
        (0x7D9CA6F8, 'fc a4 d4 00 f0 8f', jmp(0x7D9CA6F8, sym['_tr_idle2']) + ' cb'),  # cpu2's idle loop
        (0x7DBA0D3C, '80 01 fc dc 2c 84 c6 7d', jmp(0x7DBA0D3C, sym['_tr_modechg']) + ' cb cb cb'),
        (0x7E6F98C4, 'fc cc ' + le(0x7E6F9A26), 'fc cc ' + le(sym['_tr_cgi'])),
        (0x7E4D899C, le(0x7E2873E9), le(sym['_tr_hb_close'])),
        (0x7DD14314, le(0x7E2D0D20), le(sym['_key_up'])),
        (0x7DD14318, le(0x7E2D0D70), le(sym['_key_down'])),
        (0x7DD14320, le(0x7E2D0DDA), le(sym['_key_right'])),
        (0x7DD1431C, le(0x7E2D0DD5), le(sym['_key_left'])),
        (0x7E2D1489, le(0x7E2D1D76), le(sym['_key_other'])),   # the list's other-key handler (obj+0x44)
        (0x7E226D52, 'fc dd 70 db 45 7e', jmp(0x7E226D52, sym['_tr_flip']) + ' cb'),
    ]


MENU_BG_STUB = 0x7DCBFE00   # in the block 00 padding, between the loader's text and data


def menu_bg_paint(names):
    """guiUtility::chgBackGround (0x7e338260) draws a background id as a JPEG
    from the factory PIC area (DRAW_JPEG; id -> picture through the u16 table
    at 0x7e4662f0). Ids 0-49 map onto pictures 0-24, the menu backgrounds
    (the menus ask for 0x19-0x29); ids 50 and up map onto pictures 50 and up,
    the other ~180 pictures (mode guide, scene and art samples). A stub in the
    padding sends ids below 50 to the DRAW_BG_PAINT block with colour 1
    (mov 1,a3; jmp 0x7e338341) and replays the stock code for the rest. Paint
    colour 1 (RGB u16 triplets at 0x7e46614e, was #262627) becomes adabit
    base. Skipping DRAW_JPEG for every id (adabit9) drew the menus over live
    view; painting every id (adabit10-15) blanked the other pictures."""
    import subprocess, tempfile
    x = ROOT / 'xbin/bin/mn10300-elf-'
    src = """
        .text
        cmp 50,d3
        bcc 1f
        mov 1,a3
        jmp PAINT
1:      mov d3,d0
        call LOAD,[d2,d3,a2],0x10
        jmp CONT
"""
    with tempfile.TemporaryDirectory() as t:
        t = Path(t)
        (t / 's.S').write_text(src)
        (t / 's.ld').write_text(f'PAINT = 0x7e338341; LOAD = 0x7e338561; CONT = 0x7e3384b8;\n'
                                f'SECTIONS {{ .text {MENU_BG_STUB:#x} : {{ *(.text) }} }}\n')
        subprocess.run([f'{x}gcc', '-mno-am33', '-c', t / 's.S', '-o', t / 's.o'], check=True)
        subprocess.run([f'{x}ld', '-T', t / 's.ld', t / 's.o', '-o', t / 's.elf'], check=True)
        subprocess.run([f'{x}objcopy', '-O', 'binary', '-j', '.text', t / 's.elf', t / 's.bin'], check=True)
        stub = (t / 's.bin').read_bytes()
    rel = (MENU_BG_STUB - 0x7E3384B2) & 0xffffffff
    return [
        (MENU_BG_STUB, 'ff ' * len(stub), stub.hex(' ')),
        (0x7E3384B2, '8c cd ae 00 e0', 'dc ' + rel.to_bytes(4, 'little').hex(' ')),
        (0x7E466154, '26 00 26 00 27 00', '0d 00 18 00 1f 00'),
    ]


DYNAMIC = {'homebrew-menu': homebrew_menu, 'plugins': plugins, 'menu-bg-paint': menu_bg_paint}
REQUIRES = {'menu-bg-paint': ['load-padding'], 'plugins': ['load-padding'],
            'caf-fourthirds': ['load-padding'],
            'fourthirds-rest': ['caf-fourthirds']}
SUPERSEDED = {'homebrew-menu': ('version-adabit', 'firmware-title')}


PM_LIST = 0x7E5C9928       # Picture Mode menu options: 21 records of 36 bytes
PM_DESC = 0x7E5CB748       # {ptr, count, ...} naming that list
PM_SET = 0x7DC47DC8        # the Picture Mode setting's record
PM_NEW = 0x7DCB0000        # in the block 00 padding, after the loader's text
# new Picture Mode values: (value, label, the stock value it develops as).
# Each stores 0x10 + its index in property 0x2A5, which the plugins read:
# HWCOL takes 0x10-0x17 as its colours, RAWMONO 0x18, FLAT 0x19.
# plugins/loader/fw.S maps the values back to their base (PMBASE there) and
# must match.
PM_EXTRA = [(0x16, 'Splash Red', 1), (0x17, 'Splash Orange', 1), (0x18, 'Splash Yellow', 1),
            (0x19, 'Splash Green', 1), (0x1A, 'Splash Cyan', 1), (0x1B, 'Splash Blue', 1),
            (0x1C, 'Splash Purple', 1), (0x1D, 'Splash Pink', 1), (0x1E, 'Raw Mono', 3),
            (0x1F, 'Flat', 2)]
# Flat develops as Muted with its adjustments fixed (fw.S _tr_pmadj), so
# Right on its row opens nothing, as on e-Portrait's
PM_FIXED = {0x1F}


PM_LABELS = 0x7E5A9934     # {u32 value, u32 string id} x 21, the control panel's Picture Mode cell
PM_LABEL_USES = [(0x7E2E297D, 0x7E5A9934), (0x7E2E757C, 0x7E5ABD14)]  # mov table,a1; mov 0x15,d1
PM_GATES = [(0x7E2E295D, '_tr_scp1'), (0x7E2E755C, '_tr_scp2'),       # cmp 7,d0; beq; cmp 0,d0; beq
            (0x7E2E2A7B, '_tr_scs1'), (0x7E2E2B36, '_tr_scc1'),       # label, sharpness and contrast
            (0x7E2E765E, '_tr_scs2'), (0x7E2E770B, '_tr_scc2')]       # cells of both panels
PM_HOOKS = [(0x7E2D97CB, '5d 10 b5 06 c8 05 cc b4 00', '_tr_cpcell'),  # control panel cells: value in (16,sp)
            (0x7DB71AD3, '82 16 88 3c 50', '_tr_pmadj')]                # mode -> current adjustments
# live-control strip: icon tables (normal, highlighted) and name table,
# 21 x {u32 value, u16 type, u16 id, u32 ptr}, and where their descriptors
# hold the table pointers and counts
PM_STRIP_ICONS = [0x7E5A5FA8, 0x7E5A60A4]
PM_STRIP_NAMES = 0x7E5A61A0
PM_STRIP_ICON_DESC = 0x7E5A7EA0  # icon table, highlighted icon table, u32 count
PM_STRIP_NAME_DESC = 0x7E5A7EC0  # name table, u32 count
PM_ICON_LIKE = 3                 # new entries use Monotone's icons ("M")
# the shooting menu's Picture Mode row: the same {value, icon} table, named
# by {u16 setting 0x6F, u16 count, ptr table} in the setting's display record
PM_ROW_ICONS = 0x7E5B1FF4
PM_ROW_DESC = 0x7E5B257C
# Right on a Picture Mode list row: transitions {u16 page 1, u16 0, u16 value,
# u16 0, cond, screen, u16 page, callback} keyed by setting 0x6F, 19 of them
# (Natural -> page 4, its adjustments); named by {ptr, count} at PM_TRANS_DESC
PM_TRANS = 0x7E595460
PM_TRANS_DESC = 0x7E598CB4
PM_STR_ID = 0x957          # first string id after every language's table (slots are zero there)
LANG_FLASH, LANG_RAM = 0x41500020, 0xBFD2A000


def picture_modes(names):
    """More entries in the Picture Mode list, with names everywhere the
    camera shows a Picture Mode by table.

    The setting (id 0x6F, record at PM_SET: {flags, id, ptr records, ptr
    values, u16 bytes of records, u16 record size}) has 21 values in menu
    order (Vivid 0, Natural 1, Muted 2, Monotone 3, Portrait 5, Custom 6,
    i-Enhance 7, the art filters 8-0x13, e-Portrait 0x14, Color Creator
    0x15) and one 64-byte record per value: the words of properties 0x6F
    (the image processor's picture mode) and 0x2A5 (1 only for Monotone).
    A value is found again by matching the record. The MENU list is 21
    records {u32 value, {u16 type, u16 id, u32 ptr} label, u32 sub-options,
    u32 count, {u16, u16, u32} help, u32, u32}. Copies of all three with
    PM_EXTRA appended go into the padding; each new entry is its base mode's
    record with 0x10 + n in 0x2A5, so it develops as that mode and the plugin
    loader tells the plugins which one it is. New menu labels are 8-bit
    literals (descriptor type 1); the control panel gets new string ids
    PM_STR_ID.. in every language entry of block 01 (all point at the same
    UTF-16 text) and an extended copy of its label table; the live-control
    strip's icon and name tables and the shooting menu row's icon table get
    extended copies too, the new entries with Monotone's icons."""
    img = (SRC / '00.main-code-01.bin').read_bytes()
    lang = (SRC / '01.main-lang.bin').read_bytes()
    rd = lambda a, n: img[a - BASE:a - BASE + n]
    le = lambda v: (v & 0xffffffff).to_bytes(4, 'little')
    hexs = lambda b: b.hex(' ')
    sym = loader_syms()
    flags, sid, p_rec, p_val, size, rsz = struct.unpack('<IIIIHH', rd(PM_SET, 20))
    assert sid == 0x80006f and size == 21 * 64 and rsz == 64, 'not the Picture Mode setting'
    n = 21 + len(PM_EXTRA)
    values = bytearray(rd(p_val, 21 * 4))
    records = bytearray(rd(p_rec, 21 * 64))
    base_rec = {struct.unpack_from('<I', values, 4 * i)[0]: records[64 * i:64 * i + 64] for i in range(21)}
    menu = bytearray(rd(PM_LIST, 21 * 36))
    labels = bytearray(rd(PM_LABELS, 21 * 8))
    icons = [bytearray(rd(t, 21 * 12)) for t in PM_STRIP_ICONS]
    names = bytearray(rd(PM_STRIP_NAMES, 21 * 12))
    icons.append(bytearray(rd(PM_ROW_ICONS, 21 * 12)))
    trans = bytearray(rd(PM_TRANS, 19 * 24))
    base_trans = {struct.unpack_from('<H', trans, i + 4)[0]: trans[i:i + 24] for i in range(0, 19 * 24, 24)}
    like = [next(t[i:i + 12] for i in range(0, 21 * 12, 12) if t[i:i + 4] == le(PM_ICON_LIKE)) for t in icons]
    name_rec = names[12:24]
    at_menu = PM_NEW
    at_val = at_menu + n * 36
    at_rec = at_val + n * 4
    at_lab = at_rec + n * 64
    at_icon = [at_lab + n * 8, at_lab + n * 8 + n * 12]
    at_name = at_icon[1] + n * 12
    at_text = at_name + n * 12
    text, wide, wide_at = bytearray(), bytearray(), []
    for k, (value, label, base) in enumerate(PM_EXTRA):
        values += le(value)
        # The setting is stored as its record's words in properties 0x6F
        # (the image processor's mode) and 0x2A5 (1 only for Monotone); the
        # value is found again by matching the record. The base mode with
        # 0x10 + n in 0x2A5 keeps each new entry distinct and develops as
        # the base; the plugins read 0x2A5 to know which one is chosen.
        records += base_rec[base][:4] + le(0x10 + k) + base_rec[base][8:]
        menu += le(value) + bytes.fromhex(LITERAL) + le(at_text + len(text)) + menu[12:36]
        labels += le(value) + le(PM_STR_ID + k)
        for t, l in zip(icons, like):
            t += le(value) + l[4:]
        names += le(value) + name_rec[4:6] + struct.pack('<H', PM_STR_ID + k) + name_rec[8:12]
        if value not in PM_FIXED:
            trans += base_trans[base][:4] + struct.pack('<H', value) + base_trans[base][6:]
        text += label.encode('ascii') + b'\0'
    if len(text) & 1:
        text += b'\0'
    at_wide = at_text + len(text)
    for value, label, base in PM_EXTRA:
        wide_at.append(at_wide + len(wide))
        wide += label.encode('utf-16le') + b'\0\0'
    if (at_wide + len(wide)) & 3:
        wide += b'\0\0'
    at_row = at_wide + len(wide)
    at_trans = at_row + len(icons[2])
    blob = bytes(menu + values + records + labels + icons[0] + icons[1] + names + text + wide + icons[2] + trans)
    assert not (at_icon[0] | at_name | at_row | at_trans) & 3, 'tables must be word aligned'
    assert sym['_text_end'] <= PM_NEW and PM_NEW + len(blob) <= GUIDE_NEW
    patches = [
        (PM_NEW, 'ff ' * len(blob), hexs(blob)),
        (PM_DESC, hexs(le(PM_LIST) + le(21)), hexs(le(at_menu) + le(n))),
        (PM_SET + 8, hexs(le(p_rec) + le(p_val) + struct.pack('<H', 21 * 64)),
                     hexs(le(at_rec) + le(at_val) + struct.pack('<H', n * 64))),
        # sub_7DB6F7A9 maps a value to its "show this mode" setting (table
        # 0x7DC18578, 21 entries) and falls back to 0x7D0, which reads as off
        # and makes sub_7DB6C449 call the value invalid (the list then
        # skips it). Fall back to Natural's switch, 0x15A, instead.
        (0x7DB6F7AB, '2c d0 07', '2c 5a 01'),
    ]
    for at, table in PM_LABEL_USES:
        patches.append((at, 'fc dd ' + hexs(le(table)) + ' 85 15', 'fc dd ' + hexs(le(at_lab)) + ' 85 ' + f'{n:02x}'))
    patches.append((PM_STRIP_ICON_DESC, hexs(le(PM_STRIP_ICONS[0]) + le(PM_STRIP_ICONS[1]) + le(21)),
                    hexs(le(at_icon[0]) + le(at_icon[1]) + le(n))))
    patches.append((PM_STRIP_NAME_DESC, hexs(le(PM_STRIP_NAMES) + le(21)), hexs(le(at_name) + le(n))))
    # Right on a new row opens its base mode's adjustments, which is what it develops with
    patches.append((PM_TRANS_DESC, hexs(le(PM_TRANS) + le(19)), hexs(le(at_trans) + le(len(trans) // 24))))
    patches.append((PM_ROW_DESC, hexs(struct.pack('<HH', 0x6f, 21) + le(PM_ROW_ICONS)),
                    hexs(struct.pack('<HH', 0x6f, n) + le(at_row))))
    jmp = lambda at, to: 'dc ' + hexs(le(to - at))
    for at, stub in PM_GATES:
        patches.append((at, 'a0 07 c8 1a a0 00 c8 16', jmp(at, sym[stub]) + ' cb cb cb'))
    for at, old, stub in PM_HOOKS:
        patches.append((at, old, jmp(at, sym[stub]) + ' cb' * (len(old.split()) - 5)))
    # the new string ids, in every language entry that has an id table
    for e in range(64):
        a, size = struct.unpack_from('<2I', lang, 16 * e)
        if not (LANG_FLASH <= a < LANG_FLASH + len(lang)) or not size:
            continue
        ent = a - LANG_FLASH
        w0, = struct.unpack_from('<I', lang, ent)
        idt = w0 - LANG_RAM
        if not 0 < idt < size:
            continue
        for k, p in enumerate(wide_at):
            off = ent + idt + 4 * (PM_STR_ID + k)
            assert off + 4 <= ent + size
            patches.append(('lang', off, '00 00 00 00', hexs(le(p))))
    return patches


DYNAMIC['picture-modes'] = picture_modes
REQUIRES['picture-modes'] = ['plugins']


WEB_NEW = 0x7DCD0000       # in the block 00 padding, after the loader's data


def web_ui(names):
    """The Wi-Fi card browser (http://192.168.0.10/) becomes the pages in web/.

    The HTTP server sends a folder page as a fixed head, the listing and a
    fixed tail, .../FILE.html as one fixed string and /WEB_PARTS/*title* as a
    GIF, each from a pointer and a length that are constants in its code
    (webui.py has the sites and the limits). The new pieces go into the
    padding and those constants point at them; both tails are the one page
    script, and the title GIF's slot serves the page's font. The stock
    strings and GIFs stay where they are, unused."""
    import webui
    parts = webui.build()
    assert parts['root'] == parts['dir']
    blob, at = bytearray(), {}
    for k in ('head', 'dir', 'file', 'title'):
        at[k] = WEB_NEW + len(blob)
        blob += parts[k] + b'\0'
    at['root'] = at['dir']
    assert WEB_NEW + len(blob) <= 0x7DD00000
    le = lambda v: v.to_bytes(4, 'little').hex(' ')
    imm = lambda v: v.to_bytes(2, 'little').hex(' ')     # sign-extended, so below 0x8000
    stock = {'head': (0x7E774994, 502), 'root': (0x7E774B8B, 1542),
             'dir': (0x7E775192, 2479), 'file': (0x7E775B42, 1358)}
    patches = [(WEB_NEW, 'ff ' * len(blob), blob.hex(' '))]
    for k, (ptr, n) in stock.items():
        patches.append((webui.LEN[k], '2c ' + imm(n), '2c ' + imm(len(parts[k]))))
        patches.append((webui.PTR[k], 'fc dd ' + le(ptr), 'fc dd ' + le(at[k])))
    patches.append((webui.FONT[0], '2e ' + imm(0x31A4), '2e ' + imm(len(parts['title']))))
    patches.append((webui.FONT[1], 'fc cc ' + le(0x7E778CDE), 'fc cc ' + le(at['title'])))
    return patches


DYNAMIC['web-ui'] = web_ui
REQUIRES['web-ui'] = ['load-padding']


GUIDE_NEW = 0x7DCB8000      # stub and table, in the loaded padding after the Picture Mode tables
GUIDE_HOOK = 0x7DB667D3     # mov d0,(0xa0a6645c): the screen-picture table is in RAM
GUIDE_DATA = 0xD00000       # block 01 offset of the pictures, in its zero tail
GUIDE_DIR = ROOT / 'build/guides'


def guide_pictures(names):
    """The SCN and ART guides show tools/guides.py's pictures.

    Their stock backgrounds are entries of the factory screen-picture block
    (flash 0x46560000, not in the BIN). At boot sub_7db66766 reads that
    block's head, {u32 flash address, u32 bytes, 0, 0} per entry from +0x20,
    to RAM and keeps the entries' address at 0xa0a6645c; a picture is read
    from flash by its entry when it is drawn (case 3 of sub_7db66xxx, which
    refuses one larger than the caller's buffer, so each new picture is no
    bigger than the one it replaces). The new pictures go in block 01's
    zero tail, which no entry of that block loads, each on a 0x1000 flash
    page (the reader starts at the page an address falls in), and a stub after the
    store rewrites their entries from a table {u32 entry * 16, u32 flash
    address, u32 bytes}, ended by -1. The factory block is not touched."""
    import subprocess, tempfile
    files = sorted(GUIDE_DIR.glob('[0-9][0-9][0-9].jpg'))
    assert files, 'no guide pictures: run tools/guides.py first'
    lang = (SRC / '01.main-lang.bin').read_bytes()
    # the reader takes flash in whole 0x1000 pages (an entry 0x20 past one
    # read the page start), and block 01 starts at flash 0x41500020
    page = lambda off: ((LANG_FLASH + off + 0xFFF) & ~0xFFF) - LANG_FLASH
    table, patches, at = bytearray(), [], page(GUIDE_DATA)
    for f in files:
        data = f.read_bytes()
        assert lang[at:at + len(data)] == bytes(len(data)), 'block 01 tail is not free'
        patches.append(('lang', at, '00 ' * len(data), data.hex(' ')))
        table += struct.pack('<3I', int(f.stem) * 16, LANG_FLASH + at, len(data))
        at = page(at + len(data))
    table += struct.pack('<I', 0xFFFFFFFF)
    x = ROOT / 'xbin/bin/mn10300-elf-'
    src = """
        .text
        mov d0,(0xa0a6645c)
        mov TABLE,a1
1:      mov (a1),d0
        cmp -1,d0
        beq 2f
        mov (0xa0a6645c),a0
        add d0,a0
        mov (4,a1),d0
        mov d0,(a0)
        mov (8,a1),d0
        mov d0,(4,a0)
        add 12,a1
        bra 1b
2:      jmp BACK
"""
    with tempfile.TemporaryDirectory() as t:
        t = Path(t)
        (t / 's.S').write_text(src)
        (t / 's.ld').write_text(f'TABLE = {GUIDE_NEW + 0x40:#x}; BACK = {GUIDE_HOOK + 6:#x};\n'
                                f'SECTIONS {{ .text {GUIDE_NEW:#x} : {{ *(.text) }} }}\n')
        subprocess.run([f'{x}gcc', '-mno-am33', '-c', t / 's.S', '-o', t / 's.o'], check=True)
        subprocess.run([f'{x}ld', '-T', t / 's.ld', t / 's.o', '-o', t / 's.elf'], check=True)
        subprocess.run([f'{x}objcopy', '-O', 'binary', '-j', '.text', t / 's.elf', t / 's.bin'], check=True)
        stub = (t / 's.bin').read_bytes()
    assert len(stub) <= 0x40 and GUIDE_NEW + 0x40 + len(table) <= MENU_BG_STUB
    blob = stub.ljust(0x40, b'\xff') + table
    rel = (GUIDE_NEW - GUIDE_HOOK) & 0xffffffff
    return patches + [
        (GUIDE_NEW, 'ff ' * len(blob), blob.hex(' ')),
        (GUIDE_HOOK, 'fc 81 5c 64 a6 a0', 'dc ' + rel.to_bytes(4, 'little').hex(' ') + ' cb'),
    ]


DYNAMIC['guide-pictures'] = guide_pictures
REQUIRES['guide-pictures'] = ['load-padding']


def main(names):
    for name in list(names):
        for req in REQUIRES.get(name, ()):
            if req not in names:
                names.insert(0, req)
    for name in names:
        if name in DYNAMIC:
            PATCHES[name] = DYNAMIC[name](names)
    DST.mkdir(parents=True, exist_ok=True)
    for f in SRC.iterdir():
        shutil.copy(f, DST / f.name)
    code = DST / '00.main-code-01.bin'
    img = bytearray(code.read_bytes())
    for name in names:
        for addr, old, new in (p for p in PATCHES[name] if p[0] != 'lang'):
            old, new, o = bytes.fromhex(old), bytes.fromhex(new), addr - BASE
            if img[o:o+len(old)] != old:
                sys.exit(f'{name}: expected {old.hex(" ")} at {addr:#x}, found {img[o:o+len(old)].hex(" ")}')
            img[o:o+len(new)] = new
            if len(new) > 16:
                print(f'{name}: {addr:#x} {len(new)} bytes')
            else:
                print(f'{name}: {addr:#x} {old.hex(" ")} -> {new.hex(" ")}')
    code.write_bytes(img)
    lang = DST / '01.main-lang.bin'
    blk = bytearray(lang.read_bytes())
    for name in names:
        for p in PATCHES[name]:
            if p[0] == 'lang':
                _, off, old, new = p
                old, new = bytes.fromhex(old), bytes.fromhex(new)
                if blk[off:off + len(old)] != old:
                    sys.exit(f'{name}: expected {old.hex(" ")[:96]} at block 01 +{off:#x}, found {blk[off:off + len(old)].hex(" ")[:96]}')
                blk[off:off + len(new)] = new
                if len(new) > 16:
                    print(f'{name}: block 01 +{off:#x} {len(new)} bytes')
                else:
                    print(f'{name}: block 01 +{off:#x} {old.hex(" ")} -> {new.hex(" ")}')
    lang.write_bytes(blk)
    xml = (ROOT / 'unpacked/OLY_E_113_1400.xml').read_text()
    (ROOT / 'patched/OLY_E_113_1400.xml').write_text(xml)

if __name__ == '__main__':
    every = list(PATCHES) + list(DYNAMIC)
    for name, old in SUPERSEDED.items():
        every = [n for n in every if n not in old]
    main(sys.argv[1:] or every)
