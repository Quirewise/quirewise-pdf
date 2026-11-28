#!/usr/bin/env python3
"""Embed a font file as a C byte array."""
import sys

src, dst = sys.argv[1], sys.argv[2]
symbol = sys.argv[3] if len(sys.argv) > 3 else "qw_pdf_embedded_font"
data = open(src, "rb").read()
with open(dst, "w", encoding="ascii", newline="\n") as out:
    out.write("/* Generated from %s; do not edit. */\n" % src.replace("\\", "/"))
    out.write("const unsigned char %s_bytes[] = {\n" % symbol)
    for i in range(0, len(data), 16):
        out.write("    " + ",".join("0x%02x" % b for b in data[i:i + 16]) + ",\n")
    out.write("};\n")
    out.write("const unsigned long %s_size = %dUL;\n" % (symbol, len(data)))
