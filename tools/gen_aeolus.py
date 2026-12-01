#!/usr/bin/env python3
"""Generate app/src/main/cpp/aeolus/AeolusInstrument.inc from the Aeolus stops.

    python tools/gen_aeolus.py

Aeolus builds its organ from an instrument definition (third_party/aeolus-stops
/Aeolus/definition): keyboards, divisions of ranks, and groups of interface
elements -- stops, couplers, tremulants -- each with the two actions Aeolus
sends its audio thread to switch it off and on (Model::read_instr). The node
needs those elements as PARAMETERS, by name, the moment it is constructed --
before any file on the tablet has been read -- so this reads the definition,
and the stop names from each .ae0 header, here, and writes the layout as C++.
What stays on the tablet is the sound: the .ae0 files the waves are computed
from. Rerun it whenever the aeolus-stops submodule moves.

A parameter is named "<group> <label>": "I Principal 8", "II Rohrflöte 8" --
the stop name as its .ae0 has it (UTF-8, '$' where Aeolus' panel breaks the
line), couplers and tremulants by the label the definition gives them.
"""
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
STOPS = ROOT / "third_party" / "aeolus-stops"
# The three instruments the stops define; the first is the one a new organ is.
INSTRUMENTS = ["Aeolus", "Aeolus1", "Aeolus2"]
OUT = ROOT / "app" / "src" / "main" / "cpp" / "aeolus" / "AeolusInstrument.inc"

NKEYBD = 8      # global.h: a stop that follows its division uses keyboard bit NKEYBD


def c_string(s):
    """A C string literal, UTF-8, escaped."""
    out = []
    for ch in s.encode("utf-8"):
        if ch in (0x22, 0x5C):
            out.append("\\" + chr(ch))
        elif 32 <= ch < 127:
            out.append(chr(ch))
        else:
            out.append("\\%03o" % ch)
    return '"' + "".join(out) + '"'


def stop_name(ae0):
    head = (STOPS / ae0).read_bytes()[:128]
    if not head.startswith(b"AEOLUS"):
        sys.exit(f"gen_aeolus: {ae0} is not an Aeolus stop")
    raw = head[32:64].split(b"\0")[0]
    try:
        name = raw.decode("utf-8")          # the 0.4.0 stops are UTF-8 ("Rohrflöte")
    except UnicodeDecodeError:
        name = raw.decode("latin-1")
    # '$' is where Aeolus' panel breaks the label; a word hyphenated across it is one word.
    name = name.replace("-$", "").replace("$", " ")
    return re.sub(r"\s+", " ", name).strip()


def parse(instrument):
    """One instrument's definition: keyboards, divisions (with ranks), groups (with elements)."""
    lines = (STOPS / instrument / "definition").read_text(encoding="utf-8").splitlines()
    keybds, divs, groups = [], [], []
    tuning = (440.0, 3)
    cur_div = cur_group = None
    for raw in lines:
        if not raw.startswith("/"):
            continue
        cmd, *args = raw.split()
        if cmd in ("/manual/new", "/pedal/new"):
            keybds.append((args[0], cmd == "/pedal/new"))
        elif cmd == "/tuning":
            tuning = (float(args[0]), int(args[1]))
        elif cmd == "/divis/new":
            cur_div = {"label": args[0], "keybd": int(args[1]) - 1, "asect": int(args[2]) - 1,
                       "ranks": [], "swell": False, "trem": None}
            divs.append(cur_div)
        elif cmd == "/divis/end":
            cur_div = None
        elif cmd == "/rank":
            cur_div["ranks"].append((args[0], int(args[1]), args[2]))
        elif cmd == "/swell":
            cur_div["swell"] = True
        elif cmd == "/tremul" and cur_div is not None:
            cur_div["trem"] = (float(args[0]), float(args[1]))
        elif cmd == "/group/new":
            cur_group = {"label": args[0], "elems": []}
            groups.append(cur_group)
        elif cmd == "/group/end":
            cur_group = None
        elif cmd == "/stop":
            k, d, r = int(args[0]) - 1, int(args[1]) - 1, int(args[2]) - 1
            kk = NKEYBD if k < 0 else k
            label = stop_name(divs[d]["ranks"][r][2])
            cur_group["elems"].append((label, (6 << 24) | (r << 16) | (d << 8) | kk,
                                       (7 << 24) | (r << 16) | (d << 8) | kk))
        elif cmd == "/coupler":
            k, d = int(args[0]) - 1, int(args[1]) - 1
            cur_group["elems"].append((args[3], (4 << 24) | (d << 8) | k, (5 << 24) | (d << 8) | k))
        elif cmd == "/tremul" and cur_group is not None:
            d = int(args[0]) - 1
            cur_group["elems"].append((args[2], (16 << 24) | (d << 8) | 0, (16 << 24) | (d << 8) | 1))
    elems = [(f"{g['label']} {label}", a0, a1) for g in groups for label, a0, a1 in g["elems"]]
    names = [e[0] for e in elems]
    dup = {n for n in names if names.count(n) > 1}
    if dup:
        sys.exit(f"gen_aeolus: {instrument}: element names repeat: {sorted(dup)}")
    return {"name": instrument, "keybds": keybds, "divs": divs, "elems": elems, "tuning": tuning}


def main():
    insts = [parse(i) for i in INSTRUMENTS]
    if any(i["keybds"] != insts[0]["keybds"] for i in insts):
        sys.exit("gen_aeolus: the instruments do not share their keyboards -- MANUAL would mean different things")
    # The node's elements: every instrument's, in order of first appearance. A
    # parameter an instrument does not have does nothing while it is loaded.
    union = []
    for i in insts:
        for n, _, _ in i["elems"]:
            if n not in union:
                union.append(n)

    rev = subprocess.run(["git", "-C", str(STOPS), "rev-parse", "--short=10", "HEAD"],
                         capture_output=True, text=True).stdout.strip() or "unknown"
    o = [
        "// GENERATED by tools/gen_aeolus.py -- do not edit; rerun it when third_party/aeolus-stops moves.",
        f"// From aeolus-stops {rev}: {', '.join(INSTRUMENTS)} (each <name>/definition) and the .ae0 headers",
        "// (Fons Adriaensen, GPL-2-or-later). The layouts of the organs; their sound is computed on the device.",
        "const Keyboard kKeyboards[] = {",
    ]
    o += [f"    {{{c_string(l)}, {'true' if p else 'false'}}}," for l, p in insts[0]["keybds"]]
    o += ["};"]
    for k, i in enumerate(insts):
        o += [f"// --- {i['name']}", f"const Rank kRanks{k}[] = {{"]
        for di, d in enumerate(i["divs"]):
            for pan, dl, f in d["ranks"]:
                o.append(f"    {{{di}, '{pan}', {dl}, {c_string(f)}}},")
        o += ["};", f"const Divis kDivisions{k}[] = {{"]
        for d in i["divs"]:
            tf, tm = d["trem"] if d["trem"] else (4.0, 0.3)
            o.append(f"    {{{c_string(d['label'])}, {d['keybd']}, {d['asect']}, {'true' if d['swell'] else 'false'}, "
                     f"{'true' if d['trem'] else 'false'}, {tf}f, {tm}f}},")
        o += ["};", "// \"<group> <label>\", and the actions for off and on (Model::read_instr; Audio::proc_queue).",
              f"const Element kElements{k}[] = {{"]
        for n, a0, a1 in i["elems"]:
            o.append(f"    {{{c_string(n)}, 0x{a0:08x}u, 0x{a1:08x}u}},")
        o += ["};"]
    o += ["const Instrument kInstruments[] = {"]
    for k, i in enumerate(insts):
        o.append(f"    {{{c_string(i['name'])}, {i['tuning'][0]}f, {i['tuning'][1]}, kRanks{k}, std::size(kRanks{k}), "
                 f"kDivisions{k}, std::size(kDivisions{k}), kElements{k}, std::size(kElements{k})}},")
    o += ["};", "// Every instrument's elements, in order of first appearance: the node's parameters.",
          "const char* const kAllElements[] = {"]
    o += [f"    {c_string(n)}," for n in union]
    o += ["};"]
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text("\n".join(o) + "\n", encoding="utf-8", newline="\n")
    for i in insts:
        print(f"  {i['name']}: {len(i['divs'])} divisions, {sum(len(d['ranks']) for d in i['divs'])} ranks, "
              f"{len(i['elems'])} elements, temperament {i['tuning'][1]}")
    print(f"{OUT.relative_to(ROOT)}: {len(insts)} instruments, {len(union)} elements in all, from aeolus-stops {rev}")


if __name__ == "__main__":
    main()
