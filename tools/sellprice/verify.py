#!/usr/bin/env python3
"""Independent check of build/marthLootFix-SellPrice.esm against Starfield.esm. Uses its own parser.
Run: python3 -I verify.py [path-to-Starfield.esm]   (only the constants are taken from generate.py)"""
import importlib.util, mmap, os, struct, sys, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('gen', os.path.join(HERE, 'generate.py'))
gen = importlib.util.module_from_spec(spec); spec.loader.exec_module(gen)
OURS = os.path.join(HERE, 'build', gen.OUT_NAME)
fails = []

def check(ok, msg):
    print(('PASS  ' if ok else 'FAIL  ') + msg)
    if not ok: fails.append(msg)

def u32(b, o): return struct.unpack_from('<I', b, o)[0]

def parse_subs(b):
    o, r = 0, []
    while o < len(b):
        if o + 6 > len(b): raise ValueError('truncated subrecord header')
        s = bytes(b[o:o+4]).decode('latin1'); n = struct.unpack_from('<H', b, o+4)[0]
        if s == 'XXXX': raise ValueError('XXXX')
        if o + 6 + n > len(b): raise ValueError('subrecord overruns record')
        r.append((s, bytes(b[o+6:o+6+n]))); o += 6 + n
    return r

def parse_plugin(path, only=None):
    """(header dict, {label: [records]}, [labels]) with size checks on every group and record read."""
    f = open(path, 'rb')
    b = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
    if b[:4] != b'TES4': raise ValueError('no TES4')
    hsz = u32(b, 4)
    head = dict(flags=u32(b, 8), subs=parse_subs(b[24:24+hsz]), size=len(b))
    groups, order, o = {}, [], 24 + hsz
    while o < len(b):
        if b[o:o+4] != b'GRUP': raise ValueError('expected GRUP at %d' % o)
        gsz, label, gtype = u32(b, o+4), b[o+8:o+12].decode('latin1'), u32(b, o+12)
        if gsz < 24 or o + gsz > len(b): raise ValueError('group %s overruns file' % label)
        order.append(label)
        if only is None or label in only:
            if gtype != 0: raise ValueError('group %s type %d' % (label, gtype))
            recs, p, e = [], o + 24, o + gsz
            while p < e:
                sig = b[p:p+4].decode('latin1'); sz, fl, fid = struct.unpack_from('<III', b, p+4)
                if sig != label or p + 24 + sz > e: raise ValueError('bad record in group %s' % label)
                body = b[p+24:p+24+sz]
                if fl & 0x40000: body = zlib.decompress(body[4:])
                recs.append(dict(flags=fl, fid=fid, subs=parse_subs(body),
                                 formver=struct.unpack_from('<H', b, p+20)[0]))
                p += 24 + sz
            groups[label] = recs
        o += gsz
    return head, groups, order

def get(rec, sig): return [d for s, d in rec['subs'] if s == sig]
def edid(rec): return b''.join(get(rec, 'EDID')[:1]).rstrip(b'\0').decode('latin1')

def fresh_scan(groups):
    kw = {r['fid']: edid(r) for r in groups['KYWD']}
    skins = set()
    for r in groups['RACE']:
        skins.update(u32(d, 0) for d in get(r, 'WNAM'))
    gear = set()
    for r in groups['ARMO']:
        names = [kw.get(u32(d, i)) for d in get(r, 'KWDA') for i in range(0, len(d), 4)]
        skin = r['fid'] == gen.SKIN_NAKED or r['fid'] in skins or edid(r).startswith(gen.SKIN_PREFIX)
        if not skin and not r['flags'] & gen.NONPLAYABLE and set(names) & set(gen.ARMOR_KEYWORDS):
            gear.add(r['fid'])
    return gear

def split_perk(subs):
    """(head, entry blocks, tail)"""
    head, entries, tail, cur = [], [], [], None
    for s, d in subs:
        if s == 'PRKE': cur = []
        if cur is not None:
            cur.append((s, d))
            if s == 'PRKF': entries.append(cur); cur = None
        else:
            (tail if entries else head).append((s, d))
    return head, entries, tail

def mask(sub, changed):
    """A subrecord with the intended differences blanked out, for comparison with the precedent."""
    s, d = sub
    if s in changed: return (s, b'')
    if s == 'DATA' and len(d) == 3: return (s, d[2:])                 # tab count must match
    if s == 'CTDA': return (s, bytes([d[0] & 0xFE]) + d[1:12] + d[16:])  # param1 is the form list; OR flag cleared (checked apart)
    return (s, d)

def main():
    src = sys.argv[1] if len(sys.argv) > 1 else os.environ.get('STARFIELD_ESM')
    if not src:
        sys.exit('usage: verify.py path-to-Starfield.esm (or set STARFIELD_ESM)')
    head, ours, order = parse_plugin(OURS)
    _, van, _ = parse_plugin(src, only=['KYWD', 'RACE', 'ARMO', 'PERK'])

    want_flags = 0x1 | (0x100 if gen.LIGHT else 0)
    check(head['flags'] == want_flags, 'TES4 flags 0x%X == 0x%X' % (head['flags'], want_flags))
    masters = [d for s, d in head['subs'] if s == 'MAST']
    check(masters == [b'Starfield.esm\0'], 'master list is exactly Starfield.esm: %s' % masters)
    hedr = next(d for s, d in head['subs'] if s == 'HEDR')
    ver, nrec, nextid = struct.unpack('<fII', hedr)
    total = sum(len(v) for v in ours.values()) + len(order)
    check(abs(ver - gen.HEDR_VERSION) < 1e-6, 'HEDR version %.2f' % ver)
    check(nrec == total, 'HEDR record count %d == records+groups %d' % (nrec, total))
    check(order == ['FLST', 'PERK'] and all(len(ours[g]) == 1 for g in order), 'exactly one FLST and one PERK: %s' % order)
    flst, perk = ours['FLST'][0], ours['PERK'][0]
    flst_id, perk_id = 0x01000000 | gen.FLST_LOCAL_ID, 0x01000000 | gen.PERK_LOCAL_ID
    check(perk['fid'] == perk_id and edid(perk) == gen.PERK_EDID, 'PERK %08X %s' % (perk['fid'], edid(perk)))
    check(flst['fid'] == flst_id and edid(flst) == gen.FLST_EDID, 'FLST %08X %s' % (flst['fid'], edid(flst)))
    check(nextid > max(gen.PERK_LOCAL_ID, gen.FLST_LOCAL_ID), 'HEDR next object id 0x%X' % nextid)

    # form list
    listed = [u32(d, 0) for d in get(flst, 'LNAM')]
    scan = fresh_scan(van)
    check([s for s, d in flst['subs']] == ['EDID'] + ['LNAM'] * len(listed) + ['ANAM'], 'FLST layout EDID, LNAM*, ANAM')
    check(len(listed) == len(set(listed)), 'FLST has no duplicates')
    check(set(listed) == scan, 'FLST (%d) matches a fresh scan (%d)' % (len(listed), len(scan)))
    check(len(listed) > 0, 'FLST is not empty')

    # perk entry, decoded
    ohead, oent, otail = split_perk(perk['subs'])
    check(len(oent) == 1, 'PERK has one entry')
    e = dict(oent[0])
    check(e['PRKE'][0] == 2, 'entry type 2 (entry point)')
    check(e['DATA'][0] == 0x3C and e['DATA'][1] == 3, 'entry point 0x%02X, function %d' % (e['DATA'][0], e['DATA'][1]))
    value = struct.unpack('<f', e['EPFD'])[0]
    check(e['EPFT'] == b'\x01' and value == 0.25, 'EPFT float, value %r' % value)
    tabs = [d for s, d in oent[0] if s == 'PRKC']
    conds = [d for s, d in oent[0] if s == 'CTDA']
    check(tabs == [b'\x01'] and len(conds) == 1, 'one condition, on the item tab')
    c = conds[0]
    func, param = struct.unpack_from('<H', c, 8)[0], u32(c, 12)
    cmpval = struct.unpack_from('<f', c, 4)[0]
    check(func == 372 and param == flst_id and cmpval == 1.0 and c[0] & 0xE0 == 0,
          'condition %d on %08X == %r' % (func, param, cmpval))
    check(c[0] & 0x01 == 0, 'condition flags 0x%02X: no OR flag on the single condition' % c[0])

    # structure against the precedent
    pre = next(r for r in van['PERK'] if r['fid'] == gen.TEMPLATE_PERK)
    phead, pent, ptail = split_perk(pre['subs'])
    check(perk['flags'] == pre['flags'] and perk['formver'] == pre['formver'],
          'PERK record flags 0x%X, form version %d as in VendorModsNeon' % (perk['flags'], perk['formver']))
    text = {'EDID', 'FULL', 'DESC'}
    check([mask(x, text) for x in ohead] == [mask(x, text) for x in phead],
          'PERK head identical to precedent except EDID, FULL, DESC (perk DATA %s)' % dict(ohead)['DATA'].hex())
    check([mask(x, text) for x in otail] == [mask(x, text) for x in ptail], 'PERK tail identical except DESC')
    base = next(x for x in pent if x[0][1] == oent[0][0][1])
    kept, tab, seen = [], None, 0
    for s, d in base:
        if s == 'PRKC': tab = d[0]
        if tab == 0 and s in ('PRKC', 'CTDA'): continue
        if s == 'CTDA':
            seen += 1
            if seen > 1: continue
        kept.append((s, d))
    changed = {'EPFT', 'EPFD'}
    check([mask(x, changed) for x in oent[0]] == [mask(x, changed) for x in kept],
          'PERK entry identical to precedent except entry point, function, list, EPFT, EPFD, '
          'and the dropped owner tab and extra conditions')

    print('\nRESULT: %s' % ('ALL CHECKS PASSED' if not fails else '%d CHECK(S) FAILED' % len(fails)))
    sys.exit(1 if fails else 0)

if __name__ == '__main__':
    main()
