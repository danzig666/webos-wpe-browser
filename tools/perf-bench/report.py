#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""SwiftTV: turn perf-bench records into JSONL and a Markdown comparison.

  report.py --a 'build/perf-bench/upstream-r*.tsv' --b 'build/perf-bench/swifttv-r*.tsv' [--out DIR] [--title T]
  report.py --a build/perf-bench/one.tsv                      (one side only)

Each side is any number of .tsv files written by run.sh (one record per line: kind, then key=value fields).
Output in DIR (default: next to the first file): results.jsonl (every record, with its side and source file) and
comparison.md. Medians with min..max and the number of samples; a metric nobody measured says "pending"; failed
runs are counted, not hidden. Differences are B against A; whether lower is better is said per row. Nothing is
interpolated or estimated: a cell is only ever a statistic of recorded values.
"""
import argparse, glob, json, os, statistics, sys


def read(patterns):
    records = []
    for pattern in patterns:
        for path in sorted(glob.glob(pattern)) or [pattern]:
            if not os.path.exists(path):
                print(f'warning: no such file: {path}', file=sys.stderr)
                continue
            with open(path, encoding='utf-8') as f:
                for line in f:
                    parts = line.rstrip('\n').split('\t')
                    if not parts or not parts[0]:
                        continue
                    rec = {'kind': parts[0], 'file': os.path.basename(path)}
                    for field in parts[1:]:
                        if '=' in field:
                            k, v = field.split('=', 1)
                            rec[k] = v
                    records.append(rec)
    return records


def num(v):
    try:
        return float(str(v).rstrip('ms'))
    except (TypeError, ValueError):
        return None


def values(records, kind, key, **match):
    out = []
    for r in records:
        if r['kind'] != kind or any(r.get(k) != v for k, v in match.items()):
            continue
        x = num(r.get(key))
        if x is not None:
            out.append(x)
    return out


def cell(vals, unit=''):
    if not vals:
        return 'pending'
    med = statistics.median(vals)
    fmt = (lambda x: f'{x:.0f}') if abs(med) >= 100 else (lambda x: f'{x:.1f}')
    spread = f' ({fmt(min(vals))}..{fmt(max(vals))}, n={len(vals)})' if len(vals) > 1 else ' (n=1)'
    return f'{fmt(med)}{unit}{spread}'


def delta(a, b, lower_is_better=True):
    if not a or not b:
        return ''
    ma, mb = statistics.median(a), statistics.median(b)
    if ma == 0:
        return ''
    pct = (mb - ma) / ma * 100
    word = 'better' if (pct < 0) == lower_is_better else 'worse'
    if abs(pct) < 0.5:
        return 'same'
    # With few samples a difference smaller than either side's own spread is not a finding.
    noisy = len(a) < 5 or len(b) < 5 or (min(b) <= ma <= max(b)) or (min(a) <= mb <= max(a))
    return f'{pct:+.0f}% ({word}{", within spread" if noisy else ""})'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--a', nargs='+', required=True)
    ap.add_argument('--b', nargs='+')
    ap.add_argument('--out')
    ap.add_argument('--title', default='perf-bench comparison')
    args = ap.parse_args()
    sides = {'A': read(args.a)}
    if args.b:
        sides['B'] = read(args.b)
    out = args.out or os.path.dirname(sorted(glob.glob(args.a[0]))[0] if glob.glob(args.a[0]) else args.a[0]) or '.'
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, 'results.jsonl'), 'w', encoding='utf-8') as f:
        for side, recs in sides.items():
            for r in recs:
                f.write(json.dumps({'side': side, **r}, sort_keys=True) + '\n')

    md = [f'# {args.title}', '']
    for side, recs in sides.items():
        metas = [r for r in recs if r['kind'] == 'meta']
        if not metas:
            md.append(f'- **{side}**: no records (pending)')
            continue
        m = metas[0]
        uniq = lambda k: ', '.join(sorted({x.get(k, '?') for x in metas}))
        md.append(f"- **{side}**: label `{uniq('label')}`, revision `{uniq('rev')}`, app `{m.get('app')}` {uniq('app_version')}, "
                  f"flags `{uniq('flags')}`, engine env `{uniq('wpeb_env')}`")
        md.append(f"  - TV {uniq('tv_model')}, webOS {uniq('tv_firmware')}, {uniq('tv_arch')}, {uniq('tv_cores')} cores, "
                  f"{uniq('tv_mem_mb')} MB; transport {uniq('transport')}; fixtures rev {uniq('fixtures_rev')}; "
                  f"cache state {uniq('cache')}; positions in the sequence: {uniq('order')}; {len(metas)} runner call(s)")
    md += ['', 'Medians with (min..max, n). "pending" = not measured. Page numbers are JavaScript clocks in the page; '
               'they are not what the panel physically shows. The UI loop\'s intervals are not reported: they include '
               'idle waits, which the engine_wake flag changes by design. '
               'Memory is the app\'s own process tree (PSS unless marked RSS).', '']
    A, B = sides['A'], sides.get('B', [])

    def table(title, rows, header=('Metric', 'A', 'B', 'B vs A')):
        if not rows:
            return
        md.append(f'## {title}')
        md.append('')
        md.append('| ' + ' | '.join(header) + ' |')
        md.append('|' + '---|' * len(header))
        for r in rows:
            md.append('| ' + ' | '.join(r) + ' |')
        md.append('')

    def row(name, kind, key, unit='', lower=True, **match):
        a, b = values(A, kind, key, **match), values(B, kind, key, **match)
        return [name, cell(a, unit), cell(b, unit) if 'B' in sides else '-', delta(a, b, lower) if 'B' in sides else '']

    table('Startup (fresh process, from the app log)', [
        row('UI first frame', 'load', 'first_frame_ms', ' ms'),
        row('Engine ready', 'load', 'engine_ready_ms', ' ms'),
        row('First page surface on screen', 'load', 'page_shown_ms', ' ms'),
    ])
    sites = sorted({r['site'] for r in A + B if r['kind'] == 'load' and 'site' in r})
    rows = []
    for s in sites:
        short = s.split('://', 1)[-1]
        for name, key, unit in (('FCP', 'fcp_ms', ' ms'), ('DOMContentLoaded', 'dcl_ms', ' ms'), ('load', 'load_ms', ' ms'),
                                ('requests', 'requests', ''), ('transferred', 'transfer_kb', ' KB')):
            rows.append(row(f'{short}: {name}', 'load', key, unit, site=s))
        fa = sum(1 for r in A if r['kind'] == 'load' and r.get('site') == s and 'failed' in r)
        fb = sum(1 for r in B if r['kind'] == 'load' and r.get('site') == s and 'failed' in r)
        if fa or fb:
            rows.append([f'{short}: failed runs', str(fa), str(fb), ''])
    table('Live sites (network-dependent; not the same workload across site variants)', rows)

    rows = []
    for fx, what, label in (('long', 'scroll', 'long page self-scroll'), ('nested', 'scroll_container', 'nested container self-scroll'),
                            ('dom-replace', 'result', 'DOM replacement'), ):
        for name, key, unit, lower in (('rAF interval median', 'median', ' ms', True), ('rAF interval p95', 'p95', ' ms', True),
                                       ('rAF interval p99', 'p99', ' ms', True), ('callbacks over 33 ms', 'over33', '', True),
                                       ('callbacks over 100 ms', 'over100', '', True), ('rAF callbacks per second', 'fps', '', False)):
            rows.append(row(f'{label}: {name}', 'fixture', key, unit, lower, fixture=fx, what=what))
    for fx in sorted({r['fixture'] for r in A + B if r['kind'] == 'fixture' and 'fixture' in r}):
        rows.append(row(f'{fx}: interaction-ready', 'fixture', 't', ' ms', fixture=fx, what='ready'))
        fa = sum(1 for r in A if r['kind'] == 'fixture' and r.get('fixture') == fx and 'failed' in r)
        fb = sum(1 for r in B if r['kind'] == 'fixture' and r.get('fixture') == fx and 'failed' in r)
        if fa or fb:
            rows.append([f'{fx}: failed runs', str(fa), str(fb), ''])
    table('Local fixtures (page clocks: requestAnimationFrame callbacks, not presented frames)', rows)

    rows = []
    for fx in sorted({r['fixture'] for r in A + B if r['kind'] == 'fixture_perf'}):
        for name, key, unit, lower in (('UI process CPU', 'cpu_ui', ' % of a core', True),
                                       ('web process CPU', 'cpu_web', ' % of a core', True), ('app tree memory', 'total_kb', ' kB', True),
                                       ('input backlog (packets)', 'backlog', '', True)):
            rows.append(row(f'{fx}: {name}', 'fixture_perf', key, unit, lower, fixture=fx))
    table('The app during fixtures (its own perf line)', rows)

    if any(r['kind'] in ('load_perf', 'fixture_perf', 'idle') for r in A + B):
        table('Input path (counters since app start, from the last perf line of each run)', [
            row('packets that had to wait in the send queue', 'fixture_perf', 'q_queued'),
            row('longest wait in the send queue', 'fixture_perf', 'q_maxwait_ms', ' ms'),
            row("1 ms sleeps on the UI thread (upstream's send path)", 'fixture_perf', 'legacy_sleeps'),
            row('input dropped under congestion', 'fixture_perf', 'q_dropped'),
            row('tab-row rebuilds', 'fixture_perf', 'tab_rebuilds'),
        ])
    table('Idle on a still page', [
        row('UI process CPU', 'idle', 'cpu_ui', ' % of a core'), row('engine process CPU', 'idle', 'cpu_engine', ' % of a core'),
        row('web process CPU', 'idle', 'cpu_web', ' % of a core'), row('network process CPU', 'idle', 'cpu_net', ' % of a core'),
        row('app tree memory', 'idle', 'total_kb', ' kB'), row('system MemAvailable', 'idle', 'avail_mib', ' MiB', False),
    ])
    rows = []
    for n in sorted({r['tabs_opened'] for r in A + B if r['kind'] == 'tabs'}, key=lambda x: int(x)):
        for after in ('5', '30', '60'):
            rows.append(row(f'{n} tabs, after {after} s: app tree memory', 'tabs', 'total_kb', ' kB', tabs_opened=n, after_s=after))
        rows.append(row(f'{n} tabs, after 60 s: live views', 'tabs', 'live', '', tabs_opened=n, after_s='60'))
        rows.append(row(f'{n} tabs, after 60 s: system MemAvailable', 'tabs', 'avail_mib', ' MiB', False, tabs_opened=n, after_s='60'))
        rows.append(row(f'{n} tabs: page loads counted (reloads show discards)', 'tabs_reloads', 'loads', '', tabs_opened=n))
    table('Tabs holding memory (a lower figure with fewer live views is a trade: discarded tabs reload when shown)', rows)
    table('Soak', [
        row('app tree memory, highest', 'soak', 'total_kb', ' kB'),
        row('engine restarts', 'soak_end', 'engine_lost'), row('web process terminations', 'soak_end', 'web_process_terminated'),
        row('steps completed', 'soak_end', 'steps', '', False),
    ] if any(r['kind'].startswith('soak') for r in A + B) else [])
    mem_kinds = {r.get('mem') for r in A + B if 'mem' in r}
    if 'rss' in mem_kinds:
        md.append('Note: some memory figures are summed RSS (PSS was not readable): shared pages are counted more than once.')
    with open(os.path.join(out, 'comparison.md'), 'w', encoding='utf-8') as f:
        f.write('\n'.join(md) + '\n')
    print(os.path.join(out, 'comparison.md'))


if __name__ == '__main__':
    main()
