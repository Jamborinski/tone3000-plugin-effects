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
    ("mars", "misc/Marshall.js", "Fender/Bassman5F6A.js", "Mars"),
    ("b45", "misc/MarshallJTM45.js", "Fender/FenderTMB.js", "B45"),
    ("bpex", "misc/Marshall1959.js", "Fender/FenderTMB.js", "Bpex"),
    ("slo", "misc/SoldanoSLO100.js", "Fender/FenderTMB.js", "Slo"),
    ("bgn", "misc/BognerEcstasy.js", "Fender/FenderTMB.js", "Bgn"),
    ("ad15", "misc/OrangeAD15.js", "Fender/FenderTMB.js", "Ad15"),
    ("prn", "Fender/PrincetonAA1164.js", "Fender/FenderTMB.js", "PrincetonAA1164"),
    ("dc30", "misc/MatchlessDC30.js", "Fender/FenderTMB.js", "Dc30"),
    ("p50", "misc/Peavey5150.js", None, "P50"),
    ("rect", "misc/MesaDualRectifierRed.js", None, "Rect"),
    ("svt", "misc/AmpegSVT.js", None, "Svt"),
    ("vox", "misc/Vox.js", None, "VxChime"),
    ("hwtt", "misc/HiwattDR.js", None, "Hwtt"),
    ("hwcp", "misc/HiwattCP.js", None, "Hwcp"),
    ("dmbj", "Dumble/DumbleJazz.js", None, "Dmbj"),
    ("dmbr", "Dumble/DumbleRock.js", None, "Dmbr"),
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
    ("neve", "misc/NeveShelvingHiLo.js", None, "Console73"),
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
    if m is None:
        raise ValueError("components block not found")
    out = {}
    for k, v in re.findall(r"([A-Za-z][A-Za-z0-9]*):\s*([\d.eE+-]+)", m.group(1)):
        out[k] = v
    return out


def parse_controls(defn):
    # The controls block closes at 6-space indent (inner entries are deeper).
    m = re.search(r"controls:\s*\{([\s\S]*?)\n\s{6}\}", defn)
    if m is None:
        raise ValueError("controls block not found")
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
    if m is None:
        raise ValueError(f"unknown taper {taper!r}")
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
    if rm is None:
        raise ValueError("return [num, den] not found in brownface body")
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
    # Control mapping by NAME: RB→bass, RM→mid, RT→treb; RV* skipped.
    name_to_param = {"RB": "bass", "RM": "mid", "RT": "treb"}
    for (name, taper, reverse) in ctrls:
        if name.startswith("RV"):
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
#include <cmath>
#include <cstring>


// Potentiometer tapers.
//
// taperLog: true exponential (audio) taper — the wiper position of a log pot:
// p(x) = (b^x - 1) / (b - 1), with base b chosen so the midpoint (x = 0.5)
// sits at percentage `p` of the pot: b = ((1-p)/p)^2.  x = normalized pot
// position 0..1.
double taperLinear(double x) { return x; }

double taperLog(double p, double x) {
  const double r = (1.0 - p) / p;
  const double b = r * r;
  return (std::pow(b, x) - 1.0) / (b - 1.0);
}

double taperRevLog(double p, double x) {
  // Mirror of the A taper.
  return 1.0 - taperLog(p, 1.0 - x);
}

// Degenerate-corner guard (see computeCircuit below). In the all-pots-min
// corner the log tapers collapse the wiper-to-rail pot sections to exactly
// zero, which makes the ENTIRE numerator polynomial identically zero in some
// model topologies (a mapping artifact of the model equations: every
// numerator monomial carries a wiper section; sibling circuits stay finite
// but attenuated there, -14..-38 dB). computeCircuit detects the all-zero
// numerator and re-evaluates once with each near-zero pot position floored at
// kDegeneratePotFloor. The guard fires ONLY at the enumerated degenerate
// sets (5^3 census x 39 ids), so off-corner results are byte-identical to
// the raw closed forms.

// Floor for the degenerate-corner guard. A numerics choice, NOT a voicing
// choice: the anchored corner shape is epsilon-invariant over [1e-6, 0.05]
// (it converges to the dark-limit shape), and 1e-3 keeps the re-evaluated
// coefficients well-conditioned.
constexpr double kDegeneratePotFloor = 1e-3;

'''


def main():
    outdir = sys.argv[1].rsplit("/", 1)
    base = outdir[1]
    prefix = outdir[0] + "/"
    fams = {
        "AmpHeadAmpCircuitsGen1.cpp":
            {"ftmb", "ftb", "5f6a", "brwn", "5e3b", "5e3n", "5d8",
             "5e2", "5f2a", "fpjr", "6g7", "eser", "prn"},
        "AmpHeadAmpCircuitsAmps.cpp":
            {"mars", "b45", "bpex", "slo", "bgn", "ad15", "dc30", "vox",
             "hwtt", "hwcp", "dmbj", "dmbr", "bht5",
             "bone", "crte", "drz", "aria", "bnch", "fram", "mig60",
             "mig100h"},
        "AmpHeadAmpCircuitsOther.cpp": {"p50", "rect", "svt", "tilt", "neve"},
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
    main_parts.append("namespace {\n\n"
                      "bool dispatchCircuit(const char* id, double bass, double mid,\n"
                      "                     double treb, CircCoeffs& out) {\n")
    main_parts.extend(dispatch)
    main_parts.append("  return false;\n}\n\n"
                      "}  // namespace\n\n")
    main_parts.append(
        "bool computeCircuit(const char* id, double bass, double mid,\n"
        "                    double treb, CircCoeffs& out) {\n"
        "  if (!dispatchCircuit(id, bass, mid, treb, out))\n"
        "    return false;\n"
        "  // Degenerate-corner guard (rationale in the header comment above):\n"
        "  // if the numerator collapsed to all-exactly-zero, floor every pot\n"
        "  // position below the floor and re-evaluate ONCE. The `< floor` form\n"
        "  // (not `== 0`) also covers a nonzero-but-tiny pot whose taper still\n"
        "  // collapses to exactly 0 in floating point. If the re-evaluation is\n"
        "  // still all-zero (census-proven: no current circuit does), leave it.\n"
        "  bool numAllZero = true;\n"
        "  for (int i = 0; i < out.n; ++i) {\n"
        "    if (out.num[i] != 0.0) {\n"
        "      numAllZero = false;\n"
        "      break;\n"
        "    }\n"
        "  }\n"
        "  if (!numAllZero)\n"
        "    return true;\n"
        "  if (bass < kDegeneratePotFloor)\n"
        "    bass = kDegeneratePotFloor;\n"
        "  if (mid < kDegeneratePotFloor)\n"
        "    mid = kDegeneratePotFloor;\n"
        "  if (treb < kDegeneratePotFloor)\n"
        "    treb = kDegeneratePotFloor;\n"
        "  dispatchCircuit(id, bass, mid, treb, out);\n"
        "  return true;\n"
        "}\n")
    with open(prefix + "AmpHeadAmpCircuits.cpp", "w") as f:
        f.write("\n".join(main_parts))
    print("wrote", prefix + "AmpHeadAmpCircuits.cpp")
    for fname, codes in buckets.items():
        p = prefix + fname
        with open(p, "w") as f:
            f.write('#include "effects/amphead/AmpHeadAmpCircuits.h"\n\n\n')
            f.write("\n".join(codes))
        print("wrote", p, f"({len(codes)} circuits)")


    # Generate the activeBands mask array from the actual generated code:
    # check which of (bass, mid, treb) each computeXxx() BODY references.
    mask_lines = []
    for mid, path, parent, cname in MODELS:
        if mid == "brwn":
            code = gen_brownface(mid, path, cname)
        else:
            code = gen_model(mid, path, parent, cname)
        # Extract the function body (after the first '{') to avoid matching
        # the parameter list "double bass, double mid, double treb".
        brace = code.find('{')
        body = code[brace:] if brace >= 0 else code
        mask = 0
        if re.search(r'\bbass\b', body):
            mask |= 1
        if re.search(r'\bmid\b', body):
            mask |= 2
        if re.search(r'\btreb\b', body):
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
