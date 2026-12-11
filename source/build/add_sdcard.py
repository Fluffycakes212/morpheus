#!/usr/bin/env python3
# v18-font8: microSD card support
import sys, os, hashlib, struct, subprocess, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
import json
SRC, DST = sys.argv[1], sys.argv[2]
MSYMS = json.load(open(sys.argv[3])) if len(sys.argv) > 3 else None
OK_SRC = {"ce2395e9": "v17-font8"}
OK_SRC_STORAGE = {"a1254b37": "v17s-font8"}
CLANG = os.environ.get('CLANG_DIR', os.path.expanduser('~/kernel/clang-r416183b/bin'))  # Android clang r416183b
LK_OFF, LK_SIZE = 0x200, 0xe0ec8
VA = 0xffff000050f00000
lk = lambda a: LK_OFF + a

# free code pieces in v17-font8
CODE = [(0x1eb0, 0x2400), (0x5f90, 0x6298), (0x668b8, 0x669e0), (0x639b8, 0x63aac), (0x311a8, 0x31280),
        (0x8cfc0, 0x8d000), (0xfb4, 0xff0), (0x4ccdc, 0x4cd04), (0x3b430, 0x3b43c), (0xcf4, 0xd00)]
RODATA = (0xc0b60, 0xc1000)  # zero padding at the end of rodata: read-only data only
LK_SYMS = dict(memset=0x6052c, memcpy=0x60330, snprintf=0x5ed00, lk_printf=0x5f9b4, udelay=0x5e168,
               malloc=0x5e614, free=0x5e744, fastboot_info=0x4f64, fastboot_okay=0x503c, fastboot_fail=0x5004,
               bio_open=0x5d2e0, bio_close=0x5d36c, bio_read=0x5d468, bio_write=0x5d4d8,
               bio_open_by_label=0x5d3dc, pwrap=0x4c41c, mutex_init=0xe56c, msdc_init=0x252e4,
               mmc_init_card_stage1=0x2610c, mmc_init_card_stage2_core=0x26734, mmc_bio_register=0x27a08,
               emmc_host=0x1360f0, emmc_card=0x136250, msdc_src_hz_tbl=0xc3cf0,
               slot_suffix=0x16f90, vmm_alloc_physical=0x5cf64, kernel_aspace=0x1c2b90,
               detect_key=0x1cb30, wdt_kick=0x39bd0, mmc_cmd=0x23978,
               get_serial=0xd1a0, get_vbat=0x16cc0, cur_ms=0xd794)
OEM_TABLE = 0xc0740
COMMANDS = {"oem p2u": ("oem sd", "cmd_sd")}  # "oem dump_pllk_log" stays the v17 "command removed" stub
# storage code (build/sd/ovl): linked at OVL_VA (+ 64 B header)
OVL_OFF, OVL_VA, OVL_MAX = 0x300000, 0xffff00004e000000, 0x40000
OVL_SOURCES = ['ovl.c', 'sdhw.c', 'sha256.c', 'card.c', 'fat.c', 'backup.c']
SOURCES = ['sd.c']
CFLAGS = ['-target', 'aarch64-none-elf', '-Os', '-ffreestanding', '-fno-builtin', '-nostdlib',
          '-mgeneral-regs-only', '-ffixed-x28',  # x28 = the menu's state block
           '-fno-stack-protector', '-fno-pic', '-fno-asynchronous-unwind-tables',
          '-fno-unwind-tables', '-ffunction-sections', '-fdata-sections', '-mcmodel=small', '-Wall', '-Werror']

def run(*a):
    r = subprocess.run(a, capture_output=True, text=True)
    if r.returncode: sys.exit(' '.join(a) + '\n' + r.stdout + r.stderr)
    return r.stdout

def sections(elf):
    """ELF64 section headers -> list of"""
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
    # cave2: the storage menu's data runs further and chunk E sits at 0x2300
    d_end = max(i for i in range(0x1880, 0x2300) if src[LK_OFF + i]) + 2
    CODE[0] = ((d_end + 15) & ~15, 0x2300)
    CFLAGS = CFLAGS + ['-DMORPHEUS_MENU']
    OVL_SOURCES = OVL_SOURCES + ['storage.c']
else:
    assert h[:8] in OK_SRC, "source is not v17-font8 (%s)" % h[:8]
img = bytearray(src)
L = src[LK_OFF:LK_OFF + LK_SIZE]
for s, e in CODE + [RODATA]:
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
        if typ != 1 or size == 0: continue  # PROGBITS with content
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
for obj, name, size, align in ro:
    ro_at = (ro_at + align - 1) // align * align
    place.append((ro_at, obj, name)); ro_at += size
assert ro_at <= RODATA[1], 'rodata overflow: %d B' % (ro_at - RODATA[0])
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
    assert any(s <= a and a + size <= e for s, e in CODE + [RODATA]), "%s at %#x outside the free pieces" % (name, a)
    img[lk(a):lk(a) + size] = b[off:off + size]; used += size
syms = symbols(elf)
for newname, at in names_at.items():
    img[lk(at):lk(at) + len(newname) + 1] = newname.encode() + b'\0'

# OEM table: rename the two slots and point them at the C handlers
for k in range(13):
    e = OEM_TABLE + 0x18*k
    flags, name, handler = struct.unpack_from('<QQQ', L, e)
    n = L[name-VA:L.index(b'\0', name-VA)].decode()
    if n in COMMANDS:
        newname, fn = COMMANDS[n]
        assert handler == VA + 0x5f70, '%s is not the v17 stub' % n
        struct.pack_into('<QQ', img, lk(e + 8), VA + names_at[newname], syms[fn])

# lk's SD stage 2 sends CMD2 a second time after reading the CID
assert L[0x26ae0:0x26ae4] == struct.pack('<I', 0xb9404be8), 'stage 2 second CMD2 differs'
img[lk(0x26ae0):lk(0x26ae0) + 4] = struct.pack('<I', 0x14000000 | ((0x26b5c - 0x26ae0) >> 2))
# ... and after reading the CID it appends "FlashID=NOCONFIGEMMCDEV+<CID
assert L[0x26a24:0x26a28] == struct.pack('<I', 0x34000000 | (((0x26ae0 - 0x26a24) >> 2) << 5) | 10), 'FlashID branch differs'
img[lk(0x26a24):lk(0x26a24) + 4] = struct.pack('<I', 0x14000000 | ((0x26ae0 - 0x26a24) >> 2))
if MSYMS:  # boot manager hooks: the two `nop`s -> bl menu_probe / bl menu_open
    for site, fn in ((MSYMS['hk_probe'], 'menu_probe'), (MSYMS['hk_open'], 'menu_open')):
        assert L[site:site + 4] == struct.pack('<I', 0xd503201f), 'hook site %#x is not a nop' % site
        img[lk(site):lk(site) + 4] = struct.pack('<I', 0x94000000 | (((syms[fn] - VA - site) >> 2) & 0x3ffffff))

# ---- storage code: compile
RES = ['ovl_load', 'cmd_sd']
osyms = dict(LK_SYMS); osyms = {k: VA + v for k, v in osyms.items()}
osyms.update({k: syms[k] for k in RES})
if MSYMS:  # the menu's drawing primitives
    osyms.update({'m_' + k: VA + MSYMS[k] for k in ('fill', 'box', 'text', 'header', 'flush')})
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

LK_PAD = (LK_SIZE + 15)//16*16
old_h = hashlib.sha256(src[LK_OFF:LK_OFF+LK_PAD]).digest()
assert src.count(old_h) == 1 and 0xe10d0 < src.index(old_h) < 0xe1fd0
pos = src.index(old_h)
img[pos:pos+32] = hashlib.sha256(bytes(img[LK_OFF:LK_OFF+LK_PAD])).digest()
assert len(img) <= OVL_OFF
img += bytes(OVL_OFF - len(img)) + hdr + blob
open(DST, 'wb').write(img)
code = sum(sz for _, _, sz, _ in text); rod = ro_at - RODATA[0]
print('sdcard: %s + SD layer: code %d B in %d sections, rodata %d B; free code left %d B (largest %d B)'
      % (OK_SRC[h[:8]], code, len(text), rod, sum(e - s for s, e in free), max(e - s for s, e in free)))
print('  ' + ', '.join('%s %#x' % (s, syms[s] - VA) for s in sorted(syms) if s.startswith('cmd_')))
print('  storage code: %d B at lk partition %#x, VA %#x' % (len(blob), OVL_OFF, OVL_VA))
print("sha256", hashlib.sha256(img).hexdigest())
