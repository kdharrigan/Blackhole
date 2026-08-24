#!/usr/bin/env python3
"""
test_platformio_ini.py -- nothing but flags inside a flags value.

An indented `;` comment inside a multi-line `build_flags` is not reliably
stripped.  Three explanatory lines sitting inside build_flags reached the
linker as bare words:

    ld.exe: cannot find -lC:/Blackhole/Blackhole/the: Invalid argument
    ld.exe: cannot find -lC:/Blackhole/Blackhole/sensor: Invalid argument
    ld.exe: cannot find -lC:/Blackhole/Blackhole/ring: Invalid argument

-- an error about missing libraries, naming words from an English sentence,
after a full compile.  Explanations belong above the key.

This reads the file RAW on purpose.  Handing it to ConfigParser would strip the
comments and hide exactly the thing being tested, which is what made the
original bug invisible from this machine.

    python3 test/test_platformio_ini.py
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
INI = os.path.join(ROOT, 'platformio.ini')

# Keys whose value is a list of compiler/linker flags.
FLAG_KEYS = ('build_flags', 'build_unflags', 'common', 'build_src_flags')


def flag_values(text):
    """Yield (key, lineno, raw_line) for every continuation line of a flags key.

    A value continues while lines are indented; a non-indented line ends it.
    """
    key = None
    for i, line in enumerate(text.splitlines(), 1):
        m = re.match(r'^([A-Za-z_][\w.]*)\s*=', line)
        if m:
            key = m.group(1) if m.group(1) in FLAG_KEYS else None
            rest = line.split('=', 1)[1].strip()
            if key and rest:
                yield key, i, rest
            continue
        if not line.strip():
            continue
        if not line[0].isspace():          # a new key or section ends the value
            key = None
            continue
        if key:
            yield key, i, line.strip()


def main():
    text = open(INI).read()
    bad = []
    n = 0
    for key, lineno, raw in flag_values(text):
        n += 1
        if raw.startswith(';') or raw.startswith('#'):
            bad.append((lineno, key, raw, "comment inside the value"))
            continue
        for tok in raw.split():
            if tok.startswith('-') or tok.startswith('${'):
                continue
            # -D FOO=bar style, and the tail of an interpolation, are fine
            if tok.startswith('$') or '=' in tok:
                continue
            bad.append((lineno, key, tok, "not a flag"))

    print(f"  checked {n} flag lines in platformio.ini")
    for lineno, key, what, why in bad:
        print(f"  [FAIL] line {lineno} in {key}: {why}")
        print(f"         {what}")
    print()
    if bad:
        print("FAIL -- these reach the compiler and linker verbatim; move prose "
              "above the key")
        return 1
    print("PASS -- every flags value contains only flags")
    return 0


if __name__ == '__main__':
    sys.exit(main())
