"""Validate decoded PNG assets, atlas margins and socket registration (Pillow)."""
import json
from pathlib import Path

from PIL import Image

root=Path(__file__).resolve().parents[1]
data=json.loads((root/"hem_13_cleaner_manifest.json").read_text())
with Image.open(root/"assets/faceplate.png") as inp:
    assert list(inp.size)==data["plate_png_size"], inp.size
    plate=inp.convert("RGB")
with Image.open(root/"assets/control_atlas.png") as inp:
    assert list(inp.size)==data["sprite_sheet_size"], inp.size
    a=inp.convert("RGBA")
    m=a.getchannel("A")
    assert m.getpixel((0,0))==0 and m.getpixel((230,145))==255
    for id,(x,y,w,h) in data["sprite_crops"].items():
        assert x>=0 and y>=0 and x+w<=a.width and y+h<=a.height,id
        _min,_max=m.crop((x,y,x+w,y+h)).getextrema()
        assert _min==0 and _max==255,id
    assert all(g<=max(r,b)+70 for r,g,b,o in (a.get_flattened_data() if hasattr(a,"get_flattened_data") else a.getdata()) if o>0),"unexpected opaque green"
W,H=data["plate_design_size"]
levels=[q for q in data["slots"] if q["id"].endswith(".level")]
assert len(levels)==13
for q in levels:
    x,y,w,h=q["xywh"]
    ax=round((x+w/2)*plate.width/W)
    ay=round((y+h/2)*plate.height/H)
    assert max(plate.getpixel((ax,ay)))<36,q["id"]
print("PASS 13 dark strip meter apertures match the faceplate coordinates")
print(f'PASS {len(data["sprite_crops"])} transparent sprite crop boxes; no opaque chroma green')
