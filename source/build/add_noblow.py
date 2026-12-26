#!/usr/bin/env python3
# v16: stop lk from ever burning the Disable_BROM_CMD eFuse.
# lk's boot path calls Transsion's "TRAN Blowing" routine 0x311a8 at 0xd0b8. It reads the tran_devctrl block
# in proinfo (offset 0x220000, magic 0x0d7a5525); if present with the "don't blow" bit clear and vbat >= 3.75 V
# it blows eFuse word 8 bit 0x100 (Disable_BROM_CMD, one-time, irreversible) via 0x3b430 -> 0x3b044.
# The routine only reads and logs (no globals); the next call 0x31280 still reads the fuse for
# androidboot.blow_disbrom. Patch: `bl 0x311a8` -> `nop`. 4 bytes, no cave space.
# Afterwards fusecheck.py looks for every other way to burn a fuse; the build stops when it finds one that the device file does not name.
# Usage: add_noblow.py <v15 or v15-font8> <out>
import sys, os, hashlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import device as D, fusecheck
SRC, DST = sys.argv[1], sys.argv[2]
OK_SRC = D.IN_NOBLOW
LK_OFF, LK_SIZE = D.LK_OFF, D.LK_SIZE
SITE = D.NOBLOW_SITE
BL_BLOW = (0x94000000 | (((D.EFUSE_BLOW - SITE) >> 2) & 0x3ffffff)).to_bytes(4, 'little')
NOP = (0xd503201f).to_bytes(4, 'little')

src = open(SRC, 'rb').read()
h = hashlib.sha256(src).hexdigest()
assert h[:8] in OK_SRC, "source is not v15 / v15-font8 / v15s-font8 (%s)" % h[:8]
img = bytearray(src)
lk = lambda a: LK_OFF + a
assert img[lk(SITE):lk(SITE)+4] == BL_BLOW, "%#x is not `bl %#x`" % (SITE, D.EFUSE_BLOW)
img[lk(SITE):lk(SITE)+4] = NOP
EXTRA = getattr(D, 'NOBLOW_EXTRA', [])     # other fuse-burn paths of this device: (site, old word, new word)
for a, old, new in EXTRA:
    assert img[lk(a):lk(a)+4] == old.to_bytes(4, 'little'), "%#x is not the expected instruction" % a
    img[lk(a):lk(a)+4] = new.to_bytes(4, 'little')

pos = D.fix_cert2(src, img)
diff = [i for i in range(len(src)) if src[i] != img[i]]
assert all(lk(SITE) <= i < lk(SITE)+4 or pos <= i < pos+32 or any(lk(a) <= i < lk(a)+4 for a, _, _ in EXTRA) for i in diff)
bad = fusecheck.check(img, D)               # is another way to a burner left? A blown fuse can never be undone
if bad: sys.exit('STOP, nothing written. Not blocked and not marked as checked (docs/PORTING.md "eFuses"):\n  ' + '\n  '.join(bad))
open(DST, 'wb').write(img)
print("noblow: %s + nop at %#x (%d bytes changed incl. cert2)" % (OK_SRC[h[:8]], SITE, len(diff)))
print("sha256", hashlib.sha256(img).hexdigest())
