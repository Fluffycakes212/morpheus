# Menu languages: build/lang/menu.txt is complete (every text in the C sources of the developer menu is in it or listed
# below as "not on a screen"), has no dead entries, and no translation is much wider than its line. The emulator checks the
# drawn screens (EMU_LANG=1 / 2 test/emu.py ...). Usage: test/test_lang.py
import os, re, sys
HERE = os.path.dirname(os.path.abspath(__file__)); B = os.path.join(HERE, '..', 'build'); sys.path.insert(0, B)
import lang
T = lang.load(); O = os.path.join(B, 'sd', 'ovl')
FILES = ['cfg.c', 'look.c', 'pics.c', 'theme.c', 'logview.c', 'blog.c', 'nostart.c', 'ui2.c', 'tpui.c', 'dev.c', 'fbx.c', 'shot.c', 'settings.c', 'guard.c', 'klog.c', 'bootfrom.c', 'fm.c', 'tools2.c', 'rombk.c', 'roms.c', 'upd.c', 'card2.c', 'start.c', 'storage.c', 'rom.c', 'heal.c', 'prog.c', 'splash.c', 'gpt.c', 'backup.c', 'fat.c', 'card.c', 'sdhw.c']
# texts that are fine in English: lk log, fastboot replies, partition names, table data ... (file: regex on the literal)
SKIP = open(os.path.join(HERE, 'fixtures', 'lang_skip.txt')).read().split('\n')
SKIP = [re.compile('(?:' + x + r')\Z', re.S) for x in SKIP if x and x[0] != '#']
def strip(s):           # no comments, no lines for the 2.1 build only
    out, keep = [], [True]
    for l in re.sub(r'"(?:\\.|[^"\\])*"|/\*.*?\*/|//[^\n]*', lambda m: m.group(0) if m.group(0)[0] == '"' else '', s, flags=re.S).split('\n'):
        if l.startswith('#ifdef MORPHEUS_DEV'): keep.append(True)
        elif l.startswith('#ifndef MORPHEUS_DEV'): keep.append(False)
        elif l.startswith('#if'): keep.append(True)
        elif l.startswith('#else'): keep[-1] = not keep[-1] if len(keep) > 1 else True
        elif l.startswith('#endif'): keep.pop()
        elif all(keep) and (not l.startswith('#') or l.startswith('#define')): out.append(l)
    return '\n'.join(out)
used, miss = set(), []
for f in FILES:
    s = strip(open(os.path.join(O, f)).read())
    s = re.sub(r'(lk_printf|fastboot_info|streq|neq|_Static_assert|__asm__ volatile|rom_part|bio_open_by_label|di_puts)\((?:[^;]*?)\);', lambda m: ' '.join(re.findall(r'$^', '')) if m.group(1) in ('lk_printf', 'fastboot_info', '_Static_assert', '__asm__ volatile') else m.group(0), s, flags=re.S)
    if f == 'guard.c': s = re.sub(r'__asm__\((?:[^;]*?)\);\nextern', 'extern', s, count=1, flags=re.S); s = s[:s.index('static int pro_fb(')]
    if f == 'settings.c': s = s[:s.index('static int dec(')]           # the rest answers fastboot commands
    if f in ('fbx.c', 'dev.c', 'shot.c'): s = re.sub(r'(\(snprintf\)|fx_no|\bneq|\bstreq|dir_find|dir_mkdir|fx_dir|lkcmd)\((?:[^;]*?)\);', '', s) if f != 'dev.c' else re.sub(r'(\(snprintf\))\((?:[^;]*?)\);', '', s)
    for m in re.finditer(r'"(?:\\.|[^"\\])*"(?:\s*"(?:\\.|[^"\\])*")*', s):
        t = ''.join(re.findall(r'"((?:\\.|[^"\\])*)"', m.group(0))).encode().decode('unicode_escape')
        if f == 'fbx.c' and re.match(r'[012][a-z].*\|', t): t = t[t.rindex('|') + 1:]      # the commands page: only the explanation is translated
        elif f == 'fbx.c' and t[:1] == '#': t = t[1:]
        used.add(t)
        if t in T or not re.search(r'[A-Za-z]{2}', re.sub(r'%[#0-9.]*(?:ll)?[a-zA-Z]', '', t)): continue
        if f == 'cfg.c' and re.fullmatch(r'[A-Z][a-z]+(day|bado|es|go|in|sa|bu|is|at|tu|ry|ch|il|y|e|st|er|o|ero|yo|i|us|et|gu)', t): continue      # its day and month names, in all three languages
        if not any(r.match(t) for r in SKIP): miss.append((f, t))
for f, t in dict.fromkeys(miss): print('NOT TRANSLATED  %-11s %r' % (f, t))
dead = [t for t in T if t not in used]
for t in dead: print('NOT USED        %r' % t)
wide = [(l, x) for t, v in T.items() for l, x in zip(lang.LANGS, v) if len(x) > max(60, len(t))]
for l, x in wide: print('TOO WIDE        %s %d %r' % (l, len(x), x))
print('%d texts, %d not translated, %d not used, %d too wide' % (len(T), len(dict.fromkeys(miss)), len(dead), len(wide)))
sys.exit(1 if miss or wide or dead else 0)
