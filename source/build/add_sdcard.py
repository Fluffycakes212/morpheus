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
LK_SYMS = D.LK_SYMS                   # lk functions/objects the C code links against (build/sd/lk.h)
OEM_TABLE = D.OEM_TABLE
COMMANDS = {"oem p2u": ("oem sd", "cmd_sd")}   # "oem dump_pllk_log" stays the v17 "command removed" stub
# storage code (build/sd/ovl): linked at OVL_VA (+ 64 B header), stored at OVL_OFF of the image / lk partition
OVL_OFF, OVL_VA, OVL_MAX = D.OVL_OFF, D.OVL_VA, D.OVL_MAX
OVL_SOURCES = ['ovl.c', 'sdhw.c', 'sha256.c', 'card.c', 'fat.c', 'backup.c']
SOURCES = ['sd.c']
CFLAGS = ['-target', 'aarch64-none-elf', '-Os', '-ffreestanding', '-fno-builtin', '-nostdlib',
          '-mgeneral-regs-only', '-ffixed-x28',   # x28 = the menu's state block (Morpheus drawing code)
           '-fno-stack-protector', '-fno-pic', '-fno-asynchronous-unwind-tables',
          '-fno-unwind-tables', '-ffunction-sections', '-fdata-sections', '-mcmodel=small', '-Wall', '-Werror',
          '-I', D.DIR, '-DOVL_OFF=%#xu' % D.OVL_OFF, '-DOVL_VA=%#xUL' % D.OVL_VA, '-DOVL_MAX=%#xu' % D.OVL_MAX]
if hasattr(D, 'FOOT_Y'): CFLAGS += ['-DFOOT_Y=%d' % D.FOOT_Y, '-DFOOT_RULE_Y=%d' % D.FOOT_RULE_Y]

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
        CODE = [(s, min(e, D.VB_CODE[0])) if s < D.VB_CODE[0] < e else (s, e) for s, e in CODE]   # v20's code piece
        if getattr(D, 'VB_NAMES', None) and CODE[0][0] < D.VB_NAMES[0] < CODE[0][1]:          # v20 names in cave2 (x678b)
            CODE[0] = (CODE[0][0], D.VB_NAMES[0])
else:
    assert h[:8] in OK_SRC, "source is not v17-font8 (%s)" % h[:8]
img = bytearray(src)
L = src[LK_OFF:LK_OFF + LK_SIZE]
for s, e in CODE + RO_LIST:
    assert L[s:e] == bytes(e - s), "free piece %#x..%#x is not empty" % (s, e)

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
        sys.exit('no room for %s %s (%d B); free: %s' % (obj, name, size, [(hex(a), b - a) for a, b in free]))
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
# at 0x26adc), after the real UFS FlashID: Android would see the SD card as the flash chip. Skip that block (user OK
# 2026-12-11): 0x26a24 "cbz w10, 0x26ae0" -> "b 0x26ae0". On this UFS phone the MMC stack only runs for the SD card.
FI = D.SD_FLASHID_SITE
assert L[FI:FI + 4] == struct.pack('<I', 0x34000000 | (((C2 - FI) >> 2) << 5) | 10), 'FlashID branch differs'
img[lk(FI):lk(FI) + 4] = struct.pack('<I', 0x14000000 | ((C2 - FI) >> 2))
if MSYMS:   # boot manager hooks: the two `nop`s -> bl menu_probe / bl menu_open
    for site, fn in ((MSYMS['hk_probe'], 'menu_probe'), (MSYMS['hk_open'], 'menu_open')) + \
            (((MSYMS['hk_early'], 'menu_early'),) if MSYMS.get('multi') else ()):
        assert L[site:site + 4] == struct.pack('<I', 0xd503201f), 'hook site %#x is not a nop' % site
        img[lk(site):lk(site) + 4] = struct.pack('<I', 0x94000000 | (((syms[fn] - VA - site) >> 2) & 0x3ffffff))

# ---- storage code: compile, link at OVL_VA + 64 against lk + the resident part, header, append at OVL_OFF ----
RES = ['ovl_load', 'cmd_sd']
osyms = dict(LK_SYMS); osyms = {k: VA + v for k, v in osyms.items()}
osyms.update({k: syms[k] for k in RES})
if MSYMS:   # the menu's drawing primitives (asm, they read the state block through x28)
    osyms.update({'m_' + k: VA + MSYMS[k] for k in ('fill', 'box', 'text', 'header', 'flush') +
                  (('gsetup', 'info') if MSYMS.get('multi') else ())})
oobjs = []
for c in OVL_SOURCES:
    o = os.path.join(tmp, 'ovl_' + c + '.o')
    run(os.path.join(CLANG, 'clang'), *CFLAGS, '-I', os.path.join(HERE, 'sd', 'ovl'), '-c', os.path.join(HERE, 'sd', 'ovl', c), '-o', o)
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
    json.dump({k: v for k, v in ovsyms.items() if v >= OVL_VA and v < OVL_VA + OVL_MAX}, open(DST + '.ovl.json', 'w'), indent=1)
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
