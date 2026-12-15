#!/usr/bin/env python3
"""Re-run every recorded regression and both sides of each equal-time case.

Delegates execution and receipt checking to the serial benchmark runner. The
temporary manifest retains original fixture hashes; no input chart is changed.
"""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile

SOURCE = Path(__file__).resolve().parents[2]
WORKSPACE = SOURCE.parent


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--review', type=Path, default=WORKSPACE / 'exports/pattern_pipeline_baseline_20261025/review_cases.json')
    parser.add_argument('--manifest', type=Path, default=WORKSPACE / 'exports/pattern_corpus/manifest.json')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--executable', type=Path, default=WORKSPACE / 'build/windows_x64/Release/miacode_hand_order_pipeline_audit.exe')
    parser.add_argument('--resume', action='store_true')
    args = parser.parse_args()
    args.output = args.output.resolve()
    args.executable = args.executable.resolve()
    review = json.loads(args.review.read_text(encoding='utf-8'))
    manifest_path = args.manifest.resolve()
    if not manifest_path.is_relative_to(WORKSPACE):
        parser.error('Manifest must be inside this workspace.')
    manifest = json.loads(manifest_path.read_text(encoding='utf-8'))
    wanted = {(case['id'], case['variant']) for case in review['context_regressions']}
    for case in review['equal_second_discrepancies']:
        wanted.update((case['id'], variant) for variant in ('bpm_150', 'equal_seconds_75'))
    entries = []
    found = set()
    for original in manifest['entries']:
        variants = [item for item in original['variants'] if (original['ID'], item['name']) in wanted]
        if variants:
            entries.append(dict(original, variants=variants))
            found.update((original['ID'], item['name']) for item in variants)
    if found != wanted:
        parser.error('Review entries not found in manifest: ' + repr(sorted(wanted - found)))
    selected = dict(manifest, entries=entries)
    # The runner requires fixtures beneath the manifest's directory. Only this
    # new temporary metadata file is removed; the original manifest is read-only.
    with tempfile.NamedTemporaryFile(mode='w', encoding='utf-8', newline='\n', suffix='.json',
                                     prefix='review_selection_', dir=manifest_path.parent, delete=False) as stream:
        json.dump(selected, stream, ensure_ascii=False, sort_keys=True)
        temporary = Path(stream.name)
    try:
        command = [sys.executable, '-B', str(SOURCE / 'scripts/analysis/run_pattern_pipeline_benchmark.py'),
                   '--manifest', str(temporary), '--executable', str(args.executable),
                   '--output', str(args.output), '--skip-overview']
        if args.resume:
            command.append('--resume')
        result = subprocess.run(command, cwd=SOURCE, check=False)
        if result.returncode:
            return result.returncode
    finally:
        temporary.unlink()
    summary = json.loads((args.output / 'summary.json').read_text(encoding='utf-8'))
    tradeoffs = [case for case in summary.get('review_findings', [])
                 if case.get('stage') == 'context' and case.get('kind') == 'cost_increased_safety_tradeoff']
    failures = [case for case in summary.get('review_findings', []) if case not in tradeoffs]
    equal = summary.get('equal_second_checks', [])
    unequal = []
    for case in equal:
        pair = []
        for variant in ('bpm_150', 'equal_seconds_75'):
            report = json.loads((args.output / 'cases' / case['id'] / variant / 'native/report.json').read_text(encoding='utf-8'))
            pair.append(next(stage['evaluation'] for stage in report['stages'] if stage['id'] == case['stage']))
        both = all(item.get('complete', False) for item in pair)
        completeness_matches = pair[0].get('complete', False) == pair[1].get('complete', False)
        scores_match = (isinstance(case.get('cost_delta'), (int, float)) and abs(case['cost_delta']) <= 1e-6) if both else all(item.get('cost') is None for item in pair)
        if (not case.get('absolute_timing_equal', False) or not case.get('annotations_equal', False)
                or not completeness_matches or not scores_match or (case['stage'] != 'layout' and not both)):
            unequal.append(case)
    print(json.dumps({'selected_cases': len(wanted), 'review_findings': failures,
                      'context_safety_tradeoffs': tradeoffs, 'equal_time_failures': unequal}, ensure_ascii=False))
    return 1 if failures or unequal else 0


if __name__ == '__main__':
    raise SystemExit(main())
