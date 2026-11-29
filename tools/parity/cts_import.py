#!/usr/bin/env python3
"""Import one Vulkan CTS run (deqp-vk shards written by user/tests' run.sh on the hackintosh) into the repository.

Reads <results>/<group>/*.qpa (+ events.txt CRASH/TIMEOUT lines, run.log) exactly like the run's own
parse_results.py, and writes data/cts/<run-id>.tsv.gz (case, status, shard group) plus an entry in data/cts/runs.json
with the date and driver stack you give (--date, --stack). Only cases that actually ran are recorded; shard groups the
runner stopped early are listed as partial.

Runs of tools/cts/cts.sh also carry sessions.tsv (one line per runner start and end): from it the entry gets
"wall_hours" (the runner's running time, waits between sessions left out) and, without --date, the date. --full marks
a run of the whole mustpass (the site figures come from the newest such run: tools/cts/site_update.py). --results can
be given more than once (the video kit's results next to the full run's); --drop-group leaves a group out (g193_video
of a full run when the video kit ran those cases).

  python3 tools/parity/cts_import.py --results <dir> --run-id 2026-10-29-g1-g7 --date "2026-10-29 21:03-21:15" \
      --stack "kernel sv7 c3372d3b, Mesa wsi 44c36957 (internal shaders stub)" --source "<where the files came from>"
"""
import argparse, collections, datetime, glob, gzip, json, os, re

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def parse_qpa(path):
    out, cur, buf = {}, None, []
    with open(path, errors='replace') as f:
        for line in f:
            if line.startswith('#beginTestCaseResult'):
                cur, buf = line.split()[1], []
            elif line.startswith('#endTestCaseResult') and cur:
                m = re.search(r'StatusCode="([A-Za-z]+)"', ''.join(buf))
                out[cur] = m.group(1) if m else 'Other'
                cur = None
            elif line.startswith('#terminateTestCaseResult') and cur:
                out[cur] = 'Timeout' if 'Timeout' in line else 'Crash'
                cur = None
            elif cur:
                buf.append(line)
    if cur:
        out[cur] = 'Crash'   # process died inside the case
    return out


def sessions(results):
    """(running seconds, first start, last end) over the sessions.tsv of every results dir; (None, None, None) without.
    A session that has no 'end' line (killed, rebooted) ends at its last progress.tsv line."""
    total, first, last, seen = 0, None, None, False
    for r in results:
        sp = os.path.join(r, 'sessions.tsv')
        if not os.path.exists(sp):
            continue
        seen = True
        prog = []
        if os.path.exists(os.path.join(r, 'progress.tsv')):
            prog = sorted(int(l.split('\t')[0]) for l in open(os.path.join(r, 'progress.tsv')) if l.split('\t')[0].isdigit())
        ses = []
        for l in open(sp):
            p = l.split()
            if len(p) >= 2 and p[0] == 'start':
                ses.append([int(p[1]), None])
            elif len(p) >= 2 and p[0] == 'end' and ses and ses[-1][1] is None:
                ses[-1][1] = int(p[1])
        for i, (s, e) in enumerate(ses):
            if e is None:
                nxt = ses[i + 1][0] if i + 1 < len(ses) else float('inf')
                e = max([t for t in prog if s <= t < nxt] or [s])
            total += e - s
            first = s if first is None else min(first, s)
            last = e if last is None else max(last, e)
    return (total, first, last) if seen else (None, None, None)


def span(t0, t1):
    """'YYYY-MM-DD HH:MM-HH:MM' (local time), or '...-MM-DD HH:MM' when the run ends on another day"""
    a, b = datetime.datetime.fromtimestamp(t0), datetime.datetime.fromtimestamp(t1)
    return a.strftime('%Y-%m-%d %H:%M-') + (b.strftime('%H:%M') if a.date() == b.date() else b.strftime('%m-%d %H:%M'))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--results', required=True, action='append')
    ap.add_argument('--run-id', required=True)
    ap.add_argument('--date', help='"YYYY-MM-DD HH:MM-HH:MM"; default: from sessions.tsv')
    ap.add_argument('--full', action='store_true', help='a run of the whole mustpass (the site figures use the newest)')
    ap.add_argument('--drop-group', action='append', default=[])
    ap.add_argument('--stack', required=True)
    ap.add_argument('--source', default='')
    ap.add_argument('--note', default='')
    ap.add_argument('--out-dir', default=os.path.join(ROOT, 'data/cts'))
    a = ap.parse_args()
    rows, partial, per = [], [], {}
    log = ''.join(open(os.path.join(r, 'run.log')).read() for r in a.results if os.path.exists(os.path.join(r, 'run.log')))
    # <group>.runN directories hold earlier attempts of a group the runner was restarted on: they are read first and
    # the later attempt (<group>) overrides each case it ran again
    dirs = []
    for i, r in enumerate(a.results):
        dirs += [(i, d) for d in glob.glob(os.path.join(r, '[gp]*')) if os.path.isdir(d)
                 and os.path.basename(d).split('.')[0] not in a.drop_group]
    dirs.sort(key=lambda x: (os.path.basename(x[1]).split('.')[0], x[0], 0 if '.run' in os.path.basename(x[1]) else 1, x[1]))
    dirs = [d for _, d in dirs]
    merged = {}
    for gdir in dirs:
        g = os.path.basename(gdir).split('.')[0]
        res = merged.setdefault(g, {})
        key = lambda p: (os.path.basename(p).split('.')[0], int(re.search(r'\.a(\d+)\.qpa', p).group(1)))
        for q in sorted(glob.glob(os.path.join(gdir, '*.qpa')), key=key):
            res.update(parse_qpa(q))
        ev = os.path.join(gdir, 'events.txt')
        if os.path.exists(ev):
            for l in open(ev):
                p = l.split()
                if len(p) > 1 and p[0] == 'TIMEOUT' and p[1] in res:
                    res[p[1]] = 'Timeout'
                if len(p) > 2 and p[0] == 'CRASH':
                    res[p[2]] = 'Crash'
        if re.search(r'GROUP %s: .*group stopped|STOP RUN after \w+ in %s/' % (g, g), log) and g not in partial:
            partial.append(g)
    for g, res in merged.items():
        per[g] = dict(collections.Counter(res.values()))
        rows += [(c, s, g) for c, s in sorted(res.items())]
    os.makedirs(a.out_dir, exist_ok=True)
    with gzip.open(os.path.join(a.out_dir, a.run_id + '.tsv.gz'), 'wt') as f:
        f.write('case\tstatus\tshard_group\n')
        for r in rows:
            f.write('\t'.join(r) + '\n')
    runs_p = os.path.join(a.out_dir, 'runs.json')
    runs = json.load(open(runs_p)) if os.path.exists(runs_p) else []
    runs = [r for r in runs if r['id'] != a.run_id]
    wall, first, last = sessions(a.results)
    date = a.date or (first and last and span(first, last))
    if not date:
        ap.error('--date is needed: no sessions.tsv in the results')
    entry = {'id': a.run_id, 'date': date, 'stack': a.stack, 'source': a.source, 'note': a.note, 'cases': len(rows),
             'status': dict(collections.Counter(s for _, s, _ in rows)), 'shard_groups': per,
             'partial_groups': partial}
    if wall is not None:
        entry['wall_hours'] = round(wall / 3600.0, 2)
    if a.full:
        entry['full'] = True
    runs.append(entry)
    json.dump(runs, open(runs_p, 'w'), indent=1)
    print('%s: %d cases %s; partial groups: %s' % (a.run_id, len(rows), runs[-1]['status'], ', '.join(partial) or 'none'))


if __name__ == '__main__':
    main()
