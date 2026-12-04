#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""site_update.py: the Vulkan CTS figures of the site, the READMEs and the platform matrix, from data/cts/runs.json.

    python3 tools/cts/site_update.py            rewrite the figures from the newest full run
    python3 tools/cts/site_update.py --check    change nothing; show the diff it would make; exit 1 if there is one
    python3 tools/cts/site_update.py --run ID   another run of runs.json instead of the newest full one
    python3 tools/cts/site_update.py --root DIR another copy of the repository (a trial run)

The newest full run: the last entry of runs.json with "full": true (tools/parity/cts_import.py --full), or, for entries
from before that flag, the last one with at least 190 shard groups. Figures (EN; TR with a decimal comma):
  pass      Pass, in millions with two decimals (1,772,948 -> 1.77 M)
  cases     every case that ran, in millions with two decimals (3.15 M)
  fail      Fail + Crash + DeviceLost + InternalError + ResourceError (timeouts and warnings are not in it)
  hours     the runner's running time: "wall_hours" of the entry, else the span of its "date"; cut to one decimal,
            never rounded up ("no GPU hangs in 6.2 hours" for 6 h 17 min)
  date      the run's day (platform matrix)
  timeouts  the run's Timeout count, named only where the run's entry gives their cause: "timeouts_cause":
            "cpu-compile" (cases stopped by the runner's time limit while deqp-vk still compiled on the CPU, as g183's
            huge constant arrays on 4 Nov; tools/cts/README.md). Where a place gives detail (the comparison row,
            drivers.html, the READMEs) it then says "; the 50 timeouts are a CPU-side shader compile limit"; with no
            timeouts that clause is left out.
Places: site/index.html (the stat and the comparison row, EN + TR), site/drivers.html (EN + TR), README.md,
README.tr.md, data/platforms.json and what tools/parity/platforms.py makes from it (docs/PLATFORMS.md,
docs/parity/svg/platforms.svg, platforms.tr.svg; written here directly, the same text platforms.py writes). Each place
is a sentence template that must match exactly once, so a page reworded by hand makes this fail rather than silently
skip it. The pages say "no GPU hangs": a run with crashes or lost devices, or with timeouts of no known cause, makes
this print a note, and the wording is for a person to check.
"""
import argparse
import datetime
import difflib
import json
import math
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

# file, template. {P} {N} {H}: EN numbers; {PT} {NT} {HT}: the same with a decimal comma; {F}: fail count;
# {FS}: the fail count with its Turkish possessive suffix (84'ü, 90'ı); {D}: the run's day;
# {TE} {TT}: "; the 50 timeouts are a CPU-side shader compile limit" (EN, TR) or "" (see timeouts above).
PLACES = [
    ('site/index.html', '<b>{P} M</b><span lang="en">Vulkan CTS cases passed, no GPU hangs</span>'
                        '<span lang="tr">Vulkan CTS testi geçiyor, GPU takılması yok</span>'),
    ('site/index.html', '<span lang="en">{P} M of {N} M cases pass, no GPU hangs in {H} hours{TE}</span>'
                        '<span lang="tr">{NT} M testin {PT} M\'si geçiyor; {HT} saatlik çalışmada GPU takılması yok{TT}</span>'),
    ('site/drivers.html', 'Vulkan CTS 1.4: {P} M of {N} M cases pass, no GPU hangs{TE}.'),
    ('site/drivers.html', 'Vulkan CTS 1.4: {NT} M testin {PT} M\'si geçiyor, GPU takılması yok{TT}.'),
    ('README.md', '| Vulkan CTS | {N} M cases, no GPU hangs: {P} M pass, {F} fail{TE} |'),
    ('README.tr.md', '| Vulkan uyumluluk testi | {NT} milyon vaka, GPU hiç takılmadan: {PT} milyonu geçti, {FS} başarısız{TT} |'),
    ('data/platforms.json', '"Mesa ANV over xemac; Vulkan CTS full run: {N} M cases, {P} M pass, {F} fail, no GPU hangs;'),
    ('data/platforms.json', '"{D}, data/cts/runs.json"'),
    ('docs/PLATFORMS.md', 'Mesa ANV over xemac; Vulkan CTS full run: {N} M cases, {P} M pass, {F} fail, no GPU hangs;'),
    ('docs/PLATFORMS.md', '; {D}, data/cts/runs.json |'),
    ('docs/parity/svg/platforms.svg', 'Mesa ANV over xemac; Vulkan CTS full run: {N} M cases, {P} M pass, {F} fail, no GPU hangs;'),
    ('docs/parity/svg/platforms.tr.svg', 'Mesa ANV over xemac; Vulkan CTS full run: {N} M cases, {P} M pass, {F} fail, no GPU hangs;'),
]
TIMEOUTS_EN = '; the {} timeouts are a CPU-side shader compile limit'
TIMEOUTS_TR = '; {} zaman aşımı GPU\'dan değil, işlemcideki gölgelendirici derlemesinin süre sınırından'
TIMEOUT_CAUSES = ('cpu-compile',)
FIELD_RE = {'P': r'\d+\.\d\d', 'N': r'\d+\.\d\d', 'H': r'\d+(?:\.\d)?', 'PT': r'\d+,\d\d', 'NT': r'\d+,\d\d',
            'HT': r'\d+(?:,\d)?', 'F': r'\d+', 'FS': r"\d+'[a-zçğıöşü]+", 'D': r'\d{4}-\d\d-\d\d',
            'TE': '(?:' + re.escape(TIMEOUTS_EN).replace(r'\{\}', r'\d+') + ')?',
            'TT': '(?:' + re.escape(TIMEOUTS_TR).replace(r'\{\}', r'\d+') + ')?'}
FAIL_STATUSES = ('Fail', 'Crash', 'DeviceLost', 'InternalError', 'ResourceError')

# the Turkish reading of a number's last word decides the suffix (vowel harmony; -s- after a vowel)
TR_ONES = ['sıfır', 'bir', 'iki', 'üç', 'dört', 'beş', 'altı', 'yedi', 'sekiz', 'dokuz']
TR_TENS = ['', 'on', 'yirmi', 'otuz', 'kırk', 'elli', 'altmış', 'yetmiş', 'seksen', 'doksan']


def tr_last_word(n):
    if n == 0:
        return TR_ONES[0]
    for unit, word in ((10 ** 9, 'milyar'), (10 ** 6, 'milyon'), (1000, 'bin'), (100, 'yüz')):
        if n % unit == 0:
            return word
        if n > unit:
            n %= unit
    return TR_ONES[n % 10] if n % 10 else TR_TENS[n // 10]


def tr_possessive(n):
    w = tr_last_word(n)
    v = [c for c in w if c in 'aıoueiöü'][-1]
    s = {'a': 'ı', 'ı': 'ı', 'e': 'i', 'i': 'i', 'o': 'u', 'u': 'u', 'ö': 'ü', 'ü': 'ü'}[v]
    return "%d'%s%s" % (n, 's' if w[-1] in 'aıoueiöü' else '', s)


def run_hours(run):
    if 'wall_hours' in run:
        h = float(run['wall_hours'])
    else:
        m = re.match(r'(\d{4})-(\d\d)-(\d\d) (\d\d):(\d\d)-(?:(\d\d)-(\d\d) )?(\d\d):(\d\d)$', run['date'])
        if not m:
            sys.exit('site_update: no wall_hours and no "YYYY-MM-DD HH:MM-HH:MM" date in run %s' % run['id'])
        y, mo, d, h0, m0, mo1, d1, h1, m1 = m.groups()
        t0 = datetime.datetime(int(y), int(mo), int(d), int(h0), int(m0))
        t1 = datetime.datetime(int(y), int(mo1 or mo), int(d1 or d), int(h1), int(m1))
        if t1 < t0:
            t1 += datetime.timedelta(days=1)
        h = (t1 - t0).total_seconds() / 3600.0
    return math.floor(round(h * 10, 6)) / 10.0


def figures(run):
    st = run['status']
    hours = run_hours(run)
    p, n = '%.2f' % (st.get('Pass', 0) / 1e6), '%.2f' % (run['cases'] / 1e6)
    h = '%.1f' % hours
    h = h[:-2] if h.endswith('.0') else h
    f = sum(st.get(k, 0) for k in FAIL_STATUSES)
    t = st.get('Timeout', 0) if run.get('timeouts_cause') in TIMEOUT_CAUSES else 0
    return {'P': p, 'N': n, 'H': h, 'PT': p.replace('.', ','), 'NT': n.replace('.', ','), 'HT': h.replace('.', ','),
            'F': str(f), 'FS': tr_possessive(f), 'D': run['date'][:10],
            'TE': TIMEOUTS_EN.format(t) if t else '', 'TT': TIMEOUTS_TR.format(t) if t else ''}


def pick(runs, rid):
    if rid:
        for r in runs:
            if r['id'] == rid:
                return r
        sys.exit('site_update: no run %s in runs.json' % rid)
    full = [r for r in runs if r.get('full') or ('full' not in r and len(r.get('shard_groups', {})) >= 190)]
    if not full:
        sys.exit('site_update: no full run in runs.json')
    return full[-1]


def pattern(tpl):
    out, i = '', 0
    for m in re.finditer(r'\{([A-Z]+)\}', tpl):
        out += re.escape(tpl[i:m.start()]) + '(' + FIELD_RE[m.group(1)] + ')'
        i = m.end()
    return re.compile(out + re.escape(tpl[i:]))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--run')
    ap.add_argument('--root', default=ROOT)
    a = ap.parse_args()
    runs = json.load(open(os.path.join(a.root, 'data/cts/runs.json')))
    run = pick(runs, a.run)
    fig = figures(run)
    st = run['status']
    print('run %s (%s): %d cases, Pass %d, fail %s, %.1f h -> %s M of %s M pass, %s fail, %s hours' % (
        run['id'], run['date'], run['cases'], st.get('Pass', 0), fig['F'], run_hours(run), fig['P'], fig['N'], fig['F'], fig['H']))
    odd = {k: v for k, v in st.items() if k in ('Timeout', 'Crash', 'DeviceLost') and v}
    if odd.get('Timeout') and run.get('timeouts_cause') in TIMEOUT_CAUSES:
        print('timeouts: %d, cause "%s" (runs.json): the pages name them as a CPU-side shader compile limit'
              % (odd.pop('Timeout'), run['timeouts_cause']))
    if odd:
        print('note: the pages say "no GPU hangs"; this run has %s (partial groups: %s) and no known cause for them '
              '("timeouts_cause" in runs.json covers timeouts only): check that the wording still holds'
              % (', '.join('%s %d' % kv for kv in sorted(odd.items())), ', '.join(run.get('partial_groups', [])) or 'none'))
    texts, changed = {}, 0
    for path, tpl in PLACES:
        full = os.path.join(a.root, path)
        if path not in texts:
            texts[path] = open(full, encoding='utf-8').read()
        old = texts[path]
        hits = list(pattern(tpl).finditer(old))
        if len(hits) != 1:
            sys.exit('site_update: %s: the sentence "%s" is there %d times, not once (reworded by hand? update PLACES)'
                     % (path, tpl, len(hits)))
        texts[path] = old[:hits[0].start()] + tpl.format(**fig) + old[hits[0].end():]
    for path, new in texts.items():
        old = open(os.path.join(a.root, path), encoding='utf-8').read()
        if old == new:
            continue
        changed += 1
        if a.check:
            sys.stdout.writelines(difflib.unified_diff(old.splitlines(True), new.splitlines(True), 'a/' + path, 'b/' + path, n=0))
        else:
            open(os.path.join(a.root, path), 'w', encoding='utf-8').write(new)
            print('updated %s' % path)
    print(('%d of %d files %s' % (changed, len(texts), 'would change' if a.check else 'changed')) if changed else
          '%d files up to date' % len(texts))
    return 1 if a.check and changed else 0


if __name__ == '__main__':
    sys.exit(main())
