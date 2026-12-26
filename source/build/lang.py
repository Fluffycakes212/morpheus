# Menu translations (developer build, public 2.2): build/lang/menu.txt -> lang_tab.h for build/sd/ovl/cfg.c (tr()).
# One sorted list of text hashes (FNV-1a, as in tr()). The texts of a language are one deflate stream in that order, each with a NUL behind it, empty =
# same as English; cfg.c lang_load() unpacks the language in use. A letter is one byte: ASCII, or 128 + its place in lang/letters.txt (text.c draws those).
# Usage: lang.py <out.h>   (add_sdcard.py calls write())
import os, re, sys, zlib
HERE = os.path.dirname(os.path.abspath(__file__))
TXT = os.path.join(HERE, 'lang', 'menu.txt')
LANGS = ('Filipino', 'Indonesian', 'Russian', 'Turkish')
CODES = ('en', 'fil', 'id', 'ru', 'tr')
SPEC = re.compile(r'%[#0-9.]*(?:ll)?[a-zA-Z%]')
LET = [l.split(' ') for l in open(os.path.join(HERE, 'lang', 'letters.txt'), encoding='utf-8').read().split('\n') if l and l[0] != '#']
CODE = {c: 128 + i for i, (c, _) in enumerate(LET)}
assert len(LET) <= 128 and all(len(g) == 32 for _, g in LET)

NAMES = [('English', 'Menus and help in English'), ('Filipino', 'Mga menu at tulong sa Filipino'), ('Bahasa Indonesia', 'Menu dan bantuan dalam Bahasa Indonesia'),
         ('Русский', 'Меню и справка на русском'), ('Türkçe', 'Menüler ve yardım Türkçe')]
DAYS = ['Sunday Monday Tuesday Wednesday Thursday Friday Saturday', 'Linggo Lunes Martes Miyerkules Huwebes Biyernes Sabado', 'Minggu Senin Selasa Rabu Kamis Jumat Sabtu',
        'воскресенье понедельник вторник среда четверг пятница суббота', 'Pazar Pazartesi Salı Çarşamba Perşembe Cuma Cumartesi']
MONTHS = ['January February March April May June July August September October November December', 'Enero Pebrero Marso Abril Mayo Hunyo Hulyo Agosto Setyembre Oktubre Nobyembre Disyembre',
          'Januari Februari Maret April Mei Juni Juli Agustus September Oktober November Desember',
          'января февраля марта апреля мая июня июля августа сентября октября ноября декабря', 'Ocak Şubat Mart Nisan Mayıs Haziran Temmuz Ağustos Eylül Ekim Kasım Aralık']
DAB = [' '.join(x[:3] for x in d.split()) for d in DAYS[:3]] + ['вс пн вт ср чт пт сб', 'Paz Pzt Sal Çar Per Cum Cmt']
MAB = [' '.join(x[:3] for x in d.split()) for d in MONTHS[:3]] + ['янв фев мар апр май июн июл авг сен окт ноя дек', 'Oca Şub Mar Nis May Haz Tem Ağu Eyl Eki Kas Ara']

def enc(s): return bytes(ord(c) if 32 <= ord(c) < 127 else CODE[c] for c in s)
def dec(b): return ''.join(chr(c) if c < 128 else LET[c - 128][0] for c in b)
def cstr(s): return '"' + ''.join(chr(b) if b < 127 and chr(b) not in '"\\' else '\\%03o' % b for b in enc(s)) + '"'

def fnv(s):
    h = 0x811c9dc5
    for b in s.encode(): h = ((h ^ b) * 0x01000193) & 0xffffffff
    return h

def load():
    """{English: (Filipino, Indonesian, Russian, Turkish)}, checked"""
    t, err = {}, []
    for n, l in enumerate(open(TXT, encoding='utf-8').read().split('\n'), 1):
        if not l or l[0] == '#': continue
        p = l.split('|')
        if len(p) != 1 + len(LANGS): err.append('line %d: %d parts' % (n, len(p))); continue
        e, tr = p[0], tuple(p[0] if x == '=' else x for x in p[1:])
        if e in t: err.append('line %d: "%s" is there twice' % (n, e))
        if len(e) < 2: err.append('line %d: too short (keyboard keys are one letter)' % n)
        for x in (e,) + tr:
            if not x or any(not 32 <= ord(c) < 127 and (x is e or c not in CODE) for c in x): err.append('line %d: letters the font does not have, or empty: %s' % (n, x))
            if SPEC.findall(x) != SPEC.findall(e): err.append('line %d: %s <> %s: %s' % (n, SPEC.findall(e), SPEC.findall(x), x))
        t[e] = tr
    hs = {}
    for e in t:
        if fnv(e) in hs: err.append('same hash: "%s" "%s"' % (e, hs[fnv(e)]))
        hs[fnv(e)] = e
    for e, tr in t.items():             # a text is looked up again when it is drawn: a translation must not be another entry
        for i, x in enumerate(tr):
            if x in t and t[x][i] != x: err.append('%s: "%s" -> "%s" -> "%s"' % (LANGS[i], e, x, t[x][i]))
    if err: sys.exit('menu.txt:\n  ' + '\n  '.join(err))
    return t

def write(out):
    t = load(); keys = sorted(t, key=fnv); size = 0
    o = ['/* made by build/lang.py from build/lang/menu.txt and letters.txt */', '#define LT_N %d' % len(keys), '#define LT_LANGS %d' % len(LANGS), '#define LT_LET %d' % len(LET),
         'static const u32 lt_hash[LT_N] = { %s };' % ', '.join('%#xu' % fnv(k) for k in keys)]
    pk = []
    for i in range(len(LANGS)):
        raw = b''.join((b'' if t[k][i] == k else enc(t[k][i])) + b'\0' for k in keys)
        assert len(raw) < 0xffff, '%s: %d B' % (LANGS[i], len(raw))
        c = zlib.compressobj(9, zlib.DEFLATED, -15, 9); z = c.compress(raw) + c.flush(); pk.append((len(z), len(raw))); size += len(z)
        o.append('static const u8 lt_z%d[] = { %s };' % (i, ','.join(map(str, z))))
    o.append('static const struct { const u8 *z; u32 zn, n; } lt_pk[LT_LANGS] = { %s };' % ', '.join('{ lt_z%d, %d, %d }' % (i, a, b) for i, (a, b) in enumerate(pk)))
    o.append('static const u8 lt_glyph[LT_LET][16] = { %s };' % ', '.join('{ %s }' % ', '.join(str(b) for b in bytes.fromhex(g)) for _, g in LET))
    o.append('static const unsigned short lt_uni[LT_LET] = { %s };' % ', '.join('%#x' % ord(c) for c, _ in LET))
    for n, tab, k in (('wday', DAYS, 7), ('wdab', DAB, 7), ('month', MONTHS, 12), ('monab', MAB, 12)):
        rows = [x.split() for x in tab]; assert all(len(r) == k for r in rows)
        o.append('static const char *const %s[LT_LANGS + 1][%d] = { %s };' % (n, k, ',\n'.join('{ %s }' % ', '.join(map(cstr, r)) for r in rows)))
    o.append('static const char *const lang_nm[LT_LANGS + 1] = { %s };' % ', '.join(cstr(a) for a, _ in NAMES))
    o.append('static const char *const lang_help[LT_LANGS + 1] = { %s };' % ', '.join(cstr(b) for _, b in NAMES))
    o.append('static const char *const lang_id[LT_LANGS + 1] = { %s };' % ', '.join('"%s"' % c for c in CODES))
    open(out, 'w').write('\n'.join(o) + '\n')
    return len(keys), size

if __name__ == '__main__': print('%d texts, %d B of translations' % write(sys.argv[1]))
