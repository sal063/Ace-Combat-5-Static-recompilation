#!/usr/bin/env python3
"""Check texture replacement packs for the AC5 port.

    python tools/texpacks/texpack_check.py [FOLDER] [--json] [--index CSV]
                                           [--max-scale N] [--budget-mb N]
                                           [--fix-names COPY]

FOLDER defaults to texture_replacements (in the current folder, else next to
this repository).  Each folder directly inside it is one pack; folders starting
with '_' or '.' are not packs.  The checker only reads: it opens each image to
read its header and, for a sample of PNGs, the first rows of alpha.  Nothing in
FOLDER is written.  --fix-names copies FOLDER to a new folder you name and
renames files there only.

The names it accepts are the ones runtime/src/ps2_texrep.c accepts:
  * PCSX2 names:  TEXhash[-CLUThash][-rWxH]-BITS.png   (BITS is 8 hex digits)
  * Enhancer ground tiles: <16 hex digits>.jpg/.jpeg/.png inside a folder
    called 'terrain' (at any depth inside the pack)
A PCSX2 file of exactly the original size replaces the game's pixels in place
(a "same-size override", as the Xbox button files are); a larger one is loaded
beside the original.  Python 3 standard library only.
"""
import argparse
import csv
import io
import json
import os
import re
import shutil
import struct
import sys
import zlib

try:
    import tomllib                      # Python 3.11+
except ImportError:                     # pragma: no cover
    tomllib = None

SERIAL = 'SLUS-20851'
INDEX_REL = os.path.join('_index', SERIAL + '_seen.csv')
INDEX_HEADER = ['name', 'kind', 'orig_w', 'orig_h', 'psm', 'count', 'first_field']
BUTTONS = 'xbox-buttons'                # ranked above other unlisted packs
MAX_DIM = 4096                          # the runtime reads nothing larger
ALPHA_PIXELS = 16384                    # alpha values read per sampled PNG

PSM_NAMES = {0x00: 'CT32', 0x01: 'CT24', 0x02: 'CT16', 0x0A: 'CT16S',
             0x13: 'T8', 0x14: 'T4', 0x1B: 'T8H', 0x24: 'T4HL', 0x2C: 'T4HH',
             0x30: 'Z32', 0x31: 'Z24', 0x32: 'Z16', 0x3A: 'Z16S'}
PSM_NOT_REPLACED = {0x01, 0x02, 0x0A}   # CT24/CT16 not handled

TOML_KEYS = {
    'name': str, 'author': str, 'version': str, 'source': str,
    'licence': str, 'notes': str, 'alpha': str, 'priority': int,
}
TOML_ALIASES = {'license': 'licence', 'alpha_convention': 'alpha',
                'licence_note': 'licence', 'note': 'notes'}
ALPHA_VALUES = ('pcsx2-128', 'full-255')

DOC_EXTS = {'.txt', '.md', '.toml', '.json', '.ini', '.nfo', '.url', '.pdf',
            '.htm', '.html', '.rtf', '.csv', '.log'}
IMAGE_EXTS = {'.png', '.jpg', '.jpeg'}
OTHER_IMAGE_EXTS = {'.dds', '.bmp', '.tga', '.webp', '.gif', '.tif', '.tiff',
                    '.psd', '.ktx', '.ktx2', '.avif'}
ARCHIVE_EXTS = {'.zip', '.7z', '.rar', '.tar', '.gz', '.xz'}

HEX = '0123456789abcdefABCDEF'


# ---------------------------------------------------------------- names ----

def _hex_run(s, p):
    """(value, digits, end) for the run of hex digits at p (runtime hex_run)."""
    e = p
    while e < len(s) and s[e] in HEX:
        e += 1
    n = e - p
    if 1 <= n <= 16:
        return int(s[p:e], 16), n, e
    return None, n, e


def parse_pcsx2(base):
    """Key (tex, clut|None, bits, rw, rh) for a PCSX2 name, as the runtime's
    parse_name reads it, or None."""
    parts, digits = [], []
    rw = rh = 0
    p = 0
    while len(parts) < 3:
        if p < len(base) and base[p] == 'r' and parts and not rw and not rh:
            m = re.match(r'(\d+)x(\d+)-', base[p + 1:])
            if not m:
                return None
            w, h = int(m.group(1)), int(m.group(2))
            if w > 1024 or h > 1024 or (not w and not h):
                return None
            rw, rh = w, h
            p += 1 + m.end()
            continue
        v, n, e = _hex_run(base, p)
        if v is None:
            return None
        parts.append(v)
        digits.append(n)
        p = e
        if p >= len(base) or base[p] != '-':
            break
        p += 1
    if len(parts) < 2 or base[p:].lower() != '.png' or digits[-1] != 8:
        return None
    clut = parts[1] if len(parts) == 3 else None
    return (parts[0], clut, parts[-1] & ~(1 << 14), rw, rh)


def pcsx2_stem(key):
    tex, clut, bits, rw, rh = key
    s = '%x' % tex
    if clut is not None:
        s += '-%x' % clut
    if rw or rh:
        s += '-r%dx%d' % (rw, rh)
    return s + '-%08x' % bits


def bits_info(bits):
    psm = bits & 63
    return psm, 1 << ((bits >> 6) & 15), 1 << ((bits >> 10) & 15)


def in_terrain_folder(rel_parts):
    return any(d.lower() == 'terrain' for d in rel_parts[:-1])


def terrain_hash(base):
    m = re.fullmatch(r'([0-9A-Fa-f]{16})\.(jpg|jpeg|png)', base, re.I)
    return int(m.group(1), 16) if m else None


COPY_SUFFIX = re.compile(r'(\s*\(\d+\)|\s*-\s*copy(\s*\(\d+\))?|[ _]copy\d*)$', re.I)


def diagnose(rel_parts, base, kind_of_content):
    """Why a file is not a usable name, and a fixed name if one is certain.
    Returns (reason, new_base_or_None, move_to_terrain)."""
    stem, ext = os.path.splitext(base)
    low = ext.lower()
    # Content/extension mismatches first.
    if low in ('.jpg', '.jpeg') and kind_of_content == 'png':
        cand = stem + '.png'
        if parse_pcsx2(cand) or terrain_hash(cand):
            return ('PNG data with a %s extension' % ext, cand, False)
    if low == '.png' and kind_of_content == 'jpeg':
        if terrain_hash(stem + '.jpg') is not None:
            return ('JPEG data with a .png extension (the runtime would try to '
                    'read it as PNG)', stem + '.jpg', False)
        return ('JPEG data with a .png extension; PCSX2 names need real PNG '
                'files: convert it to PNG', None, False)
    if low in ('.jpg', '.jpeg') and parse_pcsx2(stem + '.png'):
        return ('PCSX2 names must be .png files (this one is %s): convert it '
                'to PNG' % ext, None, False)
    if low in OTHER_IMAGE_EXTS:
        return ('%s images are not read; convert to PNG' % ext, None, False)
    if terrain_hash(base) is not None and not in_terrain_folder(rel_parts):
        return ('looks like an Enhancer ground tile, but is not inside a '
                "folder called 'terrain'", None, True)
    # Name repairs.
    tries = []
    s = stem.strip()
    if s != stem:
        tries.append(('spaces around the name', s + ext))
    m = re.fullmatch(r'(.*?)(\.png|\.jpg|\.jpeg)+', base, re.I)
    if m and m.group(1) + ext != base:
        tries.append(('repeated extension', m.group(1).strip() + ext))
    c = COPY_SUFFIX.sub('', s)
    if c != s:
        tries.append(("a copy suffix ('%s')" % s[len(c):].strip(), c + ext))
    if '_' in s and '-' not in s:
        tries.append(("'_' used where PCSX2 names use '-'", s.replace('_', '-') + ext))
    m = re.fullmatch(r'(.*-)([0-9A-Fa-f]{1,7})', s)
    if m:
        tries.append(('the last part must be 8 hex digits',
                      m.group(1) + m.group(2).zfill(8) + ext))
    m = re.fullmatch(r'0x([0-9A-Fa-f].*)', s)
    if m:
        tries.append(("a '0x' prefix", m.group(1).replace('-0x', '-') + ext))
    for reason, cand in tries:
        if parse_pcsx2(cand) or (terrain_hash(cand) is not None
                                 and in_terrain_folder(rel_parts)):
            return (reason, cand, False)
    # Recognisable but unusable names.
    if re.fullmatch(r'[0-9a-fA-F]{16}_\d+x\d+(_cut)?', stem):
        return ("this is a name from the game's own texture dump "
                '(hash_WxH), which the runtime does not match; use the PCSX2 '
                'name of that texture (see "Texture packs" in README.md)', None, False)
    m = re.fullmatch(r'(.*)-([0-9A-Fa-f]+)', s)
    if m and len(m.group(2)) > 8 and parse_pcsx2(m.group(1) + '-' + m.group(2)[-8:] + '.png'):
        return ('the last part must be exactly 8 hex digits', None, False)
    if re.search(r'[0-9A-Fa-f]{17,}', s):
        return ('a hash longer than 16 hex digits', None, False)
    if re.fullmatch(r'[0-9A-Fa-f]+(-[0-9A-Fa-f]+)*(-r\d+x\d+)?(-[0-9A-Fa-f]+)?', s):
        if re.search(r'-r(\d+)x(\d+)', s):
            w, h = map(int, re.search(r'-r(\d+)x(\d+)', s).groups())
            if w > 1024 or h > 1024:
                return ('region size over 1024', None, False)
        return ('PCSX2-like name in an order or length the runtime does not '
                'accept (TEX[-CLUT][-rWxH]-BITS with BITS 8 hex digits)', None, False)
    if low in ('.jpg', '.jpeg') and in_terrain_folder(rel_parts):
        return ('ground tiles must be named by 16 hex digits', None, False)
    return ('not a PCSX2 name (TEX[-CLUT][-rWxH]-BITS.png) nor an Enhancer '
            'ground tile', None, False)


# --------------------------------------------------------------- images ----

def read_header(path):
    """(format, w, h, extra) from the file's header, or (format|None, 0, 0, err)."""
    try:
        with open(path, 'rb') as f:
            head = f.read(33)
            if head[:8] == b'\x89PNG\r\n\x1a\n':
                if len(head) < 29 or head[12:16] != b'IHDR':
                    return 'png', 0, 0, {'error': 'damaged PNG header'}
                w, h, depth, ctype, _, _, lace = struct.unpack('>IIBBBBB', head[16:29])
                return 'png', w, h, {'depth': depth, 'ctype': ctype, 'interlace': lace}
            if head[:2] == b'\xff\xd8':
                return ('jpeg',) + _jpeg_size(f)
            if head[:4] == b'DDS ':
                return 'dds', 0, 0, {}
            if head[:2] == b'BM':
                return 'bmp', 0, 0, {}
            if head[:4] == b'RIFF' and head[8:12] == b'WEBP':
                return 'webp', 0, 0, {}
            if head[:4] in (b'PK\x03\x04', b'7z\xbc\xaf', b'Rar!'):
                return 'archive', 0, 0, {}
            return None, 0, 0, {'error': 'not an image the runtime reads' if head
                                else 'empty file'}
    except OSError as e:
        return None, 0, 0, {'error': 'cannot open: %s' % e.strerror}


def _jpeg_size(f):
    f.seek(2)
    for _ in range(256):
        b = f.read(4)
        if len(b) < 4 or b[0] != 0xFF:
            return 0, 0, {'error': 'damaged JPEG'}
        marker, length = b[1], (b[2] << 8) | b[3]
        if marker == 0xFF:              # fill byte
            f.seek(-3, 1)
            continue
        if length < 2:
            return 0, 0, {'error': 'damaged JPEG'}
        if 0xC0 <= marker <= 0xCF and marker not in (0xC4, 0xC8, 0xCC):
            d = f.read(5)
            if len(d) < 5:
                return 0, 0, {'error': 'damaged JPEG'}
            return (d[3] << 8) | d[4], (d[1] << 8) | d[2], {}
        f.seek(length - 2, 1)
    return 0, 0, {'error': 'no JPEG frame header found'}


def png_alpha_sample(path, limit=ALPHA_PIXELS):
    """Alpha values from the first rows of an 8-bit PNG, or None.  Only the
    alpha bytes are unfiltered (PNG filters work byte by byte, so the alpha
    bytes depend only on other alpha bytes)."""
    try:
        with open(path, 'rb') as f:
            data = f.read(8)
            w = h = ctype = depth = lace = 0
            trns = None
            plte_n = 0
            z = zlib.decompressobj()
            raw = bytearray()
            while True:
                hdr = f.read(8)
                if len(hdr) < 8:
                    break
                n, typ = struct.unpack('>I4s', hdr)
                if typ == b'IHDR':
                    w, h, depth, ctype, _, _, lace = struct.unpack('>IIBBBBB', f.read(13))
                    f.seek(4, 1)
                    if depth != 8 or lace or ctype not in (2, 3, 4, 6, 0):
                        return None
                    continue
                if typ == b'PLTE':
                    plte_n = n // 3
                if typ == b'tRNS' and ctype == 3:
                    trns = f.read(n)
                    f.seek(4, 1)
                    continue
                if typ == b'IDAT':
                    if ctype in (0, 2, 3):
                        if ctype == 3 and trns is not None:
                            vals = list(trns) + [255] * max(0, plte_n - len(trns))
                            return {'palette': True, 'values': vals}
                        return {'values': [], 'no_alpha': True}
                    need = (1 + w * (4 if ctype == 6 else 2)) * min(h, max(1, limit // max(w, 1)))
                    raw += z.decompress(f.read(n), max(0, need - len(raw)))
                    f.seek(4, 1)
                    if len(raw) >= need:
                        break
                    continue
                if typ == b'IEND':
                    break
                f.seek(n + 4, 1)
    except (OSError, zlib.error, struct.error):
        return None
    if not w or ctype not in (4, 6):
        return None
    bpp = 4 if ctype == 6 else 2
    stride = 1 + w * bpp
    rows = len(raw) // stride
    prev = [0] * w
    out = []
    for r in range(rows):
        row = raw[r * stride:(r + 1) * stride]
        ft = row[0]
        a = list(row[bpp::bpp])             # the alpha byte of each pixel
        if ft == 1:
            for i in range(1, w):
                a[i] = (a[i] + a[i - 1]) & 255
        elif ft == 2:
            a = [(x + y) & 255 for x, y in zip(a, prev)]
        elif ft == 3:
            for i in range(w):
                left = a[i - 1] if i else 0
                a[i] = (a[i] + ((left + prev[i]) >> 1)) & 255
        elif ft == 4:
            for i in range(w):
                left = a[i - 1] if i else 0
                up = prev[i]
                ul = prev[i - 1] if i else 0
                pa, pb, pc = abs(up - ul), abs(left - ul), abs(left + up - 2 * ul)
                pred = left if pa <= pb and pa <= pc else up if pb <= pc else ul
                a[i] = (a[i] + pred) & 255
        elif ft != 0:
            return None
        out.extend(a)
        prev = a
    return {'values': out}


def classify_alpha(values):
    if not values:
        return 'no-alpha'
    hi = max(values)
    if hi == 0:
        return 'all-zero'
    if min(values) == 255:
        return 'opaque-255'
    mid = sum(1 for v in values if 129 <= v <= 254)
    if hi <= 128:
        return 'pcsx2-128'
    if mid:
        return 'full-255'
    return 'binary'                     # only 0..128 and 255: works either way


# ---------------------------------------------------------------- packs ----

def read_priority(root):
    """(order, disabled, warnings) from priority.txt, read as the runtime does."""
    path = os.path.join(root, 'priority.txt')
    order, disabled, warns = [], [], []
    if not os.path.isfile(path):
        return order, disabled, warns, False
    with open(path, 'rb') as f:
        text = f.read().decode('utf-8-sig', 'replace')
    for n, line in enumerate(text.split('\n'), 1):
        s = line.rstrip('\r /\\')
        if not s or s.startswith('#'):
            continue
        s = s.strip()
        if s.startswith('-'):
            name = s[1:].strip().rstrip('/\\')
            if name:
                disabled.append(name)
            continue
        if '/' in s or '\\' in s:
            warns.append('priority.txt line %d: %r has a path separator; only the '
                         'folder name directly inside texture_replacements counts' % (n, s))
        if any(s.lower() == o.lower() for o in order):
            warns.append('priority.txt line %d: %r is listed twice' % (n, s))
            continue
        if len(order) >= 64:
            warns.append('priority.txt line %d: more than 64 folders listed; the '
                         'rest are ignored by the current runtime' % n)
        order.append(s)
    return order, disabled, warns, True


def read_toml(path):
    """(data, problems) for pack.toml.  Unknown keys are warnings."""
    probs = []
    try:
        with open(path, 'rb') as f:
            raw = f.read()
    except OSError as e:
        return {}, [('error', 'pack.toml cannot be read: %s' % e.strerror)]
    if tomllib is None:
        return {}, [('info', 'pack.toml not checked (needs Python 3.11 or newer)')]
    try:
        data = tomllib.loads(raw.decode('utf-8-sig'))
    except (UnicodeDecodeError, tomllib.TOMLDecodeError) as e:
        return {}, [('error', 'pack.toml is not valid TOML: %s' % e)]
    out = {}
    # As the runtime reads it: [pack] may hold the top keys, [alpha_files]
    # gives the alpha convention of single files.
    if isinstance(data.get('pack'), dict):
        data.update(data.pop('pack'))
    files = data.pop('alpha_files', None)
    if files is not None and not isinstance(files, dict):
        probs.append(('warning', "pack.toml: 'alpha_files' should be a section"))
    elif files:
        good = {}
        for name, v in files.items():
            if v in ALPHA_VALUES:
                good[name] = v
            else:
                probs.append(('error', "pack.toml: [alpha_files] '%s' = %r; use "
                              "'pcsx2-128' or 'full-255'" % (name, v)))
        out['alpha_files'] = good
    for k, v in data.items():
        key = TOML_ALIASES.get(k, k)
        if key not in TOML_KEYS:
            probs.append(('warning', "pack.toml: unknown key '%s' (known: %s)"
                          % (k, ', '.join(sorted(TOML_KEYS)))))
            continue
        want = TOML_KEYS[key]
        if want is int and isinstance(v, str) and re.fullmatch(r'-?\d+', v.strip()):
            v = int(v)
        if not isinstance(v, want) or isinstance(v, bool):
            probs.append(('warning', "pack.toml: '%s' should be %s" %
                          (k, 'a whole number' if want is int else 'text in quotes')))
            continue
        if key == 'alpha' and v not in ALPHA_VALUES:
            probs.append(('error', "pack.toml: alpha = %r; use 'pcsx2-128' or "
                          "'full-255'" % v))
            continue
        out[key] = v
    return out, probs


def walk(top):
    """(relative parts, DirEntry) for every file below top, sorted."""
    stack = [()]
    while stack:
        parts = stack.pop()
        try:
            it = sorted(os.scandir(os.path.join(top, *parts)), key=lambda e: e.name)
        except OSError:
            continue
        subdirs = []
        for e in it:
            try:
                if e.is_dir(follow_symlinks=False):
                    subdirs.append(parts + (e.name,))
                elif e.is_file():
                    yield parts + (e.name,), e
            except OSError:
                continue
        stack.extend(reversed(subdirs))


class Pack:
    def __init__(self, name, path):
        self.name, self.path = name, path
        self.files = []          # records of usable images
        self.problems = []       # (level, rel, message, fix_rel)
        self.others = []         # documents and the like
        self.toml = {}
        self.toml_problems = []
        self.has_toml = False
        self.rank = None
        self.enabled = True
        self.dups = []           # (winner rel, loser rel, same byte size)
        self.alpha = {}
        self.bytes = 0


def scan_pack(pack, fix_plan):
    root = pack.path
    toml_path = os.path.join(root, 'pack.toml')
    if os.path.isfile(toml_path):
        pack.has_toml = True
        pack.toml, pack.toml_problems = read_toml(toml_path)
    for parts, entry in walk(root):
        rel = '/'.join(parts)
        base = parts[-1]
        try:
            size = entry.stat().st_size
        except OSError:
            pack.problems.append(('error', rel, 'cannot read its size', None))
            continue
        pack.bytes += size
        ext = os.path.splitext(base)[1].lower()
        if len(parts) == 1 and base.lower() in ('pack.toml',):
            continue
        if ext in DOC_EXTS or base.lower() in ('license', 'licence', 'readme', 'credits'):
            pack.others.append(rel)
            continue
        if ext in ARCHIVE_EXTS:
            pack.problems.append(('warning', rel, 'an archive inside a pack is '
                                  'not read: extract it', None))
            continue
        full = os.path.join(root, *parts)
        if size == 0:
            pack.problems.append(('error', rel, 'empty file (0 bytes)', None))
            continue
        fmt, w, h, extra = read_header(full) if (ext in IMAGE_EXTS or ext in OTHER_IMAGE_EXTS
                                                 or parse_pcsx2(base)) else (None, 0, 0, {})
        rec = {'rel': rel, 'pack': pack.name, 'size': size, 'fmt': fmt, 'w': w,
               'h': h, 'extra': extra}
        key = None
        tile = terrain_hash(base) if in_terrain_folder(parts) else None
        if tile is not None:
            key = ('terrain', tile)
            rec['kind'] = 'terrain'
            rec['orig'] = (64, 64)
            if fmt == 'png' and ext in ('.jpg', '.jpeg') or fmt == 'jpeg' and ext == '.png':
                key = None
        else:
            k = parse_pcsx2(base)
            if k:
                if fmt != 'png':
                    key = None
                else:
                    key = ('pcsx2',) + k
                    psm, tw, th = bits_info(k[2])
                    rec['kind'] = 'region' if (k[3] or k[4]) else 'pcsx2'
                    rec['psm'] = psm
                    # A zero side means that axis is not clamped: the whole
                    # texture's size there (ps2_gs.c, name_rw/name_rh).
                    rec['orig'] = (k[3] or tw, k[4] or th)
        if key is None and extra.get('error'):
            pack.problems.append(('error', rel, extra['error'], None))
            continue
        if key is None:
            if ext not in IMAGE_EXTS and ext not in OTHER_IMAGE_EXTS and fmt is None:
                pack.problems.append(('warning', rel, 'not an image and not a known '
                                      'document type; ignored', None))
                continue
            reason, new_base, to_terrain = diagnose(parts, base, fmt)
            fix_rel = None
            if new_base:
                fix_rel = '/'.join(parts[:-1] + (new_base,))
            elif to_terrain:
                fix_rel = '/'.join(parts[:-1] + ('terrain', base))
            pack.problems.append(('error', rel, reason, fix_rel))
            if fix_rel:
                fix_plan.append((pack.name, rel, fix_rel))
            continue
        if extra.get('error'):
            pack.problems.append(('error', rel, extra['error'], None))
            continue
        if not w or not h or w > MAX_DIM or h > MAX_DIM:
            pack.problems.append(('error', rel, 'size %dx%d: the runtime reads '
                                  'images from 1x1 up to 4096x4096' % (w, h), None))
            continue
        if fmt == 'png':
            if extra.get('depth') == 16:
                pack.problems.append(('warning', rel, '16-bit PNG: untested with '
                                      'the runtime; save as 8-bit', None))
            if extra.get('interlace'):
                pack.problems.append(('warning', rel, 'interlaced PNG: untested '
                                      'with the runtime; save without interlacing', None))
        if rec.get('psm') in PSM_NOT_REPLACED:
            pack.problems.append(('warning', rel, '%s textures are not replaced '
                                  'by the runtime yet' % PSM_NAMES[rec['psm']], None))
        elif 'psm' in rec and rec['psm'] not in PSM_NAMES:
            pack.problems.append(('warning', rel, 'unusual format number %d in '
                                  'the name' % rec['psm'], None))
        rec['key'] = key
        pack.files.append(rec)


def assign_ranks(packs, order, disabled):
    """Rank as the runtime does: listed folders first (in order), then
    xbox-buttons, then the rest; ties fall to path order."""
    low = [o.lower() for o in order]
    dis = {d.lower() for d in disabled}
    for p in packs:
        n = p.name.lower()
        p.enabled = n not in dis
        p.rank = low.index(n) if n in low else (64 if n == BUTTONS else 65)
    return sorted(packs, key=lambda p: (p.rank, p.name))


def resolve(packs):
    """Duplicates inside packs and conflicts across enabled packs."""
    winners = {}                         # key -> record that the game would use
    conflicts = {}                       # (winner pack, loser pack) -> list
    for p in packs:
        seen = {}
        for r in sorted(p.files, key=lambda r: r['rel']):
            k = r['key']
            if k in seen:
                w = seen[k]
                p.dups.append((w['rel'], r['rel'], w['size'] == r['size']))
                r['shadowed'] = True
                continue
            seen[k] = r
    for p in sorted((p for p in packs if p.enabled), key=lambda p: (p.rank, p.name)):
        for r in p.files:
            if r.get('shadowed'):
                continue
            k = r['key']
            if k in winners:
                w = winners[k]
                conflicts.setdefault((w['pack'], p.name), []).append((w, r))
                r['loses_to'] = w['pack']
                continue
            winners[k] = r
    return winners, conflicts


def scale_of(r, orig):
    ow, oh = orig
    if not ow or not oh:
        return None
    sx, sy = r['w'] / ow, r['h'] / oh
    return sx, sy


def scale_bucket(sx, sy):
    if sx < 1 or sy < 1:
        return 'smaller (ignored)'
    if sx != sy:
        return 'aspect mismatch'
    if sx != int(sx):
        return 'non-integer'
    return {1: '1x', 2: '2x', 4: '4x'}.get(int(sx), 'other integer')


def loaded_bytes(r, orig, max_scale):
    """GPU bytes for a larger file after the max-scale halving, mips included."""
    ow, oh = orig
    w, h = r['w'], r['h']
    if (w, h) == (ow, oh):
        return 0                         # same-size files replace pixels in place
    while w // 2 >= ow and h // 2 >= oh and w > ow * max_scale:
        w //= 2
        h //= 2
    return w * h * 4 * 4 // 3


def read_index(path):
    rows, probs = [], []
    try:
        with open(path, newline='', encoding='utf-8-sig') as f:
            rd = csv.reader(f)
            head = next(rd, None)
            if head is None or [h.strip() for h in head] != INDEX_HEADER:
                probs.append('unexpected header %r (expected %s)'
                             % (head, ','.join(INDEX_HEADER)))
                if head is None or 'name' not in head:
                    return rows, probs
            col = {h.strip(): i for i, h in enumerate(head)}
            for n, row in enumerate(rd, 2):
                if not row:
                    continue
                try:
                    get = lambda c: row[col[c]].strip()
                    rows.append({'name': get('name'), 'kind': get('kind'),
                                 'orig_w': int(get('orig_w') or 0),
                                 'orig_h': int(get('orig_h') or 0),
                                 'psm': get('psm') if 'psm' in col else '',
                                 'count': int(get('count') or 0)})
                except (ValueError, IndexError, KeyError):
                    probs.append('line %d unreadable' % n)
    except OSError as e:
        probs.append('cannot read: %s' % e.strerror)
    return rows, probs


def index_key(row):
    name = row['name']
    stem = re.sub(r'\.(png|jpe?g)$', '', name, flags=re.I)
    if row['kind'] == 'terrain':
        t = terrain_hash(stem + '.jpg')
        return ('terrain', t) if t is not None else None
    k = parse_pcsx2(stem + '.png')
    return ('pcsx2',) + k if k else None


# --------------------------------------------------------------- analyse ----

def analyse(root, index_path=None, max_scale=4, budget_mb=512, alpha_samples=200,
            fix_plan=None):
    fix_plan = [] if fix_plan is None else fix_plan
    rep = {'folder': os.path.abspath(root), 'errors': 0, 'warnings': 0,
           'notes': [], 'max_scale': max_scale, 'budget_mb': budget_mb}
    order, disabled, pwarn, has_prio = read_priority(root)
    rep['priority'] = {'present': has_prio, 'order': order, 'disabled': disabled,
                       'warnings': pwarn}
    packs, not_packs, loose = [], [], []
    for e in sorted(os.scandir(root), key=lambda e: e.name):
        if e.is_dir():
            if e.name[:1] in ('_', '.'):
                not_packs.append(e.name)
            else:
                packs.append(Pack(e.name, e.path))
        elif e.is_file() and e.name.lower() != 'priority.txt':
            loose.append(e.name)
    rep['not_packs'] = not_packs
    rep['loose_files'] = loose
    names = {p.name.lower() for p in packs}
    for o in order:
        if o.lower() not in names:
            pwarn.append("priority.txt lists '%s', which is not a pack folder here" % o)
    for d in disabled:
        if d.lower() not in names:
            pwarn.append("priority.txt disables '%s', which is not a pack folder here" % d)
    for p in packs:
        scan_pack(p, fix_plan)
    packs = assign_ranks(packs, order, disabled)
    winners, conflicts = resolve(packs)

    idx_path = index_path or os.path.join(root, INDEX_REL)
    index = None
    if os.path.isfile(idx_path):
        rows, iprobs = read_index(idx_path)
        index = {'path': idx_path, 'rows': len(rows), 'problems': iprobs}
        seen = {}
        for row in rows:
            k = index_key(row)
            if k is None:
                iprobs.append('name %r not understood' % row['name'])
                continue
            if k in seen:
                seen[k]['count'] += row['count']
            else:
                seen[k] = dict(row)
        index['by_key'] = seen
    elif index_path:
        rep['notes'].append('index %s not found' % index_path)
    rep['index'] = None if index is None else {
        'path': index['path'], 'rows': index['rows'], 'problems': index['problems']}

    pack_reps = []
    for p in packs:
        pr = {'name': p.name, 'rank': len(pack_reps) + 1, 'enabled': p.enabled,
              'files': len(p.files), 'bytes': p.bytes, 'other_files': p.others,
              'pack_toml': p.toml if p.has_toml else None}
        kinds = {}
        fmts = {}
        psms = {}
        hist = {}
        hist_seen = {}
        aspect, over_max, smaller, disagree = [], [], [], []
        mem = 0
        seen_files = seen_draws = 0
        for r in p.files:
            kind = r['kind']
            orig = r['orig']
            if index and r['key'] in index['by_key']:
                row = index['by_key'][r['key']]
                if row['orig_w'] and row['orig_h']:
                    if (row['orig_w'], row['orig_h']) != tuple(orig):
                        disagree.append(r['rel'])
                    orig = (row['orig_w'], row['orig_h'])
                if not r.get('shadowed') and not r.get('loses_to'):
                    seen_files += 1
                    seen_draws += row['count']
            fmts[r['fmt']] = fmts.get(r['fmt'], 0) + 1
            if 'psm' in r:
                nm = PSM_NAMES.get(r['psm'], str(r['psm']))
                psms[nm] = psms.get(nm, 0) + 1
            sc = scale_of(r, orig)
            if sc is None:
                kinds[kind] = kinds.get(kind, 0) + 1
                hist['unknown'] = hist.get('unknown', 0) + 1
                continue
            sx, sy = sc
            b = scale_bucket(sx, sy)
            if kind != 'terrain' and b == '1x':
                kind = 'override'
            r['scale'] = (sx, sy)
            kinds[kind] = kinds.get(kind, 0) + 1
            hist[b] = hist.get(b, 0) + 1
            if index and r['key'] in index['by_key']:
                hist_seen[b] = hist_seen.get(b, 0) + 1
            if b == 'aspect mismatch':
                aspect.append('%s (%dx%d for %dx%d)' % (r['rel'], r['w'], r['h'], *orig))
            elif b == 'smaller (ignored)':
                smaller.append('%s (%dx%d for %dx%d)' % (r['rel'], r['w'], r['h'], *orig))
                p.problems.append(('error', r['rel'], 'smaller than the original: '
                                   'the runtime skips it', None,
                                   '%dx%d for %dx%d' % (r['w'], r['h'], orig[0], orig[1])))
            if b != 'smaller (ignored)' and min(sx, sy) > max_scale:
                over_max.append('%s (%gx)' % (r['rel'], round(min(sx, sy), 2)))
            if b not in ('smaller (ignored)',) and not r.get('shadowed'):
                mem += loaded_bytes(r, orig, max_scale)
        for w, l, same in p.dups:
            lvl = 'info' if same else 'warning'
            p.problems.append((lvl, l, 'same texture as another file in the pack '
                               '(%s); the first by path wins' %
                               ('same byte size' if same else 'different contents'),
                               None, 'loses to ' + w))
        pr.update({'kinds': kinds, 'formats': fmts, 'psm': psms,
                   'scale_histogram': hist, 'aspect_mismatch': aspect,
                   'above_max_scale': over_max, 'smaller_than_original': smaller,
                   'memory_mb_all_loaded': round(mem / 2**20, 1),
                   'duplicates_inside': len(p.dups)})
        if index:
            pr['seen'] = {'files_used': seen_files, 'draws': seen_draws,
                          'scale_histogram_seen': hist_seen,
                          'index_size_differs': disagree}
        # Alpha: a spread sample of the PNGs with an alpha channel.
        pngs = [r for r in p.files if r['fmt'] == 'png' and r['kind'] != 'terrain'
                and r['extra'].get('ctype') in (3, 4, 6)]
        step = max(1, len(pngs) // alpha_samples) if alpha_samples else 0
        sample = pngs[::step][:alpha_samples] if step else []
        classes = {}
        many_127 = 0
        for r in sample:
            res = png_alpha_sample(os.path.join(p.path, *r['rel'].split('/')))
            if res is None:
                continue
            vals = res['values']
            c = classify_alpha(vals)
            classes[c] = classes.get(c, 0) + 1
            if vals and sum(1 for v in vals if v in (127, 128)) * 4 >= len(vals):
                many_127 += 1
        no_alpha = sum(1 for r in p.files if r['fmt'] == 'jpeg'
                       or r['extra'].get('ctype') in (0, 2))
        pr['alpha'] = alpha_verdict(classes, many_127, len(sample), no_alpha,
                                    p.toml.get('alpha'), kinds)
        if pr['alpha'].get('mismatch'):
            p.problems.append(('warning', 'pack.toml', pr['alpha']['mismatch'], None))
        probs = []
        for lvl, msg in p.toml_problems:
            probs.append({'level': lvl, 'file': 'pack.toml', 'message': msg})
        for pb in p.problems:
            lvl, rel, msg, fix = pb[:4]
            d = {'level': lvl, 'file': rel, 'message': msg}
            if fix:
                d['fix'] = fix
            if len(pb) > 4:
                d['detail'] = pb[4]
            probs.append(d)
        pr['problems'] = probs
        rep['errors'] += sum(1 for x in probs if x['level'] == 'error')
        rep['warnings'] += sum(1 for x in probs if x['level'] == 'warning')
        pack_reps.append(pr)
    rep['packs'] = pack_reps

    cl = []
    for (wp, lp), items in conflicts.items():
        ex = []
        for w, l in items[:50]:
            ex.append({'file': l['rel'], 'winner': w['rel'],
                       'winner_size': [w['w'], w['h']], 'loser_size': [l['w'], l['h']]})
        cl.append({'winner': wp, 'loser': lp, 'count': len(items), 'examples': ex})
    rep['conflicts'] = cl

    if index:
        cov = {}
        missing = []
        for k, row in index['by_key'].items():
            kind = row['kind'] or '?'
            c = cov.setdefault(kind, {'names': 0, 'covered': 0, 'draws': 0,
                                      'covered_draws': 0})
            c['names'] += 1
            c['draws'] += row['count']
            r = winners.get(k)
            ok = False
            if r:
                sc = scale_of(r, (row['orig_w'] or r['orig'][0],
                                  row['orig_h'] or r['orig'][1]))
                ok = sc is None or (sc[0] >= 1 and sc[1] >= 1)
            if ok:
                c['covered'] += 1
                c['covered_draws'] += row['count']
            else:
                missing.append((row['count'], row['name'], kind, row['orig_w'], row['orig_h']))
        missing.sort(key=lambda m: (-m[0], m[1]))
        tot = {'names': sum(c['names'] for c in cov.values()),
               'covered': sum(c['covered'] for c in cov.values()),
               'draws': sum(c['draws'] for c in cov.values()),
               'covered_draws': sum(c['covered_draws'] for c in cov.values())}
        rep['coverage'] = {'by_kind': cov, 'total': tot,
                           'most_drawn_without_replacement': [
                               {'name': m[1], 'kind': m[2], 'orig': [m[3], m[4]],
                                'count': m[0]} for m in missing[:25]]}
        if index['problems']:
            rep['warnings'] += 1
    else:
        rep['coverage'] = None
    rep['fix_plan'] = [{'pack': a, 'from': b, 'to': c} for a, b, c in fix_plan]
    for w in pwarn:
        rep['warnings'] += 1
    if loose:
        rep['warnings'] += 1
    return rep


def alpha_verdict(classes, many_127, sampled, no_alpha, declared, kinds):
    v = {'sampled': sampled, 'classes': classes, 'many_127_128': many_127,
         'without_alpha_channel': no_alpha, 'declared': declared}
    half = classes.get('pcsx2-128', 0)
    full = classes.get('full-255', 0)
    if not sampled:
        v['hint'] = ('no PNG with alpha to sample' + (
            '; ground tiles always use the game\'s own alpha' if kinds.get('terrain') else ''))
        guess = None
    elif half and half >= full * 3:
        guess = 'pcsx2-128'
        v['hint'] = ('%d of %d sampled PNGs stay at or below 128 (%d mostly 127/128): '
                     'the PCSX2 convention, 128 = opaque' % (half, sampled, many_127))
    elif full and full >= half * 3:
        guess = 'full-255'
        v['hint'] = ('%d of %d sampled PNGs have alpha between 129 and 254: '
                     '255 = opaque convention' % (full, sampled))
    elif half or full:
        guess = 'mixed'
        v['hint'] = ('mixed: %d sampled PNGs look 128 = opaque, %d look 255 = '
                     'opaque' % (half, full))
    else:
        guess = None
        v['hint'] = ('sampled PNGs are opaque or cut-outs (only 0 and 255): they '
                     'work with either convention')
    v['guess'] = guess
    if declared and guess in ALPHA_VALUES and declared != guess:
        v['mismatch'] = ("pack.toml says alpha = '%s' but the sample looks like "
                         "'%s'" % (declared, guess))
    return v


# ---------------------------------------------------------------- report ----

def fmt_bytes(n):
    for unit in ('B', 'KB', 'MB', 'GB'):
        if n < 1024 or unit == 'GB':
            return ('%d %s' % (n, unit)) if unit == 'B' else '%.1f %s' % (n, unit)
        n /= 1024.0


def fmt_counts(d):
    return ', '.join('%s %d' % (k, v) for k, v in sorted(d.items(), key=lambda kv: -kv[1])) or '-'


def text_report(rep, limit=15, out=sys.stdout):
    w = out.write
    w('Texture pack check: %s\n' % rep['folder'])
    pr = rep['priority']
    if pr['present']:
        w('priority.txt: order %s; disabled %s\n' % (
            ', '.join(pr['order']) or '(none)', ', '.join(pr['disabled']) or '(none)'))
        if pr['disabled']:
            w('  Note: disabled lines (-name) need the texture-packs update; the '
              'current release loads those folders anyway.\n')
    else:
        w('priority.txt: none (order: xbox-buttons first, then folders by name)\n')
    for x in pr['warnings']:
        w('  WARNING %s\n' % x)
    if rep['not_packs']:
        w('Not packs (start with _ or .): %s\n' % ', '.join(rep['not_packs']))
    if rep['loose_files']:
        w('WARNING %d file(s) directly in the folder, not in a pack: %s. Put them '
          'in a pack folder.\n' % (len(rep['loose_files']),
                                   ', '.join(rep['loose_files'][:5])))
    order = ['%s%s' % (p['name'], '' if p['enabled'] else ' (disabled)') for p in rep['packs']]
    w('Load order, highest first: %s\n' % (', '.join(order) or '(no packs)'))
    if rep['index']:
        w('Seen index: %s (%d rows)\n' % (rep['index']['path'], rep['index']['rows']))
        for x in rep['index']['problems'][:limit]:
            w('  WARNING index: %s\n' % x)
    else:
        w('Seen index: not found. Without it the checker cannot tell which files the '
          'game actually uses,\n  how much of what you saw is covered, or weight '
          'anything by draws. Sizes are judged from the names.\n')
    for p in rep['packs']:
        w('\n== %d. %s%s\n' % (p['rank'], p['name'], '' if p['enabled'] else '  [DISABLED]'))
        t = p['pack_toml']
        if t is None:
            w('  pack.toml: none (optional)\n')
        else:
            w('  pack.toml: %s\n' % (', '.join('%s=%r' % kv for kv in t.items()) or 'empty'))
        k = p['kinds']
        scheme = []
        if k.get('pcsx2') or k.get('region'):
            scheme.append('PCSX2 names (%d whole, %d region)' % (k.get('pcsx2', 0), k.get('region', 0)))
        if k.get('override'):
            scheme.append('same-size overrides (%d)' % k['override'])
        if k.get('terrain'):
            scheme.append('Enhancer ground tiles (%d)' % k['terrain'])
        w('  Scheme: %s\n' % ('; '.join(scheme) or 'nothing usable'))
        w('  Files: %d usable, %s on disk; other files: %d%s\n' % (
            p['files'], fmt_bytes(p['bytes']), len(p['other_files']),
            (' (%s)' % ', '.join(p['other_files'][:3])) if p['other_files'] else ''))
        w('  Formats: %s' % fmt_counts(p['formats']))
        if p['psm']:
            w('; PS2 formats: %s' % fmt_counts(p['psm']))
        w('\n  Scale (file size / original, from the names): %s\n' % fmt_counts(p['scale_histogram']))
        if p['aspect_mismatch']:
            w('  Aspect mismatch (%d): %s\n' % (len(p['aspect_mismatch']),
                                                '; '.join(p['aspect_mismatch'][:3])))
        if p['above_max_scale']:
            w('  Above texture_max_scale %d (%d): shrunk while loading, costs decode '
              'time only. e.g. %s\n' % (rep['max_scale'], len(p['above_max_scale']),
                                        '; '.join(p['above_max_scale'][:3])))
        w('  Memory if every larger file were loaded at once: %.0f MB (budget %d MB; '
          'only what is drawn is loaded)\n' % (p['memory_mb_all_loaded'], rep['budget_mb']))
        a = p['alpha']
        w('  Alpha: %s%s\n' % (a['hint'], (' [pack.toml: %s]' % a['declared']) if a['declared'] else ''))
        if p.get('seen') is not None:
            s = p['seen']
            w('  Used by the game (seen index): %d files, %d draws; scale of those: %s\n'
              % (s['files_used'], s['draws'], fmt_counts(s['scale_histogram_seen'])))
            if s['index_size_differs']:
                w('  Original size in the index differs from the name for %d file(s), '
                  'e.g. %s\n' % (len(s['index_size_differs']), s['index_size_differs'][0]))
        if p['duplicates_inside']:
            w('  Same texture more than once inside the pack: %d (first by path wins)\n'
              % p['duplicates_inside'])
        probs = [x for x in p['problems'] if x['level'] != 'info']
        if probs:
            ne = sum(1 for x in probs if x['level'] == 'error')
            w('  Problems: %d error(s), %d warning(s)\n' % (ne, len(probs) - ne))
            groups = {}
            for x in probs:
                groups.setdefault((x['level'], x['message'] if 'smaller' not in x['message']
                                   and 'same texture' not in x['message'] else x['message'].split(' (')[0]),
                                  []).append(x)
            for (lvl, msg), items in sorted(groups.items(), key=lambda g: (g[0][0] != 'error', -len(g[1]))):
                w('    %s x%d: %s\n' % (lvl.upper(), len(items), msg))
                for x in items[:limit if len(groups) < 4 else 3]:
                    w('      %s%s\n' % (x['file'], ('  ->  rename to %s' % x['fix']) if x.get('fix') else ''))
                if len(items) > (limit if len(groups) < 4 else 3):
                    w('      ... %d more\n' % (len(items) - (limit if len(groups) < 4 else 3)))
        else:
            w('  Problems: none\n')
    w('\n== Conflicts across packs (same name in more than one enabled pack)\n')
    if not rep['conflicts']:
        w('  none\n')
    for c in rep['conflicts']:
        w('  %s wins over %s for %d name(s)\n' % (c['winner'], c['loser'], c['count']))
        for e in c['examples'][:min(limit, 5)]:
            w('    %s: %dx%d used, %dx%d not used\n' % (
                e['file'].split('/')[-1], e['winner_size'][0], e['winner_size'][1],
                e['loser_size'][0], e['loser_size'][1]))
    w('\n== Coverage\n')
    cov = rep['coverage']
    if cov is None:
        w('  Cannot be judged without the seen index (texture_replacements/%s,\n'
          '  written by the game with the texture-packs update).\n' % INDEX_REL.replace(os.sep, '/'))
    else:
        t = cov['total']
        pct = lambda a, b: 100.0 * a / b if b else 0.0
        w('  Textures the game recorded: %d; with a replacement: %d (%.1f%%); '
          'by draws: %.1f%%\n' % (t['names'], t['covered'], pct(t['covered'], t['names']),
                                 pct(t['covered_draws'], t['draws'])))
        for kind, c in sorted(cov['by_kind'].items()):
            w('    %-8s %6d names, %6d covered (%.1f%%), by draws %.1f%%\n' % (
                kind, c['names'], c['covered'], pct(c['covered'], c['names']),
                pct(c['covered_draws'], c['draws'])))
        if cov['most_drawn_without_replacement']:
            w('  Most drawn without a replacement:\n')
            for m in cov['most_drawn_without_replacement'][:min(limit, 10)]:
                w('    %s  %s %dx%d  %d draws\n' % (m['name'], m['kind'], m['orig'][0],
                                                   m['orig'][1], m['count']))
    if rep['fix_plan']:
        w('\n%d file(s) could be renamed automatically: run again with --fix-names '
          'NEW_FOLDER to get a fixed copy.\n' % len(rep['fix_plan']))
    w('\nSummary: %d error(s), %d warning(s).\n' % (rep['errors'], rep['warnings']))


# ------------------------------------------------------------------- fix ----

def fix_names(src, dest, plan, out=sys.stdout):
    """Copy src to dest (which must not exist), then rename inside dest only."""
    src_a = os.path.normcase(os.path.realpath(src))
    dest_a = os.path.normcase(os.path.realpath(dest))
    if os.path.exists(dest):
        raise SystemExit('--fix-names: %s already exists; name a new folder' % dest)
    if dest_a == src_a or dest_a.startswith(src_a + os.sep) or src_a.startswith(dest_a + os.sep):
        raise SystemExit('--fix-names: the copy must be outside the input folder')
    shutil.copytree(src, dest)
    done = 0
    for pack, a, b in plan:
        pa = os.path.join(dest, pack, *a.split('/'))
        pb = os.path.join(dest, pack, *b.split('/'))
        if os.path.exists(pb):
            out.write('  skipped %s/%s: %s already exists\n' % (pack, a, b))
            continue
        os.makedirs(os.path.dirname(pb), exist_ok=True)
        os.rename(pa, pb)
        out.write('  %s/%s -> %s\n' % (pack, a, b))
        done += 1
    out.write('Renamed %d of %d in the copy %s; the input folder was not changed.\n'
              % (done, len(plan), dest))
    return done


# ------------------------------------------------------------------ main ----

def default_folder():
    if os.path.isdir('texture_replacements'):
        return 'texture_replacements'
    here = os.path.dirname(os.path.abspath(__file__))
    return os.path.join(here, '..', '..', 'texture_replacements')


def main(argv=None):
    ap = argparse.ArgumentParser(description='Check texture replacement packs (read-only).')
    ap.add_argument('folder', nargs='?', help='texture_replacements folder (default: '
                    './texture_replacements)')
    ap.add_argument('--index', help='seen-texture index CSV (default: FOLDER/%s)'
                    % INDEX_REL.replace(os.sep, '/'))
    ap.add_argument('--max-scale', type=int, default=4, help='texture_max_scale (default 4)')
    ap.add_argument('--budget-mb', type=int, default=512, help='texture_budget_mb (default 512)')
    ap.add_argument('--alpha-samples', type=int, default=200,
                    help='PNGs per pack whose alpha is sampled (default 200, 0 = off)')
    ap.add_argument('--limit', type=int, default=15, help='examples listed per problem')
    ap.add_argument('--json', action='store_true', help='print JSON instead of text')
    ap.add_argument('--fix-names', metavar='COPY',
                    help='copy the folder to COPY (a new folder) and rename fixable '
                    'files there; the input folder is never changed')
    a = ap.parse_args(argv)
    folder = a.folder or default_folder()
    if not os.path.isdir(folder):
        ap.error('folder not found: %s' % folder)
    plan = []
    rep = analyse(folder, a.index, a.max_scale, a.budget_mb, a.alpha_samples, plan)
    if a.json:
        json.dump(rep, sys.stdout, indent=1, default=str)
        sys.stdout.write('\n')
    else:
        text_report(rep, a.limit)
    if a.fix_names:
        fix_names(folder, a.fix_names, plan)
    return 1 if rep['errors'] else 0


if __name__ == '__main__':
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(errors='replace')
    sys.exit(main())
