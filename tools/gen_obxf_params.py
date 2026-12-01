#!/usr/bin/env python3
"""Generate app/src/main/cpp/obxf/ObxfParams.inc from OB-Xf's own sources.

    python tools/gen_obxf_params.py

OB-Xf describes its 104 parameters in two places, both tied to its plugin
layer: `src/parameter/ParameterList.h` (name, range and default, as a chain of
sst ParamMetaData builder calls) and the handler map in
`src/parameter/ParameterCoordinator.h` (which SynthEngine setter takes each).
Neither can be compiled here -- ParameterList.h needs sst-basic-blocks at
OB-Xf's own pin, whose ParamMetadata.h differs from the copy Surge brings, and
the coordinator needs JUCE -- so this reads them and writes one plain table:
the streaming name, the default as the 0..1 value a patch stores, and the
setter. Rerun it whenever the obxf submodule moves.

The builder chain is REPLAYED in order, because the builders interact:
asPercent() and asSemitoneRange() reset the default, and withRange() clamps the
default against the range it replaces (ParamMetadata.h at OB-Xf's pin).

The setters are copied as written. OB-Xf is GPL-3-or-later, as this project is.
"""
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OBXF = ROOT / "third_party" / "obxf" / "src"
OUT = ROOT / "app" / "src" / "main" / "cpp" / "obxf" / "ObxfParams.inc"


def read(p):
    return (OBXF / p).read_text(encoding="utf-8")


def constants():
    """Integer constants from configuration.h, for ranges like withRange(1, MAX_VOICES)."""
    c = {}
    for m in re.finditer(r"constexpr\s+\w+\s+(\w+)\s*\{\s*(-?\d+)\s*\}", read("configuration.h")):
        c[m.group(1)] = int(m.group(2))
    return c


def ids():
    """ID::Name -> its streaming name, from SynthParam.h's `namespace ID`."""
    text = read("parameter/SynthParam.h")
    block = text[text.index("namespace ID"):text.index("} // namespace ID")]
    return dict(re.findall(r'static const std::string (\w+)\{"([^"]+)"\};', block))


def calls(chain):
    """The builder calls of one entry, in order: [(method, argtext)]."""
    out, i = [], 0
    while True:
        m = re.compile(r"\.(\w+)\(").search(chain, i)
        if not m:
            return out
        depth, j = 1, m.end()
        while depth:
            depth += {"(": 1, ")": -1}.get(chain[j], 0)
            j += 1
        out.append((m.group(1), chain[m.end():j - 1]))
        i = j


def number(text, consts):
    t = re.sub(r"(?<=[\d.])f\b", "", text.strip())     # 0.5f, 0.f
    for k, v in consts.items():
        t = re.sub(rf"\b{k}\b", str(v), t)
    return float(eval(t, {"__builtins__": {}}, {}))


def replay(chain, consts):
    """min, max, default and kind after the chain, as ParamMetaData would have them."""
    lo, hi, d, kind = 0.0, 1.0, 0.0, "float"

    def with_range(a, b):
        nonlocal lo, hi, d
        d = min(max(d, lo), hi)        # clamped against the OLD range, as upstream does
        lo, hi = a, b

    for name, args in calls(chain):
        if name == "asFloat":
            kind = "float"
        elif name == "asInt":
            kind = "int"
        elif name in ("asBool", "asOnOffBool"):
            kind, lo, hi = "bool", 0.0, 1.0
        elif name == "withRange":
            a, b = (number(x, consts) for x in args.split(",", 1))
            with_range(a, b)
        elif name == "asPercent":
            with_range(0.0, 1.0)
            d, kind = 0.0, "float"
        elif name == "asSemitoneRange":
            a, b = (number(x, consts) for x in args.split(",", 1))
            with_range(a, b)
            d, kind = 0.0, "float"
        elif name == "asCubicDecibelAttenuation":
            with_range(0.0, 1.0)
            d, kind = 1.0, "float"     # cbrt(1 / 10^(0/20)): 0 dB is 1
        elif name == "withDefault":
            d = number(args, consts)
        elif name.startswith("as") and name not in ("asPercent",):
            sys.exit(f"gen_obxf_params: unknown range builder .{name}() -- teach replay() what it does")
    return lo, hi, d, kind


def helpers(text):
    """The `inline pmd name(...) { return pmd()...; }` helpers some entries start from
    (customPan, customLFOWave, tristateLFOTo): name -> their builder chain."""
    return {m.group(1): m.group(2) for m in
            re.finditer(r"inline pmd (\w+)\([^)]*\)\s*\{.*?return pmd\(\)(.*?);\s*\}", text, re.S)}


def entries(names, consts):
    text = read("parameter/ParameterList.h")
    helper = helpers(text)
    body = text[text.index("ParameterList{"):text.index("};", text.index("ParameterList{"))]
    out = []
    for chunk in re.split(r"\n\s*\{ID::", body)[1:]:
        ident = re.match(r"(\w+)", chunk).group(1)
        start = re.match(r"\w+,\s*(\w+)\(", chunk).group(1)
        if start != "pmd":
            if start not in helper:
                sys.exit(f"gen_obxf_params: {ident} starts from {start}(), which is not a helper I know")
            chunk = helper[start] + chunk          # the helper's chain first, then the entry's own
        lo, hi, d, kind = replay(chunk, consts)
        out.append((ident, names[ident], lo, hi, d, kind))
    return out


def handlers():
    text = read("parameter/ParameterCoordinator.h")
    return dict(re.findall(r"\{(\w+), \[\]\(SynthEngine &s, float v\) \{ ([^}]*) \}\}", text))


def main():
    consts, names, setters = constants(), ids(), handlers()
    rows = entries(names, consts)
    missing = [i for i, *_ in rows if i not in setters]
    if missing:
        sys.exit(f"gen_obxf_params: no setter for {missing}")
    rev = subprocess.run(["git", "-C", str(OBXF.parent), "rev-parse", "--short=10", "HEAD"],
                         capture_output=True, text=True).stdout.strip() or "unknown"
    lines = [
        "// GENERATED by tools/gen_obxf_params.py -- do not edit; rerun it when third_party/obxf moves.",
        f"// From OB-Xf {rev}: src/parameter/ParameterList.h (ranges, defaults) and",
        "// src/parameter/ParameterCoordinator.h (setters). OB-Xf is GPL-3-or-later (Surge Synth Team,",
        "// after discoDSP's OB-Xd and 2DaT's Obxd), as this project is.",
        "//",
        "// { streaming name, default as the 0..1 value a patch stores, real min, real max, kind, setter }",
    ]
    def lit(x):                                   # a C++ float literal: 0.5f, 1.0f, -24.0f
        t = f"{x:.6g}"
        return (t if ("." in t or "e" in t) else t + ".0") + "f"

    for ident, name, lo, hi, d, kind in rows:
        norm = 0.0 if hi == lo else (d - lo) / (hi - lo)
        lines.append(f'{{"{name}", {lit(norm)}, {lit(lo)}, {lit(hi)}, ObxfKind::{kind.capitalize()}, '
                     f"[](SynthEngine &s, float v) {{ {setters[ident]} }}}},")
    OUT.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    print(f"{OUT.relative_to(ROOT)}: {len(rows)} parameters from OB-Xf {rev}")
    synth_param(rev)


SHIM_SYNTHPARAM = OUT.parent / "shim" / "SynthParam.h"


def synth_param(rev):
    """shim/SynthParam.h: OB-Xf's SynthParam.h up to the end of `namespace SynthParam` --
    the streaming names engine/VoiceMatrix.h needs -- without what follows it
    (ObxfParameterFloat, a juce::AudioParameterFloat over sst ParamMetaData at
    OB-Xf's pin), and without the includes only that part needs."""
    text = read("parameter/SynthParam.h")
    start = text.index("namespace SynthParam")
    end = text.index("} // namespace SynthParam") + len("} // namespace SynthParam")
    SHIM_SYNTHPARAM.write_text(
        "// GENERATED by tools/gen_obxf_params.py -- do not edit; rerun it when third_party/obxf moves.\n"
        f"// OB-Xf {rev}, src/parameter/SynthParam.h: the ID and Name namespaces only, verbatim.\n"
        "// engine/VoiceMatrix.h includes \"SynthParam.h\" for the names; the rest of the real file is\n"
        "// the plugin's parameter class and needs JUCE. OB-Xf is GPL-3-or-later, as this project is.\n"
        "#pragma once\n\n#include <string>\n\n" + text[start:end] + "\n",
        encoding="utf-8", newline="\n")
    print(f"{SHIM_SYNTHPARAM.relative_to(ROOT)}: the names, from OB-Xf {rev}")


if __name__ == "__main__":
    main()
