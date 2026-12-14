"""Bake the preview's indexed glTF and 1D colour texture into DXIL constants."""
import base64
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys

here = Path(__file__).parent
out = Path(sys.argv[1])
out.mkdir(exist_ok=True,parents=True)
inputs = [here/name for name in ("crystal.gltf","palette.ppm","scene.hlsl","bake.py")]
hashes = {p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in inputs}
model = json.loads(inputs[0].read_text())
raw = base64.b64decode(model["buffers"][0]["uri"].split(",")[1],validate=True)
positions = model["accessors"][0]
indices = model["accessors"][1]
if positions["type"]!="VEC3" or indices["componentType"]!=5121 or indices["count"]!=24:
    raise ValueError("expected indexed crystal fixture")
offset = model["bufferViews"][indices["bufferView"]]["byteOffset"]
stream = [struct.unpack_from("<fff",raw,i*12) for i in raw[offset:]]
texture = inputs[1].read_text().split()
if texture[:4]!=["P3","8","1","255"] or len(texture)!=28:
    raise ValueError("unexpected palette")
colors = [tuple(float(ch)/255 for ch in texture[i:i+3]) for i in range(4,len(texture),3)]


def array(name, entries):
    return "static const float3 "+name+f"[{len(entries)}] = {{\n"+",\n".join(
        "    float3(%g,%g,%g)" % values for values in entries)+"\n};\n"


def write(path, data):
    if not path.exists() or path.read_bytes()!=data:
        path.write_bytes(data)


write(out/"model.hlsli",(array("mesh",stream)+array("ramp",colors)).encode())
header = "#pragma once\n"
for stage in ("vs","ps"):
    target = out/(stage+".dxil")
    subprocess.run([sys.argv[2],"-E",stage,"-T",stage+"_6_0","-WX","-O3","-I",out,
                    "-Fo",target,inputs[2]],check=True)
    data = target.read_bytes()
    hashes[target.name] = hashlib.sha256(data).hexdigest()
    header += "inline constexpr unsigned char "+stage+"Code[]={"+",".join(map(str,data))+"};\n"
write(out/"shaders.h",header.encode())
write(out/"scene.json",json.dumps(hashes,indent=2).encode())
