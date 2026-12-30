#!/usr/bin/env python3
import sys
# Минимальный shim для единственного употребления в Makefile:
#   hexdump -v -e '1/1 "0x%X,"' file > out.inc.c
args = sys.argv[1:]
files = []
i = 0
while i < len(args):
    a = args[i]
    if a == "-e":
        i += 2  # формат мы знаем: 1/1 "0x%X,"
    elif a.startswith("-"):
        i += 1
    else:
        files.append(a)
        i += 1
data = b"".join(open(f, "rb").read() for f in files)
sys.stdout.write("".join("0x%X," % b for b in data))
