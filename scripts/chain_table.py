"""One-row-per-step summary of a protocol chain (medians of the measured runs).

usage: py -3.10 scripts/chain_table.py ac|battery
Reads bench/results/*-<state>-<step>/ and prints a markdown table, in chain order.
"""
import glob, json, statistics as st, sys

sys.stdout.reconfigure(encoding='utf-8')

state = sys.argv[1]
STEPS = ['baseline', 'opt1b', 'opt2', 'opt3']
med = lambda xs: st.median(xs)

print('| Step | Commit | Narrow array p50 / p99 | Narrow map p50 / p99 | Wide array p50 / p99 | Wide map p50 / p99 '
      '| Map/array p99, narrow / wide | SPSC no book | SPSC + book | Mutex no book | Mutex + book | Timer ns |')
print('|' + '---|' * 12)
for step in STEPS:
    dirs = sorted(glob.glob(f'bench/results/*-{state}-{step}'))
    if not dirs:
        continue
    d = dirs[-1]
    env = json.load(open(f'{d}/env.json'))
    L = {(p, s): json.load(open(f'{d}/latency_{p}_{s}.json')) for p in ('narrow', 'wide') for s in ('array', 'map')}
    P = {(q, b): json.load(open(f'{d}/pipeline_{q}_{b}.json')) for q in ('spsc', 'mutex') for b in ('none', 'array')}
    lat = lambda k: f"{med(L[k]['p50_ns']):.0f} / {med(L[k]['p99_ns']):.0f}"
    ratio = lambda p: med(L[(p, 'map')]['p99_ns']) / med(L[(p, 'array')]['p99_ns'])
    tp = lambda k: f"{med(P[k]['msgs_per_sec']) / 1e6:.2f}M"
    print(f"| {step} | `{env['git_commit'][:7]}` | {lat(('narrow', 'array'))} | {lat(('narrow', 'map'))} "
          f"| {lat(('wide', 'array'))} | {lat(('wide', 'map'))} | {ratio('narrow'):.2f}× / {ratio('wide'):.2f}× "
          f"| {tp(('spsc', 'none'))} | {tp(('spsc', 'array'))} | {tp(('mutex', 'none'))} | {tp(('mutex', 'array'))} "
          f"| {L[('narrow', 'array')].get('timer_overhead_ns')} |")
