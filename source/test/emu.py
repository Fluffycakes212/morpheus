# Full emulator of the boot menu (Morpheus) on the real image bytes: runs the hook at 0xa6c8 with lk's
# video/keys/battery/boot-reason routines faked, checks where each key sequence ends up, and compares the
# drawn frames pixel for pixel with design/morpheus_preview.py. PNGs go to test/out/.
# Usage: test/emu.py <image> [case-substring]  (cases run in parallel; slow: the framebuffer is filled pixel by pixel)
import tempfile as _tf, atexit as _ae, shutil as _su, os as _os
_tf.tempdir = _tf.mkdtemp(prefix='morpheus-run-')     # every temporary file of this run; removed at exit (KEEP=1 keeps it)
if not _os.environ.get('KEEP'): _ae.register(_su.rmtree, _tf.tempdir, True)
import sys, struct, os, re
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, 'out'); os.makedirs(OUT, exist_ok=True)
sys.path.insert(0, HERE); sys.path.insert(0, os.path.join(HERE, '..', 'design'))
sys.path.insert(0, os.path.join(HERE, '..', 'build'))
import device as DEV                                  # build/devices/<MORPHEUS_DEVICE>/device.py
import numpy as np
from unicorn import *
from unicorn.arm64_const import *
from PIL import Image
from multiprocessing import Pool
IMG = sys.argv[1]
img = open(IMG, 'rb').read(); lk = img[DEV.LK_OFF:DEV.LK_OFF + DEV.LK_SIZE]
W, H, BPP = DEV.SCREEN_W, DEV.SCREEN_H, 4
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

def run(keys, reason=0, exp=None, mv=3921, charger=False, suffix=b'_a', entry=DEV.HOOK_MENU, fbvars=None, display=True,
        ms_tick=20, fbsession=None, card=None, keyq=None, parts=None, serial='0123456789ABCDEF',
        disk=None):
    """card: None = slot empty, else {sector: bytes} (a FAT32 card from fat32_card()).
    keyq: key list instead of `keys` (each key held for 3 polls, then 6 idle polls): the SD code's udelays would
    move a tick-based schedule."""
    import ctypes
    mu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    lkmem = ctypes.create_string_buffer(0x200000)
    mu.mem_map_ptr(0, 0x200000, UC_PROT_ALL, lkmem); mu.mem_write(0, lk)
    mu.mem_map_ptr(VA, 0x200000, UC_PROT_ALL, lkmem)   # the same memory at lk's real address (storage code calls it there)
    for a in IO_PAGES: mu.mem_map(0xffff000000000000 | a, 0x1000)
    mu.mem_map(HEAP, 0x4000000)
    if card is not None: mu.mem_write(0xffff000010005200, struct.pack('<I', 1 << 7))   # card detect GPIO 7
    cardf = None
    if isinstance(card, str):               # a card image file (mkfs.fat): read + write
        import mmap
        fh = open(card, 'r+b'); cardf = mmap.mmap(fh.fileno(), 0)
    parts = parts or {}
    if disk is None and _L.MULTI:
        from fakedisk import Disk; disk = Disk()
    DEVS = 0xffff00005f000000
    mu.mem_map(DEVS, 0x10000)
    mu.mem_map((0xd1d1000 + 0x4000000 - 0x40) & ~0xfff, 0x1000)   # v20: vb_start clears the trailer at the end of the (fake) download buffer
    pnames = {}; DISKH = DEVS + 0xf000
    if disk is not None:
        from fakedisk import NB, BS
        mu.mem_write(DISKH + 0x20, struct.pack('<QQ', NB*BS, BS)); mu.mem_write(DISKH + 0x38, struct.pack('<I', NB))
    for i, (n, d) in enumerate(parts.items()):
        h = DEVS + 0x100*(i + 1); pnames[h] = n; mu.mem_write(h + 0x20, struct.pack('<Q', len(d)))
    mu.mem_map(FB, (W*H*BPP + 0xfff) & ~0xfff); mu.mem_map(STACK - 0x100000, 0x100000)
    mu.mem_write(CTX + 0xc, struct.pack('<IIII', 5, BPP, W, H))
    mu.mem_write(DEV.VIDEO_CTX, struct.pack('<Q', CTX if display else 0)); mu.mem_write(DEV.VIDEO_FB, struct.pack('<Q', FB))
    if fbvars is not None:                        # lk's fastboot variable list: node {next, name, value}
        head, a = 0, 0x1ca000
        for n, v in fbvars.items():
            mu.mem_write(a + 0x40, n.encode() + b'\0'); mu.mem_write(a + 0x80, v.encode() + b'\0')
            mu.mem_write(a, struct.pack('<QQQ', head, a + 0x40, a + 0x80)); head = a; a += 0x100
        mu.mem_write(DEV.FB_VARLIST, struct.pack('<Q', head))
    mu.mem_write(DEV.VIDEO_FG, struct.pack('<II', 0x123456, 0x654321))      # fg, bg: must be restored
    mu.mem_write(STR, suffix + b'\0')
    st = dict(tick=0, frames={}, nframes=0, out=None, clock=[], acks=[], heap=HEAP, pmic={}, devs=[], mapped=False,
              q=list(keyq or []), hold=0, gap=4, sdlog=[])   # gap: the menu's first wait_release polls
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
        buf, n, fmt = R(UC_ARM64_REG_X0), R(UC_ARM64_REG_X1), cstr(R(UC_ARM64_REG_X2)).decode()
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
                t = cstr(v).decode(); m = re.search(r'\.(\d+)', spec); out += t[:int(m.group(1))] if m else t
            elif c == 'p': out += '0x%x' % v
            elif c in 'xX': out += (('%#' if '#' in spec else '%') + c) % (v & 0xffffffff)
            else:
                m = re.search(r'0(\d+)', spec); out += ('%0' + m.group(1) + 'd' if m else '%d') % (v & 0xffffffff)
            i = j + 1
        mu.mem_write(buf, out.encode()[:n-1] + b'\0'); ret(len(out))
    def setcolor():
        r, g, b = R(UC_ARM64_REG_X0) & 255, R(UC_ARM64_REG_X1) & 255, R(UC_ARM64_REG_X2) & 255
        mu.mem_write(DEV.VIDEO_FG, struct.pack('<I', (r << 16) | (g << 8) | b)); ret(0)   # BGRA bytes in fb
    def detect():
        k = R(UC_ARM64_REG_X0) & 0xffffffff
        if keyq is None: ret(1 if keys.get(st['tick']) == k else 0); return
        if st['gap']: st['gap'] -= 1; ret(0); return
        key, need = st['q'][0] if st['q'] and isinstance(st['q'][0], tuple) else (st['q'][0] if st['q'] else None, 3)
        if key == k:
            st['hold'] += 1
            if st['hold'] >= need: st['q'].pop(0); st['hold'] = 0; st['gap'] = 6
            ret(1); return
        if not st['q']:                 # no keys left and nothing happens: the key list of the case is wrong
            st['idle'] = st.get('idle', 0) + 1
            if st['idle'] > 3000: stop('IDLE'); return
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
    def malloc():
        a = st['heap']; st['heap'] += (X(0) + 15) & ~15; ret(a)
    def stage1():
        mu.mem_write(X(1) + 8, struct.pack('<II', len(cardf) // 512 if cardf else SDBLK, 512))
        mu.mem_write(X(1) + 0x1c, struct.pack('<I', 0xaaaa)); ret(0)
    def bio_register(): st['devs'].append(cstr(X(0)).decode()); ret(0x5100)
    def bio_open():
        if disk is not None and cstr(X(0)) == b'bootdevice': ret(DISKH); return
        ret(0x5100 if cstr(X(0)).decode() in st['devs'] else 0)
    def bio_open_label():
        n = cstr(X(0))
        if n == b'lk' + suffix: ret(0x5000); return
        ret(next((h for h, nm in pnames.items() if nm == n.decode()), 0))
    def bio_read():
        dev, buf, off, n = X(0), X(1), X(2), X(3)
        if dev == 0x5000: data = img[off:off + n].ljust(n, b'\0')
        elif dev == DISKH: data = disk.read(off, n)
        elif dev in pnames: data = bytes(parts[pnames[dev]][off:off + n])
        elif cardf is not None: data = cardf[off:off + n]
        else:
            data = bytearray(n)
            for sec, b in (card or {}).items():
                o = sec*512 - off
                if -512 < o < n: data[max(o, 0):o + 512] = b[max(-o, 0):n - o]
            data = bytes(data)
        mu.mem_write(buf, data); st['sdlog'].append((dev, off, n)); ret(n)
        if os.environ.get('EMU_SDLOG'): print('bio_read', hex(dev), hex(off), n, data[:16].hex())
    def bio_write():
        dev, buf, off, n = X(0), X(1), X(2), X(3)
        data = bytes(mu.mem_read(buf, n))
        if dev == DISKH: disk.write(off, data)
        elif dev in pnames: parts[pnames[dev]][off:off + n] = data
        elif cardf is not None: cardf[off:off + n] = data
        else: ret(-1); return
        ret(n)
    def serialno(): mu.mem_write(STR + 0x100, serial.encode() + b'\0'); ret(STR + 0x100)
    def vmm():
        va = struct.unpack('<Q', mu.mem_read(X(3), 8))[0]
        if st['mapped']: ret(-5); return
        mu.mem_map(va, X(2)); mu.mem_write(va, bytes(mu.mem_read(X(5) | 0xffff000000000000, X(2)))); st['mapped'] = True; ret(0)
    def mmc_cmd():
        op, arg = struct.unpack('<II', mu.mem_read(X(1), 8)); st['sdlog'].append(('cmd', op, arg))
        if op == 10: mu.mem_write(X(1) + 12, struct.pack('<4I', *CID))
        ret(0)
    def udelay(): st['tick'] += 1; ret(0)
    def curtime(): v = 5000 + st['tick']*ms_tick; st['clock'].append(v); ret(v)
    def update():
        n = st['nframes']; st['nframes'] += 1
        fr = bytes(mu.mem_read(FB, W*H*BPP))
        if keyq is not None: import zlib; fr = zlib.compress(fr, 1)     # long storage runs: many frames
        st['frames'][n] = (fr, st['clock'][-1] if st['clock'] else None)
        if keyq is None:
            for k in [k for k in st['frames'] if KEEP_FIRST <= k < n - 2]: del st['frames'][k]
        ret(0)
    def ack():
        st['acks'].append((cstr(R(UC_ARM64_REG_X0)).decode(), cstr(R(UC_ARM64_REG_X1)).decode()))
        mu.mem_write(DEV.FB_STATE, struct.pack('<I', 2)); ret(0)
    def wdt_status():
        mu.mem_write(R(UC_ARM64_REG_X0), struct.pack('<I', 0)); ret(exp is not None)
    def exp_type():
        mu.mem_write(R(UC_ARM64_REG_X0), struct.pack('<I', exp or 0)); ret(exp is not None)
    def stop(*what):
        st['out'] = what; st['colors'] = struct.unpack('<II', mu.mem_read(DEV.VIDEO_FG, 8)); mu.emu_stop()
    stubs = {DEV.CHG_CHECK: lambda: ret(1 if charger else 0), DEV.V_INIT: lambda: ret(0), DEV.SETCOLOR: setcolor,
             DEV.WDT_KICK: lambda: ret(0), DEV.DETECT_KEY: detect, DEV.UDELAY: udelay, DEV.DISP_UPDATE: update,
             DEV.GET_SUFFIX: lambda: ret(STR), DEV.GET_VBAT: lambda: ret(mv), DEV.BOOT_REASON: lambda: ret(reason),
             DEV.WDT_STATUS: wdt_status, DEV.EXP_TYPE: exp_type, DEV.SNPRINTF: snprintf, DEV.CURTIME: curtime,
             DEV.PRINTF: lambda: ret(0), DEV.FB_ACK: ack,
             DEV.STRLEN: lambda: ret(len(cstr(R(UC_ARM64_REG_X0)))),
             DEV.STRCMP: lambda: ret(0 if cstr(R(UC_ARM64_REG_X0)) == cstr(R(UC_ARM64_REG_X1)) else 1),
             DEV.FB_LOGO: lambda: stop('LOGO'),
             (DEV.HOOK_FB_LOGO + 4): lambda: stop('FB_ENTRY_DONE'),
             DEV.FB_START: lambda: stop('FB_START', R(UC_ARM64_REG_X0), R(UC_ARM64_REG_X1) & 0xffffffff),
             DEV.HALT: lambda: stop('HALT', R(UC_ARM64_REG_X0) & 0xff, R(UC_ARM64_REG_X1) & 0xff),
             DEV.RET_SETMODE: lambda: stop('SETMODE', R(UC_ARM64_REG_X8) & 0xff),
             (DEV.HOOK_MENU + 4): lambda: stop('NORMAL', R(UC_ARM64_REG_X0) & 0xffffffff)}
    stubs.update({DEV.PWRAP: pwrap, DEV.MALLOC: malloc, DEV.FREE: lambda: ret(0), DEV.MUTEX_INIT: lambda: ret(0),
                  DEV.MSDC_INIT: lambda: ret(0), DEV.MMC_INIT_STAGE1: stage1, DEV.MMC_INIT_STAGE2_CORE: lambda: ret(0), DEV.MMC_BIO_REGISTER: bio_register,
                  DEV.BIO_OPEN: bio_open, DEV.BIO_OPEN_LABEL: bio_open_label, DEV.BIO_CLOSE: lambda: ret(0), DEV.BIO_READ: bio_read,
                  DEV.VMM_ALLOC_PHYSICAL: vmm, DEV.MMC_CMD: mmc_cmd, DEV.BIO_WRITE: bio_write, DEV.GET_SERIAL: serialno})
    for a, f in stubs.items():
        for base in (0, VA):
            mu.hook_add(UC_HOOK_CODE, lambda mu, addr, size, u, f=f: f(), begin=base + a, end=base + a)
    mu.reg_write(UC_ARM64_REG_SP, STACK - 0x1000); mu.reg_write(UC_ARM64_REG_X20, STACK - 0x80000)
    for n in range(19, 29): mu.reg_write(getattr(arm64_const, 'UC_ARM64_REG_X%d' % n), 0x1100 + n)
    mu.reg_write(UC_ARM64_REG_X29, 0x2929)
    mu.reg_write(UC_ARM64_REG_X0, 0xd1d1000); mu.reg_write(UC_ARM64_REG_X1, 0x4000000)
    mu.emu_start(VA + entry, 0, count=600_000_000)   # at the real address (the loader compares absolute addresses)
    if st['out'] is None: st['out'] = ('TIMEOUT', st['tick'])
    if cardf is not None: cardf.flush(); cardf.close(); fh.close()
    def regs_saved():
        return all(R(getattr(arm64_const, 'UC_ARM64_REG_X%d' % n)) == 0x1100 + n for n in range(19, 29)) \
            and R(UC_ARM64_REG_SP) == STACK - 0x1000 and R(UC_ARM64_REG_X29) == 0x2929
    regs_ok = regs_saved()
    if fbsession:                                  # drive lk's fastboot command loop through the hook sites
        import keystone
        ks = keystone.Ks(keystone.KS_ARCH_ARM64, keystone.KS_MODE_LITTLE_ENDIAN)
        mu.mem_write(HSTR, b'\0')
        def movx(r, v): return f"movz {r}, #{v & 0xffff}\nmovk {r}, #{v >> 16 & 0xffff}, lsl #16\n"
        for i, ev in enumerate(fbsession):
            mu.mem_write(DEV.FB_STATE, struct.pack('<I', 1))
            mu.reg_write(UC_ARM64_REG_SP, STACK - 0x1000); mu.reg_write(UC_ARM64_REG_X29, 0x2929)
            for n in range(21, 29): mu.reg_write(getattr(arm64_const, 'UC_ARM64_REG_X%d' % n), 0x1100 + n)
            mu.reg_write(UC_ARM64_REG_X19, 0x1100 + 19)
            text = ev[1].encode() + b'\0'
            mu.mem_write(CMDBUF, text)
            if ev[0] == 'unk':
                mu.reg_write(UC_ARM64_REG_X20, 0x1100 + 20)
                mu.reg_write(UC_ARM64_REG_X0, HSTR); mu.reg_write(UC_ARM64_REG_X1, CMDBUF)
                mu.emu_start(DEV.H_UNK, DEV.H_UNK + 4, count=200_000_000)
            else:
                res = ev[2]; h = HND + 0x100*i; rs = HSTR + 0x100*(i + 1)
                if isinstance(res, tuple) and res[0] == 'real':      # lk's own handler on a data buffer
                    mu.mem_write(0x1d8000, res[2])
                    mu.reg_write(UC_ARM64_REG_X20, CMDBUF); mu.reg_write(UC_ARM64_REG_X8, res[1])
                    mu.reg_write(UC_ARM64_REG_X0, CMDBUF + len(ev[1])); mu.reg_write(UC_ARM64_REG_X1, 0x1d8000)
                    mu.reg_write(UC_ARM64_REG_X2, len(res[2]))
                    mu.emu_start(DEV.H_CMD, DEV.H_CMD + 4, count=200_000_000)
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
            x20 = R(UC_ARM64_REG_X20)
            mu.reg_write(UC_ARM64_REG_X20, 0x1100 + 20)
            if not regs_saved() or x20 != (0x1100 + 20 if ev[0] == 'unk' else CMDBUF): regs_ok = False
        st['colors'] = struct.unpack('<II', mu.mem_read(DEV.VIDEO_FG, 8))
    st['frames']['n'] = st['nframes']; st['frames']['acks'] = st['acks']; st['frames']['t0'] = st['clock'][:1]
    return st['out'], st['frames'], regs_ok, st.get('colors')

def rgb(fr):
    if len(fr) != W*H*BPP: import zlib; fr = zlib.decompress(fr)
    return _rgb(fr)
def _rgb(fr): return np.frombuffer(fr, np.uint8).reshape(H, W, 4)[:, :, [2, 1, 0]]

U, D, P = 0, 1, 2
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
    return [('OKAY', '') if e[2] == 'ok' else ('FAIL', e[2][3] if e[2][0] == 'real' else e[2][1])
            for e in evs if e[0] == 'cmd' and e[2] != 'none']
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
        for b, m, o in (('boot', b'ANDROID!', 0), ('vendor_boot', b'VNDRBOOT', 0), ('super', b'gDla', 1), ('userdata', b'x', 0)): dk.put(tb['r%d_%s' % (n, b)][0] + o, m.ljust(BS, b'\x22'))
    sys.path.insert(0, os.path.join(HERE, '..', 'build'))
    orig = Disk(); SEL = [D, P]; STO = SEL + [U, U, P]          # Select ROM; -> ROM storage
    def split(dk, **kw): return go('split', dk, STO + [P,  P, D, P,  P, U, P,  D, D, D, P, D, P], RB, card=card, **kw)
    if 'split' in name:
        dk = orig.copy()
        fr = go('first', dk, SEL + [P, U, P, U, U, P], ('HALT', 2, 0)); menu(fr, 0, rom='Main', roms='1 installed'); t('nothing written', not dk.log)
        split(dk); tb = dk.table()       # Main 150 -> 140 -> 150, then Split now
        t('two ROMs, sound table, readers accept it', dk.sound() == '' and 'r3_userdata' in tb and 'r4_boot' not in tb and kernel(dk) and preloader(dk)[0])
        t('Main 150 GB', abs((tb['userdata'][1] - tb['userdata'][0] + 1)*BS - 150e9) < 9e6)
        f, _ = fatread.fat_files(card, 'MORPHEUS'); want = b''.join(orig.get(i) for i in range(34)) + b''.join(orig.get(NB - 9 + i) for i in range(9))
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
        fr = go('low_batt', dk, K + [P, D, P, U, P, D, P, U, U, U, P], ('HALT', 2, 0), card=card, mv=3700); t('low battery: nothing written', not dk.log)
        go('no_erase', dk, K + [P, D, P, U, P, D, P, U, U, U, P], ('HALT', 2, 0), card=card); t('Cancel: nothing written', not dk.log)
    else:
        for tag, l, kw in (('repair', 1, {}), ('repair_charger', 2, dict(charger=True, reason=0xdead))):
            dk = orig.copy(); dk.put(l, b'\x55'*BS); go(tag, dk, [], RB, ms_tick=250, **kw); t(tag + ' repaired', dk.sound() == '' and dk.raw() == orig.raw())
        dk = orig.copy(); dk.put(1, b'\x55'*BS); dk.put(NB - 1, Z)
        fr = go('both_bad', dk, [P, D, P, P, U, U, P], ('HALT', 2, 0)); t('both bad: nothing written', not dk.log)
    return ('PASS' if ok else 'FAIL'), name, out, 0, '; '.join(msg)

def mkfs_card(path, mb=100):
    import subprocess
    with open(path, 'wb') as f: f.truncate(mb << 20)
    r = subprocess.run(['mkfs.fat', '-F', '32', '-s', '1', '-n', 'SD32G', '--offset', '2048', path], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    m = bytearray(512); m[0x1be + 4] = 0x0c; struct.pack_into('<II', m, 0x1be + 8, 2048, (mb << 11) - 2048); m[510:] = b'\x55\xaa'
    with open(path, 'r+b') as f: f.write(m)

def fake_parts():
    import random
    r = random.Random(3)
    return {n: bytearray(r.getrandbits(8) for _ in range(sz)) for n, sz in
            (('boot_a', 96 << 10), ('dtbo_a', 32 << 10), ('vbmeta_a', 4096), ('nvram', 16 << 10))}

def storage_flow(name, keys1, want1):
    """backup through the screens, then damage nvram on the 'phone' and restore it through the screens"""
    import tempfile, hashlib; sys.path.insert(0, HERE); import fatread
    d = tempfile.mkdtemp(prefix='morpheus-emu-'); card = os.path.join(d, 'card.img'); mkfs_card(card)
    parts = fake_parts(); orig = {k: bytes(v) for k, v in parts.items()}
    msg, ok = [], True
    out, frames, regs_ok, colors = run({}, card=card, parts=parts, keyq=keys1)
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

if __name__ == '__main__':
    todo = [c for c in CASES if len(sys.argv) < 3 or sys.argv[2] in c[0]]
    with Pool(min(len(todo), os.cpu_count() or 4)) as p:
        res = p.map(case, todo)
    for r in res: print('%s  %-40s -> %-18s frames %d  %s' % (r[0], r[1], r[2], r[3], r[4]))
    fails = [r for r in res if r[0] != 'PASS']
    print('%d/%d cases passed' % (len(res) - len(fails), len(res)))
    sys.exit(1 if fails else 0)
