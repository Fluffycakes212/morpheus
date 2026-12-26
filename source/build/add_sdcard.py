#!/usr/bin/env python3
# v18-font8: microSD card support (docs/SD_BACKUP_CHECKLIST.md step 2). No visible change on the phone screen.
# C code (build/sd/*.c) is compiled with the kernel's clang, each function placed into a free piece of lk text
# (first fit, biggest first), constants/strings into the rodata padding, then linked at lk's real addresses.
# Two of the OEM-table slots freed in v17 get the new commands (flags unchanged, 1 = like fetch/boot):
#   "oem p2u" slot           -> "oem sdinit"  (cmd_sdinit)
#   "oem dump_pllk_log" slot -> "oem sdoff"   (cmd_sdoff)
# Usage: add_sdcard.py <v17-font8> <out>                      -> v18-font8 (fastboot only)
#        add_sdcard.py <v17s-font8> <out> <v15s-font8.syms.json> -> v19-font8: + "External storage" in the boot
#        manager (the storage chain: build_morpheus with MORPHEUS_STORAGE=1 leaves two `nop` hook sites in the menu)
import tempfile as _tf, atexit as _ae, shutil as _su, os as _os
_tf.tempdir = _tf.mkdtemp(prefix='morpheus-run-')     # every temporary file of this run; removed at exit (KEEP=1 keeps it)
if not _os.environ.get('KEEP'): _ae.register(_su.rmtree, _tf.tempdir, True)
import sys, os, hashlib, struct, subprocess, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
import json
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import device as D
SRC, DST = sys.argv[1], sys.argv[2]
MSYMS = json.load(open(sys.argv[3])) if len(sys.argv) > 3 else None
OK_SRC = D.IN_SDCARD
OK_SRC_STORAGE = D.IN_SDCARD_STORAGE
# Android clang (r416183b was used for every published build): MORPHEUS_CLANG or CLANG_DIR = its bin/ directory.
CLANG = (os.environ.get('MORPHEUS_CLANG') or os.environ.get('CLANG_DIR')
         or os.path.expanduser('~/kernel/clang-r416183b/bin'))
LK_OFF, LK_SIZE = D.LK_OFF, D.LK_SIZE
VA = D.VA
lk = lambda a: LK_OFF + a

# free code pieces in v17-font8 (lk offsets, end exclusive), see docs/LK_INTERNALS.md "Free space"
CODE = [tuple(p) for p in D.SD_CODE]   # free code pieces (end exclusive), first fit
RODATA = D.SD_RODATA                  # zero padding at the end of rodata: read-only data only
RO_LIST = [tuple(r) for r in RODATA] if not isinstance(RODATA[0], int) else [tuple(RODATA)]   # small lks: several ranges
RODATA = RO_LIST[0]
LK_SYMS = dict(D.LK_SYMS)                   # lk functions/objects the C code links against (build/sd/lk.h)
OEM_TABLE = D.OEM_TABLE
COMMANDS = {"oem p2u": ("oem sd", "cmd_sd")}   # "oem dump_pllk_log" stays the v17 "command removed" stub
# storage code (build/sd/ovl): linked at OVL_VA (+ 64 B header), stored at OVL_OFF of the image / lk partition
OVL_OFF, OVL_VA, OVL_MAX = D.OVL_OFF, D.OVL_VA, D.OVL_MAX
if os.environ.get('MORPHEUS_DEV') == '1': OVL_MAX = 0xef000   # dev + public 2.2: 956 KB (was 512 until 2026-12-23). Room ends at gpt.c's table copy +0x3f0000; RAM page at OVL_VA + 1 MB
OVL_SOURCES = ['ovl.c', 'sdhw.c', 'sha256.c', 'card.c', 'fat.c', 'backup.c']
SOURCES = ['sd.c']
CFLAGS = ['-target', 'aarch64-none-elf', '-Os', '-ffreestanding', '-fno-builtin', '-nostdlib',
          '-mgeneral-regs-only', '-ffixed-x28',   # x28 = the menu's state block (Morpheus drawing code)
           '-fno-stack-protector', '-fno-pic', '-fno-asynchronous-unwind-tables',
          '-fno-unwind-tables', '-ffunction-sections', '-fdata-sections', '-mcmodel=small', '-Wall', '-Werror',
          '-I', D.DIR, '-DOVL_OFF=%#xu' % D.OVL_OFF, '-DOVL_VA=%#xUL' % D.OVL_VA, '-DOVL_MAX=%#xu' % OVL_MAX]
if os.environ.get('MORPHEUS_TOUCH') == '1':   # touch research build (X6833B): oem sd touch [rst]
    OVL_SOURCES = OVL_SOURCES + ['touch.c']; CFLAGS = CFLAGS + ['-DMORPHEUS_TOUCH']
if not getattr(D, 'SD_ON', None):     # a wrong pin or voltage can damage the phone or the card: off until someone checked board.h
    CFLAGS += ['-DSD_OFF=1']; print('SD card support is OFF: device.py has no SD_ON (docs/PORTING.md "SD card")', file=sys.stderr)
if hasattr(D, 'STORAGE_BLOCK'): CFLAGS += ['-DLBA=%du' % D.STORAGE_BLOCK]
if getattr(D, 'STORAGE_BLOCK', 4096) == 512: CFLAGS += ['-DMORPHEUS_EMMC']
if getattr(D, 'SCALE_UI', False): CFLAGS += ['-DPANEL_W=%d' % D.SCREEN_W, '-DPANEL_H=%d' % D.SCREEN_H]      # drawn at 1080 x 2460, scaled (ovl/anim.c)
elif (D.SCREEN_W, D.SCREEN_H) != (1080, 2460): CFLAGS += ['-DSCR_W=%d' % D.SCREEN_W, '-DSCR_H=%d' % D.SCREEN_H]
if hasattr(D, 'BL_HDR'): CFLAGS += ['-DBL_HDR=%#x' % D.BL_HDR, '-DBL_BUF=%#x' % D.BL_BUF]
if D.NAME != 'x6833b': CFLAGS += ['-DTOUCH_PORT']      # touch.c: other phones
if hasattr(D, 'FOOT_Y') and not getattr(D, 'SCALE_UI', False): CFLAGS += ['-DFOOT_Y=%d' % D.FOOT_Y, '-DFOOT_RULE_Y=%d' % D.FOOT_RULE_Y]

def run(*a):
    r = subprocess.run(a, capture_output=True, text=True)
    if r.returncode: sys.exit(' '.join(a) + '\n' + r.stdout + r.stderr)
    return r.stdout

def sections(elf):
    """ELF64 section headers -> list of (name, type, flags, addr, offset, size, align)"""
    b = open(elf, 'rb').read()
    shoff, = struct.unpack_from('<Q', b, 0x28); shentsize, shnum, shstrndx = struct.unpack_from('<HHH', b, 0x3a)
    sh = [struct.unpack_from('<IIQQQQIIQQ', b, shoff + i*shentsize) for i in range(shnum)]
    strtab = sh[shstrndx][4]
    nm = lambda o: b[strtab+o:b.index(b'\0', strtab+o)].decode()
    return b, [(nm(s[0]), s[1], s[2], s[3], s[4], s[5], s[8]) for s in sh]

def symbols(elf):
    out = run(os.path.join(CLANG, 'llvm-nm'), elf)
    return {p[2]: int(p[0], 16) for p in (l.split() for l in out.splitlines()) if len(p) == 3}

src = open(SRC, 'rb').read()
h = hashlib.sha256(src).hexdigest()
if MSYMS:
    assert h[:8] in OK_SRC_STORAGE, "source is not v17s-font8 (%s)" % h[:8]
    OK_SRC = OK_SRC_STORAGE
    # cave2: the storage menu's data runs further and chunk E sits at 0x2300: the free piece is between them
    d_end = max(i for i in range(D.FONT10, D.MORPHEUS_E[0]) if src[LK_OFF + i]) + 2
    CODE[0] = ((d_end + 15) & ~15, D.MORPHEUS_E[0])
    CFLAGS = CFLAGS + ['-DMORPHEUS_MENU']
    OVL_SOURCES = OVL_SOURCES + ['storage.c']
    if MSYMS.get('multi'):   # multi-boot (v21+): rom.c includes storage.c; `oem rom` takes a second removed command's slot
        sys.path.insert(0, HERE); os.environ.update(MORPHEUS_STORAGE='1', MORPHEUS_MULTI='1')
        import morpheus_layout as ML
        CFLAGS = CFLAGS + ['-DMORPHEUS_MULTI', '-DMENU_N=%d' % len(ML.ITEMS)]
        OVL_SOURCES = OVL_SOURCES[:-1] + ['gpt.c', 'rom.c']
        COMMANDS = dict(COMMANDS, **{"oem printk-ratelimit": ("oem rom", "cmd_rom")})
        if ML.REL:      # 2.1 and up: oem morpheus version, more oem rom commands
            CFLAGS = CFLAGS + ['-DMORPHEUS_REL="%s"' % ML.REL]
            COMMANDS["oem cdms"] = ("oem morpheus", "cmd_morpheus")
            if ML.FIX22 and not MSYMS.get('dev'): CFLAGS = CFLAGS + ['-DMORPHEUS_QKEY']      # 2.2: keys without lk's log line
        if MSYMS.get('dev'):   # developer build (build_dev.sh): item numbers, title shift, battery text position
            CFLAGS = CFLAGS + ['-DMORPHEUS_DEV', '-DDEV_DY=%d' % MSYMS['dy'], '-DI_OFF=%d' % MSYMS['i_off'],
                               '-DI_SLOTB=%d' % MSYMS['i_slotb'], '-DI_DEVT=%d' % MSYMS['i_devt'],
                               '-DI_RESTB=%d' % MSYMS['i_restb'], '-DBTXT_X=%d' % ML.BTXT_X, '-DBTXT_Y=%d' % ML.BTXT_Y,
                               '-DMODEL_CHIP="%s"' % ML.MODEL_CHIP, '-DMODEL_NAME="%s"' % D.MODEL.split(' (')[0], '-DMODEL_SOC="%s"' % D.SOC, '-DNOBLOW_FILE=%#x' % (D.NOBLOW_SITE + 0x200),
                               '-DDL_SIZE=%#x' % D.FB_DL_SIZE, '-DDL_BASE=%#x' % D.FB_DL_BASE, '-DDL_MAX=%#x' % D.FB_DL_MAX, '-DFB_VARS=%#x' % D.FB_VARLIST]
            if ML.PUB: CFLAGS = CFLAGS + ['-DMORPHEUS_PUB']      # 2.2: see ovl/ui.h
            OVL_SOURCES = OVL_SOURCES + ['dec.c']        # ROM zips: inflate, xz, bzip2, zstd (the kernel's code, build/sd/dec/)
            CFLAGS = CFLAGS + ['-I', os.path.join(HERE, 'sd', 'dec', 'inc')]
        CODE = [(s, min(e, D.VB_CODE[0])) if s < D.VB_CODE[0] < e else (s, e) for s, e in CODE]   # v20's code piece
        if getattr(D, 'VB_NAMES', None) and CODE[0][0] < D.VB_NAMES[0] < CODE[0][1]:          # v20 names in cave2 (x678b)
            CODE[0] = (CODE[0][0], D.VB_NAMES[0])
else:
    assert h[:8] in OK_SRC, "source is not v17-font8 (%s)" % h[:8]
img = bytearray(src)
L = src[LK_OFF:LK_OFF + LK_SIZE]
if MSYMS and MSYMS.get('dev'):   # the dev menu is a little longer: pieces start after its last used byte
    CODE = [((max([i for i in range(s, e) if L[i]], default=s - 1) + 16) & ~15, e) for s, e in CODE]
    CODE = [(s, e) for s, e in CODE if s < e]
for s, e in CODE + RO_LIST:
    assert L[s:e] == bytes(e - s), "free piece %#x..%#x is not empty" % (s, e)

FETCH_REG = D.FETCH_CODE + 0x10          # fbf_more's `adr x1, fbf_cmd` (add_fastboot_fetch.py)
if MSYMS and MSYMS.get('dev'):
    w = struct.unpack_from('<I', L, FETCH_REG)[0]
    assert w & 0x9f00001f == 0x10000001, 'fetch registration is not `adr x1`'
    LK_SYMS['fetch_cmd'] = FETCH_REG + ((w >> 5 & 0x7ffff) << 2 | w >> 29 & 3)
tmp = tempfile.mkdtemp(prefix='morpheus-sd-')
objs = []
for c in SOURCES:
    o = os.path.join(tmp, c + '.o')
    run(os.path.join(CLANG, 'clang'), *CFLAGS, '-I', os.path.join(HERE, 'sd'), '-c', os.path.join(HERE, 'sd', c), '-o', o)
    objs.append(o)

# collect input sections
text, ro = [], []
for o in objs:
    _, secs = sections(o)
    for name, typ, flags, addr, off, size, align in secs:
        if typ != 1 or size == 0: continue            # PROGBITS with content
        if name.startswith('.text'): text.append((os.path.basename(o), name, size, max(align, 4)))
        elif name.startswith('.rodata'): ro.append((os.path.basename(o), name, size, align))
        elif name.startswith(('.data', '.bss')) or (flags & 1):
            sys.exit('%s: writable section %s (no .data/.bss allowed: lk gives us no RAM)' % (o, name))

# place: biggest text section first into the first piece with room
free = [list(p) for p in CODE]
place = []
for obj, name, size, align in sorted(text, key=lambda t: -t[2]):
    for p in free:
        a = (p[0] + align - 1) // align * align
        if a + size <= p[1]:
            place.append((a, obj, name)); p[0] = a + size; break
    else:
        sys.exit('no room for %s %s (%d B); free: %s; all: %s' % (obj, name, size, [(hex(a), b - a) for a, b in free], [(t[1], t[2]) for t in sorted(text, key=lambda t: -t[2])]))
ro_at = RODATA[0]
if len(RO_LIST) == 1:
    for obj, name, size, align in ro:
        ro_at = (ro_at + align - 1) // align * align
        place.append((ro_at, obj, name)); ro_at += size
    assert ro_at <= RODATA[1], 'rodata overflow: %d B' % (ro_at - RODATA[0])
else:                                  # first fit, biggest first; the command names go into the last range used
    rfree = [list(r) for r in RO_LIST]
    for obj, name, size, align in sorted(ro, key=lambda t: -t[2]):
        for r in rfree:
            a = (r[0] + align - 1) // align * align
            if a + size <= r[1]:
                place.append((a, obj, name)); r[0] = a + size; break
        else:
            sys.exit('no rodata room for %s %s (%d B); free: %s' % (obj, name, size, [(hex(a), b - a) for a, b in rfree]))
    need = sum(len(n) + 1 for n, _ in COMMANDS.values())
    r = next(r for r in rfree if r[0] + need <= r[1])
    ro_at, RODATA = r[0], (r[0], r[1])
# command name strings go after the C rodata
names_at = {}
for _, (newname, _) in COMMANDS.items():
    names_at[newname] = ro_at; ro_at += len(newname) + 1
assert ro_at <= RODATA[1]

ld = ['ENTRY(cmd_sdinit)'] + ['%s = %#x;' % (k, VA + v) for k, v in LK_SYMS.items()] + ['SECTIONS {']
for i, (a, obj, name) in enumerate(sorted(place)):
    ld.append('  .p%d %#x : { %s(%s) }' % (i, VA + a, obj, name))
ld.append('  /DISCARD/ : { *(.comment) *(.note*) *(.ARM*) *(.eh_frame*) }')
ld.append('}')
open(os.path.join(tmp, 'lk.ld'), 'w').write('\n'.join(ld) + '\n')
elf = os.path.join(tmp, 'sd.elf')
cwd = os.getcwd(); os.chdir(tmp)
run(os.path.join(CLANG, 'ld.lld'), '-T', 'lk.ld', '-nostdlib', '-static', '-o', elf, *[os.path.basename(o) for o in objs])
os.chdir(cwd)

# copy the linked pieces into the image
b, secs = sections(elf)
used = 0
for name, typ, flags, addr, off, size, align in secs:
    if not name.startswith('.p') or size == 0: continue
    a = addr - VA
    assert any(s <= a and a + size <= e for s, e in CODE + RO_LIST), "%s at %#x outside the free pieces" % (name, a)
    img[lk(a):lk(a) + size] = b[off:off + size]; used += size
syms = symbols(elf)
for newname, at in names_at.items():
    img[lk(at):lk(at) + len(newname) + 1] = newname.encode() + b'\0'

if '-DMORPHEUS_QKEY' in CFLAGS:         # the menu's own calls of lk's detect_key -> qkey
    n = 0
    for a in range(D.MORPHEUS_A[0], D.MORPHEUS_A[1], 4):
        if L[a:a + 4] == struct.pack('<I', 0x94000000 | (((D.DETECT_KEY - a) >> 2) & 0x3ffffff)):
            img[lk(a):lk(a) + 4] = struct.pack('<I', 0x94000000 | (((syms['qkey'] - VA - a) >> 2) & 0x3ffffff)); n += 1
    assert n == 6, 'menu key calls: %d' % n
# OEM table: rename the two slots and point them at the C handlers
for k in range(D.OEM_ENTRIES):
    e = OEM_TABLE + 0x18*k
    flags, name, handler = struct.unpack_from('<QQQ', L, e)
    n = L[name-VA:L.index(b'\0', name-VA)].decode()
    if n in COMMANDS:
        newname, fn = COMMANDS[n]
        assert handler == VA + D.FREESPACE_STUB, '%s is not the v17 stub' % n
        struct.pack_into('<QQ', img, lk(e + 8), VA + names_at[newname], syms[fn])

# lk's SD stage 2 sends CMD2 a second time after reading the CID (0x26ae0..0x26b0c, "FlashID" path) and only goes on to
# CMD3 (0x26b5c) when that succeeds; an SD card answers CMD2 once (then it is in the ident state), so lk always failed
# with "Fail in SEND_CID". 0x26ae0 "ldr w8,[sp,#0x48]" -> "b 0x26b5c".
C2, C3 = D.SD_CMD2_SITE, D.SD_CMD3
assert L[C2:C2 + 4] == struct.pack('<I', D.SD_CMD2_ORIG), 'stage 2 second CMD2 differs'
img[lk(C2):lk(C2) + 4] = struct.pack('<I', 0x14000000 | ((C3 - C2) >> 2))
# ... and after reading the CID it appends "FlashID=NOCONFIGEMMCDEV+<CID bytes>" to the kernel command line (bl 0xfe18
# at 0x26adc), after the real UFS FlashID: Android would see the SD card as the flash chip. Skip that block: 0x26a24 "cbz w10, 0x26ae0" -> "b 0x26ae0". On this UFS phone the MMC stack only runs for the SD card.
FI = D.SD_FLASHID_SITE
assert L[FI:FI + 4] == struct.pack('<I', 0x34000000 | (((C2 - FI) >> 2) << 5) | 10), 'FlashID branch differs'
img[lk(FI):lk(FI) + 4] = struct.pack('<I', 0x14000000 | ((C2 - FI) >> 2))
if MSYMS:   # boot manager hooks: the two `nop`s -> bl menu_probe / bl menu_open
    for site, fn in ((MSYMS['hk_probe'], 'menu_probe'), (MSYMS['hk_open'], 'menu_open')) + \
            (((MSYMS['hk_early'], 'menu_early'),) if MSYMS.get('multi') else ()):
        assert L[site:site + 4] == struct.pack('<I', 0xd503201f), 'hook site %#x is not a nop' % site
        img[lk(site):lk(site) + 4] = struct.pack('<I', 0x94000000 | (((syms[fn] - VA - site) >> 2) & 0x3ffffff))
    if MSYMS.get('dev'):    # (header's tail `nop` stays: the new look draws its own top in C)
        # new fastboot screen: fbs / fbl `nop` -> bl dev_fbs / dev_fbl; USB receive loop -> hk_rx (progress);
        # "flash:" registered with flash_guard instead of lk's handler (lk / preloader images that can burn the eFuse)
        for site, fn in ((MSYMS['hk_fbs'], 'dev_fbs'), (MSYMS['hk_fbl'], 'dev_fbl')):
            assert L[site:site + 4] == struct.pack('<I', 0xd503201f), 'fastboot hook site %#x is not a nop' % site
            img[lk(site):lk(site) + 4] = struct.pack('<I', 0x94000000 | (((syms[fn] - VA - site) >> 2) & 0x3ffffff))
        site = D.H_RX
        assert L[site:site + 4] == struct.pack('<I', 0x94000000 | (((D.UDC_QUEUE - site) >> 2) & 0x3ffffff)), 'rx site differs'
        img[lk(site):lk(site) + 4] = struct.pack('<I', 0x94000000 | (((syms['hk_rx'] - VA - site) >> 2) & 0x3ffffff))
        for site, op in ((D.H_UWAIT, 0x94000000), (D.H_UONLINE, 0x14000000)):     # event_wait_timeout -> hk_uwait
            assert L[site:site + 4] == struct.pack('<I', op | (((D.EVENT_WAIT - site) >> 2) & 0x3ffffff)), 'USB wait site differs'
            img[lk(site):lk(site) + 4] = struct.pack('<I', op | (((syms['hk_uwait'] - VA - site) >> 2) & 0x3ffffff))
        site = D.H_KERN                 # after the kernel is unpacked -> hk_kern (protection)
        assert L[site:site + 4] == struct.pack('<I', 0x94000000 | (((D.KERN_NEXT - site) >> 2) & 0x3ffffff)), 'kernel site differs'
        img[lk(site):lk(site) + 4] = struct.pack('<I', 0x94000000 | (((syms['hk_kern'] - VA - site) >> 2) & 0x3ffffff))
        adrp = lambda rd, pc, t: 0x90000000 | ((((t >> 12) - (pc >> 12)) & 3) << 29) | ((((t >> 12) - (pc >> 12)) >> 2 & 0x7ffff) << 5) | rd
        addi = lambda rd, rn, imm: 0x91000000 | (imm << 10) | (rn << 5) | rd
        for site, old, fn in ((D.H_FLASH_REG, D.FB_FLASH_CMD, 'flash_guard'), (D.H_ACTIVE_REG, D.FB_ACTIVE_CMD, 'active_guard'), (D.H_ERASE_REG, D.FB_ERASE_CMD, 'erase_guard')):
            tgt = syms[fn] - VA         # "flash:" / "set_active:" registered with the guards
            assert L[site:site + 4] == struct.pack('<I', adrp(1, site, old)), fn + ': adrp differs'
            assert L[site + 8:site + 12] == struct.pack('<I', addi(1, 1, old & 0xfff)), fn + ': add differs'
            img[lk(site):lk(site) + 4] = struct.pack('<I', adrp(1, site, tgt))
            img[lk(site + 8):lk(site + 12)] = struct.pack('<I', addi(1, 1, tgt & 0xfff))
        o = syms['fetch_guard'] - VA - FETCH_REG                # "fetch:" too
        assert -(1 << 20) <= o < 1 << 20
        img[lk(FETCH_REG):lk(FETCH_REG) + 4] = struct.pack('<I', 0x10000001 | (o & 3) << 29 | (o >> 2 & 0x7ffff) << 5)

# ---- storage code: compile, link at OVL_VA + 64 against lk + the resident part, header, append at OVL_OFF ----
RES = ['ovl_load', 'cmd_sd'] + (['qkey'] if '-DMORPHEUS_QKEY' in CFLAGS else [])
osyms = dict(LK_SYMS); osyms = {k: VA + v for k, v in osyms.items()}
osyms.update({k: syms[k] for k in RES})
if MSYMS:   # the menu's drawing primitives (asm, they read the state block through x28)
    osyms.update({'m_' + k: VA + MSYMS[k] for k in ('fill', 'box', 'text', 'header', 'flush') +
                  (('gsetup', 'info', 'grestore') if MSYMS.get('multi') else ())})
if MSYMS and MSYMS.get('dev'):          # menu translations
    import lang
    print('  languages: %d texts, %d B of translations' % lang.write(os.path.join(tmp, 'lang_tab.h'))); CFLAGS = CFLAGS + ['-I', tmp]
oobjs = []
for c in OVL_SOURCES:
    o = os.path.join(tmp, 'ovl_' + c + '.o')
    OD = os.path.join(HERE, 'sd', 'ovl' if os.environ.get('MORPHEUS_DEV') == '1' else 'ovl_rel22' if MSYMS and MSYMS.get('multi') and ML.FIX22 else 'ovl_rel')     # releases: ovl_rel = frozen (2.1 and older stay byte-identical), ovl_rel22 = 2.2
    run(os.path.join(CLANG, 'clang'), *CFLAGS, '-I', OD, '-c', os.path.join(OD, c), '-o', o)
    for name, typ, flags, addr, off, size, align in sections(o)[1]:
        if size and (name.startswith(('.data', '.bss')) or (typ == 1 and flags & 1)):
            sys.exit('%s: writable section %s (no .data/.bss in the storage code)' % (c, name))
    oobjs.append(o)
ol = ['ENTRY(ovl_main)'] + ['%s = %#x;' % kv for kv in sorted(osyms.items())] + ['SECTIONS {',
      '  . = %#x;' % (OVL_VA + 64), '  .text : { *(.text.ovl_main) *(.text*) }', '  .rodata : { *(.rodata*) }',
      '  /DISCARD/ : { *(.comment) *(.note*) *(.ARM*) *(.eh_frame*) }', '}']
open(os.path.join(tmp, 'ovl.ld'), 'w').write('\n'.join(ol) + '\n')
oelf, obin = os.path.join(tmp, 'ovl.elf'), os.path.join(tmp, 'ovl.bin')
cwd = os.getcwd(); os.chdir(tmp)
run(os.path.join(CLANG, 'ld.lld'), '-T', 'ovl.ld', '-nostdlib', '-static', '-o', oelf, *[os.path.basename(o) for o in oobjs])
os.chdir(cwd)
for name, typ, flags, addr, off, size, align in sections(oelf)[1]:
    if size and typ in (1, 8) and flags & 1:
        sys.exit('storage code: writable output section %s' % name)
run(os.path.join(CLANG, 'llvm-objcopy'), '-O', 'binary', '--only-section=.text', '--only-section=.rodata', oelf, obin)
blob = open(obin, 'rb').read()
ovsyms = symbols(oelf)
assert len(blob) <= OVL_MAX
fnv = 0x811c9dc5
for x in blob: fnv = ((fnv ^ x) * 0x01000193) & 0xffffffff
hdr = b'MORPHOVL' + struct.pack('<IIQII4Q', len(blob), ovsyms['ovl_main'] - (OVL_VA + 64), OVL_VA, fnv, 0,
                                syms['ovl_load'], syms['cmd_sd'], 0, 0)
assert len(hdr) == 64

if MSYMS and MSYMS.get('multi'):        # for test/test_multiboot.py
    json.dump({k: v for k, v in ovsyms.items() if v >= OVL_VA and v < OVL_VA + OVL_MAX or k == 'qkey'}, open(DST + '.ovl.json', 'w'), indent=1)
D.fix_cert2(src, img)
assert len(img) <= OVL_OFF
img += bytes(OVL_OFF - len(img)) + hdr + blob
open(DST, 'wb').write(img)
code = sum(sz for _, _, sz, _ in text); rod = sum(sz for _, _, sz, _ in ro)
print('sdcard: %s + SD layer: code %d B in %d sections, rodata %d B; free code left %d B (largest %d B)'
      % (OK_SRC[h[:8]], code, len(text), rod, sum(e - s for s, e in free), max(e - s for s, e in free)))
print('  ' + ', '.join('%s %#x' % (s, syms[s] - VA) for s in sorted(syms) if s.startswith('cmd_')))
print('  storage code: %d B at lk partition %#x, VA %#x' % (len(blob), OVL_OFF, OVL_VA))
print("sha256", hashlib.sha256(img).hexdigest())
