#!/usr/bin/env python3
# v16: stop lk from ever burning the Disable_BROM_CMD eFuse
import sys, hashlib
SRC, DST = sys.argv[1], sys.argv[2]
OK_SRC = {"1fc20679": "v15", "a82c2c4a": "v15-font8", "77602eb6": "v15s-font8"}
LK_OFF, LK_SIZE = 0x200, 0xe0ec8
SITE = 0xd0b8
BL_BLOW = (0x94000000 | (((0x311a8 - SITE) >> 2) & 0x3ffffff)).to_bytes(4, 'little')
NOP = (0xd503201f).to_bytes(4, 'little')

src = open(SRC, 'rb').read()
h = hashlib.sha256(src).hexdigest()
assert h[:8] in OK_SRC, "source is not v15 / v15-font8 / v15s-font8 (%s)" % h[:8]
img = bytearray(src)
lk = lambda a: LK_OFF + a
assert img[lk(SITE):lk(SITE)+4] == BL_BLOW, "0xd0b8 is not `bl 0x311a8`"
img[lk(SITE):lk(SITE)+4] = NOP

LK_PAD = (LK_SIZE + 15)//16*16
old_h = hashlib.sha256(src[LK_OFF:LK_OFF+LK_PAD]).digest()
assert src.count(old_h) == 1 and 0xe10d0 < src.index(old_h) < 0xe1fd0
pos = src.index(old_h)
img[pos:pos+32] = hashlib.sha256(bytes(img[LK_OFF:LK_OFF+LK_PAD])).digest()
diff = [i for i in range(len(src)) if src[i] != img[i]]
assert all(lk(SITE) <= i < lk(SITE)+4 or pos <= i < pos+32 for i in diff)
open(DST, 'wb').write(img)
print("noblow: %s + nop at %#x (%d bytes changed incl. cert2)" % (OK_SRC[h[:8]], SITE, len(diff)))
print("sha256", hashlib.sha256(img).hexdigest())
