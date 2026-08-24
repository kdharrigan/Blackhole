#!/usr/bin/env python3
"""
test_prebuild.py -- exercise tools/pio_prebuild.py the way PlatformIO does.

That file has broken the build three times now, and never in a way the error
message explained: once with a NameError because SCons' exec() leaves __file__
undefined, once with a link error because its asset list was hand-maintained,
and once by *warning* about a fatal click/esptool mismatch and then letting the
build run for another twenty seconds until the real traceback buried it.

None of that is reachable from a normal `pio run` on a working machine, so it
is faked here: no __file__, an injected env, a fake click, and a fake
tool-esptoolpy package.

    python3 test/test_prebuild.py
"""
import os
import sys
import tempfile
import types

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, 'tools', 'pio_prebuild.py')

# The exact line from esptool 5.x that click 8.2 broke.
BROKEN = 'self.metavar = f"[{self.type.get_metavar(None) or self.type.name.upper()}]"\n'
FIXED = ('self.metavar = f"[{self.type.get_metavar(None, ctx) or self.type.name.upper()}]"\n'
         'def get_metavar(self, param, ctx):\n    return None\n')


class Env:
    """The subset of SCons' env that pio_prebuild.py touches."""

    def __init__(self, esptool_dir):
        self._d = esptool_dir

    def subst(self, s):
        if s != '$PROJECT_DIR':
            raise AssertionError('unexpected subst(%r)' % s)
        return ROOT

    def PioPlatform(self):
        d = self._d
        return types.SimpleNamespace(get_package_dir=lambda name: d)

    def Exit(self, code):
        raise SystemExit(code)


def run(click_version=None, esptool_src=None, quiet=True):
    """Execute the hook in a namespace with no __file__, as SCons does."""
    pkg = None
    if esptool_src is not None:
        pkg = tempfile.mkdtemp()
        os.makedirs(os.path.join(pkg, 'esptool'))
        open(os.path.join(pkg, 'esptool', 'cli_util.py'), 'w').write(esptool_src)
        open(os.path.join(pkg, 'esptool', '__init__.py'), 'w').write('')

    if click_version is not None:
        fake = types.ModuleType('click')
        fake.__version__ = click_version
        sys.modules['click'] = fake

    ns = {'Import': lambda name: ns.__setitem__('env', Env(pkg))}
    out = open(os.devnull, 'w') if quiet else sys.stdout
    saved, sys.stdout = sys.stdout, out
    try:
        exec(compile(open(SRC).read(), 'pio_prebuild.py', 'exec'), ns)
        return 0, ns
    except SystemExit as e:
        return (e.code or 0), ns
    finally:
        sys.stdout = saved
        if quiet:
            out.close()
        sys.modules.pop('click', None)


def main():
    fails = []

    def check(ok, label, detail):
        print(f"  [{'PASS' if ok else 'FAIL'}] {label:<38} {detail}")
        if not ok:
            fails.append(label)

    # 1. It runs at all without __file__ -- the original NameError.
    code, ns = run()
    check(code == 0, "runs without __file__", "SCons exec() context, exit 0")

    # 2. Its asset list is derived, not duplicated, so a new .bin cannot be
    #    forgotten and leave a stale bh_assets_data.cpp behind.
    bins = ns.get('BINS', [])
    src = open(os.path.join(ROOT, 'tools', 'bin2header.py')).read()
    want = [b for b in bins if ("'%s'" % b) in src]
    check(bins and len(want) == len(bins) and 'bh_star.bin' in bins,
          "asset list derived from bin2header",
          f"{len(bins)} blobs, all present in BLOBS")

    # 3. The click/esptool gate ABORTS, and only when it should.
    for label, ver, esp, want_code in [
            ("old click, broken esptool", '8.1.8', BROKEN, 0),
            ("click 8.2, broken esptool", '8.2.0', BROKEN, 1),
            ("click 8.3, broken esptool", '8.3.0', BROKEN, 1),
            ("click 8.3, esptool fixed", '8.3.0', FIXED, 0),
            ("click 8.3, esptool unreadable", '8.3.0', None, 1)]:
        got, _ = run(ver, esp)
        check(got == want_code, "click gate: " + label,
              f"exit {got} (want {want_code})")

    # 4. The escape hatch works, so the gate can never be a dead end.
    os.environ['BH_SKIP_CLICK_CHECK'] = '1'
    try:
        got, _ = run('8.3.0', BROKEN)
    finally:
        del os.environ['BH_SKIP_CLICK_CHECK']
    check(got == 0, "click gate: BH_SKIP_CLICK_CHECK", f"exit {got} (want 0)")

    print()
    if fails:
        print("FAIL -- " + ", ".join(fails))
        return 1
    print("PASS -- the prebuild hook survives the contexts that have broken it")
    return 0


if __name__ == '__main__':
    sys.exit(main())
