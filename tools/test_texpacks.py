"""Builds and runs tools/texpack_test.c: texture pack registry, priority.txt,
pack.toml, per-file alpha, and the seen-texture index on made-up packs; then
tools/texstore_test.c: the decoded-texture store with those replacements."""
from pathlib import Path
import os
import shutil
import subprocess

root = Path(__file__).resolve().parents[1]


def vulkan_include():
    sdk = os.environ.get('VULKAN_SDK')
    if sdk:
        return Path(sdk) / 'Include'
    return Path(shutil.which('gcc')).parent.parent / 'include'


out = root / 'out' / 'texpack_test'
out.mkdir(parents=True, exist_ok=True)
packs = out / 'packs'
if packs.exists():
    shutil.rmtree(packs)
exe = out / 'texpack_test.exe'
src = root / 'runtime' / 'src'
subprocess.run(['gcc', '-std=gnu2x', '-O1', '-fno-strict-aliasing', '-fwrapv',
                '-Wall', '-Wextra', '-Wno-unused-parameter', '-DPS2_GAME_ACZERO=1',
                '-I' + str(root / 'runtime/include'), '-I' + str(root / 'third_party/xxhash'),
                str(root / 'tools/texpack_test.c'), str(src / 'ps2_texrep.c'),
                str(src / 'ps2_texhd.c'), str(src / 'ps2_texseen.c'),
                str(src / 'ps2_settings.c'), '-lSDL3', '-lm', '-o', str(exe)], check=True)
subprocess.run([str(exe), packs.as_posix()], check=True)

# The decoded-texture store itself: its code is cut out of ps2_video.c and
# compiled into the test (the whole file would need all of the renderer).
video = (src / 'ps2_video.c').read_text(encoding='utf-8')


def cut(start, end):
    a = video.index(start)
    return video[a:video.index(end, a)] + '\n'


(out / 'texstore.inc').write_text(''.join([
    cut('#define VK_MAX_TEXTURES', '\n', ),
    cut('#define TEX_MIN_AGE', '\n'),
    cut('#define VK_TEX_BYTES', '\n'),
    'typedef struct {\n    u64 key;\n    u32 hash;' + cut('\n    u32 w, h;\n    u8 *rgba;', '} vk_texture;')
    + '} vk_texture;\n',
    cut('static vk_texture textures[', 'static void tex_check_giveup(u32 i);'),
    cut('static size_t tex_limit(void)', 'static void tex_check_giveup(u32 i) {'),
    cut("/* Drops a texture's pixels", 'void ps2_vk_texture_replace('),
    cut('static int tex_stale(u32 ti) {', '/* The set a draw samples'),
    cut('static VkDescriptorSet tex_set_of(u32 ti) {', '\n}\n') + '}\n',
    'const u8 *ps2_vk_texture_pixels(u32 i) { return textures[i].rgba; }\n']),
    encoding='utf-8')
store_exe = out / 'texstore_test.exe'
store_packs = out / 'store_packs'
if store_packs.exists():
    shutil.rmtree(store_packs)
subprocess.run(['gcc', '-std=gnu2x', '-O1', '-fno-strict-aliasing', '-fwrapv',
                '-DPS2_GAME_ACZERO=1',
                '-I' + str(root / 'runtime/include'), '-I' + str(root / 'third_party/xxhash'),
                '-I' + str(vulkan_include()), '-I' + str(out),
                str(root / 'tools/texstore_test.c'), str(src / 'ps2_texrep.c'),
                str(src / 'ps2_texhd.c'), str(src / 'ps2_texseen.c'),
                str(src / 'ps2_settings.c'), '-lSDL3', '-lm', '-o', str(store_exe)], check=True)
subprocess.run([str(store_exe), store_packs.as_posix()], check=True)
