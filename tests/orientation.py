"""Optional independent JPEG/EXIF oracle. Needs Pillow and the orientation fixture binary."""
from pathlib import Path
from PIL import Image,ImageOps
import subprocess
import sys
import tempfile

source=Image.new("RGB",(96,64))
for y in range(2):
    for x in range(3):
        source.paste((50+x*75,60+y*140,30+x*45+y*38),(32*x,32*y,32*x+32,32*y+32))
with tempfile.TemporaryDirectory() as folder:
    failures=[]
    for orient in range(1,9):
        exif=Image.Exif()
        exif[274]=orient
        path=Path(folder)/f"case-{orient}.jpg"
        out=path.with_suffix(".bin")
        source.save(path,quality=99,subsampling=0,exif=exif)
        with Image.open(path) as original:
            expected=ImageOps.exif_transpose(original)
        size=tuple(map(int,subprocess.check_output([sys.argv[1],path,out]).split()))
        if expected.size!=size:
            raise RuntimeError(f"orientation {orient}: size mismatch")
        actual=Image.frombytes("RGBA",size,out.read_bytes(),"raw","BGRA")
        error=max(abs(a-b) for x in range(16,size[0],32) for y in range(16,size[1],32)
                  for a,b in zip(expected.getpixel((x,y)),actual.getpixel((x,y))))
        print(orient,size,error)
        if error>3:
            failures.append(orient)
    if failures: raise RuntimeError(f"wrong orientation: {failures}")
