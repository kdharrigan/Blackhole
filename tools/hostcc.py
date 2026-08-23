"""
hostcc.py -- find a host C++ compiler, or explain clearly that there isn't one.

Two of the checks in this repo (compare_host, syntax_check) build the firmware
sources for the workstation.  That needs a native C++ compiler, which is a given
on Linux and macOS and usually absent on Windows.  Rather than crashing with a
FileNotFoundError, the callers use this to report an honest SKIP -- a check that
could not run is not a check that passed.
"""

import os
import shutil
import sys

CANDIDATES = ('g++', 'c++', 'clang++')

HELP_WINDOWS = """\
No host C++ compiler found on PATH.

This check builds the firmware's render core for your machine so it can be
diffed against the Python model.  It needs a native compiler; the ESP32
cross-compiler PlatformIO installs cannot produce host binaries.

On Windows, any one of these gives you g++:
  winget install MSYS2.MSYS2      then in the MSYS2 shell:
                                  pacman -S mingw-w64-ucrt-x86_64-gcc
                                  and add C:\\msys64\\ucrt64\\bin to PATH
  winget install BriefSystems.w64devkit    (single folder, no installer)
  or install "Desktop development with C++" in Visual Studio Build Tools and
  run these commands from a "Developer PowerShell" (uses cl.exe via clang++)

Everything else in `py run.py all-checks` runs without a compiler."""

HELP_UNIX = """\
No host C++ compiler found on PATH.  Install one:
  Debian/Ubuntu : sudo apt install g++
  Fedora        : sudo dnf install gcc-c++
  macOS         : xcode-select --install"""


def find(required=False):
    """Return the path to a host C++ compiler, or None."""
    for c in CANDIDATES:
        p = shutil.which(c)
        if p:
            return p
    if required:
        sys.stderr.write(help_text() + "\n")
        raise SystemExit(2)
    return None


def help_text():
    return HELP_WINDOWS if os.name == 'nt' else HELP_UNIX


def exe(path):
    """Add .exe on Windows so the built binary is actually runnable."""
    return path + '.exe' if os.name == 'nt' else path
