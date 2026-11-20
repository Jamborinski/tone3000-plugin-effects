#!/usr/bin/env python3
"""Generate C++ amp-circuit coefficient functions from the tone-stack model files.

Porting rules (machine-wide AGENTS.md): no attribution in generated code;
plain C++ (no JUCE in the generated math); double precision; zero allocation.
"""
import os
import re
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "tonestack-models")

MODELS = [
    ("ftmb", "Fender/FenderTMB.js", None, "Ftmb"),
    ("ftb", "Fender/FenderTB.js", "Fender/FenderTMB.js", "Ftb"),
    ("5f6a", "Fender/Bassman5F6A.js", None, "Bassman5F6A"),
    ("brwn", "Fender/Brownface.js", None, "Brownface"),
    ("5e3b", "Fender/Deluxe5E3Bright.js", None, "Deluxe5E3Bright"),
    ("5e3n", "Fender/Deluxe5E3Normal.js", "Fender/Deluxe5E3Bright.js", "Deluxe5E3Normal"),
    ("5d8", "Fender/Twin5D8.js", None, "Twin5D8"),
    ("5e2", "Fender/Princeton5E2.js", None, "Princeton5E2"),
    ("5f2a", "Fender/Princeton5F2A.js", None, "Princeton5F2A"),
    ("fpjr", "Fender/ProJunior.js", None, "ProJunior"),
    ("6g7", "Fender/Bandmaster6G7.js", None, "Bandmaster6G7"),
    ("eser", "Fender/ESeries.js", None, "ESeries"),
    ("mars", "misc/Marshall.js", "Fender/Bassman5F6A.js", "Marshall"),
    ("vox", "misc/Vox.js", None, "Vox"),
    ("hwtt", "misc/HiwattDR.js", None, "HiwattDR"),
    ("hwcp", "misc/HiwattCP.js", None, "HiwattCP"),
    ("dmbj", "Dumble/DumbleJazz.js", None, "DumbleJazz"),
    ("dmbr", "Dumble/DumbleRock.js", None, "DumbleRock"),
    ("bht5", "misc/BlackstarHT5.js", None, "BlackstarHT5"),
    ("bone", "misc/BoneRay.js", None, "BoneRay"),
    ("crte", "misc/Crate.js", None, "Crate"),
    ("drz", "misc/DrZ.js", None, "DrZ"),
    ("aria", "misc/Aria.js", None, "Aria"),
    ("bnch", "misc/Bench.js", None, "Bench"),
    ("fram", "misc/FramusMidControl.js", None, "FramusMidControl"),
    ("mig60", "misc/SovtekMIG60.js", None, "SovtekMIG60"),
    ("mig100h", "misc/SovtekMIG100H.js", None, "SovtekMIG100H"),
    ("tilt", "misc/Tilt.js", None, "Tilt"),
    ("neve", "misc/NeveShelvingHiLo.js", None, "NeveShelvingHiLo"),
]

ctrl_defaults = {}

TAPER_RE = re.compile(r"Tapers\[['\"]?(\w+)['\"]?\]|Tapers\.(\w+)")


def read(path):
    with open(f"{ROOT}/{path}") as f:
        return f.read()


def extract_block(src, start_marker):
    i = src.index(start_marker)
    i = src.index("{", i)
    depth = 0
    j = i
    while True:
        if src[j] == "{":
            depth += 1
        elif src[j] == "}":
            depth -= 1
            if depth == 0:
                return src[i + 1:j]
        j += 1


def parse_components(defn):
    m = re.search(r"components:\s*\{(.*?)\}\s*,", defn, re.S)
    out = {}
    for k, v in re.findall(r"([A-Za-z][A-Za-z0-9]*):\s*([\d.eE+-]+)", m.group(1)):
        out[k] = v
    return out


def parse_controls(defn):
    # The controls block closes at 6-space indent (inner entries are deeper).
    m = re.search(r"controls:\s*\{([\s\S]*?)\n\s{6}\}", defn)
    cbody = m.group(1)
    out = []
    for km in re.finditer(r"([A-Z][A-Z0-9]*):\s*(\{[^{}]*\}|Tapers\.\w+|Tapers\[['\"]\w+['\"]\])", cbody):
        name = km.group(1)
        val = km.group(2)
        tm = TAPER_RE.search(val)
        taper = (tm.group(1) or tm.group(2)) if tm else None
        reverse = "reverse" in val
        out.append((name, taper, reverse))
    return out, parse_control_defaults(cbody)


def parse_control_defaults(cbody):
    out = {}
    for km in re.finditer(r"([A-Z][A-Z0-9]*):\s*\{[^{}]*?default:\s*([\d.]+)", cbody, re.S):
        out[km.group(1)] = float(km.group(2))
    return out


def parse_body(path, parent):
    src = read(parent or path)
    body = extract_block(src, "calculateCoefficients")
    # Destructure list (flat names).
    dnames = []
    dm = re.search(r"const \{(.*?)\}\s*=\s*this\.\w+\(controlValues\);", body, re.S)
    if dm:
        for line in dm.group(1).splitlines():
            line = line.split("//")[0].strip().rstrip(",")
            if not line:
                continue
            if ":" in line:  # NAME: [A, B]  (single slot: NAME: [A])
                nm, pair = line.split(":")
                items = [x.strip() for x in pair.strip("[] ").split(",")]
                dnames.append((nm.strip(), items[0], items[1] if len(items) > 1 else None))
            else:
                dnames.append((line, None, None))
    # All const/var/let X = expr; in order.
    stmts = re.findall(r"(const|var|let)\s+([A-Za-z0-9_]+)\s*=\s*(.+?);", body)
    # return [[...], [...]]  (or: return [numCoeffs, denCoeffs] built earlier)
    rm = re.search(r"return\s*\[\s*\[([^\]]+)\]\s*,\s*\[([^\]]+)\]\s*\]", body, re.S)
    if rm:
        num_names = [x.strip() for x in rm.group(1).split(",") if x.strip()]
        den_names = [x.strip() for x in rm.group(2).split(",") if x.strip()]
    else:
        num_names = split_array_body(body, "const numCoeffs = [")
        den_names = split_array_body(body, "const denCoeffs = [")
    return dnames, stmts, num_names, den_names


def split_array_body(body, marker):
    """Top-level comma split of the bracket block after `marker`."""
    i = body.index(marker)
    i = body.index("[", i)
    depth = 0
    j = i
    while True:
        if body[j] == "[":
            depth += 1
        elif body[j] == "]":
            depth -= 1
            if depth == 0:
                break
        j += 1
    inner = body[i + 1:j]
    parts, d, cur = [], 0, []
    for ch in inner:
        if ch in "([":
            d += 1
        elif ch in ")]":
            d -= 1
        if ch == "," and d == 0:
            parts.append("".join(cur))
            cur = []
        else:
            cur.append(ch)
    if cur:
        parts.append("".join(cur))
    return [p.strip() for p in parts if p.strip()]


def taper_cxx(taper):
    if taper == "Linear":
        return "taperLinear("
    m = re.match(r"(\d+)([AC])", taper)
    p = float(m.group(1)) / 100.0
    if m.group(2) == "A":
        return f"taperLog({p:.2f}, "
    return f"taperRevLog({p:.2f}, "


def gen_brownface(mid, path, cname):
    """Line-based transform for the tap-split body (if/else, var hoisting)."""
    src = read(path)
    defn = extract_block(src, "static definition()")
    body = extract_block(src, "calculateCoefficients")
    comps = parse_components(defn)
    ctrls, _ = parse_controls(defn)
    rm = re.search(r"return\s*\[\s*\[([^\]]+)\]\s*,\s*\[([^\]]+)\]\s*\]", body, re.S)
    num_names = [x.strip() for x in rm.group(1).split(",") if x.strip()]
    den_names = [x.strip() for x in rm.group(2).split(",") if x.strip()]
    allnames = num_names + den_names

    out = []
    out.append(f"CircCoeffs compute{cname}(double bass, double mid, double treb) {{")
    # Fixed components; the controls' full values are mutable (the body
    # reassigns them to the effective resistances).
    ctrl_names = {n for n, _, _ in ctrls}
    for nm in comps:
        if nm in ctrl_names:
            out.append(f"  double {nm} = {comps[nm]};")
        else:
            out.append(f"  const double {nm} = {comps[nm]};")
    # Map controls to params: name-based (RB→bass, RM→mid, RT→treb) for
    # unique control names, position-based for duplicates (eser, vox).
    name_to_param = {"RB": "bass", "RM": "mid", "RT": "treb"}
    from collections import Counter
    name_counts = Counter(n for n, _, _ in ctrls if n != "RV")
    has_dupes = any(c > 1 for c in name_counts.values())
    tone_idx = 0
    for (name, taper, reverse) in ctrls:
        if name == "RV":
            continue
        if has_dupes:
            # Position-based: 1st tone pot → bass, 2nd → treb, 3rd → mid
            posnames = ["bass", "treb", "mid"]
            pos = posnames[tone_idx % 3]
        else:
            pos = name_to_param.get(name, "bass")
        tone_idx += 1
        tf = taper_cxx(taper)
        out.append(f"  const double {name}t = {tf}{pos});")
    # The body reassigns the full pot values; hoist the result variables.
    out.append("  double " + ", ".join(allnames) + ";")
    for raw in body.splitlines():
        s = raw.strip()
        if not s:
            continue
        if s.startswith("//"):
            continue
        if s.startswith("let {") or s.startswith("const {"):
            continue  # component destructure (already emitted)
        if "getControlTaperedValues" in s:
            continue
        if s.startswith("return") or s.startswith("[") or s == "];":
            continue
        if s.startswith("let "):
            names = s[4:].rstrip(";").split(",")
            out.append("  double " + ", ".join(x.strip() for x in names) + ";")
            continue
        s = re.sub(r"\bc\.([A-Z][A-Z0-9]*)", r"\1t", s)
        m = re.match(r"(?:const|var)\s+([A-Za-z0-9_]+)\s*=\s*(.*);", s)
        if m:
            if m.group(1) in allnames:
                out.append(f"  {m.group(1)} = {m.group(2)};")
            else:
                out.append(f"  const double {m.group(1)} = {m.group(2)};")
            continue
        if s.startswith("if (") or s.startswith("} else {") or s == "else {":
            out.append("  " + s)
            continue
        if s == "}":
            out.append("  " + s)
            continue
        m = re.match(r"([A-Za-z0-9_]+)\s*=\s*(.*);", s)
        if m:
            out.append(f"  {m.group(1)} = {m.group(2)};")
            continue
        raise ValueError(f"brownface: unparsed line {s!r}")
    out.append("  CircCoeffs c;")
    out.append(f"  c.n = {len(num_names)};")
    for k, nm in enumerate(num_names):
        out.append(f"  c.num[{k}] = {nm};")
    for k, dm2 in enumerate(den_names):
        out.append(f"  c.den[{k}] = {dm2};")
    out.append("  return c;")
    out.append("}")
    out.append("")
    return "\n".join(out)


def gen_model(mid, path, parent, cname):
    src = read(path)
    defn = extract_block(src, "static definition()")
    # Spread subclasses ({...Parent.definition(), id: ...}) inherit the
    # components/controls block they don't redeclare.
    pdefn = extract_block(read(parent), "static definition()") if parent else ""
    comps = parse_components(defn if "components:" in defn else pdefn)
    global ctrl_defaults
    ctrls, ctrl_defaults = parse_controls(defn if "controls:" in defn else pdefn)
    dnames, stmts, num_names, den_names = parse_body(path, parent)

    ctrl_names = {n for n, _, _ in ctrls}
    # Destructured pair assignments: NAME: [A, B] -> A = N*t, B = N - A.
    pairs = {nm: (a, b) for nm, a, b in dnames if a is not None}
    # Single-slot pairs take only the first (proportion) value.
    single = {nm for nm, a, b in dnames if a is not None and b is None}

    out = []
    out.append(f"CircCoeffs compute{cname}(double bass, double mid, double treb) {{")
    out.append("  // Fixed components (a control's full pot value keeps the")
    out.append("  // <name>full spelling so the body's <name> stays free).")
    for nm in comps:
        if nm in ctrl_names:
            out.append(f"  const double {nm}full = {comps[nm]};")
        else:
            out.append(f"  const double {nm} = {comps[nm]};")
    # Control mapping by NAME: RB→bass, RM→mid, RT→treb; RV skipped.
    name_to_param = {"RB": "bass", "RM": "mid", "RT": "treb"}
    for (name, taper, reverse) in ctrls:
        if name == "RV":
            pos = f"{ctrl_defaults.get(name, 0.5):g}"
        else:
            pos = name_to_param.get(name, "bass")
        tf = taper_cxx(taper)
        out.append(f"  const double {name}t = {tf}{pos});")
        if name in pairs:
            a, b = pairs[name]
            if reverse:
                out.append(f"  const double {a} = {name}full * (1.0 - {name}t);")
            else:
                out.append(f"  const double {a} = {name}full * {name}t;")
            if b is not None:
                out.append(f"  const double {b} = {name}full - {a};")
        else:
            if reverse:
                out.append(f"  const double {name}2 = {name}full * (1.0 - {name}t);")
                out.append(f"  const double {name}1 = {name}full - {name}2;")
            else:
                out.append(f"  const double {name}2 = {name}full * {name}t;")
                out.append(f"  const double {name}1 = {name}full - {name}2;")
            out.append(f"  const double {name} = {name}2;")
    # c.X tapered references (Brownface style).
    body_has_c = any("c." in e for _, _, e in stmts)
    for _, var, expr in stmts:
        e = expr
        if body_has_c:
            e = re.sub(r"\bc\.([A-Z][A-Z0-9]*)", r"\1t", e)
        out.append(f"  const double {var} = {e};")
    out.append("  CircCoeffs c;")
    out.append(f"  c.n = {len(num_names)};")
    for k, nm in enumerate(num_names):
        out.append(f"  c.num[{k}] = {nm};")
    for k, dm2 in enumerate(den_names):
        out.append(f"  c.den[{k}] = {dm2};")
    out.append("  return c;")
    out.append("}")
    out.append("")
    return "\n".join(out)


HEADER = '''#include "effects/amphead/AmpHeadAmpCircuits.h"
#include <cstring>


namespace {
constexpr double kDzLo = 0.08;
constexpr double kDzHi = 0.06;
constexpr double kBreak = 0.60;

double taperLogP(double p, double x, double dzLo, double dzHi) {
  const double ar = 1.0 - dzLo - dzHi;
  if (x <= dzLo) return 0.0;
  if (x >= 1.0 - dzHi) return 1.0;
  const double im = (0.5 - dzLo) / ar;
  const double yb = p * kBreak / im;
  const double s1 = yb / kBreak;
  const double s2 = (1.0 - yb) / (1.0 - kBreak);
  const double t = (x - dzLo) / ar;
  return t < kBreak ? t * s1 : (t - kBreak) * s2 + yb;
}

}  // namespace

double taperLinear(double x) {
  if (x <= kDzLo) return 0.0;
  if (x >= 1.0 - kDzHi) return 1.0;
  return (x - kDzLo) / (1.0 - kDzLo - kDzHi);
}

double taperLog(double p, double x) { return taperLogP(p, x, kDzLo, kDzHi); }

double taperRevLog(double p, double x) {
  // Mirror of the A taper with the dead zones swapped.
  return 1.0 - taperLogP(p, 1.0 - x, kDzHi, kDzLo);
}

'''


def main():
    outdir = sys.argv[1].rsplit("/", 1)
    base = outdir[1]
    prefix = outdir[0] + "/"
    fams = {
        "AmpHeadAmpCircuitsGen1.cpp":
            {"ftmb", "ftb", "5f6a", "brwn", "5e3b", "5e3n", "5d8",
             "5e2", "5f2a", "fpjr", "6g7", "eser"},
        "AmpHeadAmpCircuitsAmps.cpp":
            {"mars", "vox", "hwtt", "hwcp", "dmbj", "dmbr", "bht5",
             "bone", "crte", "drz", "aria", "bnch", "fram", "mig60",
             "mig100h"},
        "AmpHeadAmpCircuitsOther.cpp": {"tilt", "neve"},
    }
    buckets = {k: [] for k in fams}
    dispatch = []
    for mid, path, parent, cname in MODELS:
        if mid == "brwn":
            code = gen_brownface(mid, path, cname)
        else:
            code = gen_model(mid, path, parent, cname)
        for k, ids in fams.items():
            if mid in ids:
                buckets[k].append(code)
                break
        dispatch.append(f'  if (!std::strcmp(id, "{mid}")) {{ out = compute{cname}(bass, mid, treb); return true; }}')
    # Main file: tapers + dispatcher only.
    main_parts = [HEADER]
    main_parts.append("bool computeCircuit(const char* id, double bass, double mid,\n"
                      "                    double treb, CircCoeffs& out) {\n")
    main_parts.extend(dispatch)
    main_parts.append("  return false;\n}\n")
    with open(prefix + "AmpHeadAmpCircuits.cpp", "w") as f:
        f.write("\n".join(main_parts))
    print("wrote", prefix + "AmpHeadAmpCircuits.cpp")
    for fname, codes in buckets.items():
        p = prefix + fname
        with open(p, "w") as f:
            f.write('#include "effects/amphead/AmpHeadAmpCircuits.h"\n\n\n')
            f.write("\n".join(codes))
        print("wrote", p, f"({len(codes)} circuits)")


    # Generate the activeBands mask array from the tone-stack control names.
    mask_lines = []
    for mid, path, parent, cname in MODELS:
        model_text = read(path)
        defn = extract_block(model_text, "static definition()")
        pdefn = extract_block(read(parent), "static definition()") if parent else ""
        # Merge parent + child controls (child overrides parent by name).
        merged = {}
        for src in (pdefn, defn):
            if not src:
                continue
            try:
                ctrls, _ = parse_controls(src)
                for (name, _, _) in ctrls:
                    merged[name] = True
            except Exception:
                pass
        mask = 0
        for name in merged:
            if name == "RB":
                mask |= 1
            elif name == "RM":
                mask |= 2
            elif name == "RT":
                mask |= 4
        mask_lines.append(f'  {{"{mid}", {mask}}},')
    masks_header = (
        '// AUTO-GENERATED by tools/gen_amp_circuits.py — do not edit.\n'
        '#ifndef AMPHEAD_CIRCUIT_MASKS_H\n'
        '#define AMPHEAD_CIRCUIT_MASKS_H\n\n'
        'namespace t3k::amphead {\n\n'
        'struct CircuitMask { const char* id; int mask; };\n'
        'static const CircuitMask kCircuitMasks[] = {\n'
        + "\n".join(mask_lines) + "\n};\n\n"
        '}  // namespace t3k::amphead\n\n'
        '#endif\n'
    )
    masks_path = prefix + "AmpHeadCircuitMasks.h"
    with open(masks_path, "w") as f:
        f.write(masks_header)
    print(f"wrote {masks_path} ({len(mask_lines)} circuits)")


if __name__ == "__main__":
    main()
