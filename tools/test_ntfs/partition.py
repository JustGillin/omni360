"""Puts a volume on a disk image as its second partition: partition.py mbr|gpt volume disk"""
import os, shutil, struct, sys

kind, volume, disk = sys.argv[1:]
first = 4096  # sectors
count = os.path.getsize(volume) // 512


def entry(kind, start, length):
    return struct.pack("<B3sB3sII", 0, b"\0" * 3, kind, b"\0" * 3, start, min(length, 0xFFFFFFFF))


with open(disk, "wb") as d:
    if kind == "mbr":
        table = entry(0x0C, 2048, 2048) + entry(7, first, count) + b"\0" * 32
        d.write(b"\0" * 446 + table + b"\x55\xAA")
    else:
        d.write(b"\0" * 446 + entry(0xEE, 1, 0xFFFFFFFF) + b"\0" * 48 + b"\x55\xAA")
        header = b"EFI PART" + b"\0" * 64 + struct.pack("<QIII", 2, 128, 128, 0)
        d.write(header.ljust(512, b"\0"))
        part = lambda start, end: b"\1" * 16 + b"\2" * 16 + struct.pack("<QQQ", start, end, 0) + b"\0" * 72
        d.write((part(2048, 4095) + part(first, first + count - 1)).ljust(128 * 128, b"\0"))
    d.seek(first * 512)
    with open(volume, "rb") as v:
        shutil.copyfileobj(v, d, 1 << 22)
