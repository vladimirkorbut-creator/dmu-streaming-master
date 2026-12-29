"""python skin.py art   -> draws the page backgrounds into assets/
python skin.py patch -> takes the generated skin and adds the drop-down fields, the status line and the colour groups (writes skins/)"""
import sys, json, copy, shutil, glob
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFont
H = Path(__file__).parent; SDK = H.parents[1]; A = H / "assets"; sys.path.insert(0, str(SDK / "tools"))
VIOLET, CYAN, CORAL, GREEN, TEXT = "ffc04bf0", "ff27b9e6", "ffff5a72", "ff2fd07a", "fff2f4fa"
KNOBS = {"tone": (CYAN, (4, 7, 8, 22)), "level": (CORAL, (9, 0))}                    # everything else is violet
BARS = {14: (37, "lufs"), 16: (38, "peak"), 15: (39, "lufs"), 17: (40, "limit")}          # read-out parameter: (bar parameter, strip)
READ = (14, 15, 16, 17, 18, 20)                                                       # shown, never touched
GROUPS = [("DMU", VIOLET, 5), ("ELECTRONIC", CYAN, 5), ("HIP-HOP", CORAL, 3), ("SONGS", GREEN, 4), ("UNIVERSAL", "ffffd23c", 4)]   # columns of the Style list
ZONES = {"lufs": (22, 27, 25), "peak": (24, 29, 29), "limit": (8, 16, None)}             # first yellow light, first red light, mark (target / ceiling)
rgb = lambda c: tuple(int(c[i:i + 2], 16) for i in (2, 4, 6))
def font(sz, w="SemiBold"):
    f = sorted(glob.glob(str(SDK / "tools/fonts/*itillium*"))); m = [x for x in f if w.lower() in x.lower()] or f; return ImageFont.truetype(m[0], sz)
def page(heads, fields):
    S = 2; W, Hh = 1280 * S, 628 * S; y, x = np.mgrid[0:Hh, 0:W].astype(np.float32); y /= Hh; x /= W
    a = np.zeros((Hh, W, 3), np.float32) + np.array([20, 23, 35])
    a += (np.clip(1 - np.hypot((x - .32) / .55, (y + .05) / .9), 0, 1) ** 1.5)[..., None] * np.array([44, 16, 62])
    a += (np.clip(1 - np.hypot((x - .72) / .5, (y - 1.05) / .9), 0, 1) ** 1.5)[..., None] * np.array([4, 34, 52])
    im = Image.fromarray(np.clip(a, 0, 255).astype(np.uint8)); ov = Image.new("RGBA", im.size); d = ImageDraw.Draw(ov)
    wide = None in heads
    for i, h in enumerate(heads):
        if h is None: continue
        t, c = h; X = 13 + 320 * i; d.rounded_rectangle((X * S, 6 * S, (X + (618 if wide and i == len(heads) - 2 else 298)) * S, 616 * S), 16 * S, fill=(8, 10, 18, 92), outline=(255, 255, 255, 20), width=S)
        d.rounded_rectangle(((X + 25) * S, 21 * S, (X + 31) * S, 37 * S), 3 * S, fill=rgb(c) + (255,)); d.text(((X + 40) * S, 29 * S), t, font=font(19 * S), fill=rgb(c) + (255,), anchor="lm")
    for y0 in fields:
        d.rounded_rectangle((34 * S, (y0 + 44) * S, 290 * S, (y0 + 98) * S), 12 * S, fill=(52, 38, 78, 255), outline=rgb(VIOLET) + (255,), width=2 * S)
        cx, cy = 268 * S, (y0 + 72) * S; d.polygon([(cx - 8 * S, cy - 5 * S), (cx + 8 * S, cy - 5 * S), (cx, cy + 6 * S)], fill=(255, 255, 255, 255))
    return Image.alpha_composite(im.convert("RGBA"), ov).convert("RGB").resize((1280, 628), Image.LANCZOS)
def button(w, h, cap, c, soft=False):
    S = 3; im = Image.new("RGBA", (w * S, h * S)); d = ImageDraw.Draw(im); f = tuple(int(v * .32) for v in rgb(c)) if soft else rgb(c) if c else (44, 49, 68)
    d.rounded_rectangle((3, 3, w * S - 4, h * S - 4), 12 * S, fill=f + (255,), outline=(rgb(c) if c else (84, 92, 120)) + (255,), width=(3 if soft else 1) * S)
    if cap: d.text((w * S / 2, h * S / 2), cap, font=font(28 * S), fill=(14, 18, 28, 255) if c else (235, 238, 248, 255), anchor="mm")
    return im.resize((w, h), Image.LANCZOS)
def art():
    page([("SELECT", VIOLET), ("CHARACTER", VIOLET), ("TONE", CYAN), ("CONTROL", GREEN)], (45, 196)).save(A / "page1.png")
    im = page([("SETUP", VIOLET), ("LEVELS", GREEN), ("MY PRESETS", CYAN), None], ()); d = ImageDraw.Draw(im)
    d.rounded_rectangle((674, 54, 1250, 122), 12, fill=(24, 52, 70), outline=rgb(CYAN), width=2); d.text((162, 311), "All knobs back to the style", font=font(20, "Regular"), fill=(169, 176, 196), anchor="mm"); im.save(A / "page2.png")
    for n, w, h, cap, c in [("save", 276, 76, "SAVE", GREEN), ("load", 276, 76, "LOAD", CYAN), ("reset", 276, 84, "RESET KNOBS", None), ("quick", 256, 62, "SAVE PRESET", GREEN)]: button(w, h, cap, c).save(A / f"btn_{n}.png")
    lg = Image.open(A / "logo.png").convert("RGBA"); lg.resize((238, 103), Image.LANCZOS).save(A / "logo_s.png")
    button(288, 88, "", None).save(A / "slot_off.png"); button(288, 88, "", CYAN, True).save(A / "slot_on.png")
def cool(p):                                                                          # neutral greys -> blue greys
    im = Image.open(p).convert("RGBA"); a = np.array(im).astype(np.float32); g = a[..., :3]; m = (g.max(-1) - g.min(-1) < 12)[..., None]
    a[..., :3] = np.where(m, np.clip(g * np.array([.96, 1.03, 1.28]), 0, 255), g); Image.fromarray(a.astype(np.uint8)).save(p)
def load(text):                                                                        # overlays need their "version" key twice: keep both
    def pairs(p):
        d = {}
        for k, v in p: d[k + "\u0001" if k in d else k] = v
        return d
    return json.loads(text, object_pairs_hook=pairs)
def dump(o): return json.dumps(o, indent=1).replace("\\u0001", "")
def patch():
    import make_ui_kit as K
    src = next(p for p in (H / "build").glob("*/Plugin Skins")); out = H / "skins"; shutil.rmtree(out, ignore_errors=True); shutil.copytree(src, out)
    for n in ("page1.png", "page2.png", "logo_s.png", "slot_on.png", "slot_off.png", "btn_save.png", "btn_load.png", "btn_quick.png", "btn_reset.png"): shutil.copy(A / n, out)
    for g, (c, _) in KNOBS.items():
        t = H / "build" / ("kit-" + g); only = ["knob_uni", "knob_bi"]
        K.render_kit(str(t), "violet", accent=c, only=only, quiet=True)
        for n in only: shutil.copy(t / (n + ".png"), out / f"{g}_{n}.png")
    t = H / "build/kit-seg"; K.render_kit(str(t), "violet", accent=GREEN, only=["seg2_on"], quiet=True); shutil.copy(t / "seg2_on.png", out / "ab_on.png")   # Compare: green when selected
    for p in out.glob("*.png"):
        if not p.name.startswith(("page", "logo", "slot", "btn", "bar")): cool(p)
    (out / "fader_h_uni.png").unlink(missing_ok=True)
    for n, (ye, re, mk) in ZONES.items():                                             # LED strips: 31 lights, 32 frames
        S = 3; w, h = 248, 40; im = Image.new("RGBA", (w * S, h * S * 32)); d = ImageDraw.Draw(im)
        for f in range(32):
            for i in range(31):
                c = (47, 208, 122) if i < ye else (255, 205, 60) if i < re else (255, 64, 76)
                if i >= f: c = tuple(int(v * .17 + 14) for v in c)
                x = i * 8 * S; d.rounded_rectangle((x + S, (h * f + 10) * S, x + 7 * S, (h * f + 36) * S), 2 * S, fill=c + (255,))
            if mk: x = mk * 8 * S; d.polygon([(x - 5 * S, (h * f + 2) * S), (x + 5 * S, (h * f + 2) * S), (x, (h * f + 8) * S)], fill=(230, 233, 245, 255))
        im.resize((w, h * 32), Image.LANCZOS).save(out / f"bar_{n}.png")
    T = load((out / "TUI.json").read_text()); pd = T["pageData"]; L = pd["componentDefinitions"]["localComponentDefinitions"]; defs = {k["key"]: k["value"] for k in L}
    def clone(old, new, fn):
        if new not in defs: v = copy.deepcopy(defs[old]); fn(v["componentsData"]); defs[new] = v; L.append({"key": new, "value": v})
        return new
    def child(cs, n): return next(c for c in cs if c["componentData"]["name"] == n)
    def strip(g):
        def f(cs):
            for c in cs:
                dt = c["componentData"]["data"]
                if "filmStrip" in dt: dt["filmStrip"] = f"{g}_{dt['filmStrip']}"
        return f
    def field(cs):                                                                     # a drop-down field: the box is in the background
        cs.remove(child(cs, "knob")); child(cs, "name")["bounds"]["bounds"] = "15 4 240 36"; v = child(cs, "value"); v["bounds"]["bounds"] = "23 58 210 36"
        v["componentData"]["data"]["textStyle"]["font"].update(height=25.0, style="SemiBold")
    for tab in pd["tabs"]:
        cs = tab["componentDefinition"]["componentsData"]
        for e in list(cs):
            m = [x["value"] for x in e["handle remapping"]["map"] if x["key"] == "Data"]; ty = e["componentData"]["type"]
            if not m or not m[0].startswith("Parameter "): continue
            n = int(m[0].split()[1])
            if ty == "knobUniMenu" and n in (1, 2): e["componentData"]["type"] = clone(ty, "dropDown", field)
            for g, (_, ps) in KNOBS.items():
                if n in ps and ty in ("knobUni", "knobBi"): e["componentData"]["type"] = clone(ty, f"{g} {ty}", strip(g))
            if n in READ:                                                              # look, do not touch: no knob, no focus, no Q-Link
                bar = BARS.get(n)
                def read(c, bar=bar):
                    c[:] = [child(c, "name"), child(c, "value")]
                    if not bar: v = c[1]; v["bounds"]["bounds"] = "15 46 248 44"; s = v["componentData"]["data"]["textStyle"]; s["justification"] = "left"; s["font"].update(height=34.0, style="SemiBold")
                e["componentData"]["type"] = clone(ty, "readout" if bar else "number", read); defs[e["componentData"]["type"]]["actions"] = []; e["bounds"]["acceptsHWFocus"] = "No"
                if bar:
                    x, y0 = map(int, e["bounds"]["bounds"].split()[:2]); im = copy.deepcopy(e); im["componentData"] = {"version": 1, "name": f"bar {n}", "type": "Image", "data": {"version": 2, "imageType": "FilmStrip", "colour": "0", "image": f"bar_{bar[1]}.png", "numFrames": 32, "handleName": "Data"}}
                    im["handle remapping"]["map"] = [{"key": "Data", "value": f"Parameter {bar[0]}"}]; im["bounds"]["bounds"] = f"{x + 15} {y0 + 46} 248 40"; cs.append(im)
            if n == 11 and ty == "radio2":
                def green(c):
                    for s in c:
                        if s["componentData"]["data"].get("onImage") == "seg2_on.png": s["componentData"]["data"]["onImage"] = "ab_on.png"
                e["componentData"]["type"] = clone(ty, "compare", green)
            if n == 10 and ty == "toggle":
                e["componentData"]["type"] = clone(ty, "toggleStatus", lambda c: c.remove(child(c, "value")))
                l = copy.deepcopy(child(defs["toggle"]["componentsData"], "value")); l["handle remapping"]["map"] = [{"key": "Data", "value": "Parameter 13"}]
                l["componentData"]["name"] = "status"; l["componentData"]["data"]["textStyle"]["colour"] = GREEN; x, y = map(int, e["bounds"]["bounds"].split()[:2]); l["bounds"]["bounds"] = f"{x + 15} {y + 52} 172 42"
                cs.insert(cs.index(e), l)
    import gen_ui as G
    ent = lambda *a: load(G.dump_json(G.entry(*a)))
    pr = lambda i: [("Data", f"Parameter {i}")]
    def lab(n, i, b, sz, c=TEXT, j="left", w="SemiBold"): return ent(n, "Label", G.label_data("Value", c, sz, j, weight=w), b, "No", "Show", "Always", pr(i))
    def push(n, i, b): return ent(n, "Button", G.button_data(f"btn_{n}.png", f"btn_{n}.png", 1, 1), b, "No", "Show", "Always", pr(i))
    SLOT, SAVE, LOAD, NAME, MSG, QUICK, LIST = 23, 24, 25, 29, 30, 31, 32
    have = {r["key"] for r in pd["replacementStrings"]}
    for i, v in [(SLOT, [str(k + 1) for k in range(4)])] + [(i, ["Off", "On"]) for i in (SAVE, LOAD, QUICK, 19)]:
        if f"Parameter {i}" not in have: pd["replacementStrings"].append({"key": f"Parameter {i}", "value": v})
    cs = pd["tabs"][0]["componentDefinition"]["componentsData"]
    cs += [push("quick", QUICK, "994 500 256 62"), lab("message", MSG, "1000 568 256 36", 22.0, "ffffd23c")]
    cs = pd["tabs"][1]["componentDefinition"]["componentsData"]; cs[:] = [c for c in cs if c["componentData"]["name"] != "Reset"]
    cs += [push("reset", 19, "24 204 276 84"), lab("name", NAME, "692 70 540 48", 33.0), lab("message", MSG, "680 138 560 38", 25.0, "ffffd23c"), push("save", SAVE, "668 322 276 76"), push("load", LOAD, "978 322 276 76")]
    for k in range(4):
        x, y = 668 + 298 * (k % 2), 414 + 98 * (k // 2); b = f"{x} {y} 288 88"
        cs += [ent(f"slot {k}", "Button", G.button_data("slot_on.png", "slot_off.png", k, 4), b, "No", "Show", "Always", pr(SLOT)), lab(f"slot name {k}", LIST + k, f"{x + 14} {y + 29} 266 40", 24.0), load(G.dump_json(G.hit_button(f"slot tap {k}", k, 4, b, pr(SLOT))))]
    # Pick-lists drawn by the skin: the MPC's own menu opens empty for plugins, so nothing may open it.
    def strip_menu(o):
        if isinstance(o, dict):
            if isinstance(o.get("actions"), list): o["actions"] = [a for a in o["actions"] if a.get("additionalData") != "menu overlay"]
            for v in o.values(): strip_menu(v)
        elif isinstance(o, list):
            for v in o: strip_menu(v)
    strip_menu(T)
    # A tap on the field takes the whole group on the Q-Links and opens the list.
    defs["dropDown"]["actions"] = [{"version": 1, "onAction": "Mouse Down", "handler": "Q-Link", "handleName": "Data", "additionalData": ""}] + [{"version": 1, "onAction": a, "handler": "Toggle Switch", "handleName": "Open", "additionalData": ""} for a in ("Mouse Down", "Enter Pressed")]
    Image.new("RGBA", (1280, 628), (4, 6, 12, 150)).save(out / "list_dim.png"); names = json.loads((H / "build/params.json").read_text()); names = names["params"] if isinstance(names, dict) else names
    def only(e, *hs): e["bounds"]["version"] = 2; e["bounds"]["additionalInvalidatingHandles"] = list(hs); return e
    def radio(n, on, off, i, cnt, b, par): return ent(n, "Button", G.button_data(on, off, i, cnt), b, "No", "Show", "Always", pr(par))
    cs = pd["tabs"][0]["componentDefinition"]["componentsData"]; top = []
    for k, par, OPEN, ly in ((1, 2, 36, 100), (2, 1, 41, 250)):
        pd["replacementStrings"].append({"key": f"Parameter {OPEN}", "value": ["Off", "On"]})
        for e in cs:
            if e["componentData"]["type"] == "dropDown" and {"key": "Data", "value": f"Parameter {par}"} in e["handle remapping"]["map"]: e["handle remapping"]["map"].append({"key": "Open", "value": f"Parameter {OPEN}"})
        opts = names[par]["choices"]; n = len(opts); vis = f"IndexedEnabling/1/2/Parameter {OPEN}"; w, h, x = 274, 68, 17
        top.append(only(radio(f"dim {k}", "list_dim.png", "list_dim.png", 1, 1, "0 0 1280 628", OPEN), vis))
        if n > 8: place, pw, ph, w = [(c, r) for c, (_, _, q) in enumerate(GROUPS) for r in range(q)], 1246, 72 + h * max(q for *_, q in GROUPS), 238
        else: place, pw, ph = [(0, r) for r in range(n)], w + 16, h * n + 16
        if n > 8: ly = 118; assert len(place) == n
        S = 3; im = Image.new("RGBA", (pw * S, ph * S)); d = ImageDraw.Draw(im); d.rounded_rectangle((0, 0, pw * S - 1, ph * S - 1), 14 * S, fill=(27, 30, 46, 255), outline=rgb(VIOLET) + (255,), width=2 * S)
        if n > 8:
            for c, (t, col, _) in enumerate(GROUPS): d.text(((8 + 246 * c + 16) * S, 34 * S), t, font=font(20 * S), fill=rgb(col) + (255,), anchor="lm")
        im.resize((pw, ph), Image.LANCZOS).save(out / f"list_{k}.png"); top_ = 64 if n > 8 else 8
        top.append(only(load(json.dumps({"version": 2, "componentData": {"version": 1, "name": f"panel {k}", "type": "Image", "data": {"version": 2, "imageType": "Regular", "colour": "0", "image": f"list_{k}.png"}}, "handle remapping": {"version": 1, "map": []}, "bounds": {"version": 1, "acceptsHWFocus": "No", "showWhenDataModelInvalid": "Show", "whenVisible": "Always", "boundsType": "Absolute", "bounds": f"{x} {ly} {pw} {ph}"}})), vis))
        for i, t in enumerate(opts):
            for on in (0, 1):
                im = Image.new("RGBA", (w * S, h * S)); d = ImageDraw.Draw(im); a, _, b = t.partition(" -"); d.rounded_rectangle((2 * S, 2 * S, (w - 2) * S, (h - 2) * S), 9 * S, fill=(118, 48, 158, 255) if on else (38, 42, 62, 255))
                d.text((16 * S, h * S / 2), a, font=font(26 * S), fill=(255, 255, 255, 255), anchor="lm")
                if b: d.text(((w - 16) * S, h * S / 2), "-" + b, font=font(22 * S), fill=(214, 200, 236, 255), anchor="rm")
                im.resize((w, h), Image.LANCZOS).save(out / f"opt{k}_{i}_{on}.png")
            b = f"{x + 8 + 246 * place[i][0]} {ly + top_ + h * place[i][1]} {w} {h}"; top.append(only(radio(f"option {k} {i}", f"opt{k}_{i}_1.png", f"opt{k}_{i}_0.png", i, n, b, par), vis))
            top.append(only(load(G.dump_json(G.hit_button(f"same {k} {i}", 1, 1, b, pr(OPEN)))), vis, f"IndexedEnabling/{i}/{n}/Parameter {par}"))   # the current choice: just close
    cs += top
    L[:] = [k for k in L if k["key"] != "faderUni"]
    Q = json.loads((out / "Q-Links.json").read_text()); free = READ + (19,)
    for m in Q["Screen Mode Q-Links"]["map"]: m["Q-Links"] = {k: -1 if v in free else v for k, v in m["Q-Links"].items()}
    Q["Program Mode Q-Links"] = dict(Q["Screen Mode Q-Links"]["map"][0]["Q-Links"]); (out / "Q-Links.json").write_text(json.dumps(Q, indent=1))
    (out / "TUI.json").write_text(dump(T))
if __name__ == "__main__": art() if sys.argv[1] == "art" else patch()
