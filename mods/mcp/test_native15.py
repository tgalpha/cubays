"""Optional local check. Read files only, never start or attach to Cubase."""
import ast
from hashlib import sha256
import os
from pathlib import Path
import re
import struct
import sys
import xml.etree.ElementTree as ET

HERE = Path(__file__).resolve().parent
exe = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(os.environ["ProgramFiles"])/"Steinberg/Cubase 15/Cubase15.exe"
catalog = Path(os.environ["APPDATA"])/"Steinberg/Cubase 15_64/Key Commands.xml"
raw = exe.read_bytes()
assert sha256(raw).hexdigest() == "1e6e740f20f547f548f1f5571970efda9447de8c240f61db3538c799fc454cac"
pe = struct.unpack_from("<I", raw, 60)[0]
assert raw[pe:pe+4] == b"PE\0\0"
sections = struct.unpack_from("<H",raw,pe+6)[0]
headers = pe+24+struct.unpack_from("<H",raw,pe+20)[0]
base = struct.unpack_from("<Q",raw,pe+48)[0]


def data(rva, size):
    for i in range(sections):
        start, length, offset = struct.unpack_from("<III",raw,headers+40*i+12)
        if start <= rva and rva+size <= start+length:
            return raw[offset+rva-start:offset+rva-start+size]
    raise ValueError(hex(rva))


def slot(table, i):
    return struct.unpack("<Q",data(table+8*i,8))[0]-base


def lea(at):
    op = data(at,7)
    assert op[:3] == b"\x48\x8d\x05"
    return at+7+struct.unpack_from("<i",op,3)[0]


for table, name in [(0x5f8d818,"MAudioEvent"),(0x5f99368,"MAudioTrackEvent"),(0x5f99ba0,"MAudioTrack"),
                    (0x5f345a8,"MMidiPitchBend"),(0x5f33fe8,"MMidiController"),(0x61c80f8,"MRemoveCommand")]:
    assert data(lea(slot(table,6)),len(name)+1) == name.encode()+b"\0"
for ctor, pos, table in [(0x3168460,0x4e,0x61c80f8),(0x3168220,0x4e,0x5ff9508),
                         (0x1bb3330,0x32,0x5f33fe8),(0x1bb3b20,0x32,0x5f345a8),(0x1bb0b30,0x20,0x5f32868)]:
    assert lea(ctor+pos) == table
for i, offset in [(27,0x60),(29,0x68),(31,0x70)]:
    assert data(slot(0x5f8d818,i),6) == bytes.fromhex("f20f1041")+bytes([offset,195])
assert slot(0x65cab48,3) == 0x479fa60 and slot(0x65cab48,5) == 0x479fd70
assert slot(0x61c80f8,25) == 0x31685a0 and slot(0x5f345a8,116) == 0x1bb3d60
assert slot(0x5f33fe8,26) == 0x1bacff0
print("PASS Cubase 15.0.20.226 image, constructors, class tables and audio getters")

source = (HERE/"live_midi.cpp").read_text(encoding="utf8")
actions = re.findall(r'\{"(\w+)", "([^"]+)", "([^"]+)"\}',source)
# Cubase writes HTML entities in localized/custom labels. The command IDs
# under test are ASCII. Preserve those other labels as literal text.
tree = ET.fromstring(re.sub(r"&(?!(?:amp|apos|quot|lt|gt);)", "&amp;", catalog.read_text(encoding="utf8")))
commands = set()
for group in tree.iter():
    child = group.find("./list[@name='Commands']")
    name = group.find("./string[@name='Name']")
    if child is not None and name is not None:
        for command in child.findall("./*/string[@name='Name']"):
            commands.add((name.get("value"),command.get("value")))
missing = [(cat, name) for _,cat,name in actions if (cat,name) not in commands]
assert not missing, missing
module = ast.parse((HERE/"server.py").read_text(encoding="utf8"))
annotation = next(n.value for n in module.body if isinstance(n,ast.Assign) and
                  getattr(n.targets[0],"id",None)=="AudioCommand")
ids = ast.literal_eval(annotation.slice)
assert len(ids) == len(actions) == 17 and set(ids) == {x[0] for x in actions}
print("PASS all 17 native command names and categories match Key Commands.xml")
