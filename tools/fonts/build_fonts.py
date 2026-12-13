#!/usr/bin/env python3
"""Prepares the 12 built-in font families (ADR-0014).

Downloads the sources from github.com/google/fonts, turns variable fonts into four static styles
(Regular 400, Italic 400, Bold 700, Bold Italic 700), subsets them to Latin + Cyrillic + common symbols
and writes assets/fonts/<Family>-<Style>.ttf plus manifest.json. Needs Python 3 + fontTools.
Usage: build_fonts.py [family-id ...]   (no arguments = all; already built families are skipped unless --force)
"""
import io, json, hashlib, pathlib, sys, urllib.request
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer
from fontTools import subset

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / "assets" / "fonts"
API = "https://api.github.com/repos/google/fonts/contents/ofl/"
RAW = "https://raw.githubusercontent.com/google/fonts/main/ofl/"

FAMILIES = [  # (id, family name, google/fonts folder)
    ("jost", "Jost", "jost"), ("inter", "Inter", "inter"), ("roboto", "Roboto", "roboto"),
    ("opensans", "Open Sans", "opensans"), ("montserrat", "Montserrat", "montserrat"),
    ("ibmplexsans", "IBM Plex Sans", "ibmplexsans"), ("ptsans", "PT Sans", "ptsans"),
    ("ptserif", "PT Serif", "ptserif"), ("lora", "Lora", "lora"), ("merriweather", "Merriweather", "merriweather"),
    ("playfair", "Playfair Display", "playfairdisplay"), ("jetbrainsmono", "JetBrains Mono", "jetbrainsmono"),
]
STYLES = [("Regular", 400, False), ("Italic", 400, True), ("Bold", 700, False), ("BoldItalic", 700, True)]
UNICODES = (list(range(0x20, 0x250)) + list(range(0x300, 0x370)) + list(range(0x400, 0x530)) +
            list(range(0x2000, 0x2070)) + list(range(0x20A0, 0x20D0)) + list(range(0x2100, 0x2150)) +
            list(range(0x2190, 0x2200)) + [0x2212, 0x2248, 0x2260, 0x2264, 0x2265, 0x221E, 0x2022, 0x25A0, 0x25AA,
            0x25CB, 0x25CF, 0x25E6, 0x2610, 0x2611, 0x2612, 0x2713, 0x2714, 0xFB01, 0xFB02])
UKRAINIAN = [0x0404, 0x0406, 0x0407, 0x0490, 0x0454, 0x0456, 0x0457, 0x0491]

def get(url):
    req = urllib.request.Request(url, headers={"User-Agent": "scrolls-build"})
    with urllib.request.urlopen(req, timeout=60) as r:
        return r.read()

def sources(folder):
    listing = json.loads(get(API + folder))
    names = [e["name"] for e in listing if e["name"].endswith(".ttf")]
    var = [n for n in names if "[" in n]
    if var:
        up = [n for n in var if "Italic" not in n][0]
        it = ([n for n in var if "Italic" in n] or [None])[0]
        return {"var": True, "up": up, "it": it}, names
    pick = {}
    for style, _, _ in STYLES:
        cands = [n for n in names if n.replace(".ttf", "").endswith("-" + style) and "Web" in n] or \
                [n for n in names if n.replace(".ttf", "").endswith("-" + style)]
        pick[style] = cands[0] if cands else None
    return {"var": False, **pick}, names

def set_names(font, family, style, weight, italic):
    ribbi = {"Regular": "Regular", "Italic": "Italic", "Bold": "Bold", "BoldItalic": "Bold Italic"}[style]
    name = font["name"]
    for rec in list(name.names):
        if rec.nameID in (1, 2, 3, 4, 6, 16, 17, 21, 22, 25):
            name.removeNames(nameID=rec.nameID)
    ps = (family.replace(" ", "") + "-" + style)
    for pid, eid, lid in ((3, 1, 0x409), (1, 0, 0)):
        name.setName(family, 1, pid, eid, lid)
        name.setName(ribbi, 2, pid, eid, lid)
        name.setName(f"{ps};Scrolls", 3, pid, eid, lid)
        name.setName(f"{family} {ribbi}", 4, pid, eid, lid)
        name.setName(ps, 6, pid, eid, lid)
    os2 = font["OS/2"]
    os2.usWeightClass = weight
    sel = os2.fsSelection & ~(0x01 | 0x20 | 0x40) & ~(1 << 7)  # clear italic, bold, regular, use-typo-metrics kept below
    if italic: sel |= 0x01
    if weight >= 700: sel |= 0x20
    if not italic and weight < 700: sel |= 0x40
    os2.fsSelection = sel | (os2.fsSelection & (1 << 7))
    mac = 0
    if weight >= 700: mac |= 1
    if italic: mac |= 2
    font["head"].macStyle = mac
    if "STAT" in font: del font["STAT"]

def instance(data, weight):
    f = TTFont(io.BytesIO(data))
    if "fvar" not in f:
        return f
    loc = {}
    for a in f["fvar"].axes:
        if a.axisTag == "wght": loc["wght"] = max(a.minValue, min(a.maxValue, weight))
        else: loc[a.axisTag] = a.defaultValue
    return instancer.instantiateVariableFont(f, loc, inplace=False)

def do_subset(font):
    o = subset.Options()
    o.layout_features = ["kern", "liga", "clig", "calt", "ccmp", "locl", "mark", "mkmk", "sups", "subs", "tnum", "lnum", "pnum", "case"]
    o.name_IDs = ["*"]
    o.name_languages = ["*"]
    o.hinting = False
    o.notdef_outline = True
    o.glyph_names = False
    o.legacy_kern = True
    s = subset.Subsetter(o)
    s.populate(unicodes=UNICODES)
    s.subset(font)

def build(fid, family, folder):
    info, names = sources(folder)
    lic = get(RAW + folder + "/OFL.txt") if "OFL.txt" in [n for n in names] or True else b""
    (OUT / "licenses" / f"{family.replace(' ', '')}-OFL.txt").write_bytes(lic)
    out = []
    cache = {}
    for style, weight, italic in STYLES:
        if info["var"]:
            src = info["it"] if italic else info["up"]
            synthetic = src is None
            if synthetic: src = info["up"]
            if src not in cache: cache[src] = get(RAW + folder + "/" + urllib.request.quote(src))
            font = instance(cache[src], weight)
        else:
            src = info[style]
            synthetic = src is None
            if synthetic: src = info["Bold" if weight >= 700 else "Regular"]
            if src not in cache: cache[src] = get(RAW + folder + "/" + src)
            font = TTFont(io.BytesIO(cache[src]))
        set_names(font, family, style, weight, italic)
        do_subset(font)
        path = OUT / f"{family.replace(' ', '')}-{style}.ttf"
        font.save(path)
        cmap = font.getBestCmap()
        data = path.read_bytes()
        out.append({"family": family, "style": style, "weight": weight, "italic": italic, "file": path.name,
                    "source": src, "synthetic_italic": synthetic and italic, "bytes": len(data),
                    "sha256": hashlib.sha256(data).hexdigest(),
                    "ukrainian": all(cp in cmap for cp in UKRAINIAN), "fsType": font["OS/2"].fsType})
    return out

def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    force = "--force" in sys.argv
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / "licenses").mkdir(exist_ok=True)
    mpath = OUT / "manifest.json"
    manifest = json.loads(mpath.read_text(encoding="utf-8")) if mpath.exists() else {"fonts": []}
    for fid, family, folder in FAMILIES:
        if args and fid not in args: continue
        done = [e for e in manifest["fonts"] if e["family"] == family]
        if done and not force:
            print("skip", family); continue
        entries = build(fid, family, folder)
        manifest["fonts"] = [e for e in manifest["fonts"] if e["family"] != family] + entries
        mpath.write_text(json.dumps(manifest, ensure_ascii=False, indent=1), encoding="utf-8")
        print(family, sum(e["bytes"] for e in entries) // 1024, "KB", "UA" if all(e["ukrainian"] for e in entries) else "no-UA")

if __name__ == "__main__":
    main()
