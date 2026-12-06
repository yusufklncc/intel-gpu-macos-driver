#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Decode debug.intelxefb_vrrlog (IntelXeFB's VRR event ring) into frame lengths, flip latencies and CoreDisplay's windows.

On the machine (as root; the ring records only while debug.intelxefb_vrrlog_on is 1):
    sysctl debug.intelxefb_vrrlog_on=1; sleep 5; sysctl debug.intelxefb_vrrlog_on=0
    sysctl -b debug.intelxefb_vrrlog > /tmp/vrrlog.bin
Then, here (python3 on a machine with developer tools; the hackintosh has none):
    python3 vrrlog.py vrrlog.bin [--line-us 3.851] [--events]

Ring layout (IntelXeFB.cpp VrrEv): u32 next index, then 8192 x {u32 us, u16 type, u16 x, u32 a, u32 b}; us is the
display's microsecond counter (TIMESTAMP_CTR / FRMTMSTMP). Types: 1 frame (x frames advanced, a FRMCOUNT, b
TRANS_VRR_VTOTAL_PREV: bits 19:0 the last frame's length in lines, bit 31 flip before the boundary, 30 after it, 29 after
the double-buffer point; Linux intel_vrr_regs.h), 2 flip (x op, a GGTT, b PIPEDSL), 3 flip done (x status + 8), 4 VBL
callbacks (x 1 frame, 2 tick), 5 LFC repeat, 6 push (x why), 7 VRR on/off (a vmin, b vmax), 8 timer poll,
9 CoreDisplay's window (x debug.intelxefb_vrr_window, a minExt, b maxExt lines past vmin).
"""
import argparse, struct, sys
from collections import Counter

NAMES = {1: 'frame', 2: 'flip', 3: 'done', 4: 'vbl', 5: 'lfc', 6: 'push', 7: 'state', 8: 'poll', 9: 'window'}


def load(path):
    raw = open(path, 'rb').read()
    if len(raw) < 4 + 16:
        sys.exit(f'{path}: {len(raw)} bytes, not a vrrlog dump')
    idx = struct.unpack_from('<I', raw, 0)[0]
    n = (len(raw) - 4) // 16
    ev = [struct.unpack_from('<IHHII', raw, 4 + 16 * i) for i in range(n)]
    order = [ev[(idx + i) % n] for i in range(n)] if idx >= n else ev[:idx]   # oldest first
    return [e for e in order if e[1]]


def d(a, b):   # microsecond counter, wraps at 2^32
    return (b - a) & 0xFFFFFFFF


def hist(vals, edges, unit):
    if not vals:
        return '  (none)'
    c = Counter()
    for v in vals:
        for lo, hi in edges:
            if lo <= v < hi:
                c[(lo, hi)] += 1
                break
    out = []
    for lo, hi in edges:
        if c[(lo, hi)]:
            out.append(f'  {lo:>7}-{hi:<7}{unit}: {c[(lo, hi)]:6d} ({100 * c[(lo, hi)] / len(vals):5.1f} %)')
    return '\n'.join(out)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('dump')
    p.add_argument('--line-us', type=float, default=2720 / 706.25, help='one line in us (default: the B580 panel, 2720 / 706.25 MHz)')
    p.add_argument('--events', action='store_true', help='print every event')
    a = p.parse_args()
    ev = load(a.dump)
    if not ev:
        sys.exit('empty ring: was debug.intelxefb_vrrlog_on 1?')
    if a.events:
        t0 = ev[0][0]
        for us, ty, x, va, vb in ev:
            print(f'{d(t0, us) / 1000:10.3f} ms {NAMES.get(ty, ty):6} x={x:<5} a=0x{va:08x} ({va}) b=0x{vb:08x} ({vb})')
    frames = [e for e in ev if e[1] == 1]
    iv = [d(x[0], y[0]) for x, y in zip(frames, frames[1:]) if 0 < d(x[0], y[0]) < 1000000]
    span = d(frames[0][0], frames[-1][0]) / 1e6 if len(frames) > 1 else 0
    print(f'{len(ev)} events, {len(frames)} frames over {span:.3f} s' + (f' ({(len(frames) - 1) / span:.1f} Hz on the panel)' if span else ''))
    edges = [(0, 5000), (5000, 6000), (6000, 8000), (8000, 11500), (11500, 16000), (16000, 20000), (20000, 22000), (22000, 10**9)]
    print('frame intervals (FRMTMSTMP to FRMTMSTMP):')
    print(hist(iv, edges, 'us'))
    vt = [x[4] & 0xFFFFF for x in frames if x[4]]
    if vt:
        print(f'TRANS_VRR_VTOTAL_PREV: min {min(vt)} max {max(vt)} lines ({min(vt) * a.line_us / 1000:.2f}-{max(vt) * a.line_us / 1000:.2f} ms), '
              f'flip before boundary {sum(1 for x in frames if x[4] >> 31 & 1)}, after {sum(1 for x in frames if x[4] >> 30 & 1)}, '
              f'after double-buffer {sum(1 for x in frames if x[4] >> 29 & 1)}')
    # each flip (op 2) to its completion (status 0 = on the panel), and to the next frame start
    lat, held, last_frame = [], [], None
    pend = None
    for e in ev:
        us, ty, x, va, vb = e
        if ty == 1:
            if pend is not None and pend[1] is None:
                pend[1] = us
            last_frame = us
        elif ty == 2 and x == 2:
            pend = [us, None, d(last_frame, us) if last_frame is not None else None]
        elif ty == 3 and pend is not None:
            if x == 8:
                lat.append(d(pend[0], us))
                if pend[1] is not None and pend[2] is not None:
                    held.append(pend[2] + d(pend[0], pend[1]))   # the frame the flip ended: its length in us
            pend = None
    print(f'flips armed -> on the panel ({len(lat)}):')
    print(hist(lat, [(0, 1000), (1000, 3000), (3000, 5600), (5600, 8000), (8000, 12000), (12000, 21000), (21000, 10**9)], 'us'))
    if held:
        print('length of the frame each flip ended (a frame a flip waited on past ~5.6 ms was held by FLIPLINE or not pushed):')
        print(hist(held, edges, 'us'))
    win = [(x[3], x[4]) for x in ev if x[1] == 9]
    if win:
        c = Counter(win)
        print(f'CoreDisplay windows ({len(win)}, policy {ev[[x[1] for x in ev].index(9)][2]}): most common (minExt, maxExt) lines past vmin:')
        for (mn, mx), k in c.most_common(8):
            print(f'  vmin+{mn} .. vmin+{mx}: {k} ({mn * a.line_us / 1000:.2f} .. {mx * a.line_us / 1000:.2f} ms past the shortest frame)')
    else:
        print('CoreDisplay windows: none in the ring (no transaction carried one, or an IntelXeFB before vrrfix)')
    # flips over time (vrrpace): the ring mixes a test with the idle desktop around it; its average hides a test at full rate
    fl = [x[0] for x in ev if x[1] == 2 and x[2] == 2]
    if len(fl) > 1:
        t0 = fl[0]
        rel = [d(t0, t) for t in fl]
        best, j = 0, 0
        for i in range(len(rel)):
            while rel[i] - rel[j] >= 1000000:
                j += 1
            best = max(best, i - j + 1)
        runs, run = [], 1
        for a_, b_ in zip(rel, rel[1:]):
            if b_ - a_ < 6000:
                run += 1
            else:
                runs.append(run); run = 1
        runs.append(run)
        print(f'flips: busiest 1 s window {best}; longest run of flips under 6 ms apart: {max(runs)}; per 500 ms from the oldest flip: '
              + ' '.join(f'{k * 0.5:.1f}s:{v}' for k, v in sorted(Counter(r // 500000 for r in rel).items())))
    pushes = Counter(x[2] for x in ev if x[1] == 6)
    if pushes:
        print('pushes by reason (0 VRR on, 2 flip, 3 home, 4 gamma, 5 plane on/off, 6 mode, 7 LFC repeat, 9 cursor): ' + ', '.join(f'{k}: {v}' for k, v in sorted(pushes.items())))


if __name__ == '__main__':
    main()
