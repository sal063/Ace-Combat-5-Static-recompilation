"""Tests for texpack_check.py with tiny made-up packs (no game data).

    python -I tools/texpacks/test_texpack_check.py
"""
import io
import json
import os
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import texpack_check as tc   # noqa: E402

T8 = 0x13
T4 = 0x14


def bits(psm, w, h):
    return psm | (w.bit_length() - 1) << 6 | (h.bit_length() - 1) << 10


def pcsx2_name(tex, clut, psm, w, h, region=None):
    s = '%x' % tex
    if clut is not None:
        s += '-%x' % clut
    if region:
        s += '-r%dx%d' % region
    return s + '-%08x.png' % bits(psm, w, h)


def png_bytes(w, h, alpha=255, ctype=6, filt=0):
    """An 8-bit PNG; alpha is a value or a function of (x, y)."""
    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
    bpp = 4 if ctype == 6 else 3
    raw = bytearray()
    prev = bytearray(w * bpp)
    for y in range(h):
        row = bytearray()
        for x in range(w):
            a = alpha(x, y) if callable(alpha) else alpha
            row += bytes([x & 255, y & 255, 7, a][:bpp])
        if filt == 1:            # Sub
            enc = bytearray(row)
            for i in range(len(row) - 1, bpp - 1, -1):
                enc[i] = (row[i] - row[i - bpp]) & 255
        elif filt == 2:          # Up
            enc = bytearray((a - b) & 255 for a, b in zip(row, prev))
        else:
            enc = row
        raw += bytes([filt]) + enc
        prev = row
    ihdr = struct.pack('>IIBBBBB', w, h, 8, ctype, 0, 0, 0)
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', ihdr)
            + chunk(b'IDAT', zlib.compress(bytes(raw))) + chunk(b'IEND', b''))


def jpeg_bytes(w, h):
    """Just enough JPEG for a header reader: SOI, an APP0, SOF0, EOI."""
    app0 = b'\xff\xe0' + struct.pack('>H', 16) + b'JFIF\x00' + b'\x01\x01\x00\x00\x01\x00\x01\x00\x00'
    sof = b'\xff\xc0' + struct.pack('>HBHHB', 11, 8, h, w, 1) + b'\x01\x11\x00'
    return b'\xff\xd8' + app0 + sof + b'\xff\xd9'


class Folder:
    def __init__(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = os.path.join(self.tmp.name, 'texture_replacements')
        os.makedirs(self.root)

    def put(self, rel, data):
        p = os.path.join(self.root, *rel.split('/'))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, 'wb') as f:
            f.write(data if isinstance(data, bytes) else data.encode())
        return p

    def run(self, **kw):
        kw.setdefault('alpha_samples', 50)
        return tc.analyse(self.root, **kw)

    def close(self):
        self.tmp.cleanup()


def pack(rep, name):
    return next(p for p in rep['packs'] if p['name'] == name)


def messages(p):
    return [(x['file'], x['message'], x.get('fix')) for x in p['problems']]


class Names(unittest.TestCase):
    def test_parse_pcsx2_forms(self):
        self.assertEqual(tc.parse_pcsx2('abc-def-00001554.png'), (0xabc, 0xdef, 0x1554, 0, 0))
        self.assertEqual(tc.parse_pcsx2('abc-00001554.PNG'), (0xabc, None, 0x1554, 0, 0))
        self.assertEqual(tc.parse_pcsx2('abc-def-r64x64-00003013.png'),
                         (0xabc, 0xdef, 0x3013, 64, 64))
        self.assertEqual(tc.parse_pcsx2('abc-def-00005554.png')[2], 0x1554)   # bit 14 unused
        for bad in ('abc-def-1554.png', 'abc.png', 'abc-def-00001554.jpg',
                    'abc-def-r2000x64-00001554.png', '1234567890abcdef0-1-00001554.png',
                    'abc-def-00001554 (1).png'):
            self.assertIsNone(tc.parse_pcsx2(bad), bad)

    def test_terrain_names(self):
        self.assertEqual(tc.terrain_hash('0123456789ABCDEF.jpg'), 0x0123456789ABCDEF)
        self.assertIsNone(tc.terrain_hash('0123456789ABCDE.jpg'))
        self.assertTrue(tc.in_terrain_folder(('textures', 'Terrain', 'm01a', 'x.jpg')))
        self.assertFalse(tc.in_terrain_folder(('textures', 'm01a', 'x.jpg')))


class Schemes(unittest.TestCase):
    def setUp(self):
        self.f = Folder()

    def tearDown(self):
        self.f.close()

    def test_each_scheme_and_scale(self):
        f = self.f
        f.put('hd/' + pcsx2_name(0x11, 0x22, T8, 32, 32), png_bytes(128, 128))          # 4x
        f.put('hd/' + pcsx2_name(0x12, 0x22, T4, 16, 16), png_bytes(32, 32))            # 2x
        f.put('hd/' + pcsx2_name(0x13, 0x22, T8, 512, 512, (64, 64)), png_bytes(256, 256))
        f.put('hd/' + pcsx2_name(0x14, 0x22, T8, 32, 32), png_bytes(48, 48))            # 1.5x
        f.put('hd/' + pcsx2_name(0x15, 0x22, T8, 32, 32), png_bytes(128, 64))           # aspect
        f.put('hd/' + pcsx2_name(0x16, 0x22, T8, 32, 32), png_bytes(16, 16))            # smaller
        f.put('hd/' + pcsx2_name(0x17, 0x22, T8, 16, 16), png_bytes(128, 128))          # 8x
        f.put('buttons/' + pcsx2_name(0x18, 0x22, T4, 32, 32), png_bytes(32, 32))       # 1x
        f.put('ground/textures/terrain/m01a/00000000000000AA.jpg', jpeg_bytes(256, 256))
        f.put('ground/textures/terrain/m01a/readme.txt', 'x')
        rep = f.run()
        hd = pack(rep, 'hd')
        self.assertEqual(hd['kinds'], {'pcsx2': 6, 'region': 1})
        h = hd['scale_histogram']
        self.assertEqual((h['4x'], h['2x'], h['non-integer'], h['aspect mismatch'],
                          h['smaller (ignored)'], h['other integer']), (2, 1, 1, 1, 1, 1))
        self.assertEqual(len(hd['above_max_scale']), 1)
        self.assertTrue(any('smaller than the original' in m for _, m, _ in messages(hd)))
        self.assertEqual(pack(rep, 'buttons')['kinds'], {'override': 1})
        g = pack(rep, 'ground')
        self.assertEqual(g['kinds'], {'terrain': 1})
        self.assertEqual(g['formats'], {'jpeg': 1})
        self.assertEqual(g['scale_histogram'], {'4x': 1})
        # 256x256 at max scale 2 is halved once: 128*128*4*4/3 bytes
        rep2 = f.run(max_scale=2)
        self.assertAlmostEqual(pack(rep2, 'ground')['memory_mb_all_loaded'],
                               round(128 * 128 * 4 * 4 // 3 / 2**20, 1))

    def test_region_with_one_side(self):
        # -r0x448-: only the height is clamped; the width is the texture's (512).
        n = '%x-%x-r0x448-%08x.png' % (0x19, 0x22, bits(T8, 512, 512))
        self.f.put('hd/' + n, png_bytes(2048, 1792))
        p = pack(self.f.run(), 'hd')
        self.assertEqual(p['kinds'], {'region': 1})
        self.assertEqual(p['scale_histogram'], {'4x': 1})

    def test_bad_names_and_fixes(self):
        f = self.f
        good = pcsx2_name(0x21, 0x22, T8, 32, 32)
        f.put('p/' + good[:-4] + ' (1).png', png_bytes(64, 64))
        f.put('p/' + '21-22-1cd3.png', png_bytes(64, 64))                  # short bits
        f.put('p/' + good[:-4] + '.png.png', png_bytes(64, 64))
        f.put('p/' + good[:-4] + '.jpg', png_bytes(64, 64))                # PNG data, .jpg
        f.put('p/' + pcsx2_name(0x23, 0x22, T8, 32, 32)[:-4] + '.jpg', jpeg_bytes(64, 64))
        f.put('p/0123456789abcdef_32x32.png', png_bytes(32, 32))           # a dump name
        f.put('p/AABBCCDDEEFF0011.jpg', jpeg_bytes(256, 256))              # tile, no folder
        f.put('p/terrain/AABBCCDDEEFF0012.png', jpeg_bytes(256, 256))      # JPEG named .png
        f.put('p/empty-00001554.png', b'')
        f.put('p/' + pcsx2_name(0x24, 0x22, T8, 32, 32), b'not a png at all')
        f.put('p/thing.dds', b'DDS ' + b'\0' * 60)
        f.put('p/hello.zip', b'PK\x03\x04')
        rep = f.run()
        p = pack(rep, 'p')
        msgs = messages(p)
        by_file = {m[0]: m for m in msgs}
        self.assertEqual(by_file['p/'[2:] + good[:-4] + ' (1).png'][2], good)
        self.assertEqual(by_file['21-22-1cd3.png'][2], '21-22-00001cd3.png')
        self.assertEqual(by_file[good[:-4] + '.png.png'][2], good)
        self.assertEqual(by_file[good[:-4] + '.jpg'][2], good)
        self.assertIn('must be .png', by_file[pcsx2_name(0x23, 0x22, T8, 32, 32)[:-4] + '.jpg'][1])
        self.assertIn('texture dump', by_file['0123456789abcdef_32x32.png'][1])
        self.assertEqual(by_file['AABBCCDDEEFF0011.jpg'][2], 'terrain/AABBCCDDEEFF0011.jpg')
        self.assertEqual(by_file['terrain/AABBCCDDEEFF0012.png'][2], 'terrain/AABBCCDDEEFF0012.jpg')
        self.assertIn('empty', by_file['empty-00001554.png'][1])
        self.assertIn('not an image', by_file[pcsx2_name(0x24, 0x22, T8, 32, 32)][1])
        self.assertIn('.dds', by_file['thing.dds'][1])
        self.assertIn('archive', by_file['hello.zip'][1])
        self.assertEqual(p['files'], 0)
        self.assertGreaterEqual(rep['errors'], 10)
        self.assertEqual(len(rep['fix_plan']), 6)

    def test_fix_names_copy_only(self):
        f = self.f
        good = pcsx2_name(0x31, 0x22, T8, 32, 32)
        src = f.put('p/' + good[:-4] + ' (1).png', png_bytes(64, 64))
        f.put('p/0011223344556677.jpg', jpeg_bytes(256, 256))
        plan = []
        tc.analyse(f.root, alpha_samples=0, fix_plan=plan)
        dest = os.path.join(f.tmp.name, 'fixed')
        out = io.StringIO()
        self.assertEqual(tc.fix_names(f.root, dest, plan, out), 2)
        self.assertTrue(os.path.isfile(src))                                  # input untouched
        self.assertTrue(os.path.isfile(os.path.join(dest, 'p', good)))
        self.assertTrue(os.path.isfile(os.path.join(dest, 'p', 'terrain', '0011223344556677.jpg')))
        rep = tc.analyse(dest, alpha_samples=0)
        self.assertEqual(rep['errors'], 0)
        with self.assertRaises(SystemExit):                                   # exists
            tc.fix_names(f.root, dest, plan, out)
        with self.assertRaises(SystemExit):                                   # inside input
            tc.fix_names(f.root, os.path.join(f.root, 'sub'), plan, out)
        self.assertFalse(os.path.exists(os.path.join(f.root, 'sub')))

    def test_duplicates_inside_pack(self):
        f = self.f
        f.put('g/terrain/m01a/00000000000000BB.jpg', jpeg_bytes(256, 256))
        f.put('g/terrain/m02a/00000000000000bb.jpg', jpeg_bytes(256, 256))
        rep = f.run()
        g = pack(rep, 'g')
        self.assertEqual(g['duplicates_inside'], 1)
        d = [x for x in g['problems'] if 'same texture' in x['message']]
        self.assertEqual(d[0]['level'], 'info')              # same size: harmless
        self.assertEqual(d[0]['file'], 'terrain/m02a/00000000000000bb.jpg')


class Priority(unittest.TestCase):
    def setUp(self):
        self.f = Folder()
        n = pcsx2_name(0x41, 0x22, T4, 32, 32)
        self.name = n
        self.f.put('a-pack/' + n, png_bytes(128, 128))
        self.f.put('b-pack/' + n, png_bytes(64, 64))
        self.f.put('xbox-buttons/' + n, png_bytes(32, 32))
        self.f.put('_index/readme.txt', 'not a pack')
        self.f.put('.hidden/' + n, png_bytes(32, 32))

    def tearDown(self):
        self.f.close()

    def winners(self, rep):
        return {(c['winner'], c['loser']): c['count'] for c in rep['conflicts']}

    def test_default_order(self):
        rep = self.f.run()
        self.assertEqual([p['name'] for p in rep['packs']], ['xbox-buttons', 'a-pack', 'b-pack'])
        self.assertEqual(rep['not_packs'], ['.hidden', '_index'])
        self.assertEqual(self.winners(rep), {('xbox-buttons', 'a-pack'): 1,
                                             ('xbox-buttons', 'b-pack'): 1})

    def test_priority_and_disabled(self):
        self.f.put('priority.txt', '# my order\r\nb-pack/\r\n-xbox-buttons\r\nmissing\r\n')
        rep = self.f.run()
        self.assertEqual([p['name'] for p in rep['packs']], ['b-pack', 'xbox-buttons', 'a-pack'])
        self.assertFalse(pack(rep, 'xbox-buttons')['enabled'])
        self.assertEqual(self.winners(rep), {('b-pack', 'a-pack'): 1})
        self.assertEqual(rep['priority']['disabled'], ['xbox-buttons'])
        self.assertTrue(any("'missing'" in w for w in rep['priority']['warnings']))
        out = io.StringIO()
        tc.text_report(rep, out=out)
        self.assertIn('b-pack wins over a-pack for 1 name', out.getvalue())
        self.assertIn('[DISABLED]', out.getvalue())

    def test_loose_files(self):
        self.f.put(self.name, png_bytes(32, 32))
        rep = self.f.run()
        self.assertEqual(rep['loose_files'], [self.name])


class PackToml(unittest.TestCase):
    def setUp(self):
        self.f = Folder()
        self.f.put('p/' + pcsx2_name(0x51, 0x22, T8, 32, 32), png_bytes(64, 64, alpha=128))

    def tearDown(self):
        self.f.close()

    def test_pack_and_alpha_files_sections(self):
        with open(os.path.join(self.f.root, 'pack.toml'), 'w') as f:
            f.write('[pack]\nname = "S"\n[alpha_files]\n"a-b-00000013" = "full-255"\n"c" = "x"\n')
        data, probs = tc.read_toml(os.path.join(self.f.root, 'pack.toml'))
        self.assertEqual(data, {'name': 'S', 'alpha_files': {'a-b-00000013': 'full-255'}})
        self.assertEqual([level for level, _ in probs], ['error'])

    def test_valid(self):
        self.f.put('p/pack.toml', 'name = "Test"\nauthor = "Me"\nversion = "1.0"\n'
                   'alpha = "pcsx2-128"\npriority = 5\nlicense = "personal use"\n')
        p = pack(self.f.run(), 'p')
        self.assertEqual(p['pack_toml']['licence'], 'personal use')
        self.assertEqual(p['pack_toml']['priority'], 5)
        self.assertFalse([x for x in p['problems'] if x['file'] == 'pack.toml'])

    def test_invalid(self):
        self.f.put('p/pack.toml', 'name = "Test"\nalpha = "half"\ncolour = "red"\npriority = "high"\n')
        p = pack(self.f.run(), 'p')
        msgs = ' '.join(x['message'] for x in p['problems'] if x['file'] == 'pack.toml')
        self.assertIn("alpha = 'half'", msgs)
        self.assertIn("unknown key 'colour'", msgs)
        self.assertIn("'priority' should be a whole number", msgs)

    def test_broken_toml(self):
        self.f.put('p/pack.toml', 'name = "unterminated\n')
        p = pack(self.f.run(), 'p')
        self.assertTrue(any('not valid TOML' in x['message'] for x in p['problems']))

    def test_alpha_mismatch(self):
        self.f.put('p/pack.toml', 'alpha = "full-255"\n')
        p = pack(self.f.run(), 'p')
        self.assertEqual(p['alpha']['guess'], 'pcsx2-128')
        self.assertTrue(any('pack.toml says' in x['message'] for x in p['problems']))


class Alpha(unittest.TestCase):
    def setUp(self):
        self.f = Folder()

    def tearDown(self):
        self.f.close()

    def test_sampler_unfilters(self):
        fn = lambda x, y: (x * 7 + y * 3) & 255
        for filt in (0, 1, 2):
            p = self.f.put('t%d.png' % filt, png_bytes(9, 5, alpha=fn, filt=filt))
            vals = tc.png_alpha_sample(p)['values']
            self.assertEqual(vals, [fn(x, y) for y in range(5) for x in range(9)], filt)

    def test_classes(self):
        self.assertEqual(tc.classify_alpha([127, 128, 128, 0]), 'pcsx2-128')
        self.assertEqual(tc.classify_alpha([255, 200, 0]), 'full-255')
        self.assertEqual(tc.classify_alpha([255, 0]), 'binary')
        self.assertEqual(tc.classify_alpha([255, 255]), 'opaque-255')
        self.assertEqual(tc.classify_alpha([]), 'no-alpha')

    def test_pack_hints(self):
        for i in range(6):
            self.f.put('half/' + pcsx2_name(0x60 + i, 1, T8, 8, 8),
                       png_bytes(32, 32, alpha=lambda x, y: 127 if x % 3 else 128))
            self.f.put('full/' + pcsx2_name(0x70 + i, 1, T8, 8, 8),
                       png_bytes(32, 32, alpha=lambda x, y: 255 if x % 2 else 180))
        self.f.put('rgb/' + pcsx2_name(0x80, 1, T8, 8, 8), png_bytes(32, 32, ctype=2))
        rep = self.f.run()
        a = pack(rep, 'half')['alpha']
        self.assertEqual((a['guess'], a['many_127_128']), ('pcsx2-128', 6))
        self.assertEqual(pack(rep, 'full')['alpha']['guess'], 'full-255')
        r = pack(rep, 'rgb')['alpha']
        self.assertEqual((r['sampled'], r['without_alpha_channel']), (0, 1))


class Index(unittest.TestCase):
    def setUp(self):
        self.f = Folder()
        f = self.f
        self.a = pcsx2_name(0x91, 0x22, T8, 32, 32)
        self.b = pcsx2_name(0x92, 0x22, T8, 32, 32)
        self.c = pcsx2_name(0x93, 0x22, T8, 512, 512, (64, 64))
        f.put('hd/' + self.a, png_bytes(128, 128))          # 4x, drawn 300 times
        f.put('hd/' + self.b, png_bytes(64, 64))            # 2x, drawn 100 times
        f.put('hd/' + self.c, png_bytes(256, 256))          # region 4x
        f.put('hd/' + pcsx2_name(0x99, 0x22, T8, 32, 32), png_bytes(64, 64))   # never seen
        f.put('g/terrain/00000000000000CC.jpg', jpeg_bytes(256, 256))
        rows = ['name,kind,orig_w,orig_h,psm,count,first_field',
                '%s,pcsx2,32,32,T8,300,10' % self.a[:-4],
                '%s,pcsx2,32,32,T8,100,20' % self.b[:-4].upper(),   # case does not matter
                '%s,region,64,64,T8,50,30' % self.c[:-4],
                '00000000000000CC,terrain,64,64,T8,400,40',
                '00000000000000DD,terrain,64,64,T8,100,41',         # no tile
                'aaaa-bbbb-00001554,pcsx2,32,32,T8,50,50',          # no file
                'zzz,pcsx2,1,1,T8,1,1']                             # junk
        f.put('_index/SLUS-20851_seen.csv', '\n'.join(rows) + '\n')

    def tearDown(self):
        self.f.close()

    def test_coverage_and_quality(self):
        rep = self.f.run()
        cov = rep['coverage']
        t = cov['total']
        self.assertEqual((t['names'], t['covered']), (6, 4))
        self.assertEqual((t['draws'], t['covered_draws']), (1000, 850))
        self.assertEqual(cov['by_kind']['terrain'], {'names': 2, 'covered': 1,
                                                     'draws': 500, 'covered_draws': 400})
        self.assertEqual(cov['most_drawn_without_replacement'][0]['name'], '00000000000000DD')
        hd = pack(rep, 'hd')
        self.assertEqual(hd['seen']['files_used'], 3)
        self.assertEqual(hd['seen']['draws'], 450)
        self.assertEqual(hd['seen']['scale_histogram_seen'], {'4x': 2, '2x': 1})
        self.assertTrue(any('not understood' in p for p in rep['index']['problems']))
        out = io.StringIO()
        tc.text_report(rep, out=out)
        self.assertIn('by draws: 85.0%', out.getvalue())
        json.dumps(rep, default=str)

    def test_index_size_overrides_name(self):
        # The index says the original was 64x64: the 128x128 file is then 2x.
        p = os.path.join(self.f.root, '_index', 'SLUS-20851_seen.csv')
        with open(p, 'w') as fh:
            fh.write('name,kind,orig_w,orig_h,psm,count,first_field\n%s,pcsx2,64,64,T8,5,1\n'
                     % self.a[:-4])
        hd = pack(self.f.run(), 'hd')
        self.assertEqual(hd['seen']['scale_histogram_seen'], {'2x': 1})
        self.assertEqual(len(hd['seen']['index_size_differs']), 1)

    def test_without_index(self):
        os.remove(os.path.join(self.f.root, '_index', 'SLUS-20851_seen.csv'))
        rep = self.f.run()
        self.assertIsNone(rep['coverage'])
        out = io.StringIO()
        tc.text_report(rep, out=out)
        self.assertIn('Cannot be judged without the seen index', out.getvalue())


class ReadOnly(unittest.TestCase):
    def test_nothing_written(self):
        f = Folder()
        try:
            f.put('p/' + pcsx2_name(1, 2, T8, 8, 8) + ' (1).png', png_bytes(32, 32))
            f.put('priority.txt', 'p\n')
            before = sorted((r, d, tuple(sorted(fs)), ) for r, d, fs in os.walk(f.root))
            stamps = {os.path.join(r, n): os.stat(os.path.join(r, n)).st_mtime_ns
                      for r, _, fs in os.walk(f.root) for n in fs}
            buf = io.StringIO()
            old = sys.stdout
            sys.stdout = buf
            try:
                code = tc.main([f.root, '--json'])
            finally:
                sys.stdout = old
            self.assertEqual(code, 1)
            json.loads(buf.getvalue())
            after = sorted((r, d, tuple(sorted(fs)), ) for r, d, fs in os.walk(f.root))
            self.assertEqual(before, after)
            for p, t in stamps.items():
                self.assertEqual(os.stat(p).st_mtime_ns, t)
        finally:
            f.close()


if __name__ == '__main__':
    unittest.main()
