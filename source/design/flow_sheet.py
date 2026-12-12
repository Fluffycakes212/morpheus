# Contact sheet of emulator frames: flow_sheet.py <out.png> <test/out prefix>...
import sys, glob
from PIL import Image
fs = [f for t in sys.argv[2:] for f in sorted(glob.glob('test/out/%s_f*.png' % t))]
im = Image.new('RGB', (6*370, (len(fs) + 5)//6*620), (60, 60, 60))
for i, f in enumerate(fs): im.paste(Image.open(f).crop((0, 300, 1080, 2100)).resize((360, 600)), (i % 6*370, i//6*620))
im.save(sys.argv[1]); print(len(fs), 'frames')
