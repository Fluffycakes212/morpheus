# Preview of the planned "External storage" screens (SD backup / restore), 2026-12-11. Not built yet: for the
# user's OK first. Uses the same drawing code and layout data as design/morpheus_preview.py (font8, x2 text).
# Usage: .venv/bin/python -I design/storage_preview.py   -> design/storage_*.png + storage_overview.png
import os, sys, types
from PIL import Image
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE); sys.path.insert(0, os.path.join(HERE, '..', 'build'))
import morpheus_layout as L0
import morpheus_preview as P

W = L0.W
CARD, SIZE, FREE = "SD32G", "29.1 GB", "28.5 GB"


def layout_with_storage(present):
    """morpheus_layout with "External storage" as the first EXPERIMENTAL item (grey "none" without a card)."""
    src = open(L0.__file__).read()
    src = src.replace('"Fastboot variables", "View last kernel log"', '"External storage", "Fastboot variables", "View last kernel log"')
    src = src.replace('"shut down",\n         "soon"', '"shut down",\n         %r, "soon"' % ("%s  %s" % (CARD, SIZE) if present else "none"))
    src = src.replace('SOON_MASK = 0x1E0', 'SOON_MASK = %s' % ('0x3C0' if present else '0x3E0'))
    m = types.ModuleType('morpheus_layout_storage'); m.__file__ = L0.__file__
    exec(compile(src, L0.__file__, 'exec'), m.__dict__)
    return m


def main_screen(present, sel):
    P.L = layout_with_storage(present)
    s = P.render(sel=sel, tmr='stop')
    P.L = L0
    return s


# ---- shared pieces of the storage screens ----
L = L0
RED, BLUE = L.RED, L.BLUE

def page(title, help_text="VOL: navigate   POWER: select"):
    s = P.S(); P.header(s, 3921, "a")
    s.dl(L.subtitle(title))
    s.text(72, L.FOOT_Y, help_text, 2, L.LABEL)
    return s

def section(s, y, name, rule=True):
    if rule: s.fill(60, y - 28, W - 120, 3, L.FRAME)
    s.text(72, y, name, 2, L.LABEL, 6)
    return y + 54

def kv(s, y, k, v, vc=None):
    s.text(72, y, k, 2, L.LABEL); s.text(300, y, v, 2, vc if vc is not None else L.ITEM)
    return y + 48

def item(s, y, name, desc, on=False, grey=False):
    if on: s.fill(60, y - 6, W - 120, 48, RED)
    c = L.WHITE if on else (L.SOON if grey else L.ITEM)
    s.text(72, y, name, 2, c); s.text(560, y, desc, 2, L.WHITE if on else (L.SOON if grey else L.LABEL))
    return y + 48

def check(s, y, name, size, detail, ticked, on=False, grey=False, note=None):
    """two-line row: [x] name ......... size / grey detail line"""
    if on: s.fill(60, y - 6, W - 120, 96, RED)
    fg = L.WHITE if on else (L.SOON if grey else L.ITEM)
    s.box(84, y + 2, 28, 28, fg)
    if ticked: s.fill(90, y + 8, 16, 16, fg)
    s.text(132, y, name, 2, fg)
    s.text(W - 72 - L.tw(size, 2), y, size, 2, fg)
    s.text(132, y + 46, detail, 2, L.WHITE if on else (L.SOON if grey else L.LABEL))
    if note: s.text(W - 72 - L.tw(note, 2), y + 46, note, 2, L.WHITE if on else L.WARN)
    return y + 108

def bar(s, y, frac, colour=BLUE):
    s.box(72, y, W - 144, 28, L.FRAME)
    s.fill(78, y + 6, int((W - 156)*frac), 16, colour)
    return y + 50

def log(s, y0, lines):
    y = section(s, y0, "LOG")
    for tag, msg, *c in lines:
        s.text(L.LOG_TAG_X, y, L.TAGS[tag], 2, L.OK + tag); s.text(L.LOG_MSG_X, y, msg, 2, c[0] if c else L.ITEM)
        y += 48

GROUPS = [("Boot images", "384 MB", "boot init_boot vendor_boot dtbo vbmeta logo"),
          ("System", "9.5 GB", "super + metadata"),
          ("Radio / IMEI", "176 MB", "nvram nvdata nvcfg protect1 protect2")]


def storage(backup=True, sel=0):
    s = page("EXTERNAL STORAGE")
    y = section(s, 628, "CARD", rule=False)
    y = kv(s, y, "Name", CARD)
    y = kv(s, y, "Size", SIZE + "  FAT32")
    y = kv(s, y, "Free", FREE)
    y = kv(s, y, "Backup", "10.1 GB, this phone" if backup else "none", None if backup else L.SOON)
    y = section(s, y + 34, "ACTIONS")
    y = item(s, y, "Back up", "copy partitions to the card", sel == 0)
    y = item(s, y, "Restore", "write a backup back" if backup else "no backup on the card", sel == 1, not backup)
    y = item(s, y, "Back", "return to the menu", sel == 2)
    log(s, y + 64, [(L.T_OK, "Card ready: %s, %s" % (CARD, SIZE)),
                    (L.T_INFO, "Backup found: 3 groups, 10.1 GB") if backup else (L.T_INFO, "No backup on the card yet")])
    return s


MB = 1 << 20
SLOTTED = [("boot", 64), ("init_boot", 8), ("vendor_boot", 64), ("dtbo", 8), ("vbmeta", 8), ("vbmeta_system", 8),
           ("vbmeta_vendor", 8), ("logo", 24)]
PARTS = ([("BOOT IMAGES", [(n + sfx, sz) for n, sz in SLOTTED for sfx in ("_a", "_b")]),
          ("SYSTEM", [("super", 9704), ("metadata", 32)]),
          ("RADIO / IMEI", [("nvram", 64), ("nvdata", 64), ("nvcfg", 32), ("protect1", 8), ("protect2", 8)])])

def size_txt(mb):
    return "%.1f GB" % (mb / 1024) if mb >= 1024 else "%d MB" % mb

def prow(s, y, name, mb, ticked, on=False, grey=False, note="", note_c=None):
    """one partition: [x] name ... note ... size (48 px row)"""
    if on: s.fill(60, y - 6, W - 120, 48, RED)
    fg = L.WHITE if on else (L.SOON if grey else L.ITEM)
    s.box(84, y + 2, 24, 24, fg)
    if ticked: s.fill(89, y + 7, 14, 14, fg)
    s.text(124, y, name, 2, fg)
    if note: s.text(470, y, note, 2, L.WHITE if on else (note_c if note_c is not None else L.LABEL))
    t = size_txt(mb); s.text(W - 72 - L.tw(t, 2), y, t, 2, fg)
    return y + 44

def psection(s, y, name, first=False):
    if not first: s.fill(60, y - 16, W - 120, 3, L.FRAME)
    s.text(72, y, name, 2, L.LABEL, 6)
    return y + 46

def backup_pick(sel=None, ticks=None):
    """every partition on its own line; ticks = set of names (default: all)"""
    s = page("BACKUP", "VOL: navigate   POWER: tick / select")
    allp = [n for _, ps in PARTS for n, _ in ps]
    ticks = set(allp) if ticks is None else ticks
    y = 628
    y = prow(s, y, "All partitions", sum(mb for _, ps in PARTS for _, mb in ps), len(ticks) == len(allp), sel == "all")
    for g, ps in PARTS:
        y = psection(s, y + 20, g)
        for n, mb in ps:
            y = prow(s, y, n, mb, n in ticks, sel == n)
    tot = sum(mb for _, ps in PARTS for n, mb in ps if n in ticks)
    y = psection(s, y + 20, "START")
    y = item(s, y, "Start backup", "%s, about %d min" % (size_txt(tot), max(1, round(tot / 10 / 60))), sel == "start")
    y = item(s, y, "Back", "return", sel == "back")
    s.text(72, y + 10, "Needs %s . %s free . battery 58%%" % (size_txt(tot), FREE), 2, L.LABEL)
    return s


def backup_run(done=False):
    s = page("BACKING UP", "Do not remove the card")
    y = section(s, 628, "PROGRESS", rule=False)
    if done:
        s.text(72, y, "Backup complete", 2, L.OK); y += 54
        y = bar(s, y, 1.0, L.BATT)
        s.text(72, y, "10.1 GB in 16 min 52 s . 10.0 MB/s", 2, L.LABEL); y += 64
    else:
        s.text(72, y, "super", 2, L.ITEM); s.text(W - 72 - L.tw("4.21 / 9.48 GB", 2), y, "4.21 / 9.48 GB", 2, L.ITEM); y += 54
        y = bar(s, y, 4.21/9.48)
        s.text(72, y, "Total", 2, L.ITEM); s.text(W - 72 - L.tw("4.77 / 10.1 GB", 2), y, "4.77 / 10.1 GB", 2, L.ITEM); y += 54
        y = bar(s, y, 4.77/10.1)
        s.text(72, y, "9.8 MB/s . about 9 min left", 2, L.LABEL); y += 64
    lines = [(L.T_OK, "Boot images: 20 partitions, 384 MB"),
             (L.T_OK, "Radio / IMEI: 5 partitions, 176 MB"),
             (L.T_OK, "metadata: 32 MB")]
    if done:
        lines += [(L.T_OK, "super: 9.48 GB"), (L.T_OK, "Checksums + list written (MORPHBK1)"),
                  (L.T_INFO, "POWER: back to the menu")]
    else:
        lines += [(L.T_RUN, "super: 4.21 / 9.48 GB")]
    log(s, y + 34, lines)
    return s


def restore_pick(other_phone=False, sel=None, ticks=("boot_a", "boot_b")):
    """only what the backup holds; super ticks metadata + vbmeta*; radio = this phone only"""
    s = page("RESTORE", "VOL: navigate   POWER: tick / select")
    ticks = set(ticks)
    if "super" in ticks: ticks |= {"metadata"} | {n + x for n in ("vbmeta", "vbmeta_system", "vbmeta_vendor") for x in ("_a", "_b")}
    s.text(72, 628, "Backup: " + ("ANOTHER PHONE" if other_phone else "this phone (serial matches)"), 2,
           L.WARN if other_phone else L.ITEM)
    y = 628 + 44
    for g, ps in PARTS:
        y = psection(s, y + 20, g)
        for n, mb in ps:
            note, nc, grey = "", None, False
            forced = "super" in ticks and (n == "metadata" or n.startswith("vbmeta"))
            if forced: note = "needed by super"
            if n == "super": note = "+ metadata + vbmeta"
            if g.startswith("RADIO"):
                if other_phone: note, grey = "locked: other phone", True
                else: note, nc = "this phone only", L.WARN
            y = prow(s, y, n, mb, n in ticks and not grey, sel == n, grey, note, nc)
    tot = sum(mb for _, ps in PARTS for n, mb in ps if n in ticks)
    y = psection(s, y + 20, "START")
    y = item(s, y, "Start restore", "%s, about %d min" % (size_txt(tot), max(1, round(tot / 8 / 60))), sel == "start")
    y = item(s, y, "Back", "return", sel == "back")
    return s


def confirm(s, title, lines):
    x, y, w, h = 120, 1180, W - 240, 120 + 48*len(lines) + 110
    s.fill(x, y, w, h, L.BG); s.box(x, y, w, h, RED); s.box(x + 4, y + 4, w - 8, h - 8, RED)
    s.text((W - L.tw(title, 2))//2, y + 40, title, 2, L.WHITE)
    yy = y + 104
    for t in lines:
        s.text((W - L.tw(t, 2))//2, yy, t, 2, L.ITEM); yy += 48
    bw = 220; gap = 80; bx = (W - 2*bw - gap)//2
    s.fill(bx, yy + 20, bw, 52, BLUE)
    s.text(bx + (bw - L.tw("No", 2))//2, yy + 30, "No", 2, L.WHITE)
    s.box(bx + bw + gap, yy + 20, bw, 52, L.FRAME)
    s.text(bx + bw + gap + (bw - L.tw("Yes", 2))//2, yy + 30, "Yes", 2, L.ITEM)
    return s


def restore_confirm():
    s = restore_pick(sel="start", ticks=("boot_a", "boot_b", "nvram", "nvdata"))
    return confirm(s, "Restore Radio / IMEI?", ["Writes the IMEI and radio data.", "Only for this phone.",
                                                "VOL: choose   POWER: confirm"])


def restore_run():
    s = page("RESTORING", "Do not remove the card")
    y = section(s, 628, "PROGRESS", rule=False)
    s.text(72, y, "Step 2 of 3: writing", 2, L.ITEM); y += 54
    s.text(72, y, "vendor_boot_b", 2, L.ITEM); s.text(W - 72 - L.tw("40 / 64 MB", 2), y, "40 / 64 MB", 2, L.ITEM); y += 54
    y = bar(s, y, 40/64, RED)
    s.text(72, y, "Total", 2, L.ITEM); s.text(W - 72 - L.tw("232 / 384 MB", 2), y, "232 / 384 MB", 2, L.ITEM); y += 54
    y = bar(s, y, 232/384, RED)
    log(s, y + 48, [(L.T_OK, "1. Checked the backup: checksums OK"),
                    (L.T_OK, "boot_a  boot_b  init_boot_a  init_boot_b"),
                    (L.T_OK, "vendor_boot_a"),
                    (L.T_RUN, "2. Writing vendor_boot_b"),
                    (L.T_INFO, "3. Then read back and compare")])
    return s


if __name__ == '__main__':
    shots = [("storage_main_card.png", main_screen(True, 5)), ("storage_main_nocard.png", main_screen(False, 0)),
             ("storage_menu.png", storage(True, 0)), ("storage_backup_pick.png", backup_pick(sel="vendor_boot_b", ticks={"boot_a", "boot_b", "vendor_boot_a", "vendor_boot_b", "dtbo_a", "nvram", "nvdata", "nvcfg", "protect1", "protect2"})),
             ("storage_backup_run.png", backup_run()), ("storage_backup_done.png", backup_run(True)),
             ("storage_restore_pick.png", restore_pick(sel="super", ticks=("boot_a", "super"))), ("storage_restore_confirm.png", restore_confirm()),
             ("storage_restore_run.png", restore_run()), ("storage_restore_other.png", restore_pick(True, sel="boot_b"))]
    names = []
    for n, s in shots:
        Image.fromarray(s.im).save(os.path.join(HERE, n)); names.append(n)
    ims = [Image.open(os.path.join(HERE, n)) for n in names]
    cols = 5
    ov = Image.new('RGB', (cols*450 - 30, 2*(1025 + 30) - 30), (40, 40, 40))
    for i, im in enumerate(ims):
        ov.paste(im.resize((420, 957), Image.LANCZOS), ((i % cols)*450, (i // cols)*(1025 + 30)))
    ov.save(os.path.join(HERE, 'storage_overview.png'))
    print(names)
