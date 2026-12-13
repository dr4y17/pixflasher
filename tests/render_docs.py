import sys, os, glob
from PIL import Image
src, dst = sys.argv[1], sys.argv[2]
os.makedirs(dst, exist_ok=True)
frames = [Image.open(f).convert('RGB') for f in sorted(glob.glob(os.path.join(src, 'anim_*.ppm')))]
q = [fr.quantize(colors=96, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE) for fr in frames]
q[0].save(os.path.join(dst, 'demo.gif'), save_all=True, append_images=q[1:], duration=67, loop=0, optimize=True, disposal=1)
