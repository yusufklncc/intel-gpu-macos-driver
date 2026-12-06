#!/usr/bin/env python3
# Lists every xe RTP entry (xe_wa.c, xe_tuning.c, xe_hw_engine.c, xe_reg_whitelist.c) and every OOB rule
# (xe_wa_oob.rules, xe_device_wa_oob.rules) whose rules match a given IP, with xe_rtp.c's semantics for a device
# with standalone media (media >= 13.00): GRAPHICS_* rules match only on the primary GT, MEDIA_* only on the media GT.
# Engine classes and FUNC matchers are evaluated per engine class where they can be; unknown FUNCs are reported.
# usage: xe_rtp_match.py <linux xe dir> [graphics=2001] [media=1301] [platform=BATTLEMAGE] [sub=G21]
import re, sys

XE = sys.argv[1]
args = dict(a.split('=') for a in sys.argv[2:])
GFX = int(args.get('graphics', 2001)); MED = int(args.get('media', 1301))
PLAT = args.get('platform', 'BATTLEMAGE'); SUB = args.get('sub', 'G21')
DGFX = True
END = 10**9
FUNCS = {   # FUNC name -> (value, note); None = depends on engine (handled below)
	'xe_rtp_match_first_render_or_compute': None,
	'xe_rtp_match_even_instance': None,
	'xe_rtp_match_not_sriov_vf': (True, 'PF/native'),
	'xe_rtp_match_psmi_enabled': (False, 'configfs psmi off by default'),
	'xe_rtp_match_gt_has_discontiguous_dss_groups': ('?', 'B580 DSS 0xfffff: contiguous'),
	'xe_rtp_match_has_flat_ccs': (True, 'bmg_desc has_flat_ccs'),
	'xe_rtp_match_has_msix': ('?', 'MSI-X in Linux; MSI here'),
	'xe_rtp_match_always': (True, ''),
	'xe_rtp_cfeg_wmtp_disabled': ('?', 'XEHP_FUSE4 bit 20'),
	'xe_hw_engine_match_fixed_cslice_mode': ('?', '>1 CCS'),
	'match_not_render': None, 'match_has_mert': (False, 'bmg has no MERT'),
	'match_multi_queue_class': (False, 'graphics < 35'),
}

def split_top(s):
	out, depth, cur = [], 0, ''
	for ch in s:
		if ch == '(': depth += 1
		elif ch == ')': depth -= 1
		if ch == ',' and depth == 0:
			out.append(cur.strip()); cur = ''
		else: cur += ch
	if cur.strip(): out.append(cur.strip())
	return out

def ver(x):
	x = x.strip()
	return END if 'UNDEFINED' in x else int(x)

def item(r, gt, cls):
	"""True/False/'?' for one rule item on gt ('primary'/'media') and engine class (None = GT table)."""
	m = re.match(r'(\w+)\((.*)\)$', r, re.S)
	if not m:
		return {'IS_INTEGRATED': not DGFX, 'IS_DISCRETE': DGFX}.get(r, '?')
	k, a = m.group(1), split_top(m.group(2))
	if k == 'GRAPHICS_VERSION': return gt == 'primary' and GFX == ver(a[0])
	if k == 'GRAPHICS_VERSION_RANGE': return gt == 'primary' and ver(a[0]) <= GFX <= ver(a[1])
	if k == 'GRAPHICS_VERSION_ANY_GT': return GFX == ver(a[0])
	if k == 'MEDIA_VERSION': return gt == 'media' and MED == ver(a[0])
	if k == 'MEDIA_VERSION_RANGE': return gt == 'media' and ver(a[0]) <= MED <= ver(a[1])
	if k == 'MEDIA_VERSION_ANY_GT': return MED == ver(a[0])
	if k in ('GRAPHICS_STEP', 'MEDIA_STEP', 'PLATFORM_STEP'): return '?'
	if k == 'PLATFORM': return a[0] == PLAT
	if k == 'SUBPLATFORM': return a[0] == PLAT and a[1] == SUB
	if k in ('ENGINE_CLASS', 'NOT_ENGINE_CLASS'):
		if cls is None: return False
		v = cls == a[0]
		return v if k == 'ENGINE_CLASS' else not v
	if k == 'FUNC':
		f = a[0]
		if f == 'xe_rtp_match_first_render_or_compute': return cls == 'RENDER' if gt == 'primary' else False
		if f == 'xe_rtp_match_even_instance': return '?'
		if f == 'match_not_render': return cls is not None and cls != 'RENDER'
		v = FUNCS.get(f, ('?', 'unknown'))
		return v[0]
	return '?'

def conj(items, gt, cls):
	res = True
	for r in items:
		v = item(r, gt, cls)
		if v is False: return False
		if v == '?': res = '?'
	return res

def match(rules, gt, cls):
	alts, cur = [], []
	for r in rules:
		if r == 'OR': alts.append(cur); cur = []
		else: cur.append(r)
	alts.append(cur)
	res = False
	for a in alts:
		v = conj(a, gt, cls)
		if v is True: return True
		if v == '?': res = '?'
	return res

PRIMARY = ['RENDER', 'COMPUTE', 'COPY']
MEDIA = ['VIDEO_DECODE', 'VIDEO_ENHANCE', 'OTHER']

def tables(path):
	src = open(path).read()
	for tm in re.finditer(r'(\w+)\s*=\s*XE_RTP_TABLE_SR\(', src):
		name = tm.group(1); start = tm.end(); depth = 1; i = start
		while depth:
			depth += {'(': 1, ')': -1}.get(src[i], 0); i += 1
		body = src[start:i - 1]
		base_line = src[:start].count('\n') + 1
		for em in re.finditer(r'XE_RTP_NAME\("([^"]*)"\)', body):
			j = em.end()
			rm = re.search(r'XE_RTP_RULES\(', body[j:])
			k = j + rm.end(); d = 1; s = k
			while d:
				d += {'(': 1, ')': -1}.get(body[k], 0); k += 1
			rules = [re.sub(r'\s+', ' ', x) for x in split_top(body[s:k - 1])]
			am = re.search(r'XE_RTP_ACTIONS\(', body[k:])
			a0 = k + am.end(); d = 1; a = a0
			while d:
				d += {'(': 1, ')': -1}.get(body[a], 0); a += 1
			actions = re.sub(r'\s+', ' ', body[a0:a - 1])
			flags = ''
			fm = re.match(r'\s*,\s*XE_RTP_ENTRY_FLAG\((\w+)\)', body[a:])
			if fm: flags = fm.group(1)
			line = base_line + body[:em.start()].count('\n')
			yield name, em.group(1), line, rules, actions, flags

def show(fn):
	for tname, wa, line, rules, actions, flags in tables(XE + '/' + fn):
		gt_table = tname in ('gt_was', 'gt_tunings')
		hits = []
		for gt, classes in (('primary', PRIMARY), ('media', MEDIA)):
			if gt_table and flags != 'FOREACH_ENGINE':
				v = match(rules, gt, None)
				if v: hits.append(f'{gt}' + ('?' if v == '?' else ''))
			else:
				for c in classes:
					v = match(rules, gt, c)
					if v: hits.append(f'{gt}:{c}' + ('?' if v == '?' else ''))
		if hits:
			print(f'{fn}:{line} [{tname}] {wa}\n    rules: {", ".join(rules)}\n    on: {" ".join(hits)}\n    do: {actions[:300]}')

for fn in ('xe_wa.c', 'xe_tuning.c', 'xe_hw_engine.c', 'xe_reg_whitelist.c'):
	show(fn)

for fn in ('xe_wa_oob.rules', 'xe_device_wa_oob.rules'):
	name = None
	for n, l in enumerate(open(XE + '/' + fn), 1):
		if not l.strip() or l.lstrip().startswith('#'): continue
		parts = l.rstrip('\n').split(None, 1) if not l[0].isspace() else [None, l.strip()]
		if parts[0]: name = parts[0]
		rule = parts[1] if len(parts) > 1 else ''
		rules = [re.sub(r'\s+', ' ', x) for x in split_top(rule)]
		dev = fn.startswith('xe_device')
		hits = []
		for gt in (['primary'] if dev else ['primary', 'media']):
			v = match(rules, gt, None)
			if v: hits.append(gt + ('?' if v == '?' else ''))
		if hits: print(f'{fn}:{n} {name}: {rule}  -> {" ".join(hits)}')
