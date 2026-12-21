"""Post-stall manoeuvre logic: tools/psm_test.c against runtime/src/ps2_psm.c.
Credit for the behaviour: ACZ Enhanced Gunplay (Volcano Water, Gamingroach,
SuperOstrich)."""
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parents[1]
out = root / 'out' / 'psm_test'
out.mkdir(parents=True, exist_ok=True)
exe = out / 'psm_test.exe'
subprocess.run(['gcc', '-std=gnu2x', '-O1', '-Wall', '-Wextra',
                '-I' + str(root / 'runtime/include'),
                str(root / 'tools/psm_test.c'), str(root / 'runtime/src/ps2_psm.c'),
                '-lm', '-o', str(exe)], check=True)
subprocess.run([str(exe)], check=True)
