"""How much two screens of run.py differ: python tools/emu/compare.py <folder> <folder>"""
import glob, os, sys
import numpy as np
bad = 0
for a in sorted(glob.glob(sys.argv[1] + "/*.scr")):
    x, y = (np.fromfile(os.path.join(f, os.path.basename(a)), ">u2").reshape(240, 320) for f in sys.argv[1:3])
    d = np.argwhere(x != y)
    if len(d): bad += 1; print(os.path.basename(a), len(d), "pixels, from", d.min(0)[::-1], "to", d.max(0)[::-1])
print(len(glob.glob(sys.argv[1] + "/*.scr")), "screens,", bad, "differ")
