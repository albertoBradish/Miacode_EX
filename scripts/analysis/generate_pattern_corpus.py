#!/usr/bin/env python3
"""Build synthetic, non-song Simai fixtures for the supplied pattern registry.

The registry is design data. A fixture is not evidence that a community name
is recognized, or that any proposed cabinet-specific trick is implemented.
Only Python's standard library is used. Outputs must stay in this workspace.
"""
from __future__ import annotations
import argparse
import csv
import hashlib
import json
from pathlib import Path
import re

SOURCE = Path(__file__).resolve().parents[2]
WORKSPACE = SOURCE.parent
REGISTRY = SOURCE / "tools/hand_order_patterns/registry.csv"

# Each body deliberately encodes the stated structure; aliases share a motif
# only where the registry itself says they do. Community fingerprints with no
# coordinate/rhythm definition have no fabricated positive fixture.
BODIES = {
    "T01": "{16}1,5,1,5,1,5,1,5,",
    "T02": "{16}" + "2,6," * 24,
    "T03": "{16}3,7,3,7,3,7,3,7,3,7,",
    "T04": "{16}1,5,2,6,3,7,4,8,",
    "T05": "{16}1,2,3,4,5,6,",
    "T06": "{16}1,3,5,3,1,3,5,3,",
    "T07": "{16}1,4,1,5,1,6,1,7,",
    "T08": "{16}2,5,2,7,2,5,2,7,",
    "T09": "{16}1,5,2,6,3,7,4,8,1,5,",
    "T10": "{16}1,3,5,7,1,3,5,7,1,3,5,7,",
    "T11": "{16}1,6,3,8,2,5,4,7,",
    "T12": "{16}1,4,,7,2,6,,3,8,5,2,",
    "T13": "{16}4,4,4,4,4,4,",
    "T14": "{16}2,2,,6,6,6,,3,3,3,3,",
    "T15": "{16}" + "5," * 16,
    "T16": "{16}" + "2/7," * 8,
    "T17": "{32}1/8,1/8,,,3/6,3/6,",
    "T18": "{32}1/5,1/5,,2/6,2/6,,3/7,3/7,,4/8,4/8,",
    "T19": "{4}1/5,3/7,",
    "T20": "{8}2/6,2/6,2/6,2/6,",
    "T21": "{8}1/4,2/6,3/8,4/7,1/6,2/5,",
    "T22": "{8}1,2/6,3,4/8,5,2/7,",
    "T23": "{8}1,3/6,2,4/7,5/8,1,3,",
    "T24": "{8}1/5,1/6,2/6,2/7,3/7,",
    "T25": "{8}1/4,1/5,1/6,1/7,1/8,",
    "T26": "{8}8,1,2,3,4,",
    "T27": "{16}6,7,8,1,",
    "T28": "{32}1,2,3,4,5,",
    "T29": "{32}2,3,4,5,4,3,2,",
    "T30": "{16}1,2,3,4,5,6,7,8,1,",
    "T31": "{8}1,2,{16}3,4,{32}5,6,7,{16}8,1,{8}2,",
    "T32": "{16}1/5,2/6,3/7,4/8,5/1,6/2,",
    "T33": "{32}" + "1,2,3,4,5,6,7,8," * 3,
    "T34": "{8}1,4,6,2,7,3,",
    "T35": "{12}1,5,2,6,3,7,",
    "T36": "{12}1,,5,2,,6,3,,7,",
    "T37": "{12}2,,8,6,,3,1,,7,",
    "T38": "{8},1,,5,,2,,6,,3,",
    "T39": "{16}4,4,,,4,4,,,4,4,,,",
    "T40": "{16}1,3,4,6,8,7,5,2,",
    "T41": "{16}1,2,3,,5,6,7,,1,2,3,",
    "T42": "{16}1,5,1,5,{12}2,,6,3,,7,",
    "T43": "{32}2/7,2/7,,3/8,3/8,,4/1,4/1,",
    "S01": "{4}1-5[4:1],1,,",
    "S02": "{8}2-6[4:1],2,2,,",
    "S03": "{4}3-7[4:1]~[head=r;track=0:l],3~r,,",
    "S04": "{4}1-4[4:1],1-5[4:1],1-6[4:1],,,",
    "S05": "{4}2-6[4:1],4-8[4:1],6-2[4:1],,,",
    "S06": "{4}1-4[4:1],5-8[4:1],1-3[4:1],5-7[4:1],,,",
    "S07": "{4}1-5[4:1],5-1[4:1],,,",
    "S08": "{4}2-6[4:1],6-2[4:1],2-6[4:1],,,",
    "S09": "{4}1-4[4:1]-7[4:1],,,,,",
    "S10": "{8}1-4[4:1],1-5[4:1],1-6[4:1],,,,,",
    "S11": "{4}1-4[4:1]*-6[4:1],,,",
    "S12": "{8}1-5[4:1],3,5,,",
    "S13": "{4}1-5[0.2##1.0]/3-7[0.6##1.0],,,,",
    "S14": "{4}2-6[2.0##0.5],,,,,,",
    "S15": "{4}1-5[4:1]/3-7[2:1],,,,",
    "S16": "{4}4-8[1:2],,,,,,,,,,,",
    "S17": "{4}5-1[16:1],,,",
    "S18": "{4}1-5[4:1],,,",
    "S19": "{4}1-5[4:1],2-6[4:1],3-7[4:1],4-8[4:1],,,",
    "S20": "{4}1>4[4:1],,,",
    "S21": "{4}1p5[4:1],,,5q1[4:1],,,",
    "S22": "{4}1V35[4:1],,,",
    "S23": "{4}1s5[4:1],,,5z1[4:1],,,",
    "S24": "{4}1w5[4:1],,,",
    "S25": "{4}1-4[4:1]/5-8[4:1],,,",
    "S26": "{4}1>4[4:1]/8<5[4:1],,,",
    "S27": "{4}1-5[4:1]/3-7[4:1],,,",
    "S28": "{4}1-5[4:1]/1-5[4:1],,,",
    "S29": "{4}2-6[4:1]~[head=l;track=0:l]/7-3[4:1]~[head=r;track=0:r],,,",
    "S30": "{4}1-5[4:1],2-6[4:1],3-7[4:1],4-8[4:1],5-1[4:1],,,",
    "S31": "{4}1>3[4:1],3>5[4:1],5>7[4:1],7>1[4:1],,,",
    "S32": "{4}1-5[2:1]/7h[1:1],,,,,",
    "S33": "{8}2-6[2:1],,,4,5,4,,,,",
    "S34": "{4}1-5[2:1],,B3,,",
    "S35": "{8}1-5[2:1],,3-7[2:1],,5-1[2:1],,,,,",
    "S36": "{8}1-5[2:1],,1,1,1,,,,",
    "S37": "{8}6-2[4:1],1,,,,",
    "S38": "{8}1-5[2:1],,,3-7[4:1],,,,,",
    "S39": "{4}1>4[4:1]~[head=r;track=0:l]/8<5[4:1]~[head=l;track=0:r],,,",
    "S40": "{4}1-5[0.1##0.6],3-7[0.7##0.6],5-1[0.3##0.6],,,,,",
    "S41": "{16}1-5[2:1],,,,8,7,6,5,4,3,,,,",
    "H01": "{8}7h[1:1],2,3,2,3,2,",
    "H02": "{8}6h[2:1],1,2,1,",
    "H03": "{4}7h[1:1]/1-5[2:1],,,,,",
    "H04": "{4}2h[1:1]/7h[1:1],,,,,",
    "H05": "{8}1h[8:1],2h[8:1],3h[8:1],4h[8:1],",
    "H06": "{4}2h[1:1]~l/7h[1:1]~r,,,,,",
    "H07": "{16}1h[32:1]/5h[32:1],2h[32:1]/6h[32:1],3h[32:1]/7h[32:1],",
    "H08": "{4}5h[2:1],,5-1[0##0.5],,,",
    "U01": "{16}A1,B6,,E3,C,D7,B2,,A5,",
    "U02": "{32}B1,B2,B3,B4,B5,",
    "U03": "{16}B1,B2,B3,B4,B5,B6,B7,B8,B1,",
    "U04": "{16}C,C,C,C,B1,B1,",
    "U05": "{8}B1/5,2,B6/7,4,B3,8,",
    "U06": "{4}1-5[2:1],B3,B4,,,",
    "U07": "{4}B7h[1:1],1,B2,2,B3,",
    "U08": "{4}B1/B5,B2/B4/C,",
    "U09": "{8}1-5[2:1],,C,,B5,,,,",
    "U10": "{8}1-5[4:1],B3,1/5-1[4:1],B7,5/1-5[4:1],B3,1,,,,",
    "U11": "{4}B1h[1:1]/1-5[2:1],,,,,",
    "A01": "{8}2~l,7~r,3~l,8~r,4~l,1~r,",
    "A02": "{4}1-5[4:1]~[head=r;track=0:l],,,",
    "A03": "{8}1~r,2~r,4~r,5~l,6~l,8~l,",
    "A04": "{16}1~l,3~r,5~l,7~r,2~l,6~r,",
    "A05": "{4}2~l/7~r,3~l/6~r,",
    "A06": "{4}3~l,6~r,2~l,7~r,",
    "A07": "{8}6h[1:1]~l,1~r,2~r,3~r,",
    "A08": "{32}6~l,7~l,8~l,1~l,",
    "A09": "{8}1-5[2:1]~[head=r;track=0:l],2~r,3~r,2~r,,,,",
    "A10": "{16}2~r,2~r,2~r,2~r,2~r,2~r,",
    "A11": "{32}1~r,2~r,3~r,4~r,",
    "A12": "{64}1,2,1,2,",
    "A13": "{4}1-5[4:1],,,",
    "A14": "{4}2p6[4:1],,,",
    "A15": "{8}1-5[2:1],,1,1,,,,",
    "A16": "{8}1-5[2:1],,C,5,1,,,,",
    "A17": "{8}3-7[2:1],,C,,B7,,,,",
    "A18": "{32}1~r,2~r,3~r,4~r,5~r,6~r,7~r,8~r,1~r,",
    "A19": "{16}1~r,2~r,3~r,4~r,5~l,6~l,7~l,8~l,",
    "A20": "{16}1~l,2~r,3~l,4~r,5~l,6~r,7~l,8~r,",
    "A21": "{4}1-5[4:1]~[head=r;track=0:l],1-4[4:1]~[head=r;track=0:l],1-6[4:1]~[head=r;track=0:l],,,",
    "N01": "{8}1-5[4:1],3,1/5-1[4:1],7,5/1-5[4:1],3,1,,,,",
    "N02": "{4}1<6[4:1],2<7[4:1],3<8[4:1],4<1[4:1],,,",
    "N03": "{4}2-6[4:1]~[head=r;track=0:l],6-2[4:1]~[head=l;track=0:r],3-7[4:1]~[head=r;track=0:l],,,",
    "N04": "{4}1p5[4:1]/5q1[4:1],3>7[4:1]/7>3[4:1],1p5[4:1]/5q1[4:1],,,",
    "N05": "{4}1>4[4:1]/8<5[4:1],2p6[4:1]/7q3[4:1],1>4[4:1]/8<5[4:1],,,",
    "N06": "{8}1-4[4:1],1-5[4:1],,,1-6[4:1],1-5[4:1],,,,,",
    "N07": "{32}1/8,2,3,4,4/5,6,7,8,1/8,",
    "N08": "{16}1,2,,,5,6,,,3,4,,,",
    "N09": "{16}2,7,3,8,1,6,4,7,2,5,",
    "N10": "{32}1/5,2,3,3/7,4,5,5/1,6,7,",
    "N16": "{16}1,2,3,4,5,,2,3,4,5,6,,5,6,7,,",
    "N19": "{4}7h[1:2]/1-5[4:1],5-1[4:1],1-5[4:1],,,,,",
    "N20": "{16}1,1,,,5,5,,,2,2,,,6,6,,,",
    "N21": "{16}2h[32:1]/6h[32:1],3h[32:1]/7h[32:1],4h[32:1]/8h[32:1],",
    "G01": "{16}" + "1,5,2,6,3,7,4,8," * 16,
    "G02": "{4}1,5,2,6,{32}1,2,3,4,5,6,7,8,{4}3,7,",
    "G03": "{16}" + "1/5,2,3/7,4,5/1,6,7/3,8," * 8,
    "G04": "{4}1,5,2,6,3,7,{32}1,2,3,4,5,6,7,8,1,2,3,4,",
    "G05": "{32}1,2,3,4,5,6,7,8,{4}1,5,2,6,",
    "G06": "{16}1b,5b,2b/6b,3b,7b,4b/8b,",
    "G07": "{12}1,,5,{20}2,,,6,{16}3,7,,4,",
    "G08": "{24}1/5,,,5,1,,,5,,1,5,,,,1/5,,,5,1,,,5,,1,5,",
    "G09": "{8}1-5[2:1],3,(90)5,7,(270)2,6,4,8,",
    "G10": "{32}" + "1,5," * 16,
    "G11": "{16}" + "1,3,5,7,2,4,6,8," * 12,
    "G12": "{16}7h[1:1]/1-5[2:1],2,B3,4,3,B2,2,1,,,,",
    "G13": "{8}6h[1:1]/1-5[2:1],2,B3,3,2,B4,,,,",
    "G14": "{16}1,5,2,6,3,7,,,,3,7,4,8,5,1,,,,",
    "G15": "{8}1p5[1:1]/3q7[1:1],2-6[1:1],4-8[1:1],,,,,,,,,",
    "G16": "{8}1,5,2,6,{1},,,,,,,,3,7,",
    "G17": "{16}" + "1,5,2,6," * 24,
    "G18": "{4}1-5[1:1]/3-7[1:1],,,,,5-1[1:1]/7-3[1:1],,,,,",
    "G19": "{8}1,{16}2,{32}3,{12}4,{24}5,{8}6,{16}7,{32}8,",
    "G20": "{4}1,5,2,6,{32}1,2,3,4,5,6,7,8,{4}3,7,4,8,",
    "G21": "{4}1,5,{32}1,2,3,4,{4}2,6,3,7,{32}5,6,7,8,{4}4,8,",
    "G22": "{16}1,5,1,5,{1},,,,,,,, {16}2,3,4,5,{1},,,,,,,,",
    "G23": "{16}" + "1,4,6,3," * 6,
    "G24": "{32}1,2,3,4,5,6,7,8,{4}1,5,2,6,3,7,{32}8,7,6,5,4,3,2,1,",
    "G25": "{8}1,5,{64}2,3,4,5,6,7,{8}3,7,",
}

PENDING = {
    "N11": "J形只给出近似外观，缺少可复现的轨迹序列与容差。",
    "N12": "需要原型局部坐标与节奏标注。",
    "N13": "需要原型局部坐标与节奏标注。",
    "N14": "泛称无唯一指纹；N02仅覆盖其明确子结构。",
    "N15": "未确认唯一动作定义。",
    "N17": "特定折线缺少轨迹图坐标样本。",
    "N18": "归属与原型局部坐标待核验。",
    "N22": "整体风格无法伪造成单个局部正例。",
}
MECHANISM = {"A12", "A13", "A14", "A15"}
BPMS = (90, 150, 210, 270)

def timing(body: str, bpm: float):
    """Comma-grid clock for section maps; musical parsing is verified by C++."""
    subdivision, second = 4, 0.0
    for cell in body.split(",")[:-1]:
        for match in re.finditer(r"\((\d+(?:\.\d+)?)\)|\{(\d+)\}", cell):
            if match.group(1):
                bpm = float(match.group(1))
            else:
                subdivision = int(match.group(2))
        second += 240.0 / bpm / subdivision
    return second

def equal_seconds(body: str, bpm: int) -> str:
    # Lower BPM and double every subdivision. Explicit wait/duration seconds
    # freeze slide timing, including default one-beat waits, before conversion.
    current_bpm = float(bpm)
    def convert(match):
        nonlocal current_bpm
        raw = match.group(0)
        if raw.startswith("("):
            current_bpm = float(raw[1:-1]); return f"({current_bpm / 2:g})"
        if raw.startswith("{"):
            return "{" + str(int(raw[1:-1]) * 2) + "}"
        signature = raw[1:-1]
        # Do not touch hand-order annotation containers.
        if "=" in signature:
            return raw
        if "##" in signature:
            wait, duration = signature.split("##")
            use_bpm = current_bpm
            if "#" in duration:
                tempo, duration = duration.split("#"); use_bpm = float(tempo)
            seconds = fraction_seconds(duration, use_bpm)
            return f"[{float(wait):.12g}##{seconds:.12g}]"
        use_bpm = current_bpm
        if "#" in signature:
            tempo, signature = signature.split("#"); use_bpm = float(tempo)
        seconds = fraction_seconds(signature, use_bpm)
        # Hold durations have no wait, identified from the character before '['.
        before = body[match.start() - 1:match.start()]
        if before == "h":
            return f"[{use_bpm:g}#{signature}]" if ":" in signature else raw
        return f"[{60 / use_bpm:.12g}##{seconds:.12g}]"
    return re.sub(r"\([\d.]+\)|\{\d+\}|\[[^\]]+\]", convert, body)

def fraction_seconds(signature, bpm):
    if ":" not in signature:
        return float(signature)
    denominator, numerator = map(float, signature.split(":"))
    return 240.0 * numerator / denominator / bpm

def document(title, chart):
    return f"&title={title}\n&artist=Synthetic regression fixtures\n&des=Pattern registry development\n&lv_5=TEST\n&inote_5={chart}\nE\n"

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=WORKSPACE / "exports/pattern_corpus")
    args = parser.parse_args()
    output = args.output.resolve()
    if not output.is_relative_to(WORKSPACE) or output == WORKSPACE:
        parser.error("Output must be a child of this workspace.")
    rows = list(csv.DictReader(REGISTRY.open(encoding="utf-8-sig", newline="")))
    ids = [row["ID"] for row in rows]
    assert len(ids) == len(set(ids))
    assert set(ids) == set(BODIES) | set(PENDING), "Every ID requires an explicit body or pending reason"
    output.mkdir(parents=True, exist_ok=True)
    entries, overview, clock = [], "", 0.0
    for row in rows:
        pattern_id = row["ID"]
        entry = dict(row)
        entry.update(fixture_status="pending_definition" if pattern_id in PENDING else
                     "candidate_attribute" if pattern_id.startswith("A") else
                     "macro_structure" if pattern_id.startswith("G") else
                     "prototype_structure_only" if pattern_id.startswith("N") else "structural_fixture",
                     optimization_status="not_a_name_detector",
                     validation_category="definition_review" if pattern_id in PENDING else
                     "report_only_mechanism" if pattern_id in MECHANISM else
                     "prototype_review" if pattern_id.startswith("N") else
                     "candidate_attribute_review" if pattern_id.startswith("A") else
                     "macro_timing_statistics" if pattern_id.startswith("G") else "native_structure_and_timing",
                     expectation=PENDING.get(pattern_id, row["检测结构 / 候选触发条件"]),
                     policy="Never equate parse/replay success with named-strategy support.", variants=[])
        if pattern_id in PENDING:
            entry["pending_reason"] = PENDING[pattern_id]
            entries.append(entry); continue
        body = BODIES[pattern_id]
        variants = [(f"bpm_{bpm}", f"({bpm}){body}", bpm) for bpm in BPMS]
        # Repeat the actual structure at both tempos, with a clear rest at the
        # boundary. A separate core regression crosses a waiting slide's BPM.
        variable = "(90)" + body + "{1}" + "," * 16 + "(270)" + body
        variants.append(("tempo_change", variable, 90))
        variants.append(("equal_seconds_75", "(75)" + equal_seconds(body, 150), 75))
        for name, chart, bpm in variants:
            relative = Path("isolated") / pattern_id / name / "maidata.txt"
            target = output / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(document(pattern_id + " " + name, chart + "{1},,,,,,,,"), encoding="utf-8", newline="\n")
            item = {"name": name, "path": relative.as_posix(), "initial_bpm": bpm,
                    "grid_seconds": timing(chart, bpm),
                    "sha256": hashlib.sha256(target.read_bytes()).hexdigest()}
            if name == "equal_seconds_75": item["equivalent_to"] = "bpm_150"
            entry["variants"].append(item)
        # Each section ends with 16 whole-note rests, enough for every native
        # duration in this synthetic set; no true chart/audio is imported.
        header = f"|| {pattern_id}: {row['名称（含别名）']} [structure fixture, not name recognition]\n"
        segment = "(150)" + body + "{1}" + "," * 16 + "\n"
        start = len((overview + header).encode("utf-16-le")) // 2
        end = start + len(("(150)" + body).encode("utf-16-le")) // 2
        entry["overview"] = {"start_utf16": start, "end_utf16": end,
                             "start_second": clock, "next_section_second": clock + timing(segment, 150)}
        clock += timing(segment, 150)
        overview += header + segment
        entries.append(entry)
    (output / "overview").mkdir(exist_ok=True)
    (output / "overview/maidata.txt").write_text(document("Pattern registry overview", overview), encoding="utf-8", newline="\n")
    manifest = {"schema": 1, "registry_sha256": hashlib.sha256(REGISTRY.read_bytes()).hexdigest(),
                "registry_entries": len(rows), "structural_entries": len(BODIES), "pending_entries": len(PENDING),
                "overview_offsets_relative_to": "inote_5 value", "bpms": BPMS,
                "equal_seconds_pair": "150 BPM original / 75 BPM double subdivision; absolute slide timing frozen",
                "warning": "Synthetic structure coverage is separate from detector, optimization and cabinet validation.",
                "entries": entries}
    (output / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")
    with (output / "coverage.csv").open("w", encoding="utf-8-sig", newline="") as file:
        keys = ("ID", "名称（含别名）", "fixture_status", "optimization_status", "validation_category", "expectation")
        writer = csv.DictWriter(file, fieldnames=keys, extrasaction="ignore"); writer.writeheader(); writer.writerows(entries)
    print(json.dumps({"output": str(output), "entries": len(rows), "fixtures": len(BODIES) * 6,
                      "pending": sorted(PENDING)}, ensure_ascii=False))

if __name__ == "__main__":
    main()
