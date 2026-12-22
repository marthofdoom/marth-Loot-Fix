#!/usr/bin/env python3
"""Builds build/marthLootFix-SellPrice.esm: one perk that multiplies the sell price of armour and clothing,
and the form list it tests. Starfield.esm is the only master; nothing in it is overridden.
Run: python3 -I generate.py [path-to-Starfield.esm]   (or set STARFIELD_ESM)"""
import os, struct, sys, zlib

# ---------------------------------------------------------------------------
# The DLL depends on OUT_NAME, PERK_LOCAL_ID and the two editor ids.
# ---------------------------------------------------------------------------
OUT_NAME = 'marthLootFix-SellPrice.esm'
PERK_LOCAL_ID, PERK_EDID = 0x000800, 'marthLootFix_SellPricePerk'
FLST_LOCAL_ID, FLST_EDID = 0x000801, 'marthLootFix_SellPriceGear'
PERK_NAME = 'marth Loot Fix: Gear Sell Price'
SELL_MULT = 0.25
LIGHT = False             # True sets the light (small) flag; both local ids are in the light range
ENTRY_POINT, FUNCTION = 0x3C, 0x03      # sell price, multiply
EPFT_FLOAT = 0x01                       # EPFD is one float (Skill_Commerce, Vlad_VendorPerk)
COND_IN_LIST = 372
ARMOR_KEYWORDS = ['ArmorTypeSpacesuitBody', 'ArmorTypeSpacesuitHelmet', 'ArmorTypeSpacesuitBackpack',
                  'ArmorTypeApparelOrNakedBody', 'ArmorTypeApparelHead']
SKIN_PREFIX, SKIN_NAKED = 'Skin_', 0xD64
NONPLAYABLE = 0x4         # ARMO record flag
TEMPLATE_PERK = 0x2117CB  # VendorModsNeon: record layout and entry layout are copied from it

MASTER = 'Starfield.esm'
AUTHOR = 'marth Loot Fix'
DESC = 'Armour and clothing sell for a quarter of the vanilla price. Buy prices and weapons are unchanged.'
HEADER_VERSION = 582      # TES4 form version (same as the density plugin generator)
HEDR_VERSION = 0.96
HERE = os.path.dirname(os.path.abspath(__file__))

def split_subs(b):
    o, r = 0, []
    while o < len(b):
        s = bytes(b[o:o+4]); n = struct.unpack_from('<H', b, o+4)[0]
        assert s != b'XXXX', 'XXXX subrecord not handled'
        r.append((s, bytes(b[o+6:o+6+n]))); o += 6 + n
    assert o == len(b)
    return r

def sub(sig, data):
    assert len(data) < 65536
    return sig + struct.pack('<H', len(data)) + data

def zstr(s): return s.encode('latin1') + b'\0'

def read_groups(path, wanted):
    """{label: [(formid, flags, hdr24, subrecords)]} for the wanted top groups."""
    res = {}
    with open(path, 'rb') as f:
        head = f.read(24)
        assert head[:4] == b'TES4'
        f.seek(struct.unpack_from('<I', head, 4)[0], 1)
        while len(res) < len(wanted):
            g = f.read(24)
            if len(g) < 24: break
            size = struct.unpack_from('<I', g, 4)[0]
            label = g[8:12].decode('latin1')
            if label not in wanted:
                f.seek(size - 24, 1); continue
            buf = f.read(size - 24); p = 0; recs = []
            while p < len(buf):
                assert buf[p:p+4] != b'GRUP', 'nested group in simple top group'
                sz, fl, fid = struct.unpack_from('<III', buf, p+4)
                raw = buf[p+24:p+24+sz]
                if fl & 0x40000:
                    raw = zlib.decompress(raw[4:])
                recs.append((fid, fl, buf[p:p+24], split_subs(raw)))
                p += 24 + sz
            res[label] = recs
    missing = [w for w in wanted if w not in res]
    if missing:
        sys.exit('STOP: groups not found in %s: %s' % (MASTER, missing))
    return res

def edid(subs): return next((d.rstrip(b'\0').decode('latin1') for s, d in subs if s == b'EDID'), '')

def gear_list(groups):
    """Sorted [(formid, editorid)] of playable armour and clothing."""
    kw = {edid(s): fid for fid, fl, h, s in groups['KYWD']}
    missing = [k for k in ARMOR_KEYWORDS if k not in kw]
    if missing:
        sys.exit('STOP: keywords not found: %s' % missing)
    want = {kw[k] for k in ARMOR_KEYWORDS}
    race_skins = {struct.unpack('<I', d)[0] for fid, fl, h, s in groups['RACE'] for a, d in s if a == b'WNAM'}
    out = []
    for fid, fl, h, subs in groups['ARMO']:
        ed = edid(subs)
        if fl & NONPLAYABLE or fid == SKIN_NAKED or fid in race_skins or ed.startswith(SKIN_PREFIX):
            continue
        kws = {struct.unpack_from('<I', d, i)[0] for a, d in subs if a == b'KWDA' for i in range(0, len(d), 4)}
        if kws & want:
            out.append((fid, ed))
    return sorted(out)

def perk_body(template, flst_formid):
    """VendorModsNeon cut down to its first buy/sell entry block at priority 0, with our values."""
    names = [s for s, d in template]
    first = names.index(b'PRKE')
    after = len(names) - names[::-1].index(b'PRKF')
    entries, cur = [], []
    for s, d in template[first:after]:
        cur.append((s, d))
        if s == b'PRKF':
            entries.append(cur); cur = []
    entry = [e for e in entries if e[0][1] == bytes([2, 0, 0])]
    assert len(entry) == 1, 'template entry with rank 0, priority 0 not unique'
    out_entry, tab = [], None
    conds = 0
    for s, d in entry[0]:
        if s == b'PRKC':
            tab = d[0]
        if tab == 0 and s in (b'PRKC', b'CTDA'):
            continue                                   # no condition on the perk owner
        if s == b'DATA':
            d = bytes([ENTRY_POINT, FUNCTION, d[2]])   # d[2] = number of condition tabs
        elif s == b'CTDA':
            assert struct.unpack_from('<H', d, 8)[0] == COND_IN_LIST
            conds += 1
            if conds > 1:
                continue
            # the one condition left must not carry the template's OR flag (bit 0), or it would be OR-ed with nothing
            d = bytes([d[0] & 0xFE]) + d[1:12] + struct.pack('<I', flst_formid) + d[16:]
        elif s == b'EPFT':
            d = bytes([EPFT_FLOAT])
        elif s == b'EPFD':
            d = struct.pack('<f', SELL_MULT)
        out_entry.append((s, d))
    assert conds >= 1
    head = []
    for s, d in template[:first]:
        if s == b'EDID': d = zstr(PERK_EDID)
        elif s == b'FULL': d = zstr(PERK_NAME)         # not localized: inline strings
        elif s == b'DESC': d = b'\0'
        head.append((s, d))
    tail = [(s, b'\0' if s == b'DESC' else d) for s, d in template[after:]]
    return b''.join(sub(s, d) for s, d in head + out_entry + tail)

def record(sig, formid, form_version, body):
    return sig + struct.pack('<IIIIHH', len(body), 0, formid, 0, form_version, 0) + body

def group(label, content):
    return b'GRUP' + struct.pack('<I', 24 + len(content)) + label + struct.pack('<IHHI', 0, 0, 0, 0) + content

def main():
    src = sys.argv[1] if len(sys.argv) > 1 else os.environ.get('STARFIELD_ESM')
    if not src:
        sys.exit('usage: generate.py path-to-Starfield.esm (or set STARFIELD_ESM)')
    groups = read_groups(src, ['KYWD', 'RACE', 'ARMO', 'FLST', 'PERK'])
    gear = gear_list(groups)
    template = [r for r in groups['PERK'] if r[0] == TEMPLATE_PERK]
    assert len(template) == 1 and edid(template[0][3]) == 'VendorModsNeon', 'template perk not found'
    perk_formver = struct.unpack_from('<H', template[0][2], 20)[0]
    flst_formver = struct.unpack_from('<H', groups['FLST'][0][2], 20)[0]

    mi = 1 << 24                                       # our own records: one master
    flst_body = (sub(b'EDID', zstr(FLST_EDID))
                 + b''.join(sub(b'LNAM', struct.pack('<I', fid)) for fid, ed in gear)
                 + sub(b'ANAM', struct.pack('<I', 0)))
    flst = record(b'FLST', mi | FLST_LOCAL_ID, flst_formver, flst_body)
    perk = record(b'PERK', mi | PERK_LOCAL_ID, perk_formver, perk_body(template[0][3], mi | FLST_LOCAL_ID))
    out_groups = group(b'FLST', flst) + group(b'PERK', perk)    # same group order as Starfield.esm

    n_records = 2 + 2                                  # the header counts groups too
    tes4_body = (sub(b'HEDR', struct.pack('<fII', HEDR_VERSION, n_records, max(PERK_LOCAL_ID, FLST_LOCAL_ID) + 1))
                 + sub(b'CNAM', zstr(AUTHOR))
                 + sub(b'SNAM', zstr(DESC))
                 + sub(b'MAST', zstr(MASTER))
                 + sub(b'BNAM', b'Main\0')
                 + sub(b'INCC', struct.pack('<I', 0)))
    flags = 0x1 | (0x100 if LIGHT else 0)              # ESM, optionally small
    tes4 = b'TES4' + struct.pack('<IIIIHH', len(tes4_body), flags, 0, 0, HEADER_VERSION, 0) + tes4_body
    out = os.path.join(HERE, 'build')
    os.makedirs(out, exist_ok=True)
    path = os.path.join(out, OUT_NAME)
    with open(path, 'wb') as f:
        f.write(tes4 + out_groups)
    print('wrote %s (%d bytes); form list: %d armour and clothing records' % (OUT_NAME, len(tes4) + len(out_groups), len(gear)))
    for fid, ed in gear[::max(1, len(gear) // 8)]:
        print('  %06X %s' % (fid, ed))

if __name__ == '__main__':
    main()
