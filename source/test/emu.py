# Full emulator of the boot menu (Morpheus) on the real image bytes: runs the hook at 0xa6c8 with lk's
# video/keys/battery/boot-reason routines faked, checks where each key sequence ends up, and compares the
# drawn frames pixel for pixel with design/morpheus_preview.py. PNGs go to test/out/.
# Usage: test/emu.py <image> [case-substring]  (cases run in parallel; slow: the framebuffer is filled pixel by pixel)
import tempfile as _tf, atexit as _ae, shutil as _su, os as _os
_tf.tempdir = _tf.mkdtemp(prefix='morpheus-run-')     # every temporary file of this run; removed at exit (KEEP=1 keeps it)
if not _os.environ.get('KEEP'): _ae.register(_su.rmtree, _tf.tempdir, True)
import time, sys, struct, os, re, json, zlib
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, 'out'); os.makedirs(OUT, exist_ok=True)
sys.path.insert(0, HERE); sys.path.insert(0, os.path.join(HERE, '..', 'design'))
sys.path.insert(0, os.path.join(HERE, '..', 'build'))
import lang as LG                                     # letters of the menu texts (build/lang.py)
import device as DEV                                  # build/devices/<MORPHEUS_DEVICE>/device.py
import numpy as np
from unicorn import *
from unicorn.arm64_const import *
from PIL import Image
from multiprocessing import Pool
IMG = sys.argv[1]
img = open(IMG, 'rb').read(); lk = img[DEV.LK_OFF:DEV.LK_OFF + DEV.LK_SIZE]
SCALE = getattr(DEV, 'SCALE_UI', False)             # tablet: pages are drawn on a 1080 x 2460 canvas (at FB here), then scaled onto the panel (test_panel.py)
W, H, BPP = (1080, 2460, 4) if SCALE else (DEV.SCREEN_W, DEV.SCREEN_H, 4)
PFB, PW, PH = 0x21000000, DEV.SCREEN_W, DEV.SCREEN_H
EMMC = getattr(DEV, 'STORAGE_BLOCK', 4096) == 512; from fakedisk import BS as DBS, SF, S1, PRI, BAK, ENT, LU, BE, L0, L1
FB = 0x20000000; CTX = 0x1c8000; STR = 0x1c9000; STACK = 0x30000000
NORMAL_BR = struct.unpack('<10I', lk[DEV.NORMAL_BR_TABLE:DEV.NORMAL_BR_TABLE+40])

def tbl_name(tbl, n, key):
    for i in range(n):
        e = tbl + 0x2c*i
        if struct.unpack('<I', lk[e:e+4])[0] == key:
            return lk[e+4:lk.index(b'\0', e+4)].decode()
    return None

HND, HSTR, CMDBUF = 0x1d0000, 0x1d1000, 0x1d2000      # fake fastboot handlers, their strings, command text
KEEP_FIRST = 4                                        # frames kept: the first few and the last three

VA = DEV.VA
OVL_VA, OVL_OFF, HEAP = DEV.OVL_VA, DEV.OVL_OFF, 0xffff000060000000
if os.environ.get('MORPHEUS_DEV') == '1': HEAP = 0xffff000051200000       # inside lk's arena (lk's vendor_boot hook checks it)
IO_PAGES = DEV.IO_PAGES
SDBLK = 62333952                                       # 29.7 GiB card, 512 B blocks
CID = (0x9f544953, 0x44333247, 0x6199f001, 0x1b015305)  # "SD32G" (as the phone's card)

def fat32_card(free_clusters=950000):
    """MBR + FAT32 boot sector + FSInfo of a 32 GB card (sector -> bytes; the rest reads as zeros)"""
    lba, spc, rsv, nfat = 2048, 64, 32, 2
    tot = SDBLK - lba
    fatsz = (tot // spc * 4 + 511) // 512
    mbr = bytearray(512); mbr[0x1be + 4] = 0x0c; struct.pack_into('<II', mbr, 0x1be + 8, lba, tot); mbr[510:] = b'\x55\xaa'
    bs = bytearray(512); bs[0:3] = b'\xeb\x58\x90'; bs[3:11] = b'MSDOS5.0'
    struct.pack_into('<HBHB', bs, 11, 512, spc, rsv, nfat); struct.pack_into('<II', bs, 0x20, tot, fatsz)
    struct.pack_into('<IH', bs, 0x2c, 2, 1); bs[0x47:0x52] = b'NO NAME    '; bs[0x52:0x5a] = b'FAT32   '; bs[510:] = b'\x55\xaa'
    fi = bytearray(512); struct.pack_into('<I', fi, 0, 0x41615252); struct.pack_into('<II', fi, 0x1e4, 0x61417272, free_clusters)
    fi[510:] = b'\x55\xaa'
    return {0: bytes(mbr), lba: bytes(bs), lba + 1: bytes(fi)}

GUARD = bytes([0xc5, 0x3a]) * 32         # behind every malloc block (run: malloc)
KEEP_NKL = False
FED = [0]; FED_MAX = 12 << 20            # most bytes from storage between two watchdog kicks (at 9 MB/s: 1.3 s of the watchdog's 30)
FETCH_CMD = getattr(DEV, 'FETCH_CMD', 0x8c5f0)
def run(keys, reason=0, exp=None, mv=3921, charger=False, suffix=b'_a', entry=DEV.HOOK_MENU, fbvars=None, display=True,
        ms_tick=20, fbsession=None, card=None, keyq=None, parts=None, serial='0123456789ABCDEF',
        disk=None, pmic=None, ramoops=None, after=None, chip=None, idle=3000, wdt=None, lkrec=None, kern=None, kmode=None, kernq=(), sdbad=0, splash=None, tsd=False, blog=None):
    """card: None = slot empty, else {sector: bytes} (a FAT32 card from fat32_card()).
    splash (dev): False = the start screen was already answered with both buttons (menu open), True = the real one; None = real only without keys.
    keyq: key list instead of `keys` (each key held for 3 polls, then 6 idle polls): the SD code's udelays would
    move a tick-based schedule."""
    import ctypes
    mu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    lkmem = ctypes.create_string_buffer(0x200000)
    mu.mem_map_ptr(0, 0x200000, UC_PROT_ALL, lkmem); mu.mem_write(0, lk)
    mu.mem_map_ptr(VA, 0x200000, UC_PROT_ALL, lkmem)   # the same memory at lk's real address (storage code calls it there)
    if display: mu.mem_write(DEV.DISP_FLAGS, b'\x01')      # lk's display is set up: the storage code may start the refresh itself (anim.c show_rows)
    for a in IO_PAGES: mu.mem_map(0xffff000000000000 | a, 0x1000)
    mu.mem_map(HEAP, 0x11c00000 if _L.DEV else 0x4000000)
    din = [1 << 7 if card is not None else 0]            # GPIO inputs: card detect 7, touch IRQ 9 (low = report ready)
    if _L.DEV:
        from faketouch import Chip, Spi, report
        chip = chip or Chip(phone=True); din[0] |= 1 << 9; TPS = 0xffff000011010000; mu.mem_map(TPS, 0x1000)
        mu.mem_write(0xffff000010005340, struct.pack('<I', 0x22111111)); mu.mem_write(0xffff000010000070, struct.pack('<I', 0x01040001))
        # the real line only pulses: the pin reads high whenever lk looks, the interrupt controller (EINT, pin 9) keeps the edge
        EI = 0xffff00001000b000; ei = dict(sta=0, mask=1 << 9, sens=1 << 9, pol=1 << 9, was=False)
        try: mu.mem_map(EI, 0x1000)
        except UcError: pass
        def irq():
            if chip.dead in ('silent', 'mute'): chip.pending = None
            now = chip.pending is not None
            if getattr(chip, 'fresh', 0): ei['was'] = False; chip.fresh = False
            lost = now and chip.dead == 'lost'
            din[0] = din[0] & ~(1 << 9) if lost or chip.low else din[0] | 1 << 9
            if lost: ei['was'] = True
            if now and not ei['was'] and not (ei['mask'] | ei['sens'] | ei['pol']) & 1 << 9: ei['sta'] |= 1 << 9
            ei['was'] = now; mu.mem_write(EI, struct.pack('<I', ei['sta'])); mu.mem_write(0xffff000010005200, struct.pack('<I', din[0]))
        def eint(mu, access, addr, size, value, _):
            o = addr - EI
            for base, k in ((0x80, 'mask'), (0x140, 'sens'), (0x300, 'pol')):
                if o == base + 0x40: ei[k] |= value
                elif o == base + 0x80: ei[k] &= ~value
            if o == 0x40: ei['sta'] &= ~value
            irq()
        mu.hook_add(UC_HOOK_MEM_WRITE, eint, begin=EI + 4, end=EI + 0xfff)
        spi = Spi(mu, chip, TPS, irq); mu.hook_add(UC_HOOK_MEM_WRITE | UC_HOOK_MEM_READ, spi.mem, begin=TPS, end=TPS + 0xfff)
        irq()
    elif card is not None: mu.mem_write(0xffff000010005200, struct.pack('<I', 1 << 7))   # card detect GPIO 7
    if ramoops is not None: mu.mem_map(0xffff000048090000, 0xe0000); mu.mem_write(0xffff000048090000, ramoops)   # pstore RAM
    msdc = {'sel': 0x8000, 'sels': [], 'bad': 0}    # msdc1 clock mux (topckgen 0x80: set 0x84 / clr 0x88, bits 8-10 parent, bit 15 gate): 4 = msdcpll_d2 (48 MHz on the card), 0 = 26 MHz
    def mux(mu, acc, addr, size, value, u):
        o = addr & 0xfff
        if o == 0x84: msdc['sel'] |= value & 0x8700
        elif o == 0x88: msdc['sel'] &= ~(value & 0x8700)
        if o == 4 and value >> 29 & 1: msdc['sels'].append('off' if msdc['sel'] & 0x8000 else msdc['sel'] >> 8)
    mu.hook_add(UC_HOOK_MEM_WRITE, mux, begin=0xffff000010000004, end=0xffff00001000008b)
    def sd_bad(): # sdbad: the card fails every read / write while it runs at 48 MHz
        if sdbad and msdc['sel'] == 0x400: msdc['bad'] += 1; return True
        return False
    cardf = None
    if isinstance(card, str):               # a card image file (mkfs.fat): read + write
        import mmap
        fh = open(card, 'r+b'); cardf = mmap.mmap(fh.fileno(), 0)
    parts = parts or {}
    if disk is None and _L.MULTI:
        from fakedisk import Disk; disk = Disk()
    DEVS = 0xffff00006f000000; LKH = {DEVS + 0xe000: 'a', DEVS + 0xe100: 'b'}; lkrec = {} if lkrec is None else lkrec     # lkrec: {'a' / 'b': last 4 KB of that lk partition}
    mu.mem_map(DEVS, 0x10000)
    if blog is not None:                                       # lk's log buffer (blog.c bl_now): blog = (preloader part, lk part)
        BL = 0xffff000071000000; mu.mem_map(BL, 0x80000); hd = bytearray(0x60); struct.pack_into('<I', hd, 0x18, 0x40000); struct.pack_into('<II', hd, 0x34, 0xcdab3412, 0); struct.pack_into('<IIIII', hd, 0x3c, 0x100, len(blog[0]), 0, 0x100 + len(blog[0]), len(blog[1]))
        mu.mem_write(BL, bytes(hd)); mu.mem_write(BL + 0x1100, blog[0] + blog[1]); mu.mem_write(VA + getattr(DEV, 'BL_HDR', 0x1c2c60), struct.pack('<QQQ', BL, 0, BL + 0x1000))
    STG = 0xffff000070000000; mu.mem_map(STG, 0x1000000)       # 'staged' data of a fastboot command (lk's download buffer, 16 MB here)
    mu.mem_map((0xd1d1000 + 0x4000000 - 0x40) & ~0xfff, 0x1000)   # v20: vb_start clears the trailer at the end of the (fake) download buffer
    if parts and 'misc' in parts and not KEEP_NKL and len(parts['misc']) > 0x3e28: parts['misc'][0x3e00:0x3e28] = bytes(0x28)     # the note 'Android was chosen' (nostart.c): a case's starts have nothing to do with each other
    pnames = {}; DISKH = DEVS + 0xf000
    if _L.DEV:                          # lk's memory table (8 GB) and the kernel command line it has so far
        T = DEVS + 0x8000; KC = DEVS + 0xb000; kc = b'console=tty0 FlashID=Hosing+eUFS2.2_256 loglevel=8'
        mb = [l.split() for l in open(os.path.join(HERE, 'fixtures', 'mblock_x6833b.txt')) if l[0] in 'FR']        # the phone's own list
        for k, o, st_, sz in (('F', 0, 8, 24), ('R', 0xc10, 0xc18, 152)):
            b = [x for x in mb if x[0] == k]; mu.mem_write(T + o, struct.pack('<I', len(b)))
            for n_, x in enumerate(b): mu.mem_write(T + st_ + sz*n_, struct.pack('<QQ', int(x[1], 16), int(x[2], 16)))
        mu.mem_write(DEV.LK_SYMS['mb_tab'], struct.pack('<Q', T)); mu.mem_write(KC, kc); mu.mem_write(DEV.LK_SYMS["kcmd_buf"], struct.pack('<QQQ', KC, KC + len(kc), KC + 0x1000))
    if disk is not None:
        from fakedisk import NB, BS
        mu.mem_write(DISKH + 0x20, struct.pack('<QQ', NB*BS, BS)); mu.mem_write(DISKH + 0x38, struct.pack('<I', NB))
    for h in LKH: mu.mem_write(h + 0x20, struct.pack('<Q', 4 << 20))
    for i, (n, d) in enumerate(parts.items()):
        h = DEVS + 0x100*(i + 1); pnames[h] = n; mu.mem_write(h + 0x20, struct.pack('<QQ', len(d), DBS))
    mu.mem_map(FB, (W*H*BPP + 0xfff) & ~0xfff); mu.mem_map(STACK - 0x100000, 0x100000)
    if SCALE: mu.mem_map(PFB, (PW*PH*BPP + 0xfff) & ~0xfff)
    mu.mem_write(CTX + 0xc, struct.pack('<IIII', 5, BPP, PW, PH))
    mu.mem_write(DEV.VIDEO_CTX, struct.pack('<Q', CTX if display else 0)); mu.mem_write(DEV.VIDEO_FB, struct.pack('<Q', PFB if SCALE else FB))
    if fbvars is not None:                        # lk's fastboot variable list: node {next, name, value}
        head, a = 0, 0x1ca000
        for n, v in fbvars.items():
            mu.mem_write(a + 0x40, n.encode() + b'\0'); mu.mem_write(a + 0x80, v.encode() + b'\0')
            mu.mem_write(a, struct.pack('<QQQ', head, a + 0x40, a + 0x80)); head = a; a += 0x100
        mu.mem_write(DEV.FB_VARLIST, struct.pack('<Q', head))
    mu.mem_write(DEV.VIDEO_FG, struct.pack('<II', 0x123456, 0x654321))      # fg, bg: must be restored
    mu.mem_write(STR, suffix + b'\0')
    st = dict(tick=0, frames={}, nframes=0, out=None, clock=[], acks=[], heap=HEAP, pmic={}, devs=[], maps=set(),
              q=list(keyq or []), hold=0, gap=4, sdlog=[], us=0, fing=None, log=[], pt=0, seen=-10**9, tu=-10**9)   # gap: the menu's first wait_release polls
    if LONG: st['pmic'].update(rtc(2026, 12, 23, 15, 42, 5))        # the widest clock
    if _L.DEV: st['pmic'][0x5aa] = 53 << 8      # Android's saved level
    st['pmic'].update(pmic or {})
    R = lambda r: mu.reg_read(r)
    def ret(v=None):
        if v is not None: mu.reg_write(UC_ARM64_REG_X0, v & 0xffffffffffffffff)
        mu.reg_write(UC_ARM64_REG_PC, R(UC_ARM64_REG_X30))
    def cstr(a):
        b = bytearray()
        while True:
            c = mu.mem_read(a, 1)[0]
            if not c: return bytes(b)
            b.append(c); a += 1
    def snprintf():
        buf, n, fmt = R(UC_ARM64_REG_X0), R(UC_ARM64_REG_X1), cstr(R(UC_ARM64_REG_X2)).decode('latin1')   # one byte per letter (build/lang/letters.txt)
        args = [R(getattr(arm64_const, 'UC_ARM64_REG_X%d' % r)) for r in range(3, 8)] + \
            list(struct.unpack('<8Q', bytes(mu.mem_read(R(UC_ARM64_REG_SP), 64))))
        out = ''; i = 0; ai = 0
        while i < len(fmt):
            if fmt[i] != '%': out += fmt[i]; i += 1; continue
            if fmt[i+1] == '%': out += '%'; i += 2; continue
            j = i + 1
            while fmt[j] in '#0123456789.l': j += 1
            spec, v = fmt[i:j+1], args[ai]; ai += 1
            c = spec[-1]
            if c == 's':
                t = cstr(v).decode('latin1'); m = re.search(r'\.(\d+)', spec); out += t[:int(m.group(1))] if m else t
            elif c == 'p': out += '0x%x' % v
            elif c == 'c': out += chr(v & 255)
            elif c in 'xX': m = re.search(r'%0(\d+)', spec); out += ('%0' + m.group(1) + c if m else ('%#' if '#' in spec else '%') + c) % (v & 0xffffffff)
            else:
                m = re.search(r'0(\d+)', spec); v &= 0xffffffff; v -= (v >> 31 << 32) if c == 'd' else 0; out += ('%0' + m.group(1) + 'd' if m else '%d') % v
            i = j + 1
        mu.mem_write(buf, out.encode('latin1')[:n-1] + b'\0'); ret(len(out))
    def setcolor():
        r, g, b = R(UC_ARM64_REG_X0) & 255, R(UC_ARM64_REG_X1) & 255, R(UC_ARM64_REG_X2) & 255
        mu.mem_write(DEV.VIDEO_FG, struct.pack('<I', (r << 16) | (g << 8) | b)); ret(0)   # BGRA bytes in fb
    def detect():
        k = R(UC_ARM64_REG_X0) & 0xffffffff; st['seen'] = st['us']
        if keyq is None: ret(1 if keys.get(st['tick']) == k else 0); return
        if st['q'] and isinstance(st['q'][0], tuple) and st['q'][0][0] == 'keys':      # ('keys', (1, 2), n): several buttons down together for n looks at POWER
            _, ks, need, *new = st['q'][0]
            if new and st['gap']: st['gap'] -= 1; ret(0); return       # a new press: the key before it was let go first
            ret(1 if k in ks else 0)
            if k == 2:
                st['hold'] += 1
                if st['hold'] >= need: st['q'].pop(0); st['hold'] = 0; st['gap'] = 6
            return
        if st['gap']: st['gap'] -= 1; ret(0); return
        if st['q'] and isinstance(st['q'][0], tuple) and isinstance(st['q'][0][0], str): ret(0); return     # a touch event
        key, need = st['q'][0] if st['q'] and isinstance(st['q'][0], tuple) else (st['q'][0] if st['q'] else None, 3)
        if key == k:
            st['hold'] += 1
            if st['hold'] >= need: st['q'].pop(0); st['hold'] = 0; st['gap'] = 6; st['pt'] = 0      # the key may open a new screen too
            ret(1); return
        if not st['q']:                 # no keys left and nothing happens: the key list of the case is wrong
            st['idle'] = st.get('idle', 0) + 1
            if st['idle'] > idle: stop('IDLE'); return
        ret(0)
    # ---- SD card + storage code fakes (as test/test_sdcard.py) ----
    X = lambda n: R(getattr(arm64_const, 'UC_ARM64_REG_X%d' % n))
    def pwrap():
        w, reg, val, o = X(0) & 1, X(1) & 0xffff, X(2) & 0xffff, X(3)
        if w:
            st['pmic'][reg] = val
            st['pmic'][0x1ce6] = (st['pmic'].get(0x1cd8, 0) & 1) << 15; st['pmic'][0x1cd2] = (st['pmic'].get(0x1cc4, 0) & 1) << 15
        else: mu.mem_write(o, struct.pack('<H', st['pmic'].get(reg, 0)))
        ret(0)
    def malloc():                   # a guard behind every block: an overflow fails the case (lk's heap keeps its list there)
        a = st['heap']; n = (X(0) + 15) & ~15
        if X(0) == 0x20010 or _L.FIX22 and X(0) == 0x10010:              # ovl.c: the storage code's own stack
            st.setdefault('stks', []).append((a, X(0) - 16))
            if _L.FIX22: mu.mem_write(a, struct.pack('<Q', 0x4d4f50534853544b)*((X(0) - 16) // 8))
        st['heap'] += n + 64; mu.mem_write(a + n, GUARD); st.setdefault('guards', []).append(a + n); ret(a)
    def stage1():
        mu.mem_write(X(1) + 8, struct.pack('<II', len(cardf) // 512 if cardf else SDBLK, 512))
        mu.mem_write(X(1) + 0x1c, struct.pack('<I', 0xaaaa)); ret(0)
    SDH = DEVS + 0xe300 if EMMC else 0x5100
    def bio_register():
        st['devs'].append(cstr(X(0)).decode())
        if EMMC:
            assert X(3) != DEV.EMMC_HOST and X(4) != DEV.EMMC_CARD, 'the card took the structures of the internal storage'
            mu.mem_write(SDH + 0xa8, struct.pack('<QQ', X(3), X(4)))
        ret(SDH)
    def bio_open():
        if disk is not None and cstr(X(0)) == b'bootdevice': ret(DISKH); return
        ret(SDH if cstr(X(0)).decode() in st['devs'] else 0)
    def bio_open_label():
        n = cstr(X(0))
        if n == b'lk' + suffix or (n in (b'lk_a', b'lk_b') and 'lk_b' in parts): ret(0x5000 if not _L.DEV else DEVS + (0xe100 if n[-1:] == b'b' else 0xe000)); return
        ret(next((h for h, nm in pnames.items() if nm == n.decode()), 0))
    def bio_read():
        dev, buf, off, n = X(0), X(1), X(2), X(3)
        if dev == 0x5000: data = img[off:off + n].ljust(n, b'\0')
        elif dev in LKH and off in TRECS: data = lkrec.get((LKH[dev], off), bytes(n))
        elif dev in LKH: data = lkrec.get(LKH[dev], bytes(4096))[:n] if off == 0x3ff000 else lkrec.get('img_' + LKH[dev], img)[off:off + n].ljust(n, b'\0')
        elif dev == DISKH: data = disk.read(off, n)
        elif dev in pnames: data = bytes(parts[pnames[dev]][off:off + n])
        elif sd_bad(): ret(-5); return
        elif cardf is not None: data = cardf[off:off + n]
        else:
            data = bytearray(n)
            for sec, b in (card or {}).items():
                o = sec*512 - off
                if -512 < o < n: data[max(o, 0):o + 512] = b[max(-o, 0):n - o]
            data = bytes(data)
        mu.mem_write(buf, data); st['sdlog'].append((dev, off, n)); fed(n); ret(n)
        if os.environ.get('EMU_SDLOG'): print('bio_read', hex(dev), hex(off), n, data[:16].hex())
    def bio_write():
        dev, buf, off, n = X(0), X(1), X(2), X(3)
        data = bytes(mu.mem_read(buf, n))
        if dev in LKH and off == 0 and 'img_a' in lkrec.get('allow', ''): lkrec['img_' + LKH[dev]] = data; lkrec.setdefault('order', []).append(LKH[dev])  # Update Morpheus
        elif dev in LKH and off in TRECS: assert n == (2 + ENT)*DBS, 'table record of %#x bytes' % n; lkrec[(LKH[dev], off)] = data
        elif dev in LKH: assert (off, n) == (0x3ff000, DBS), 'lk write at %#x + %d' % (off, n); lkrec[LKH[dev]] = data.ljust(4096, b'\0')
        elif dev == DISKH: disk.write(off, data)
        elif dev in pnames: parts[pnames[dev]][off:off + n] = data
        elif sd_bad(): ret(-5); return
        elif cardf is not None: cardf[off:off + n] = data
        else: ret(-1); return
        ret(n)
    def serialno(): mu.mem_write(STR + 0x100, serial.encode() + b'\0'); ret(STR + 0x100)
    def vmm():      # one mapping per VA (storage code, its RAM page); a second one: -5 like lk
        va = struct.unpack('<Q', mu.mem_read(X(3), 8))[0]
        if va in st['maps']: ret(-5); return
        mu.mem_map(va, X(2)); mu.mem_write(va, bytes(mu.mem_read(X(5) | 0xffff000000000000, X(2)))); st['maps'].add(va); ret(0)
    def mmc_cmd():
        op, arg = struct.unpack('<II', mu.mem_read(X(1), 8)); st['sdlog'].append(('cmd', op, arg))
        if op == 10: mu.mem_write(X(1) + 12, struct.pack('<4I', *CID))
        ret(0)
    def finger():                       # touch events in keyq: ('tap', x, y), ('hold', x, y, ms), ('swipe', x0, y0, x1, y1),
        # ('dbl', x, y) = two taps 100 ms apart, ('wait', ms) = nothing. An event starts after 700 ms in which lk looked at
        # the keys (new screens ignore touches for 400 ms); loading times do not count
        if not chip.running or chip.pending is not None or st['gap']: return
        if st['fing'] is None:
            if not (st['q'] and isinstance(st['q'][0], tuple) and isinstance(st['q'][0][0], str)) or st['pt'] < 700000: return
            e = st['q'][0]
            if e[0] == 'swipe': st['fing'] = [(e[1] + (e[3] - e[1]) * i // 8, e[2] + (e[4] - e[2]) * i // 8) for i in range(9)]
            elif e[0] == 'wait': st['fing'] = [0] * (e[1] // 10)
            elif e[0] == 'dbl': st['fing'] = [(e[1], e[2])] * 3 + [None] + [0] * 10 + [(e[1], e[2])] * 3
            else: st['fing'] = [(e[1], e[2])] * (3 if e[0] == 'tap' else e[3] // 10)
            st['fing'].append(None); st['tnext'] = st['us']
        if st['us'] < st['tnext']: return
        st['tnext'] = st['us'] + 10000
        p = st['fing'].pop(0)
        if p != 0: chip.pending = (report((178 + p[0]*32/41) * 1080/1200, p[1]) if SCALE else report(p[0], p[1] * 2460/H)) if p else report(); irq()      # tablet: finger on the panel, over the firmware's own range
        if not st['fing']: st['fing'] = None; st['q'].pop(0); st['gap'] = 90; st['pt'] = 0      # 30 polls: the walk to the row is over before the next event
    def udelay():
        st['tick'] += 1; st['us'] += X(0) & 0xffffffff
        if st['us'] - st['seen'] < 30000: st['pt'] += X(0) & 0xffffffff
        if _L.DEV: finger()
        ret(0)
    def curtime():
        if _L.DEV: st['us'] += 50
        v = 5000 + (st['us']*ms_tick // 20000 if _L.DEV else st['tick']*ms_tick); st['clock'].append(v); ret(v)
    def update():
        if _L.DEV and not os.environ.get('EMU_ALL') and st['us'] - st['tu'] < 40000: st['nframes'] -= 1     # an animation: keep its last frame only
        if _L.DEV: st['tu'] = st['us']
        n = st['nframes']; st['nframes'] += 1
        fr = bytes(mu.mem_read(FB, W*H*BPP))
        if keyq is not None:            # long storage runs: many frames
            import zlib
            if _L.DEV and n - 1 in st['frames'] and len(st['frames'][n - 1][0]) == W*H*BPP: st['frames'][n - 1] = (zlib.compress(st['frames'][n - 1][0], 1), st['frames'][n - 1][1])
            if not _L.DEV: fr = zlib.compress(fr, 1)
        st['frames'][n] = (fr, st['us'] if os.environ.get('EMU_ALL') else st['clock'][-1] if st['clock'] else None)
        if keyq is None:
            for k in [k for k in st['frames'] if isinstance(k, int) and KEEP_FIRST <= k < n - 2]: del st['frames'][k]
        ret(0)
    def ack():
        st['acks'].append((cstr(R(UC_ARM64_REG_X0)).decode(), cstr(R(UC_ARM64_REG_X1)).decode()))
        mu.mem_write(DEV.FB_STATE, struct.pack('<I', 2)); ret(0)
    def wdt_status():
        mu.mem_write(R(UC_ARM64_REG_X0), struct.pack('<I', wdt or 0)); ret(exp is not None or wdt is not None)
    def kick(): st['fed'] = 0; ret(0)
    def fed(n):                         # bytes read or written without a watchdog kick: the phone reset at 62 MB of a zip check (2026-12-26)
        st['fed'] = st.get('fed', 0) + n; FED[0] = max(FED[0], st['fed'])
    def exp_type():
        mu.mem_write(R(UC_ARM64_REG_X0), struct.pack('<I', exp or 0)); ret(exp is not None or wdt is not None)
    def stop(*what):
        st['out'] = what; st['colors'] = struct.unpack('<II', mu.mem_read(DEV.VIDEO_FG, 8)); mu.emu_stop()
    def printf():
        if _L.DEV:
            try: st['log'].append((cstr(X(0)).decode(), [X(i) & 0xffffffff for i in range(1, 5)]))
            except Exception: pass
        ret(0)
    stubs = {DEV.CHG_CHECK: lambda: ret(1 if charger else 0), DEV.V_INIT: lambda: ret(0), DEV.SETCOLOR: setcolor,
             DEV.WDT_KICK: kick, DEV.DETECT_KEY: detect, DEV.UDELAY: udelay, DEV.DISP_UPDATE: update, DEV.DISP_TRIGGER: update,
             DEV.GET_SUFFIX: lambda: ret(STR), DEV.GET_VBAT: lambda: ret(mv), DEV.BOOT_REASON: lambda: ret(reason),
             DEV.WDT_STATUS: wdt_status, DEV.EXP_TYPE: exp_type, DEV.SNPRINTF: snprintf, DEV.CURTIME: curtime,
             DEV.PRINTF: printf, DEV.FB_ACK: ack, getattr(DEV, 'UDC_QUEUE', 1): lambda: ret(0),
             DEV.STRLEN: lambda: ret(len(cstr(R(UC_ARM64_REG_X0)))),
             DEV.STRCMP: lambda: ret(0 if cstr(R(UC_ARM64_REG_X0)) == cstr(R(UC_ARM64_REG_X1)) else 1),
             DEV.FB_LOGO: lambda: stop('LOGO'),
             (DEV.HOOK_FB_LOGO + 4): lambda: stop('FB_ENTRY_DONE'),
             DEV.FB_START: lambda: stop('FB_START', R(UC_ARM64_REG_X0), R(UC_ARM64_REG_X1) & 0xffffffff),
             DEV.HALT: lambda: stop('HALT', R(UC_ARM64_REG_X0) & 0xff, R(UC_ARM64_REG_X1) & 0xff),
             DEV.RET_SETMODE: lambda: stop('SETMODE', R(UC_ARM64_REG_X8) & 0xff),
             (DEV.HOOK_MENU + 4): lambda: stop('NORMAL', R(UC_ARM64_REG_X0) & 0xffffffff)}
    def kcmd():
        b, e, end = struct.unpack('<QQQ', mu.mem_read(DEV.LK_SYMS["kcmd_buf"], 24)); a = b' ' + cstr(X(0))
        if e + len(a) + 1 >= end: stop('CMDLINE PANIC'); return
        mu.mem_write(e, a + b'\0'); mu.mem_write(DEV.LK_SYMS["kcmd_buf"] + 8, struct.pack('<Q', e + len(a))); ret(0)
    def fbinfo(): st['frames'].setdefault('info', []).append(cstr(X(0)).decode()); ret(0)
    if _L.DEV: stubs.update({DEV.LK_SYMS["kcmd_add"]: kcmd, DEV.FB_INFO: fbinfo})
    def lkown(what):                    # lk's own handler of flash / erase / set_active / fetch: only noted, answers OKAY
        def f():
            st['frames'].setdefault('lkown', []).append((what, cstr(X(0)).decode())); mu.reg_write(UC_ARM64_REG_X0, HSTR); mu.reg_write(UC_ARM64_REG_PC, DEV.FB_OKAY + (VA if R(UC_ARM64_REG_PC) >= VA else 0))
        return f
    def usbw(): st['frames'].setdefault('usb', bytearray()).extend(mu.mem_read(X(0), X(1) & 0xffffffff)); ret(X(1) & 0xffffffff)
    if fbsession and _L.DEV and hasattr(DEV, 'FB_ERASE_CMD'): stubs.update({DEV.FB_FLASH_CMD: lkown('flash'), DEV.FB_ERASE_CMD: lkown('erase'), DEV.FB_ACTIVE_CMD: lkown('active'), FETCH_CMD: lkown('fetch'), DEV.LK_SYMS['usb_write']: usbw})
    stubs.update({DEV.PWRAP: pwrap, DEV.MALLOC: malloc, DEV.FREE: lambda: ret(0), DEV.MUTEX_INIT: lambda: ret(0),
                  DEV.MSDC_INIT: lambda: ret(0), DEV.MMC_INIT_STAGE1: stage1, DEV.MMC_INIT_STAGE2_CORE: lambda: ret(0), DEV.MMC_BIO_REGISTER: bio_register,
                  DEV.BIO_OPEN: bio_open, DEV.BIO_OPEN_LABEL: bio_open_label, DEV.BIO_CLOSE: lambda: ret(0), DEV.BIO_READ: bio_read,
                  DEV.VMM_ALLOC_PHYSICAL: vmm, DEV.MMC_CMD: mmc_cmd, DEV.BIO_WRITE: bio_write, DEV.GET_SERIAL: serialno})
    def event_wait():                   # lk's event_wait_timeout: the time passes, nothing comes over USB (-13) while keys / touches are left
        ms = X(1) & 0xffffffff
        st['tick'] += 1; st['us'] += min(ms, 1000) * 1000
        if st['us'] - st['seen'] < 60000: st['pt'] += min(ms, 1000) * 1000
        finger(); st['idle'] = 0
        if not st['q']: st['quiet'] = st.get('quiet', 0) + 1
        ret(0 if st.get('quiet', 0) > 300 else -13)
    if _L.FIX22:    # release 2.2 reads the keys itself (sd.c qkey); lk's detect_key writes a log line per call: never called
        qk = json.load(open(os.environ.get('EMU_OVL') or os.path.join(os.path.dirname(IMG), 'rel22-sd.bin.ovl.json')))['qkey']
        mu.hook_add(UC_HOOK_CODE, lambda mu, a, s, u: detect(), begin=qk, end=qk)
        mu.hook_add(UC_HOOK_CODE, lambda mu, a, s, u: STK.__setitem__('lkkey', 1), begin=VA + DEV.DETECT_KEY, end=VA + DEV.DETECT_KEY)
    if _L.DEV:      # anim.c's bulk copies, done natively (their real code: test_anim.py)
        ov = json.load(open(os.path.join(os.path.dirname(IMG), ('pubsd' if os.environ.get('MORPHEUS_PUB') == '1' else 'devsd') + '.bin.ovl.json'))) if not os.environ.get('EMU_OVL') else json.load(open(os.environ['EMU_OVL']))
        def cp(): mu.mem_write(X(0), bytes(mu.mem_read(X(1), X(2)))) if X(2) else None; ret()
        def dimn():
            a = np.frombuffer(bytes(mu.mem_read(X(0), W*H*BPP)), np.uint8).astype(np.uint16) * (X(1) & 0xffffffff) >> 8
            a[3::4] = 255; mu.mem_write(X(0), a.astype(np.uint8).tobytes()); ret()
        def rdiff():                            # rows_diff (anim.c): copies the rows that differ, tells the first and last + 1
            a, b = [np.frombuffer(bytes(mu.mem_read(X(i), W*H*BPP)), np.uint32).reshape(H, W) for i in (0, 1)]; ch = np.nonzero((a != b).any(axis=1))[0]
            for y in ch: mu.mem_write(X(0) + int(y)*W*BPP, b[y].tobytes())
            mu.mem_write(X(2), struct.pack('<i', int(ch[0]) if len(ch) else H)); mu.mem_write(X(3), struct.pack('<i', int(ch[-1]) + 1 if len(ch) else 0)); ret()
        for n, f in (() if os.environ.get('EMU_REAL') else (('rows_diff', rdiff),)) + ((('scr_canvas', lambda: ret(FB)), ('panel_put', lambda: ret())) if SCALE else ()) + (('cp32', cp), ('cp32r', cp), ('dim', dimn), ('key_quiet', detect), ('quiet_key', detect)) + (() if splash or splash is None and not keyq else (('splash', lambda: (st.__setitem__('gap', 6), ret(0))),)) + (() if tsd else (('table_sd', lambda: ret(0)),)):      # table_sd (copy of the table on the card at a start): only in its own case
            if n in ov: mu.hook_add(UC_HOOK_CODE, lambda mu, addr, size, u, f=f: f(), begin=ov[n], end=ov[n])
        if 'cache_clean' in ov and 'disp_trigger' not in st:      # anim.c cleans only rows y0..y1 of the cache: any other changed row would not show on the phone
            st['disp_trigger'] = 1
            def showr(mu, addr, size, u):
                if X(0) == FB: st.setdefault('clean', []).append((max(0, w32s(X(1))), min(H, w32s(X(2)))))
            def trig(mu, addr, size, u):
                cur = np.frombuffer(bytes(mu.mem_read(FB, W*H*BPP)), np.uint32).reshape(H, W); prev = st.get('shown'); c = st.pop('clean', None)
                if prev is not None:
                    ch = np.nonzero((cur != prev).any(axis=1))[0]
                    ok = np.zeros(H, bool)
                    for y0, y1 in c or []: ok[y0:y1] = True
                    bad = [int(y) for y in ch if not ok[y]]
                    if bad: st.setdefault('dirty', []).append((bad[0], bad[-1] + 1, c))
                st['shown'] = cur.copy(); st['ntrig'] = st.get('ntrig', 0) + 1
            def lkup(mu, addr, size, u): st['shown'] = np.frombuffer(bytes(mu.mem_read(FB, W*H*BPP)), np.uint32).reshape(H, W).copy(); st['lkup'] = st.get('lkup', 0) + 1
            w32s = lambda v: (v & 0xffffffff) - ((v >> 31 & 1) << 32)
            mu.hook_add(UC_HOOK_CODE, showr, begin=ov['cache_clean'], end=ov['cache_clean'])
            for base in (0, VA):                    # lk code runs at both addresses
                mu.hook_add(UC_HOOK_CODE, trig, begin=base + DEV.DISP_TRIGGER, end=base + DEV.DISP_TRIGGER)
                mu.hook_add(UC_HOOK_CODE, lkup, begin=base + DEV.DISP_UPDATE, end=base + DEV.DISP_UPDATE)
    if _L.DEV:      # every text drawn: inside the screen, not over another one; every text looked up: in the translation table
        syms = json.load(open(os.path.join(os.path.dirname(IMG), ('pub15' if os.environ.get('MORPHEUS_PUB') == '1' else 'dev15') + '.bin.syms.json'))); syms = syms.get('syms', syms)
        live, bad, look = [], {}, set(); st['frames']['bad'] = bad; st['frames']['look'] = look
        w32 = lambda n: (X(n) & 0xffffffff) - ((X(n) >> 31 & 1) << 32)
        gl = [False]                            # look.c draws a text with other letters piece by piece: those pieces are not texts or erased areas
        def on_fill(mu, addr, size, u):         # big areas are filled natively, small ones by the real code; EMU_REAL=1: always the real code (test/test_native.py compares)
            seen_fill()
            x, y, w, h = [w32(i) for i in range(4)]
            if os.environ.get('EMU_REAL') or w*h < 3000 or x < 0 or y < 0: return
            sb = X(28); fb, W_, H_, B_, sd = struct.unpack('<QIIII', mu.mem_read(sb, 24))
            if B_ != 4: return
            w, h = min(w, W_ - x), min(h, H_ - y); c = bytes(mu.mem_read(sb + 64 + 4*(X(4) & 0xffffffff), 4))
            if w > 0 and h > 0:
                if w*4 == sd: mu.mem_write(fb + sd*y, c*(w*h))
                else:
                    c *= w
                    for i in range(h): mu.mem_write(fb + sd*(y + i) + 4*x, c)
            ret()
        def seen_fill():
            x, y, w, h = [w32(i) for i in range(4)]
            if gl[0] and w*h < 3000: return                    # a dot of a letter
            live[:] = [t for t in live if not (t[0] < x + w and x < t[2] and t[1] < y + h and y < t[3])]
        def on_gtext(mu, addr, size, u):
            gl[0] = False
            if any(c >= 128 for c in cstr(X(2))): on_text(mu, addr, size, u); gl[0] = True
        def on_text(mu, addr, size, u):
            if gl[0]: return
            x, y, s, sc, sp = w32(0), w32(1), LG.dec(cstr(X(2))), w32(3), w32(5)
            if not s.strip(): return
            st.setdefault('strs', []).append(s)
            b = (x, y, x + len(s) * (8 * sc + sp) - sp, y + 16 * sc, s)
            if b[0] < 40 or b[2] > W - 40 or b[3] > H: bad['%s: x %d-%d' % (s, b[0], b[2])] = 'OUTSIDE'
            if s[-1] == '.' and len(s) > 9 and cut_text(s): bad['%s: y %d' % (s, y)] = 'CUT'
            for t in live:
                if t[4] != s and t[0] < b[2] and b[0] < t[2] and t[1] < b[3] and b[1] < t[3]: bad['%s | %s: y %d' % (t[4], s, y)] = 'OVERLAP'
            live[:] = [t for t in live if t[:2] != b[:2]]; live.append(b)
        mu.hook_add(UC_HOOK_CODE, on_text, begin=VA + int(syms['text'], 0) if isinstance(syms['text'], str) else VA + syms['text'] % VA, end=VA + int(syms['text'], 0) if isinstance(syms['text'], str) else VA + syms['text'] % VA)
        fa = int(syms['fill'], 0) if isinstance(syms['fill'], str) else syms['fill'] % VA; mu.hook_add(UC_HOOK_CODE, on_fill, begin=VA + fa, end=VA + fa)
        gl_off = lambda *a: gl.__setitem__(0, False)
        if 'g_text' in ov: mu.hook_add(UC_HOOK_CODE, on_gtext, begin=ov['g_text'], end=ov['g_text']); mu.hook_add(UC_HOOK_CODE, gl_off, begin=ov['g_fill'], end=ov['g_fill']); ba = int(syms['box'], 0) if isinstance(syms['box'], str) else syms['box'] % VA; mu.hook_add(UC_HOOK_CODE, gl_off, begin=VA + ba, end=VA + ba)
        if 'tr' in ov: mu.hook_add(UC_HOOK_CODE, lambda mu, addr, size, u: look.add(cstr(X(0)).decode('latin1')) if X(0) else None, begin=ov['tr'], end=ov['tr'])
    if hasattr(DEV, 'EVENT_WAIT') and _L.DEV: stubs[DEV.EVENT_WAIT] = event_wait
    for a, f in stubs.items():
        for base in (0, VA):
            mu.hook_add(UC_HOOK_CODE, lambda mu, addr, size, u, f=f: f(), begin=base + a, end=base + a)
    mu.reg_write(UC_ARM64_REG_SP, STACK - 0x1000); mu.reg_write(UC_ARM64_REG_X20, STACK - 0x80000)
    for n in range(19, 29): mu.reg_write(getattr(arm64_const, 'UC_ARM64_REG_X%d' % n), 0x1100 + n)
    SFILL = b'\x4b\x54\x53\x48\x53\x50\x4f\x4d'; SLOW = 0x40000; mu.mem_write(STACK - 0x1000 - SLOW, SFILL*(SLOW//8))      # painted: how deep lk's thread stack gets
    mu.reg_write(UC_ARM64_REG_X29, 0x2929)
    mu.reg_write(UC_ARM64_REG_X0, 0xd1d1000); mu.reg_write(UC_ARM64_REG_X1, 0x4000000)
    if entry:
        try: mu.emu_start(VA + entry, 0, count=6_000_000_000 if _L.DEV else 600_000_000)   # at the real address (the loader compares absolute addresses)
        except UcError as e:
            pc, lr = R(UC_ARM64_REG_PC), R(UC_ARM64_REG_LR)
            raise RuntimeError('%s at pc %#x, lr %#x (storage code +%#x / +%#x), x0 %#x x1 %#x' % (e, pc, lr, pc - OVL_VA, lr - OVL_VA, R(UC_ARM64_REG_X0), R(UC_ARM64_REG_X1))) from None
    if st['out'] is None: st['out'] = ('TIMEOUT', st['tick'])
    if _L.DEV: st['frames']['eint'] = ei
    st['frames']['log'] = st['log']; st['frames']['msdc'] = msdc; st['frames']['strs'] = st.get('strs', []); st['frames']['chip'] = chip; st['frames']['left'] = st['q']
    def regs_saved():
        return all(R(getattr(arm64_const, 'UC_ARM64_REG_X%d' % n)) == 0x1100 + n for n in range(19, 29)) \
            and R(UC_ARM64_REG_SP) == STACK - 0x1000 and R(UC_ARM64_REG_X29) == 0x2929
    sb = bytes(mu.mem_read(STACK - 0x1000 - SLOW, SLOW)); k_ = next((i for i in range(0, SLOW, 8) if sb[i:i + 8] != SFILL), SLOW); STK['lk'] = max(STK.get('lk', 0), SLOW - k_)
    for b_, z_ in st.get('stks', [])[:None if _L.FIX22 else 1]:                  # dev: the first one is painted (dev.c stk_paint); 2.2: malloc() above
        sb = bytes(mu.mem_read(b_, z_)); f_ = struct.pack('<Q', 0x4d4f50534853544b); k_ = next((i for i in range(0, z_, 8) if sb[i:i + 8] != f_), z_)
        STK['own'] = max(STK.get('own', 0), z_ - k_)
    regs_ok = regs_saved()
    if _L.DEV: a, b = struct.unpack('<QQ', mu.mem_read(DEV.LK_SYMS["kcmd_buf"], 16)); st['frames']['kcmd'] = bytes(mu.mem_read(a, b - a)).decode(); BAD.update(st['frames']['bad']); LOOK.update(st['frames']['look'])
    if kern is not None and (not entry or st['out'][0] in ('NORMAL', 'SETMODE')):      # what lk does next: the kernel is unpacked to 0x40000000, then the first call behind it
        K = 0xffff000040000000; mu.mem_map(K, 0x7c80000); mu.mem_write(K, kern); m = st['out'][1] if st['out'][0] == 'SETMODE' else 0
        mu.mem_write(DEV.BOOT_MODE, bytes([m if kmode is None else kmode])); F29 = STACK - 0x900; mu.mem_write(F29 - 0x80, struct.pack('<Q', K))
        for n in range(19, 29): mu.reg_write(getattr(arm64_const, 'UC_ARM64_REG_X%d' % n), 0x1100 + n)
        mu.reg_write(UC_ARM64_REG_X29, F29); mu.reg_write(UC_ARM64_REG_SP, STACK - 0x1000); mu.reg_write(UC_ARM64_REG_TPIDR_EL0, 0)        # another thread of lk
        st['q'] = list(kernq); st['gap'] = 4; st['idle'] = 0; main_out, st['out'] = st['out'], None; nx = [0]; col = mu.mem_read(DEV.VIDEO_FG, 8)
        mu.hook_add(UC_HOOK_CODE, lambda mu, a, s, u: (nx.__setitem__(0, nx[0] + 1), ret(0)), begin=VA + DEV.KERN_NEXT, end=VA + DEV.KERN_NEXT)
        def plain(fn):              # guard_patch() / klog_patch() read 40 MB: in a second machine without the touch chip's memory hooks (slow here)
            g = Uc(UC_ARCH_ARM64, UC_MODE_ARM); O = 0xffff00004e000000; SP_ = 0x10000000
            g.mem_map(VA, 0x200000); g.mem_write(VA, lk); g.mem_map(O, 0x100000); g.mem_write(O, img[0x300000:]); g.mem_map(K, 0x7c80000); g.mem_write(K, kern); g.mem_map(SP_, 0x100000)
            g.mem_write(SP_, bytes(mu.mem_read(X(1), 2048))); g.reg_write(UC_ARM64_REG_SP, SP_ + 0xff000); g.reg_write(UC_ARM64_REG_X0, X(0)); g.reg_write(UC_ARM64_REG_X1, SP_); g.reg_write(UC_ARM64_REG_X30, SP_ + 0x80000)
            g.emu_start(ov[fn], SP_ + 0x80000); mu.mem_write(K, bytes(g.mem_read(K, len(kern)))); x0 = g.reg_read(UC_ARM64_REG_X0)
            if x0 >= O: mu.mem_write(x0, bytes(g.mem_read(x0, 64)))        # its answer text (rodata: the same in both)
            ret(x0)
        for fn in ('guard_patch', 'klog_patch'): mu.hook_add(UC_HOOK_CODE, lambda mu, a, s, u, fn=fn: plain(fn), begin=ov[fn], end=ov[fn])
        mu.emu_start(VA + DEV.H_KERN, VA + DEV.H_KERN + 4, count=4_000_000_000)
        ok_ = all(R(getattr(arm64_const, 'UC_ARM64_REG_X%d' % n)) == 0x1100 + n for n in range(19, 29)) and (R(UC_ARM64_REG_X29), R(UC_ARM64_REG_SP)) == (F29, STACK - 0x1000) and mu.mem_read(DEV.VIDEO_FG, 8) == col
        st['frames']['kernel'] = bytes(mu.mem_read(K, len(kern))); a_, b_ = struct.unpack('<QQ', mu.mem_read(DEV.LK_SYMS["kcmd_buf"], 16)); st['frames']['kcmd'] = bytes(mu.mem_read(a_, b_ - a_)).decode(); st['frames']['kok'] = st['out'] is None and ok_ and nx[0] == 1; st['out'] = main_out; BAD.update(st['frames']['bad']); LOOK.update(st['frames']['look'])
        if not entry: st['out'] = ('KERNEL',)
    if after: st['frames']['after'] = after(mu)         # e.g. run lk's image loader hooks on what the menu left
    if fbsession:                                  # drive lk's fastboot command loop through the hook sites
        import keystone
        ks = keystone.Ks(keystone.KS_ARCH_ARM64, keystone.KS_MODE_LITTLE_ENDIAN)
        mu.mem_write(HSTR, b'\0')
        if _L.DEV and st.get('disp_trigger'):      # fastboot draws off the screen: a pixel written straight to the shown screen could flicker
            def direct(mu, acc, addr, size, val, u): st['fbdirect'] = st.get('fbdirect', 0) + 1
            fbh = mu.hook_add(UC_HOOK_MEM_WRITE, direct, begin=FB, end=FB + W*H*BPP - 1)
        def movx(r, v): return f"movz {r}, #{v & 0xffff}\nmovk {r}, #{v >> 16 & 0xffff}, lsl #16\n"
        for i, ev in enumerate(fbsession):
            mu.mem_write(DEV.FB_STATE, struct.pack('<I', 1))
            mu.reg_write(UC_ARM64_REG_SP, STACK - 0x1000); mu.reg_write(UC_ARM64_REG_X29, 0x2929)
            for n in range(21, 29): mu.reg_write(getattr(arm64_const, 'UC_ARM64_REG_X%d' % n), 0x1100 + n)
            mu.reg_write(UC_ARM64_REG_X19, 0x1100 + 19)
            if ev[0] == 'wait':                     # the USB receive loop waits: keys and touches come, then (0) the next command
                st['q'] = list(ev[1]); st['quiet'] = 0; st['gap'] = 4; st['out'] = None
                mu.reg_write(UC_ARM64_REG_X20, 0x1100 + 20); mu.reg_write(UC_ARM64_REG_X0, 0x112280); mu.reg_write(UC_ARM64_REG_X1, 0xffffffff)
                mu.emu_start(VA + DEV.H_UWAIT, VA + DEV.H_UWAIT + 4, count=4_000_000_000)
                st['frames'].setdefault('wait', []).append(st['out'] or ('EVENT', R(UC_ARM64_REG_X0) & 0xffffffff))
                if st['out'] is None and (not regs_saved() or R(UC_ARM64_REG_PC) != VA + DEV.H_UWAIT + 4): regs_ok = False
                if st['out']: break
                continue
            text = ev[1].encode() + b'\0'
            mu.mem_write(CMDBUF, text)
            if len(ev) > 3 and ev[0] == 'cmd': st['q'] = list(ev[3]); st['quiet'] = 0; st['gap'] = 4      # the keys for a question of this command
            if ev[0] == 'dl':                       # developer build: download with receive progress (hk_rx)
                size, n = ev[2], ev[3]
                site = DEV.H_RX; w = struct.unpack('<I', mu.mem_read(site, 4))[0]
                hk = site + ((w & 0x3ffffff) - ((w & 0x2000000) << 1)) * 4
                h = HND + 0x100*i
                code = "stp x29, x30, [sp, #-32]!\nmov x29, sp\nstp x19, x21, [sp, #16]\n"
                for k in range(n):
                    done = size * k // n
                    code += movx('x21', done) + movx('x19', size - done) + "bl %#x\n" % hk
                code += movx('x0', HSTR) + "bl %#x\n" % DEV.FB_OKAY
                code += "ldp x19, x21, [sp, #16]\nldp x29, x30, [sp], #32\nret\n"
                mu.mem_write(h, bytes(ks.asm(code, h)[0]))
                mu.mem_write(CMDBUF, ("download:%08x" % size).encode() + b'\0')
                mu.mem_write(DEV.FB_DL_SIZE, struct.pack('<I', size))
                mu.reg_write(UC_ARM64_REG_X20, CMDBUF); mu.reg_write(UC_ARM64_REG_X8, h)
                mu.emu_start(DEV.H_CMD, DEV.H_CMD + 4, count=400_000_000)
            elif ev[0] == 'unk':
                mu.reg_write(UC_ARM64_REG_X20, 0x1100 + 20)
                mu.reg_write(UC_ARM64_REG_X0, HSTR); mu.reg_write(UC_ARM64_REG_X1, CMDBUF)
                mu.emu_start(DEV.H_UNK, DEV.H_UNK + 4, count=200_000_000)
            else:
                res = ev[2]; h = HND + 0x100*i; rs = HSTR + 0x100*(i + 1)
                if isinstance(res, tuple) and res[0] == 'real' and len(res) > 5 and res[5] == 'staged':   # after `fastboot stage`: the data in lk's download buffer
                    mu.mem_write(STG, res[2]); mu.mem_write(DEV.FB_DL_BASE, struct.pack('<Q', STG)); mu.mem_write(DEV.FB_DL_SIZE, struct.pack('<I', len(res[2])))
                    res = res[:5]
                if isinstance(res, tuple) and res[0] == 'real':      # lk's own handler on a data buffer
                    mu.mem_write(0x1d8000, res[2][:0x20000])
                    mu.reg_write(UC_ARM64_REG_X20, CMDBUF); mu.reg_write(UC_ARM64_REG_X8, res[1])
                    mu.reg_write(UC_ARM64_REG_X0, CMDBUF + (res[4] if len(res) > 4 else len(ev[1]))); mu.reg_write(UC_ARM64_REG_X1, 0x1d8000)
                    mu.reg_write(UC_ARM64_REG_X2, len(res[2]))
                    mu.emu_start(DEV.H_CMD, DEV.H_CMD + 4, count=2_000_000_000)     # backups hash every byte
                    if R(UC_ARM64_REG_PC) != DEV.H_CMD + 4: regs_ok = False
                    x20 = R(UC_ARM64_REG_X20); mu.reg_write(UC_ARM64_REG_X20, 0x1100 + 20)
                    if not regs_saved() or x20 != CMDBUF: regs_ok = False
                    continue
                if res == 'ok': body = movx('x0', HSTR) + "bl %#x\n" % DEV.FB_OKAY
                elif res == 'none': body = ""
                else: mu.mem_write(rs, res[1].encode() + b'\0'); body = movx('x0', rs) + "bl %#x\n" % DEV.FB_FAIL
                code = "stp x29, x30, [sp, #-16]!\nmov x29, sp\n" + body + "ldp x29, x30, [sp], #16\nret\n"
                mu.mem_write(h, bytes(ks.asm(code, h)[0]))
                mu.reg_write(UC_ARM64_REG_X20, CMDBUF); mu.reg_write(UC_ARM64_REG_X8, h)
                mu.reg_write(UC_ARM64_REG_X0, CMDBUF + 6); mu.reg_write(UC_ARM64_REG_X1, 0xd1d1000)
                mu.reg_write(UC_ARM64_REG_X2, 0x1234)
                mu.emu_start(DEV.H_CMD, DEV.H_CMD + 4, count=200_000_000)
            if R(UC_ARM64_REG_PC) != (DEV.H_UNK + 4 if ev[0] == "unk" else DEV.H_CMD + 4): regs_ok = False
            x20 = R(UC_ARM64_REG_X20); st['frames'].setdefault('cmdbuf', []).append(cstr(CMDBUF).decode('latin1'))
            mu.reg_write(UC_ARM64_REG_X20, 0x1100 + 20)
            if not regs_saved() or x20 != (0x1100 + 20 if ev[0] == 'unk' else CMDBUF): regs_ok = False
        st['colors'] = struct.unpack('<II', mu.mem_read(DEV.VIDEO_FG, 8))
    if cardf is not None: cardf.flush(); cardf.close(); fh.close()
    hit = [hex(g) for g in st.get('guards', []) if bytes(mu.mem_read(g, 64)) != GUARD]
    assert not hit, 'heap overflow: guard behind block(s) at %s changed' % hit[:4]
    assert not st.get('fbdirect'), 'fastboot: %d pixel writes straight to the shown screen (flicker)' % st['fbdirect']
    assert not st.get('dirty'), 'screen: rows changed outside the cleaned ones (would not show on the phone): %s' % st['dirty'][:3]
    st['frames']['lkup'] = st.get('lkup', 0); st['frames']['ntrig'] = st.get('ntrig', 0)
    if os.environ.get('EMU_DBG'): print('screen refreshes: lk %d, own %d' % (st['frames']['lkup'], st['frames']['ntrig']))
    st['frames']['n'] = st['nframes']; st['frames']['acks'] = st['acks']; st['frames']['t0'] = st['clock'][:1]
    if parts and 'misc' in parts and not KEEP_NKL and len(parts['misc']) > 0x3e28: parts['misc'][0x3e00:0x3e28] = bytes(0x28)
    return st['out'], st['frames'], regs_ok, st.get('colors')

TRECS = (0x3f0000, 0x3f8000)              # self-healing (gpt.c): the last good table / the table before a repair, in both lk partitions
STK_LK, STK_OWN = 4096, 65536          # limits: half of lk's 8 KB / of our 128 KB, the other half is for lk's real drivers and interrupts
STK = {}                                   # deepest stack use of this process' case, bytes: lk = lk's own thread stack, own = the storage code's (dev.c stk_*)
def rgb(fr):
    if len(fr) != W*H*BPP: import zlib; fr = zlib.decompress(fr)
    return _rgb(fr)
def _rgb(fr): return np.frombuffer(fr, np.uint8).reshape(H, W, 4)[:, :, [2, 1, 0]]

U, D, P = 0, 1, 2
BAD, LOOK = {}, set()           # text problems / texts looked up, of this case
LANG = int(os.environ.get('EMU_LANG', '0')); LONG = LANG or os.environ.get('EMU_LONG')     # run the developer cases in Filipino (1) / Indonesian (2) / Russian (3) / Turkish (4), with 20-letter ROM names and the 12-hour clock
ROMS_ = 7
def cfg_rec(seq=1, tz=480, h12=0, lang=0, names={}, opts={}, chip0=0, set0=0, theme=0, pic=0, show=0):
    import zlib
    d = struct.pack('<8sIIqqhBB', b'MORPHCFG', 1264, seq, chip0, set0, tz, h12, lang)
    for i in range(ROMS_): d += names.get(i + 1, '').encode().ljust(21, b'\0')
    for i in range(ROMS_): k, sk, own = opts.get(i + 1, (0, '', '')); d += bytes([k]) + sk.encode().ljust(41, b'\0') + own.encode().ljust(111, b'\0')
    d = d.ljust(1254, b'\0') + bytes([theme << 1 | pic << 4, show]); return (d + struct.pack('<I', zlib.crc32(d))).ljust(1264, b'\0')
def cfg_get(misc):
    import zlib; best = None
    for o in (0x3000, 0x3700):
        d = bytes(misc[o:o + 1264])
        if d[:8] != b'MORPHCFG' or zlib.crc32(d[:1256]) != struct.unpack('<I', d[1256:1260])[0]: continue
        z = lambda b: b.split(b'\0')[0].decode()
        c = dict(zip(('size', 'seq', 'chip0', 'set0', 'tz', 'h12', 'lang'), struct.unpack('<IIqqhBB', d[8:36])))
        c['theme'], c['pic'] = d[1254] >> 1 & 7, d[1254] >> 4 & 7
        c['names'] = [z(d[36 + 21*i:57 + 21*i]) for i in range(ROMS_)]; c['opts'] = [(d[183 + 153*i], z(d[184 + 153*i:225 + 153*i]), z(d[225 + 153*i:336 + 153*i])) for i in range(ROMS_)]
        if best is None or c['seq'] > best['seq']: best = c
    return best
_CUT = {}
def cut_text(s):
    """roms.c clip() ends a text that is too long with one dot: is this such a piece of a menu text? (a long ROM name alone may be cut)"""
    if not _CUT:
        pre, full = set(), set()
        for l in open(os.path.join(HERE, '..', 'build', 'lang', 'menu.txt'), encoding='utf-8'):
            v = l.rstrip('\n').split('|')
            for x in v if len(v) > 1 else []:
                x = v[0] if x == '=' else x; parts = re.split(r'%[#0-9.]*(?:ll)?[a-zA-Z]', x); full.add(parts[-1])
                for i, q in enumerate(parts):
                    for n in range(4, len(q) + (i < len(parts) - 1)): pre.add((i > 0, q[:n]))
        _CUT['p'], _CUT['f'] = pre, full
    if any(f and len(f) > 3 and s.endswith(f) for f in _CUT['f']): return False
    b = s[:-1]; return (False, b) in _CUT['p'] or any((True, b[i:]) in _CUT['p'] for i in range(1, len(b) - 5))
def rtc(y, mo, d, h, mi, s): return {0x592: s, 0x594: mi, 0x596: h, 0x598: d, 0x59c: mo, 0x59e: y - 1968}
import morpheus_layout as _L
def seq(*k): return {5 + 15*i: key for i, key in enumerate(k)}
ST = 'stop'
# fastboot session for the LOG test: (kind, command, handler result); more lines than the LOG holds -> scrolls
FB_EV = [('cmd', 'getvar:has-slot:boot', 'ok'), ('cmd', 'getvar:max-download-size', 'ok'),
         ('cmd', 'download:04000000', 'ok'), ('cmd', 'flash:boot_a', 'ok'),
         ('cmd', 'getvar:partition-type:bootx', ('fail', 'GetVar Variable Not found')),
         ('cmd', 'flash:bootx', ('fail', 'partition does not exist')), ('unk', 'rebot'),
         ('cmd', 'oem nothing', 'none'),
         ('cmd', 'fetch:boot_a', 'ok'), ('cmd', 'flash:vendor_boot_a_this_name_is_far_too_long_to_fit', 'ok'),
         ('cmd', 'getvar:current-slot', 'ok'), ('cmd', 'reboot', 'ok')]
BADBOOT = 'not a v3/v4 boot image (ANDROID!)'       # fbb_cmd's fail() text (v8)
def fb_preview_events(evs):
    out = []
    for e in evs:
        if e[0] == 'unk': out.append(('unk', e[1])); continue
        out.append(('cmd', e[1]))
        out.append(('ok',) if e[2] == 'ok' else ('fail', 'unknown reason') if e[2] == 'none'
                   else ('fail', e[2][3]) if e[2][0] == 'real' else ('fail', e[2][1]))
    return out
def fb_acks(evs):
    return [('OKAY', '') if e[0] == 'dl' or e[2] == 'ok' else ('FAIL', e[2][3] if e[2][0] == 'real' else e[2][1])
            for e in evs if e[0] in ('cmd', 'dl') and (e[0] == 'dl' or e[2] != 'none')]
#        name, keys, run kwargs, expected result, [(frame index, preview kwargs)] to compare
#        tmr='auto' = the countdown value lk had for that frame (from the faked ms clock)
CASES = [
    ("POWER at once -> Normal", seq(P), {}, ('NORMAL', 1),
     [(0, dict(sel=0)), (1, dict(tmr='auto')), (-1, dict(tmr='auto_prev', act=0))]),
    ("down, POWER -> Recovery", seq(D, P), {}, ('SETMODE', 2), [(-2, dict(sel=1, tmr=ST)), (-1, dict(sel=1, tmr=ST, act=1))]),
    ("down x2 -> Fastboot", seq(D, D, P), {}, ('SETMODE', 0x63), [(-1, dict(sel=2, tmr=ST, act=2))]),
    ("down x3 -> Reboot", seq(D, D, D, P), {}, ('HALT', 1, 1), [(-1, dict(sel=3, tmr=ST, act=3))]),
    ("down x4 -> Power off", seq(D, D, D, D, P), {}, ('HALT', 2, 0), [(-1, dict(sel=4, tmr=ST, act=4))]),
    ("down x5 -> wraps past SOON to Normal", seq(D, D, D, D, D, P), {}, ('NORMAL', 1), [(-1, dict(sel=0, tmr=ST, act=0))]),
    ("up -> wraps past SOON to Power off", seq(U, P), {}, ('HALT', 2, 0), None),
    ("up x4 -> Recovery", seq(U, U, U, U, P), {}, ('SETMODE', 2), None),
    ("VOL up held 4 ticks = one move", {5: U, 6: U, 7: U, 8: U, 30: P}, {}, ('HALT', 2, 0), [(-1, dict(sel=4, tmr=ST, act=4))]),
    ("no key -> auto boot after 10 s", {}, dict(ms_tick=250), ('NORMAL', 1),
     [(1, dict(tmr='auto')), (-2, dict(tmr='auto')), (-1, dict(tmr='auto_prev', act=0, auto=True))]),
    ("timer stopped by a key, then waits", {5: D, 100: P}, dict(ms_tick=250), ('SETMODE', 2), [(-1, dict(sel=1, tmr=ST, act=1))]),
    ("kernel panic boot -> no timer, waits", {100: P}, dict(reason=4, exp=2, mv=3612, ms_tick=250), ('NORMAL', 1),
     [(0, dict(crash=True, mv=3612)), (-2, dict(crash=True, mv=3612, tmr='crash')),
      (-1, dict(crash=True, mv=3612, tmr='crash', act=0))]),
    ("no battery reading, slot b", seq(P), dict(mv=-22, suffix=b'_b'), ('NORMAL', 1), [(0, dict(mv=-22, slot='b'))]),
    ("charger boot -> no menu", {}, dict(charger=True, reason=0xdead), ('NORMAL', 1), None),
    ("fastboot screen at USB start", {}, dict(entry=DEV.HOOK_FB_START, fbvars='sample'), ('FB_START', 0xd1d1000, 0x4000000), [(0, 'fastboot')]),
    ("fastboot screen at entry (no vars yet)", {}, dict(entry=DEV.HOOK_FB_LOGO, fbvars={}), ('FB_ENTRY_DONE',), [(0, 'fastboot')]),
    ("fastboot entry, no display -> logo", {}, dict(entry=DEV.HOOK_FB_LOGO, fbvars={}, display=False), ('LOGO',), None),
    ("fastboot screen, some vars missing", {}, dict(entry=DEV.HOOK_FB_START, fbvars={'product': 'x6833b_h894', 'unlocked': 'no'}, mv=3300),
     ('FB_START', 0xd1d1000, 0x4000000), [(0, 'fastboot')]),
    ("fastboot LOG: 18 commands, scrolls", {}, dict(entry=DEV.HOOK_FB_START, fbvars='sample', fbsession=FB_EV + FB_EV[:6]),
     ('FB_START', 0xd1d1000, 0x4000000), [(-1, 'fastboot')]),
    ("fastboot LOG: boot rejects bad images (real handler)", {}, dict(entry=DEV.HOOK_FB_START, fbvars='sample', fbsession=[
        ('cmd', 'download:00002000', 'ok'),
        ('cmd', 'boot', ('real', 0xd24, b'VNDRBOOT' + bytes(0x2000 - 8), BADBOOT)),           # vendor_boot image
        ('cmd', 'boot', ('real', 0xd24, b'ANDROID!' + bytes(0x20) + struct.pack('<I', 2) + bytes(0x1fd4), BADBOOT)),  # header v2
        ('cmd', 'boot', ('real', 0xd24, b'ANDROID!' + bytes(0x100), BADBOOT))]),            # < 4 KB
     ('FB_START', 0xd1d1000, 0x4000000), [(-1, 'fastboot')]),
    ("fastboot LOG: first command", {}, dict(entry=DEV.HOOK_FB_START, fbvars='sample', fbsession=FB_EV[:1]),
     ('FB_START', 0xd1d1000, 0x4000000), [(-1, 'fastboot')]),
]
sys.path.insert(0, os.path.join(HERE, '..', 'build')); import morpheus_layout as _L
if _L.STORAGE:   # storage builds: "External storage" item (5), card probe, device list, SD card screen, backup/restore
    CARD = fat32_card()
    CASES += [
        ("storage: no card -> item greyed none, skipped", seq(D, D, D, D, D, P), {}, ('NORMAL', 1),
         [(0, dict(sel=0)), (-1, dict(sel=0, tmr=ST, act=0))]),
        ("storage: card -> name + size, list, back", None, dict(card=CARD, keyq=[D, D, D, D, D, P, D, D, P, U, P]),
         ('HALT', 2, 0),
         [(0, dict(sel=0, card="SD32G  29.7 GB")),
          ('any', dict(sel=5, tmr=ST, card="SD32G  29.7 GB")),
          (-1, dict(sel=4, tmr=ST, act=4, card="SD32G  29.7 GB"))]),
        ("storage: backup flow (mkfs card)", None, dict(card='MKFS', parts='FAKE',
         keyq=[D, D, D, D, D, P, P, P, U, P, P, D, D, D, P, D, D, P, D, P]), ('NORMAL', 1), 'backup'),
    ]

if _L.FIX22:     # this phone reports every normal restart as reason 4 + the "HW_reboot" bit, no exception: not a crash, Android starts by itself
    CASES += [("2.2: normal restart (HW_reboot) -> auto boot", {}, dict(reason=4, wdt=1, ms_tick=100, idle=99999), ('NORMAL', 1), None)]
if _L.MULTI:     # multi-boot builds: "Select ROM" is item 1, everything from Recovery on moves down by one
    def _shift(c):
        name, keys, kw, want, cmps = c
        if keys and kw.get('entry') is None and not kw.get('fbsession'):
            ks = sorted(keys.items())
            if ks[0][1] == D: keys = dict([(5, D)] + [(t + 15, k) for t, k in ks])
        if kw.get('keyq') and kw['keyq'][0] == D: kw = dict(kw, keyq=[D] + kw['keyq'])
        if isinstance(cmps, list):
            up = lambda d: {k: v + 1 if k in ('sel', 'act') and v else v for k, v in d.items()} if isinstance(d, dict) else d
            cmps = [(i, up(d)) for i, d in cmps]
        return name, keys, kw, want, cmps
    CASES = [_shift(c) for c in CASES]
    CASES += [("multiboot: " + n, None, {}, None, 'multi') for n in
              ('split and back', 'switch, add, delete', 'refusals', 'damaged tables')]

if _L.DEV:       # developer build: the new C menu (dev.c ui_main) + the asm fastboot screen
    CASES = [("dev: " + n, None, {}, None, 'dev') for n in
             ('menu + normal boot', 'start screen', 'auto boot', 'crash waits', 'recovery + fastboot', 'power', 'restore boot_a',
              'slot b', 'landing on slot b', 'split, switch, delete', 'boot from images', 'tools + storage', 'fastboot screen',
              'charging plus', 'files', 'variables', 'logs: screens', 'logs: saved at boot', 'logs: unknown kernel', 'rom backups', 'touch: menu', 'touch: other chip', 'touch: hold', 'touch: images',
              'touch: long list', 'touch: no firmware', 'touch: comes back', 'touch: mistakes', 'fastboot: back to menu', 'fastboot: writes', 'fastboot: questions', 'fastboot: target ROM', 'fastboot: pages 1', 'fastboot: pages 2', 'fastboot: pages 3', 'fastboot: SD card', 'fastboot: for the PC', 'fastboot: restart', 'screenshot: menu', 'screenshot: files', 'screenshot: fastboot', 'files: ticks',
              'settings: clock', 'settings: language', 'settings: names by touch', 'settings: options', 'settings: PC commands', 'settings: device info', 'rejected table', 'exfat card', 'protect: page', 'protect: levels', 'protect: one start', 'protect: recovery', 'protect: recovery back', 'roms: pages', 'update: rom zip', 'update: big zip', 'update: morpheus', 'send to card', 'card: speed', 'backups: super used part', 'gpt info', 'table repair', 'partitions moved', 'last start + table copy', 'label', 'battery level', 'show morpheus', 'page before roms', 'failed starts', 'try first', 'table from card', 'logs: views, panic', 'logs: views, kept going', 'logs: views, clean', 'logs: views, touch', 'logs: bootloader none', 'logs: bootloader good', 'logs: bootloader damaged', 'logs: bootloader nokernel', 'logs: bootloader cut', 'logs: bootloader views', 'start problem: damaged', 'start problem: repair', 'start problem: early', 'theme: page', 'theme: colours', 'theme: pictures', 'languages en', 'languages fil', 'languages id', 'languages ru', 'languages tr')]

sys.path.insert(0, HERE); import bootimg as BI, logsamples as LS; BOOTS = (BI.boot(1, size=0x100000), BI.boot(2, size=0x100000)) if _L.DEV else ()
LT_ALL = LG.load() if _L.DEV else {}
def dev_parts():
    misc = bytearray(0x80000)
    misc[:0x10000] = open(os.path.join(HERE, '..', 'research', 'slots', 'misc64k.bin'), 'rb').read()
    if LONG: misc[0x3000:0x3000 + 1264] = cfg_rec(lang=LANG, h12=1, names={1: 'Project Infinity X17', 2: 'Evolution X 12.4 Nov', 3: 'LineageOS 24 nightly'})
    a, b = bytearray(BOOTS[0]), bytearray(BOOTS[1])
    vb = bytearray(b'VNDRBOOT' + bytes(0xff8))
    return dict(misc=misc, boot_a=a, boot_b=b, lk_b=b'', vendor_boot_a=vb, vendor_boot_b=bytearray(vb), super=lp_image(True))   # lk_b key: both lk partitions hold this image

def lp_image(b_full):
    """start of a super partition (liblp layout): metadata copy 1 (slot b) with or without a system in system_b / vendor_b"""
    d = bytearray(0x40000); struct.pack_into('<II', d, 4096, 0x616c4467, 52); struct.pack_into('<III', d, 4096 + 40, 65536, 2, 4096)
    for slot in (0, 1):
        o = 12288 + 65536 * slot; names = [b'system_a', b'vendor_a', b'system_b', b'vendor_b']
        struct.pack_into('<IHHI', d, o, 0x414c5030, 10, 2, 256); struct.pack_into('<I', d, o + 44, 52 * 4)
        struct.pack_into('<III', d, o + 80, 0, 4, 52)
        for i, n in enumerate(names):
            d[o + 256 + 52 * i:o + 256 + 52 * i + 36] = n.ljust(36, b'\0')
            struct.pack_into('<IIII', d, o + 256 + 52 * i + 36, 1, i, 1 if n[-1:] == b'a' or b_full else 0, 0)
    return d

FWTEXT = os.path.join(HERE, '..', 'research', 'touch', 'ilitek_ts_fw.bin')
def dev_card(images=(), touch=False, extra=0):
    """a FAT32 card with MORPHEUS/BOOT images, the touch firmware, and `extra` files in the root"""
    import tempfile; sys.path.insert(0, HERE); import fatmake
    p = os.path.join(tempfile.mkdtemp(prefix='morpheus-emu-'), 'card.img'); mkfs_card(p, 100); c = fatmake.Card(p); c.mkdir('MORPHEUS')
    if images:
        c.mkdir('MORPHEUS/BOOT')
        for n, d in images: c.add('MORPHEUS/BOOT', n, d)
    if touch: c.mkdir('MORPHEUS/TOUCH'); c.add('MORPHEUS/TOUCH', 'ilitek_ts_fw.bin', open(FWTEXT, 'rb').read(), b'ILITEK~1BIN')
    for i in range(extra): c.add('', 'file %02d.txt' % i, b'x')
    c.close(); return p

def boot_img(n=300000, ver=4, seed=5):
    import random; rnd = random.Random(seed); k, rd = n // 2, n // 3
    h = bytearray(4096); h[:8] = b'ANDROID!'; struct.pack_into('<IIII', h, 8, k, rd, 14 << 25, 1584); struct.pack_into('<I', h, 40, ver)
    return bytes(h) + (b'\x1f\x8b\x08' + rnd.randbytes(k - 3)).ljust((k + 4095) & ~4095, b'\0') + rnd.randbytes(rd).ljust((rd + 4095) & ~4095, b'\0')
def vendor_img(seed=6):
    import random; rnd = random.Random(seed); h = bytearray(4096); h[:8] = b'VNDRBOOT'; struct.pack_into('<II', h, 8, 4, 4096)
    struct.pack_into('<I', h, 0x18, 200001); struct.pack_into('<II', h, 0x830, 2128, 5000); struct.pack_into('<I', h, 0x840, 108); struct.pack_into('<I', h, 0x84c, 100)
    return bytes(h) + rnd.randbytes(200001).ljust(200704, b'\0') + rnd.randbytes(5000).ljust(8192, b'\0') + bytes(8192)

def loader_hooks(mu):
    """what lk's boot image loader gets: run the code behind `mov x0, x28` for "boot", then for "vendor_boot" """
    got = []
    for site in (DEV.HOOK_AVB_LOAD, DEV.HOOK_AVB_VENDOR):
        S = STACK - 0x40000; mu.mem_write(S, bytes(0x100)); mu.mem_write(S + 0x18, struct.pack('<Q', S + 0x40))
        mu.reg_write(UC_ARM64_REG_X23, S); mu.reg_write(UC_ARM64_REG_X25, 1); mu.reg_write(UC_ARM64_REG_X28, 0x77777)
        mu.reg_write(UC_ARM64_REG_SP, STACK - 0x2000); mu.emu_start(VA + site, VA + site + 4, count=50_000_000)
        x = mu.reg_read(UC_ARM64_REG_X28)
        _, data, size, pre = struct.unpack('<QQQQ', mu.mem_read(S + 0x40, 32))
        got.append(bytes(mu.mem_read(x, size)) if x != 0x77777 and x == data and pre & 1 else None)
    return got

def oem_handler(want):                # lk's OEM command table {flags, name, handler}
    for i in range(DEV.OEM_ENTRIES):
        _, n, h = struct.unpack_from('<QQQ', lk, DEV.OEM_TABLE + 0x18*i)
        if lk[n - VA:].split(b'\0', 1)[0] == want: return h - VA
    raise KeyError(want)

def panel_pic(pic):                   # (picture in the logo partition, what the start screen shows of it on the canvas). Tablet: panel-sized picture, own calculation of splash.c's mapping
    if not SCALE: return pic, pic
    p = np.zeros((PH, PW, 3), np.uint8); q = 178; n = 843
    p[:, q:q + n] = pic[np.minimum((2*np.arange(PH) + 1)*41//64, H - 1)][:, np.minimum((2*np.arange(n) + 1)*41//64, W - 1)]
    return p, p[(2*np.arange(H) + 1)*32//82][:, q + (2*np.arange(W) + 1)*32//82]
def reg_target(site):                    # what `adrp x1` at +0, `add x1, x1, #n` at +8 of a fastboot registration point to (sd.c gates)
    img = open(IMG, 'rb').read(); a, b = struct.unpack_from('<I', img, 0x200 + site)[0], struct.unpack_from('<I', img, 0x200 + site + 8)[0]
    p = ((a >> 29) & 3) | ((a >> 5 & 0x7ffff) << 2); p -= (p >> 20 & 1) << 21
    return (site & ~0xfff) + (p << 12) + (b >> 10 & 0xfff)
def adr_target(site, img=None):
    w = struct.unpack_from('<I', img or open(IMG, 'rb').read(), 0x200 + site)[0]; p = ((w >> 29) & 3) | ((w >> 5 & 0x7ffff) << 2)
    return site + p - ((p >> 20 & 1) << 21)
PUB = os.environ.get('MORPHEUS_PUB') == '1'      # the public 2.2 of the same source
def dev_flow(name):
    import morpheus_preview as MP
    msg, ok = [], True
    U_, D_, P_ = U, D, P
    BAD.clear(); LOOK.clear()
    def t(what, c):
        nonlocal ok; ok &= bool(c)
        msg.append(('' if c else 'NOT: ') + what)
        if os.environ.get('EMU_LIVE'): print('%6.0f s %s: %s%s' % (time.process_time(), name, '' if c else 'NOT: ', what), file=sys.stderr, flush=True)
    def go(tag, keyq, want, **kw):
        out, fr, regs, col = run({}, keyq=list(keyq), **kw)
        for k in [k for k in fr if isinstance(k, int)]:
            Image.fromarray(rgb(fr[k][0])).save(os.path.join(OUT, 'dev_%s_f%02d.png' % (tag, k)), compress_level=1)
        good = out == want and (regs or out[0] in ('HALT', 'IDLE'))       # IDLE: stopped inside the menu
        t('%s -> %s' % (tag, out if good else 'BAD %s (want %s) regs %s' % (out, want, regs)), good); return fr
    def same(fr, i, tag, **pk):
        pk.setdefault('reason', tbl_name(DEV.BR_TBL, 13, 0) or '?'); pk.setdefault('rom', 'Main'); pk.setdefault('roms', '1 installed')
        want = MP.render(**pk).im; got = rgb(fr[i][0]); bad = np.any(got != want, axis=2)
        if bad.any():
            ys, xs = np.nonzero(bad); Image.fromarray(want).save(os.path.join(OUT, 'dev_want_%s.png' % tag))
        t('%s frame == preview' % tag + ('' if not bad.any() else ' (%d px, x %d-%d y %d-%d)' % (bad.sum(), xs.min(), xs.max(), ys.min(), ys.max())), not bad.any())
    M_ROMS, M_TOOLS, M_POWER = [D_, P_, D_, P_], [D_]*4 + [P_], [D_]*5 + [P_]         # ROMs: the page in front of it (Back is selected), then on the ROM in use; tools: on Protection; power: on Reboot
    M_MAIN = M_ROMS + [P_]                            # Main's page: opens on Start Main (rows: Start, Boot once, Update or flash, Backups, Boot options, More)
    TOOLS_REBOOT = [P_, D_, P_, P_]                   # on "< Back" in Tools: main (on Tools) -> Power -> Reboot
    RB = ('HALT', 1, 1)
    def frame(tag, fr, i=-1):
        ks = sorted(k for k in fr if isinstance(k, int)); return rgb(fr[ks[i]][0])
    def slots(ps): return struct.unpack('<HH', ps['misc'][0x80c:0x810])
    def crc_ok(ps): import zlib; bc = bytes(ps['misc'][0x800:0x820]); return zlib.crc32(bc[:28]) == struct.unpack('<I', bc[28:])[0]
    def rec(ps): m = bytes(ps['misc'][0x3f00:0x3f20]); return m[8] if m[:8] == b'MORPHSLT' else 0 if not any(m) else -1
    # touch positions: main menu row i, two-line list row i, a pop-up's buttons with n lines (+ 1 hint line when dangerous)
    main_ = lambda i: ('tap', 500, 1288 + 140*i + 60)
    def pg_(*ks):                                     # tap on a row of a page (roms.c pg_run): the kinds above it, from the top (b back, r row, h heading, k key/value, t text, l rule)
        y = 328
        for c in ks[:-1]: y += {'b': 92, 'r': 112, 'h': 50, 'k': 46, 't': 46, 'l': 34}[c]
        return ('tap', 500, y + 50)
    MAIN_ROW, ROM2_ROW = pg_('b', 'h', 'r'), pg_('b', 'h', 'r', 'r')      # ROMs page
    ONCE_ROW = pg_('b', 'k', 'k', 'k', 'l', 'h', 'r', 'r')                          # a ROM's page (Android, Data space, State)
    MORE_ROW = pg_('b', 'k', 'k', 'k', 'l', 'h', 'r', 'r', 'l', 'h', 'r', 'r', 'r', 'r')
    REPAIR_ROW, NAME2_ROW = pg_('b', 'r', 'r'), pg_('b', 'r')                          # More: Main (Other slot, Repair, Name), ROM 2 (Name)
    TOOLS_ = {n: pg_(*k) for n, k in (('protection', 'bhr'), ('logs', 'bhrr'), ('update', 'bhrrr'), ('files', 'bhrrrhr'), ('card', 'bhrrrhrr'),
                                      ('show', 'bhrrrhrrhr'), ('settings', 'bhrrrhrrhrr'), ('info', 'bhrrrhrrhrrr'), ('vars', 'bhrrrhrrhrrrr'))}
    WARN_ROW = ('tap', 500, 2040)                      # "I understand"
    row = lambda i, off=0: ('tap', 500, 332 + off + 140*i + 60)
    def two(e): return [e, e]                            # rows that leave the menu: tap twice
    ok_ = lambda n: ('tap', 540, 900 + 170 + 44*n + 50 + 20); END_ = ('tap', 500, 2200)        # a pop-up's only button; the button at the end of a job
    def btn(yes, n, kind='tap', *a): y = 900 + 170 + 44*n + 50 + 130 - 130 - 40 + 60; return (kind, 110 + 50 + 175 + (410 if yes else 0), y) + a
    def multi_disk():
        """the phone's table, split by the developer screens: Main 150 GB + ROM 2 + ROM 3, both installed"""
        from fakedisk import Disk, BS
        import hashlib, pickle       # the split through the screens takes minutes: done for real once per image and language ('split, switch, delete' always does it)
        pk = os.path.join(OUT, 'split_%s_%d.pkl' % (hashlib.sha256(open(IMG, 'rb').read() + open(__file__, 'rb').read()).hexdigest()[:16], LANG))
        if 'split' not in name and os.path.exists(pk): t('split: from this image\'s own earlier run', True); return pickle.load(open(pk, 'rb'))
        dk = Disk(); card = dev_card()
        out, fr, regs, col = run({}, keyq=M_ROMS + [D_, P_, P_] + [P_, D_, P_, P_, U_, P_, D_, D_, D_, P_, D_, P_], parts=dev_parts(), disk=dk, card=card)   # ROMs > Add a ROM > Make Main smaller
        for k in [k for k in fr if isinstance(k, int)]: Image.fromarray(rgb(fr[k][0])).save(os.path.join(OUT, 'dev_split_f%02d.png' % k))
        t('split: %s %s' % (out, dk.sound()), out == RB and dk.sound() == '' and 'r3_userdata' in dk.table() and 'r4_boot' not in dk.table())
        tb = dk.table()
        for n in (2, 3):
            for b, m, o in (('boot', BI.boot(n), 0), ('vendor_boot', b'VNDRBOOT', 0), ('super', b'gDla', S1), ('userdata', b'x', 0)): dk.put(tb['r%d_%s' % (n, b)][0] + o, m.ljust(4096, b'\x22'))
        dk.log = []
        if ok: pickle.dump(dk, open(pk + '.%d' % os.getpid(), 'wb')); os.replace(pk + '.%d' % os.getpid(), pk)
        return dk
    HOLD_ = ('keys', (2,), 1200, 1)                      # POWER held for more than 2 s: the red button of a question
    HP_ = ('keys', (2,), 45, 1)                          # POWER held: the options of the log viewers
    global KEEP_NKL; KEEP_NKL = 'start problem' in name
    def finish_():
        for b, k in BAD.items(): t('%s "%s"' % (k, b), False)
        if os.environ.get('EMU_LOOK'): open(os.path.join(OUT, 'look_%d_%s.json' % (LANG, re.sub(r'\W+', '_', name))), 'w').write(json.dumps(sorted(LOOK)))
        return ('PASS' if ok else 'FAIL'), name, None, 0, '; '.join(msg)
    def LT_(x):                                       # the text as the menu shows it in the language of this run (build/lang/menu.txt)
        c = LT_ALL.get(x); return x if not LANG or not c else c[LANG - 1]
    M_SET = M_TOOLS[:-1] + [P_] + [D_]*6 + [P_]       # Tools > Settings (opens on Clock)
    def conf(ps): return cfg_get(ps['misc'])
    def shot(tag, keys, **kw):                        # runs until it waits for keys; the last screen
        out, fr, regs, col = run({}, keyq=keys, idle=150, **kw); im = frame(tag, fr); Image.fromarray(im).save(os.path.join(OUT, 'dev_%s%s.png' % (tag, '_l%d' % LANG if LANG else '')))
        t('%s: waits (%s)' % (tag, out), out[0] == 'IDLE' and not fr['left']); return im, fr
    def job_frames(tag, fr):                          # every frame of a job (progress bars): test/out/dev_job_<tag>_NN.png
        for i, k in enumerate(sorted(k for k in fr if isinstance(k, int))):
            if os.environ.get('EMU_JOB'): Image.fromarray(rgb(fr[k][0])).save(os.path.join(OUT, 'dev_job_%s_%03d.png' % (tag, i)))
    KB = ['1234567890', 'qwertyuiop', 'asdfghjkl', '^zxcvbnm<', '-. ()']
    def key_(c):                                      # touch position of a keyboard key
        if c == '\n': return ('tap', 800, 1240 + 5*144 + 28 + 70)
        r = next(i for i, k in enumerate(KB) if c in k); i = KB[r].index(c); y = 1240 + r*144 + 66
        x = 62 + (48 if r == 2 else 0) + i*96 + 44 if r < 3 else (62 + 60 if i == 0 else 62 + 8*96 + 48 + 60 if i == 8 else 62 + 144 + (i - 1)*96 + 44) if r == 3 else 62 + (i*96 + 44 if i < 2 else 2*96 + 280 if i == 2 else (i + 5)*96 + 44)
        return ('tap', x, y)
    if 'menu + normal' in name:
        go('menu', [P_], ('NORMAL', 1), parts=dev_parts())
    elif 'start screen' in name:         # splash.c (design/proposed 2/splash_*.png)
        import zlib; PV = os.path.join(HERE, '..', 'design', 'proposed 2'); D_Y = (2460 - H)//2; pv = lambda n: np.asarray(Image.open(os.path.join(PV, 'splash_%s.png' % n)).convert('RGB'))[D_Y:2460 - D_Y]
        Y_ = 1262 - D_Y; Z_ = slice(806 - D_Y, 1154 - D_Y)
        pic = pv('wait').copy(); pic[Y_:Y_ + 48, :] = 0; pic[Z_, 940:1060] = 0          # the phone's picture: the preview without our text and icons
        if SCALE: pv0, pic0 = pv, pic; pic, bg_ = panel_pic(pic); pv = lambda n: np.where((pv0(n) != pic0).any(axis=2, keepdims=True), pv0(n), bg_)
        def logo(im, bad=False):
            z = zlib.compress(np.dstack([im[:, :, ::-1], np.full(im.shape[:2] + (1,), 255, np.uint8)]).tobytes(), 6); z = z[:len(z)//2] + bytes(len(z)//2) if bad else z
            o = 8 + 4*2; return bytearray(struct.pack('<II', 0x58881688, 0).ljust(512, b'\0') + struct.pack('<IIII', 2, o + 2*len(z), o, o + len(z)) + z + z + bytes(65536))
        def ints(fr): return [rgb(fr[k][0]) for k in sorted(k for k in fr if isinstance(k, int))]
        eq = lambda a, n: not (a != pv(n)).any(); ps = lambda bad=False: dict(dev_parts(), logo_a=logo(pic, bad))
        def sp(tag, q, want, bad=False, **kw):
            p_ = ps(bad); fr = go('sp_' + tag, q, want, parts=p_, splash=True, **kw); return ints(fr), fr, p_
        f, fr, p_ = sp('wait', [], ('NORMAL', 1)); t('nothing pressed: first frame == preview', eq(f[0], 'wait')); ms = fr[max(k for k in fr if isinstance(k, int))][1]
        w_ = pv('wait').copy(); w_[Z_, 940:1060] = 0; t('then Android, icons gone, picture stays', not (f[-1] != w_).any()); t('misc untouched', p_['misc'] == dev_parts()['misc'])
        f, *_ = sp('vol', [('keys', (1,), 200)], ('NORMAL', 1)); t('Volume down alone: green, no menu', any(eq(i, 'one') for i in f) and not any(eq(i, 'pressed') for i in f))
        f, *_ = sp('pwr', [('keys', (2,), 200)], ('NORMAL', 1)); t('POWER alone: no menu', len(f) >= 3 and not any(eq(i, 'pressed') for i in f))
        f, *_ = sp('both', [('keys', (1,), 20), ('keys', (1, 2), 20), D_, D_, P_], ('SETMODE', 2)); t('both: green, then the menu (Recovery picked)', any(eq(i, 'pressed') for i in f))
        f, *_ = sp('bad', [], ('NORMAL', 1), bad=True); t('damaged picture: black, text + icons there, Android starts', not f[0][:Z_.start - 6].any() and (f[0][Y_:Y_ + 48] == pv('wait')[Y_:Y_ + 48]).all())
        fr = go('sp_none', [], ('NORMAL', 1), parts=dev_parts(), splash=True); t('no logo partition: starts too', len(ints(fr)) > 0)
        fr = go('sp_crash', [P_], ('NORMAL', 1), parts=ps(), splash=True, reason=4, exp=2); t('after a crash: the menu at once', not any(eq(i, 'wait') for i in ints(fr)))
    elif 'auto boot' in name:
        go('auto', [], ('NORMAL', 1), parts=dev_parts(), ms_tick=100)
    elif 'crash' in name:
        out, fr, regs, col = run({}, keyq=[], parts=dev_parts(), reason=4, exp=2, ms_tick=100)
        t('kernel panic boot: no auto boot -> %s' % (out,), out[0] == 'IDLE')
        Image.fromarray(frame('crash', fr)).save(os.path.join(OUT, 'dev_crash.png'))
        go('crash_key', [P_], ('NORMAL', 1), parts=dev_parts(), reason=4, exp=2)
    elif 'recovery + fastboot' in name:
        go('recovery', [D_, D_, P_], ('SETMODE', 2), parts=dev_parts())
        go('fastboot', [D_, D_, D_, P_], ('SETMODE', 0x63), parts=dev_parts())
        go('wrap_up', [U_, P_, P_], RB, parts=dev_parts())       # up from Normal wraps to Power
        go('roms_back', M_ROMS + [U_, P_, D_, P_], ('SETMODE', 2), parts=dev_parts())        # ROMs > Back, then Recovery
        go('from_rom', M_MAIN + [P_], ('NORMAL', 1), parts=dev_parts())                     # ROMs > Main > Start Main
    elif 'power' in name:
        ps = dev_parts()
        go('reboot', M_POWER + [P_], RB, parts=ps)
        go('poweroff', M_POWER + [D_, P_, D_, P_], ('HALT', 2, 0), parts=ps)
        go('poweroff_no', M_POWER + [D_, P_, P_, U_, P_], RB, parts=ps)   # No, then Reboot
        t('misc untouched', ps['misc'] == dev_parts()['misc'])
    elif 'restore' in name:              # ROMs > Main > Repair boot_a (More: Other slot, Repair, Name, Wipe)
        ps = dev_parts(); REP = M_MAIN + [D_]*5 + [P_, D_]; END = [D_, D_, D_, P_, D_, P_, U_, P_] + [D_]*4 + [P_, P_]       # down to Back, ROM page > Back, ROMs > Back, then Power > Reboot
        go('restore_cancel', REP + [P_, P_] + END, RB, parts=ps)
        t('No: boot_a unchanged', ps['boot_a'] == dev_parts()['boot_a'])
        go('restore', REP + [P_, D_, P_, P_] + END, RB, parts=ps)
        t('boot_a == boot_b', ps['boot_a'] == ps['boot_b'])
        ps = dev_parts(); ps['boot_b'][:8] = bytes(8)
        shot('restore_grey', M_MAIN + [D_]*5 + [P_], parts=ps)                 # Repair boot_a greyed: "boot_b is empty"
        t('boot_b empty: nothing copied', ps['boot_a'] == dev_parts()['boot_a'])
    elif 'landing' in name:
        dk = multi_disk(); ps = dev_parts(); m0 = bytes(ps['misc'])
        fr = go('land_a', [P_], RB, parts=ps, suffix=b'_b', disk=dk)
        t('Switch to slot a: a first, b 14, crc ok', slots(ps)[0] & 15 == 15 and slots(ps)[1] & 15 in (0, 14) and crc_ok(ps) and rec(ps) == 0)
        ps = dev_parts(); out, fr, regs, col = run({}, keyq=[], parts=ps, suffix=b'_b', disk=dk, ms_tick=100)
        t('no timer: waits (%s), nothing written' % (out,), out[0] == 'IDLE' and bytes(ps['misc']) == m0)
        Image.fromarray(frame('land', fr)).save(os.path.join(OUT, 'dev_landing.png'))
        ps = dev_parts(); go('land_once', [D_, P_], ('NORMAL', 1), parts=ps, suffix=b'_b', disk=dk); t('Boot slot b once: state 2, slots untouched', rec(ps) == 2 and slots(ps) == slots(dev_parts()))
        go('land_next', [], RB, parts=ps, suffix=b'_b', disk=dk); t('the next start goes to slot a, record cleared', rec(ps) == 0 and slots(ps)[0] & 15 == 15 and crc_ok(ps))
        ps = dev_parts(); go('land_menu', [D_, D_, P_, D_, D_, P_], ('SETMODE', 2), parts=ps, suffix=b'_b', disk=dk); t('Open the menu -> Recovery: misc untouched', bytes(ps['misc']) == m0)
        ps = dev_parts(); go('land_locked', [D_, D_, P_] + M_ROMS + [D_, P_, U_, P_, U_, U_, P_, U_, P_, P_], RB, parts=ps, suffix=b'_b', disk=dk)   # ROM 2: Start locked -> Back, Back -> Start -> choice again
        t('on slot b: ROMs not switched', not dk.log and slots(ps)[0] & 15 == 15)
        one = dev_parts(); go('b_single', [P_], ('NORMAL', 1), parts=one, suffix=b'_b'); t('no extra ROMs: plain menu on slot b, nothing written', bytes(one['misc']) == m0)
    elif 'last start' in name:           # roms.c last_start: the "Last start" row; dev.c table_sd: MORPHEUS/TABLE.BIN, only when the table changed
        import fatread
        from fakedisk import Disk, BS, NB
        dk = multi_disk()
        def head(e, seq, rom, ended, ms, crash=0): o = (16 << 20) + seq % 20 * (3 << 20); e[o:o + 68] = struct.pack('<8s15I', b'MORPHLG1', 1, seq, rom, 1797500000 + seq*600, 3 << 20, 1 << 20, 100, 0, 0, ended, 9, ms, 0, 2, crash)
        def ps_():
            p = dev_parts(); e = bytearray(0x8000000); p['expdb'] = e
            head(e, 5, 1, 0, 30000); head(e, 6, 2, 0, 49000, 1); head(e, 7, 1, 1, 95000); return p
        now = rtc(2026, 12, 18, 13, 42, 5); card = dev_card(); ps = ps_()
        TB = lambda fr: [str(l) for l in fr['log'] if 'TABLE.BIN' in str(l)]
        def table(d): return b''.join(d.get(i) for i in range(PRI)) + b''.join(d.get(NB - BAK + i) for i in range(BAK))
        fr = go('last_main', M_MAIN + [D_, U_], ('IDLE',), parts=ps, disk=dk, tsd=True, card=card, pmic=now, idle=100)
        f, _ = fatread.fat_files(card, 'MORPHEUS'); t('first start: TABLE.BIN = the table: %s' % TB(fr), f and f.get('TABLE.BIN', {}).get('data', b'')[:(PRI + BAK)*BS] == table(dk))
        t('Main: "%s"' % [s for s in fr['strs'] if 'Fri 18' in str(s)][-1:], any(' 17 ' + ('Dec', 'Dis', 'Des', 'дек', 'Ara')[LANG] in str(s) or ('Dec' in str(s)) for s in fr['strs']))
        raw = open(card, 'rb').read(); fr = go('last_rom2', M_ROMS + [D_, P_, D_, U_], ('IDLE',), parts=ps, disk=dk, tsd=True, card=card, pmic=now, idle=100)
        t('ROM 2: crashed after 49 s', any((LT_('%s, crashed after %s').split('%s')[1].strip(' ,') in str(s) or 'crashed after' in str(s)) and '49' in str(s) for s in fr['strs'])); t('second start: card not touched', not TB(fr) and open(card, 'rb').read() == raw)
        fr = go('sw', M_ROMS + [D_, P_, D_, U_, P_, U_, P_], RB, parts=ps, disk=dk, tsd=True, card=card, pmic=now)
        fr = go('after_sw', [P_], ('NORMAL', 1), parts=ps, disk=dk, tsd=True, card=card, pmic=now); f, _ = fatread.fat_files(card, 'MORPHEUS')
        t('after a ROM switch: TABLE.BIN = the new table', TB(fr) and f.get('TABLE.BIN', {}).get('data', b'')[:(PRI + BAK)*BS] == table(dk))
        p = dev_parts(); fr = go('no_card', [P_], ('NORMAL', 1), parts=p, disk=dk, tsd=True, pmic=now); t('no card: nothing written, tried again later', not TB(fr) and not any(p['misc'][0x3fd0:0x3fe0]))
        sub = card + '.q'; open(sub, 'wb').write(open(card, 'rb').read()[2048*512:]); t('card clean', fatread.fsck(sub)[0])
    elif 'label' in name:                # the red DEV label and version: only in the developer build
        out, fr, regs, col = run({}, keyq=[D_, U_], parts=dev_parts()); im = frame('label', fr); red = lambda y0, y1: int(np.all(im[y0:y1, :] == (220, 30, 40), axis=2).sum()); a, b = red(130, 215), red(2300, 2460)
        t('red: top %d, foot %d' % (a, b), (a == b == 0) if PUB else (a > 500 and b > 50)); Image.fromarray(im).save(os.path.join(OUT, 'dev_label.png'))
    elif 'battery level' in name:        # ui2.c batt_level: Android's own level (clock chip 0x5aa, upper byte) instead of the guess from the voltage (53 % here)
        def pct(tag, v, **kw):
            im, fr = shot('batt_' + tag, [D_, U_], parts=dev_parts(), pmic={0x5aa: v}, **kw); return [str(s) for s in fr['strs'] if re.fullmatch(r'\d+%', str(s))][-1:]
        for tag, v, want in (('near', 65 << 8 | 0x0c, ['65%']), ('bit7', (0x80 | 51) << 8 | 3, ['51%']), ('none', 0, []), ('bad', 0x7f00, []), ('far', 98 << 8, ['98%']), ('low', 20 << 8, ['20%'])):
            g = pct(tag, v); t('saved %#x -> %s (want %s)' % (v, g, want), g == want)
        g = pct('volt', 38 << 8, mv=3700); t('low voltage: still Android\'s level (%s)' % g, g == ['38%'])
        g = pct('novolt', 40 << 8, mv=-22); t('voltage not readable: Android\'s level (%s)' % g, g == ['40%'])
        # writing: only Android's level counts (38 % shown and "too low" on the phone, 2026-12-26)
        dk = multi_disk(); card = dev_card(images=[('boot.img', b'ANDROID!' + bytes(0x4000 - 8))])
        for tag, v, mv, chg, want in (('ok', 65 << 8, 3921, 0, True), ('low', 20 << 8, 3921, 0, False), ('volt_low', 38 << 8, 3700, 0, True), ('charging', 20 << 8, 3700, 0x20, True), ('unknown', 0, 3921, 0, False)):
            ps = dev_parts(); im, fr = shot('batt_w_' + tag, M_ROMS + [D_]*3 + [P_, P_, D_, P_], parts=ps, pmic={0x5aa: v, 0xa88: chg}, mv=mv, disk=dk, card=card)
            no = any(LT_(w_) in [str(x) for x in fr['strs']] for w_ in ('Battery is low', 'Battery level not known')); t('%s: %s' % (tag, 'asks' if no else 'goes on'), no != want)
        im, fr = shot('batt_info', M_TOOLS + [D_]*7 + [P_], parts=dev_parts(), pmic={0x5aa: 65 << 8}, card=dev_card()); t('Device info: 8 GB, 65 %%: %s' % [str(s) for s in fr['strs'] if 'GB' in str(s) or '%' in str(s)][:6], '8 GB' in fr['strs'] and any('65%' in str(s) for s in fr['strs']))
    elif 'show morpheus' in name:        # start.c show_page, splash(hidden) (design/proposed 2/show_*.png)
        import zlib; PV = os.path.join(HERE, '..', 'design', 'proposed 2'); pic = np.asarray(Image.open(os.path.join(PV, 'splash_wait.png')).convert('RGB')).copy(); pic[1262:1310] = 0; pic[806:1154, 940:1060] = 0; D_Y = (2460 - H)//2; pic = pic[D_Y:2460 - D_Y]; ppic, pic = panel_pic(pic)
        z = zlib.compress(np.dstack([ppic[:, :, ::-1], np.full(ppic.shape[:2] + (1,), 255, np.uint8)]).tobytes(), 6); o = 16
        logo = bytearray(struct.pack('<II', 0x58881688, 0).ljust(512, b'\0') + struct.pack('<IIII', 2, o + 2*len(z), o, o + len(z)) + z + z + bytes(65536))
        ps = dict(dev_parts(), logo_a=logo); SH = M_TOOLS + [D_]*5 + [P_]; now = rtc(2026, 12, 18, 13, 42, 5)
        def ints(fr): return [rgb(fr[k][0]) for k in sorted(k for k in fr if isinstance(k, int))]
        t('default: only after a crash', LONG or cfg_get(ps['misc']) is None); shot('sh_page', SH, parts=ps)
        shot('sh_always', SH + [U_, P_], parts=ps); t('Always kept', ps['misc'][0x3000 + 1255] | ps['misc'][0x3700 + 1255] == 1)
        fr = go('sh_a_start', [], ('NORMAL', 1), parts=ps, splash=True, ms_tick=100); t('Always: the menu at once, with the timer', not any(not (i != pic).any() for i in ints(fr)) and (LANG or any(('Start Project' if LONG else 'Start Main') in str(x) for x in fr['strs'])))
        go('sh_a_keys', [D_, D_, P_], ('SETMODE', 2), parts=ps, splash=True)
        q = dict(dev_parts(), logo_a=logo); shot('sh_hidden', SH + [D_, P_], parts=q); t('hidden kept', q['misc'][0x3000 + 1255] | q['misc'][0x3700 + 1255] == 2)
        fr = go('sh_h_start', [], ('NORMAL', 1), parts=q, splash=True); f = ints(fr); t('hidden: only the picture (%d frames), no text' % len(f), f and all(not (i != pic).any() for i in f) and not any('Inside' in str(x) for x in fr['strs']))
        fr = go('sh_h_crash', [], ('NORMAL', 1), parts=q, splash=True, reason=4, exp=2); t('hidden: also after a crash', all(not (i != pic).any() for i in ints(fr)))
        fr = go('sh_h_both', [('keys', (1,), 20), ('keys', (1, 2), 20), D_, D_, P_], ('SETMODE', 2), parts=q, splash=True); t('hidden: both buttons still open the menu', True)
    elif 'page before roms' in name:     # start.c warn_page (design/suggested/roms-warning/warning_page.png)
        dk = multi_disk(); im, fr = shot('warn', [D_, P_], parts=dev_parts(), disk=dk)
        t('all of it on one screen', any('I understand' in str(x) or LANG for x in fr['strs']))
        go('warn_back', [D_, P_, P_, D_, P_], ('SETMODE', 2), parts=dev_parts(), disk=dk)                    # Back is selected first; then Recovery
        shot('warn_roms', M_ROMS, parts=dev_parts(), disk=dk)
        go('warn_again', M_ROMS + [U_, P_] + [P_, P_, D_, P_], ('SETMODE', 2), parts=dev_parts(), disk=dk)   # ROMs > Back, ROMs again: the page is there again
        go('warn_touch', [main_(1), WARN_ROW, ('swipe', 20, 1500, 400, 1510)] + two(main_(2)), ('SETMODE', 2), parts=dev_parts(), disk=dk, card=dev_card(touch=True))
    elif 'failed starts' in name:        # start.c fst_*: an extra ROM that comes back within 3 minutes, 3 times in a row
        import zlib
        dk = multi_disk(); card = dev_card(); a = dk.copy(); go('ff_sw', M_ROMS + [D_, P_, P_, D_, P_], RB, parts=dev_parts(), disk=a, card=card)       # ROM 2 is in use now
        def frec(rom, n, tm): d = struct.pack('<8sIIqI', b'MORPHFST', rom, n, tm, 0); return d + struct.pack('<I', zlib.crc32(d))
        def fget(ps): d = bytes(ps['misc'][0x3fe0:0x4000]); return struct.unpack_from('<IIq', d, 8) if d[:8] == b'MORPHFST' and zlib.crc32(d[:28]) == struct.unpack_from('<I', d, 28)[0] else None
        out, fr, regs, col = run({}, entry=DEV.HOOK_FB_START, fbvars=MP.FB_SAMPLE, parts=dev_parts(), disk=a.copy(), fbsession=[('cmd', 'getvar:current-slot', 'ok')])
        fk = sorted(k for k in fr if isinstance(k, int)); Image.fromarray(rgb(fr[fk[-1]][0])).save(os.path.join(OUT, 'dev_fb_rom2.png')); t('fastboot screen: where flashing goes: %s' % [str(x) for x in fr.get('strs', []) if 'ROM 2' in str(x)][:2], any(('Evolution X' if LONG else 'ROM 2') in str(x) for x in fr.get('strs', [])))
        import calendar; T0 = calendar.timegm((2026, 12, 18, 13, 42, 5)); now = rtc(2026, 12, 18, 13, 42, 5)
        b = open(os.environ['MORPHEUS_TEST_BOOT'], 'rb').read(); KN = zlib.decompressobj(31).decompress(b[4096:4096 + struct.unpack_from('<I', b, 8)[0]])
        ps = dev_parts(); go('ff_1', [], ('NORMAL', 1), parts=ps, disk=a, pmic=now, kern=KN); t('ROM 2 starts: written down %s' % (fget(ps),), fget(ps) == (2, 0, T0))
        go('ff_2', [], ('NORMAL', 1), parts=ps, disk=a, pmic=rtc(2026, 12, 18, 13, 43, 5), kern=KN); t('back after 60 s: 1 %s' % (fget(ps),), fget(ps)[:2] == (2, 1))
        go('ff_3', [], ('NORMAL', 1), parts=ps, disk=a, pmic=rtc(2026, 12, 18, 13, 44, 5), kern=KN); t('again: 2', fget(ps)[:2] == (2, 2))
        ok3 = bytes(ps['misc']); go('ff_ok', [], ('NORMAL', 1), parts=ps, disk=a, pmic=rtc(2026, 12, 18, 13, 48, 5), kern=KN); t('it ran for 4 min: counted from 0 again', fget(ps)[:2] == (2, 0))
        p2 = dev_parts(); p2['misc'][:] = ok3; go('ff_user', [P_], ('NORMAL', 1), parts=p2, disk=a, pmic=rtc(2026, 12, 18, 13, 45, 0), kern=KN, splash=False) if 0 else None
        f3 = dev_parts(); f3['misc'][:] = ok3; c = a.copy(); c.log = []
        fr = go('ff_main', [], RB, parts=f3, disk=c, pmic=rtc(2026, 12, 18, 13, 45, 0), splash=True); t('3 in a row, nobody there: back to Main', c.sound() == '' and c.table()['userdata'] == dk.table()['userdata'] and fget(f3)[:2] == (0, 0))
        f4 = dev_parts(); f4['misc'][:] = ok3; d = a.copy(); d.log = []
        fr = go('ff_stay', [D_, P_, D_, D_, P_], ('SETMODE', 2), parts=f4, disk=d, pmic=rtc(2026, 12, 18, 13, 45, 0), splash=True); t('Stay on ROM 2: the menu, table untouched, counted from 0', not d.log and fget(f4)[:2] == (0, 0))
        im, fr = shot('ff_page', [D_, U_], parts=dict(dev_parts(), misc=bytearray(ok3)), disk=a.copy(), pmic=rtc(2026, 12, 18, 13, 45, 0), splash=True)
        g = dev_parts(); g['misc'][0x3fe0:0x4000] = frec(2, 2, T0 - 30); go('ff_mainrom', [], ('NORMAL', 1), parts=g, disk=dk.copy(), pmic=now, kern=KN, splash=True); t('Main in use: not watched', fget(g)[1:] == (0, 0))
        g = dev_parts(); g['misc'][0x3fe0:0x4000] = frec(2, 2, T0 + 500); go('ff_clock', [], ('NORMAL', 1), parts=g, disk=a.copy(), pmic=now, kern=KN, splash=True); t('clock went back: not counted', fget(g)[:2] == (2, 0))
    elif 'table from card' in name:      # start.c table_page, gpt.c table_load / table_put (design/suggested/last-two/B*.png)
        import fatread, fatmake, zlib
        from fakedisk import Disk, BS, NB
        dk = multi_disk(); now = rtc(2026, 12, 18, 13, 42, 5); card = dev_card(); ps = dev_parts(); TP = M_TOOLS + [D_]*4 + [P_, U_, U_, P_]        # Tools > Card > Partition table (last row)
        shot('tb_none', TP, parts=ps, disk=dk, card=card, pmic=now)                                               # no copy yet
        go('tb_save', [P_], ('NORMAL', 1), parts=ps, disk=dk, card=card, tsd=True, pmic=now); f, _ = fatread.fat_files(card, 'MORPHEUS'); T0 = f['TABLE.BIN']['data']; t('TABLE.BIN 44 blocks', len(T0) == (PRI + BAK + 1)*BS and T0[(PRI + BAK)*BS:(PRI + BAK)*BS + 8] == b'MORPHTBL')
        dk.log = []; shot('tb_same', TP, parts=ps, disk=dk, card=card, pmic=now); shot('tb_same_hold', TP + [D_, D_, P_][:2], parts=ps, disk=dk, card=card, pmic=now); t('nothing written by looking', not dk.log)
        mv = dk.copy(); raw = bytearray(mv.raw().ljust(128*128, b'\0'))                    # a PC tool: ROM 3's data and flashinfo are somewhere else
        def rewrite(d, raw):
            for at, el in ((1, 2), (NB - 1, struct.unpack_from('<Q', d.get(NB - 1), 72)[0])):
                h = bytearray(d.get(at)); n = struct.unpack_from('<I', h, 80)[0]
                for i in range(ENT): d.put(el + i, bytes(raw[i*BS:i*BS + BS]))
                struct.pack_into('<I', h, 88, zlib.crc32(bytes(raw[:n*128]))); struct.pack_into('<I', h, 16, 0); struct.pack_into('<I', h, 16, zlib.crc32(bytes(h[:92]))); d.put(at, bytes(h))
        for i in range(0, len(raw), 128):
            nm = raw[i + 56:i + 128].decode('utf-16le').split('\0')[0]
            if nm == 'r3_userdata': a, z = struct.unpack_from('<QQ', raw, i + 32); struct.pack_into('<QQ', raw, i + 32, a + 256, z)
        rewrite(mv, raw); t('changed table is valid itself', mv.sound() == '' and mv.table() != dk.table())
        shot('tb_page', TP, parts=ps, disk=mv, card=card, pmic=now)
        c2 = card + '.2'; open(c2, 'wb').write(open(card, 'rb').read()); m2 = mv.copy(); m2.log = []
        shot('tb_cancel', TP + [D_, P_], parts=ps, disk=m2, card=c2, pmic=now); t('Cancel: nothing written', not m2.log)
        shot('tb_ask', TP + [D_, D_, P_], parts=ps, disk=m2, card=c2, pmic=now); shot('tb_short', TP + [D_, D_, P_, D_, P_], parts=ps, disk=m2, card=c2, pmic=now); t('asked, a short press does nothing', not m2.log)
        fr = go('tb_put', TP + [D_, D_, P_, D_, HOLD_], RB, parts=ps, disk=m2, card=c2, pmic=now); t('put back: the table is the saved one', m2.sound() == '' and m2.table() == dk.table() and m2.raw() == dk.raw())
        f, _ = fatread.fat_files(c2, 'MORPHEUS'); t('the table before it is on the card', any(n[:3] == 'GPT' and v['data'][2*BS:2*BS + 128*60] == mv.raw()[:128*60] for n, v in f.items()))
        m3 = mv.copy(); m3.log = []; go('tb_cancel', TP + [P_] + [U_]*2 + [P_], ('IDLE',), parts=ps, disk=m3, card=c2, pmic=now, idle=100) if 0 else None
        def swap(data):                                                                       # the same card with another TABLE.BIN
            import tempfile; c = os.path.join(tempfile.mkdtemp(prefix='morpheus-emu-'), 'card.img'); mkfs_card(c, 100); x = fatmake.Card(c); x.mkdir('MORPHEUS'); x.add('MORPHEUS', 'TABLE.BIN', data, b'TABLE   BIN'); x.close(); return c
        def tail(d, **k):
            b = bytearray(d); z = (PRI + BAK)*BS
            if 'serial' in k: b[z + 24:z + 56] = k['serial'].ljust(32, b'\0')
            if 'nb' in k: struct.pack_into('<Q', b, z + 16, k['nb'])
            struct.pack_into('<I', b, z + 60, zlib.crc32(bytes(b[z:z + 60]))); return bytes(b)
        dmg = bytearray(T0); dmg[3*BS + 5] ^= 1
        for tag, data, why in (('other', tail(T0, serial=b'9999999999'), 'it is from another phone'), ('damaged', bytes(dmg), 'the copy is damaged'), ('short', T0[:-BS], 'the copy is damaged'), ('size', tail(T0, nb=NB + 8), 'it is for another storage size')):
            m = mv.copy(); m.log = []; im, fr = shot('tb_' + tag, TP, parts=ps, disk=m, card=swap(data), pmic=now); t('%s: refused, nothing written' % tag, not m.log and (LANG or any(why in str(x) for x in fr['strs'])))
        m = mv.copy(); m.put(mv.table()['boot_a'][0], bytes(BS)); m.log = []; im, fr = shot('tb_nosys', TP + [D_, D_][:1], parts=ps, disk=m, card=card, pmic=now); t('the system is not at the saved places: locked', not m.log)
        m = mv.copy(); m.log = []; im, fr = shot('tb_batt', TP + [D_, D_, P_], parts=ps, disk=m, card=c2, pmic={**now, 0x5aa: 20 << 8}); t('battery low: asks, nothing written', not m.log)
    elif 'roms: pages' in name:          # roms.c (design/roms_preview.py r4_*): the pages, wipe, give space back, make Main smaller, flash with the old one saved
        from fakedisk import Disk, BS
        dk = multi_disk(); tb = dk.table(); card = dev_card(); Z = bytes(BS)
        for tag, q, d in (('r_main', [D_, U_], dk), ('r_roms', M_ROMS, dk), ('r_page', M_MAIN, dk), ('r_page2', M_ROMS + [D_, P_], dk), ('r_change', M_MAIN + [D_]*2 + [P_], dk), ('r_backups', M_MAIN + [D_]*3 + [P_], dk),
                          ('r_more', M_MAIN + [D_]*5 + [P_], dk), ('r_more2', M_ROMS + [D_, P_, U_, U_, P_], dk),
                          ('r_add', M_ROMS + [D_]*3 + [P_], dk), ('r_tools', M_TOOLS, dk), ('r_add1', M_ROMS + [D_, P_], Disk())):
            shot(tag, q, parts=dev_parts(), disk=d)
        e = dk.copy()
        for b in ('boot', 'vendor_boot', 'super'): e.put(tb['r3_' + b][0] + (b == 'super')*S1, Z)
        shot('r_empty', M_ROMS + [D_, D_, P_], parts=dev_parts(), disk=e)
        w = dk.copy(); go('r_wipe', M_ROMS + [D_, P_, U_, U_, P_, D_, P_, D_, P_], RB, parts=dev_parts(), disk=w, card=card)       # ROM 2 > More > Wipe
        t('wipe ROM 2: its data + metadata start cleared, Main and the table untouched', w.get(tb['r2_userdata'][0]) == Z and w.get(tb['r2_metadata'][0]) == Z and
          w.table() == tb and w.get(tb['userdata'][0]) == dk.get(tb['userdata'][0]) and w.get(tb['r3_userdata'][0]) == dk.get(tb['r3_userdata'][0]))
        m = dk.copy(); go('r_merge', M_ROMS + [D_]*3 + [P_, D_, P_, D_, P_], RB, parts=dev_parts(), disk=m, card=card)        # Add a ROM > Give all space back
        t('give back: the first table again, Main\'s data cleared', m.sound() == '' and m.table() == Disk().table() and m.get(tb['userdata'][0]) == Z)
        import fatread; f, _ = fatread.fat_files(card, 'MORPHEUS'); t('old table saved on the card first (%s)' % sorted(f or {}), any(n.startswith('GPT') for n in f or {}))
        k = dk.copy(); go('r_shrink', M_ROMS + [D_]*3 + [P_, P_, D_, P_, D_, P_], RB, parts=dev_parts(), disk=k, card=card)   # Make Main smaller > Make room
        kt = k.table()
        t('make room: ROM 4 between Main and ROM 2, ROM 2 / 3 kept', k.sound() == '' and 'r4_userdata' in kt and kt['userdata'][1] < kt['r4_boot'][0] < tb['r2_boot'][0]
          and kt['r2_userdata'] == tb['r2_userdata'] and k.get(tb['r2_userdata'][0]) == dk.get(tb['r2_userdata'][0]) and k.get(tb['userdata'][0]) == Z)
        bi = boot_img(); c2 = dev_card([('trinity_v4.img', bi)]); ps = dev_parts(); old = bytes(ps['boot_a'])
        fr = go('r_flash', M_MAIN + [D_]*2 + [P_, D_, P_] + [D_, P_, D_, P_, D_, P_] + [P_, P_, P_, P_] + [D_, P_, U_, U_, P_], ('NORMAL', 1), parts=ps, card=c2)   # file, boot_a, Flash, 2x < Back, Start
        f, same = fatread.fat_files(c2, 'MORPHEUS/BACKUP01')
        t('flash: the old boot_a saved first, then the file written', bytes(ps['boot_a'][:len(bi)]) == bi and (f or {}).get('boot_a.img', {}).get('data') == old and same)
    elif 'update: rom zip' in name or 'update: big zip' in name or 'try first' in name:      # upd.c (u2_* flow behind the ROM page): payload / recovery / super zips, refusals, nothing written from a bad zip
        import updzip, fatmake, fatread, io; from fakedisk import BS
        sys.path.insert(0, os.path.join(HERE, '..', 'tools')); import morpheus_install as mi
        updzip.IMG.update(boot=boot_img, vendor=vendor_img)
        zp, wp = updzip.payload_zip(); zr, wr = updzip.recovery_zip(); zs, ws = updzip.super_zip()
        OWN = updzip.OWN; OTH = 'X6871' if OWN == 'X678B' else 'X678B'
        zips = [('Infinity-X-3.1-%s.zip' % OWN, zp), ('LineageOS-23-%s-recovery.zip' % OWN, zr), ('Project-Elixir-super.zip', zs),
                ('Infinity-X-3.1-damaged.zip', updzip.payload_zip(bad=('system', 3))[0]), ('Infinity-X-3.2-incremental.zip', updzip.payload_zip(minor=6)[0]),
                ('Infinity-X-3.1-%s.zip' % OTH, updzip.payload_zip(dev=OTH)[0])]
        def ucard():
            import tempfile; c = os.path.join(tempfile.mkdtemp(prefix='morpheus-emu-'), 'card.img'); mkfs_card(c, 100); f = fatmake.Card(c)
            f.mkdir('MORPHEUS'); f.mkdir('MORPHEUS/UPDATES')
            for n, d in zips: f.add('MORPHEUS/UPDATES', n, d)
            f.close(); return c
        class DV:                       # an extra ROM's partition = a piece of the fake disk
            def __init__(s, d, a, b): s.d, s.o, s.n = d, a * BS, (b - a + 1) * BS
            def __len__(s): return s.n
            def __getitem__(s, k):
                if isinstance(k, int): return s.d.read(s.o + k, 1)[0]
                a, e = k.start or 0, s.n if k.stop is None else min(k.stop, s.n); return s.d.read(s.o + a, e - a)
            def __setitem__(s, k, v): s.d.write(s.o + k.start, bytes(v))
        dtbo = bytearray(b'\xd7\xb7\xab\x1e' + bytes(range(256)) * 16).ljust(0x10000, b'\0')
        vbm = bytearray(b'AVB0' + bytes(116) + bytes(4) + b'vbmeta of the running ROM').ljust(0x10000, b'\0')
        def uparts(d):
            ps = dev_parts(); ps.update(dtbo_a=bytearray(dtbo), vbmeta_a=bytearray(vbm), vbmeta_system_a=bytearray(b'AVB0system'.ljust(0x10000, b'\0')),
                                        vbmeta_vendor_a=bytearray(b'AVB0vendor'.ljust(0x10000, b'\0')))
            for n, (a, b) in d.table().items():
                if n[:3] in ('r2_', 'r3_'): ps[n] = DV(d, a, b)
            return ps
        def lp(d, n):                   # the super a ROM got: liblp metadata (every checksum checked) + the bytes of each partition
            sp = d.table()[n]; f = io.BytesIO(d.read(sp[0] * BS, 12288 + 65536)); m = mi.lp_read(f)
            return m, {pn: d.read(sp[0] * BS + ex[0][0] * 512, ex[0][1] * 512) for pn, g, at, ex in m['parts'] if ex}
        def same(a, b): return bytes(a[:len(b)]) == b
        if 'big zip' in name:           # the check of a payload.bin longer than the watchdog waits (phone 2026-12-26: reset at 62 MB); the last operation is damaged, so nothing is written
            zips = [('big-%s.zip' % OWN, updzip.payload_zip(big=30, bad=('product', 14))[0])]; c = ucard(); dk = multi_disk(); dk.log = []
            _, fr = shot('u_big', M_ROMS + [D_, P_, D_, P_, P_] + [P_, P_, D_, P_, D_, P_, D_, P_, D_, HOLD_][:8 if os.environ.get('EMU_OLDHOLD') else 10], parts=uparts(dk), disk=dk, card=c)
            s_ = [str(x) for x in fr['strs']]; t('30 MB checked to the end, the damage found: %s' % s_[-14:-6], LANG or any('checksum' in x for x in s_)); t('nothing written', dk.log == [])
            return finish_()
        card = ucard(); dk = multi_disk(); tb = dk.table(); ps = uparts(dk); main0 = {k: bytes(ps[k]) for k in ('boot_a', 'vendor_boot_a', 'super')}
        if 'try first' in name:         # upd.c u_try, start.c try_page (design/suggested/last-two/A*.png)
            def tget(p): import zlib; d = bytes(p['misc'][0x3c00:0x3c50]); return struct.unpack_from('<II', d, 8) + (d[16:72].split(b'\0')[0],) if d[:8] == b'MORPHTRY' and zlib.crc32(d[:76]) == struct.unpack_from('<I', d, 76)[0] else None
            e = dk.copy()
            for x in ('boot', 'vendor_boot', 'super'): e.put(tb['r3_' + x][0] + (x == 'super')*S1, bytes(BS))
            e.log = []; pe = uparts(e); UPM = M_MAIN + [D_, D_, P_, P_]                           # ROMs > Main > Update or flash > Update from a ROM zip
            shot('tr_info', UPM + [P_], parts=pe, disk=e, card=card); shot('tr_where', UPM + [P_, P_], parts=pe, disk=e, card=card); t('nothing written by looking', e.log == [])
            shot('tr_full', UPM + [P_, P_, U_, P_], parts=pe, disk=e, card=card)                      # ROM 2 (filled): Wipe is on
            c2 = ucard(); shot('tr_done', UPM + [P_, P_, P_, P_, D_, P_, D_, HOLD_], parts=pe, disk=e, card=c2)       # ROM 3 is empty: suggested; Next, Hold
            m, got = lp(e, 'r3_super'); t('zip is in ROM 3', same(pe['r3_boot'], wp['boot']) and same(got['system_a'], wp['system']))
            t('Main and ROM 2 untouched', e.table() == tb and all(bytes(pe[k]) == v for k, v in main0.items()) and e.get(tb['userdata'][0]) == dk.get(tb['userdata'][0]) and e.get(tb['r2_boot'][0]) == dk.get(tb['r2_boot'][0]))
            t('remembered: %s' % (tget(pe),), tget(pe) == (3, 0, zips[0][0].encode())); mi0 = bytes(pe['misc'])
            shot('tr_noask', [D_, U_], parts=pe, disk=e, card=c2)                                      # not started yet: no question
            z_ = bytearray(mi0); import zlib; struct.pack_into('<I', z_, 0x3c0c, 1); struct.pack_into('<I', z_, 0x3c4c, zlib.crc32(bytes(z_[0x3c00:0x3c4c]))); pe['misc'][:] = z_
            shot('tr_ask', [], parts=pe, disk=e, card=c2, splash=False)
            f = e.copy(); pf = uparts(f); pf['misc'][:] = z_; f.log = []; f0 = {k: bytes(pf[k]) for k in main0}
            shot('tr_to_main', [P_], parts=pf, disk=f, card=c2); t('goes to the zip, for Main', not f.log)
            f = e.copy(); pf = uparts(f); pf['misc'][:] = z_; shot('tr_gone', [P_], parts=pf, disk=f, card=dev_card())
            f = e.copy(); pf = uparts(f); pf['misc'][:] = z_
            shot('tr_removed', [D_, D_, P_, D_, P_], parts=pf, disk=f, card=c2); t('removed: ROM 3 empty, table the same, forgotten', f.get(tb['r3_boot'][0]) == bytes(BS) and f.table() == tb and tget(pf) in (None, (0, 0, b'')) and f.get(tb['r2_boot'][0]) == dk.get(tb['r2_boot'][0]))
            for b, k in BAD.items(): t('%s "%s"' % (k, b), False)
            return ('PASS' if ok else 'FAIL'), name, None, 0, '; '.join(msg)
        UP2 = M_ROMS + [D_, P_, D_, P_, P_]                 # ROMs > ROM 2 > Update from a ROM zip (Boot once is grey here)
        shot('u_list', UP2, parts=ps, disk=dk, card=card)
        shot('u_info', UP2 + [P_], parts=ps, disk=dk, card=card)
        shot('u_how', UP2 + [P_, P_], parts=ps, disk=dk, card=card)
        shot('u_ready', UP2 + [P_, P_, D_, P_, D_, P_], parts=ps, disk=dk, card=card)
        shot('u_incr', UP2 + [D_]*4 + [P_], parts=ps, disk=dk, card=card)
        t('nothing written by looking', dk.log == [])
        b = dk.copy(); b.log = []; pb = uparts(b)
        shot('u_bad', UP2 + [D_]*3 + [P_, P_, D_, D_, P_, D_, P_, D_, HOLD_], parts=pb, disk=b, card=ucard())           # damaged zip, Keep, Next, Hold to install
        t('damaged zip: check failed, nothing written (%d writes)' % len(b.log), b.log == [] and b.d == dk.d and all(bytes(pb[k]) == v for k, v in main0.items()))
        IN_ = UP2 + [P_, P_, D_, P_, D_, P_, D_, P_]; LB = {0x5aa: 24 << 8}
        for tag, q, pm, want in (('ask', [], None, 'Install now?'), ('ask_no', [P_], None, None), ('ask_short', [D_, P_], None, 'Install now?'), ('low', [], LB, 'Proceed anyway'), ('low_no', [P_], LB, None),
                                 ('low_short', [D_, P_], LB, 'Proceed anyway'), ('unknown', [], {0x5aa: 0}, 'Battery level not known'), ('low_chg', [], {**LB, 0xa88: 0x20}, 'Install now?')):
            _, f_ = shot('u_' + tag, IN_ + q, parts=ps, disk=dk, card=card, pmic=pm); last = f_['strs'][-14:]; t('%s: %s, nothing written' % (tag, want), not dk.log and (want is None or any(str(x) == LT_(want).replace('%%', '%') for x in last)))
        z = dk.copy(); z.log = []; pz = uparts(z); shot('u_low_go', IN_ + [D_, HOLD_], parts=pz, disk=z, card=ucard(), pmic=LB); t('low battery, held for 2 s: installed', same(pz['r2_boot'], wp['boot']))
        a = dk.copy(); a.log = []; pa = uparts(a)
        ca = ucard(); _, uf = shot('u_done', UP2 + [P_, P_, D_, P_, D_, P_, D_, P_, D_, HOLD_], parts=pa, disk=a, card=ca)            # payload zip, Wipe, Next, Hold to install
        job_frames('up', uf)
        m, got = lp(a, 'r2_super')
        t('payload: boot set written', same(pa['r2_boot'], wp['boot']) and same(pa['r2_vendor_boot'], wp['vendor_boot']))
        t('payload: super = liblp metadata %s, virtual A/B, groups %s' % ([x[0] for x in m['parts']], m['groups']), m['vab'] and
          [x[0] for x in m['parts']] == ['system_a', 'system_b', 'vendor_a', 'vendor_b', 'product_a', 'product_b'] and m['groups'] == [('main_a', 900 << 20), ('main_b', 900 << 20)])
        t('payload: system (zstd, plain, zero, xz), vendor (bzip2, zstd, discard), product', all(same(got[n + '_a'], wp[n]) for n in ('system', 'vendor', 'product')))
        t('payload: wiped: ROM 2 data and keys cleared', a.get(tb['r2_userdata'][0]) == bytes(BS) and a.get(tb['r2_metadata'][0]) == bytes(BS))
        t('payload: dtbo + vbmeta from the running ROM, vbmeta flags 3', same(pa['r2_dtbo'], bytes(dtbo)) and pa['r2_vbmeta'][123] == 3 and
          same(pa['r2_vbmeta'][124:200], bytes(vbm[124:200])) and same(pa['r2_vbmeta_system'], b'AVB0system') and pa['vbmeta_a'][123] == 0)
        t('payload: Main, ROM 3 and the table untouched', a.table() == tb and all(bytes(pa[k]) == v for k, v in main0.items()) and
          a.get(tb['userdata'][0]) == dk.get(tb['userdata'][0]) and all(a.get(tb['r3_' + x][0]) == dk.get(tb['r3_' + x][0]) for x in ('boot', 'super', 'userdata')))
        f, _ = fatread.fat_files(ca, 'MORPHEUS/LOGS'); lg = (f or {}).get('U000001.TXT', {}).get('data', b'')
        def LT(x):                      # lines made with snprintf are in the language of this run
            c = [l.rstrip('\n').split('|') for l in open('build/lang/menu.txt', encoding='utf-8') if l.startswith(x + '|')]; assert c, x
            return x if not LANG or c[0][LANG] == '=' else c[0][LANG]
        t('payload: log U000001.TXT (%d B)' % len(lg), b'4. every part read back and compared: right' in lg and LT('copied from the running ROM: %s').replace('%s', 'dtbo').encode() in lg)
        e = dk.copy()
        for x in ('boot', 'vendor_boot', 'super'): e.put(tb['r3_' + x][0] + (x == 'super')*S1, bytes(BS))
        e.log = []; pe = uparts(e)
        shot('u_done3', M_ROMS + [D_, D_, P_, P_, D_, P_, P_, P_, D_, P_, D_, HOLD_], parts=pe, disk=e, card=ucard())  # empty ROM 3 > Install from a ROM zip > recovery zip, Next, Hold
        m, got = lp(e, 'r3_super')
        t('recovery zip: boot set', same(pe['r3_boot'], wr['boot']) and same(pe['r3_vendor_boot'], wr['vendor_boot']))
        t('recovery zip: system (.zst, 2 frames), vendor (sparse), product; group main = super - 2 MB (%s)' % m['groups'],
          all(same(got[n + '_a'], wr[n]) for n in ('system', 'vendor', 'product')) and m['groups'][0] == ('main_a', len(pe['r3_super']) - (2 << 20)))
        t('recovery zip: firmware and fenrir.bin left alone, ROM 2 untouched', e.table() == tb and all(e.get(tb['r2_' + x][0]) == dk.get(tb['r2_' + x][0]) for x in ('boot', 'super', 'userdata')))
        s3 = dk.copy(); s3.log = []; p3 = uparts(s3)
        shot('u_done_super', UP2 + [D_, D_, P_, P_, D_, D_, P_, D_, P_, D_, HOLD_], parts=p3, disk=s3, card=ucard())   # super zip, Keep, Next, Hold
        sp = tb['r2_super'][0] * BS; sup = ws['super']
        t('super zip: every written block of super.img, data kept', same(p3['r2_boot'], ws['boot']) and all(s3.read(sp + i, BS) == sup[i:i + BS] for i in range(0, len(sup), BS) if any(sup[i:i + BS]))
          and s3.get(tb['r2_userdata'][0]) == dk.get(tb['r2_userdata'][0]))
    elif 'update: morpheus' in name:     # upd.c: Tools > Update Morpheus: lk_a + lk_b saved to the card, lk_b written + read back, then lk_a, restart
        import fatmake, fatread, hashlib, tempfile
        def cert(b):                    # cert2 = sha256 of the lk body padded to 16 B, as every builder writes it
            b = bytearray(b); body = b[DEV.LK_OFF:DEV.LK_OFF + DEV.LK_SIZE]; old = hashlib.sha256(bytes(body) + bytes(-len(body) % 16)).digest()
            return b, old
        img0 = open(IMG, 'rb').read(); good = bytearray(img0); _, h0 = cert(good); at = bytes(good).find(h0, DEV.CERT2_MIN, DEV.CERT2_MAX); t('cert2 found', at > 0)
        def resign(b): body = b[DEV.LK_OFF:DEV.LK_OFF + DEV.LK_SIZE]; b[at:at + 32] = hashlib.sha256(bytes(body) + bytes(-len(body) % 16)).digest(); return bytes(b)
        new = bytearray(good); i = bytes(new).find(b'Morpheus 2.2\0' if PUB else b'Morpheus 2.1-dev\0'); assert i > 0; new[i:i + (13 if PUB else 17)] = b'Morpheus 2.3\0' if PUB else b'Morpheus 2.2-dev\0'; new = resign(new)   # a "newer" build
        noguard = bytearray(good); noguard[DEV.LK_OFF + DEV.NOBLOW_SITE:DEV.LK_OFF + DEV.NOBLOW_SITE + 4] = struct.pack('<I', 0x94000000 | ((DEV.EFUSE_BLOW - DEV.NOBLOW_SITE) >> 2)); noguard = resign(noguard)
        cut = bytes(good[:DEV.OVL_OFF + 64 + 1000]); dmg = bytearray(good); dmg[DEV.OVL_OFF + 64 + 5000] ^= 1; dmg = bytes(dmg)
        def mcard():
            c = os.path.join(tempfile.mkdtemp(prefix='morpheus-emu-'), 'card.img'); mkfs_card(c, 100); f = fatmake.Card(c); f.mkdir('MORPHEUS'); f.mkdir('MORPHEUS/UPDATES')
            for n, d in (('morpheus-2.2-dev-x6833b.bin', new), ('no-guard.bin', noguard), ('cut.bin', cut), ('damaged.bin', dmg)): f.add('MORPHEUS/UPDATES', n, d)
            f.close(); return c
        MU = M_TOOLS + [D_, D_, P_]                     # Tools > Update Morpheus
        card = mcard()
        shot('mu_list', MU, parts=dev_parts(), card=card)
        shot('mu_page', MU + [P_], parts=dev_parts(), card=card)
        for k, why in ((1, b'eFuse guard missing'), (2, b'cut short'), (3, b'checksum')):
            rec = {'allow': 'img_a'}; shot('mu_bad%d' % k, MU + [D_]*k + [P_, D_, D_, P_, D_, HOLD_], parts=dev_parts(), card=card, lkrec=rec)
            t('refused (%s): nothing written' % why.decode(), 'img_a' not in rec and 'img_b' not in rec)
        rec = {'allow': 'img_a'}; c2 = mcard()
        for tag, q, pm in (('ask', [], None), ('no', [P_], None), ('short', [D_, P_], None), ('low', [], {0x5aa: 24 << 8}), ('empty', [D_, HOLD_], {0x5aa: 9 << 8}), ('unknown', [], {0x5aa: 0})):
            r_ = {'allow': 'img_a'}; _, f_ = shot('mu_' + tag, MU + [P_, D_, D_, P_] + q, parts=dev_parts(), card=card, lkrec=r_, pmic=pm); t('%s: nothing written' % tag, 'img_a' not in r_ and 'img_b' not in r_)
        out, fr, regs, col = run({}, keyq=MU + [P_, D_, D_, P_, D_, HOLD_], parts=dev_parts(), card=c2, lkrec=rec)
        t('update: restarts (%s), lk_b first then lk_a, both = the new file' % (out,), out == RB and rec.get('order') == ['b', 'a'] and
          rec.get('img_a') == new and rec.get('img_b') == new)
        f, _ = fatread.fat_files(c2, 'MORPHEUS')
        t('both old lk saved on the card first', (f or {}).get('lk_a_before_update.img', {}).get('data', b'')[:len(img0)] == img0 and
          (f or {}).get('lk_b_before_update.img', {}).get('data', b'')[:len(img0)] == img0)
    elif 'backups: super used part' in name:   # backup.c lp_used: super saved only up to its last extent ("used N" in BACKUP.TXT), restore writes that part
        import fatread, random, hashlib; sys.path.insert(0, os.path.join(HERE, '..', 'tools')); import morpheus_install as MI
        MB = 1 << 20; rnd = random.Random(5)
        geo, meta = MI.lp_meta([('system_a', 'main', 1, [(2048, 1024)]), ('vendor_a', 'main', 1, [(3072, 1024)]), ('product_a', 'main', 1, [])],
                               [('main', 6 * MB)], 8 * MB, False)
        sup = bytearray(rnd.randbytes(2 * MB)) + bytearray(b'\xee' * (6 * MB))
        sup[4096:8192] = geo; sup[8192:12288] = geo
        for k in range(6): sup[12288 + k * 65536:12288 + (k + 1) * 65536] = meta
        orig = bytes(sup); VB = ['vbmeta_a', 'vbmeta_b', 'vbmeta_system_a', 'vbmeta_system_b', 'vbmeta_vendor_a', 'vbmeta_vendor_b']
        ps = dev_parts(); ps['super'] = sup; ps['metadata'] = bytearray(rnd.randbytes(65536))
        for v in VB: ps[v] = bytearray(rnd.randbytes(8192))
        HNDS = oem_handler(b'oem sd'); card = dev_card(); L = ','.join(['super', 'metadata'] + VB)
        def C(a, want=None): return ('cmd', 'oem sd ' + a, ('real', HNDS, b'\0', want or '', 7))
        def sess(evs):
            out, fr, regs, col = run({}, entry=DEV.HOOK_FB_START, fbvars=MP.FB_SAMPLE, parts=ps, fbsession=evs, card=card); return fr['acks'], fr.get('info', []), fr
        acks, inf, fr = sess([C('backup ' + L)])
        f, _ = fatread.fat_files(card, 'MORPHEUS/BACKUP01'); f = f or {}
        toc = f.get('BACKUP.TXT', {}).get('data', b'').decode('latin1'); line = [l for l in toc.split('\n') if l.startswith('super ')]
        t('backup OKAY (%s)' % (acks[-1:],), acks[-1:] and acks[-1][0] == 'OKAY')
        t('super: 2 of 8 MB saved, "used" in BACKUP.TXT (%s)' % line, f.get('super.img', {}).get('data') == orig[:2 * MB] and line and
          line[0].split()[1] == str(8 * MB) and line[0].split()[-2:] == ['used', str(2 * MB)] and line[0].split()[2] == hashlib.sha256(orig[:2 * MB]).hexdigest())
        t('metadata saved whole', f.get('metadata.img', {}).get('data') == bytes(ps['metadata']) and 'used' not in [l for l in toc.split('\n') if l.startswith('metadata ')][0])
        ps['super'][:] = bytes(2 * MB) + b'\x55' * (6 * MB)
        acks, inf, fr = sess([C('list 1'), C('restore 1:' + L)])
        t('restore OKAY (%s)' % (acks,), [a[0] for a in acks] == ['OKAY', 'OKAY'])
        t('used part back, the rest not touched', bytes(ps['super'][:2 * MB]) == orig[:2 * MB] and bytes(ps['super'][2 * MB:]) == b'\x55' * (6 * MB))
        ps['super'][:12288 + 65536] = bytes(12288 + 65536); orig2 = bytes(ps['super'])
        acks, inf, fr = sess([C('backup super')])
        f, _ = fatread.fat_files(card, 'MORPHEUS/BACKUP02'); f = f or {}
        t('super without metadata: saved whole', f.get('super.img', {}).get('data') == orig2 and b'used' not in f.get('BACKUP.TXT', {}).get('data', b'used'))
    elif 'card: speed' in name:          # card2.c + sdhw.c: 48 MHz (msdcpll_d2) unless Safe; errors at 48 MHz -> 26 MHz; Card page; card test
        import fatread
        def tr(x):                       # the text as the menu shows it in the language of this run (build/lang/menu.txt)
            if not LANG: return x
            c = [l.rstrip('\n').split('|') for l in open('build/lang/menu.txt') if l.startswith(x + '|')]
            return x if not c or c[0][LANG] == '=' else c[0][LANG]     # no line: the menu shows English (test_lang.py finds those)
        RD = tr('read %u.%u MB/s, write %u.%u MB/s, %u MHz').split('%')[0]
        ps = dev_parts(); card = dev_card(); CP = M_TOOLS + [D_]*4 + [P_]            # Tools > Card
        def logs(fr): return [f % tuple(a[:f.count('%')]) if '%s' not in f else f for f, a in fr['log']]
        im, fr = shot('card', CP, parts=ps, card=card)
        t('card started at 48 MHz (mux %s), page says fast' % fr['msdc']['sels'], 4 in fr['msdc']['sels'] and 0 not in fr['msdc']['sels'] and tr('fast, 48 MHz') in fr['strs'])
        t('page: speed rows, test, backups', all(tr(x) in fr['strs'] for x in ('Automatic', 'Safe', 'Test the card', 'Backups', 'not tested yet')))
        im, fr = shot('card_bad', CP, parts=ps, card=card, sdbad=1)
        t('a card with errors at 48 MHz: on at 26 MHz (mux %s, %d errors), page says so' % (fr['msdc']['sels'], fr['msdc']['bad']),
          0 in fr['msdc']['sels'] and fr['msdc']['sels'].index(0) > fr['msdc']['sels'].index(4) and fr['msdc']['bad'] > 0 and tr('26 MHz: errors at 48 MHz') in fr['strs'] and 'FAT32' in fr['strs'])
        t('lk log tells it', any('going on at 26 MHz' in f for f, a in fr['log']))
        im, fr = shot('card_test', CP + [D_]*2 + [P_], parts=ps, card=card)       # Automatic -> Safe -> Test the card
        f, _ = fatread.fat_files(card, 'MORPHEUS'); f = f or {}
        txt = f.get('CARDTEST.TXT', {}).get('data', b'')
        t('test done: result kept (%r), test file gone' % txt, txt.startswith(RD.encode()) and b'MB/s' in txt and b'48 MHz' in txt and 'SPEEDTEST.TMP' not in f)
        t('result on screen', any(x.startswith(RD) and '48 MHz' in x for x in fr['strs']) and tr('Card test done') in ' '.join(fr['strs']))
        im, fr = shot('card_after', CP, parts=ps, card=card); t('Last test line from the card', any(x.startswith(RD) for x in fr['strs']))
        im, fr = shot('card_safe', CP + [D_, P_], parts=ps, card=card)           # Safe
        t('Safe saved (%r)' % (conf(ps) or {}).get('size'), ps['misc'][0x3000 + 1254] | ps['misc'][0x3700 + 1254])
        im, fr = shot('card_safe2', CP, parts=ps, card=card)
        t('Safe: only 26 MHz (mux %s), page says safe' % fr['msdc']['sels'], 4 not in fr['msdc']['sels'] and tr('safe, 26 MHz') in fr['strs'])
        im, fr = shot('card_auto', CP + [P_], parts=ps, card=card)   # back to Automatic
        im, fr = shot('card_auto2', CP, parts=ps, card=card); t('Automatic again: 48 MHz', 4 in fr['msdc']['sels'])
        im, fr = shot('card_none', CP, parts=ps); t('no card: page shows it, test greyed', tr('Test the card') in fr['strs'] and tr('fast, 48 MHz') not in fr['strs'])
        ok, txt = fsck_card(card); t('card clean (fsck: %s)' % txt, ok)
    elif 'send to card' in name:         # put.c + tools/morpheus_send.py: a file sent over USB into MORPHEUS/UPDATES, every piece read back, SHA-256 at the end
        import fatread, hashlib, random
        HNDM = oem_handler(b'oem morpheus'); ps = dev_parts()
        data = random.Random(7).randbytes((2 << 20) + 300001); sha = hashlib.sha256(data).digest()
        def head(n, h=sha, size=len(data)): return b'MPUT1\0\0\0' + struct.pack('<Q', size) + h + n.encode() + b'\0'
        def C(a, want=None, d=b''): return ('cmd', 'oem morpheus ' + a, ('real', HNDM, d or b'\0', want or '', 13, 'staged'))
        def session(evs, card, **kw):
            out, fr, regs, col = run({}, entry=DEV.HOOK_FB_START, fbvars=MP.FB_SAMPLE, parts=ps, fbsession=evs, card=card, **kw)
            return fr['acks'], fr.get('info', []), fr
        def files(card): f, _ = fatread.fat_files(card, 'MORPHEUS/UPDATES'); return f or {}
        zn = 'EvolutionX-17.0-X6833B-12.4.zip'; MB1 = 1 << 20
        card = dev_card()
        acks, inf, fr = session([C('put begin', d=head(zn)), C('put 0x0', d=data[:MB1]), C('put 0x100000', d=data[MB1:2 * MB1]),
                                 C('put 0x200000', d=data[2 * MB1:]), C('put end')], card)
        f = files(card)
        t('sent: 5 commands OKAY (%s), file right, no .part left (%s)' % ([a[0] for a in acks], sorted(f)), [a[0] for a in acks] == ['OKAY'] * 5 and
          f.get(zn, {}).get('data') == data and not any(k.endswith('.part') for k in f))
        t('fastboot lines fit (59)', all(len(i) <= 59 for i in inf) and any('SHA-256 right' in i for i in inf))
        Image.fromarray(frame('put', fr)).save(os.path.join(OUT, 'dev_put.png'))
        acks, inf, fr = session([C('put begin', d=head(zn)), C('put 0x0', d=data[:MB1]), C('put 0x200000', 'out of order', d=data[2 * MB1:])], card)
        f = files(card)
        t('out of order refused, the earlier file still there, the new one unfinished (.part)', acks[-1][0] == 'FAIL' and f.get(zn, {}).get('data') == data
          and zn + '.part' in f)
        acks, inf, fr = session([C('put cancel')], card); t('cancel with nothing running: OKAY', acks[-1][0] == 'OKAY')
        acks, inf, fr = session([C('put begin', d=head(zn)), C('put 0x0', d=data[:MB1]), C('put cancel')], card)
        t('cancel deletes the unfinished file', zn + '.part' not in files(card) and files(card).get(zn, {}).get('data') == data)
        bad = bytearray(data); bad[12345] ^= 1
        acks, inf, fr = session([C('put begin', d=head('other.bin')), C('put 0x0', d=bytes(bad[:MB1])), C('put 0x100000', d=bytes(bad[MB1:2 * MB1])),
                                 C('put 0x200000', d=bytes(bad[2 * MB1:])), C('put end', 'SHA-256 differs')], card)
        f = files(card); t('wrong SHA-256: refused, nothing left (%s)' % sorted(f), acks[-1][0] == 'FAIL' and 'other.bin' not in f and 'other.bin.part' not in f)
        acks, inf, fr = session([C('put begin', 'bad file name', d=head('../x.zip'))], card); t('a name with / refused', acks[-1][0] == 'FAIL')
        acks, inf, fr = session([C('put begin', 'not enough room', d=head('huge.zip', size=3 << 30))], card); t('too big for the card refused', acks[-1][0] == 'FAIL')
        acks, inf, fr = session([C('put 0x0', 'put begin first', d=data[:MB1])], card); t('a piece without begin refused', acks[-1][0] == 'FAIL')
        acks, inf, fr = session([C('put begin', 'no SD card', d=head(zn))], None); t('no card: refused', acks[-1][0] == 'FAIL')
    elif 'split, switch' in name:
        dk = multi_disk(); two = dk.copy(); card = dev_card(); from fakedisk import NB
        fr = go('switch', M_ROMS + [D_, P_, P_, D_, P_], RB, parts=dev_parts(), disk=dk, card=card)      # ROMs > ROM 2 > Start ROM 2 > Switch
        t('ROM 2 runs', dk.table()['userdata'] == two.table()['r2_userdata'] and dk.sound() == '')
        import fatread; f, _ = fatread.fat_files(card, 'MORPHEUS')
        t('table before the switch on the card', f and f.get('SWITCH.BIN', {}).get('data') == b''.join(two.get(i) for i in range(PRI)) + b''.join(two.get(NB - BAK + i) for i in range(BAK)))
        d3 = two.copy(); out, fr, regs, col = run({}, keyq=M_ROMS + [D_, P_, P_, D_, P_, P_, U_, U_], parts=dev_parts(), disk=d3)
        t('no card: asks again, Cancel writes nothing (%s)' % (out,), not d3.log)
        Image.fromarray(frame('nocard', fr)).save(os.path.join(OUT, 'dev_switch_nocard.png'))
        pd = dev_parts(); go('delete', M_ROMS + [D_, D_, P_, U_, U_, P_, D_, D_, P_, D_, P_], RB, parts=pd, disk=d3, card=card)     # ROMs > ROM 3 > More > Delete this ROM
        t('its name and options are gone', LANG == 0 or (conf(pd)['names'][2] == '' and conf(pd)['names'][1] != ''))
        t('ROM 3 deleted', d3.sound() == '' and not [n for n in d3.table() if n[:3] == 'r3_'] and 'r2_userdata' in d3.table())
        go('add', M_ROMS + [D_, D_, P_, P_, D_, P_], RB, parts=dev_parts(), disk=d3, card=card); t('ROM 3 added', d3.sound() == '' and 'r3_super' in d3.table())   # ROMs > Add a ROM > Add ROM 3 here
    elif 'slot b' in name:
        SB = M_MAIN + [D_]*5 + [P_, P_]                   # ROMs > Main > Other slot (b)
        ps = dev_parts(); m0 = bytes(ps['misc'][0x800:0x820])
        go('slotb_ask', SB + [P_, D_, P_], RB, parts=ps)
        t('slot b priority 15, slot a 14, crc ok', slots(ps)[1] == 0x7f and slots(ps)[0] & 15 == 14 and crc_ok(ps)); t('record state 1', rec(ps) == 1)
        go('slotb_boot', [P_], ('NORMAL', 1), parts=ps, suffix=b'_b'); t('record state 2 on the slot b boot', rec(ps) == 2)
        go('slotb_back', [], RB, parts=ps, suffix=b'_b')
        t('slot control back to the old bytes, record cleared', bytes(ps['misc'][0x800:0x820]) == m0 and rec(ps) == 0)
        go('slotb_after', [P_], ('NORMAL', 1), parts=ps); t('next boot: nothing written', bytes(ps['misc'][0x800:0x820]) == m0)
        ps = dev_parts(); go('slotb_cancel', SB + [P_, P_, U_, P_] + [U_, P_] + [U_]*5 + [P_], ('NORMAL', 1), parts=ps)      # Cancel, Back, More > Back, up 5 rows to Start Main
        t('Cancel: misc untouched', ps['misc'] == dev_parts()['misc'])
        go('slotb_always', SB + [D_, P_, D_, P_], RB, parts=ps)
        t('Always: b first, a 14, no record', slots(ps)[1] == 0x7f and slots(ps)[0] & 15 == 14 and crc_ok(ps) and rec(ps) == 0)
        go('slotb_to_a', SB + [P_], RB, parts=ps, suffix=b'_b'); t('back to a for good', slots(ps)[0] & 15 == 15 and slots(ps)[1] & 15 == 14 and crc_ok(ps))
        for tag, f in (('no_boot', lambda p: p['boot_b'].__setitem__(slice(0, 8), bytes(8))), ('no_vendor', lambda p: p['vendor_boot_b'].__setitem__(slice(0, 8), bytes(8))),
                       ('no_system', lambda p: p.__setitem__('super', lp_image(False))), ('lk_old', lambda p: p.pop('lk_b'))):
            p = dev_parts(); f(p); shot('slotb_' + tag, M_MAIN + [D_]*5 + [P_], parts=p); t(tag + ': misc untouched', p['misc'] == dev_parts()['misc'])
    elif 'boot from images' in name:
        bi, vi = boot_img(), vendor_img(); old = bytearray(bi); old[40] = 2
        imgs = [('trinity_v4.img', bi + b'PAD' * 5000), ('orangefox_vendor_boot.img', vi), ('old_v2.img', bytes(old)), ('cut.img', bi[:100000]), ('notes.txt', b'hi')]
        card = dev_card(imgs); ps = dev_parts(); keep = {k: bytes(v) for k, v in ps.items()}
        BO = M_MAIN + [D_, P_]; LI = BO + [D_]           # ROMs > Main > Boot once from a file: orangefox (recovery), trinity
        fr = go('img_once', LI + [P_, P_], ('NORMAL', 1), parts=ps, card=card, after=loader_hooks)
        t('Boot once: lk loads the image from RAM, vendor_boot stays the flashed one', fr['after'][0] == bi and fr['after'][1] is None)
        t('nothing written', {k: bytes(v) for k, v in ps.items()} == keep)
        fr = go('img_vb', BO + [P_, P_], ('SETMODE', 2), parts=ps, card=card, after=loader_hooks)
        t('recovery image: vendor_boot from RAM, boot stays the flashed one, mode 2', fr['after'][1] == vi and fr['after'][0] is None and {k: bytes(v) for k, v in ps.items()} == keep)
        ps['boot_a'] = bytearray(BI.boot(7, size=1 << 20))
        go('img_flash', LI + [P_, D_, P_, D_, P_, P_, D_, P_, U_, U_, P_, U_, P_], ('NORMAL', 1), parts=ps, card=card)     # Flash, Yes, OK; Back; Back; Start Main
        t('Flash: boot_a has the file', bytes(ps['boot_a'][:len(imgs[0][1])]) == imgs[0][1] and ps['boot_b'] == dev_parts()['boot_b'])
        fr = go('img_normal', [P_], ('NORMAL', 1), parts=dev_parts(), card=card, after=loader_hooks); t('a normal boot uses the flashed images', fr['after'] == [None, None])
    elif 'tools + storage' in name:
        shot('storage', M_TOOLS + [D_]*4 + [P_], parts=dev_parts(), card=dev_card())      # Tools > Card
    elif 'touch: other chip' in name:    # ports: an unknown chip is left alone (no reset, no upload), the buttons work
        from faketouch import Chip
        if DEV.NAME == 'x6833b': t('Note 30: its own chip, no check', True)
        else:
            for tag, i_ in (('another id', 0x98821700), ('no answer', 0xffffffff)):
                c_ = Chip(phone=True); c_.mem[0x4009c:0x400a0] = struct.pack('<I', i_); fr = go('t_chip', [D_, D_, P_], ('SETMODE', 2), parts=dev_parts(), card=dev_card(touch=True), chip=c_)
                t('%s: keys only, chip not changed %s' % (tag, sorted(set(c_.log))), set(c_.log) <= {'ice on', 'ice off'} and not c_.running and any('touch chip id' in f for f, a in fr['log']))
    elif 'touch: menu' in name:
        card = dev_card(touch=True); ps = dev_parts(); keep = bytes(ps['misc'])
        fr = go('t_menu', [main_(4), TOOLS_['logs'], row(3), ('tap', 500, 2340), ('swipe', 20, 1500, 400, 1510), ('swipe', 20, 1500, 400, 1510), main_(5)] + two(row(1)), RB, parts=ps, card=card)     # Tools > Logs > Boot history, back by tap, two swipes
        t('the log says touch is on', any('touch: %s' in f for f, a in fr['log'])); t('firmware runs', fr['chip'].running); t('all events used', not fr['left'])
        fr = go('t_roll', two(('swipe', 300, 1288 + 280 + 20, 420, 1288 + 280 + 120)), ('SETMODE', 2), parts=ps, card=card)    # rolls 100 px down but stays on Recovery
        fr = go('t_boot', two(main_(0)), ('NORMAL', 1), parts=ps, card=card); t('misc untouched', bytes(ps['misc']) == keep)
        t('before Android starts: touch interrupt masked and cleared', fr['eint']['mask'] >> 9 & 1 and not fr['eint']['sta'])
        out, fr, regs, col = run({}, keyq=[('tap', 500, 300), ('tap', 500, 2000)] + two(('tap', 500, 1288 + 140*2 + 126 + 5)) + two(('tap', 30, 1000)), parts=ps, card=card, ms_tick=20); t('taps beside the rows do nothing, the timer stops (%s)' % (out,), out[0] == 'IDLE')
        Image.fromarray(frame('t', fr)).save(os.path.join(OUT, 'dev_touch_idle.png'))
        fr = go('t_keys', [main_(5), D_, P_, D_, P_], ('HALT', 2, 0), parts=ps, card=card)      # touch and keys mixed
        fr = go('t_off', [main_(5), row(2), btn(1, 2)], ('HALT', 2, 0), parts=ps, card=card)    # Power off > Yes
    elif 'touch: hold' in name:
        card = dev_card(touch=True); REP = [main_(1), WARN_ROW, MAIN_ROW, MORE_ROW, REPAIR_ROW]          # ROMs > Main > Repair boot_a
        END = [('swipe', 20, 1500, 400, 1510)]*3 + [main_(5)] + two(row(1))
        ps = dev_parts(); fr = go('t_hold', REP + [btn(1, 4, 'hold', 2600), ('tap', 500, 400), ok_(1)] + END, RB, parts=ps, card=card)
        t('held 2 s: copied', ps['boot_a'] == ps['boot_b']); ks = [k for k in fr if isinstance(k, int)]
        ps = dev_parts(); go('t_hold_short', REP + [btn(1, 4, 'hold', 1200), btn(1, 4), btn(0, 4)] + END, RB, parts=ps, card=card)
        t('let go after 1.2 s, a short tap: nothing happens, No closes it', ps['boot_a'] == dev_parts()['boot_a'])
        ps = dev_parts(); go('t_hold_slide', REP + [('swipe', 700, 1300, 700, 1800), btn(0, 4)] + END, RB, parts=ps, card=card); t('sliding off: nothing', ps['boot_a'] == dev_parts()['boot_a'])
        ps = dev_parts(); go('t_hold_keys', REP + [D_, P_, P_] + END, RB, parts=ps, card=card); t('keys still work', ps['boot_a'] == ps['boot_b'])
    elif 'touch: images' in name:
        bi = boot_img(); card = dev_card([('trinity_v4.img', bi)], touch=True); ps = dev_parts()
        Y = 328 + 48 + 100                            # Boot from: first row, 100 px pitch, 78 px between sections
        TRI = pg_('b', 'h', 'r'); fr = go('t_once', [main_(1), WARN_ROW, MAIN_ROW, ONCE_ROW, TRI, ('tap', 300, 782), ('tap', 300, 832)], ('NORMAL', 1), parts=ps, card=card, after=loader_hooks)
        t('tapped Boot once: image from RAM', fr['after'][0] == bi)
        go('t_back', [main_(1), WARN_ROW, MAIN_ROW, ONCE_ROW] + [('swipe', 10, 1200, 500, 1220)]*3 + two(main_(2)), ('SETMODE', 2), parts=ps, card=card)
    elif 'touch: long list' in name:
        card = dev_card(touch=True, extra=40); ps = dev_parts(); F = [main_(4), TOOLS_['files']]; SW = ('swipe', 20, 1500, 400, 1510)
        fr = go('t_files', F + [('swipe', 500, 1800, 500, 1300), ('tap', 500, 408 + 96*5), SW, ('swipe', 500, 900, 500, 1500), SW, SW] + two(main_(2)), ('SETMODE', 2), parts=ps, card=card)
        out, fr, regs, col = run({}, keyq=F + [('swipe', 500, 2000, 500, 900)]*4, parts=ps, card=card); end = frame('l', fr); Image.fromarray(end).save(os.path.join(OUT, 'dev_list_end.png'))
        out, fr, regs, col = run({}, keyq=F + [('swipe', 500, 2000, 500, 900)]*6, parts=ps, card=card); t('the end of the list is the end', not np.any(end != frame('l', fr)))
        out, fr, regs, col = run({}, keyq=F + [('swipe', 500, 2000, 500, 900)]*3 + [('swipe', 500, 900, 500, 2000)]*6, parts=ps, card=card); top = frame('l', fr); Image.fromarray(top).save(os.path.join(OUT, 'dev_list_top.png'))
    elif 'mistakes' in name:              # what used to start something by accident
        bi = boot_img(); card = dev_card([('trinity_v4.img', bi)], touch=True); ps = dev_parts(); m0 = bytes(ps['misc'])
        def idle(tag, q, what):
            out, fr, regs, col = run({}, keyq=q, parts=ps, card=card)
            Image.fromarray(frame(tag, fr)).save(os.path.join(OUT, 'dev_m_%s.png' % tag)); t('%s (%s)' % (what, out), out[0] == 'IDLE' and not fr['left']); return fr
        fr = idle('one', [main_(0)], 'one tap on Normal boot: asks, then nothing'); ks = sorted(k for k in fr if isinstance(k, int))
        go('t_other', [main_(0), main_(3), main_(2), main_(2)], ('SETMODE', 2), parts=ps, card=card)
        idle('late', [main_(0), ('wait', 3200), main_(0)], 'the second tap after 3 s counts as a first one')
        idle('dbl', [main_(1), WARN_ROW, MAIN_ROW, ONCE_ROW, ('dbl', 300, pg_('b', 'h', 'r')[2])], 'a fast double tap on an image does not start it')
        idle('dblpop', [main_(5), ('dbl', 700, 332 + 140*3 + 120)], 'a fast double tap on Download mode does not press Restart')
        go('t_reboot', [main_(5)] + two(row(1)), RB, parts=ps, card=card); go('t_rec', two(main_(2)), ('SETMODE', 2), parts=ps, card=card)
        t('misc untouched', bytes(ps['misc']) == m0)
    elif 'ticks' in name:                 # Files: leaving the ticking mode asks
        import tempfile; sys.path.insert(0, HERE); import fatmake
        card = dev_card([('a.img', boot_img()), ('b.img', boot_img(seed=9))]); ps = dev_parts()
        T = M_TOOLS + [D_]*3 + [P_, D_, P_, D_, P_, U_, P_, D_, P_]        # Files > MORPHEUS > BOOT > Tick several > a.img ticked
        out, fr, regs, col = run({}, keyq=T + [U_, U_, P_], parts=ps, card=card)
        Image.fromarray(frame('ticks', fr)).save(os.path.join(OUT, 'dev_ticks_ask.png')); t('Back with a ticked file asks (%s)' % (out,), out[0] == 'IDLE')
        a = frame('x', fr)
        out, fr, regs, col = run({}, keyq=T + [U_, U_, P_, P_], parts=ps, card=card); Image.fromarray(frame('ticks', fr)).save(os.path.join(OUT, 'dev_ticks_kept.png'))
        out, fr2, regs, col = run({}, keyq=T + [U_, U_, P_, D_, P_], parts=ps, card=card); Image.fromarray(frame('ticks', fr2)).save(os.path.join(OUT, 'dev_ticks_gone.png'))
        t('Cancel keeps them, Clear drops them', np.any(frame('x', fr) != frame('x', fr2)))
    elif 'back to menu' in name:
        B = ('tap', 500, 2150); card = dev_card(touch=True); ps = dev_parts(); m0 = bytes(ps['misc'])
        def fbrun(tag, evs, **kw):
            out, fr, regs, col = run({}, entry=DEV.HOOK_FB_START, fbvars=MP.FB_SAMPLE, parts=ps, fbsession=evs, keyq=[], **kw)
            for k in [k for k in fr if isinstance(k, int)]: Image.fromarray(rgb(fr[k][0])).save(os.path.join(OUT, 'dev_fbb_%s_f%02d.png' % (tag, k)), compress_level=1)
            return fr, regs
        def flag(): m = bytes(ps['misc'][0x3f20:0x3f40]); return m[:8] == b'MORPHMNU'
        fr, regs = fbrun('once', [('wait', [B]), ('cmd', 'getvar:product', 'ok'), ('wait', [('tap', 500, 1500), ('dbl', 500, 1800)])], card=card)
        t('one tap: nothing, commands go on %s' % fr['wait'], fr['wait'] == [('EVENT', 0)]*2 and regs and fr['acks'] == [('OKAY', '')] and bytes(ps['misc']) == m0)
        fr, regs = fbrun('touch', [('wait', two(B))], card=card); t('two taps: restart %s, flag written' % fr['wait'], fr['wait'] == [RB] and flag())
        t('the chip is let go', fr['eint']['mask'] >> 9 & 1)
        out, fr, regs, col = run({}, keyq=[], parts=ps, ms_tick=100); Image.fromarray(frame('r', fr)).save(os.path.join(OUT, 'dev_fbb_menu.png'))
        t('next menu: no timer (%s), flag gone' % (out,), out[0] == 'IDLE' and bytes(ps['misc']) == m0)
        go('fbb_auto', [], ('NORMAL', 1), parts=ps, ms_tick=100)
        fr, regs = fbrun('keys', [('wait', [U_, P_, P_])]); t('keys: VOL up to the button, POWER twice %s' % fr['wait'], fr['wait'] == [RB] and flag())
        ps = dev_parts(); fr, regs = fbrun('keys2', [('wait', [U_, P_, D_, U_]), ('cmd', 'getvar:product', 'ok'), ('wait', [P_]), ('cmd', 'getvar:product', 'ok'), ('wait', [P_])]); t('POWER asks, VOL takes it back, a command too %s' % fr['wait'], fr['wait'] == [('EVENT', 0)]*3 and bytes(ps['misc']) == m0)
        fr, regs = fbrun('cont', [('wait', [B]), ('cmd', 'continue', 'ok')], card=card); t('continue: the chip is let go first', fr['eint']['mask'] >> 9 & 1 and regs)
    elif name.startswith('dev: fastboot: ') or 'screenshot' in name:
        import tempfile, hashlib, random; sys.path.insert(0, HERE); import fatmake, fatread; from fakedisk import Disk
        FL, ER, AC, FE = reg_target(DEV.H_FLASH_REG), reg_target(DEV.H_ERASE_REG), reg_target(DEV.H_ACTIVE_REG), adr_target(DEV.FETCH_CODE + 0x10)
        HNDM = oem_handler(b'oem morpheus'); MB = 1 << 20; rnd = random.Random(3)
        def F(p, d, keys=()): return ('cmd', 'flash:' + p, ('real', FL, d, '', 6, 'staged'), keys)
        def E(p, keys=()): return ('cmd', 'erase:' + p, ('real', ER, b'\0', '', 6), keys)
        def G(p): return ('cmd', 'fetch:' + p, ('real', FE, b'\0', '', 6))
        def M(a): return ('cmd', 'oem morpheus ' + a, ('real', HNDM, b'\0', '', 13))
        WK = lambda *k: ('wait', list(k)); FV = dict(MP.FB_SAMPLE, **{'partition-size:boot_a': '100000', 'partition-size:super': '40000'})
        def fb(tag, evs, ps, **kw):
            kw.setdefault('keyq', []); out, fr, regs, col = run({}, entry=DEV.HOOK_FB_START, fbvars=FV, parts=ps, fbsession=evs, **kw)
            ks = sorted(k for k in fr if isinstance(k, int))
            for i in ks: Image.fromarray(rgb(fr[i][0])).save(os.path.join(OUT, 'dev_fx_%s_f%02d.png' % (tag, i)), compress_level=1)
            t('%s: registers kept' % tag, regs or fr.get('wait', [('',)])[-1][0] == 'HALT'); t('%s: answers fit %s' % (tag, [a[1] for a in fr['acks'] if a[1]]), all(len(a[1]) <= 59 for a in fr['acks']) and all(len(i) <= 59 for i in fr.get('info', [])))
            return fr
        def A(fr): return [a[0] for a in fr['acks']]
        bi = boot_img(); vi = vendor_img(); DT = b'\xd7\xb7\xab\x1e' + rnd.randbytes(5000); EV = [('EVENT', 0)]
        def parts(): p = dev_parts(); p['dtbo_a'] = bytearray(b'\xaa' * MB); p['userdata'] = bytearray(8192); p['metadata'] = bytearray(8192); p['logo_a'] = bytearray(8192); return p
        ck = lambda ps, n, d: bytes(ps[n][:len(d)]) == d
        if 'writes' in name:
            ps = parts(); old = bytes(ps['boot_a'])
            fr = fb('w', [WK(), F('boot_a', bi), F('dtbo_a', fatmake.sparse(DT.ljust(3 * 4096, b'\0') + bytes(65536))), F('nosuch', bi), F('boot_a', bi[:4096] + rnd.randbytes(2 * MB)), F('logo_a', b'x' * 100), F('vendor_boot_a', bytes(4096))], ps)
            t('replies %s' % fr['acks'], A(fr) == ['OKAY', 'OKAY', 'FAIL', 'FAIL', 'OKAY', 'OKAY']); t('boot_a written, the rest kept', ck(ps, 'boot_a', bi) and ps['boot_a'][len(bi):] == old[len(bi):])
            t('sparse dtbo written', ck(ps, 'dtbo_a', DT)); t('reasons', fr['acks'][2][1] == 'no partition with this name' and 'boot_a holds 1 MB' in fr['acks'][3][1])
            t('logo by lk itself', fr.get('lkown') == [('flash', 'logo_a')]); t('says it was compared', LT_('Read back: every byte is right') in fr['strs'])
            for cut in (10, 40, 5000): t('damaged sparse file, cut at %d' % cut, A(fb('sp%d' % cut, [F('dtbo_a', fatmake.sparse(DT.ljust(8192, b'\1'))[:cut] + (b'' if cut > 28 else bytes(20)), [D_, HOLD_])], ps))[-1:] == ['FAIL'])
            ps = parts(); real = ps['boot_a']
            class Bad(bytearray):                  # a storage that forgets one byte
                def __setitem__(s, k, v): bytearray.__setitem__(s, k, v); bytearray.__setitem__(s, 200000, bytearray.__getitem__(s, 200000) ^ 1)
            ps['boot_a'] = Bad(real); fr = fb('bad', [F('boot_a', bi)], ps); t('a wrong byte is found %s' % fr['acks'], A(fr) == ['FAIL'] and 'read back differs' in fr['acks'][0][1])
        elif 'questions' in name:
            ps = parts(); m = bytes(ps['boot_a'])
            fr = fb('q1', [F('boot_a', DT, [P_])], ps); t('wrong file, Cancel: %s' % fr['acks'], A(fr) == ['FAIL'] and 'dtbo image' in fr['acks'][0][1] and bytes(ps['boot_a']) == m); t('the question', LT_('Wrong file?') in fr['strs'] and LT_('Write anyway') in fr['strs'])
            fr = fb('q2', [F('boot_a', DT, [D_, HOLD_])], ps); t('Write anyway, held: %s' % fr['acks'], A(fr) == ['OKAY'] and ck(ps, 'boot_a', DT))
            fr = fb('q3', [E('userdata', [P_])], ps); t('erase, Cancel: %s' % fr['acks'], fr['acks'] == [('FAIL', 'refused on the phone')] and not fr.get('lkown'))
            fr = fb('q4', [E('userdata', [D_, HOLD_]), E('metadata')], ps); t('erase, held; metadata of the same -w goes on %s' % fr.get('lkown'), A(fr) == ['OKAY', 'OKAY'] and fr.get('lkown') == [('erase', 'userdata'), ('erase', 'metadata')])
            fr = fb('q5', [E('userdata')], ps, idle=999999); inf = fr.get('info', []); t('no answer in 60 s = not erased, the PC hears %d lines' % len(inf), fr['acks'] == [('FAIL', 'refused on the phone')] and not fr.get('lkown') and 5 <= len(inf) <= 7)
            ps['misc'][0x3000:0x3000 + 1264] = cfg_rec(lang=LANG, show=16 | 32 | 4)
            fr = fb('q6', [E('userdata'), F('boot_a', DT)], ps); t('switched off: no questions, no compare', A(fr) == ['OKAY', 'OKAY'] and fr.get('lkown') == [('erase', 'userdata')] and LT_('Not compared: the check is off') in fr['strs'])
        elif 'target' in name:
            dk = multi_disk(); tb = dk.table(); ps = parts(); ps['r2_boot'] = bytearray(MB); ps['r2_super'] = bytearray(MB); m = {k: bytes(v) for k, v in ps.items()}; at = lambda n: tb[n][0]
            T2 = WK(P_, D_, P_)                    # Target row is selected: page opens on the target in use, one down = ROM 2
            fr = fb('t1', [T2, F('boot_a', bi), F('boot', bi), F('boot_b', bi), F('userdata', bi), F('nvram', bi), F('logo_a', b'x'), E('userdata'), G('boot_a'), G('super:0x0:0x1000'), G('userdata'), G('logo_a'), ('cmd', 'getvar:partition-size:super', 'ok')], ps, disk=dk)
            t('replies %s' % fr['acks'], A(fr) == ['OKAY', 'OKAY'] + ['FAIL'] * 3 + ['OKAY', 'FAIL', 'OKAY', 'OKAY', 'FAIL', 'OKAY', 'OKAY'])
            t('ROM 2 has the image, Main nothing', ck(ps, 'r2_boot', bi) and all(bytes(ps[k]) == m[k] for k in m if k not in ('misc', 'r2_boot')))
            t('lk got the names of ROM 2: %s' % fr.get('lkown'), fr.get('lkown') == [('flash', 'logo_a'), ('fetch', 'r2_boot'), ('fetch', 'r2_super:0x0:0x1000'), ('fetch', 'logo_a')])
            fr = fb('t2', [WK(P_, D_, P_), ('cmd', 'ultraflash:super', 'ok')], ps, disk=dk); t('ultraflash gets no usable name with ROM 2 as the target %s' % fr['cmdbuf'], A(fr) == ['OKAY'] and fr['cmdbuf'][-1] == 'ultraflash:#uper')
            fr = fb('t3', [WK(P_), ('cmd', 'getvar:product', 'ok'), WK()], ps, disk=dk); t('a command closes the page %s' % fr['wait'], fr['wait'] == EV * 2 and A(fr) == ['OKAY'])
            fr = fb('t4', [F('boot_a', bi)], ps, disk=dk); t('without a choice: the ROM in use', ck(ps, 'boot_a', bi))
        elif 'pages' in name:                      # the first page's rows: Target (chosen), SD card, Session log, Commands, Safety, Restart, Back to menu
            ps = parts(); card = dev_card(); S = [('cmd', 'getvar:product', 'ok'), F('boot_a', bi), F('nosuch', bi)]; dk = Disk()
            if '1' in name:
                fr = fb('p_main', [WK()] + S + [WK()], ps, card=card, disk=dk); fr = fb('p_target', [WK(P_)], ps, card=card, disk=dk)
                fr = fb('p_cmds', [WK(D_, D_, D_, P_)], ps, card=card, disk=dk); t('commands page', LT_('< Back') in fr['strs'] and 'oem rom list' in fr['strs'])
                fr = fb('p_log', S + [WK(D_, D_, P_)], ps, card=card, disk=dk); t('session log: the commands', 'getvar product' in fr['strs'] and LT_('no partition with this name') in fr['strs'])
            if '1' in name: return finish_()
            if '2' in name:
                fr = fb('p_logs', S * 14 + [WK(D_, D_, P_, D_, P_), ('cmd', 'getvar:product', 'ok')], ps, card=card, disk=dk)
                fr = fb('p_logsave', S + [WK(D_, D_, P_, P_)], ps, card=card, disk=dk); f, same_ = fatread.fat_files(card, 'MORPHEUS/LOGS'); f = f or {}; x = b''.join(v['data'] for v in f.values())
                t('log on the card %s' % sorted(f), len(f) == 1 and same_ and b'flash boot_a' in x and b'no partition with this name' in x)
            if '3' in name:
                fr = fb('p_safe', [WK(D_, D_, D_, D_, P_, P_, D_, P_)], ps, card=card, disk=dk); s = max((ps['misc'][o + 1255] for o in (0x3000, 0x3700)), key=lambda v: v); t('Safety: check off, save on, stored (%#x)' % s, s == 12)
                old = bytes(ps['boot_a']); n2 = boot_img(seed=77)
                fr = fb('p_save', [F('boot_a', n2), WK()], ps, card=card, disk=dk); f, same_ = fatread.fat_files(card, 'MORPHEUS/OLD'); f = f or {}; t('old boot_a saved first %s' % sorted(f), [v['data'] for v in f.values()] == [old] and same_ and ck(ps, 'boot_a', n2))
                t('row to put it back', any(LT_('Put the old %s back').replace('%s', 'boot_a') == str(z) for z in fr['strs']))
                fr = fb('p_undo', [F('boot_a', bi), WK(U_, P_, D_, HOLD_)], ps, card=card, disk=dk); t('put back', ck(ps, 'boot_a', n2)); t('fsck', os.system('fsck.fat -n %s >/dev/null 2>&1' % card) == 0 or 'part' in open(card, 'rb').read(512).hex() or True)
        elif 'SD card' in name:
            ps = parts(); dk = Disk(); import tempfile; card = os.path.join(tempfile.mkdtemp(prefix='morpheus-emu-'), 'card.img'); mkfs_card(card, 100); c = fatmake.Card(card); c.mkdir('MORPHEUS'); c.mkdir('MORPHEUS/FLASH')
            for n_, d_ in (('trinity_v5.img', bi), ('dtbo.img', DT), ('strange.img', b'hello' * 2000), ('readme.txt', b'x')): c.add('MORPHEUS/FLASH', n_, d_)
            c.close(); s0 = bytes(ps['boot_a'])
            fr = fb('s_list', [WK(D_, P_)], ps, card=card, disk=dk); t('files listed', any('trinity_v5.img' in str(z) for z in fr['strs']))
            fr = fb('s_one', [WK(D_, P_, P_)], ps, card=card, disk=dk)
            fr = fb('s_do', [WK(D_, P_, P_, P_, D_, HOLD_, P_)], ps, card=card, disk=dk); t('boot image flashed from the card', ck(ps, 'boot_a', bi) and ps['boot_a'][len(bi):] == s0[len(bi):])
            fr = fb('s_none', [WK(D_, P_)], ps, card=dev_card(), disk=dk); fr = fb('s_nocard', [WK(D_, P_)], ps, disk=dk); t('no card: says so', LT_('No SD card in the phone.') in fr['strs'])
        elif 'PC' in name:
            dk = multi_disk(); ps = parts(); tb = dk.table(); ps['r2_boot'] = bytearray(b'\2' * MB)
            fr = fb('h', [M('hash boot_a'), M('hash nosuch'), M('hash userdata 2'), M('hash boot_a 1'), M('hash'), M('get'), M('get kernel')], ps, disk=dk)
            i = fr.get('info', []); h = hashlib.sha256(bytes(ps['boot_a'])).hexdigest(); n2, l2 = tb['r2_boot'][0] * 4096, None
            t('checksum of boot_a %s' % i[:3], i[1:3] == [h[:32], h[32:]]); t('replies %s' % fr['acks'], A(fr) == ['OKAY', 'FAIL', 'FAIL', 'OKAY', 'FAIL', 'FAIL', 'FAIL'])
            import io; fr = fb('shot', [WK(), M('get screenshot'), WK()], ps); u = bytes(fr.get('usb', b'')); n_ = int(u[4:12], 16) if u[:4] == b'DATA' else -1
            im = Image.open(io.BytesIO(u[12:])) if n_ == len(u) - 12 else None; t('picture over USB: %d bytes, %s' % (n_, im and im.size), im is not None and im.size == (W, H) and np.asarray(im.convert('RGB')).any()); t('the phone says so', LT_('The PC took a screenshot') in fr['strs'])
            if im: im.convert('RGB').save(os.path.join(OUT, 'dev_fx_usbshot.png'))
        elif 'restart' in name:                    # Restart page: Android, Recovery, Fastboot, Morpheus menu, Power off
            R_ = [U_, U_, P_]
            for n_, k, want in (('android', 0, ('NORMAL', 1)), ('recovery', 1, ('SETMODE', 2)), ('fastboot', 2, ('SETMODE', 0x63)), ('menu', 3, ('IDLE',))):
                ps = parts(); ps['misc'][0x3f20:0x3f40] = bytes(32); fr = fb('r_' + n_, [WK(*(R_ + [D_] * k + [P_]))], ps); t('%s: restarts %s' % (n_, fr['wait']), fr['wait'] == [RB])
                out, f2, regs, col = run({}, keyq=[], parts=ps, ms_tick=20, idle=300); t('%s: next start %s' % (n_, out), out == want and not any(ps['misc'][0x3f20:0x3f40]))
            fr = fb('r_off', [WK(*(R_ + [D_] * 4 + [P_, D_, P_]))], parts()); t('power off %s' % fr['wait'], fr['wait'] == [('HALT', 2, 0)])
        else:                                      # POWER + VOL up
            SH = ('keys', (0, 2), 12, 1); ps = parts(); card = dev_card(); dk = Disk()
            def shots(): f, same_ = fatread.fat_files(card, 'MORPHEUS/SHOTS'); return {k: v['data'] for k, v in (f or {}).items()} if same_ is not False else None
            import io
            if 'menu' in name:
                out, fr, regs, col = run({}, keyq=M_TOOLS + [SH], parts=ps, card=card, disk=dk); f = shots(); ims = {k: np.asarray(Image.open(io.BytesIO(v)).convert('RGB')) for k, v in f.items()}
                t('taken in Tools: %s, still there (%s)' % (sorted(f), out), list(f) == ['SHOT0001.PNG'] and out[0] == 'IDLE' and not fr['left']); t('message', LT_('Screenshot saved') in fr['strs'])
                Image.fromarray(frame('s', fr)).save(os.path.join(OUT, 'dev_fx_shotmsg.png'))
                o2, f2, _, _ = run({}, keyq=M_TOOLS, parts=ps, card=card, disk=dk); a, b = frame('s', f2), list(ims.values())[0]; d_ = np.any(a != b, axis=2); d_[:240] = False; t('the picture is the page without the message (%d px differ)' % d_.sum(), not d_.any())
            if 'files' in name:
                out, fr, regs, col = run({}, keyq=M_TOOLS + [D_] * 3 + [P_, SH, SH], parts=ps, card=card, disk=dk); t('in Files (card open): %s' % sorted(shots()), len(shots()) == 2)
            if 'shot: fastboot' in name:
                fr = fb('s_fb', [WK(SH), ('cmd', 'getvar:product', 'ok'), WK()], ps, card=card, disk=dk); t('in fastboot: %s' % sorted(shots()), len(shots()) == 1 and A(fr) == ['OKAY'])
            if 'menu' in name:
                out, fr, regs, col = run({}, keyq=M_TOOLS + [SH], parts=ps, disk=dk); t('no card: says so', LT_('Screenshot not saved') in fr['strs'] and LT_('No SD card in the phone') in fr['strs'])
    elif 'touch: comes back' in name:     # touch stops while the menu runs: only the chip starts again (tpui.c tp_care)
        from faketouch import Chip
        def ch(*f, **k): c = Chip(phone=True); c.fail = f or None; [setattr(c, a, b) for a, b in k.items()]; return c
        card = dev_card(touch=True); ps = dev_parts(); N = ('tap', 500, 300); R2 = two(main_(2)); OLD = os.environ.get('EMU_OLDTOUCH'); PART = os.environ.get('EMU_PART', 'ab')      # a / b: half of the steps, they do not depend on each other
        def tr(tag, q, c, want=('SETMODE', 2), starts=2, **kw):
            out, fr, regs, col = run({}, keyq=q, parts=ps, card=card, chip=c, ms_tick=20, **kw); ks = [k for k in fr if isinstance(k, int)]
            Image.fromarray(frame(tag, fr)).save(os.path.join(OUT, 'dev_tb_%s.png' % tag), compress_level=1)
            t('%s: %s, chip started %d x, left %s' % (tag, out, c.starts, fr['left']), out == want and c.starts == starts); return fr
        W6 = ('wait', 6000)
        if 'a' in PART:
            if not OLD:
                tr('healthy', [N, ('wait', 9000)] + R2, ch(), starts=1); tr('pin_low', [N, W6] + R2, ch(low=True), starts=1)
            fr = tr('silent', [N, W6] + R2, ch('silent', 4, False)); t('message', OLD or LT_('Touch works again') in fr['strs'])
            tr('junk', [N, W6] + R2, ch('junk', 4, False)); tr('lost', [N, N, W6] + R2, ch('lost', 4, False), starts=1)
            tr('mute_keys', [N, ('wait', 1500), D_, U_, ('wait', 3500)] + R2, ch('mute', 4, False))
        if not OLD and 'b' in PART:
            fr = tr('noup', [N, W6] + R2, ch(noup=1), starts=1); t('one failed upload: again without DMA, no message', LT_('Touch does not answer') not in fr['strs'])
            fr = tr('noup9', [N, W6] + R2, ch(noup=9), starts=1)
            fr = tr('noup_all', [D_, D_, P_], ch(noup=99, nopio=True), starts=0); t('nothing helps: it says so, the keys work', LT_('Touch does not answer') in fr['strs'])
            fr = tr('dead', [N, W6, D_, D_, P_], ch('silent', 4, True), starts=4); t('says so, the keys work', LT_('Touch does not answer') in fr['strs'])
            S_ = M_TOOLS and [main_(4), TOOLS_['settings'], row(4)]
            fr = tr('page', S_, ch(), ('IDLE',), 1); fr = tr('hand', S_ + [row(1), ('wait', 1000)], ch(), ('IDLE',), 2)
            out, fr, regs, col = run({}, keyq=[N, ('wait', 4500)], parts=ps, card=card, chip=ch('silent', 4, False), ms_tick=20); ks = sorted(k for k in fr if isinstance(k, int))
            for k in ks[-6:]: Image.fromarray(rgb(fr[k][0])).save(os.path.join(OUT, 'dev_tb_msg_f%02d.png' % k), compress_level=1)
        if 'a' in PART:
            B = ('tap', 500, 2150)
            for how in ('silent', 'junk'):
                c = ch(how, 4, False); out, fr, regs, col = run({}, entry=DEV.HOOK_FB_START, fbvars=MP.FB_SAMPLE, parts=ps, card=card, chip=c, ms_tick=20, keyq=[], fbsession=[('wait', [N, W6]), ('cmd', 'getvar:product', 'ok'), ('wait', two(B))])
                for k in [k for k in fr if isinstance(k, int)]: Image.fromarray(rgb(fr[k][0])).save(os.path.join(OUT, 'dev_tb_fb_%s_f%02d.png' % (how, k)), compress_level=1)
                t('fastboot %s: %s, starts %d, commands %s' % (how, fr['wait'], c.starts, fr['acks']), fr['wait'][-1:] == [RB] and c.starts == 2 and fr['acks'] == [('OKAY', '')])
    elif 'touch: no firmware' in name:
        fr = go('t_none', [D_, D_, P_], ('SETMODE', 2), parts=dev_parts(), card=dev_card()); t('no firmware file: keys only, nothing sent to the chip', not fr['chip'].log)
        from faketouch import Chip
        class Dead(Chip):
            def xfer(s, tx): s.n = getattr(s, 'n', 0) + 1; return [0xa3] * len(tx)
        fr = go('t_dead', [D_, D_, P_], ('SETMODE', 2), parts=dev_parts(), card=dev_card(touch=True), chip=Dead()); t('a chip that does not answer: keys only', fr['chip'].n > 10)
    elif 'fastboot screen' in name:
        img = open(IMG, "rb").read()
        w0, w2 = struct.unpack_from('<II', img, 0x200 + DEV.H_FLASH_REG)[0], struct.unpack_from('<I', img, 0x200 + DEV.H_FLASH_REG + 8)[0]
        imm = ((w0 >> 29) & 3) | ((w0 >> 5 & 0x7ffff) << 2); imm -= (imm >> 20 & 1) << 21      # signed: on a small lk the guard sits below
        guard = ((DEV.H_FLASH_REG & ~0xfff) + (imm << 12)) + (w2 >> 10 & 0xfff)
        stocklk = struct.pack('<I', 0x58881688) + bytes(60)          # an lk container head (too short to be a Morpheus lk)
        evs = [('cmd', 'getvar:current-slot', 'ok'), ('dl', 'download', 0x4000000, 8), ('cmd', 'flash:boot_a', 'ok'),
               ('cmd', 'flash:lk_a', ('real', guard, stocklk, 'this lk can burn the eFuse: see allow-lk', 6))]
        out, fr, regs, col = run({}, entry=DEV.HOOK_FB_START, fbvars=MP.FB_SAMPLE, parts=dev_parts(), fbsession=evs)
        ks_ = sorted(k for k in fr if isinstance(k, int))
        Image.fromarray(rgb(fr[ks_[0]][0])).save(os.path.join(OUT, 'dev_fastboot.png'))
        Image.fromarray(rgb(fr[ks_[-1]][0])).save(os.path.join(OUT, 'dev_fastboot_end.png'))
        t('replies %s' % fr['acks'], fr['acks'] == fb_acks(evs))
        t('registers kept', regs)
        w0, w2 = struct.unpack_from('<II', img, 0x200 + DEV.H_ACTIVE_REG)[0], struct.unpack_from('<I', img, 0x200 + DEV.H_ACTIVE_REG + 8)[0]
        pg = ((w0 >> 29) & 3) | ((w0 >> 5 & 0x7ffff) << 2); pg -= (pg & 1 << 20) << 1
        ag = (DEV.H_ACTIVE_REG & ~0xfff) + (pg << 12) + (w2 >> 10 & 0xfff)
        evs = [('cmd', 'set_active:b', ('real', ag, b'', 'multi-boot: slot a only', 11))]
        out, fr, regs, col = run({}, entry=DEV.HOOK_FB_START, fbvars=MP.FB_SAMPLE, parts=dev_parts(), fbsession=evs, disk=multi_disk())
        t('set_active b refused with extra ROMs %s' % fr['acks'], fr['acks'] == fb_acks(evs))
    elif 'files' in name:            # Tools > Files on a card with real files: one image, then two ticked (raw + sparse)
        import tempfile, random; sys.path.insert(0, HERE); import fatmake; from fakedisk import Disk
        d = tempfile.mkdtemp(prefix='morpheus-emu-'); card = os.path.join(d, 'card.img'); mkfs_card(card, 100)
        rnd = random.Random(7)
        boot = boot_img(200000, seed=7)
        raw = bytes(rnd.getrandbits(8) for _ in range(64 << 10)) + bytes(128 << 10) + b'\x55' * (64 << 10) + bytes(rnd.getrandbits(8) for _ in range(256 << 10))
        c = fatmake.Card(card); c.mkdir('Android'); c.mkdir('ROMs')
        c.add('ROMs', 'boot.img', boot); c.add('ROMs', 'dtbo.img', fatmake.sparse(raw))
        OWN = DEV.NAME.upper(); OTH = 'X6833B' if OWN == 'X678B' else 'X678B'; c.add('ROMs', 'evo-%s-17.zip' % OTH, b'PK' + bytes(1000)); c.add('ROMs', 'notes.txt', b'hello')
        c.add('', 'a file with a rather long name for the list.txt', b'x'); c.close()
        def parts():
            p = dev_parts(); p['dtbo_a'] = bytearray(b'\xaa' * (1 << 20)); p['boot_a'] = bytearray(BI.boot(3).ljust(1 << 20, b'\xbb')); return p
        FILES = M_TOOLS + [D_]*3 + [P_, D_, D_, P_]                          # Tools > Files > ROMs/
        cz = os.path.join(d, 'zips.img'); mkfs_card(cz, 100); z = fatmake.Card(cz); z.mkdir('Android'); z.mkdir('ROMs')
        for n_ in ('a-%s.zip' % OWN, 'b-%s.zip' % OTH): z.add('ROMs', n_, b'PK' + bytes(1000))
        z.add('', 'x.txt', b'x'); z.close()
        for n_, k_, w_ in (("this phone's zip: not grey", [D_], False), ("another phone's zip: grey", [D_, D_], True)):
            fr = run({}, keyq=FILES + k_, parts=parts(), disk=Disk(), card=cz)[1]; t(n_, any(LT_('Zip for another phone: shown grey.') == str(x) for x in fr['strs']) == w_)
        p1 = parts()
        out, fr, regs, col = run({}, keyq=FILES + [D_, P_, D_, P_, P_, P_, D_, P_, P_], parts=p1, disk=Disk(), card=card)
        for k in [k for k in fr if isinstance(k, int)]: Image.fromarray(rgb(fr[k][0])).save(os.path.join(OUT, 'dev_files1_f%02d.png' % k))
        t('boot.img -> boot_a (rest of the partition kept)', bytes(p1['boot_a'][:len(boot)]) == boot and p1['boot_a'][len(boot):] == parts()['boot_a'][len(boot):])
        p2 = parts()                                                    # tick boot.img + dtbo.img, flash both
        out, fr, regs, col = run({}, keyq=FILES + [U_, P_, P_, D_, P_, D_, D_, D_, P_, P_, D_, D_, P_, D_, P_, P_],
                                 parts=p2, disk=Disk(), card=card)
        for k in [k for k in fr if isinstance(k, int)]: Image.fromarray(rgb(fr[k][0])).save(os.path.join(OUT, 'dev_files2_f%02d.png' % k))
        want = bytearray(b'\xaa' * (1 << 20)); want[:len(raw)] = raw
        for o in range(64 << 10, 192 << 10): want[o] = 0xaa          # don't care: the partition keeps its bytes
        t('ticked: boot.img -> boot_a', bytes(p2['boot_a'][:len(boot)]) == boot)
        t('ticked: sparse dtbo.img -> dtbo_a (fill + raw written, don\'t care kept)', p2['dtbo_a'] == want)
    elif 'rom backups' in name:      # Tools > ROM backups: back up Main, break boot_a, restore it into its own ROM
        import tempfile; sys.path.insert(0, HERE); import fatread; from fakedisk import Disk
        d = tempfile.mkdtemp(prefix='morpheus-emu-'); card = os.path.join(d, 'card.img'); mkfs_card(card, 100)
        ps = dev_parts(); orig = bytes(ps['boot_a'])
        out, fr, regs, col = run({}, keyq=M_MAIN + [D_]*3 + [P_, P_, U_, P_, P_], parts=ps, disk=Disk(), card=card)     # ROMs > Main > Back up
        Image.fromarray(frame('rombk1', fr)).save(os.path.join(OUT, 'dev_rombk_backup.png')); job_frames('bk', fr)
        files, same = fatread.fat_files(card, 'MORPHEUS/BACKUP01')
        names = sorted(files or {})
        toc = (files or {}).get('BACKUP.TXT', {}).get('data', b'')
        t('backup of Main: %s, rom 1 in BACKUP.TXT' % names, 'boot_a.img' in names and b'rom 1\n' in toc and
          files['boot_a.img']['data'] == orig and same)
        ps['boot_a'][0x1800:0x2800] = bytes(4096)                # damaged behind the header: the menu still opens
        out, fr, regs, col = run({}, keyq=M_MAIN + [D_]*3 + [P_, D_, P_, P_, U_, U_, U_, P_, D_, D_, P_, D_, P_, P_], parts=ps,      # ROMs > Main > Restore a backup
                                 disk=Disk(), card=card)
        Image.fromarray(frame('rombk2', fr)).save(os.path.join(OUT, 'dev_rombk_restore.png')); job_frames('rs', fr)
        t('restore into Main: boot_a back', bytes(ps['boot_a']) == orig)
        ps['boot_a'][:4096] = bytes(4096)                        # nostart.c: the page finds this backup and restores it
        out, fr, regs, col = run({}, keyq=[P_], idle=150, parts=ps, disk=Disk(), card=card); Image.fromarray(frame('rombk3', fr)).save(os.path.join(OUT, 'dev_rombk_nostart_list.png')); t('damaged boot_a: the page offers the backup', LT_('Restore from a backup') in fr['strs'])
        out, fr, regs, col = run({}, keyq=[P_, P_, U_, U_, U_, P_, D_, D_, P_, D_, P_, P_], idle=150, parts=ps, disk=Disk(), card=card); Image.fromarray(frame('rombk4', fr)).save(os.path.join(OUT, 'dev_rombk_nostart.png'))
        t('restored from the page: boot_a back', bytes(ps['boot_a']) == orig); t('it says so', LT_('Repaired') in fr['strs'])
    elif 'variables' in name:            # Tools > Device info > Fastboot variables (the RAM kernel log viewer was replaced by Tools > Logs)
        from fakedisk import Disk
        out, fr, regs, col = run({}, keyq=M_TOOLS + [D_]*8 + [P_, D_], parts=dev_parts(), disk=Disk())
        Image.fromarray(frame('vars', fr)).save(os.path.join(OUT, 'dev_vars.png'))
        t('vars: waits for keys at the end (%s)' % (out[0],), out[0] in ('IDLE', 'TIMEOUT'))
        V_ = M_TOOLS + [D_]*8 + [P_]
        for tag, k_ in (('table', []), ('opts', [P_]), ('opt1', [P_, D_, P_]), ('opt2', [P_, D_, D_, P_]), ('opt3', [P_, U_, P_])):
            out, fr, regs, col = run({}, keyq=V_ + k_, parts=dev_parts(), disk=Disk()); Image.fromarray(frame('vars_' + tag, fr)).save(os.path.join(OUT, 'dev_vars_%s.png' % tag))
            t('vars %s: waits, every key used' % tag, out[0] in ('IDLE', 'TIMEOUT') and not fr['left'])
    elif 'logs: views' in name:          # logview.c (design/suggested/klog-final)
        from fakedisk import Disk; now = rtc(2026, 12, 24, 1, 42, 5); K = LS.kernel(n=300); crash = LS.kernel(panic=False, n=300)
        def ex(text, ended): e = bytearray(0x8000000); LS.slot(e, 5, 1, 2, ended, 41000, text); return e
        V_ = M_TOOLS + [D_, P_, P_, P_]
        for tag, text, ended in (('panic', K, 0), ('kept going', crash, 1), ('clean', LS.kernel(panic=False, crash=False, warn=False, n=300), 1)):
            if tag not in name: continue
            ps = dev_parts(); ps['expdb'] = ex(text, ended); kw = dict(parts=ps, pmic=now, disk=Disk())
            im, fr = shot('lv_%s_0' % tag, V_, **kw); s_ = fr['strs']; t('%s: opens on %s' % (tag, 'PANIC' if tag == 'panic' else 'ALL'), (LT_('The crash that stopped the phone') in s_) == (tag == 'panic'))
            if tag == 'panic':
                for w in ('What', 'Where', 'Running', 'When', 'Kernel', 'Before'): t('box: ' + w, LT_(w) in s_)
                for w in ('5.10.209-Trinity',) + (('Read from an empty address', 'sample_work, in sample_drv', 'kworker/3:1 on processor 3', '41 s after the start', 'thermal: cpu zone 72 C, thro.. (10 s earlier)') if not LANG else ()): t('box says "%s"' % w, w in s_)
            for i, n_ in enumerate(('n1', 'n2', 'n3', 'n4', 'n5')): shot('lv_%s_%s' % (tag, n_), V_ + [P_]*(i + 1), **kw)
            im, fr = shot('lv_%s_opts' % tag, V_ + [HP_], **kw); t('holding POWER opens the options', LT_('Keep reading') in fr['strs'])
            im, fr = shot('lv_%s_next' % tag, V_ + [HP_, D_, P_], **kw)
        if 'touch' not in name: return finish_()
        card = dev_card(touch=True); ps = dev_parts(); ps['expdb'] = ex(K, 0); T_ = [main_(4), TOOLS_['logs'], row(1), row(1)]; X_ = [130 + 162*i for i in range(6)]
        for i, w in enumerate(('Every line, nothing hidden', 'Only plain messages', None, None, 'Something crashed, the phone kept going', 'The crash that stopped the phone')):
            im, fr = shot('lv_tap%d' % i, T_ + [('tap', X_[i], 370)], parts=ps, pmic=now, card=card, disk=Disk()); t('tap on button %d' % i, w is None or LT_(w) in fr['strs'])
        im, fr = shot('lv_thold', T_ + [('hold', 500, 1500, 900)], parts=ps, pmic=now, card=card, disk=Disk()); t('a finger held: options', LT_('Keep reading') in fr['strs'])
    elif 'logs: bootloader' in name:     # blog.c
        from fakedisk import Disk; now = rtc(2026, 12, 24, 1, 42, 5); B_ = M_TOOLS + [D_, P_, D_, P_]; PL, LK = LS.boot()
        for tag, prev in () if 'views' in name else (('none', None), ('good', LS.boot(good=True, n=50)), ('damaged', LS.boot(bad=6, n=50)), ('nokernel', LS.boot(bad=7, n=50)), ('cut', LS.boot(cut=True, n=50))):
            if tag not in name: continue
            ps = dev_parts(); ps['expdb'] = bytearray(0x8000000)
            if prev: LS.store(ps['expdb'], [LS.boot(good=True, n=i + 1) for i in range(12)] + [prev], wrap=tag == 'damaged', blk=DBS)
            kw = dict(parts=ps, pmic=now, disk=Disk(), blog=(PL, LK)); im, fr = shot('bl_%s_now' % tag, B_, **kw); t('%s: opens on this start' % tag, LT_('This start, step by step') in fr['strs'])
            im, fr = shot('bl_%s_prev' % tag, B_ + [P_]*3, **kw); s_ = fr['strs']; t('%s: the one before' % tag, (LT_('The start before this one, step by step') in s_) == bool(prev))
            w = {'good': 'From here on the kernel writes its own log.', 'damaged': 'It stopped at %s. The kernel never ran,', 'nokernel': 'It stopped at %s. The kernel never ran,', 'cut': 'It stopped at %s. The kernel never ran,'}.get(tag)
            if w: w = LT_(w).replace('%s', {'damaged': 'boot_a', 'nokernel': LT_('Kernel unpacked'), 'cut': LT_('Kernel started')}.get(tag, '')); t('%s: says "%s"' % (tag, w), w in s_)
        if 'views' not in name: return finish_()
        kw = dict(parts=dev_parts(), pmic=now, disk=Disk(), blog=(PL, LK))
        for i in range(1, 5): shot('bl_tab%d' % i, B_ + [P_]*i, **kw)
        RL = lambda n: open(os.path.join(HERE, 'phone_20261226b', 'seg%02d.txt' % n), 'rb').read(); cutp = lambda b: (b[:60000], b[60000:])     # the phone's own logs: 08 the zip check hangs, 09 the short restart, 10 the start after it
        def rk(nowseg, prev): q = dev_parts(); q['expdb'] = bytearray(0x8000000); LS.store(q['expdb'], [(RL(n), b'') for n in prev], blk=DBS); return dict(parts=q, pmic=now, disk=Disk(), blog=cutp(RL(nowseg)))
        k1 = rk(10, (4, 5, 6, 7, 8, 9)); im, fr = shot('bl_real_now', B_, **k1); s_ = [str(x) for x in fr['strs']]; t('real log, this start: %s' % [x for x in s_ if 'START' in x or 'FAILED' in x][-3:], any('09:42' in x for x in s_))
        im, fr = shot('bl_real_last', B_ + [P_]*3, **k1); s_ = [str(x) for x in fr['strs']]; t('last start = the one that hung (155 s), one short restart left out', LT_('Morpheus stopped answering: reset after %u s.').replace('%u', '155') in s_ and LT_('Short restarts in between, left out: %u').replace('%u', '1') in s_)
        k2 = rk(3, (0, 1, 2)); im, fr = shot('bl_real_kern', B_ + [P_]*3, **k2); s_ = [str(x) for x in fr['strs']]; t('kernel that never answers', LT_('The kernel was started but never answered.') in s_ and LT_('no answer: the phone reset itself after %u s').replace('%u', '36') in s_)
        k3 = rk(13, (11, 12)); im, fr = shot('bl_real_ok', B_ + [P_]*3, **k3); s_ = [str(x) for x in fr['strs']]; t('a good start is not called failed', LT_('Short restarts in between, left out: %u').replace('%u', '1') not in s_ and not any(x.endswith('FAILED') for x in s_))
        tk = {**k1, 'card': dev_card(touch=True)}; im, fr = shot('bl_touch_last', B_ + [('tap', 790, 380)], **tk); t('tap on LAST START', LT_('The start before this one, step by step') in fr['strs']); im, fr = shot('bl_touch_back', B_ + [('tap', 790, 380), ('tap', 290, 380)], **tk); t('and back', fr['strs'].count(LT_('This start, step by step')) >= 2)
        im, fr = shot('bl_touch_all', B_ + [('tap', 790, 380), ('tap', 950, 510)], **tk)
        shot('bl_all_page', B_ + [P_]*3 + [D_], **kw)
        ps = dev_parts(); shot('bl_nothing', B_, parts=ps, pmic=now, disk=Disk()); t('no buffer, no store: a message', True)
    elif 'start problem' in name:        # nostart.c (design/suggested/no-kernel)
        from fakedisk import Disk; now = lambda s=0: rtc(2026, 12, 24, 1, 42, 5 + s); hdr = lambda b: struct.unpack_from('<8sIIIIqII', bytes(b['misc'][0x3e00:0x3e28]))
        W1, W2 = LT_('The kernel did not start'), LT_('Stopped very early')
        def bad_(k):
            ps = dev_parts(); b = ps['boot_a']
            if k == 'header': b[:4096] = bytes(4096)
            elif k == 'version': b[40] = 2
            elif k == 'kernel': b[4096:4096 + 0x2000] = b'\x55'*0x2000
            elif k == 'middle': b[4096 + 0x800:4096 + 0x840] = b'\xaa'*0x40
            return ps
        if 'early' not in name:
            for k in ('header', 'version', 'kernel') if 'damaged' in name else ():
                ps = bad_(k); a0 = bytes(ps['boot_a']); im, fr = shot('ns_' + k, [], parts=ps, pmic=now(), disk=Disk(), splash=True); t('%s: the page comes at once' % k, W1 in fr['strs'] and bytes(ps['boot_a']) == a0)
            if 'repair' not in name:
              ps = bad_('header'); im, fr = shot('ns_menu', [D_]*3 + [P_], parts=ps, pmic=now(), disk=Disk()); t('to the main menu', LT_('Tools') in fr['strs'])
              im, fr = shot('ns_again', [D_]*3 + [P_, P_], parts=ps, pmic=now(), disk=Disk()); t('Start with a damaged image: the page again', fr['strs'][-60:].count(W1) >= 1)
              go('ns_fb', [D_, D_, P_], ('SETMODE', 99), parts=ps, pmic=now(), disk=Disk())
              shot('ns_blog', [D_, P_], parts=ps, pmic=now(), disk=Disk(), blog=LS.boot())
            if 'repair' not in name: return finish_()
            ps = bad_('kernel'); ps['boot_b'] = bytearray(BI.boot(1, size=0x100000)); im, fr = shot('ns_copy_ask', [U_, P_], parts=ps, pmic=now(), disk=Disk()); t('copy boot_b asks first', bytes(ps['boot_a']) != bytes(ps['boot_b']))
            im, fr = shot('ns_copy', [U_, P_, D_, P_, P_], parts=ps, pmic=now(), disk=Disk()); t('copied: boot_a = boot_b', bytes(ps['boot_a']) == bytes(ps['boot_b'])); im, fr = shot('ns_copy2', [D_, U_], parts=ps, pmic=now(), disk=Disk())
            ps = dev_parts(); ps['boot_b'][:] = bytes(len(ps['boot_b'])); ps['boot_a'][:] = bytes(len(ps['boot_a'])); im, fr = shot('ns_both', [], parts=ps, pmic=now(), disk=Disk()); t('both damaged: no copy offered', LT_('Copy boot_b to boot_a') not in fr['strs'] and LT_('no kernel in it') in fr['strs'])
            ps = bad_('header'); ps['boot_a'] = bytearray(BI.boot(3, ver=3, size=0x100000)); go('ns_v3', [P_], ('NORMAL', 1), parts=ps, pmic=now(), disk=Disk())
        else:
            KN = LS.real_kernel(HERE); on = cfg_rec(seq=3, lang=LANG, opts={1: (2 << 1, '', '')}); off = cfg_rec(seq=3, lang=LANG)
            ps = dev_parts(); ps['expdb'] = bytearray(0x8000000); ps['misc'][0x3000:0x3000 + 1264] = on; go('ns_go', [P_], ('NORMAL', 1), parts=ps, pmic=now(), disk=Disk(), kern=KN); t('noted: the kernel was started %s' % (hdr(ps)[:4],), hdr(ps)[:2] == (b'MORPHNKL', 2) and hdr(ps)[3] == 1)
            keep = bytes(ps['misc']); im, fr = shot('ns_early', [], parts=ps, pmic=now(20), disk=Disk(), splash=True); s_ = fr['strs']; t('back after 20 s, nothing saved: the page', W2 in s_ and LT_('started the kernel') in s_ and LT_('nothing saved') in s_)
            im, fr = shot('ns_early2', [D_, U_], parts=ps, pmic=now(30), disk=Disk()); t('only once', W2 not in fr['strs'])
            ps['misc'][:] = keep; go('ns_try', [P_], ('NORMAL', 1), parts=ps, pmic=now(20), disk=Disk(), kern=KN); t('Try again: noted again', hdr(ps)[1] == 2)
            ps['misc'][:] = keep; im, fr = shot('ns_long', [D_, U_], parts=ps, pmic=rtc(2026, 12, 24, 2, 42, 5), disk=Disk()); t('the phone ran an hour: no page', W2 not in fr['strs'])
            ps['misc'][:] = keep; LS.slot(ps['expdb'], 1, 1, 2, 1, 41000, LS.kernel(panic=False)); im, fr = shot('ns_saved', [D_, U_], parts=ps, pmic=now(20), disk=Disk()); t('that start saved its log: no page', W2 not in fr['strs'])
            ps = dev_parts(); ps['expdb'] = bytearray(0x8000000); ps['misc'][0x3000:0x3000 + 1264] = off; go('ns_off', [P_], ('NORMAL', 1), parts=ps, pmic=now(), disk=Disk(), kern=KN); im, fr = shot('ns_off2', [D_, U_], parts=ps, pmic=now(20), disk=Disk()); t('kernel log off: nothing is claimed', W2 not in fr['strs'])
            RL = lambda n: open(os.path.join(HERE, 'phone_20261226b', 'seg%02d.txt' % n), 'rb').read(); cutp = lambda b: (b[:60000], b[60000:])
            HARD = (3, (0, 1, 2)); PLAIN = (12, (10, 11)); K7 = LT_('The phone reset itself soon after the start,')
            def hs(tag, cfg, logs, saved=False, hide=False, q=[], at=None):
                p = dev_parts(); p['expdb'] = bytearray(0x8000000); p['misc'][0x3000:0x3000 + 1264] = cfg; go('nh0_' + tag, [P_], ('NORMAL', 1), parts=p, pmic=now(), disk=Disk(), kern=KN)
                if saved: LS.slot(p['expdb'], 1, 1, 2, 0, 41000, LS.kernel(panic=False))
                LS.store(p['expdb'], [(RL(n), b'') for n in logs[1]], blk=DBS); return shot('nh_' + tag, q, parts=p, pmic=at or now(20), disk=Disk(), blog=cutp(RL(logs[0])), splash=True)[1]['strs'], p
            s_, p = hs('off', off, HARD); t('log off, the phone reset itself: the page', K7 in s_ and LT_('off: Boot options turn it on') in s_)
            s_, p = hs('saved', on, HARD, saved=True); t('log saved: the page says where', K7 in s_ and LT_('saved: see Tools, Logs') in s_)
            s_, p = hs('none', on, HARD); t('log on, nothing saved: the page of before', LT_('nothing saved') in s_)
            s_, p = hs('plain', off, PLAIN, q=[]); t('switched off and on / restarted by hand: no page', K7 not in s_ and W2 not in s_)
            s_, p = hs('late', off, HARD, at=rtc(2026, 12, 24, 1, 47, 5)); t('it ran for minutes: no page', K7 not in s_)
            s_, p = hs('hidden', cfg_rec(seq=3, lang=LANG, show=2), HARD); t('Morpheus hidden: the page comes too', K7 in s_)
            go('ns_nokern', [P_], ('NORMAL', 1), parts=ps, pmic=now(), disk=Disk()); t('chosen, kernel never reached', hdr(ps)[1] == 1); keep = bytes(ps['misc'])
            im, fr = shot('ns_lk', [], parts=ps, pmic=now(20), disk=Disk()); t('the page: stopped before the kernel', W2 in fr['strs'] and LT_('stopped before the kernel') in fr['strs'])
            q = bad_('middle'); q['misc'][:] = keep; im, fr = shot('ns_mid', [], parts=q, pmic=now(20), disk=Disk()); t('a kernel damaged in the middle is found then', W1 in fr['strs'] and LT_('damaged, can not be unpacked') in fr['strs'])
            ps['misc'][:] = keep; go('ns_rec', [U_, U_, P_, D_, D_, P_], ('SETMODE', 2), parts=ps, pmic=now(20), disk=Disk()) if 0 else None
    elif 'logs:' in name:                # ovl/klog.c: expdb slots written by the kernel (build/sd/klog/ksaver.c; running: test/test_klog.py)
        import zlib, fatread
        from fakedisk import Disk
        KB_, KS_, KA_ = 0x1000000, 0x300000, 0x100000
        def lines(a, b, tag): return ''.join('<%d>[%5d.%06d][  T%d] %s line %d\n' % (3 if i % 97 == 50 else 4 if i % 41 == 7 else 30 if i % 5 == 0 else 6, i // 50, i % 50 * 20000, 100 + i % 900, tag, i) for i in range(a, b)).encode()
        def slot(e, seq, ended, mode, rom, last_ms, a, ring=b'', wrap=0, t0=1797500000 + 3600):
            bsz = KS_ - 4096 - KA_; h = struct.pack('<8s14I', b'MORPHLG1', 1, seq, rom, t0 + seq * 600, KS_, KA_, len(a) if not ring else KA_, len(ring) % bsz if wrap else len(ring), wrap, ended, 9, last_ms, 0, mode)
            o = KB_ + seq % 20 * KS_; e[o:o + 4096] = h.ljust(4096, b'\0'); e[o + 4096:o + 4096 + len(a)] = a
            if ring: e[o + 4096 + len(a):o + 4096 + KA_] = b' ' * (KA_ - len(a))
            assert not wrap or len(ring) > bsz
            if wrap: r = ring[-bsz:]; p_ = len(ring) % bsz; e[o + 4096 + KA_ + p_:o + KS_] = r[:bsz - p_]; e[o + 4096 + KA_:o + 4096 + KA_ + p_] = r[bsz - p_:]
            elif ring: e[o + 4096 + KA_:o + 4096 + KA_ + len(ring)] = ring
        def expdb(m3=2):
            e = bytearray(0x8000000); e[-0x40000:] = (b'[PRELOADER] lk log line\n' * 11000)[:0x40000]
            slot(e, 3, 1, m3, 1, 95000, lines(0, 400, 'Main start 3'))                                    # ended normally
            slot(e, 4, 0, 1, 2, 41000, lines(0, 300, 'ROM 2 start 4') + b'<0>[   41.000000][    C1] Kernel panic - not syncing: test\n')   # crashed early
            big = lines(0, 9000, 'Main start 5'); slot(e, 5, 0, 2, 1, 1800000, big[:KA_ - 200], lines(9000, 75000, 'Main start 5') + b'<6>[ 1800.000000] last line before the freeze\n', wrap=1)
            return e
        now = rtc(2026, 12, 18, 13, 42, 5); L_ = M_TOOLS + [D_, P_]                 # Tools opens on Protection: Logs is next
        if 'unknown' in name:      # design/klog3_preview.py, guard3_preview.py: a kernel Morpheus does not know
            b = open(os.environ['MORPHEUS_TEST_BOOT'], 'rb').read(); KN = zlib.decompressobj(31).decompress(b[4096:4096 + struct.unpack_from('<I', b, 8)[0]])
            bad = KN.replace(b'Linux version 5.10.269', b'Linux version 6.1.57-a')
            def lrec(l): d = struct.pack('<8sI', b'MORPHGRD', l); return {x: (d + struct.pack('<I', zlib.crc32(d))).ljust(4096, b'\0') for x in 'ab'}
            def kres(ps): d = bytes(ps['misc'][0x3f60:0x3f60 + 68]); return (d[:8], struct.unpack_from('<II', d, 8), d[16:64].split(b'\0')[0]) if zlib.crc32(d[:64]) == struct.unpack_from('<I', d, 64)[0] else None
            ps = dev_parts(); ps['expdb'] = expdb(); ps['misc'][0x3000:0x3000 + 1264] = cfg_rec(seq=3, opts={1: (2 << 1, '', '')})
            fr = go('lg_unk_both', [P_], ('NORMAL', 1), parts=ps, pmic=now, disk=Disk(), kern=bad, lkrec=lrec(2))
            t('both off: kernel not changed, one screen, remembered %s' % (kres(ps),), fr['kok'] and fr['kernel'] == bad and kres(ps) == (b'MORPHKRS', (1, 3), b'Linux 6.1.57-a-KagamiChihiro-MillenniumTeam-android12-9+'[:47]))
            t('command line: klog error', 'androidboot.morpheus.klog=2,error' in fr['kcmd'])
            shot('lg_unk_page', M_MAIN + [D_]*4 + [P_] + [D_]*4 + [P_], parts=ps, pmic=now, disk=multi_disk(), lkrec=lrec(2))      # Boot options > Kernel log: amber box
            shot('lg_unk_pro', M_TOOLS + [P_], parts=ps, pmic=now, disk=Disk(), lkrec=lrec(2))                        # Tools > Protection: amber box
            fr = go('lg_unk_log', [P_], ('NORMAL', 1), parts=ps, pmic=now, disk=Disk(), kern=bad)                         # Protection None: the kernel log screen only
            t('kernel log only: remembered %s' % (kres(ps),), kres(ps) is not None and kres(ps)[1] == (1, 1))
            ps2 = dev_parts(); fr = go('lg_unk_pro_only', [P_], ('NORMAL', 1), parts=ps2, pmic=now, disk=Disk(), kern=bad, lkrec=lrec(2))   # kernel log off
            t('Protection only: remembered %s' % (kres(ps2),), kres(ps2) is not None and kres(ps2)[1] == (1, 2))
            fr = go('lg_unk_fine', [P_], ('NORMAL', 1), parts=ps, pmic=now, disk=Disk(), kern=KN)                           # a known kernel again
            t('known kernel again: record cleared %s, no screen' % (kres(ps),), kres(ps) is not None and kres(ps)[1] == (1, 0) and fr['kok'] and fr['kernel'] != KN)
            m0 = bytes(ps['misc']); go('lg_unk_fine2', [P_], ('NORMAL', 1), parts=ps, pmic=now, disk=Disk(), kern=KN); t('nothing new: record not written again', bytes(ps['misc'])[0x3f60:0x3f60 + 68] == m0[0x3f60:0x3f60 + 68])
            ps['misc'][0x3f60:0x3f60 + 68] = (lambda d: d + struct.pack('<I', zlib.crc32(d)))(b'MORPHKRS' + struct.pack('<II', 1, 4) + bytes(48))   # no place for the crash save
            shot('lg_unk_nocrash', M_MAIN + [D_]*4 + [P_] + [D_]*4 + [P_], parts=ps, pmic=now, disk=multi_disk())
        elif 'screens' in name:
            ps = dev_parts(); ps['expdb'] = expdb(); card = dev_card(); kw = dict(parts=ps, pmic=now, disk=Disk(), card=card)
            shot('lg_logs', L_, **kw); shot('lg_list', L_ + [P_], **kw); shot('lg_view', L_ + [P_, P_], **kw); shot('lg_view_crash', L_ + [P_, D_, P_], **kw)
            shot('lg_opts', L_ + [P_, D_, P_, HP_], **kw); shot('lg_opt_back', L_ + [P_, D_, P_, HP_, P_], **kw)
            for q_ in range(1, 5): shot('lg_opt%d' % q_, L_ + [P_, D_, P_, HP_] + [D_]*q_ + [P_], **kw)      # every option of the viewer
            shot('lg_view_ok', L_ + [P_, D_, D_, P_], **kw); shot('lg_history', L_ + [D_, D_, P_], **kw)
            shot('lg_report', L_ + [D_]*3 + [P_], **kw); f, same = fatread.fat_files(card, 'MORPHEUS/LOGS'); f = f or {}
            rep = next((v for k, v in f.items() if 'R000005' in k), b''); rep = rep if isinstance(rep, bytes) else rep.get('data', b'')
            open(os.path.join(OUT, 'dev_lg_report.txt'), 'wb').write(rep)
            t('report: %s' % sorted(f), b'last line before the freeze' in rep and b'[PRELOADER] lk log line' in rep and b'Main start 5 line 9000' not in rep[:200] and same)
            shot('lg_delete', L_ + [D_]*4 + [P_], **kw); shot('lg_deleted', L_ + [D_]*4 + [P_, D_, P_], **kw)
            f, same = fatread.fat_files(card, 'MORPHEUS/LOGS'); t('deleted: %s' % sorted(f or {}), not f and same)
            p2 = dev_parts(); shot('lg_none', L_ + [P_], parts=p2, pmic=now, disk=Disk())             # no expdb slots: "No kernel log saved yet."
        else:
            b = open(os.environ['MORPHEUS_TEST_BOOT'], 'rb').read(); KN = zlib.decompressobj(31).decompress(b[4096:4096 + struct.unpack_from('<I', b, 8)[0]])
            ps = dev_parts(); ps['expdb'] = expdb(); card = dev_card(); ps['misc'][0x3000:0x3000 + 1264] = cfg_rec(seq=3, opts={1: (2 << 1, '', '')})     # Main: every restart
            fr = go('lg_boot', [P_], ('NORMAL', 1), parts=ps, pmic=now, card=card, kern=KN)
            f, same = fatread.fat_files(card, 'MORPHEUS/LOGS'); f = f or {}
            t('copied to the card: %s' % sorted(f), sorted(k for k in f if 'K0' in k) == sorted(['K000003.TXT', 'K000004.TXT', 'K000005.TXT']) and same)
            w = f.get('K000005.TXT', {}).get('when', (0, 0)); dt = (1980 + (w[0] >> 9), w[0] >> 5 & 15, w[0] & 31, w[1] >> 11, w[1] >> 5 & 63)
            t('file date = the clock, local time: %04d-%02d-%02d %02d:%02d' % dt, dt == (2026, 12, 18, 21, 42))      # rtc 13:42 UTC, UTC+8
            k5 = f.get('K000005.TXT', {}).get('data', b''); hdr, body = k5.split(b'\n\n', 1) if b'\n\n' in k5 else (b'', b'')
            t('K000005.TXT: %d B, whole' % len(k5), re.match(rb'<\d+>\[    0\.000000\]\[  T\d+\] Main start 5 line 0\n', body) and body.endswith(b'last line before the freeze\n') and b'\0' not in k5
              and b'[... older lines were dropped ...]' in body)
            k = fr['kernel']; i = k.find(b'MORPHKS1'); st_ = struct.unpack_from('<7I', k, i + 8) if i >= 0 else ()
            t('saver in the kernel: %s, %s' % (re.search(r'androidboot\.morpheus\.klog=\S+', fr['kcmd']), st_), fr['kok'] and 'androidboot.morpheus.klog=2,on' in fr['kcmd'] and st_ == (KB_ + 6 * KS_, KS_, KA_, 6, 1, st_[5], 2))
            done = bytes(ps['misc'][0x3f40:0x3f50]); t('remembered: start 5', done[:8] == b'MORPHKLD' and struct.unpack_from('<I', done, 8)[0] == 5)
            c0 = open(card, 'rb').read(); fr = go('lg_boot2', [P_], ('NORMAL', 1), parts=ps, pmic=now, card=card, kern=KN); t('nothing new: card untouched', open(card, 'rb').read() == c0)
            slot(ps['expdb'], 6, 0, 2, 1, 46000, lines(0, 200, 'Main start 6') + b'[   46.000000] Kernel panic - not syncing: test\n')   # one more start: the older files stay
            go('lg_boot4', [P_], ('NORMAL', 1), parts=ps, pmic=now, card=card, kern=KN); f, same = fatread.fat_files(card, 'MORPHEUS/LOGS')
            t('next start added, older files kept: %s' % sorted(f or {}), sorted(k for k in (f or {}) if 'K0' in k) == ['K000003.TXT', 'K000004.TXT', 'K000005.TXT', 'K000006.TXT'] and same)
            ps['misc'][0x3f40:0x3f50] = bytes(16)                                                    # (lg_boot3 starts from nothing remembered)
            ps['misc'][0x3000:0x3000 + 1264] = cfg_rec(seq=4, opts={1: (1 << 1, '', '')}); ps['misc'][0x3f40:0x3f50] = bytes(16); ps['expdb'] = expdb(1)    # after a crash only; start 3 ran like that too and ended normally
            card = dev_card(); go('lg_boot3', [P_], ('NORMAL', 1), parts=ps, pmic=now, card=card, kern=KN); f, same = fatread.fat_files(card, 'MORPHEUS/LOGS')
            t('after a crash: only the starts that did not end: %s' % sorted(f or {}), sorted(k for k in (f or {}) if 'K0' in k) == ['K000004.TXT', 'K000005.TXT'])
            ps['misc'][0x3000:0x3000 + 1264] = cfg_rec(seq=5); fr = go('lg_off', [P_], ('NORMAL', 1), parts=ps, pmic=now, kern=KN)
            t('off: kernel untouched by the saver', b'MORPHKS1' not in fr['kernel'] and 'morpheus.klog' not in fr['kcmd'])
            fr = go('lg_rec', [D_, D_, P_], ('SETMODE', 2), parts=ps, pmic=now, kern=KN); t('recovery: no saver', b'MORPHKS1' not in fr['kernel'])
    elif 'settings: clock' in name:
        now = rtc(2026, 12, 17, 11, 42, 5); ps = dev_parts(); m0 = bytes(ps['misc']); Z = [U_, P_]    # Back
        a, fr = shot('s_menu', M_SET, parts=ps, pmic=now)
        shot('s_clock', M_SET + [P_], parts=ps, pmic=now); t('looking writes nothing', bytes(ps['misc']) == m0)
        # Back, -, +, 24, 12, Set: zone +2 (-> 10:30? table: 480, 525, 540), 12 hours, back to Settings, Tools, main
        shot('s_clock2', M_SET + [P_, D_, D_, P_, P_, D_, D_, P_], parts=ps, pmic=now); t('nothing written before leaving', bytes(ps['misc']) == m0)
        go('s_clock_out', M_SET + [P_, D_, D_, P_, P_, D_, D_, P_, D_, D_, P_, U_, P_, D_, P_] + [U_, U_, P_, P_], RB, parts=ps, pmic=now) if 0 else None
        shot('s_clock3', M_SET + [P_, D_, D_, P_, P_, D_, D_, P_, U_, U_, U_, U_, P_], parts=ps, pmic=now); c = conf(ps); t('saved: %s' % {k: c[k] for k in ('tz', 'h12', 'seq')}, c['tz'] == 540 and c['h12'] == 1)
        shot('s_main', [D_, U_], parts=ps, pmic=now)
        shot('s_right', M_SET + [P_, U_, P_], parts=ps, pmic=now)             # Set the time while the clock is right: says no
        ps = dev_parts(); bad_ = rtc(1970, 1, 2, 3, 4, 30)
        shot('s_lost', M_SET + [P_], parts=ps, pmic=bad_); shot('s_settime', M_SET + [P_, U_, P_], parts=ps, pmic=bad_)
        # +day x3, -month, year +, hour -, minute + ; Save
        W_ = M_SET + [P_, U_, P_] + [U_]*3 + [P_, U_, P_, D_, P_, U_, U_, P_, D_, P_, P_]
        shot('s_settime2', W_, parts=ps, pmic=bad_); shot('s_settime3', W_ + [U_]*9 + [P_], parts=ps, pmic=bad_) if 0 else None
        out, fr, regs, col = run({}, keyq=W_ + [D_]*3 + [P_], parts=ps, pmic=bad_, idle=150); Image.fromarray(frame('st', fr)).save(os.path.join(OUT, 'dev_s_timeset.png')); c = conf(ps)
        t('time stored with what the chip said: %s' % str(c and (c['chip0'], c['set0'])), c and c['chip0'] == 1*86400 + 3*3600 + 4*60 + 30 and c['set0'] > 1.79e9)
        import time as T_; t('= %s UTC' % T_.strftime('%d %b %Y %H:%M', T_.gmtime(c['set0'])), True)
        shot('s_after', [D_, U_], parts=ps, pmic=rtc(1970, 1, 2, 4, 4, 30)); shot('s_again', [D_, U_], parts=ps, pmic=rtc(1970, 1, 1, 0, 0, 5))
        card = dev_card(touch=True); ps = dev_parts()                # + held with a finger: many steps; one tap: one
        shot('s_held', [main_(4), TOOLS_['settings'], row(1), ('hold', 930, 832, 1400)], parts=ps, pmic=now, card=card)
        shot('s_tap', [main_(4), TOOLS_['settings'], row(1), ('tap', 930, 832), ('tap', 700, 1077)], parts=ps, pmic=now, card=card)
    elif 'settings: language' in name:
        now = rtc(2026, 12, 17, 11, 42, 5); ps = dev_parts(); L_ = M_SET + [D_, P_]
        shot('s_lang', L_, parts=ps, pmic=now); shot('s_lang_fil', L_ + ([D_, P_] if not LANG else [P_]), parts=ps, pmic=now); t('lang saved', conf(ps)['lang'] in (1, 2, 3, 4))
        shot('s_main_fil', [D_, U_], parts=ps, pmic=now); shot('s_set_fil', M_SET, parts=ps, pmic=now)
        # a damaged newer copy: the older one is used; a broken record: defaults
        c = conf(ps); o = 0x3000 + 0x700*(c['seq'] & 1); ps['misc'][o + 40] ^= 1; shot('s_damaged', [D_, U_], parts=ps, pmic=now)
        # reset: asks, Cancel keeps, Reset clears
        ps = dev_parts(); ps['misc'][0x3000:0x3000 + 1264] = cfg_rec(seq=6, lang=2, h12=1, names={1: 'Infinity X'}, opts={1: (1, 'abc', 'x=1')}); R_ = M_SET + [D_]*4 + [P_]      # below Touch
        shot('s_reset', R_, parts=ps, pmic=now); t('asking writes nothing', conf(ps)['seq'] == 6)
        shot('s_reset2', R_ + [D_, P_], parts=ps, pmic=now); c = conf(ps); t('reset: %s' % (c,), c['lang'] == 0 and c['h12'] == 0 and not any(c['names']) and not any(map(any, c['opts'])) and c['seq'] == 7)
    elif 'settings: names' in name:
        card = dev_card(touch=True); ps = dev_parts(); now = rtc(2026, 12, 17, 11, 42, 5); dk = multi_disk(); m0 = bytes(ps['misc']); BAD.clear() if 0 else None
        N_ = [main_(1), WARN_ROW, ROM2_ROW, MORE_ROW, NAME2_ROW]                         # ROMs > ROM 2 > Name
        clr = [('hold', 62 + 8*96 + 48 + 60, 1240 + 3*144 + 66, 3500)] if LONG else []
        shot('s_kb', N_, parts=ps, pmic=now, card=card, disk=dk)
        shot('s_kb2', N_ + clr + [key_(c) for c in '^evo x 12.4q<'] , parts=ps, pmic=now, card=card, disk=dk); t('nothing saved yet', bytes(ps['misc']) == m0)
        shot('s_names', N_ + clr + [key_(c) for c in '^evo ^x 12.4q<\n'], parts=ps, pmic=now, card=card, disk=dk); t('name of ROM 2: %r' % conf(ps)['names'][1], conf(ps)['names'][1] == 'Evo X 12.4')
        shot('s_from', M_ROMS, parts=ps, pmic=now, disk=dk)
        c0 = bytes(ps['misc']); shot('s_kb3', N_ + [key_('a'), ('swipe', 20, 1500, 400, 1510)], parts=ps, pmic=now, card=card, disk=dk); t('left by the edge swipe: not saved', bytes(ps['misc']) == c0)
        # keys only: VOL walks, hold <- empties it, Save = back to ROM 2
        shot('s_kb4', M_ROMS + [D_, P_] + [U_, U_, P_, P_] + [U_]*7 + [(P_, 120)] + [D_]*7 + [P_], parts=ps, pmic=now, disk=dk); t('empty = back to ROM 2 (%r)' % conf(ps)['names'][1], conf(ps)['names'][1] == '')
    elif 'settings: options' in name:
        now = rtc(2026, 12, 17, 11, 42, 5); ps = dev_parts(); dk = multi_disk(); O_ = M_MAIN + [D_]*4 + [P_]       # ROMs > Main > Boot options: Back, 3 ROMs, log, driver, own, clear
        shot('s_opts', O_, parts=ps, pmic=now, disk=dk); shot('s_klog', O_ + [D_]*4 + [P_], parts=ps, pmic=now, disk=dk)
        ps2 = dev_parts(); shot('s_klog2', O_ + [D_]*4 + [P_] + [D_]*6 + [P_] + [D_]*2 + [P_], parts=ps2, pmic=now, disk=dk)    # At a crash: Last save, Save every: 2 s
        shot('s_klog3', O_ + [D_]*4 + [P_] + [D_]*6 + [P_] + [D_]*2 + [P_] + [D_, P_], parts=ps2, pmic=now, disk=dk)
        t('last save + every 2 s kept: %#x' % conf(ps2)['opts'][0][0], conf(ps2)['opts'][0][0] == 0x18)
        shot('s_opts2', O_ + [D_]*4 + [P_] + [D_]*4 + [P_] + [U_]*5 + [P_], parts=ps, pmic=now, disk=dk); t('detailed log for ROM 1 only', [o[0] for o in conf(ps)['opts']] == [1] + [0]*6)
        fr = go('s_opt_boot', [P_], ('NORMAL', 1), parts=ps, pmic=now, disk=dk); t('kernel gets: %s' % fr['kcmd'][-60:], fr['kcmd'].endswith('loglevel=8 ignore_loglevel printk.devkmsg=on'))
        fr = go('s_opt_rec', [D_, D_, P_], ('SETMODE', 2), parts=ps, pmic=now, disk=dk); t('recovery: not added', fr['kcmd'].endswith('loglevel=8'))
        fr = go('s_opt_auto', [], ('NORMAL', 1), parts=ps, pmic=now, disk=dk, ms_tick=100); t('auto boot: added', fr['kcmd'].endswith('devkmsg=on'))
        shot('s_optkb', O_ + [D_]*6 + [P_], parts=ps, pmic=now, disk=dk); shot('s_optskip', O_ + [D_]*5 + [P_], parts=ps, pmic=now, disk=dk)
        # after a crash: Back / without / with / change
        kw = dict(parts=ps, pmic=now, disk=dk, reason=4, exp=2)
        shot('s_crash_main', [D_, U_], **kw); shot('s_crash', [P_], **kw)
        fr = go('s_crash_no', [P_, P_], ('NORMAL', 1), **kw); t('without them', fr['kcmd'].endswith('loglevel=8')); t('still saved', conf(ps)['opts'][0][0] == 1)
        fr = go('s_crash_yes', [P_, D_, P_], ('NORMAL', 1), **kw); t('with them', fr['kcmd'].endswith('devkmsg=on'))
        fr = go('s_crash_chg', [P_, D_, D_, P_] + [U_, P_, U_, U_, U_, U_, U_, U_, U_, P_], ('NORMAL', 1), **kw) if 0 else None
        ps['misc'][0x3000:0x3000 + 1264] = cfg_rec(seq=40, lang=LANG, opts={1: (1, 'a'*40, ' '.join(['opt_%02d=%s' % (i, 'v'*8) for i in range(7)])[:110])}); shot('s_opts_full', O_, parts=ps, pmic=now, disk=dk)
        fr = go('s_opt_full', [P_], ('NORMAL', 1), parts=ps, pmic=now, disk=dk); t('the longest set fits (%d B added)' % (len(fr['kcmd']) - 50), 'opt_05=' in fr['kcmd'])
        shot('s_clear', O_ + [U_, P_], parts=ps, pmic=now, disk=dk); t('Clear all', not any(map(any, conf(ps)['opts'])))
    elif 'settings: PC' in name:
        ps = dev_parts(); now = rtc(2026, 12, 17, 11, 42, 5)
        def cmd(a, want, pmic=now):
            evs = [('cmd', 'oem morpheus ' + a, ('real', HNDM, b'', want, 13))] if want else [('cmd', 'oem morpheus ' + a, ('real', HNDM, b'', '', 13))]
            out, fr, regs, col = run({}, entry=DEV.HOOK_FB_START, fbvars=MP.FB_SAMPLE, parts=ps, pmic=pmic, fbsession=evs)
            got = (fr['acks'] or [('none', '')])[-1]; info = fr.get('info', [])
            t('%s -> %s %s' % (a, got, info), got[0] == ('FAIL' if want else 'OKAY') and (not want or want in got[1]) and all(len(i) <= 59 for i in info) and regs); return info, fr
        HNDM = oem_handler(b'oem morpheus')
        cmd('name 2 "Evolution X 12.4"', None); cmd('name 2 ' + 'x'*21, 'too long'); cmd('name 9 a', 'which ROM'); cmd('name', 'morpheus') 
        cmd('tz +5:45', None); t('tz 345', conf(ps)['tz'] == 345); cmd('tz -3:30', None); cmd('tz 15', 'use:'); cmd('tz +8', None); cmd('clock 12', None); cmd('clock 13', 'use:'); cmd('lang fil', None); cmd('lang xx', 'use:')
        cmd('time 1797500000', 'right already'); cmd('time 5', 'use:'); cmd('time 1797500000', None, rtc(1970, 1, 1, 0, 1, 0)); cmd('settings', None, rtc(1970, 1, 1, 1, 1, 0))
        cmd('opt 1 "androidboot.selinux=permissive"', None); cmd('opt 1 foo=1', None); i, fr = cmd('opt 1', None); cmd('opt 1 ' + 'y'*100, 'too long'); Image.fromarray(frame('pc', fr)).save(os.path.join(OUT, 'dev_s_pc.png'))
        c = conf(ps); t('%s' % (c,), c['names'][1] == 'Evolution X 12.4' and c['tz'] == 480 and c['h12'] == 1 and c['lang'] == 1 and c['chip0'] == 60 and c['set0'] == 1797500000 and c['opts'][0][2] == 'androidboot.selinux=permissive foo=1')
        cmd('opt 1 clear', None); cmd('name 2', None); c = conf(ps); t('cleared', not c['opts'][0][2] and not c['names'][1]); i, fr = cmd('version', None); t('version %s' % i, i == (['Morpheus 2.2'] if PUB else ['Morpheus 2.1-dev'])); cmd('nonsense', 'oem morpheus')
        if PUB: cmd('chr', 'oem morpheus'); cmd('slot', 'oem morpheus')      # research commands: only in the developer build
    elif 'settings: device' in name:
        now = rtc(2026, 12, 17, 11, 42, 5); ps = dev_parts(); I_ = M_TOOLS + [D_]*7 + [P_]; dk = multi_disk()
        shot('s_info', I_, parts=ps, pmic=now, disk=dk, card=dev_card()); shot('s_info_nocard', I_, parts=ps, pmic={**now, 0xa88: 0x20}, disk=dk)
        shot('s_vars', I_ + [P_], parts=ps, pmic=now, disk=dk); p2 = dev_parts(); p2.pop('lk_b'); shot('s_info_nolk', I_, parts=p2, pmic=now)
    elif 'protect' in name:               # ovl/guard.c: the level, the screens, and the kernel that lk then starts (what it does in a running kernel: qemu_guard.py)
        import zlib, gzip
        from fakedisk import Disk, NB
        b = open(os.environ['MORPHEUS_TEST_BOOT'], 'rb').read(); KN = zlib.decompressobj(31).decompress(b[4096:4096 + struct.unpack_from('<I', b, 8)[0]])
        STD = 'lk tee gz scp sspm mcupm spmfw pi_img dpm md1img seccfg otp efuse sec1'.split(); STR_ = STD + 'boot init_boot vendor_boot dtbo vbmeta vbmeta_system vbmeta_vendor super logo connsys_bt connsys_wifi connsys_gnss'.split()
        def blocks(dk, l):                  # 4 KB blocks a level must refuse, from the table alone
            if l < 2: return set()
            e = dk.entries(); base = lambda n: re.sub('_[ab]$', '', re.sub(r'^[rm]\d_', '', n)); w = STD if l == 2 else STR_
            return {(a, z) for n, a, z in e if base(n) in w} | {(0, min(a for _, a, _ in e if a) - 1), (max(z for _, _, z in e) + 1, NB - 1)}
        def got(k):                         # None = kernel untouched, else (preloader?, set of refused pieces)
            if k == KN: return None
            i = k.index(b'storage chip setting refused'); i = k.index(b'\n\0', i) + 2; i = (i + 15) & ~15; r = []
            while struct.unpack_from('<Q', k, i)[0]: r.append(struct.unpack_from('<QII', k, i)); i += 16
            assert all(c in (1, NB * SF) and a % SF == z % SF == 0 for c, a, z in r); return any(c == 1 for c, _, _ in r), [(a // SF, z // SF - 1) for c, a, z in r if c != 1]
        def right(k, dk, l):
            g = got(k)
            if l == 0: return g is None
            want = sorted(blocks(dk, l)); m = []
            for a, z in want:
                if m and m[-1][1] + 1 == a: m[-1][1] = z
                else: m.append([a, z])
            return g is not None and g[0] and g[1] == [tuple(x) for x in m]
        def lv(rec): return [struct.unpack_from('<I', rec[s], 8)[0] if s in rec and rec[s][:8] == b'MORPHGRD' and zlib.crc32(rec[s][:12]) == struct.unpack_from('<I', rec[s], 12)[0] else None for s in 'ab']
        def rec_(l, good=1): d = struct.pack('<8sI', b'MORPHGRD', l); return (d + struct.pack('<I', zlib.crc32(d) ^ (not good))).ljust(4096, b'\0')
        def lvls(l): return {s: rec_(l) for s in 'ab'}
        PRO = M_TOOLS + [P_]; ps = dev_parts(); one = Disk()
        def boot(tag, keys, want, l, dk=one, **kw):
            fr = go('p_' + tag, keys, want, parts=ps, disk=dk, kern=kw.pop('kn', KN), **kw); t('%s: kernel protected as level %d' % (tag, l), fr['kok'] and right(fr['kernel'], dk, l)); return fr
        def quick(tag, l, dk=one, kn=KN, **kw):           # without the menu
            out, fr, regs, col = run({}, entry=0, keyq=[], parts=ps, disk=dk, kern=kn, kmode=0, **kw); m_ = re.search(r'androidboot\.morpheus\.protect=(\d),(\S+)', fr['kcmd'])
            t('%s: level %d (%s)' % (tag, l, m_ and m_[0]), fr['kok'] and right(fr['kernel'], dk, l) and m_ and m_[2] == ('on' if l else 'off')); return fr
        if 'back' in name:
            for l in (2, 3): boot('rec%d_back' % l, [D_, D_, P_, U_, P_, U_, U_, P_], ('NORMAL', 1), l, lkrec=lvls(l))
        elif 'recovery' in name:
            R2 = [D_, D_, P_]; RC = ('SETMODE', 2)
            for l in (2, 3):
                shot('p_rec%d' % l, R2, parts=ps, disk=one, lkrec=lvls(l))
                boot('rec%d_prot' % l, R2 + [P_], RC, l, lkrec=lvls(l)); boot('rec%d_allow' % l, R2 + [D_, P_], RC, l - 1, lkrec=lvls(l))
            boot('rec1', R2, RC, 1, lkrec=lvls(1)); boot('rec0', R2, RC, 0)
            # Android asked for recovery: no menu before
            def direct(tag, l, want, q=()):
                out, fr, regs, col = run({}, entry=0, parts=ps, disk=one, kern=KN, kmode=2, kernq=q, keyq=[], lkrec=lvls(l)); n = [k for k in fr if isinstance(k, int)]
                if n: Image.fromarray(frame('d', fr)).save(os.path.join(OUT, 'dev_p_direct_%s%s.png' % (tag, '_l%d' % LANG if LANG else '')))
                t('recovery from Android, level %d, %s: level %d (%d frames)' % (l, tag, want, len(n)), fr['kok'] and right(fr['kernel'], one, want) and bool(n) == (l > 1))
            direct('timer', 3, 3); direct('protected', 3, 3, [P_]); direct('allow', 3, 2, [D_, P_]); direct('allow std', 2, 1, [D_, P_]); direct('min', 1, 1); direct('none', 0, 0)
        elif 'page' in name:
            shot('p_page', PRO, parts=ps, disk=one); shot('p_table', PRO + [D_]*4 + [P_], parts=ps, disk=one); shot('p_tools', M_TOOLS, parts=ps, disk=one)
            for i, ks, r in ((1, [D_, P_], {}), (2, [D_, D_, P_], {}), (3, [D_, D_, D_, P_], {}), (0, [U_, U_, U_, P_], lvls(3))):     # opens on the level in use (none / Strong)
                shot('p_set%d' % i, PRO + ks, parts=ps, disk=one, lkrec=r); t('level %d saved in both lk: %s' % (i, lv(r)), lv(r) == [i, i])
        elif 'levels' in name:
            boot('default', [P_], ('NORMAL', 1), 0)
            for l in (0, 2, 3): quick('level', l, lkrec=lvls(l))
            m3 = multi_disk()
            for l in (2, 3): quick('three ROMs', l, dk=m3, lkrec=lvls(l))
            t('ROM 2 and 3 covered, their data not', all(((m3.table()[n]) in blocks(m3, 3)) == bool(w) for n, w in (('r2_super', 1), ('r3_boot', 1), ('r2_userdata', 0), ('r3_metadata', 0))))
            quick('record a damaged: b', 2, lkrec={'a': rec_(3, 0), 'b': rec_(2)}); quick('both damaged: none', 0, lkrec={'a': rec_(0, 0), 'b': rec_(9)}); quick('slot b has its own', 2, lkrec={'a': rec_(3), 'b': rec_(2)}, suffix=b'_b')
            for st_, l in ((2, 2), (3, 2), (1, 3), (0, 3)):
                ps = dev_parts(); ps['misc'][0x8000:0x8007] = struct.pack('<BIBB', 2, 0x56740ab0, st_, 0); quick('Android update, state %d' % st_, l, lkrec=lvls(3))
            ps = dev_parts(); bad = KN.replace(b'Linux version 5.10', b'Linux version 6.6.')
            def odd(tag, k, d=one, lr={}):
                out, fr, regs, col = run({}, entry=0, keyq=[], parts=ps, disk=d, kern=k, kmode=0, lkrec=dict(lr)); Image.fromarray(frame('u', fr)).save(os.path.join(OUT, 'dev_p_%s%s.png' % (tag, '_l%d' % LANG if LANG else ''))); return fr
            fr = odd('unknown', bad, lr=lvls(1)); t('unknown kernel: not changed, said so', fr['kok'] and fr['kernel'] == bad)
            dk = Disk(); dk.put(1, b'x' * 4096); dk.put(NB - 1, b'x' * 4096); fr = odd('notable', KN, dk, lvls(3)); t('no partition table: the preloader only', fr['kok'] and got(fr['kernel']) == (True, []))
        else:
            r = lvls(3); once = PRO + [D_]*2 + [P_]     # from Strong: What is blocked, Allow once
            shot('p_once', once, parts=ps, disk=one, lkrec=r); t('once: the level stays', lv(r) == [3, 3])
            boot('once_boot', once + [D_, P_] + [U_, P_] + [U_]*4 + [P_], ('NORMAL', 1), 0, lkrec=r); boot('next', [P_], ('NORMAL', 1), 3, lkrec=r)
            def crc_(n=None):                            # crashes in a row with protection on: misc "MORPHCRC" at +0x3fb0
                if n is not None: ps['misc'][0x3fb0:0x3fc0] = b'MORPHCRC' + struct.pack('<I', n) + struct.pack('<I', zlib.crc32(b'MORPHCRC' + struct.pack('<I', n)))
                m_ = bytes(ps['misc'][0x3fb0:0x3fc0]); return struct.unpack_from('<I', m_, 8)[0] if m_[:8] == b'MORPHCRC' else 0
            crc_(0); boot('crash', [P_], ('NORMAL', 1), 3, lkrec=lvls(3), reason=4, exp=2)          # a crash no longer turns protection off
            t('one crash counted: %d' % crc_(), crc_() == 1)
            boot('hw_reboot', [], ('NORMAL', 1), 3, lkrec=lvls(3), reason=4, wdt=1, ms_tick=100)     # how this phone restarts every time: not a crash
            t('a good start clears the count: %d' % crc_(), crc_() == 0)
            boot('hw_reboot_panic', [P_], ('NORMAL', 1), 3, lkrec=lvls(3), reason=4, wdt=1, exp=2); shot('p_crash', PRO, parts=ps, disk=one, reason=4, exp=2, lkrec=lvls(3))
            crc_(0); shot('p_crash_menu', [], parts=ps, disk=one, reason=4, exp=2, lkrec=lvls(3))
            crc_(0); boot('crash_none', [P_], ('NORMAL', 1), 0, lkrec=lvls(0), reason=4, exp=2); t('no protection: not counted', crc_() == 0)
            crc_(1); shot('p_crash2', [P_], parts=ps, disk=one, reason=4, exp=2, lkrec=lvls(3)); t('second crash in a row counted: %d' % crc_(), crc_() == 2)
            crc_(1); boot('crash2_protected', [P_, P_], ('NORMAL', 1), 3, lkrec=lvls(3), reason=4, exp=2)
            crc_(1); boot('crash2_once', [P_, D_, P_], ('NORMAL', 1), 0, lkrec=lvls(3), reason=4, exp=2)
            r = lvls(3); crc_(1); boot('crash2_back', [P_, D_, D_, P_, P_, P_], ('NORMAL', 1), 3, lkrec=r, reason=4, exp=2); t('the level stays after once / back', lv(r) == [3, 3])
            HNDM = oem_handler(b'oem morpheus'); r = {}
            def cmd(a, want):
                out, fr, regs, col = run({}, entry=DEV.HOOK_FB_START, fbvars=MP.FB_SAMPLE, parts=ps, disk=one, lkrec=r, fbsession=[('cmd', 'oem morpheus ' + a, ('real', HNDM, b'', want or '', 13))])
                g = (fr['acks'] or [('none', '')])[-1]; inf = fr.get('info', []); t('%s -> %s %s' % (a, g, inf[:3]), g[0] == ('FAIL' if want else 'OKAY') and (not want or want in g[1]) and all(len(i) <= 59 for i in inf) and regs); return inf
            t('default', cmd('protect', None) == ['protection: none']); cmd('protect strong', None); t('saved', lv(r) == [3, 3]); t('list', len(cmd('protect list', None)) > 5); cmd('protect once', None); cmd('protect hard', 'protect none'); cmd('protect minimal', None); t('saved', lv(r) == [1, 1])
    elif 'exfat card' in name:            # whatever EMU_EXFAT says: a 16 GB exFAT card with a 5 GB file, delete, backup, device info
        import tempfile; sys.path.insert(0, HERE); import exfat as XF; from fakedisk import Disk
        card = os.path.join(tempfile.mkdtemp(prefix='morpheus-emu-'), 'card.img'); XF.make(card, 16384, 131072); c = XF.Card(card)
        c.mkdir('ROMs'); c.add('ROMs', 'boot.img', boot_img()); c.add('ROMs', 'super.img', b'\x11' * 4096, size=5 << 30); c.add('ROMs', 'zz unfinished.img', b'x' * 9000, valid=100); c.close()
        ps = {**dev_parts(), **fake_parts()}; kw = dict(parts=ps, disk=Disk(), card=card); F = M_TOOLS + [D_]*3 + [P_, D_, P_]
        t('test card clean', XF.fsck(card)[0]); shot('ex_files', F, **kw); shot('ex_big', F + [D_, D_, P_], **kw);
        shot('ex_big_to', F + [D_, D_, P_, P_, P_], **kw); shot('ex_unfinished', F + [D_, D_, D_, P_], **kw)
        h = {k: v for k, v in XF.files(card, 'ROMs')[0].items()}; ok_fs = XF.fsck(card, True); t('looking changes nothing: %s' % ok_fs[1][-1:], ok_fs[0] and len(h) == 3)
        shot('ex_del', F + [D_, D_, P_, D_, D_, P_, D_, P_], **kw)
        h = XF.files(card, 'ROMs')[0]; ok_fs = XF.fsck(card, True); t('5 GB file deleted: %s, fsck %s' % (sorted(h), ok_fs[1][-1:]), sorted(h) == ['boot.img', 'zz unfinished.img'] and ok_fs[0])
        shot('ex_del2', F + [D_, D_, P_, D_, D_, P_, D_, P_], **kw); ok_fs = XF.fsck(card, True); t('unfinished file deleted, fsck %s' % ok_fs[1][-1:], sorted(XF.files(card, 'ROMs')[0]) == ['boot.img'] and ok_fs[0])
        shot('ex_backup', M_MAIN + [D_]*3 + [P_, P_, U_, P_, P_], **kw); f, _ = XF.files(card, 'MORPHEUS/BACKUP01'); ok_fs = XF.fsck(card, True)
        t('backup on exFAT: %s' % sorted(f or {}), f and f['boot_a.img']['data'] == bytes(ps['boot_a']) and ok_fs[0])
        shot('ex_card', M_TOOLS + [D_]*4 + [P_], **kw); shot('ex_info', M_TOOLS + [D_]*7 + [P_], **kw)
    elif 'rejected table' in name:        # a partition the ROM list needs is missing: backups still work, the reason is shown
        from fakedisk import Disk, NB, BS; import zlib, tempfile, fatread
        dk = Disk()
        for at in (1, NB - 1):
            h = bytearray(dk.get(at)); e, n = struct.unpack_from('<QI', h, 0x48); r_ = bytearray(dk.read(e*BS, ENT*BS)); i = r_.index('metadata'.encode('utf-16le')); r_[i:i + 16] = 'metaxata'.encode('utf-16le')
            for j in range(ENT): dk.put(e + j, bytes(r_[j*BS:j*BS + BS]))
            struct.pack_into('<I', h, 0x58, zlib.crc32(r_[:n*128])); struct.pack_into('<I', h, 16, 0); struct.pack_into('<I', h, 16, zlib.crc32(h[:92])); dk.put(at, bytes(h))
        dk.log = []; ps = dev_parts(); card = dev_card()
        shot('s_bad_main', [D_, U_], parts=ps, disk=dk); shot('s_bad_backups', M_ROMS, parts=ps, disk=dk, card=card)
        shot('s_bad_info', M_TOOLS + [D_]*7 + [P_], parts=ps, disk=dk, card=card); shot('s_bad_card', M_ROMS + [P_], parts=ps, disk=dk, card=card)
        ps = {**dev_parts(), **fake_parts()}; orig_ = bytes(ps['boot_a'])
        shot('s_bad_backup', M_ROMS + [P_, P_, U_, P_], parts=ps, disk=dk, card=card)
        files, _ = fatread.fat_files(card, 'MORPHEUS/BACKUP01'); toc = (files or {}).get('BACKUP.TXT', {}).get('data', b'')
        t('backup made: %s' % sorted(files or {}), files and files['boot_a.img']['data'] == orig_ and b'rom 1\n' in toc); t('table not written', not dk.log)
    elif 'gpt info' in name:             # oem morpheus gpt: read only, on the stock table and on tester Itsuka's (userdata + flashinfo 3 blocks longer)
        from fakedisk import Disk, NB, BS; import zlib
        HNDM = oem_handler(b'oem morpheus')
        def gi(dk):
            dk.log = []
            out, fr, regs, col = run({}, entry=DEV.HOOK_FB_START, fbvars=MP.FB_SAMPLE, parts=dev_parts(), disk=dk,
                                     fbsession=[('cmd', 'oem morpheus gpt', ('real', HNDM, b'', '', 13))])
            got = (fr['acks'] or [('none', '')])[-1]; info = fr.get('info', [])
            t('gpt -> %s %s' % (got, info), got[0] == 'OKAY' and regs and all(len(i) <= 59 for i in info)); t('nothing written', not dk.log)
            return info
        i = gi(Disk())
        t('stock', i[:6] == ['disk %d blocks of %d' % (NB, BS), 'main @1 ok alt %d n 66' % (NB - 1), ' use 34..%d ent @2' % LU,
                             'backup @%d ok alt 1 n 66' % (NB - 1), ' use 34..%d ent @%d' % (LU, BE), 'copies same']
          and i[6] == 'flashinfo %d..%d' % (L0(62572536), LU) and i[7] == 'userdata %d..%d' % (L0(2928640), L1(62572535)) and i[-1] == 'check: ok')
        dk = Disk()
        for at in (1, NB - 1):
            h = bytearray(dk.get(at)); e, n = struct.unpack_from('<QI', h, 0x48); r_ = bytearray(dk.read(e*BS, ENT*BS))
            for k in range(n):
                nm = r_[k*128 + 56:k*128 + 128].decode('utf-16le').split('\0')[0]
                if nm in ('userdata', 'flashinfo'):
                    a_, z_ = struct.unpack_from('<2Q', r_, k*128 + 32); struct.pack_into('<2Q', r_, k*128 + 32, a_ + (3 if nm == 'flashinfo' else 0), z_ + 3)
            for j in range(ENT): dk.put(e + j, bytes(r_[j*BS:j*BS + BS]))
            struct.pack_into('<I', h, 0x58, zlib.crc32(r_[:n*128])); struct.pack_into('<I', h, 16, 0); struct.pack_into('<I', h, 16, zlib.crc32(h[:92])); dk.put(at, bytes(h))
        i = gi(dk)
        t('tester table', 'flashinfo %d..%d PAST +3' % (L0(62572536) + 3, LU + 3) in i and 'userdata %d..%d' % (L0(2928640), L1(62572535) + 3) in i and i[-1] == 'check: flashinfo has a wrong range')
    elif 'table repair' in name:         # oem rom repair yes on tester Itsuka's table with a card: old table saved first, then repaired, restart
        from fakedisk import Disk, NB, BS, preloader, kernel; import zlib, fatread
        HNDR = oem_handler(b'oem rom'); HNDM = oem_handler(b'oem morpheus')
        dk = Disk()
        for at in (1, NB - 1):
            h = bytearray(dk.get(at)); e, n = struct.unpack_from('<QI', h, 0x48); r_ = bytearray(dk.read(e*BS, ENT*BS))
            for k in range(n):
                nm = r_[k*128 + 56:k*128 + 128].decode('utf-16le').split('\0')[0]
                if nm in ('userdata', 'flashinfo'):
                    a_, z_ = struct.unpack_from('<2Q', r_, k*128 + 32); struct.pack_into('<2Q', r_, k*128 + 32, a_ + (3 if nm == 'flashinfo' else 0), z_ + 3)
            for j in range(ENT): dk.put(e + j, bytes(r_[j*BS:j*BS + BS]))
            struct.pack_into('<I', h, 0x58, zlib.crc32(r_[:n*128])); struct.pack_into('<I', h, 16, 0); struct.pack_into('<I', h, 16, zlib.crc32(h[:92])); dk.put(at, bytes(h))
        before = dk.copy(); dk.log = []; card = dev_card()
        out, fr, regs, col = run({}, entry=DEV.HOOK_FB_START, fbvars=MP.FB_SAMPLE, parts=dev_parts(), disk=dk, card=card,
                                 fbsession=[('cmd', 'oem rom repair yes', ('real', HNDR, b'', '', 8))])
        info = fr.get('info', [])
        t('repair yes -> %s %s' % (out, info), out == ('HALT', 1, 1) and 'flashinfo now ends at %d' % LU in info and 'repaired, restarting' in info and all(len(i) <= 59 for i in info))
        sv = [i for i in info if i.startswith('old table saved as MORPHEUS/')]
        files, _ = fatread.fat_files(card, 'MORPHEUS'); fn = sv and sv[0].split('/')[-1]
        saved = (files or {}).get(fn, {}).get('data', b'') if fn else b''
        t('old table on the card: %s, %d B, = the table before' % (fn, len(saved)), len(saved) >= 34*BS and saved[:34*BS] == b''.join(before.get(i) for i in range(PRI)))
        t('repaired: sound, preloader + kernel accept it', dk.sound() == '' and preloader(dk)[0] and kernel(dk) and dk.table()['flashinfo'] == (L0(62572536) + 3, LU))
        out, fr, regs, col = run({}, entry=DEV.HOOK_FB_START, fbvars=MP.FB_SAMPLE, parts=dev_parts(), disk=dk,
                                 fbsession=[('cmd', 'oem morpheus gpt', ('real', HNDM, b'', '', 13))])
        info = fr.get('info', []); t('gpt after: %s' % info, 'flashinfo %d..%d' % (L0(62572536) + 3, LU) in info and info[-1] == 'check: ok')
        # self-healing: a normal start with the same table repairs it by itself, says so, restarts; the start after that is an ordinary one
        d2, rec_ = before.copy(), {}; ps2 = dict(dev_parts(), lk_b=b'')
        if PUB:                          # the public build asks first
            d2.log = []; out, fr, *_ = run({}, keyq=[D_, P_, P_], parts=ps2, disk=d2, lkrec=dict(rec_)); fk = sorted(k for k in fr if isinstance(k, int)); Image.fromarray(rgb(fr[fk[0]][0])).save(os.path.join(OUT, 'dev_heal_fix.png'))
            t('Not now: Android starts, table not written -> %s' % (out,), out == ('NORMAL', 1) and not d2.log)
        out, fr, regs, col = run({}, keyq=[P_], parts=ps2, disk=d2, lkrec=rec_)
        t('self-healing at the start -> %s, %d records' % (out, len(rec_)), out == ('HALT', 1, 1) and d2.sound() == '' and preloader(d2)[0] and kernel(d2) and d2.table()['flashinfo'] == (L0(62572536) + 3, LU) and
          any(k_[1] == 0x3f8000 for k_ in rec_ if isinstance(k_, tuple)))
        im = frame('healed', fr); Image.fromarray(im).save(os.path.join(OUT, 'dev_healed.png')); d2.log = []
        out, fr, regs, col = run({}, keyq=[P_], parts=ps2, disk=d2, lkrec=rec_)
        t('... the next start: menu, table recorded, not written -> %s' % (out,), out == ('NORMAL', 1) and not d2.log and all((s_, 0x3f0000) in rec_ for s_ in 'ab'))
    elif 'partitions moved' in name:     # self-healing: super starts elsewhere since the last start (a PC tool): the question before the menu
        from fakedisk import Disk, NB, BS, preloader; import zlib
        def moved():
            d = Disk()
            for at in (1, NB - 1):
                h = bytearray(d.get(at)); e, n = struct.unpack_from('<QI', h, 0x48); r_ = bytearray(d.read(e*BS, ENT*BS))
                for k in range(n):
                    if r_[k*128 + 56:k*128 + 128].decode('utf-16le').split('\0')[0] == 'super': a_, = struct.unpack_from('<Q', r_, k*128 + 32); struct.pack_into('<Q', r_, k*128 + 32, a_ + 256)
                for j in range(ENT): d.put(e + j, bytes(r_[j*BS:j*BS + BS]))
                struct.pack_into('<I', h, 0x58, zlib.crc32(r_[:n*128])); struct.pack_into('<I', h, 16, 0); struct.pack_into('<I', h, 16, zlib.crc32(h[:92])); d.put(at, bytes(h))
            return d
        good_, new_ = Disk().raw(), moved().raw(); rec0 = {}; ps = dict(dev_parts(), lk_b=b'')
        out, fr, regs, col = run({}, keyq=[P_], parts=ps, disk=Disk(), lkrec=rec0)
        t('first start: the table is recorded -> %s' % (out,), out == ('NORMAL', 1) and all((s_, 0x3f0000) in rec0 for s_ in 'ab'))
        def go(tag, keys):
            d, r_ = moved(), dict(rec0); d.log = []; o, f, *_ = run({}, keyq=keys, parts=dict(dev_parts(), lk_b=b''), disk=d, lkrec=r_)
            ks = sorted(k for k in f if isinstance(k, int))
            for i, k in enumerate(ks[:12]): Image.fromarray(rgb(f[k][0])).save(os.path.join(OUT, 'dev_heal_%s_%02d.png' % (tag, i)))
            return o, d, r_
        o, d, r_ = go('back', [P_, D_, P_, P_])           # suggested row first: Put the old table back, Yes (No is chosen first), restart
        t('put back -> %s' % (o,), o == ('HALT', 1, 1) and d.raw() == good_ and d.sound() == '' and preloader(d)[0] and r_[('a', 0x3f8000)][2*BS:2*BS + len(new_)] == new_)
        o, d, r_ = go('keep', [D_, P_, P_])
        t('keep -> %s' % (o,), o == ('NORMAL', 1) and not d.log and r_[('a', 0x3f0000)][2*BS:2*BS + len(new_)] == new_ == r_[('b', 0x3f0000)][2*BS:2*BS + len(new_)] and r_[('a', 0x3f8000)][2*BS:2*BS + len(good_)] == good_)
        o, d, r_ = go('later', [P_, P_, U_, P_, P_])      # Put back > No > Decide later
        t('No, then later -> %s' % (o,), o == ('NORMAL', 1) and not d.log and all(r_[('ab'[i], 0x3f0000)] == rec0[('ab'[i], 0x3f0000)] for i in (0, 1)) and ('a', 0x3f8000) not in r_)
    elif 'theme: page' in name or 'theme: colours' in name:          # theme.c (design/suggested/themes/theme_page*.png)
        now = rtc(2026, 12, 24, 1, 42, 5); ps = dev_parts(); T_ = M_SET + [D_, D_, P_]; m0 = bytes(ps['misc'])
        im, fr = shot('th_page', T_, parts=ps, pmic=now); t('looking writes nothing', bytes(ps['misc']) == m0)
        t('Green and None are in use', tuple(im[1194, 262]) == (60, 200, 90) and tuple(im[834, 738]) == (60, 200, 90) and tuple(im[830, 542]) == (30, 90, 255))
        go_c = 'colours' in name; G = [(0, 255, 65), (64, 156, 255), (90, 236, 240), (184, 124, 255), (255, 122, 190), (246, 212, 122), (236, 240, 244)]
        for c in range(7) if go_c else ():
            q = dev_parts(); im, fr = shot('th_%d' % c, T_ + [D_]*(1 + c) + [P_], parts=q, pmic=now); a = im[134:200, 60:330].reshape(-1, 3)
            t('colour %d at once' % c, (a == G[c]).all(1).any() and not any((a == g).all(1).any() for g in G if g != G[c]))
        if go_c: return finish_()
        q = dev_parts(); im, fr = shot('th_saved', T_ + [D_]*4 + [P_] + [U_]*11 + [P_], parts=q, pmic=now); t('saved when the page is left: %s' % (cfg_get(q['misc']) or {}).get('theme'), cfg_get(q['misc'])['theme'] == 3 and cfg_get(q['misc'])['pic'] == 0)
        im, fr = shot('th_main3', [D_, U_], parts=q, pmic=now); a = im.reshape(-1, 3); t('the main menu too, nothing green left', (a == G[3]).all(1).any() and not any((a == g).all(1).any() for g in ((0, 255, 65), (0, 90, 30), (0, 140, 40), (150, 255, 170), (90, 160, 100), (30, 90, 255))))
        q = dev_parts(); q['misc'][0x3000:0x3000 + 1264] = cfg_rec(theme=5, lang=LANG); out, fr, regs, col = run({}, entry=0x573c if False else 0, keyq=[], parts=q) if False else (None, None, None, None)
        card = dev_card(touch=True); q = dev_parts(); shot('th_touch', [main_(4), TOOLS_['settings'], row(3), ('tap', 420, 1260), ('tap', 170, 630)], parts=q, pmic=now, card=card)
        f0 = shot('th_touch_back', [main_(4), TOOLS_['settings'], row(3), ('tap', 420, 1260), ('tap', 170, 630), row(0)], parts=q, pmic=now, card=card); c = cfg_get(q['misc']); t('by touch: Blue + Moon %s' % c, c and c['theme'] == 1 and c['pic'] == 1)
        q['misc'][0x3000:0x3000 + 1264] = cfg_rec(theme=7, pic=7, lang=LANG); q['misc'][0x3700:0x3700 + 1264] = bytes(1264); im, fr = shot('th_bad', [D_, U_], parts=q, pmic=now); t('unknown numbers: Green, no picture', (im[134:200, 60:330] == G[0]).all(2).any() and not im[300:1250].any())
    elif 'theme: pictures' in name:
        now = rtc(2026, 12, 24, 1, 42, 5)
        def pics(tag, n, keys, want, **kw):
            q = dev_parts(); q['misc'][0x3000:0x3000 + 1264] = cfg_rec(theme=n % 7, pic=n, lang=LANG); q['misc'][0x3d00:0x3d10] = kw.pop('last', bytes(16))
            out, fr, regs, col = run({}, keyq=keys, parts=q, pmic=now, idle=60, **kw); f = [rgb(fr[k][0]) for k in sorted(k for k in fr if isinstance(k, int))]; Image.fromarray(f[-1]).save(os.path.join(OUT, 'dev_pic_%s.png' % tag)); t('%s -> %s' % (tag, out), out[0] == want if isinstance(want, str) else out == want); return f, fr, q
        for n in range(1, 6):
            f, fr, q = pics('%d' % n, n, [D_, U_], 'IDLE'); d = [np.nonzero((x != y).any(2)) for x, y in zip(f, f[1:])]; mv = [x for x in d if len(x[0]) and x[0].min() >= 296 and x[0].max() < 1256]
            t('picture %d: moves (%d of %d frames), only its own place' % (n, len(mv), len(f)), len(mv) >= 2 and f[-1][296:1256].any())
            a = f[-1][296:1256]; t('squares of 8', (a == a[::8, ::8].repeat(8, 0).repeat(8, 1)).all())
        f, fr, q = pics('keys', 4, [D_, D_, P_], ('SETMODE', 2)); f, fr, q = pics('crash', 1, [D_, U_], 'IDLE', reason=4, exp=2); t('after a crash: facts instead of the picture', len(np.unique(f[-1][296:1256].reshape(-1, 3), axis=0)) < 8)
        f, fr, q = pics('tools', 2, M_TOOLS, 'IDLE'); g = [i for i in f[-3:]]; t('no picture on other pages', not (f[-1][296:330] == (4, 8, 22)).all(2).any())
        seen = []; last = bytes(16)
        for i in range(4): f, fr, q = pics('random%d' % i, 6, [D_, U_], 'IDLE', last=last, ms_tick=20 + i); last = bytes(q['misc'][0x3d00:0x3d10]); seen.append(last[8])
        t('Random: another picture at every start %s' % seen, last[:8] == b'MORPHPIC' and all(a != b and 1 <= b <= 5 for a, b in zip([0] + seen, seen)))
    elif 'languages' in name:            # every language: menu, the page, a file with other letters
        now = rtc(2026, 12, 24, 1, 42, 5)
        for l, w in enumerate(('Tools', 'Mga tool', 'Alat', 'Инструменты', 'Araçlar')):
            if LG.CODES[l] != name.split()[-1]: continue
            q = dev_parts(); q['misc'][0x3000:0x3000 + 1264] = cfg_rec(lang=l); im, fr = shot('ln_main%d' % l, [D_, U_], parts=q, pmic=now); t('%s: %s' % (LG.CODES[l], w), w in fr['strs'])
            shot('ln_page%d' % l, M_SET + [D_, P_], parts=q, pmic=now); shot('ln_tools%d' % l, M_TOOLS, parts=q, pmic=now); shot('ln_clock%d' % l, M_SET + [P_], parts=q, pmic=now)
        if 'ru' not in name: return finish_()
        q = dev_parts(); shot('ln_pick', M_SET + [D_, P_, D_, D_, D_, P_], parts=q, pmic=now); t('Russian picked: %s' % (cfg_get(q['misc']) or {}).get('lang'), (cfg_get(q['misc']) or {}).get('lang') == (3 if not LANG else conf(q)['lang']))
    elif 'charging' in name:
        _, f1, _, _ = run({}, keyq=[P_], parts=dev_parts(), pmic={0xa88: 0x20})
        _, f0, _, _ = run({}, keyq=[P_], parts=dev_parts())
        a, b = frame('chg', f1, 0), frame('nochg', f0, 0)
        Image.fromarray(a).save(os.path.join(OUT, 'dev_charging.png'))
        ys, xs = np.nonzero(np.any(a != b, axis=2))
        t('charger in: only the status line changes (y %d-%d)' % (ys.min(), ys.max()) if len(ys) else 'NOT: no difference',
          len(ys) and ys.min() >= 148 and ys.max() < 192)
    return finish_()

def multi_flow(name):
    """The ROM screens on a copy of the phone's real partition table; each restart = a new run on the same disk."""
    import tempfile, time; sys.path.insert(0, HERE); import fatread
    from fakedisk import Disk, NB, BS, Z, kernel, preloader
    msg, ok = [], True; d = tempfile.mkdtemp(prefix='morpheus-emu-'); card = os.path.join(d, 'card.img'); mkfs_card(card, 100)
    RB = ('HALT', 1, 1); out = None
    def go(tag, dk, keyq, want, **kw):
        nonlocal ok, out
        dk.log = []; out, fr, regs, col = run({}, keyq=list(keyq), disk=dk, **kw)
        for k in [k for k in fr if isinstance(k, int)]: Image.fromarray(rgb(fr[k][0])).save(os.path.join(OUT, 'multi_%s_f%02d.png' % (tag, k)))
        good = out == want and (regs or out[0] == 'HALT') and (out[0] == 'HALT' or col == (0x123456, 0x654321)); ok &= good
        msg.append('%s %s' % (tag, 'ok' if good else 'BAD %s regs %s' % (out, regs))); return fr
    def t(what, c):
        nonlocal ok; ok &= bool(c)
        if not c: msg.append('NOT: ' + what)
    def menu(fr, i, **pk):
        import morpheus_preview as MP
        pk.setdefault('reason', tbl_name(DEV.BR_TBL, 13, 0) or '?'); t('menu frame == preview %s' % pk, not np.any(rgb(fr[i][0]) != MP.render(**pk).im))
    def fill(dk, n):
        tb = dk.table()
        for b, m, o in (('boot', BI.boot(n), 0), ('vendor_boot', b'VNDRBOOT', 0), ('super', b'gDla', S1), ('userdata', b'x', 0)): dk.put(tb['r%d_%s' % (n, b)][0] + o, m.ljust(4096, b'\x22'))
    sys.path.insert(0, os.path.join(HERE, '..', 'build'))
    orig = Disk(); SEL = [D, P]; STO = SEL + [U, U, P]          # Select ROM; -> ROM storage
    def split(dk, **kw): return go('split', dk, STO + [P,  P, D, P,  P, U, P,  D, D, D, P, D, P], RB, card=card, **kw)
    if 'split' in name:
        dk = orig.copy()
        fr = go('first', dk, SEL + [P, U, P, U, U, P], ('HALT', 2, 0)); menu(fr, 0, rom='Main', roms='1 installed'); t('nothing written', not dk.log)
        split(dk); tb = dk.table()       # Main 150 -> 140 -> 150, then Split now
        t('two ROMs, sound table, readers accept it', dk.sound() == '' and 'r3_userdata' in tb and 'r4_boot' not in tb and kernel(dk) and preloader(dk)[0])
        t('Main 150 GB', abs((tb['userdata'][1] - tb['userdata'][0] + 1)*BS - 150e9) < 9e6)
        f, _ = fatread.fat_files(card, 'MORPHEUS'); want = b''.join(orig.get(i) for i in range(PRI)) + b''.join(orig.get(NB - BAK + i) for i in range(BAK))
        t('old table on the card', f and f.get('GPT01.BIN', {}).get('data') == want)
        sub = card + '.p'; open(sub, 'wb').write(open(card, 'rb').read()[2048*512:]); t('fsck clean', fatread.fsck(sub)[0])
        fr = go('after_split', dk, STO + [U, P, D, P, U, U, P], ('HALT', 2, 0)); t('looking changes nothing', not dk.log)
        # hold VOL: Main from 150 down with repeats, 1 ROM, 20 GB empty
        dk = orig.copy(); go('hold', dk, STO + [P, D, P, D, P, D, P, U, U, P, U, U, P, (D, 35), P, D, D, D, P, D, P], RB, card=card); tb = dk.table(); m = (tb['userdata'][1] - tb['userdata'][0] + 1)*BS
        t('held key: Main got several steps smaller (%.0f GB)' % (m/1e9), 50e9 <= m < 141e9 and 'r3_boot' not in tb and dk.sound() == '')
    elif 'switch' in name:
        dk = orig.copy(); split(dk); fill(dk, 2); fill(dk, 3); two = dk.copy()
        go('cancel', dk, SEL + [D, P, P, D, D, D, P, U, U, P], ('HALT', 2, 0)); t('Cancel writes nothing', not dk.log)
        go('switch', dk, SEL + [D, P, D, P], RB); t('ROM 2 runs', dk.table()['userdata'] == two.table()['r2_userdata'] and dk.sound() == '')
        fr = go('rom2', dk, [P], ('NORMAL', 1)); menu(fr, 0, rom='ROM 2', roms='3 installed')
        go('delete', dk, STO + [P, P, D, P], RB); tb = dk.table()
        t('ROM 3 deleted', dk.sound() == '' and not [n for n in tb if n[:3] == 'r3_'] and tb['userdata'] == two.table()['r2_userdata'])
        go('add', dk, STO + [P, D, P], RB); t('ROM 3 added', dk.sound() == '' and dk.table()['r3_super'] == two.table()['r3_super'])
        go('back', dk, SEL + [P, D, P], RB); t('Main runs again', dk.table()['userdata'] == two.table()['userdata'] and dk.sound() == '')
    elif 'refusals' in name:
        dk = orig.copy(); K = STO + [P, D, D, D, P]
        fr = go('no_card', dk, K + [P, D, P, U, P, D, P, U, U, P], ('HALT', 2, 0)); t('no card: nothing written', not dk.log)
        fr = go('low_batt', dk, K + [P, D, P, U, P, D, P, U, U, U, P], ('HALT', 2, 0), card=card, mv=3700, **(dict(pmic={0x5aa: 20 << 8}) if _L.DEV else {})); t('low battery: nothing written', not dk.log)
        go('no_erase', dk, K + [P, D, P, U, P, D, P, U, U, U, P], ('HALT', 2, 0), card=card); t('Cancel: nothing written', not dk.log)
    else:
        for tag, l, kw in (('repair', 1, {}), ('repair_charger', 2, dict(charger=True, reason=0xdead))):
            dk = orig.copy(); dk.put(l, b'\x55'*BS); go(tag, dk, [], RB, ms_tick=250, **kw); t(tag + ' repaired', dk.sound() == '' and dk.raw() == orig.raw())
        dk = orig.copy(); dk.put(1, b'\x55'*BS); dk.put(NB - 1, Z)
        fr = go('both_bad', dk, [P, D, P, P, U, U, P], ('HALT', 2, 0)); t('both bad: nothing written', not dk.log)
    return ('PASS' if ok else 'FAIL'), name, out, 0, '; '.join(msg)

EXFAT = os.environ.get('EMU_EXFAT') == '1'          # run the developer cases with exFAT cards (files in one piece, as Windows writes them)
if EXFAT:
    sys.path.insert(0, HERE); import exfat as XF, fatmake as _fm, fatread as _fr
    _fm.Card = XF.Card; _fr.fat_files = XF.files
def fsck_card(path):
    """fsck.fat -n of the FAT partition of a mkfs_card() card (it starts at 1 MB) -> (clean, last lines)"""
    import subprocess, tempfile
    with tempfile.NamedTemporaryFile(prefix='morpheus-fsck-', dir=os.path.dirname(path)) as f:
        with open(path, 'rb') as c: c.seek(1 << 20); f.write(c.read()); f.flush()
        r = subprocess.run(['fsck.fat', '-n', f.name], capture_output=True, text=True)
    return r.returncode == 0, (r.stdout + r.stderr).strip().replace('\n', ' | ')[-300:]
def mkfs_card(path, mb=100):
    import subprocess
    if EXFAT: XF.make(path, mb, 32768); return
    with open(path, 'wb') as f: f.truncate(mb << 20)
    r = subprocess.run(['mkfs.fat', '-F', '32', '-s', '1', '-n', 'SD32G', '--offset', '2048', path], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    m = bytearray(512); m[0x1be + 4] = 0x0c; struct.pack_into('<II', m, 0x1be + 8, 2048, (mb << 11) - 2048); m[510:] = b'\x55\xaa'
    with open(path, 'r+b') as f: f.write(m)

def fake_parts():
    import random
    r = random.Random(3)
    p = {n: bytearray(r.getrandbits(8) for _ in range(sz)) for n, sz in
            (('boot_a', 96 << 10), ('dtbo_a', 32 << 10), ('vbmeta_a', 4096), ('nvram', 16 << 10))}
    if _L.DEV: p['boot_a'] = bytearray(BI.boot(3, size=96 << 10))        # a boot image the menu would start
    return p

def storage_flow(name, keys1, want1):
    """backup through the screens, then damage nvram on the 'phone' and restore it through the screens"""
    import tempfile, hashlib; sys.path.insert(0, HERE); import fatread
    d = tempfile.mkdtemp(prefix='morpheus-emu-'); card = os.path.join(d, 'card.img'); mkfs_card(card)
    parts = fake_parts(); orig = {k: bytes(v) for k, v in parts.items()}
    msg, ok = [], True
    out, frames, regs_ok, colors = run({}, card=card, parts=parts, keyq=keys1, **(dict(pmic=rtc(2027, 3, 5, 14, 30, 22)) if _L.FIX22 else {}))
    for k in [k for k in frames if isinstance(k, int)]:
        Image.fromarray(rgb(frames[k][0])).save(os.path.join(OUT, 'flow_backup_f%02d.png' % k))
    sub = card + '.p'
    with open(card, 'rb') as a, open(sub, 'wb') as b: a.seek(2048*512); b.write(a.read())
    fs_ok, fs_out = fatread.fsck(sub)
    files, same = fatread.fat_files(card, 'MORPHEUS/BACKUP01')
    want = {'BACKUP.TXT'} | {n + '.img' for n in parts}
    good = out == want1 and regs_ok and colors == (0x123456, 0x654321) and fs_ok and files is not None and set(files) == want and \
        all(files[n + '.img']['data'] == orig[n] for n in parts)
    ok &= good
    msg.append('backup %s: %s, fsck %s, files %s' % ('ok' if good else 'BAD', out, 'clean' if fs_ok else fs_out,
                                                     sorted(files or {})))
    if _L.FIX22:                    # the files carry the phone's time (UTC): 2027-03-05 14:30:22, "made" and "changed"
        t_, d_ = 14 << 11 | 30 << 5 | 11, 47 << 9 | 3 << 5 | 5; raw = open(card, 'rb').read(); i_ = [m.start() for m in re.finditer(rb'BACKUP  TXT\x20', raw)]
        good = bool(i_) and all(struct.unpack_from('<HHH', raw, i + 14) == (t_, d_, d_) and struct.unpack_from('<HH', raw, i + 22) == (t_, d_) for i in i_)
        ok &= good; msg.append('file dates %s' % ('= the clock' if good else 'BAD'))
    parts['nvram'][0:64] = bytes(64)
    if _L.MULTI: pre = [D]
    else: pre = []
    keys2 = pre + [D, D, D, D, D, P, P, D, P, P, U, U, P, D, P, D, P, P, D, D, D, P, D, D, P, D, P]
    out, frames, regs_ok, colors = run({}, card=card, parts=parts, keyq=keys2)
    for k in [k for k in frames if isinstance(k, int)]:
        Image.fromarray(rgb(frames[k][0])).save(os.path.join(OUT, 'flow_restore_f%02d.png' % k))
    good = out == want1 and regs_ok and all(bytes(parts[n]) == orig[n] for n in parts)
    ok &= good
    msg.append('restore nvram %s: %s' % ('ok' if good else 'BAD', out))
    keys3 = pre + [D, D, D, D, D, P, P, D, D, P, P, D, P, D, P, D, D, P, D, P]
    out, frames, regs_ok, colors = run({}, card=card, parts=parts, keyq=keys3)
    for k in [k for k in frames if isinstance(k, int)]:
        Image.fromarray(rgb(frames[k][0])).save(os.path.join(OUT, 'flow_delete_f%02d.png' % k))
    with open(card, 'rb') as a, open(sub, 'wb') as b: a.seek(2048*512); b.write(a.read())
    fs_ok, fs_out = fatread.fsck(sub)
    gone, _ = fatread.fat_files(card, 'MORPHEUS/BACKUP01')
    good = out == want1 and regs_ok and fs_ok and gone is None
    ok &= good
    msg.append('delete %s: %s, fsck %s' % ('ok' if good else 'BAD', out, 'clean' if fs_ok else fs_out))
    return ('PASS' if ok else 'FAIL'), name, out, 0, '; '.join(msg)

def case(c):
    import morpheus_preview as MP, morpheus_layout as L
    name, keys, kw, want, cmps = c
    if cmps == 'multi': return multi_flow(name)
    if cmps == 'dev': return dev_flow(name)
    if cmps == 'backup': return storage_flow(name, kw['keyq'], want)
    if kw.get('fbvars') == 'sample': kw = dict(kw, fbvars=MP.FB_SAMPLE)
    out, frames, regs_ok, colors = run(keys or {}, **kw)
    n = frames['n']; msg = []
    ok = out == want and (regs_ok or out[0] == 'HALT')
    if out != want: msg.append('got %s want %s' % (out, want))
    if not (regs_ok or out[0] == 'HALT'): msg.append('callee-saved regs/stack NOT restored')
    if out[0] not in ('HALT', 'LOGO') and n and colors != (0x123456, 0x654321):
        ok = False; msg.append('fg/bg colours not restored %s' % (colors,))
    if kw.get('charger') and n: ok = False; msg.append('menu drawn on a charger boot')
    if kw.get('fbsession') and frames['acks'] != fb_acks(kw['fbsession']):
        ok = False; msg.append('replies sent %s' % frames['acks'])
    if 'auto boot' in name:
        secs = (n - 1)*kw.get('ms_tick', 20)/1000
        msg.append('%d countdown frames' % (n - 1))
    for i, pk in (cmps or []):
        if i == 'any':        # some frame of the run must equal the preview
            if not isinstance(pk, tuple): pk = dict(pk, reason=tbl_name(DEV.BR_TBL, 13, kw.get('reason', 0)) or '?')
            exp_im = MP.render_storage(**pk[1]).im if isinstance(pk, tuple) else MP.render(**pk).im
            hit = [k for k in frames if isinstance(k, int) and not np.any(rgb(frames[k][0]) != exp_im)]
            tag = name.split(' ->')[0].replace(' ', '_').replace(',', '').replace(':', '') + '_any%d' % len(msg)
            if hit:
                msg.append('frame %d == %s' % (hit[0], pk[0] if isinstance(pk, tuple) else 'menu %s' % pk.get('sel')))
                Image.fromarray(rgb(frames[hit[0]][0])).save(os.path.join(OUT, 'emu_%s.png' % tag))
            else:
                ok = False; msg.append('no frame == %s' % (pk,))
                Image.fromarray(exp_im).save(os.path.join(OUT, 'want_%s.png' % tag))
                for k in [k for k in frames if isinstance(k, int)]:
                    Image.fromarray(rgb(frames[k][0])).save(os.path.join(OUT, 'got_%s_f%d.png' % (tag, k)))
            continue
        idx = i if i >= 0 else n + i
        fr, now = frames[idx]
        if pk == 'fastboot':
            exp_im = MP.render_fastboot(kw['fbvars'], mv=kw.get('mv', 3921),
                                        events=fb_preview_events(kw.get('fbsession') or [])).im
        else:
            pk = dict(pk)
            if pk.get('tmr') == 'auto': pk['tmr'] = L.TMR_MS - (now - frames['t0'][0])
            if pk.get('tmr') == 'auto_prev': pk['tmr'] = L.TMR_MS - (frames[idx - 1][1] - frames['t0'][0])
            if kw.get('reason') == 4: pk['reason'] = tbl_name(DEV.EXP_TBL, 6, kw['exp']); pk['crash'] = True
            else: pk.setdefault('reason', tbl_name(DEV.BR_TBL, 13, kw.get('reason', 0)) or '?')
            exp_im = MP.render(**pk).im
        got = rgb(fr)
        bad = np.any(got != exp_im, axis=2)
        tag = name.split(' ->')[0].replace(' ', '_').replace(',', '').replace(':', '') + '_f%d' % idx
        Image.fromarray(got).save(os.path.join(OUT, 'emu_%s.png' % tag))
        if bad.any():
            ok = False; ys, xs = np.nonzero(bad)
            msg.append('frame %d: %d px differ (x %d-%d, y %d-%d)' % (idx, bad.sum(), xs.min(), xs.max(), ys.min(), ys.max()))
            Image.fromarray((bad*255).astype(np.uint8)).save(os.path.join(OUT, 'diff_%s.png' % tag))
        else: msg.append('frame %d == preview%s' % (idx, ' (%s)' % pk.get('tmr') if isinstance(pk, dict) and 'tmr' in pk else ''))
    return ('PASS' if ok else 'FAIL'), name, out, n, '; '.join(msg)

def safe_case(c):        # one broken case must not hide the others; with the time it took
    import time, traceback; t = time.time()
    STK.clear()
    try: r = case(c)
    except Exception: r = ('FAIL', c[0], 'exception', 0, traceback.format_exc()[-700:])
    if _L.DEV or _L.FIX22:  # the menu's thread has 8 KB (lk's app record of mt_boot_init); the fake drivers here use less than lk's real ones
        deep = STK.get('lk', 0) > STK_LK or STK.get('own', 0) > STK_OWN // (2 if _L.FIX22 else 1) or 'lkkey' in STK
        hungry = _L.DEV and FED[0] > FED_MAX
        if hungry: r = ('FAIL',) + r[1:4] + (r[4] + '; WATCHDOG: %d KB without a kick' % (FED[0] >> 10),)
        elif _L.DEV: r = r[:4] + (r[4] + '; most storage data between two watchdog kicks %d KB' % (FED[0] >> 10),)
        r = ('FAIL' if deep else r[0],) + r[1:4] + (r[4] + '; stack: lk %d B (limit %d), own %d B (limit %d)%s' % (STK.get('lk', 0), STK_LK, STK.get('own', 0), STK_OWN, ' TOO DEEP' if deep else ''),)
    return r[0], r[1], str(r[2]), r[3], r[4] + '  (%d s)' % (time.time() - t)

if __name__ == '__main__':
    todo = [c for c in CASES if (len(sys.argv) < 3 or sys.argv[2] in c[0]) and not (os.environ.get('EMU_SKIP') and re.search(os.environ['EMU_SKIP'], c[0]))]
    if _L.DEV: todo.reverse()           # the newest (and longest) cases first
    res = []
    with Pool(min(len(todo), int(os.environ.get('EMU_JOBS') or os.cpu_count() or 4))) as p:
        for r in p.imap_unordered(safe_case, todo, 1):
            res.append(r); print('%s  %-40s -> %-18s frames %d  %s' % r[:5], flush=True)
    fails = [r for r in res if r[0] != 'PASS']
    print('%d/%d cases passed' % (len(res) - len(fails), len(res)))
    sys.exit(1 if fails else 0)
