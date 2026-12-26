# PC preview of the Morpheus lk boot manager (spec: docs/DESIGN.md).
# Uses the same layout data as the lk builder (build/morpheus_layout.py) and mirrors the lk drawing
# code exactly (fills + the old AOSP 10x18 font), so test/emu.py can compare frames pixel for pixel.
# Usage: .venv/bin/python -I design/morpheus_preview.py     -> PNGs next to this script
import os, re, sys
import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'build'))
import morpheus_layout as L

W, H = L.W, L.H
GLYPHS = {chr(c): np.array(L.font_glyph(chr(c)), dtype=bool) for c in range(32, 127)}

class S:
    def __init__(s): s.im = np.zeros((H, W, 3), np.uint8)
    def fill(s, x, y, w, h, c):
        if w > 0 and h > 0: s.im[y:y+h, x:x+w] = L.PAL[c]
    def box(s, x, y, w, h, c):
        s.fill(x, y, w, 2, c); s.fill(x, y+h-2, w, 2, c); s.fill(x, y, 2, h, c); s.fill(x+w-2, y, 2, h, c)
    def text(s, x, y, txt, sc, c, sp=0):
        for ch in txt:
            if ch in GLYPHS:
                big = np.kron(GLYPHS[ch], np.ones((sc, sc), bool))
                s.im[y:y+L.CH*sc, x:x+L.CW*sc][big] = L.PAL[c]
            x += L.CW*sc + sp
        return x
    def title(s):
        for off, c in ((L.T_OFF, L.DEPTH), (0, L.TITLE)):
            for i in range(len(L.TITLE_BITS)):
                for k in range(5):
                    if L.TITLE_BITS[i] >> (4-k) & 1:
                        s.fill(L.T_X0 + (i//7)*L.T_PITCH + k*16 + off, L.T_Y + (i % 7)*16 + off, 16, 16, c)
    DEV_FONT = {'D': [0x1e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1e], 'E': [0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x1f],
                'V': [0x11, 0x11, 0x11, 0x11, 0x11, 0x0a, 0x04], 'L': [0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1f],
                'O': [0x0e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e], 'P': [0x1e, 0x11, 0x11, 0x1e, 0x10, 0x10, 0x10],
                'R': [0x1e, 0x11, 0x11, 0x1e, 0x14, 0x12, 0x11], 'M': [0x11, 0x1b, 0x15, 0x11, 0x11, 0x11, 0x11]}
    def dev_title(s):         # developer build: mirrors dev.c dev_hdr2 (7 px blocks, depth +4 in (95,12,18), RED face)
        x0 = (W - (14*6*7 - 7))//2
        for d, rgb in ((4, (95, 12, 18)), (0, L.PAL[L.RED])):
            for n, ch in enumerate("DEVELOPER MODE"):
                for r, row in enumerate(s.DEV_FONT.get(ch, [])):
                    for k in range(5):
                        if row >> (4 - k) & 1:
                            x, y = x0 + n*42 + k*7 + d, 344 + r*7 + d
                            s.im[y:y+7, x:x+7] = rgb
    charging = False
    soon_mask = None          # storage builds: the run-time mask / storage item description (None = layout's)
    desc5 = None
    rom, roms = "Main", "1 installed"     # multi-boot builds: active ROM (None = unknown), "Select ROM" description
    def item(s, i, on):
        y = L.ITEM_Y[i]; g = L.BLUE if i < L.N_START else L.RED
        soon = (L.SOON_MASK if s.soon_mask is None else s.soon_mask) >> i & 1
        d = s.desc5 if (L.STORAGE and i == L.STORE and s.desc5 is not None) else L.DESCS[i]
        if getattr(s, 'descs', None) and i in s.descs: d = s.descs[i]
        if L.MULTI and i == 0: d = "start " + s.rom if s.rom else d
        if L.MULTI and i == L.ROMSEL: d = s.roms
        s.fill(L.BAR_X, y + L.BAR_DY, L.BAR_W, L.BAR_H, g if on else L.BG)
        s.text(L.ITXT_X, y, L.ITEMS[i], L.ITXT_SC, L.WHITE if on else (L.SOON if soon else L.ITEM))
        s.text(L.DESC_X, y, d, 2, L.WHITE if on else (L.SOON if soon else L.LABEL))
    def log(s, n, tag, msg, mc=L.ITEM):
        y = L.LOG_Y0 + n*L.LOG_DY
        s.text(L.LOG_TAG_X, y, L.TAGS[tag], 2, L.OK + tag); s.text(L.LOG_MSG_X, y, msg, 2, mc)
    def dl(s, lst):
        for e in lst:
            if e[0] == 'fill': s.fill(*e[2:], e[1])
            elif e[0] == 'box': s.box(*e[2:], e[1])
            else: s.text(e[2], e[3], e[6], e[4], e[1], e[5])
    def save(s, name):
        if L.FONT_KIND != '10x18': name = name.replace('.png', '_font8.png')
        Image.fromarray(s.im).save(os.path.join(HERE, name)); return name

def header(s, mv, slot):
    """Shared top of every screen: header list, 3D title, slot and battery chips. Returns battery text, %."""
    s.dl(L.HEADER); s.title()
    s.text(L.SLOT_X, L.SLOT_Y, "slot " + slot, 2, L.ITEM)
    pct = L.batt_pct(mv)
    if mv >= 0:
        s.fill(L.BLEV_X, L.BLEV_Y, L.BLEV_W*pct//100, L.BLEV_H, L.BATT if pct > 30 else (L.WARN if pct > 15 else L.FAIL))
        batt = "%d.%02dV %d%%" % (mv // 1000, mv % 1000 // 10, pct)
    else:
        batt = "?V"
    s.text(L.BTXT_X, L.BTXT_Y, batt, 2, L.ITEM)
    if L.DEV:
        s.dev_title()
        if s.charging: s.text(L.BTXT_X + 16*(len(batt) + 1), L.BTXT_Y, "+", 2, L.BATT)
    return batt, pct

def timer(s, t, rom="Main"):
    """Timer row: None = not drawn yet (first frame), int = ms left, 'stop', 'crash'."""
    if t is None: return
    s.fill(L.TCLR_X, L.TCLR_Y, L.TCLR_W, L.TCLR_H, L.BG)
    if t == 'stop': s.text(L.LOG_TAG_X, L.TMR_Y, L.S_TSTOP, 2, L.LABEL); return
    if t == 'crash': s.text(L.LOG_TAG_X, L.TMR_Y, L.S_TCRASH, 2, L.WARN); return
    s.text(L.LOG_TAG_X, L.TMR_Y, L.S_TMR % (((t + 999)//1000, rom or L.ITEMS[0]) if L.MULTI else (t + 999)//1000), 2, L.ITEM)
    s.box(L.TBAR_X, L.TBAR_Y, L.TBAR_W, L.TBAR_H, L.FRAME)
    b = L.tmr_bar(t)
    s.fill(L.TBIN_X, L.TBIN_Y, b, L.TBIN_H, L.BLUE)
    s.fill(L.TBIN_X + b, L.TBIN_Y, L.TBIN_W - b, L.TBIN_H, L.BG)

def render(sel=0, mv=3921, slot="a", reason="reboot", crash=False, tmr=None, act=None, auto=False, card=None,
           rom="Main", roms="1 installed", charging=False, soon_mask=None, descs=None):
    """What the lk code draws (main screen, selection `sel`, timer state `tmr`). Returns the canvas.
    card (storage builds): None = no card (item greyed "none"), else the item description ("SD32G  29.7 GB")."""
    s = S(); s.rom, s.roms, s.charging = rom, roms, charging
    if soon_mask is not None: s.soon_mask = soon_mask
    if descs: s.descs = descs
    if card is not None: s.desc5, s.soon_mask = card, L.SOON_MASK & ~(1 << L.STORE)
    batt, pct = header(s, mv, slot)
    s.dl(L.MAIN)
    for i in range(len(L.ITEMS)): s.item(i, i == 0)
    if sel != 0: s.item(0, False); s.item(sel, True)
    s.log(0, 2 if crash else 0, L.S_REASON % reason, L.FAIL if crash else L.ITEM)
    s.log(1, 1 if crash else 0, L.S_CRASHED if crash else L.S_NOCRASH)
    timer(s, tmr, rom)
    if act is not None:                       # boot log after a choice (auto = the timer ran out)
        n = 2
        if auto: s.log(n, L.T_INFO, L.S_AUTO); n += 1
        s.log(n, L.T_RUN, L.ACTS[act])
    return s

FB_SAMPLE = {"product": "x6833b_h894", "serialno": "0123456789ABCDEF", "current-slot": "a",
             "secure": "yes", "unlocked": "no", "max-download-size": "0x4000000", "max-fetch-size": "0x4000000"}

def fblog(events):
    """Fastboot LOG lines after a list of events, the way the lk hooks build them:
    ('cmd', text) new line tagged running; ('ok',) / ('fail', reason) retag the last line, a FAIL also adds
    a red reason line; ('unk', text) = unknown command (FAIL line + reason). Returns [(tag, msg, colour)]."""
    lines = [(L.T_INFO, L.S_FBWAIT, L.ITEM)]
    def retag(t):
        if lines: lines[-1] = (t,) + lines[-1][1:]
    for e in events:
        if e[0] == 'cmd': lines.append((L.T_RUN, e[1][:L.FB_MSG_MAX], L.ITEM))
        elif e[0] == 'ok': retag(L.T_OK)
        elif e[0] == 'fail': retag(L.T_FAIL); lines.append((L.T_FAIL, e[1][:L.FB_MSG_MAX], L.FAIL))
        elif e[0] == 'unk':
            lines.append((L.T_FAIL, e[1][:L.FB_MSG_MAX], L.ITEM)); lines.append((L.T_FAIL, L.S_UNKCMD, L.FAIL))
    return lines[-L.FB_LOG_N:]

def render_fastboot(vals=FB_SAMPLE, mv=3921, slot="a", events=()):
    """What the lk code draws when lk enters fastboot mode, then the LOG after `events` (see fblog)."""
    s = S()
    header(s, mv, slot)
    s.dl(L.FB)
    for i, n in enumerate(L.FB_VARS):
        y = L.FB_VAR_Y0 + L.FB_DY*i
        s.text(L.FB_VAR_X, y, n, 2, L.LABEL)
        s.text(L.FB_VAL_X, y, vals.get(n, "-"), 2, L.ITEM)
    if events:
        s.fill(L.TCLR_X, L.FB_LOG_Y0, L.TCLR_W, L.FB_LOG_N*L.LOG_DY, L.BG)
        for i, (t, m, c) in enumerate(fblog(events)):
            y = L.FB_LOG_Y0 + i*L.LOG_DY
            s.text(L.LOG_TAG_X, y, L.TAGS[t], 2, L.OK + t); s.text(L.LOG_MSG_X, y, m, 2, c)
    return s

# a typical `fastboot flash boot boot.img` + a bad partition name + a typo, as the LOG shows it
FB_SESSION = [('cmd', 'getvar:has-slot:boot'), ('ok',), ('cmd', 'getvar:max-download-size'), ('ok',),
              ('cmd', 'download:04000000'), ('ok',), ('cmd', 'flash:boot_a'), ('ok',),
              ('cmd', 'getvar:partition-type:bootx'), ('fail', 'GetVar Variable Not found'),
              ('cmd', 'flash:bootx'), ('fail', 'partition does not exist'), ('unk', 'rebot'),
              ('cmd', 'fetch:boot_a'), ('ok',), ('cmd', 'reboot'), ('ok',)]

if __name__ == '__main__':
    names = [render(tmr=6450).save("morpheus_main.png"),
             render(sel=1, tmr='stop', act=1).save("morpheus_main_booting.png"),
             render(reason="Kernel panic", crash=True, mv=3612, tmr='crash').save("morpheus_main_crash.png"),
             render_fastboot().save("morpheus_fastboot.png"),
             render_fastboot(events=FB_SESSION).save("morpheus_fastboot_log.png")]
    ims = [Image.open(os.path.join(HERE, n)) for n in names]
    ov = Image.new('RGB', (len(ims)*570 - 30, 1230), (40, 40, 40))
    for i, im in enumerate(ims): ov.paste(im.resize((540, 1230), Image.LANCZOS), (i*570, 0))
    ov.save(os.path.join(HERE, 'morpheus_overview.png' if L.FONT_KIND == '10x18' else 'morpheus_overview_font8.png'))
    print(names + ['morpheus_overview.png'])


# ---- storage screen (storage builds; mirrors build/sd/ovl/storage.c storage_open) ----
def subtitle_c(s, t):
    w = len(t)*(L.CW*2 + 10) - 10
    s.text((W - w)//2, 352, t, 2, L.SUB, 10)
    s.fill(60, 352 + 17, (W - w)//2 - 90, 3, L.FRAME); s.fill((W + w)//2 + 30, 352 + 17, (W - w)//2 - 90, 3, L.FRAME)

STORAGE_ACTS = [("Back up", "soon", True), ("Restore", "soon", True), ("Back", "return to the menu", False)]

def render_storage(name="SD32G", size="29.7 GB", free="28.9 GB", fat=True, err=None, sel=2, mv=3921, slot="a",
                   reading=False):
    s = S(); header(s, mv, slot); subtitle_c(s, "EXTERNAL STORAGE")
    s.text(72, L.FOOT_Y, "VOL: navigate   POWER: select", 2, L.LABEL)
    if reading:
        s.text(72, 628, "Reading the card ...", 2, L.LABEL); return s
    def sec(y, n, rule):
        if rule: s.fill(60, y - 28, W - 120, 3, L.FRAME)
        s.text(72, y, n, 2, L.LABEL, 6); return y + 54
    def kv(y, k, v, c):
        s.text(72, y, k, 2, L.LABEL); s.text(300, y, v, 2, c); return y + 48
    y = sec(628, "CARD", False)
    if err:
        y = kv(y, "Name", "-", L.SOON); y = kv(y, "Size", "-", L.SOON)
    else:
        y = kv(y, "Name", name, L.ITEM)
        y = kv(y, "Size", "%s  %s" % (size, "FAT32" if fat else "not FAT32"), L.ITEM if fat else L.WARN)
        y = kv(y, "Free", free or "-", L.ITEM if free else L.SOON)
    y = kv(y, "Backup", "none", L.SOON)
    ay = sec(y + 34, "ACTIONS", True)
    for i, (n, d, g) in enumerate(STORAGE_ACTS):
        on = i == sel; yy = ay + 48*i
        s.fill(60, yy - 6, W - 120, 48, L.RED if on else L.BG)
        s.text(72, yy, n, 2, L.WHITE if on else (L.SOON if g else L.ITEM))
        s.text(560, yy, d, 2, L.WHITE if on else (L.SOON if g else L.LABEL))
    y = sec(ay + 48*len(STORAGE_ACTS) + 64, "LOG", True)
    def logl(y, t, m):
        s.text(72, y, L.TAGS[t], 2, L.OK + t); s.text(72 + 6*L.CW*2 + 20, y, m, 2, L.ITEM)
    if err: logl(y, L.T_FAIL, err)
    else:
        logl(y, L.T_OK, "Card ready: %s, %s" % (name, size))
        logl(y + 48, L.T_WARN, "Not FAT32: format the card first") if not fat else \
            logl(y + 48, L.T_INFO, "Backup and restore: coming next")
    return s
