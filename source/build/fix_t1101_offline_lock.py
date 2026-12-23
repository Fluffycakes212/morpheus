#!/usr/bin/env python3
# Morpheus T1101: block the second eFuse burner ("OFFLINE LOCK") in the gptfix image, as on the X678B and LH7n.
# Usage: fix_t1101_offline_lock.py <lk-t1101-2.1-gptfix.img> <out.img>
# 0x63f98 (called at 0xd0b0 every start) blows eFuse index 6 bit 0 when proinfo's tran_devctrl bit 2 is set and vbat > 3749 mV.
# 0x63fbc `tbz w8,#2,0x63ff0` -> `b 0x63ff0`: always the "not supported" path; the fuse is still read. cert2 is recomputed.
import sys, hashlib
LK_OFF, LK_SIZE = 0x200, 0xc7168
src = open(sys.argv[1], 'rb').read()
assert hashlib.sha256(src).hexdigest().startswith('d3e148a6'), "not lk-t1101-2.1-gptfix.img"
img = bytearray(src); at = LK_OFF + 0x63fbc
assert int.from_bytes(img[at:at+4], 'little') == 0x36000000 | 2 << 19 | ((0x63ff0 - 0x63fbc) >> 2) << 5 | 8, "unexpected instruction"
assert img[LK_OFF + 0xd0a8:LK_OFF + 0xd0ac].hex() == '1f2003d5', "TRAN Blowing is not blocked"
img[at:at+4] = (0x14000000 | (0x63ff0 - 0x63fbc) >> 2).to_bytes(4, 'little')
pad = (LK_SIZE + 15) // 16 * 16
img[0xc8033:0xc8053] = hashlib.sha256(bytes(img[LK_OFF:LK_OFF + pad])).digest()
open(sys.argv[2], 'wb').write(img); print(sys.argv[2], len(img), hashlib.sha256(img).hexdigest())
