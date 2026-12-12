# Preview of the planned storage split screens (multi-boot), 2026-12-12. Not built yet: for the user's OK first.
# Usage: .venv/bin/python -I design/multiboot_split_preview.py   -> design/split_*.png + split_overview.png
import os, sys
from PIL import Image
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import multiboot_preview as M
from multiboot_preview import L, W, page, section, item, log, bar, right, dialog
RED, BLUE = L.RED, L.BLUE
TOTAL = 244.3
COL = [L.BATT, BLUE, L.OK, L.SOON]          # main, ROM 2, ROM 3, empty


def segbar(s, y, parts):
    """storage bar: parts = [(GB, colour)]"""
    s.box(72, y, W - 144, 64, L.FRAME); x, full = 78, W - 156
    for i, (gb, c) in enumerate(parts):
        w = int(full*gb/TOTAL) if i < len(parts) - 1 else 78 + full - x
        s.fill(x, y + 6, w - 4, 52, c); x += w
    return y + 88


def legend(s, y, name, gb, c, note=""):
    s.fill(72, y + 4, 24, 24, c); s.text(116, y, name, 2, L.ITEM); s.text(380, y, note, 2, L.LABEL)
    right(s, y, gb, L.ITEM); return y + 48


def layout(split=True, sel=0):
    s = page("ROM STORAGE")
    y = section(s, 628, "LAYOUT", rule=False)
    if split:
        y = segbar(s, y, [(150, COL[0]), (47.15, COL[1]), (47.15, COL[3])])
        y = legend(s, y, "Main", "150 GB", COL[0], "data")
        y = legend(s, y, "ROM 2", "47.1 GB", COL[1], "system + data")
        y = legend(s, y, "Empty", "47.1 GB", COL[3], "room for another ROM")
    else:
        y = segbar(s, y, [(TOTAL, COL[0])])
        y = legend(s, y, "Main", "244.3 GB", COL[0], "data, not split yet")
    y = section(s, y + 34, "ACTIONS")
    rows = [("Split storage", "already split" if split else "make room for more ROMs", split),
            ("Add a ROM", "use the empty space" if split else "split first", not split),
            ("Delete a ROM", "erases that ROM only" if split else "none", not split), ("Back", "return", False)]
    for i, (n, d, g) in enumerate(rows): y = item(s, y, n, d, sel == i, g)
    return s


def choose(edit=False):
    s = page("SPLIT STORAGE", "VOL: change size   POWER: done" if edit else "VOL: navigate   POWER: change / select")
    y = section(s, 628, "NEW LAYOUT", rule=False)
    y = segbar(s, y, [(150, COL[0]), (47.15, COL[1]), (47.15, COL[2])])
    y = legend(s, y, "Main", "150 GB", COL[0], "data")
    y = legend(s, y, "ROM 2", "47.1 GB", COL[1], "10.4 system + 36.7 data")
    y = legend(s, y, "ROM 3", "47.1 GB", COL[2], "10.4 system + 36.7 data")
    y = section(s, y + 34, "SIZES")
    y = item(s, y, "Main's data", "<  150 GB  >" if edit else "150 GB", edit)
    y = item(s, y, "Extra ROMs", "2", False)
    y = item(s, y, "Leave empty", "0 GB", False)
    y = section(s, y + 34, "START")
    y = item(s, y, "Split now", "erases Main's data", not edit)
    y = item(s, y, "Back", "change nothing", False)
    s.text(72, y + 20, "Main's apps, photos and files will be erased.", 2, L.WARN)
    s.text(72, y + 68, "Back them up to a PC first.", 2, L.WARN)
    return s


def confirm():
    return dialog(choose(), "Erase Main's data?", ["All apps, photos and files on Main", "are erased. This can't be undone.",
                  "The Main ROM itself stays installed.", "VOL: choose   POWER: confirm"], yes="Erase", colour=RED)


def running():
    s = page("SPLITTING STORAGE", "Do not turn the phone off")
    y = section(s, 628, "PROGRESS", rule=False)
    s.text(72, y, "Writing the partition table", 2, L.ITEM); right(s, y, "step 3 of 5", L.ITEM); y += 54
    y = bar(s, y, 0.6, RED)
    log(s, y + 48, [(L.T_OK, "1. Old table saved to the SD card"), (L.T_OK, "2. New layout checked: no overlaps"),
                    (L.T_RUN, "3. Writing both tables, read back"), (L.T_INFO, "4. Clear Main's data"),
                    (L.T_INFO, "5. Restart")])
    return s


def delete():
    return dialog(layout(True, 2), "Delete ROM 2?", ["Erases ROM 2 and its data.", "Frees 47.1 GB. Main is not touched.",
                  "VOL: choose   POWER: confirm"], yes="Delete", colour=RED)


if __name__ == '__main__':
    shots = [("before", layout(False, 0)), ("size", choose(True)), ("ready", choose()), ("confirm", confirm()),
             ("running", running()), ("delete", delete())]
    ims = []
    for n, s in shots:
        im = Image.fromarray(s.im); im.save(os.path.join(HERE, "split_%s.png" % n)); ims.append(im)
    ov = Image.new('RGB', (3*570 - 30, 2*1260 - 30), (40, 40, 40))
    for i, im in enumerate(ims): ov.paste(im.resize((540, 1230), Image.LANCZOS), (i % 3*570, i//3*1260))
    ov.save(os.path.join(HERE, "split_overview.png"))
