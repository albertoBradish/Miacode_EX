#!/usr/bin/env python3
"""Serial, evidence-preserving triage of the 49 v18 incomplete cases."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import time

WORKSPACE = Path(__file__).resolve().parents[3]


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write(path, value):
    temporary = path.with_suffix('.tmp')
    temporary.write_text(json.dumps(value, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    temporary.replace(path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cases', type=Path, default=WORKSPACE / 'exports/verification_tail_v18_baseline/cases.json')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--executable', type=Path, default=WORKSPACE / 'build/windows_x64/Release/miacode_hand_order_pipeline_audit.exe')
    parser.add_argument('--max-work', type=int, default=300000000)
    parser.add_argument('--timeout-seconds', type=int, default=300)
    parser.add_argument('--keys', help='Comma-separated ID/variant keys.')
    parser.add_argument('--pipeline', action='store_true', help='Run all three stages from original input instead of fixed stage-two labels.')
    parser.add_argument('--legacy', action='store_true')
    args = parser.parse_args()
    output = args.output.resolve()
    if not output.is_relative_to(WORKSPACE / 'exports') or output == WORKSPACE / 'exports':
        parser.error('Output must be a dedicated workspace exports child.')
    if output.exists() and any(output.iterdir()):
        parser.error('Keep earlier evidence; use a new empty output directory.')
    cases = json.loads(args.cases.read_text(encoding='utf-8'))
    keys = set(args.keys.split(',')) if args.keys else None
    if keys:
        known = {item['id'] + '/' + item['variant'] for item in cases}
        if keys - known:
            parser.error('Unknown case keys: ' + repr(sorted(keys - known)))
        cases = [item for item in cases if item['id'] + '/' + item['variant'] in keys]
    output.mkdir(parents=True, exist_ok=True)
    exe = args.executable.resolve()
    write(output / 'config.json', {'executable': str(exe), 'executable_sha256': sha(exe),
          'max_work': args.max_work, 'pipeline': args.pipeline, 'legacy': args.legacy,
          'timeout_seconds': args.timeout_seconds, 'selected': [item['id'] + '/' + item['variant'] for item in cases]})
    qt = WORKSPACE / 'toolchains/qt/6.11.1/msvc2022_64'
    temporary = output / 'runtime/temp'; temporary.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env.update(PATH=str(qt / 'bin') + os.pathsep + env.get('PATH', ''), QT_PLUGIN_PATH=str(qt / 'plugins'),
               TEMP=str(temporary), TMP=str(temporary), TMPDIR=str(temporary), QT_QPA_PLATFORM='offscreen',
               MIACODE_HAND_ORDER_RUNTIME_ROOT=str(output / 'runtime'), QML_DISABLE_DISK_CACHE='1', QT_DISABLE_SHADER_DISK_CACHE='1')
    results = []
    for case in cases:
        source = Path(case['input'] if args.pipeline else case['context_output']).resolve()
        if not source.is_relative_to(WORKSPACE):
            raise RuntimeError('Input escaped workspace: ' + str(source))
        folder = (output / case['id'] / case['variant']).resolve()
        if not folder.is_relative_to(output):
            raise RuntimeError('Unsafe case key.')
        folder.mkdir(parents=True, exist_ok=True)
        before = sha(source)
        command = [str(exe), str(source), '--output-dir', str(folder / 'native'),
                   '--timeout-ms', str(args.timeout_seconds * 1000), '--max-work', str(args.max_work), '--diagnostics']
        if not args.pipeline:
            command.append('--fixed-evaluation-only')
        if args.legacy:
            command.append('--legacy-fixed-target-lookahead')
        write(output / 'progress.json', {'completed': len(results), 'total': len(cases), 'current': case['id'] + '/' + case['variant']})
        started = time.monotonic()
        with (folder / 'stdout.jsonl').open('wb') as stdout, (folder / 'stderr.log').open('wb') as stderr:
            child = subprocess.Popen(command, cwd=WORKSPACE / 'source', env=env, stdout=stdout, stderr=stderr,
                                     creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
            forced = False
            try:
                code = child.wait(timeout=args.timeout_seconds + 30)
            except subprocess.TimeoutExpired:
                forced = True; child.kill(); code = child.wait()
        report_path = folder / 'native/report.json'
        report = json.loads(report_path.read_text(encoding='utf-8')) if report_path.exists() else {}
        final = report.get('stages', [{}])[-1] if args.pipeline else report
        evaluation = final.get('evaluation', {})
        diagnostics = final.get('diagnostics', final) if args.pipeline else report.get('diagnostics', {})
        missing = final.get('unresolved_annotations', 0) if args.pipeline else report.get('annotation_coverage', {}).get('unresolved_count', 0)
        if code or forced or not report:
            category = 'process_error_or_timeout'
        elif evaluation.get('complete'):
            category = 'complete'
        elif missing:
            category = 'annotation_missing'
        elif evaluation.get('work_limited') or diagnostics.get('work_limited'):
            category = 'budget_exhausted'
        elif evaluation.get('task_limited') or diagnostics.get('task_limited'):
            category = 'task_limit'
        else:
            category = 'search_or_model_limit'
        result = {'id': case['id'], 'variant': case['variant'], 'source': str(source), 'source_sha256': before,
                  'source_preserved': before == sha(source), 'exit': code, 'forced_timeout': forced,
                  'wall_seconds': time.monotonic() - started, 'report': str(report_path), 'category': category,
                  'complete': evaluation.get('complete', False), 'evaluation': evaluation,
                  'missing_annotations': missing, 'reasons': diagnostics.get('reason_counts', {}),
                  'old_pattern_outcome': case['pattern_outcome']}
        results.append(result); write(folder / 'receipt.json', result); write(output / 'results.json', results)
        print(json.dumps({key: result[key] for key in ('id', 'variant', 'category', 'complete', 'wall_seconds')}) , flush=True)
    write(output / 'progress.json', {'completed': len(results), 'total': len(cases), 'finished': True})
    return int(any(item['exit'] or item['forced_timeout'] or not item['source_preserved'] for item in results))


if __name__ == '__main__':
    raise SystemExit(main())
