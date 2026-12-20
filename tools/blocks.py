#!/usr/bin/env python3
# blocks.py: `check` validates every blocks/<group>/<block>/block.toml (fields, files present, sha256, variants); `index` rewrites blocks/INDEX.md from them (T334).
import hashlib, os, sys, tomllib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BL = os.path.join(ROOT, 'blocks')
REQ = ('name', 'group', 'summary', 'licence', 'provides', 'needs', 'used_by', 'files', 'origin')
GROUPS = [
    ('host-platform', 'The part every large core brings with the board: HDMI and A/V out, audio out, DDR2, the RISC-V system and its menu interface, USB, network, pins, buttons, boot and flash; Gideon\'s generic VHDL; the menu bitstream.'),
    ('trx-services', 'The TRX modules a large core carries beside its machine: register window, DMA/freeze window, time-warp ring, drive debug.'),
    ('cpus', 'Processors: 6502 family, 65816, Z80 family, 68000 family, 6809, SPC700.'),
    ('video-chips', 'Video chips and video units of the machines.'),
    ('sound-chips', 'Sound chips and audio units.'),
    ('io-chips', 'I/O chips: CIA, VIA, PIA, CRTC, PPI, floppy controllers, USB HID, peripherals.'),
    ('drives-and-buses', 'Disk drives and the buses they sit on.'),
    ('memory-and-mappers', 'Memory expansion, cartridge ports and mappers, memory managers.'),
    ('chipsets', 'Whole chipsets that are more than one chip: the Amiga chipset, the C64 skeleton.'),
    ('reference-machines', 'One block per core of TRX64U MultiCore: the machine\'s own glue and build scripts, with the list of component blocks it is made of.'),
]

def blocks():
    for g in sorted(os.listdir(BL)):
        gd = os.path.join(BL, g)
        if not os.path.isdir(gd): continue
        for b in sorted(os.listdir(gd)):
            t = os.path.join(gd, b, 'block.toml')
            if os.path.exists(t):
                yield g, b, os.path.join(gd, b), tomllib.load(open(t, 'rb'))

def check():
    bad = 0
    for g, b, d, t in blocks():
        for f in REQ:
            if f not in t: print(f'{g}/{b}: field {f} missing'); bad += 1
        if t.get('group') != g or t.get('name') != b: print(f'{g}/{b}: name or group differs from the directory'); bad += 1
        listed = set(t['files'])
        for f in t['files']:
            p = os.path.join(d, f)
            if not os.path.isfile(p): print(f'{g}/{b}: {f} missing'); bad += 1; continue
            h = t.get('sha256', {}).get(f)
            if h and hashlib.sha256(open(p, 'rb').read()).hexdigest() != h: print(f'{g}/{b}: {f} sha256 differs'); bad += 1
        for v in t.get('variant', []):
            listed.add(v['file'])
            if not os.path.isfile(os.path.join(d, v['file'])): print(f'{g}/{b}: variant {v["file"]} missing'); bad += 1
        for lf in t.get('licence_files', []): listed.add(lf)
        for pf in t.get('provenance', []): listed.add(pf)
        for r, _, fs in os.walk(d):
            for fn in fs:
                rel = os.path.relpath(os.path.join(r, fn), d)
                if rel not in listed and rel not in ('block.toml', 'DEVIATIONS.md'):
                    print(f'{g}/{b}: {rel} is in no list of block.toml'); bad += 1
    print('blocks: %s' % ('ok' if not bad else f'{bad} problems'))
    return 1 if bad else 0

INTRO = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'index_intro.md')).read() if os.path.exists(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'index_intro.md')) else ''

def index():
    bl = list(blocks())
    out = [INTRO.rstrip('\n'), '', '## Blocks', '']
    for g, blurb in GROUPS:
        gb = [x for x in bl if x[0] == g]
        out += [f'### {g} ({len(gb)})', '', blurb, '']
        for _, b, d, t in gb:
            out.append(f'- [`{b}`]({g}/{b}/block.toml): {t["summary"]}')
            for p in t.get('part', []):
                out.append(f'  - part `{p["name"]}`: {p["summary"]}')
        out.append('')
    open(os.path.join(BL, 'INDEX.md'), 'w').write('\n'.join(out))
    print('INDEX.md:', len(bl), 'blocks')

if __name__ == '__main__':
    cmd = sys.argv[1] if len(sys.argv) > 1 else 'check'
    sys.exit(check() if cmd == 'check' else index() or 0)
