"""skinlib.py - helpers shared by the ECHOSCAPE skin builders (order-preserving JSON for the MPC's
skin parser, component builders, and the gen_ui pipeline that adds a hand-made PERFORM tab)."""
import json
import os
import shutil
import subprocess
import sys
import tempfile


class Obj(list):
    """A JSON object kept as (key, value) pairs: the MPC relies on key order and duplicate keys."""


def load_pairs(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f, object_pairs_hook=lambda pairs: Obj(pairs))


def dump_pairs(value, indent=0):
    pad = "  " * indent
    if isinstance(value, Obj):
        if not value:
            return "{}"
        return "{\n" + ",\n".join("%s  %s: %s" % (pad, json.dumps(k), dump_pairs(v, indent + 1)) for k, v in value) + "\n" + pad + "}"
    if isinstance(value, list):
        if not value:
            return "[]"
        return "[\n" + ",\n".join("%s  %s" % (pad, dump_pairs(v, indent + 1)) for v in value) + "\n" + pad + "]"
    return json.dumps(value)


def get(obj, key):
    for k, v in obj:
        if k == key:
            return v
    raise KeyError(key)


def setk(obj, key, value):
    for i, (k, v) in enumerate(obj):
        if k == key:
            obj[i] = (k, value)
            return
    obj.append((key, value))


def O(*pairs):
    return Obj(list(pairs))


def bounds(x, y, w, h, focus="No", hide=False):
    return O(("version", 1), ("acceptsHWFocus", focus), ("showWhenDataModelInvalid", "Hide" if hide else "Show"),
             ("whenVisible", "Always"), ("boundsType", "Absolute"), ("bounds", "%d %d %d %d" % (x, y, w, h)))


def entry(name, wtype, data, b, remap=None):
    return O(("version", 2),
             ("componentData", O(("version", 1), ("name", name), ("type", wtype), ("data", data))),
             ("handle remapping", O(("version", 1), ("map", [O(("key", k), ("value", v)) for k, v in (remap or [])]))),
             ("bounds", b))


def text_style(height, colour, just="horizontallyCentred verticallyCentred", style="SemiBold", case="Original"):
    return O(("version", 1), ("font", O(("version", 1), ("name", "Titillium Web"), ("style", style), ("height", float(height)))),
             ("colour", colour), ("justification", just), ("case", case))


def label_value(name, handle, x, y, w, h, height=22, colour="fff6eeff", just="horizontallyCentred verticallyCentred"):
    return entry(name, "Label", O(("version", 1), ("textStyle", text_style(height, colour, just)), ("type", "Value"), ("handleName", handle)),
                 bounds(x, y, w, h, hide=True))


def label_text(name, text, x, y, w, h, height=20, colour="ff8f7cab", just="left verticallyCentred"):
    return entry(name, "Label", O(("version", 1), ("textStyle", text_style(height, colour, just, "Regular", "Upper Case")),
                                  ("type", "Text"), ("handleName", "Invalid"), ("text", text)), bounds(x, y, w, h))


def image(name, path, x, y, w, h):
    return entry(name, "Image", O(("version", 2), ("imageType", "Regular"), ("colour", "0"), ("image", path)), bounds(x, y, w, h))


def toggle(name, handle, on_img, off_img, x, y, w, h):
    data = O(("version", 2), ("onImage", on_img), ("offImage", off_img), ("buttonId", 1), ("numButtonsInGroup", 1),
             ("handleName", handle), ("gestureBehaviour", "Instant"))
    return entry(name, "Button", data, bounds(x, y, w, h))


def xypad(name, xh, yh, img, x, y, w, h):
    return entry(name, "XYPad", O(("version", 1), ("xPositionHandle", xh), ("yPositionHandle", yh), ("image", img)), bounds(x, y, w, h))


def tab(name, comps, colour):
    root = O(("version", 2), ("actions", []),
             ("backgroundData", O(("version", 1), ("focussed", O(("version", 1), ("colour", colour), ("image", ""))),
                                  ("unfocussed", O(("version", 1), ("colour", colour), ("image", ""))))),
             ("ignoreMousePresses", False), ("disableCoarseDataWheel", False), ("componentsData", comps))
    return O(("version", 1), ("tabName", name), ("fnKeyIndex", 0), ("fnKeySubIndex", 0), ("componentDefinition", root), ("qlinkBoundsData", []))


def control(p, bipolar=()):
    if p["kind"] == "bool":
        return {"param": p["name"], "widget": "switch"}
    c = {"param": p["name"], "widget": "knob"}
    if p["kind"] == "choice":
        c["overlay"] = "menu"
    if p["kind"] != "choice":
        c["polarity"] = "bipolar" if p["name"] in bipolar else "unipolar"
    return c


def build(project, sdk, pages, fn, perform, perform_qlinks, make_images, dynamic, theme, out=None, basic=False, bipolar=()):
    """pages: [(tab name, [param names])]; fn: tab name -> (fn key, sub index);
    perform(params) -> tab Obj; perform_qlinks: 16 param names for the PERFORM tab."""
    params_path = os.path.join(project, "build", "params.json")
    if not os.path.exists(params_path):
        sys.exit("build/params.json not found: run  python tools/build.py <project> --target native  first")
    data = json.load(open(params_path))
    for p in data["params"]:
        if p["name"] in dynamic:
            p["kind"], p["choices"] = "int", []
    params = data["params"]
    by = {p["name"]: p for p in params}
    ui = {"kit": {"theme": theme["kit"], "accent": theme["accent"]}, "qlinkGroups": "rows",
          "pages": [{"name": n, "controls": [control(by[c], bipolar) for c in cs]} for n, cs in pages],
          "style": {"background": theme["background"], "text": theme["text"], "muted": theme["muted"]}}
    tmp = tempfile.mkdtemp()
    patched = os.path.join(tmp, "params.json"); json.dump(data, open(patched, "w"))
    ui_path = os.path.join(tmp, "ui.json"); json.dump(ui, open(ui_path, "w"), indent=1)
    shutil.copy(ui_path, os.path.join(project, "ui.json"))
    gen = os.path.join(tmp, "skins")
    subprocess.check_call([sys.executable, os.path.join(sdk, "tools", "gen_ui.py"), "--params", patched,
                           "--ui", ui_path, "--out", gen, "--kit-cache", os.path.join(tmp, "kit")])
    tui_path, ql_path = os.path.join(gen, "TUI.json"), os.path.join(gen, "Q-Links.json")
    tui = load_pairs(tui_path)
    tabs = get(get(tui, "pageData"), "tabs")
    names = [get(t, "tabName") for t in tabs]
    shift = 1 if basic else 0
    if not basic:
        tabs.insert(0, perform(params))
    for t in tabs:
        key, sub = fn[get(t, "tabName")]
        setk(t, "fnKeyIndex", key - shift)
        setk(t, "fnKeySubIndex", sub)
    open(tui_path, "w").write(dump_pairs(tui) + "\n")
    index = {p["name"]: p["index"] for p in params}
    ql = load_pairs(ql_path)
    mapping = get(get(ql, "Screen Mode Q-Links"), "map")
    for m in mapping:
        key, sub = fn[names[get(m, "Tab") - 1]]
        setk(m, "Tab", key + 1 - shift)
        setk(m, "SubTab", sub + 1)
    if not basic:
        qlinks = O(*[("Q-Link %d" % (i + 1), index[perform_qlinks[i]]) for i in range(16)])
        mapping.insert(0, O(("Tab", 1), ("SubTab", 1), ("Bank Direction", "RowTopDown"), ("Q-Links", qlinks)))
    open(ql_path, "w").write(dump_pairs(ql) + "\n")
    if not basic:
        make_images(gen)
    dest = os.path.abspath(out or os.path.join(project, "skins"))
    if os.path.exists(dest):
        shutil.rmtree(dest)
    shutil.copytree(gen, dest)
    shutil.rmtree(tmp)
    print("skins written to", dest)
