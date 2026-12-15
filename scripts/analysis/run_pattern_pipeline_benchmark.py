#!/usr/bin/env python3
"""Serial native three-stage audit of the generated synthetic pattern corpus.

Preserves per-case evidence, rejects mismatched resumes, and never treats a
timeout or missing native report as a successful optimization.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import math
import statistics
import subprocess
import time

WORKSPACE = Path(__file__).resolve().parents[3]


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def save(path, value):
    temporary = path.with_suffix(path.suffix + '.tmp')
    temporary.write_text(json.dumps(value, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    temporary.replace(path)


def summarize(output, completed):
    """Keep operation completion separate from full physical verification."""
    groups, regressions, slowest, loaded = {}, [], [], {}
    for receipt in completed:
        report_path = Path(receipt['report_path'])
        report = json.loads(report_path.read_text(encoding='utf-8')) if report_path.is_file() else {}
        stages = {stage['id']: stage for stage in report.get('stages', [])}
        loaded[(receipt['id'], receipt['variant'])] = stages
        group = groups.setdefault(receipt['variant'], {
            'attempted': 0, 'operations_completed': 0, 'outcomes': {},
            'fully_evaluated': {stage: 0 for stage in ('layout', 'context', 'pattern')},
            'timings_ms': {stage: [] for stage in ('layout', 'context', 'pattern')},
            'context_changed_cases': 0, 'pattern_changed_cases': 0,
            'context_comparable': 0, 'context_improved': 0, 'context_regressed': 0,
            'context_safety_tradeoffs': 0,
            'pattern_comparable': 0, 'pattern_improved': 0, 'pattern_regressed': 0,
            'pattern_safety_tradeoffs': 0,
            'pattern_outcomes': {}})
        group['attempted'] += 1
        outcome = report.get('outcome', 'missing')
        group['outcomes'][outcome] = group['outcomes'].get(outcome, 0) + 1
        group['operations_completed'] += outcome == 'completed' or report.get('main_pipeline_completed', False)
        if not receipt.get('source_preserved', False):
            regressions.append({'id': receipt['id'], 'variant': receipt['variant'],
                                'stage': 'source', 'kind': 'input_hash_changed'})
        total_ms = 0
        for name, stage in stages.items():
            if name not in group['fully_evaluated']:
                continue
            group['fully_evaluated'][name] += stage.get('evaluation', {}).get('complete', False)
            value = stage.get('algorithm_elapsed_ms')
            if isinstance(value, (int, float)) and math.isfinite(value):
                group['timings_ms'][name].append(value)
                total_ms += value
            if stage.get('native_structure_unchanged') is False or stage.get('timing_unchanged') is False:
                regressions.append({'id': receipt['id'], 'variant': receipt['variant'],
                                    'stage': name, 'kind': 'native_invariant_failed'})
        slowest.append({'id': receipt['id'], 'variant': receipt['variant'],
                        'algorithm_total_ms': total_ms, 'report_path': str(report_path)})
        for previous, current in (('layout', 'context'), ('context', 'pattern')):
            before = stages.get(previous, {}).get('evaluation', {})
            after = stages.get(current, {}).get('evaluation', {})
            group[current + '_changed_cases'] += stages.get(current, {}).get('changed_markers', 0) > 0
            if before.get('complete') and not after.get('complete') and current in stages:
                regressions.append({'id': receipt['id'], 'variant': receipt['variant'],
                                    'stage': current, 'kind': 'complete_evaluation_lost'})
            if before.get('complete') and after.get('complete'):
                delta = after['cost'] - before['cost']
                safety_improved = (after['ergonomic_breaks'] < before['ergonomic_breaks'] or
                    (after['ergonomic_breaks'] == before['ergonomic_breaks'] and after['risk'] < before['risk'] - 1e-8))
                group[current + '_comparable'] += 1
                group[current + '_improved'] += delta < -1e-6
                group[current + '_regressed'] += delta > 1e-6 and not safety_improved
                group[current + '_safety_tradeoffs'] += delta > 1e-6 and safety_improved
                if delta > 1e-6:
                    regressions.append({'id': receipt['id'], 'variant': receipt['variant'], 'stage': current,
                                        'kind': 'cost_increased_safety_tradeoff' if safety_improved else 'cost_increased',
                                        'before': before['cost'], 'after': after['cost']})
        pattern = stages.get('pattern', {}).get('pattern_outcome', 'not_run')
        group['pattern_outcomes'][pattern] = group['pattern_outcomes'].get(pattern, 0) + 1
    for group in groups.values():
        for stage, values in group['timings_ms'].items():
            ordered = sorted(values)
            group['timings_ms'][stage] = {'count': len(values), 'median': statistics.median(values) if values else None,
                'p95_nearest_rank': ordered[math.ceil(0.95 * len(ordered)) - 1] if values else None,
                'mean': statistics.mean(values) if values else None, 'max': max(values) if values else None,
                'sum': sum(values)}
    equal_pairs = []
    for (pattern_id, variant), reference in loaded.items():
        if variant != 'bpm_150' or (pattern_id, 'equal_seconds_75') not in loaded:
            continue
        alternate = loaded[(pattern_id, 'equal_seconds_75')]
        for stage in ('layout', 'context', 'pattern'):
            a, b = reference.get(stage, {}), alternate.get(stage, {})
            item = {'id': pattern_id, 'stage': stage,
                    'absolute_timing_equal': (a['absolute_timing_sha256'] == b['absolute_timing_sha256'])
                        if a.get('absolute_timing_sha256') and b.get('absolute_timing_sha256') else None,
                    'annotations_equal': (a['annotation_fingerprint_sha256'] == b['annotation_fingerprint_sha256'])
                        if a.get('annotation_fingerprint_sha256') and b.get('annotation_fingerprint_sha256') else None}
            first, second = a.get('evaluation', {}), b.get('evaluation', {})
            item['both_fully_evaluated'] = bool(first.get('complete') and second.get('complete'))
            item['cost_delta'] = second['cost'] - first['cost'] if item['both_fully_evaluated'] else None
            equal_pairs.append(item)
    summary = {'completed_processes': len(completed), 'grouped_by_variant': groups,
               'review_findings': regressions, 'slowest': sorted(slowest, key=lambda item: item['algorithm_total_ms'], reverse=True)[:30],
               'equal_second_checks': equal_pairs,
               'timing_definition': 'Native algorithm_elapsed_ms; excludes extra evaluation audits, process startup and report I/O outside algorithm callbacks.',
               'interpretation': 'Cost increases and lost complete evaluation require review; incomplete metrics never count as zero or success.'}
    save(output / 'summary.json', summary)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--manifest', type=Path, default=WORKSPACE / 'exports/pattern_corpus/manifest.json')
    parser.add_argument('--executable', type=Path, default=WORKSPACE / 'build/windows_x64/Release/miacode_hand_order_pipeline_audit.exe')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--ids', help='Comma-separated ID subset; omit for every defined ID.')
    parser.add_argument('--variants', help='Comma-separated variant subset; omit for all six.')
    parser.add_argument('--timeout-seconds', type=int, default=300)
    parser.add_argument('--skip-overview', action='store_true')
    parser.add_argument('--resume', action='store_true')
    parser.add_argument('--summarize-only', action='store_true')
    args = parser.parse_args()
    output = args.output.resolve()
    exports = (WORKSPACE / 'exports').resolve()
    if not output.is_relative_to(exports) or output == exports:
        parser.error('Output must be a dedicated directory under this workspace exports/.')
    if args.timeout_seconds < 1:
        parser.error('Timeout must be positive.')
    if args.summarize_only:
        summarize(output, json.loads((output / 'index.json').read_text(encoding='utf-8')))
        return 0
    executable, manifest_path = args.executable.resolve(), args.manifest.resolve()
    if not executable.is_file():
        parser.error('Build the native pipeline audit executable first.')
    manifest = json.loads(manifest_path.read_text(encoding='utf-8'))
    ids = set(args.ids.split(',')) if args.ids else None
    variants = set(args.variants.split(',')) if args.variants else None
    known_ids = {entry['ID'] for entry in manifest['entries']}
    known_variants = {item['name'] for entry in manifest['entries'] for item in entry['variants']}
    if ids and ids - known_ids:
        parser.error('Unknown IDs: ' + ','.join(sorted(ids - known_ids)))
    if variants and variants - known_variants:
        parser.error('Unknown variants: ' + ','.join(sorted(variants - known_variants)))
    cases = []
    for entry in manifest['entries']:
        if not re.fullmatch(r'[A-Za-z0-9_]+', entry['ID']):
            parser.error('Unsafe registry ID.')
        if ids is not None and entry['ID'] not in ids:
            continue
        for item in entry['variants']:
            if not re.fullmatch(r'[A-Za-z0-9_]+', item['name']):
                parser.error('Unsafe variant name.')
            if variants is not None and item['name'] not in variants:
                continue
            source = (manifest_path.parent / item['path']).resolve()
            if not source.is_relative_to(manifest_path.parent):
                parser.error('Fixture must stay under the corpus directory.')
            if digest(source) != item['sha256']:
                raise RuntimeError('Fixture hash mismatch: ' + str(source))
            cases.append({'id': entry['ID'], 'variant': item['name'], 'input': str(source),
                          'input_sha256': item['sha256'], 'initial_bpm': item['initial_bpm']})
    if not args.skip_overview and not ids and not variants:
        source = manifest_path.parent / 'overview/maidata.txt'
        cases.append({'id': 'OVERVIEW', 'variant': 'combined', 'input': str(source),
                      'input_sha256': digest(source), 'initial_bpm': None})
    config = {'schema': 1, 'manifest_sha256': digest(manifest_path),
              'executable': str(executable), 'executable_sha256': digest(executable),
              'timeout_seconds': args.timeout_seconds, 'cases': cases}
    if output.exists() and any(output.iterdir()) and not args.resume:
        parser.error('Nonempty output directory requires --resume; use a fresh path for a different run.')
    output.mkdir(parents=True, exist_ok=True)
    config_path = output / 'run_config.json'
    if args.resume:
        if not config_path.is_file() or json.loads(config_path.read_text(encoding='utf-8')) != config:
            parser.error('Resume requires the same executable, source hashes, case set and timeout.')
    else:
        save(config_path, config)
        save(output / 'machine.json', {'platform': platform.platform(), 'logical_cpus': os.cpu_count(),
                                      'started_utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()),
                                      'timing_policy': 'serial cold native processes; per-stage native timers exclude extra evaluation audits'})
    qt = WORKSPACE / 'toolchains/qt/6.11.1/msvc2022_64'
    runtime = output / 'runtime'
    (runtime / 'temp').mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env.update(PATH=str(qt / 'bin') + os.pathsep + env.get('PATH', ''),
               QT_PLUGIN_PATH=str(qt / 'plugins'), QT_QPA_PLATFORM='offscreen',
               MIACODE_HAND_ORDER_RUNTIME_ROOT=str(runtime), TEMP=str(runtime / 'temp'),
               TMP=str(runtime / 'temp'), TMPDIR=str(runtime / 'temp'),
               QML_DISABLE_DISK_CACHE='1', QT_DISABLE_SHADER_DISK_CACHE='1')
    completed = []
    start = time.monotonic()
    for index, case in enumerate(cases, 1):
        directory = output / 'cases' / case['id'] / case['variant']
        receipt = directory / 'runner.json'
        if receipt.exists() and args.resume:
            result = json.loads(receipt.read_text(encoding='utf-8'))
            if result['input_sha256'] != case['input_sha256']:
                raise RuntimeError('Receipt source mismatch: ' + str(receipt))
            completed.append(result)
            continue
        if directory.exists() and any(directory.iterdir()):
            raise RuntimeError('Incomplete case retained; move it to an evidence directory before resume: ' + str(directory))
        directory.mkdir(parents=True, exist_ok=True)
        save(output / 'progress.json', {'completed': len(completed), 'total': len(cases),
                                       'current': case, 'elapsed_seconds': time.monotonic() - start})
        command = [str(executable), case['input'], '--output-dir', str(directory / 'native'),
                   '--timeout-ms', str(args.timeout_seconds * 1000)]
        case_start = time.monotonic()
        timed_out = False
        with (directory / 'stdout.jsonl').open('wb') as stdout, (directory / 'stderr.log').open('wb') as stderr:
            process = subprocess.Popen(command, cwd=WORKSPACE / 'source', env=env, stdout=stdout, stderr=stderr,
                                       creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
            try:
                exit_code = process.wait(timeout=args.timeout_seconds + 30)
            except subprocess.TimeoutExpired:
                timed_out = True
                process.kill()
                exit_code = process.wait()
        report_path = directory / 'native/report.json'
        report = json.loads(report_path.read_text(encoding='utf-8')) if report_path.is_file() else None
        result = {**case, 'exit_code': exit_code, 'forced_timeout': timed_out,
                  'process_wall_seconds': time.monotonic() - case_start,
                  'source_preserved': digest(Path(case['input'])) == case['input_sha256'],
                  'report_path': str(report_path), 'native_outcome': report.get('outcome') if report else None,
                  'has_report': report is not None}
        save(receipt, result)
        completed.append(result)
        save(output / 'index.json', completed)
        save(output / 'progress.json', {'completed': len(completed), 'total': len(cases),
                                       'last': result, 'elapsed_seconds': time.monotonic() - start})
        print(json.dumps({'completed': index, 'total': len(cases), 'id': case['id'], 'variant': case['variant'],
                          'exit': exit_code, 'outcome': result['native_outcome'],
                          'wall_s': round(result['process_wall_seconds'], 3)}, ensure_ascii=False), flush=True)
    save(output / 'index.json', completed)
    save(output / 'progress.json', {'completed': len(completed), 'total': len(cases), 'finished': True,
                                   'elapsed_seconds': time.monotonic() - start})
    summarize(output, completed)
    return int(any(result['forced_timeout'] or not result['has_report'] or result['exit_code'] != 0
                   or not result['source_preserved'] for result in completed))


if __name__ == '__main__':
    raise SystemExit(main())
