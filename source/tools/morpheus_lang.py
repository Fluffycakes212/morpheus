"""Texts of the Morpheus installer in other languages (morpheus_lang.txt). English is the key: a missing translation shows English.

  P(text, *values)   print it in the language in use
  L(text, *values)   the same as a string
  T(text, *values)   for errors: a str in English that also knows its translation (.tr); shown() gives both, so a report stays readable
Language: MORPHEUS_LANG, else the choice saved by the menu (_tools/language.txt), else the language of the PC."""
import os, sys
HERE = os.path.dirname(os.path.abspath(__file__)); SAVED = os.path.join(HERE, '_tools', 'language.txt')
LANGS = (('en', 'English'), ('fil', 'Filipino'), ('id', 'Bahasa Indonesia'), ('ru', 'Русский'), ('tr', 'Türkçe')); CODES = [c for c, _ in LANGS]
for f in (sys.stdout, sys.stderr):              # a console that can't show a letter prints "?" instead of stopping
    if hasattr(f, 'reconfigure'): f.reconfigure(errors='replace')

def load(path=os.path.join(HERE, 'morpheus_lang.txt')):
    """blocks: "= English", then "fil ...", "id ...", "ru ...", "tr ..."; \\n = new line -> {english: {code: text}}"""
    t, k = {}, None
    for l in open(path, encoding='utf-8').read().split('\n'):
        if not l.strip() or l[0] == '#': continue
        c, _, v = l.partition(' '); v = v.replace('\\n', '\n')
        if c == '=': k = v; t[k] = {}
        else: t[k][c] = v
    return t

def code_of(s):
    c = s.replace('-', '_').split('_')[0].split('.')[0].lower(); c = {'tl': 'fil', 'in': 'id'}.get(c, c)
    return c if c in CODES else None

def pc_language():
    if os.name == 'nt':
        try:
            import ctypes
            return {0x64: 'fil', 0x21: 'id', 0x19: 'ru', 0x1f: 'tr'}.get(ctypes.windll.kernel32.GetUserDefaultUILanguage() & 0x3ff, 'en')
        except (OSError, AttributeError): return 'en'
    v = next((os.environ[n] for n in ('LC_ALL', 'LC_MESSAGES', 'LANG') if os.environ.get(n)), 'en')
    return code_of(v) or 'en'

def start_language():
    c = code_of(os.environ.get('MORPHEUS_LANG', ''))
    if c: return c
    try: c = code_of(open(SAVED, encoding='utf-8').read().strip())
    except OSError: pass
    return c or pc_language()

def use(code, save=False):
    global LANG
    LANG = code; os.environ['MORPHEUS_LANG'] = code         # the installer started by the menu speaks the same language
    if save:
        os.makedirs(os.path.dirname(SAVED), exist_ok=True)
        with open(SAVED, 'w', encoding='utf-8') as f: f.write(code + '\n')

try: TABLE = load()
except OSError: TABLE = {}
use(start_language())

def L(text, *a):
    t = TABLE.get(text, {}).get(LANG, text)
    return t % tuple(getattr(x, 'tr', x) for x in a) if a else t
def P(text, *a, **k): print(L(text, *a), **k)
class T(str):
    def __new__(cls, text, *a):
        s = str.__new__(cls, text % a if a else text); s.tr = L(text, *a); return s
def shown(e):
    """an error for the screen: translated, the English text below it"""
    m = e.args[0] if e.args and isinstance(e.args[0], T) else str(e); t = getattr(m, 'tr', m)
    return t if t == str(m) else t + '\n(English: %s)' % m
