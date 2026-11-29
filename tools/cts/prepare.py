#!/usr/bin/env python3
"""Build-Mac side of the full Vulkan CTS kit: split the complete vk-default mustpass into run groups.

One group per mustpass file (vk-default.txt lists 196 files, 3,215,124 cases for vulkan-cts-1.4.7.1), in mustpass order.
Writes, next to this script:
  lists/<group>.txt.gz   the group's cases, mustpass order (the runner splits them into shards on the hackintosh)
  groups.tsv             order<TAB>group<TAB>cases<TAB>mustpass file  (edit the order or delete lines to run fewer groups)
  MANIFEST               CTS tree commit/tag, sha256 of the deqp-vk this list belongs to, totals

Group names start with 'g' (tools/parity/cts_import.py reads <results>/[gp]*) and contain no '.'.

  python3 prepare.py --cts <dir with src/ (VK-GL-CTS checkout) and pkg/deqp-vk>
"""
import argparse, gzip, hashlib, os, re, subprocess

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--cts', required=True, help='a VK-GL-CTS build tree: <cts>/src (the checkout) and <cts>/pkg/deqp-vk')
    a = ap.parse_args()
    mp = os.path.join(a.cts, 'src/external/vulkancts/mustpass/main')
    files = [l.strip() for l in open(os.path.join(mp, 'vk-default.txt')) if l.strip()]
    os.makedirs(os.path.join(HERE, 'lists'), exist_ok=True)
    seen, total, rows = set(), 0, []
    for i, f in enumerate(files):
        name = 'g%03d_%s' % (i, re.sub(r'[^A-Za-z0-9]+', '-', f[len('vk-default/'):-len('.txt')]))
        cases = [l.strip() for l in open(os.path.join(mp, f)) if l.strip()]
        dup = [c for c in cases if c in seen]
        assert not dup, (f, dup[:3])
        seen.update(cases)
        with gzip.open(os.path.join(HERE, 'lists', name + '.txt.gz'), 'wt', compresslevel=9) as o:
            o.write('\n'.join(cases) + '\n')
        rows.append((i, name, len(cases), f))
        total += len(cases)
    with open(os.path.join(HERE, 'groups.tsv'), 'w') as o:
        for r in rows:
            o.write('%d\t%s\t%d\t%s\n' % r)
    git = lambda *c: subprocess.run(['git', '-C', os.path.join(a.cts, 'src')] + list(c), capture_output=True,
                                    text=True).stdout.strip()
    deqp = os.path.join(a.cts, 'pkg/deqp-vk')
    sha = hashlib.sha256(open(deqp, 'rb').read()).hexdigest() if os.path.exists(deqp) else 'unknown'
    with open(os.path.join(HERE, 'MANIFEST'), 'w') as o:
        o.write('cts_commit %s\ncts_tag %s\ndeqp_vk_sha256 %s\ngroups %d\ncases %d\n' % (
            git('rev-parse', 'HEAD'), git('describe', '--tags'), sha, len(rows), total))
    print('%d groups, %d cases, deqp-vk sha256 %s' % (len(rows), total, sha[:16]))


if __name__ == '__main__':
    main()
