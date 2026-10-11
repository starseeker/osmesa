"""Observe real measured loops and the renderer actually mapped by the child."""
from pathlib import Path
import json
import os
import re
import subprocess
import time

def run_observed(args, env, prefix, cpu, sibling, library, frames, cad):
    os.sched_setaffinity(0, {0})
    samples, mappings = [], []
    began = time.monotonic()
    with prefix.with_suffix('.log').open('w') as log:
        child = subprocess.Popen(args, env=env, stdout=log, stderr=subprocess.STDOUT)
        while child.poll() is None:
            if time.monotonic() - began > 300:
                child.kill()
                child.wait()
                raise RuntimeError('Owned benchmark timed out and was terminated')
            try:
                affinity = {}
                for task in Path(f'/proc/{child.pid}/task').iterdir():
                    status = (task / 'status').read_text()
                    affinity[task.name] = re.search(r'^Cpus_allowed_list:\s*(.+)$', status, re.M)[1]
                cpus = {p[0]: list(map(int, p[1:9])) for line in Path('/proc/stat').read_text().splitlines()
                        if (p := line.split()) and p[0] in ('cpu' + str(cpu), 'cpu' + str(sibling))}
                stat = Path(f'/proc/{child.pid}/stat').read_text().rsplit(')', 1)[1].split()
                if not mappings:
                    mappings = sorted({line.split()[-1] for line in
                        Path(f'/proc/{child.pid}/maps').read_text().splitlines()
                        if line.split()[-1].endswith('/libosmesa.so')})
                samples.append(dict(t_ns=time.monotonic_ns(), affinity=affinity,
                                    pinned=list(affinity.values()) == [str(cpu)], cpus=cpus,
                                    own_ticks=int(stat[11]) + int(stat[12]),
                                    executable=str(Path(f'/proc/{child.pid}/exe').resolve())))
            except (FileNotFoundError, ProcessLookupError):
                pass
            time.sleep(.02)
    child.wait()
    prefix.with_suffix('.exit.json').write_text(json.dumps(dict(returncode=child.returncode)) + '\n')
    prefix.with_suffix('.cpu.json').write_text(json.dumps(samples) + '\n')
    log = prefix.with_suffix('.log').read_text()
    assert child.returncode == 0, log[-2000:]
    assert mappings == [str(library)], mappings
    endpoints = re.findall(r'^BENCH_WINDOW (begin|end)_ns=(\d+)(?: cpu=(\d+))?$', log, re.M)
    assert [x[0] for x in endpoints] == ['begin', 'end']
    start, end = [int(x[1]) for x in endpoints]
    assert start < end
    if cad:
        placement = re.findall(r'^FRAME (\d+).* worker_threads=(\d+).* cpu_before=(\d+) cpu_after=(\d+)$', log, re.M)
        assert len(placement) == frames and [int(x[0]) for x in placement] == list(range(frames))
        assert all(int(x[1]) == 0 and [int(x[2]), int(x[3])] == [cpu, cpu] for x in placement)
    else:
        assert all(int(x[2]) == cpu for x in endpoints)
    inside = [s for s in samples if start <= s['t_ns'] <= end]
    before = [s for s in samples if s['t_ns'] <= start]
    after = [s for s in samples if s['t_ns'] >= end]
    assert all(s['pinned'] and s['executable'] == args[3] for s in inside)
    activity = dict(quiet=False, benchmark_window_ns=[start, end], mapped_renderers=mappings,
                    observed_inside_samples=len(inside), sibling_busy=None,
                    scope='Per-frame CAD endpoints or synthetic loop endpoints; sampled loop affinity, not per-iteration counters.')
    if len(inside) >= 2 and before and after and before[-1]['pinned'] and after[0]['pinned']:
        first, last = before[-1], after[0]
        own = last['own_ticks'] - first['own_ticks']
        busy = {}
        for index in (cpu, sibling):
            name = 'cpu' + str(index)
            d = [b - a for a, b in zip(first['cpus'][name], last['cpus'][name])]
            external = sum(d) - d[3] - d[4] - (own if index == cpu else 0)
            busy[name] = max(0, external) / sum(d) if sum(d) else None
        activity.update(sibling_busy=busy, own_ticks=own,
                        observed_window_ns=[first['t_ns'], last['t_ns']],
                        quiet=all(x is not None and x <= .15 for x in busy.values()))
    prefix.with_suffix('.activity.json').write_text(json.dumps(activity, indent=2) + '\n')
    return log, activity
