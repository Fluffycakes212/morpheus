# Date arithmetic of the developer menu (build/sd/ovl/cfg.c + settings.c), compiled for the PC and compared with Python's
# calendar: every day 1968..2100, month lengths, time zones stepping through the whole list. Usage: test/test_clock.py
import os, re, subprocess, sys, tempfile, ctypes, datetime as dt
B = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'build', 'sd', 'ovl')
c, s = open(os.path.join(B, 'cfg.c')).read(), open(os.path.join(B, 'settings.c')).read()
def cut(t, a): i = t.index(a); return t[i:t.index('\n}\n', i) + 3]
src = 'typedef unsigned int u32;\n' + re.search(r'struct ct \{.*?\n', c).group(0).split('/*')[0] + '\n' + cut(c, 'static long days_of') + cut(c, 'static void ct_of') + cut(c, 'static u32 mon_len')
src += s[s.index('static const struct { short m;'):s.index('#define NZONE')] + '#define NZONE ((int)(sizeof(zones) / sizeof(zones[0])))\n' + cut(s, 'static int tz_step')
src += 'long X(int y,u32 m,u32 d){return days_of(y,m,d);}\nvoid Y(long t,int*o){struct ct c;ct_of(t,&c);o[0]=c.y;o[1]=c.mo;o[2]=c.d;o[3]=c.h;o[4]=c.mi;o[5]=c.s;o[6]=c.wd;}\nu32 M(int y,u32 m){return mon_len(y,m);}\nint Z(int t,int u){return tz_step(t,u);}\nint N(void){return NZONE;}\n'
d = tempfile.mkdtemp(); open(d + '/a.c', 'w').write(src); subprocess.run(['gcc', '-shared', '-fPIC', '-w', '-o', d + '/a.so', d + '/a.c'], check=True)
L = ctypes.CDLL(d + '/a.so'); L.X.restype = ctypes.c_long; L.Y.argtypes = [ctypes.c_long, ctypes.c_void_p]; o = (ctypes.c_int * 7)()
E = dt.datetime(1970, 1, 1); D = dt.date(1968, 1, 1); bad = 0; n = 0
while D < dt.date(2101, 1, 1):
    k = (D - E.date()).days; sec = (n * 7919) % 86400; L.Y(k * 86400 + sec, o); w = E + dt.timedelta(days=k, seconds=sec)
    nx = dt.date(D.year + D.month // 12, D.month % 12 + 1, 1)
    bad += L.X(D.year, D.month, D.day) != k or list(o) != [w.year, w.month, w.day, w.hour, w.minute, w.second, w.isoweekday() % 7] or L.M(D.year, D.month) != (nx - D.replace(day=1)).days
    D += dt.timedelta(1); n += 1
z, seen = 480, []
for _ in range(L.N()): seen.append(z); z = L.Z(z, 1)
back = [z]
for _ in range(L.N() - 1): back.append(L.Z(back[-1], 0))
ok = not bad and z == 480 and len(set(seen)) == L.N() and back[1:] == seen[:0:-1] and L.Z(481, 1) == 525 and L.Z(481, 0) == 480
import shutil; shutil.rmtree(d)
print('%s: %d days, %d wrong; %d time zones, up and down the same list' % ('PASS' if ok else 'FAIL', n, bad, L.N())); sys.exit(not ok)
