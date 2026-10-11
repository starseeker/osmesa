"""Observe one isolated replay loop, retaining placement and SMT activity.

Use separate physical cores for replay and observation, complete loop
brackets and <=15% external activity on the replay CPU and its sibling.
This is sampled placement, not per-iteration counters.
"""
from pathlib import Path
import json
import os
import re
import subprocess
import time


def run_observed(args, env, prefix, replay_cpu=5, sibling_cpu=11, observer_cpu=0):
    os.sched_setaffinity(0, {observer_cpu})
    cpu_names = ('cpu' + str(replay_cpu), 'cpu' + str(sibling_cpu))
    samples = []
    began = time.monotonic()
    with prefix.with_suffix('.log').open('w') as log:
        child = subprocess.Popen(args, env=env, stdout=log, stderr=subprocess.STDOUT)
        while child.poll() is None:
            if time.monotonic() - began > 300:
                child.kill()
                child.wait()
                raise RuntimeError('Owned replay timed out and was terminated')
            try:
                affinity = {}
                for task in Path(f'/proc/{child.pid}/task').iterdir():
                    status = (task / 'status').read_text()
                    affinity[task.name] = re.search(r'^Cpus_allowed_list:\s*(.+)$', status, re.M).group(1)
                cpus = {parts[0]: list(map(int, parts[1:9]))
                        for line in Path('/proc/stat').read_text().splitlines()
                        if (parts := line.split()) and parts[0] in cpu_names}
                stat = Path(f'/proc/{child.pid}/stat').read_text().rsplit(')', 1)[1].split()
                samples.append(dict(t_ns=time.monotonic_ns(), affinity=affinity,
                                    pinned=sorted(affinity.values()) == [str(replay_cpu)], cpus=cpus,
                                    own_ticks=int(stat[11]) + int(stat[12]),
                                    executable=str(Path(f'/proc/{child.pid}/exe').resolve())))
            except (FileNotFoundError, ProcessLookupError):
                pass
            time.sleep(.02)
    child.wait()
    prefix.with_suffix('.exit.json').write_text(json.dumps({'returncode': child.returncode}) + '\n')
    prefix.with_suffix('.cpu.json').write_text(json.dumps(samples) + '\n')
    log = prefix.with_suffix('.log').read_text()
    if child.returncode:
        raise RuntimeError('Replay failed: ' + log[-2000:])
    endpoints = re.findall(r'^BENCH_WINDOW (?:begin|end)_ns=(\d+) cpu=(\d+)$', log, re.M)
    assert len(endpoints) == 2 and [int(x[1]) for x in endpoints] == [replay_cpu, replay_cpu]
    start, end = [int(x[0]) for x in endpoints]
    assert start < end
    inside = [s for s in samples if start <= s['t_ns'] <= end]
    assert all(s['pinned'] and s['executable'] == args[3] for s in inside)
    before = [s for s in samples if s['t_ns'] <= start]
    after = [s for s in samples if s['t_ns'] >= end]
    activity = dict(quiet=False, benchmark_window_ns=[start, end],
                    scope='Sampled loop affinity and endpoints, not per-iteration CPU counters.',
                    sibling_busy=None, observed_inside_samples=len(inside))
    if len(inside) >= 2 and before and after and before[-1]['pinned'] and after[0]['pinned']:
        first, last = before[-1], after[0]
        own = last['own_ticks'] - first['own_ticks']
        busy = {}
        for cpu in cpu_names:
            delta = [b - a for a, b in zip(first['cpus'][cpu], last['cpus'][cpu])]
            external = sum(delta) - delta[3] - delta[4] - (own if cpu == cpu_names[0] else 0)
            busy[cpu] = max(0, external) / sum(delta) if sum(delta) else None
        activity.update(sibling_busy=busy, own_ticks=own,
                        observed_window_ns=[first['t_ns'], last['t_ns']],
                        quiet=all(v is not None and v <= .15 for v in busy.values()))
    prefix.with_suffix('.activity.json').write_text(json.dumps(activity, indent=2) + '\n')
    result = json.loads(next(line for line in reversed(log.splitlines()) if line.startswith('{')))
    return result, activity
