"""Writes env.json for one benchmark run: hardware, compiler, flags, commits, power state.

usage: env_json.py <out> <build_dir> <runs> <src_dir> <latency_cpu> [ac|battery]
With the last argument set, exits non-zero (and writes nothing) when Windows is on the
other power source, so a run cannot silently happen in the wrong state.
"""
import json, os, platform, re, shutil, subprocess, sys

out, build, runs, src, lat_cpu = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4], int(sys.argv[5])
expect = sys.argv[6] if len(sys.argv) > 6 else ''

cpu = open('/proc/cpuinfo').read()
model = re.search(r'model name\s*:\s*(.*)', cpu).group(1).strip()
flags = re.search(r'^flags\s*:\s*(.*)$', cpu, re.M).group(1).split()
isa = sorted(f for f in flags if f.startswith(('avx', 'sse4', 'bmi', 'fma')))
cache = dict(l.split('=', 1) for l in open(os.path.join(build, 'CMakeCache.txt')) if '=' in l and not l.startswith(('#', '//')))
get = lambda k: next((v.strip() for kk, v in cache.items() if kk.split(':')[0] == k), '')
sh = lambda *c: subprocess.run(c, capture_output=True, text=True).stdout.strip()
git = lambda d, *a: sh('git', '-C', d, *a)

# WSL2: CPU speed follows the Windows power state, which /proc/cpuinfo does not show.
# Windows 11 has a power plan plus a power mode (Settings > Power), the mode being an
# overlay per power source. Record all of it so runs in different states are not compared.
ps = shutil.which('powershell.exe')
win = sh(ps, '-NoProfile', '-Command',
         '$o=(Get-CimInstance -Namespace root/wmi -ClassName BatteryStatus | Select-Object -First 1).PowerOnline; "power_online=$o"; '
         '"charge=$((Get-CimInstance Win32_Battery).EstimatedChargeRemaining)"; '
         '$r=Get-ItemProperty HKLM:\\SYSTEM\\CurrentControlSet\\Control\\Power\\User\\PowerSchemes; '
         '"overlay_ac=$($r.ActiveOverlayAcPowerScheme)"; "overlay_dc=$($r.ActiveOverlayDcPowerScheme)"; '
         '"cpu_load=$((Get-CimInstance Win32_Processor).LoadPercentage)"; '
         'powercfg /getactivescheme') if ps else ''
# PowerOnline is the AC line itself. (Win32_Battery.BatteryStatus is not: "fully
# charged" and "charging" are other codes, and an earlier version read only 2 as AC.)
online = re.search(r'power_online=(True|False)', win)
on_ac = (online.group(1) == 'True') if online else None  # None: no battery / not WSL
charge = re.search(r'charge=(\d+)', win)
scheme = re.search(r'\((.*)\)', win)
MODES = {'00000000-0000-0000-0000-000000000000': 'Balanced',
         'ded574b5-45a0-4f42-8737-46345c09c238': 'Best performance',
         '961cc777-2547-4f9d-8174-7d86181b8a7a': 'Best power efficiency'}
ov = re.search(r'overlay_%s=(\S*)' % ('ac' if on_ac else 'dc'), win)
mode = MODES.get(ov.group(1), ov.group(1)) if ov and ov.group(1) else None
load = re.search(r'cpu_load=(\d+)', win)

commit = git(src, 'rev-parse', 'HEAD')
if not commit:  # e.g. a worktree made by Windows git, whose .git file WSL git cannot follow
    sys.exit(f'cannot read the git commit of {src}; not measuring')
if expect and on_ac is not None and on_ac != (expect == 'ac'):
    sys.exit(f'EXPECT_POWER={expect} but Windows is on {"AC" if on_ac else "battery"}; not measuring')

json.dump({
    'cpu_model': model, 'isa_flags': isa, 'nproc': os.cpu_count(),
    'kernel': platform.release(), 'wsl2': 'microsoft' in platform.release().lower(),
    'compiler': sh('g++', '--version').splitlines()[0],
    'build_type': get('CMAKE_BUILD_TYPE'), 'cxx_flags_release': get('CMAKE_CXX_FLAGS_RELEASE'),
    'lob_native': get('LOB_NATIVE'), 'extra_flags': '-Wall -Wextra -Wpedantic' + (' -march=native' if get('LOB_NATIVE') == 'ON' else ''),
    # git_commit = the code measured; harness_commit = this script and the bench driver.
    'git_commit': commit, 'git_dirty': bool(git(src, 'status', '--porcelain', '--untracked-files=no')),
    'harness_commit': git('.', 'rev-parse', 'HEAD'), 'harness_dirty': bool(git('.', 'status', '--porcelain', '--untracked-files=no')),
    'runs': runs, 'warmup_runs': 1, 'seeds': {'narrow': 42, 'wide': 43},
    'latency_cpu': lat_cpu, 'pipeline_cpus': {'feed': 2, 'book': 4},
    'windows_ac_power': on_ac,
    'windows_power_plan': scheme.group(1) if scheme else None,
    'windows_power_mode': mode,
    'windows_cpu_load_pct_at_start': int(load.group(1)) if load else None,
    'battery_charge_pct_at_start': int(charge.group(1)) if charge else None,
}, open(out, 'w'), indent=2)
