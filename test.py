import ctypes, ctypes.wintypes as wt, struct, os, sys

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
PROC_NAME = sys.argv[1] if len(sys.argv) > 1 else "survarium.exe"
OUT = r"C:\swf_dumps"
os.makedirs(OUT, exist_ok=True)

class PROCESSENTRY32(ctypes.Structure):
    _fields_ = [("dwSize", wt.DWORD), ("cntUsage", wt.DWORD), ("th32ProcessID", wt.DWORD),
                ("th32DefaultHeapID", ctypes.c_void_p), ("th32ModuleID", wt.DWORD),
                ("cntThreads", wt.DWORD), ("th32ParentProcessID", wt.DWORD),
                ("pcPriClassBase", wt.LONG), ("dwFlags", wt.DWORD), ("szExeFile", ctypes.c_char * 260)]

def find_pid(name):
    snap = k32.CreateToolhelp32Snapshot(2, 0)
    pe = PROCESSENTRY32(); pe.dwSize = ctypes.sizeof(pe); pid = None
    if k32.Process32First(snap, ctypes.byref(pe)):
        while True:
            if pe.szExeFile.decode('utf-8', 'ignore').lower() == name.lower():
                pid = pe.th32ProcessID; break
            if not k32.Process32Next(snap, ctypes.byref(pe)): break
    k32.CloseHandle(snap); return pid

pid = find_pid(PROC_NAME); print("PID:", pid)
if not pid: sys.exit(1)
h = k32.OpenProcess(0x0410, False, pid)
if not h: print("OpenProcess error", ctypes.get_last_error()); sys.exit(1)

class MBI(ctypes.Structure):
    _fields_ = [("BaseAddress", ctypes.c_void_p), ("AllocationBase", ctypes.c_void_p),
                ("AllocationProtect", wt.DWORD), ("RegionSize", ctypes.c_size_t),
                ("State", wt.DWORD), ("Protect", wt.DWORD), ("Type", wt.DWORD)]

def read(ea, size):
    buf = ctypes.create_string_buffer(size); got = ctypes.c_size_t(0)
    if k32.ReadProcessMemory(h, ctypes.c_void_p(ea), buf, size, ctypes.byref(got)):
        return buf.raw[:got.value]
    return b""

SIGS = [b"FWS", b"CWS", b"GFX"]
KEY = b"st_craft_result_neutral_label"

addr = 0
while addr < 0x7FFFFFFFFFFF:
    mbi = MBI()
    if not k32.VirtualQueryEx(h, ctypes.c_void_p(addr), ctypes.byref(mbi), ctypes.sizeof(mbi)):
        break
    base, size = mbi.BaseAddress or 0, mbi.RegionSize
    nxt = base + size
    if mbi.State == 0x1000 and mbi.Protect not in (0, 1) and size:
        pos = base
        while pos < nxt:
            chunk = read(pos, min(0x400000, nxt - pos))
            if not chunk: break
            for sig in SIGS:
                i = -1
                while True:
                    i = chunk.find(sig, i + 1)
                    if i < 0: break
                    hdr = chunk[i:i+8]
                    if len(hdr) == 8:
                        swf_size = struct.unpack("<I", hdr[4:8])[0]
                        if 0x1000 < swf_size < 0x8000000:
                            full = read(pos + i, swf_size)
                            if full:
                                p = os.path.join(OUT, "swf_%X.bin" % (pos + i))
                                open(p, "wb").write(full)
                                print("DUMPED SWF:", p, swf_size)
            j = chunk.find(KEY)
            if j >= 0:
                start = max(base, pos + j - 0x100000)
                p = os.path.join(OUT, "keyctx_%X.bin" % (pos + j))
                open(p, "wb").write(read(start, 0x200000))
                print("KEY CONTEXT:", p, hex(pos + j))
            pos += len(chunk)
    addr = nxt
print("done")