# Toolchain setup and recovery

This project needs two Python installations that people often confuse:

| | What it is | Used for |
|---|---|---|
| **System Python** | a normal Python 3.10–3.14 on your PATH | the offline tools in `tools/`, **and** the pioarduino platform installer |
| **PlatformIO's `penv`** | a private virtualenv under `~/.platformio/penv` | running PlatformIO Core itself; you never install into it by hand |

**System Python breaks the firmware build**, not just the offline tools — the
pioarduino platform installer shells out to it, and a missing *or too-new* one
fails the same way. On Windows the
failure looks like this, and the second line is the damaging one:

```
Error: Failed to install Python dependencies into penv
Error: Failed to install Python dependencies (exit code: 2)
...
ModuleNotFoundError: No module named 'click'
```

The installer aborted partway through and left `penv` incomplete, so
`platformio.exe` can no longer start at all.

---

## Windows: which Python?

Three things conspire to make this confusing:

- **`python3` is not a Windows command.** Typing it opens a Microsoft Store stub
  that is *not* Python and installs nothing.
- **`py` always picks the NEWEST installed Python.** Installing 3.12 does not
  make `py` mean 3.12 — if 3.14 is also present, `py --version` still says 3.14.
- **PlatformIO builds its `penv` from whatever Python it found**, which may not
  be the one you meant.

Ask the project what it actually sees:

```powershell
py run.py doctor
```

If you have no Python at all, install one and **reopen the terminal**:

```powershell
winget install -e --id Python.Python.3.12
```

(Or python.org — tick **"Add python.exe to PATH"**.)

### Pinning 3.12 for PlatformIO

The repo's own tools run fine on any Python 3.10+ — numpy, scipy and Pillow all
ship Windows wheels through 3.14. PlatformIO is the fussier one, and pioarduino
documents 3.10–3.14 with 3.12 being the well-trodden path. If the platform
installer fails, rebuild `penv` on 3.12 explicitly.

Find 3.12:

```powershell
py -3.12 -c "import sys; print(sys.executable)"
```

Then in VS Code: **Settings → search `platformio-ide.customPyPath`** → paste that
path. Restart VS Code and PlatformIO rebuilds Core against it.

To make the `py` launcher itself prefer 3.12 in your shell:

```powershell
$env:PY_PYTHON = "3.12"                          # this session
setx PY_PYTHON 3.12                              # permanently
```

---

## Repairing a broken PlatformIO penv

**You may not need to.** `penv` exists only for `platformio.exe` and the VS Code
extension; the "skip penv entirely" route below installs Core into a Python of
your choosing and ignores it completely. If you are happy on the command line,
just clear the half-installed platform (the last two commands in the block
below) and go straight there.

If you do want the extension working, note that Windows will refuse to delete
`penv` while anything is running out of it -- you get
`Access to the path 'python.exe' is denied` and a pile of
`The directory is not empty`. **Close VS Code completely first**, then:

```powershell
Get-Process | Where-Object { $_.Path -like "$env:USERPROFILE\.platformio\*" } | Stop-Process -Force
```

That filter matches only processes running from under `.platformio`, so it will
not disturb unrelated Python work.

Then:

```powershell
# 1. Remove the broken virtualenv and the half-installed platform
Remove-Item -Recurse -Force "$env:USERPROFILE\.platformio\penv"
Remove-Item -Recurse -Force "$env:USERPROFILE\.platformio\platforms\*espressif32*" -ErrorAction SilentlyContinue
Remove-Item -Recurse -Force "$env:USERPROFILE\.platformio\packages\tool-esp_install*" -ErrorAction SilentlyContinue

# 2. Point the extension at 3.12 BEFORE restarting, or it rebuilds on whatever
#    `py` resolves to.  VS Code -> Ctrl+Shift+P -> "Preferences: Open User
#    Settings (JSON)" -> add (note the doubled backslashes, JSON needs them):
#
#      "platformio-ide.customPyPath": "C:\\Users\\you\\AppData\\Local\\Programs\\Python\\Python312\\python.exe"
#
#    Find that path with:  py -3.12 -c "import sys; print(sys.executable)"

# 3. Restart VS Code.  The extension detects the missing Core and reinstalls it
#    ("PlatformIO Core Installer" in the status bar).
```

### Or skip penv and the extension entirely

PlatformIO Core is just a Python package. Installing it directly into a chosen
interpreter removes both the virtualenv and the VS Code extension as variables,
which is the quickest way to find out which of them is actually broken:

```powershell
py -3.12 -m pip install -U platformio
py -3.12 -m platformio run -e waveshare-4b
py -3.12 -m platformio run -e waveshare-4b -t upload
py -3.12 -m platformio device monitor -b 115200
```

`py -3.12 -m` is unambiguous in a way that `py`, `python` and `platformio.exe`
are not. If the build succeeds this way but fails in VS Code, the problem is the
extension's interpreter, not the project.

**One catch with this route.** PlatformIO's own `penv` normally isolates its
dependencies from whatever else you have installed. Installing Core into a
general-purpose interpreter gives that up, and one clash bites immediately:
PlatformIO accepts `click<8.4`, so pip installs 8.3.x, but the bundled `esptool`
calls `ParamType.get_metavar()` the pre-8.2 way. The build compiles everything
and then dies generating `bootloader.bin`:

```
TypeError: ParamType.get_metavar() missing 1 required positional argument: 'ctx'
```

Pin click below 8.2 — 8.1.8 satisfies PlatformIO's `click<8.4,>=8.0.4`.

**Pin it in whichever interpreter actually runs PlatformIO**, and note that is
not always the one you typed. A VS Code build task runs
`~/.platformio/penv/Scripts/platformio.exe`, which uses **penv's** click no
matter what you installed elsewhere. The traceback tells you which: look at the
path of the `click/decorators.py` frame.

```powershell
# for `py -3.12 -m platformio ...`
py -3.12 -m pip install "click<8.2"

# for the VS Code build task / platformio.exe
& "$env:USERPROFILE\.platformio\penv\Scripts\python.exe" -m pip install "click<8.2"
```

Doing both is harmless and saves guessing. `tools/pio_prebuild.py` checks this
at the start of every build and prints the exact command for the interpreter in
use, so you should not have to work it out from a traceback again.

On Linux/macOS the same thing:

```bash
python3 -m pip install -U platformio
python3 -m platformio run -e waveshare-4b
```

Then build again. The first build re-downloads the platform and toolchain, so
it takes several minutes.

On Linux/macOS the same repair is:

```bash
rm -rf ~/.platformio/penv ~/.platformio/platforms/*espressif32* \
       ~/.platformio/packages/tool-esp_install*
python3 -m pip install -U platformio
```

---

## Why this project needs Arduino-ESP32 3.x

The renderer takes a raw framebuffer pointer from
`esp_lcd_rgb_panel_get_frame_buffer()`. That function — along with `num_fbs`,
the vsync callback registration and `esp_lcd_rgb_panel_restart()` — exists only
in ESP-IDF 5.x, i.e. Arduino-ESP32 3.x. PLAN_2 §2 specifies core ≥ 3.2.0 for
this reason.

PlatformIO's *official* `espressif32` platform is frozen on Arduino 2.0.x
(ESP-IDF 4.4), which is why `platformio.ini` pins the community
[pioarduino](https://github.com/pioarduino/platform-espressif32) platform
instead. On core 2.x you get a dozen "not declared in this scope" errors out of
`bh_display.cpp`; there is an `#error` there that says so in one line.

### Why the platform is pinned to 54.03.21, not the newest

The 55.x pioarduino releases ship `tool-esp_install`, whose `penv_setup.py`
pip-installs `uv` into PlatformIO's virtualenv. That step is currently broken for
a lot of people:

```
Error: uv installation via pip failed with exit code 106
Error: Failed to install Python dependencies into penv
```

It is an upstream problem, not a project one — ESPHome users hit the same wall.
Note it says *into penv* regardless of which Python is running PlatformIO, so
installing Core into a different interpreter does not dodge it.

54.03.21 predates that mechanism entirely: it uses the older `tl-install`, and
**no Python file in the platform references `esp_install` or `uv`**, so the
failing code path does not exist. It delivers Arduino-ESP32 3.2.1 + ESP-IDF
5.4.2 — exactly the ≥ 3.2.0 PLAN_2 §2 requires, with every `esp_lcd` API the
renderer needs.

`platformio.ini` carries the 55.x pin commented out. Move to it once that
installer is fixed; the firmware needs nothing from it.

If you already attempted a 55.x build, clear the partial install first or it
gets reused:

```powershell
Remove-Item -Recurse -Force "$env:USERPROFILE\.platformio\platforms\*espressif32*" -ErrorAction SilentlyContinue
Remove-Item -Recurse -Force "$env:USERPROFILE\.platformio\packages\tool-esp_install*" -ErrorAction SilentlyContinue
```

---

## Verifying the toolchain before you build

The offline checks need only system Python and exercise none of the ESP32
toolchain, so run them first — if they pass, any remaining problem is
PlatformIO's, not the project's:

```powershell
py run.py deps
py run.py all-checks
```
