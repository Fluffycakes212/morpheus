# Preview: several backups on the card (MORPHEUS/BACKUP01, BACKUP02, ...), 2026-12-11. For the user's OK first.
# Builds on design/storage_preview.py (same drawing code, font8, x2 text).
# Usage: .venv/bin/python -I design/storage_multi_preview.py   -> design/multi_*.png + multi_overview.png
import os, sys
from PIL import Image
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import storage_preview as SP
from storage_preview import L, W, page, section, kv, item, log, prow, psection, size_txt, confirm, PARTS

CARD, SIZE, FREE = "SD32G", "29.1 GB", "18.6 GB"
# (number, partitions, MB, from this phone, note)
BACKUPS = [(3, 12, 4300, True), (2, 28, 10342, True), (1, 5, 112, True)]
BACKUPS_OTHER = [(3, 12, 4300, True), (2, 28, 10342, False), (1, 5, 112, True)]


def card_screen(sel=1):
    s = page("SD CARD")
    y = section(s, 628, "CARD", rule=False)
    y = kv(s, y, "Name", CARD)
    y = kv(s, y, "Size", SIZE + "  FAT32")
    y = kv(s, y, "Free", FREE + " (64%)")
    y = kv(s, y, "Backups", "3 backups, 14.4 GB")
    y = section(s, y + 34, "ACTIONS")
    y = item(s, y, "Back up", "make a new backup", sel == 0)
    y = item(s, y, "Restore", "choose a backup", sel == 1)
    y = item(s, y, "Delete a backup", "free space on the card", sel == 2)
    y = item(s, y, "Back", "return", sel == 3)
    log(s, y + 64, [(L.T_OK, "Card ready: %s, %s" % (CARD, SIZE)),
                    (L.T_INFO, "3 backups in MORPHEUS/, newest: 03")])
    return s


def backup_list(title, sel, rows=BACKUPS, help_text="VOL: navigate   POWER: select", red=False):
    """one two-line row per backup, newest first, then Back"""
    s = page(title, help_text)
    y = section(s, 628, "CHOOSE A BACKUP", rule=False)
    for i, (n, parts, mb, mine) in enumerate(rows):
        on = sel == i
        if on: s.fill(60, y - 6, W - 120, 96, L.RED)
        fg = L.WHITE if on else L.ITEM
        s.text(72, y, "Backup %02d" % n, 2, fg)
        t = size_txt(mb); s.text(W - 72 - L.tw(t, 2), y, t, 2, fg)
        d = "%d partitions" % parts + (" . newest" if i == 0 else "")
        s.text(72, y + 46, d, 2, L.WHITE if on else L.LABEL)
        o = "this phone" if mine else "ANOTHER PHONE"
        s.text(W - 72 - L.tw(o, 2), y + 46, o, 2, L.WHITE if on else (L.LABEL if mine else L.WARN))
        y += 108
    s.fill(60, y - 16, W - 120, 3, L.FRAME); y += 20
    y = item(s, y, "Back", "return", sel == len(rows))
    return s


def restore_pick_multi(n=2):
    s = SP.restore_pick(sel="start", ticks=("boot_a", "boot_b", "dtbo_a"))
    s.fill(60, 620, W - 120, 44, L.BG)
    s.text(72, 628, "Backup %02d: this phone (serial matches)" % n, 2, L.ITEM)
    return s


def backup_pick_multi(ticks, sel, full=False):
    s = page("BACKUP", "VOL: navigate   POWER: tick / select")
    allp = [n for _, ps in PARTS for n, _ in ps]
    y = 628
    y = prow(s, y, "All partitions", sum(mb for _, ps in PARTS for _, mb in ps), len(ticks) == len(allp), sel == "all")
    for g, ps in PARTS:
        y = psection(s, y + 20, g)
        for n, mb in ps:
            y = prow(s, y, n, mb, n in ticks, sel == n)
    tot = sum(mb for _, ps in PARTS for n, mb in ps if n in ticks)
    y = psection(s, y + 20, "START")
    if full:
        y = item(s, y, "Start backup", "not enough space", sel == "start", grey=True)
    else:
        y = item(s, y, "Start backup", "%s, about %d min" % (size_txt(tot), max(1, round(tot / 4 / 60))), sel == "start")
    y = item(s, y, "Back", "return", sel == "back")
    if full:
        s.text(72, y + 10, "Needs %s, %s free on the card" % (size_txt(tot), "2.1 GB"), 2, L.WARN)
        s.text(72, y + 58, "Delete an old backup first", 2, L.WARN)
    else:
        s.text(72, y + 10, "New backup 04 . needs %s . %s free" % (size_txt(tot), FREE), 2, L.LABEL)
        s.text(72, y + 58, "battery 58%", 2, L.LABEL)
    return s


def device_list(sel=0):
    """External storage: list of devices (mirrors storage.c storage_open)"""
    s = page("EXTERNAL STORAGE")
    y = section(s, 628, "DEVICES", rule=False)
    on = sel == 0
    s.fill(60, y - 6, W - 120, 140, L.RED if on else L.BG)
    fg = L.WHITE if on else L.ITEM
    s.text(72, y, "SD card", 2, fg)
    t = "%s  %s" % (CARD, SIZE); s.text(W - 72 - L.tw(t, 2), y, t, 2, fg)
    s.text(72, y + 46, "%s free . 64%% available" % FREE, 2, L.WHITE if on else L.LABEL)
    s.box(72, y + 92, W - 144, 24, fg); s.fill(76, y + 96, (W - 152) * 36 // 100, 16, L.WHITE if on else L.BLUE)
    y += 152
    s.text(72, y, "USB drive", 2, L.SOON); t = "not supported"; s.text(W - 72 - L.tw(t, 2), y, t, 2, L.SOON)
    s.text(72, y + 46, "lk has no USB host (OTG) driver", 2, L.SOON)
    y += 120
    s.fill(60, y - 28, W - 120, 3, L.FRAME)
    item(s, y, "Refresh", "look again", sel == 1); item(s, y + 48, "Back", "return to the menu", sel == 2)
    return s


def delete_confirm():
    s = backup_list("DELETE A BACKUP", 2)
    return confirm(s, "Delete backup 01?", ["5 partitions, 112 MB.", "Frees 112 MB. Can't be undone.",
                                            "VOL: choose   POWER: confirm"])


if __name__ == '__main__':
    small = {"boot_a", "boot_b", "dtbo_a", "dtbo_b", "vbmeta_a", "vbmeta_b"}
    shots = [("multi_devices.png", device_list(0)), ("multi_card.png", card_screen(1)),
             ("multi_restore_list.png", backup_list("RESTORE", 1)),
             ("multi_restore_other.png", backup_list("RESTORE", 1, BACKUPS_OTHER)),
             ("multi_restore_pick.png", restore_pick_multi(2)),
             ("multi_backup_pick.png", backup_pick_multi(small, "start")),
             ("multi_backup_full.png", backup_pick_multi(small | {"super"}, "back", full=True)),
             ("multi_delete_list.png", backup_list("DELETE A BACKUP", 2)),
             ("multi_delete_confirm.png", delete_confirm())]
    names = []
    for n, s in shots:
        Image.fromarray(s.im).save(os.path.join(HERE, n)); names.append(n)
    cols = 5
    ov = Image.new('RGB', (cols*450 - 30, 2*(957 + 30) - 30), (40, 40, 40))
    for i, n in enumerate(names):
        ov.paste(Image.open(os.path.join(HERE, n)).resize((420, 957), Image.LANCZOS), ((i % cols)*450, (i // cols)*(957 + 30)))
    ov.save(os.path.join(HERE, 'multi_overview.png'))
    print(names)
