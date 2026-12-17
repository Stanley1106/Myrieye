#!/usr/bin/env python3
"""Charts and a Markdown report from a tools/bench.sh output directory.

Standard library only: the charts are hand-written SVG files.

    python3 tools/bench_plot.py bench-out/20261217-120000
"""
import csv
import html
import sys
from pathlib import Path

W, H = 720, 360
LEFT, RIGHT, TOP, BOTTOM = 70, 150, 40, 50
COLORS = ['#2563eb', '#dc2626', '#16a34a', '#9333ea', '#ea580c', '#0891b2']


def read_csv(path):
    with open(path, newline='') as f:
        return list(csv.DictReader(f))


def nice_max(v):
    """Round an axis maximum up to 1, 2 or 5 times a power of ten."""
    if v <= 0:
        return 1.0
    p = 1.0
    while p * 10 <= v:
        p *= 10
    while p > v:
        p /= 10
    for m in (1, 2, 5, 10):
        if m * p >= v:
            return m * p
    return 10 * p


def svg_chart(title, xlabel, ylabel, series, bars=False):
    """series: [(name, [(x, y), ...])]. Lines, or grouped bars over categorical x."""
    pw, ph = W - LEFT - RIGHT, H - TOP - BOTTOM
    xs = sorted({x for _, pts in series for x, _ in pts})
    ymax = nice_max(max((y for _, pts in series for _, y in pts), default=1))
    xmax = max(xs) if xs and not bars else 1
    out = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" '
           f'font-family="sans-serif" font-size="12">',
           f'<rect width="{W}" height="{H}" fill="white"/>',
           f'<text x="{W / 2}" y="22" text-anchor="middle" font-size="15">'
           f'{html.escape(title)}</text>']

    def sx(x):
        return LEFT + (x / xmax if xmax else 0) * pw

    def sy(y):
        return TOP + ph - y / ymax * ph

    for i in range(6):  # y grid
        y = ymax * i / 5
        out.append(f'<line x1="{LEFT}" y1="{sy(y):.1f}" x2="{LEFT + pw}" y2="{sy(y):.1f}" '
                   f'stroke="#e5e7eb"/>')
        out.append(f'<text x="{LEFT - 6}" y="{sy(y) + 4:.1f}" text-anchor="end">{y:g}</text>')
    out.append(f'<line x1="{LEFT}" y1="{TOP + ph}" x2="{LEFT + pw}" y2="{TOP + ph}" '
               f'stroke="#111"/>')
    if bars:
        group = pw / max(len(xs), 1)
        bw = group * 0.8 / max(len(series), 1)
        for gi, x in enumerate(xs):
            cx = LEFT + group * (gi + 0.5)
            out.append(f'<text x="{cx:.1f}" y="{TOP + ph + 18}" text-anchor="middle">{x:g}</text>')
            for si, (_, pts) in enumerate(series):
                y = dict(pts).get(x)
                if y is None:
                    continue
                bx = LEFT + group * gi + group * 0.1 + bw * si
                out.append(f'<rect x="{bx:.1f}" y="{sy(y):.1f}" width="{bw:.1f}" '
                           f'height="{TOP + ph - sy(y):.1f}" fill="{COLORS[si % len(COLORS)]}"/>')
                out.append(f'<text x="{bx + bw / 2:.1f}" y="{sy(y) - 4:.1f}" '
                           f'text-anchor="middle" font-size="10">{y:g}</text>')
    else:
        for i in range(6):  # x ticks
            x = xmax * i / 5
            out.append(f'<text x="{sx(x):.1f}" y="{TOP + ph + 18}" text-anchor="middle">'
                       f'{x:g}</text>')
        for si, (_, pts) in enumerate(series):
            path = ' '.join(f'{sx(x):.1f},{sy(y):.1f}' for x, y in sorted(pts))
            out.append(f'<polyline points="{path}" fill="none" stroke-width="2" '
                       f'stroke="{COLORS[si % len(COLORS)]}"/>')
    for si, (name, _) in enumerate(series):  # legend
        y = TOP + 10 + si * 18
        out.append(f'<rect x="{LEFT + pw + 12}" y="{y - 9}" width="12" height="12" '
                   f'fill="{COLORS[si % len(COLORS)]}"/>')
        out.append(f'<text x="{LEFT + pw + 30}" y="{y + 1}">{html.escape(name)}</text>')
    out.append(f'<text x="{LEFT + pw / 2}" y="{H - 10}" text-anchor="middle">'
               f'{html.escape(xlabel)}</text>')
    out.append(f'<text transform="translate(16 {TOP + ph / 2}) rotate(-90)" '
               f'text-anchor="middle">{html.escape(ylabel)}</text>')
    out.append('</svg>')
    return '\n'.join(out) + '\n'


def num(row, key):
    try:
        return float(row[key])
    except (KeyError, ValueError):
        return 0.0


def main():
    if len(sys.argv) != 2:
        print(__doc__.strip(), file=sys.stderr)
        return 1
    d = Path(sys.argv[1])
    summary = read_csv(d / 'summary.csv')
    if not summary:
        print(f'{d}/summary.csv has no rows', file=sys.stderr)
        return 1
    levels = [int(r['n']) for r in summary]
    ticks = {n: read_csv(d / f'sim-{n}.csv') for n in levels if (d / f'sim-{n}.csv').exists()}

    charts = {
        'rtt-p99.svg': svg_chart(
            'Heartbeat round trip, p99 per second', 'seconds since start', 'ms',
            [(f'{n} agents', [(num(t, 't_s'), num(t, 'rtt_p99_ms')) for t in rows
                              if num(t, 'rtt_n') > 0]) for n, rows in ticks.items()]),
        'throughput.svg': svg_chart(
            'Messages received by agents per second', 'seconds since start', 'msg/s',
            [(f'{n} agents', [(num(t, 't_s'), num(t, 'recv_per_s')) for t in rows])
             for n, rows in ticks.items()]),
        'latency-by-level.svg': svg_chart(
            'Latency by number of agents', 'agents', 'ms',
            [('heartbeat p50', [(n, num(r, 'rtt_p50_ms')) for n, r in zip(levels, summary)]),
             ('heartbeat p99', [(n, num(r, 'rtt_p99_ms')) for n, r in zip(levels, summary)]),
             ('exec --all p50', [(n, num(r, 'exec_all_p50_ms'))
                                 for n, r in zip(levels, summary)])],
            bars=True),
    }
    for name, svg in charts.items():
        (d / name).write_text(svg)

    env = (d / 'env.txt').read_text() if (d / 'env.txt').exists() else ''
    cols = [('n', 'agents'), ('conn_ok', 'connected'), ('conn_fail', 'failed'),
            ('ramp_ms', 'all online (ms)'), ('msg_per_s', 'msg/s'), ('rtt_p50_ms', 'rtt p50'),
            ('rtt_p99_ms', 'rtt p99'), ('rtt_max_ms', 'rtt max'),
            ('exec_all_p50_ms', 'exec --all p50 (ms)'), ('exec_all_max_ms', 'exec --all max'),
            ('exec_all_ok_rounds', 'complete rounds'), ('server_rss_kb', 'server RSS (KiB)'),
            ('server_cpu_s', 'server CPU (s)'), ('sim_errors', 'errors')]
    lines = ['# Myrieye load test results', '', '```', env.rstrip(), '```', '',
             '| ' + ' | '.join(c[1] for c in cols) + ' |',
             '|' + '---:|' * len(cols)]
    for r in summary:
        lines.append('| ' + ' | '.join(r.get(c[0], '') for c in cols) + ' |')
    lines += ['', 'Latencies are in milliseconds. Heartbeat percentiles are bucket upper bounds '
              '(at most about 19% above the true value); see docs/BENCHMARK.md.', '']
    for name in charts:
        lines += [f'![{name}]({name})', '']
    (d / 'report.md').write_text('\n'.join(lines))
    return 0


if __name__ == '__main__':
    sys.exit(main())
