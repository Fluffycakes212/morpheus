# Loads the device file: build/devices/<MORPHEUS_DEVICE>/device.py (default x6833b). Builders and tests do
#   import device as D      (after putting build/ on sys.path)
# and use D.<NAME>. Helpers for the assembly templates are here too.
import os, importlib.util
NAME = os.environ.get('MORPHEUS_DEVICE', 'x6833b')
DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'devices', NAME)
_spec = importlib.util.spec_from_file_location('morpheus_device_' + NAME, os.path.join(DIR, 'device.py'))
_m = importlib.util.module_from_spec(_spec); _spec.loader.exec_module(_m)
if getattr(_m, 'DRAFT', None): raise SystemExit('%s/device.py is a draft (%s): check it first, then take the DRAFT line out (docs/PORTING.md)' % (NAME, _m.DRAFT))
globals().update({k: v for k, v in vars(_m).items() if not k.startswith('_')})

def pg(a): return a & ~0xfff
def lo(a): return a & 0xfff

def mov64(reg, v):
    """movz + movk lines that load a 64-bit constant (zero halfwords above the first are skipped)"""
    out = [f"movz {reg}, #{v & 0xffff:#06x}"]
    for sh in (16, 32, 48):
        h = (v >> sh) & 0xffff
        if h: out.append(f"movk {reg}, #{h:#x}, lsl #{sh}")
    return "\n    ".join(out)

def fix_cert2(src, img):
    """Fenrir keeps cert2 = sha256(lk body padded to 16 B): recompute it. Returns its file position."""
    import hashlib
    pad = (LK_SIZE + 15) // 16 * 16
    old = hashlib.sha256(src[LK_OFF:LK_OFF + pad]).digest()
    assert src.count(old) == 1 and CERT2_MIN < src.index(old) < CERT2_MAX, "cert2 lk hash not found"
    pos = src.index(old)
    img[pos:pos + 32] = hashlib.sha256(bytes(img[LK_OFF:LK_OFF + pad])).digest()
    return pos
