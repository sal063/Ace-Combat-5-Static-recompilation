"""Update check: tools/update_test.c against runtime/src/ps2_update.c.  It does
not use the network."""
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parents[1]
out = root / 'out' / 'update_test'
out.mkdir(parents=True, exist_ok=True)
exe = out / 'update_test.exe'
subprocess.run(['gcc', '-std=gnu2x', '-O1', '-Wall', '-Wextra',
                '-I' + str(root / 'runtime/include'),
                str(root / 'tools/update_test.c'), str(root / 'runtime/src/ps2_update.c'),
                '-lwinhttp', '-o', str(exe)], check=True)
subprocess.run([str(exe)], check=True)
