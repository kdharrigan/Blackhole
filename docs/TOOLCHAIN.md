# Toolchain setup and recovery

This project needs two Python installations that people often confuse:

| | What it is | Used for |
|---|---|---|
| **System Python** | a normal Python 3.10–3.14 on your PATH | the offline tools in `tools/`, **and** the pioarduino platform installer |
| **PlatformIO's `penv`** | a private virtualenv under `~/.platformio/penv` | running PlatformIO Core itself; you never install into it by hand |

**A missing system Python breaks the firmware build**, not just the offline
tools — the pioarduino platform installer shells out to it. On Windows the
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

## Windows: install Python first

`python3` is not a Windows command, and typing it opens a Microsoft Store stub
that is *not* Python. Check what you actually have:

```powershell
py --version
```

If that fails, install Python and **reopen the terminal** afterwards:

```powershell
winget install -e --id Python.Python.3.12
```

(Or python.org — tick **"Add python.exe to PATH"**.)

---

## Repairing a broken PlatformIO penv

Do this *after* installing system Python, or it will just break again.

```powershell
# 1. Remove the broken virtualenv and the half-installed platform
Remove-Item -Recurse -Force "$env:USERPROFILE\.platformio\penv"
Remove-Item -Recurse -Force "$env:USERPROFILE\.platformio\platforms\*espressif32*" -ErrorAction SilentlyContinue
Remove-Item -Recurse -Force "$env:USERPROFILE\.platformio\packages\tool-esp_install*" -ErrorAction SilentlyContinue

# 2. Restart VS Code.  The PlatformIO extension detects the missing Core and
#    reinstalls it automatically ("PlatformIO Core Installer" in the status bar).
```

If you do not use the VS Code extension, install Core against your system
Python instead:

```powershell
py -m pip install -U platformio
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

### If the 55.x platform installer keeps failing

`platformio.ini` has a commented fallback pinning an older pioarduino release
that predates the `tool-esp_install` mechanism. Arduino 3.2.1 still satisfies
PLAN_2's ≥ 3.2.0:

```ini
platform = https://github.com/pioarduino/platform-espressif32/releases/download/54.03.21/platform-espressif32.zip
```

Swap it in, delete `~/.platformio/platforms/*espressif32*` so the old one is not
reused, and rebuild.

---

## Verifying the toolchain before you build

The offline checks need only system Python and exercise none of the ESP32
toolchain, so run them first — if they pass, any remaining problem is
PlatformIO's, not the project's:

```powershell
py run.py deps
py run.py all-checks
```
