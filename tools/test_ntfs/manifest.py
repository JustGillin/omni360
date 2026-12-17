"""What's on a mounted volume, as test_ntfs.cpp prints it: "size fnv64 path"."""
import ctypes, os, subprocess, sys, tempfile

# FNV-1a a byte at a time is slow in Python, so a line of C does it.
src = """unsigned long long fnv(const unsigned char*p,unsigned long long n){
unsigned long long h=14695981039346656037ULL;while(n--)h=(h^*p++)*1099511628211ULL;return h;}"""
with tempfile.TemporaryDirectory() as d:
    open(d + "/f.c", "w").write(src)
    subprocess.check_call(["gcc", "-O2", "-shared", "-fPIC", "-o", d + "/f.so", d + "/f.c"])
    lib = ctypes.CDLL(d + "/f.so")
lib.fnv.restype = ctypes.c_ulonglong
lib.fnv.argtypes = [ctypes.c_char_p, ctypes.c_ulonglong]

root = os.fsencode(sys.argv[1])
out = sys.stdout.buffer
for folder, dirs, files in os.walk(root):
    for d in dirs:
        out.write(b"dir " + os.path.relpath(os.path.join(folder, d), root) + b"\n")
    for f in files:
        path = os.path.join(folder, f)
        data = open(path, "rb").read()
        out.write(b"%d %016x %s\n" % (len(data), lib.fnv(data, len(data)), os.path.relpath(path, root)))
