"""Small, read-only PE32/PE32+ import and section audit. No developer shell required."""
import hashlib
import struct
from pathlib import Path


def audit(path):
    data = Path(path).read_bytes()

    def fields(offset, fmt):
        return struct.unpack_from("<" + fmt, data, offset)

    nt, = fields(60, "I")
    if data[:2] != b"MZ" or data[nt:nt+4] != b"PE\0\0":
        raise ValueError("invalid PE signature")
    machine, count, size = fields(nt+4, "HH12xH")
    opt = nt + 24
    magic, = fields(opt, "H")
    if magic not in (0x10b, 0x20b):
        raise ValueError("invalid optional header")
    directories = opt + (112 if magic == 0x20b else 96)
    entries, = fields(directories-4, "I")
    if directories + entries*8 > opt + size:
        raise ValueError("truncated directory")
    sections = []
    for i in range(count):
        name, _, rva, length, start = fields(opt+size+40*i, "8sIIII")
        if start+length > len(data):
            raise ValueError("truncated section")
        sections.append(dict(name=name.rstrip(b"\0").decode(), rva=rva, bytes=length,
                             offset=start, sha256=hashlib.sha256(data[start:start+length]).hexdigest()))

    def offset(rva, length):
        for section in sections:
            delta = rva - section["rva"]
            if 0 <= delta and delta + length <= section["bytes"]:
                return section["offset"] + delta
        raise ValueError("unmapped RVA")

    def imports(index, width, pos):
        if index >= entries:
            return []
        rva, length = fields(directories+index*8, "II")
        if not (rva or length):
            return []
        names = []
        for j in range(length // width):
            row = offset(rva+j*width, width)
            if not any(data[row:row+width]):
                return sorted(names)
            if index == 13 and fields(row, "I")[0] != 1:
                raise ValueError("unsupported delay import descriptor")
            name = offset(fields(row+pos, "I")[0], 1)
            end = data.index(b"\0", name, name+512)
            if name == end:
                raise ValueError("empty import")
            names.append(data[name:end].decode("ascii").lower())
        raise ValueError("unterminated import table")

    return dict(name=Path(path).name, exe_bytes=len(data), sha256=hashlib.sha256(data).hexdigest(),
                machine={0x8664: "x64", 0xaa64: "arm64", 0x14c: "x86"}.get(machine, hex(machine)),
                imports=imports(1, 20, 12), delay=imports(13, 32, 4), sections=sections)
