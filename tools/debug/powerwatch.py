"""Record power, temperature, and Windows' limit indicators while a game runs.

  python -B tools/debug/powerwatch.py <pid> <out.csv> [--every 2]

Uses Windows performance counters only (nothing is installed, no thread is
suspended).  Ends when the process does.  Every Energy Meter and thermal zone
instance is a column.  Note: limits enforced inside the processor's firmware
need not appear in Windows' limit counters, so "no limit reported" does not
rule one out."""
import csv
import ctypes as C
import ctypes.wintypes as W
import sys
import time

k32 = C.WinDLL("kernel32", use_last_error=True)
pdh = C.WinDLL("pdh")
k32.OpenProcess.restype = W.HANDLE
k32.WaitForSingleObject.argtypes = (W.HANDLE, W.DWORD)


class VALUE(C.Structure):
    _fields_ = [("status", W.DWORD), ("value", C.c_double)]


class ITEM(C.Structure):
    _fields_ = [("name", W.LPWSTR), ("fmt", VALUE)]


query = C.c_void_p()
pdh.PdhOpenQueryW(None, 0, C.byref(query))
SETS = [  # column prefix, counter path, instance to keep (None: all)
    ("cpu_speed_pct", r"\Processor Information(*)\% Processor Performance", "_Total"),
    ("cpu_limit_pct", r"\Processor Information(*)\% Performance Limit", "_Total"),
    ("cpu_limit_flags", r"\Processor Information(*)\Performance Limit Flags", "_Total"),
    ("temp_dK", r"\Thermal Zone Information(*)\High Precision Temperature", None),
    ("passive_limit_pct", r"\Thermal Zone Information(*)\% Passive Limit", None),
    ("throttle_reasons", r"\Thermal Zone Information(*)\Throttle Reasons", None),
    ("power_mW", r"\Energy Meter(*)\Power", None),
    ("gpu_engine", r"\GPU Engine(*)\Utilization Percentage", "3D"),
]
handles = []
for name, path, keep in SETS:
    h = C.c_void_p()
    if pdh.PdhAddEnglishCounterW(query, path, 0, C.byref(h)) == 0:
        handles.append((name, h, keep))


def values(h):
    size, count = W.DWORD(0), W.DWORD(0)
    pdh.PdhGetFormattedCounterArrayW(h, 0x8200, C.byref(size), C.byref(count), None)
    if not size.value:
        return []
    buf = C.create_string_buffer(size.value)
    if pdh.PdhGetFormattedCounterArrayW(h, 0x8200, C.byref(size), C.byref(count), buf):
        return []
    items = C.cast(buf, C.POINTER(ITEM))
    return [(items[i].name, items[i].fmt.value) for i in range(count.value)
            if items[i].fmt.status in (0, 1)]


def sample(pid):
    row = {}
    for name, h, keep in handles:
        v = values(h)
        if name == "gpu_engine":   # this process's 3D engines, and everyone else's
            mine = "pid_%d_" % pid
            row["gpu3d_game"] = round(sum(x for n, x in v if "engtype_3D" in n and n.startswith(mine)))
            row["gpu3d_other"] = round(sum(x for n, x in v if "engtype_3D" in n and not n.startswith(mine)))
        elif keep:
            for n, x in v:
                if n == keep:
                    row[name] = round(x)
        else:
            for n, x in v:
                row["%s:%s" % (name, n)] = round(x)
    return row


def main():
    pid, out = int(sys.argv[1]), sys.argv[2]
    every = float(sys.argv[sys.argv.index("--every") + 1]) if "--every" in sys.argv else 2.0
    proc = k32.OpenProcess(0x00100000, False, pid)   # wait access only
    if not proc:
        raise SystemExit("no such process")
    pdh.PdhCollectQueryData(query)
    time.sleep(every)
    writer, f, n, seen = None, open(out, "w", newline=""), 0, set()
    while k32.WaitForSingleObject(proc, 0) == 0x102:
        pdh.PdhCollectQueryData(query)
        row = {"time": time.strftime("%H:%M:%S"), **sample(pid)}
        if writer is None:
            writer = csv.DictWriter(f, fieldnames=list(row), extrasaction="ignore")
            writer.writeheader()
        writer.writerow(row)
        f.flush()
        n += 1
        for key, value in row.items():   # report the first time a limit shows
            hit = (key == "cpu_limit_pct" and value < 100) or (key == "cpu_limit_flags" and value) \
                or (key.startswith("passive_limit_pct") and value < 100) \
                or (key.startswith("throttle_reasons") and value)
            if hit and key not in seen:
                seen.add(key)
                print("%s first sign of a limit: %s = %s" % (row["time"], key, value), flush=True)
        time.sleep(every)
    print("recording ended after %d rows: %s" % (n, out))
    if not seen:
        print("Windows reported no processor or thermal limit during the recording")


if __name__ == "__main__":
    main()
