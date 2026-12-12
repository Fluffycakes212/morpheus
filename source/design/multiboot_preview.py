# Preview of the planned "Select ROM" (multi-boot) screens, 2026-12-12. Not built yet: for the user's OK first.
# Same drawing code as design/storage_preview.py (font8, x2 text).
# Usage: .venv/bin/python -I design/multiboot_preview.py   -> design/multiboot_*.png + multiboot_overview.png
import os, sys, types
from PIL import Image
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import storage_preview as SP
import morpheus_preview as P
from storage_preview import L, L0, W, page, section, item, log, bar

BLUE = L.BLUE
# name, system GB, data GB, state: "active" / "ready" / "bad"
ROMS = [("Main", "10.2 GB", "150 GB", "active"), ("ROM 2", "10.2 GB", "36.8 GB", "ready"), ("ROM 3", "10.2 GB", "36.8 GB", "ready")]


def right(s, y, t, c):
    s.text(W - 72 - L.tw(t, 2), y, t, 2, c)


def main_screen(sel=1, active="Main"):
    src = open(L0.__file__).read()
    def rep(a, b):
        nonlocal src
        assert src.count(a) >= 1, a
        src = src.replace(a, b, 1)
    rep('ITEMS = ["Normal boot", ', 'ITEMS = ["Normal boot", "Select ROM", ')
    rep('DESCS = ["start Android", ', 'DESCS = ["start %s", "%d installed", ' % (active, len(ROMS)))
    rep('N_START = 5', 'N_START = 6')
    rep('"Fastboot variables", "View last kernel log"', '"External storage", "Fastboot variables", "View last kernel log"')
    rep('"shut down",\n         "soon"', '"shut down",\n         "SD32G  29.1 GB", "soon"')
    rep('SOON_MASK = 0x1E0', 'SOON_MASK = 0x780')
    rep('"Booting in %ds . Normal boot"', '"Booting in %%ds . %s"' % active)
    m = types.ModuleType('layout_multiboot'); m.__file__ = L0.__file__
    exec(compile(src, L0.__file__, 'exec'), m.__dict__)
    P.L = m
    s = P.render(sel=sel, tmr='stop' if sel else 6450)
    P.L = L0
    return s


def select(sel=1, roms=ROMS):
    s = page("SELECT ROM")
    y = section(s, 628, "INSTALLED", rule=False)
    for i, (n, sysz, data, st) in enumerate(roms):
        on, bad = sel == i, st == "bad"
        if on: s.fill(60, y - 6, W - 120, 96, BLUE)
        fg = L.WHITE if on else (L.SOON if bad else L.ITEM)
        s.text(72, y, n, 2, fg)
        t, c = {"active": ("ACTIVE", L.OK), "ready": ("ready", L.LABEL), "bad": ("incomplete", L.WARN)}[st]
        right(s, y, t, L.WHITE if on else c)
        d = "r2_super is missing" if bad else "system %s . data %s" % (sysz, data)
        s.text(72, y + 46, d, 2, L.WHITE if on else (L.SOON if bad else L.LABEL))
        y += 108
    s.fill(60, y - 10, W - 120, 3, L.FRAME); y += 26
    y = item(s, y, "Back", "return to the menu", False)
    log(s, y + 64, [(L.T_OK, "Partition table: both copies valid"), (L.T_INFO, "Active ROM: Main"),
                    (L.T_INFO, "Empty pool space: none")])
    return s


def dialog(s, title, lines, yes="Switch", colour=BLUE):
    x, y, w, h = 120, 1180, W - 240, 120 + 48*len(lines) + 110
    s.fill(x, y, w, h, L.BG); s.box(x, y, w, h, colour); s.box(x + 4, y + 4, w - 8, h - 8, colour)
    s.text((W - L.tw(title, 2))//2, y + 40, title, 2, L.WHITE)
    yy = y + 104
    for t in lines:
        s.text((W - L.tw(t, 2))//2, yy, t, 2, L.ITEM); yy += 48
    bw, gap = 220, 80; bx = (W - 2*bw - gap)//2
    s.fill(bx, yy + 20, bw, 52, BLUE); s.text(bx + (bw - L.tw("Cancel", 2))//2, yy + 30, "Cancel", 2, L.WHITE)
    s.box(bx + bw + gap, yy + 20, bw, 52, L.FRAME)
    s.text(bx + bw + gap + (bw - L.tw(yes, 2))//2, yy + 30, yes, 2, L.ITEM)
    return s


def confirm():
    return dialog(select(1), "Switch to ROM 2?", ["Main stays installed, with its data.", "The phone restarts once.",
                                                  "VOL: choose   POWER: confirm"])


def switching():
    s = page("SWITCHING ROM", "Do not turn the phone off")
    y = section(s, 628, "PROGRESS", rule=False)
    s.text(72, y, "Main  ->  ROM 2", 2, L.ITEM); right(s, y, "step 3 of 4", L.ITEM); y += 54
    y = bar(s, y, 0.75)
    log(s, y + 48, [(L.T_OK, "1. Checked: all 10 partitions found"), (L.T_OK, "2. Backup table written, read back"),
                    (L.T_RUN, "3. Writing the main table"), (L.T_INFO, "4. Then restart into ROM 2")])
    return s


def repaired():
    s = page("SELECT ROM", "POWER: continue")
    y = section(s, 628, "PARTITION TABLE REPAIRED", rule=False)
    for t in ("The last switch was interrupted.", "The table was restored from its backup.", "No ROM or data was lost."):
        s.text(72, y, t, 2, L.ITEM); y += 48
    log(s, y + 64, [(L.T_WARN, "Main table: checksum wrong"), (L.T_OK, "Backup table: valid"),
                    (L.T_OK, "Main table rewritten, read back"), (L.T_INFO, "Active ROM: ROM 2")])
    return s


def refused():
    return select(0, [ROMS[0], ("ROM 2", "", "", "bad"), ROMS[2]])


if __name__ == '__main__':
    shots = [("main", main_screen()), ("select", select()), ("confirm", confirm()), ("switching", switching()),
             ("repaired", repaired()), ("incomplete", refused())]
    ims = []
    for n, s in shots:
        im = Image.fromarray(s.im); im.save(os.path.join(HERE, "multiboot_%s.png" % n)); ims.append(im)
    ov = Image.new('RGB', (3*570 - 30, 2*1260 - 30), (40, 40, 40))
    for i, im in enumerate(ims): ov.paste(im.resize((540, 1230), Image.LANCZOS), (i % 3*570, i//3*1260))
    ov.save(os.path.join(HERE, "multiboot_overview.png"))
