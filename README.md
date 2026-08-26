# Black Hole Screensaver — Waveshare ESP32-S3-Touch-LCD-4B

An idle-triggered, touch-dismissed screensaver that renders a gravitationally
lensed Schwarzschild black hole with an accretion disk on a 480×480 RGB panel,
fed by a 20-zone photoresistor ring around the bezel: shine a light at the edge
of the screen and matter falls in from that direction.

The physics is not computed on the device. Every null geodesic is traced once,
offline, in Python, and what it hit is stored in a flash lookup table. At
runtime the animation is about twenty integer operations per pixel — no float,
no divide, no square root.

<p align="center">
  <img src="docs/bh_device_480.png" width="380" alt="rendered from the baked LUTs">
  <img src="docs/bh_device_fed.png" width="380" alt="with a lamp at the upper-left bezel">
</p>

---

## Status

| | |
|---|---|
| Offline pipeline (baker, preview, acceptance harness) | **complete and validated** |
| Firmware render / blit / feed core | **complete, cross-validated against the preview** |
| Panel, touch, sensor, screensaver drivers | **complete, not yet run on hardware** |
| `src/board_config.h` pin map and ST7701 init | **filled in from a verified working build** |

Nothing has been flashed yet. The pin map, timings and expander bit assignments
now come from a build known working on this exact board
(`kdharrigan/CMS-LCD`) — see [`docs/WAVESHARE_ESP32S3_TOUCH_LCD_4B.md`](docs/WAVESHARE_ESP32S3_TOUCH_LCD_4B.md).
The colour gate still runs first by default; verify it before enabling the
renderer.

---

## Quick start

```bash
git clone https://github.com/kdharrigan/Blackhole.git
cd Blackhole
git checkout claude/waveshare-board-codegen-t5re8b
```

Everything below runs on your laptop, no board required.

**Linux / macOS**

```bash
python3 run.py deps
python3 run.py all-checks
python3 run.py preview
```

**Windows (PowerShell)**

```powershell
py run.py doctor        # which interpreter and tools does this project see?
py run.py deps
py run.py all-checks
py run.py preview
```

`py run.py` on its own lists the available tasks. There is also a `Makefile`
with the same targets for Unix shells, but `run.py` works everywhere and is the
one to reach for. Individual tools can be run directly too:
`py tools/preview.py --lamp 45`.

Two of the checks (`compare`, `syntax`) build the firmware sources for your own
machine and so need a native C++ compiler. That is standard on Linux and macOS
and usually absent on Windows; without one they report **SKIP** rather than
failing, and `run.py` says plainly which checks did not run. See
`tools/hostcc.py` for the shortest route to a Windows `g++` if you want them.

The baked LUTs are committed, so you can build firmware without re-running the
bake. To regenerate them (≈65 s): `py run.py bake`.

### Building for the board

1. **Fill in `src/board_config.h`.** It ships with placeholder pins and a
   placeholder ST7701 init sequence, and a `#error` that stops the build until
   you set `BOARD_CONFIG_VERIFIED 1`. **`pio run` will fail on that `#error`
   until you do — that is the gate working, not a broken build.** Transcribe the values from the
   `ESP32-S3-Touch-LCD-4B-Demo` archive on the Waveshare wiki. The wiki page
   itself does not publish the GPIO map or the RGB timings, and the 4.3″/7″
   boards use a different map — copying from those gives a rolling or
   colour-swapped panel.
2. **Flash the unmodified vendor LVGL demo first.** That proves the toolchain,
   USB, panel and touch before any project variable enters.
3. `pio run -t upload` with `-DBH_BRINGUP=1` (the default) shows solid
   red / green / blue / white / black. Confirm no roll, shimmer or horizontal
   offset, and that red is red. *Red appearing blue means the R and B pin
   groups are swapped.*
4. Run the Phase 0 bench: `pio run -t upload -e bench`, and paste its output
   into the table below.
5. Set `-DBH_BRINGUP=0` and flash the screensaver.

### It looks grainy

Two different things get called that, and only one of them is grain.

**Crawling noise over the whole image.** The dither offset used to move every
frame. That trades a fixed pattern for temporal averaging, which only works if
the eye integrates the frames — and at this board's ~14 fps it does not.
Measured on a completely frozen scene, animating the offset changes **11.7% of
the panel every frame** by about 7/255. That is the grain. `BH_DITHER_ANIMATE`
now defaults to 0, and it costs nothing: shifting a tiled mask does not change
its spatial statistics, so the banding figure is identical either way. Turn it
back on above ~40 fps, where the averaging would actually be perceived.

The dither *mask* is not worth touching, incidentally. 8×8 Bayer and a 32×32
blue-noise mask both come within 2% of the 4×4 on visible (low-frequency)
residual, because what is left is dominated by the 2× block structure and the
256-entry ramp, not by the pattern.

**Blockiness.** The render buffer is 240×240 and the panel is 480×480, so every
pixel is a 2×2 block and the disk's filaments stair-step. `-DBH_BLIT_SMOOTH=1`
interpolates the *index* at the four half-pixel offsets (weights 9:3:3:1) so
the blocks become a continuous surface. No extra flash and no bigger LUT.

It is off by default because it is not free: measured on the host, the smoothed
blit costs **2.0×** the plain one. The blit is already this board's frame-rate
bottleneck, so that is an upper bound rather than a prediction — on the device
the blit is largely PSRAM-write-bound and some of the extra arithmetic will
hide behind those stalls. Build it, read the HUD's `blit` and `fps`, and decide.

Rendering natively at 480×480 is the other answer and a worse one: the index
buffer would go from 57 KB to 230 KB, which does not fit in internal SRAM, and
the ray LUT would quadruple to 691 KB. The render cost quadruples with it.

### The sound waves are missing

The microphone is not switched off by anything — `bh_audio_init()` runs before
the synthetic fallback, so a codec that answers wins. If the boot log says

```
bh_audio: ES7210, I2S 16000 Hz mono on DIN=15
```

then the real microphone is live and the synthetic clap is *not* running. If
the HUD then shows `pk 0`, that is the raw peak sample straight out of the I2S
read, and zero means the codec is handing back literal silence rather than a
quiet room.

Note what does *not* follow from a successful init: `write_regs()` only checks
that each byte was ACKed, and a part sitting in reset ACKs everything. Build
with `-DBH_AUDIO_PROBE=1` to read the registers back and dump the bus:

```
bh_audio probe ------------------------------------------
  ES7210 registers: 0 of 24 differ, 0 unreadable
  I2S: 2048 samples, 0 non-zero, peak 0
  -> registers hold, I2S clocks, every sample is zero...
```

The two outcomes separate cleanly. Registers differing means the init table is
wrong for this part. Registers holding with zero samples means it is configured
but not converting — MCLK, the slot format (an ES7210 is a four-channel part
and may want TDM rather than two-slot Philips), or the analog front end still
powered down.

To watch the rest of the scene while that is unresolved,
`-DBH_AUDIO_FORCE_SYNTH=1` drives the acoustic layer from a synthetic clap. It
announces itself at boot, deliberately: a clap on a timer looks exactly like a
working microphone, and mistaking one for the other costs more time than having
no sound at all.

### It boots, and the screen stays black

That is the screensaver waiting. It is *not* armed at boot — the panel is black
and the render loop does nothing until the idle timer expires, which on the
default build is **60 seconds**. A HUD line of `0.0 fps render 0 us blit 0 us`
during that window means "nothing to draw yet", not "hung":

```
[hud] waiting -- screen stays black for another  52.0 s (BH_IDLE_MS=60000; -e demo arms in 5 s)
```

Build `-e demo` to arm after 5 s with touch dismissal off, which is what you
want while working on it.

If that countdown **stops counting down**, something is reporting activity.
Touch is the only thing that does, so it is the GT911 — a flat panel under
room light can produce spurious presses. `-e demo` sets `BH_TOUCH_DISMISS=0`
and swallows them.

### When flashing fails

Both of the failures below come from the toolchain or the cable, never from the
firmware — flashing happens before a single line of this project runs.

**`TypeError: ParamType.get_metavar() missing 1 required positional argument:
'ctx'`**, thrown from inside esptool while generating `bootloader.bin`.

Nothing to do with esptool. click 8.2 added a required argument to a method the
bundled esptool still calls the old way, and something upgraded click inside
PlatformIO's own virtualenv. Fix it there — 8.1.8 still satisfies PlatformIO's
`click<8.4,>=8.0.4`:

```
& "$env:USERPROFILE\.platformio\penv\Scripts\python.exe" -m pip install "click<8.2"
```

`tools/pio_prebuild.py` now stops the build *before* compiling if it sees this
combination, and prints that command. It checks the call in esptool's source
rather than click's version alone, so it will stop complaining by itself once
esptool is fixed upstream. `BH_SKIP_CLICK_CHECK=1` bypasses it.

**`ld.exe: cannot find -lthe`**, or `-lsensor`, `-lring`, or any other English
word, at the link step.

Those are words from a comment, not a missing library. An indented `;` comment
inside a multi-line `build_flags` value is not reliably stripped, so its text
reaches the linker verbatim. Explanations go *above* the key, never between
`build_flags =` and the next key. `test/test_platformio_ini.py` enforces this,
reading the file raw — handing it to a config parser strips the comments and
hides the very thing being checked.

**`A serial exception error occurred: Write timeout`.**

esptool opened the port and got no reply, so the chip is not listening. In
rough order of likelihood:

1. **Something else is holding the port.** A `pio device monitor`, a VS Code
   serial terminal, Arduino IDE. On Windows the second opener's writes just
   stall. Close them all — including tabs you think are dead.
2. **The chip is not in download mode.** The auto-reset over DTR/RTS is not
   always reliable. Do it by hand: hold **BOOT**, tap **RESET**, release
   **BOOT**, then upload. Press **RESET** afterwards to run the image.
3. **The wrong USB-C port.** This board has two. Flash over the CH343P/UART0
   one; the native-USB port will not work, because the firmware builds with
   `ARDUINO_USB_CDC_ON_BOOT=0`. `pio device list` shows which is which, and
   `pio run -t upload --upload-port COM12` pins it.
4. **A charge-only cable, or a hub.** Straight into the machine with a cable
   you have moved data over.
5. **`upload_speed` too high for the link.** Only worth trying once the above
   are ruled out — if 921600 has ever worked on that machine, the speed is not
   what changed. Lower the `upload_speed` line at the bottom of
   `platformio.ini` to `460800`, or `115200` to be certain.

---

## How it works

### The idea

Schwarzschild spacetime is static, so the ray that lands on pixel (x, y) hits
the same disk radius and azimuth forever. `tools/generate_lut.py` traces every
ray once and stores, per pixel of a 240×240 render grid:

```c
typedef struct { uint8_t r, phi, gain; } bh_hit_t;   // 3 B/px
```

`r` is the disk radius quantised over [3, 13] (255 = missed the disk), `phi` the
azimuth, and `gain` the quantised shading variable `g·Tn` — the Doppler +
gravitational redshift factor times the Novikov–Thorne temperature profile,
scaled by the sub-pixel coverage.

Per frame the renderer then does, for each pixel:

```c
ph = phi + phase[r];              // differential rotation, one u8 add
t  = turb[r][ph];                 // gas structure, one flash read
x  = (gain * t) >> 8;             // beaming × turbulence
x  = (x * fade) >> 8;             // screensaver fade
x += overlay[r>>2][ph>>1];        // sensor feed
x += glow;                        // bezel entry glow
```

`x` indexes a 256-entry RGB888 ramp that carries the entire look: the blackbody
colour shift with `g` (since `g³·B_{ν/g}(T) = B_ν(gT)`, the colour is just
`ramp[g·T]`), the `g⁴` beaming intensity, the tone map, the saturation boost and
the final gamma. 768 bytes of flash replace every float in the per-pixel path.

### Memory discipline

An RGB panel has no frame memory: the LCD peripheral DMAs the framebuffer out of
PSRAM continuously, forever. That is the binding constraint, so:

- The render pass writes a **240×240 byte index buffer in internal SRAM**
  (57.6 KB, `MALLOC_CAP_INTERNAL`) — never PSRAM.
- The blit is the **only** code that touches PSRAM, in one sequential
  2× upscale pass, from **one core only**. Touching PSRAM from both cores during
  a frame is a documented cause of a permanent horizontal image shift.
- **LUTs live in flash `.rodata`**, on a different SPI bus from the octal PSRAM,
  so a table read does not compete with scan-out. Never copy them into PSRAM.

Holding a ramp *index* rather than finished RGB565 in the internal buffer is
what lets the Bayer dither be evaluated at destination (480×480) resolution
instead of being doubled into 2×2 blocks.

### Flash budget

| Asset | Size | What |
|---|---:|---|
| `bh_ray.bin` | 172,800 B | 240×240 × 3 B geodesic records |
| `bh_sky.bin` | 115,200 B | lensed starfield, RGB565 |
| `bh_screen.bin` | 115,200 B | per-pixel screen (angle, radius) for the bezel glow |
| `bh_turb.bin` | 65,536 B | 256×256 azimuthal turbulence |
| `bh_snd.bin` | 115,200 B | acoustic wavefronts (phase, amp+tint) |
| `bh_traj.bin` | 4,608 B | 24 stream-fan stamps |
| `bh_ramp.bin` | 768 B | the shading ramp |
| `bh_snd_ramp.bin` | 768 B | additive acoustic ramp (both tints) |
| `bh_snd_front.bin` | 256 B | wavefront x packet envelope |
| `bh_star.bin` | 1,536 B | 192 steps of the tidal-disruption path |
| **total** | **578 KB** | |

### Sound falling in

The on-board microphone drives a second animated layer: sound is a pressure wave
riding the infalling gas, drawn as concentric wavefronts converging from the mic
side of the bezel, their wavelength compressing geometrically inward because the
flow accelerates, piling up and brightening at the sonic surface (r ≈ 6), then
reddening and extinguishing at the horizon by the same gravitational redshift
fade the streams use.

The desktop reference for this integrates emission volumetrically along each
ray, which is exactly the kind of per-pixel work the LUT architecture exists to
avoid. It collapses anyway, because of one geometric fact: **the wave slab sits
perpendicular to the view axis**, so a ray crosses it once, at essentially
constant radius — measured, ρ at the crossing correlates 0.982 with the ray's
impact parameter, the 2% being real gravitational bending. So the oscillating
part of the integrand factors out, and the whole integral bakes down to two
bytes per pixel:

```c
phase : SND_K*ln(rho - 0.95), quantised so one u8 wrap spans 4 wavelengths
amp   : bit 7 = tint (outer teal / inner plunging orange), bits 0..6 = envelope
```

At runtime, marching the fronts inward is one u8 add — the same trick that turns
the disk:

```c
ph = snd_phase[p] + t_phase;          // one add
v  = (amp * snd_front[ph]) >> 8;      // wavefront x packet envelope
v  = (v * mic_gain) >> 8;             // what the microphone drives
```

Two things keep it inside the scene rather than pasted over it:

**Occlusion.** The bake integrates each ray backwards from the camera and stops
accumulating acoustic emission the moment that ray registers a disk hit —
everything beyond is behind an opaque surface. Sound drawn over the disk went
from 23% of disk pixels to 9% (the remainder is genuinely in front). It costs
nothing at runtime; the occlusion is already in the baked amplitude.

**The funnel.** Two pile-ups shape the inward march: the sonic surface at
r ≈ 4.6, where the inflow goes supersonic and sound can no longer swim back
out, and a stall band at r ≈ 2.85 — just outside b_crit — where the fronts
stack against the shadow and freeze. Mean acoustic intensity runs 16.8 near the
shadow against 6.3 at the frame edge. The wavelength compresses ~8× from the
outer edge inward, capped so the fronts stay near 4 px at the shadow rather
than aliasing.

Nothing is ever drawn crossing the horizon, and that is deliberate: a distant
observer never sees anything cross. The freeze *is* the drama, and it is the
same choice PLAN_2 §7 already made for the light-fed streams.

The mic front-end follows the sensor ring's rules for the same reasons: log
domain, events on the **derivative** against a slow asymmetric noise floor (a
fan or a conversation decays into the floor and stops driving the display, but a
clap still lands), and a refractory period so one clap is one event. A sustained
level sets a baseline glow; a transient sends a bright packet inward that decays
over ~0.9 s.

### A star being consumed

Every few minutes a star wanders in from the far field and is torn apart. It
runs in four acts — approach, disruption, feed, relax — and only the first
needed anything new.

The lensed images are not drawn. The bake already knows, for every pixel whose
ray escapes, *which direction on the sky* that ray came from; that is what the
starfield is looked up with. Inverting it with a KD-tree turns the question
"where is the black hole's image of a source at this angle?" into a search over
data the renderer already has. So the star's images come out of the same
geodesics that draw the disk, and they behave the way the geodesics say:

| offset from the hole | images | radius, px | magnification |
|---:|---:|---|---:|
| 11.00° | 1 | 72 | ×1.0 |
| 7.34° | 1 | 82 | ×2.8 |
| 4.14° | 2 | 132 and 93 | ×17.8 |
| 1.54° | 2 | 118 and 103 | ×24.8 |
| 0.00° | ring | 110 | ×478 |

(Straight out of the bake log — `generate_lut.py` prints these as it walks the
path.) The second image appears on its own, straddling the Einstein radius, and
the pair closes onto the ring at r = 110 px as the source crosses behind the
hole. None of that is scripted.

#### Is the star the right size?

Roughly, yes — to about 40%. The scene's units are Schwarzschild radii, the
camera sits at 60 r_s, and the source's angular radius is 0.32°, so it is a body
of radius **0.335 r_s** at the hole's distance. What that corresponds to depends
on the hole's mass:

| M_BH | R_☉ / r_s | our star is | tidal radius for a Sun-like star |
|---:|---:|---:|---:|
| 10⁵ M_☉ | 2.36 | 0.14 R_☉ | 109 r_s |
| 10⁶ M_☉ | 0.236 | **1.4 R_☉** | 24 r_s |
| 3×10⁶ M_☉ | 0.079 | 4.3 R_☉ | 11 r_s |
| 10⁷ M_☉ | 0.024 | 14 R_☉ | 5 r_s |

So at 10⁶ M_☉ — squarely in the range where tidal disruptions are actually
observed — this is an ordinary F-type main-sequence star. Nobody chose that; the
angular size was picked so the images would resolve at 240×240.

Against the hole it is small, and correctly so: 0.129× the shadow's radius,
**1.7% of its area**. What makes it look larger on screen is magnification,
which is the entire point — ×478 at the ring — plus the glow: the star's true
image is 6.2 px across, and the splat profile is 11 px wide, so at minimum
magnification it is drawn about 1.8× oversize.

Two things are *not* faithful. The tidal radius for that pairing is ~34 r_s and
the frame is only ±13 r_s, so a real star would come apart well before it
entered shot — the disruption is timed to the visual passage behind the hole
instead. (Less contradictory than it sounds: the screen axis is impact
parameter, not distance, so a star disrupting at 34 r_s can legitimately show
images at 12 r_s while it is nearly behind the hole.) And a genuine *background*
star would be a point source some 10⁷ times smaller in angle — but that is not
what this is.

`STAR_SEARCH_DEG` in `tools/bh_physics.py` is the knob; 0.225 would make it
exactly solar for a 10⁶ M_☉ hole.

#### It is one star. The second image is the lens.

A black hole bends light around *both* sides of itself, so a single source
behind it is seen twice: a brighter image outside the Einstein radius, and a
fainter, inverted one inside it, on the exactly opposite side. There is no
second star anywhere in this project — `STAR_BETA0_DEG` describes one source
falling in, and everything else is what the geodesics do to its light.

The bake proves it, because point-mass lensing has two signatures neither the
baker nor the renderer knows anything about:

| | measured across the path |
|---|---|
| angular separation | 180.0° |
| r₊ · r₋ vs r_E² | equal to within 1% |

The second is the one worth staring at. `θ₊ · θ₊ = θ_E²` is the defining
invariant of a point-mass lens, and it is nowhere in the code — the baker
inverts the escape map with a KD-tree and reports whatever pixels it finds. The
invariant falling out of the answer is the geodesic integrator agreeing with
general relativity to 1% on a quantity nobody asked it about.

`tools/check_star.py` asserts both, so an image pair that is not a real lensed
pair fails the build rather than just looking odd. That caught a genuine bug:
for eight consecutive steps, a gap in the azimuth binning cut one image in
half, both slots landed on the same side — two blobs at identical radius 13°
apart — and the real second image vanished. The pair is 180° apart *because
that is what a lens does*, so runs less than a right angle apart are now merged
as one image before the two sides are taken.

Storing it took one primitive. Each of the 192 steps holds two **arcs** —
radius, centre angle, half-extent, brightness, four bytes each. A point image
is an arc with a near-zero span; the Einstein ring is an arc with a span of π.
That unification is the whole trick: with a separate "dot" and "ring" case
there is a threshold deciding between them, and the ring renders as drawn
geometry. As one primitive at different magnifications, it renders as light.

The ring comes out broken on the left and right, and that is correct — those
are the azimuths where the accretion disk crosses in front of it, so those rays
never reach the sky at all.

#### Why it used to be blue

The star's images share the disk's shading ramp, because they are drawn into
the same index buffer. That ramp is indexed by `g·T`, so its top end is the
disk's *extreme-blueshift* colour — and index 255 is not even the brightest
entry, it is 36% darker than the white point at 153:

| index | RGB | luminance |
|---:|---|---:|
| 153 | (235, 218, 236) | 223 |
| 255 | (113, 141, 255) | 143 |

The arc is oversampled about 2.5× and the splat accumulates, so the core ran to
an index of ~644 and clipped into that blue no matter what the profile peaked
at — which is why capping the profile at 153 changed nothing the first time I
tried it. The fix is to saturate at the ramp's brightest entry instead, found
by scanning it rather than hardcoded.

It matters because gravitational lensing is *achromatic*: it bends every
wavelength identically and preserves surface brightness, and the blueshift
falling in cancels the redshift climbing out. A lensed image has the source's
colour. Painting it with the disk's Doppler shift was borrowing physics that
belongs to something else — and it made the frame ambiguous, because the disk's
inner edge is genuinely blueshifted. Now the only blue in the frame is the blue
that means something.

Two more details are worth noting. The radial profile is wider than the image:
an Einstein ring really is thin, because radial magnification stays near unity
while the tangential one diverges, so the width on screen is the glow, not the
image — and it has to be wide because the shading ramp is black below index 32,
which puts a physically-scaled halo entirely in the ramp's dead toe. And the
splat is fixed point throughout, with its own Q15 sine table: that is what lets
`compare_host.py` hold the star to the same bit-for-bit standard as the rest of
the renderer, since float trig cannot be made to agree between xtensa-gcc and
numpy — dropping ~2600 `sinf`/`cosf` calls from the widest frames is a side
benefit, not the reason.

After the flash, the debris is handed to the ordinary stream machinery at the
bezel angle the star arrived from — so it is lensed, beamed and sheared by
differential rotation with no extra code.

#### Why the disk turns blue afterwards

Because real ones do. Optically-selected tidal disruptions are *blue
transients*: they sit at a roughly constant blackbody temperature of a few
× 10⁴ K and stay blue as they fade, which is one of the things that
distinguishes them from supernovae — those redden. The debris circularises into
a compact, briefly near-Eddington flow far hotter than the quiescent disk, so
the emission moves into the UV. X-ray-selected events are hotter still.

Getting it on the panel took no new rendering. The shading ramp is indexed by
`g·T·turb`, and its top end is the hot, blueshifted end, so raising the
accretion rate walks the disk up the ramp on its own — the same one-multiply
lever the room lights already pull:

```c
s_frame.fade_q8 = (s_frame.fade_q8 * bh_star_accretion_q8()) >> 8;
```

The rate climbs to 1.9× as the star comes apart, then decays as **t^(-5/3)** —
the return rate of the most bound debris, and the reason TDE light curves have
the shape they do. Measured on the state machine, peak to settled:

| t after disruption | rate |
|---:|---:|
| 0 s | 1.90× |
| 5 s | 1.54× |
| 10 s | 1.35× |
| 20 s | 1.16× |
| 30 s | 1.08× |
| 50 s | 1.00× |

1.9× is deliberate rather than tuned by eye: it is where the *inner* disk goes
blue while the outer disk keeps its warm turbulent structure, which is the real
T ∝ r^-3/4 gradient showing itself. At 2.3× the whole disk saturates into a
flat blue blob and the structure is gone. The curve is rescaled to land exactly
back at 1.0× when relax ends — a t^(-5/3) tail is still ~10% high when the
window closes, and dropping that in one frame reads as a flicker.

#### Pacing

One star, once. The whole event runs about 100 s, and the approach carries
half of it, because the approach is where the lensing happens:

| act | duration |
|---|---:|
| approach | 48 s |
| disruption | 2.4 s |
| feed | 18 s |
| relax | 32 s |

The bake gives 192 steps to spend on the approach; at 48 s and ~14 fps that is
three or four frames per step, which is enough to see the images hop. So the
firmware interpolates between steps — four lerps, with the angle taking the
short way round. That is only safe because the bake keeps each image in the
same slot from step to step: the first version sorted the pair by brightness,
and when their ordering flipped the two images traded slots. Showing one baked
step at a time that was invisible; interpolating, it flung both images across
the frame at 19 px per frame. With slots pinned, the largest frame-to-frame
move is 6 px, in six frames out of 686 — real motion near maximum
magnification, where the images genuinely do move fast.

`test/host_star` runs the state machine on the workstation and prints the
timeline, which is how all of the above is checked — none of it is visible in a
still frame.

#### What the ring does when the star is eaten

The ring is not an object — it is the *image* of the star. So when the star
stops being a compact source, the image stops existing, and what replaces it
comes from somewhere else entirely.

Over the 2.4 s of `BH_STAR_DISRUPT_MS` the firmware drops the lensed images
outright (`s_cur = nullptr`) and draws only an expanding flash: the last arc,
its azimuthal half-extent growing 88° → 132° while its brightness falls 255 → 0.
That is the finite-source effect run backwards. Peak magnification of a lensed
source goes roughly as 2/ρ, so as the debris spreads, ρ climbs, the ring
thickens and dims, and the caustic washes out. Meanwhile the accretion rate
ramps 1.0× → 1.9× on the same clock, so the two cross over: the light stops
arriving from *behind* the hole and starts arriving from *around* it.

By the time the flash reaches zero there is no ring at all — only a disk
running at 1.9× and cooling back down over the next 50 s, plus the debris
stream entering at the bezel angle the star arrived from.

Two things here are compressed rather than wrong. Real fallback takes weeks to
months, not the 2.4 s + 18 s + 32 s the state machine allows it. And the debris
of a real disruption does not lens into one neatly widening arc — the image
smears in a way one arc primitive cannot represent. What is faithful is the
*order*: ring, then flash, then no ring and a hot disk.

#### Thirty of them

The bake holds **30 distinct paths**, not one. They differ in source size
(0.18°–0.55°, which is 0.8–2.4 R_☉ at 10⁶ M_☉), entry direction, sweep
direction, and closest projected approach — so some close into a full Einstein
ring and some only ever reach a pair of arcs, which is what most real
encounters look like. 46 KB of flash, and the firmware costs nothing extra: the
path index is an offset into the same table.

Size is not decoration. A larger source washes out the caustic, so its peak
magnification falls and its ring comes out thicker — the spread between these
thirty is the lens responding to the source, not thirty hand-tuned drawings.
Measured across the population, the widest arc runs from 15° to 105°.

One star at a time, drawn at random, avoiding the last four so repeats are not
obvious. The gap is random too — `BH_STAR_GAP_MIN_MS`..`BH_STAR_GAP_MAX_MS`,
45 s to 4 minutes by default — because a fixed interval reads as a machine
cycling, which is the opposite of what a rare event should feel like. The RNG
is seeded from `esp_random()` at boot, so two boards do not show the same
sequence.

`tools/check_star.py` now holds *every* path to the lensing invariants, not
just the first: across all thirty, the images stay within 11° of opposite and
`r₊·r₋ = r_E²` holds to 4.4%. It also asserts the population actually varies —
otherwise "30 stars" is one star thirty times.

`-e demo` fires the first 8 s after boot. `-DBH_STAR_ONE_SHOT=1` goes back to a
single star.

### Ambient light drives the accretion rate

The ring's mean channel — what §6 calls ambient — sets how brightly the hole
burns. It multiplies into the same software gain the screensaver fade already
uses, so it costs nothing per pixel. A dark room banks the fire to 45%; a lit
one runs it at full. Turning the room lights on visibly stokes it.

`-e demo-light` simulates the panel lying flat under room lighting with no ring
fitted: near-uniform overhead illuminance, a weak tilt toward one fixture, and
the 2:1 unit spread real GL5528s have. Simulated across light levels:

| room | ambient (log2 Ω) | accretion | lobes reported |
|---|---:|---:|---|
| dark, 1 lx | 14.65 | 0.06 | — |
| dim, 50 lx | 10.70 | 0.72 | — |
| normal, 150 lx | 9.59 | 0.90 | one, at the tilt |
| bright, 500 lx | 8.38 | 1.00 | one, at the tilt |

Two things fall out of that model, and both are the design working:

**Uniform light is a large ambient signal with almost no direction.** A flat
panel under a ceiling fixture makes the disk bright and throws barely any
stream, because there is no direction to throw it from. That is the honest
reading, not a failure.

**Uncalibrated, the ring invents a direction.** With the offsets missing, the
same simulation reports three lobes at 231°, 133° and 318° — *identical at every
light level*, because the cell spread is multiplicative and the deviation is
scale-invariant in log space. The reported direction is pure sensor variation.
Apply the uniform-illumination calibration and it collapses to one lobe at
exactly the tilt. This is why §6 calls that calibration mandatory, and it is
worth seeing before trusting any zone reading.

**A steady light stops feeding.** Events trigger on the derivative against a
~2 minute baseline, so switching the lights on throws a stream for a few
seconds and then the baseline absorbs it. The disk stays bright; the stream
stops. A lamp left on is not an infinite stream.

### The feed

Twenty CdS cells at 18° pitch. The overlap between neighbours is the mechanism,
not a defect: a lamp lights 3–5 adjacent cells and a circular-statistics
centroid recovers the direction to **0.04°** despite the coarse pitch.

Three things in `bh_sensor_ring.cpp` are load-bearing:

- Processing is in the **log domain**. Illumination is multiplicative, so
  common-mode subtraction is exact in log space and degrades with brightness in
  linear space.
- Events trigger on the **derivative** against a ~2 min baseline, never on
  level. Trigger on level and a lamp left on means an infinite stream.
- A **per-lobe refractory period**, or a torch swept across the bezel fires
  hundreds of events.

Those, plus the `k_i` self-glow subtraction, are also the three independent
defences against the self-feed loop — the panel lighting its own sensors is
positive feedback with real gain.

Stream visuals are deposited into an overlay indexed by disk *(r, ψ)* where ψ is
the gas label, not the physical azimuth. Differential rotation then shears the
deposit automatically; that shear **is** the trailing arc, and there is no code
for it.

---

## Validation

Everything below runs without hardware.

### The integrator is right

`tools/test_physics.py` checks the raytracer against closed-form Schwarzschild:

| Test | Result |
|---|---|
| Capture boundary | lands in (2.59808, 2.59908) vs `b_crit = 3√3/2 = 2.59808` — **0.04 %** |
| Light deflection, b = 20…160 | matches `4M/b + 15πM²/4b² + 128M³/3b³` to **< 0.07 %** |
| Beaming at the ISCO | `g` ratio exactly 3.000, `g⁴` ratio **81.0×** |

### The firmware and the preview are the same renderer

`tools/compare_host.py` compiles `src/bh_render.cpp`, `src/bh_blit.cpp` and
`src/bh_feed.cpp` — the actual firmware sources, unmodified — for the host, runs
them against the same `assets/*.bin` the device gets, and diffs the output
against `tools/preview.py`:

```
  t=       0 ms lamp= None : exact 100.00%   max channel delta   0
  t=    1500 ms lamp= None : exact 100.00%   max channel delta   0
  t=    4321 ms lamp= None : exact 100.00%   max channel delta   0
  t=       0 ms lamp= 45.0 : exact 100.00%   max channel delta   0
  t=    2000 ms lamp=300.0 : exact 100.00%   max channel delta   0
  t=    7777 ms lamp=137.0 : exact 100.00%   max channel delta   0

PASS -- firmware renderer and preview are bit-identical
```

So "the preview matches the panel" is not an article of faith: the preview is a
model of the code that runs on the board, and any divergence shows up here in
seconds rather than in a photograph.

### Acceptance criteria

`tools/check_acceptance.py`, on the committed LUTs:

| # | Criterion | Measured |
|---|---|---|
| 3 | Shadow apparent radius | 2.546 r_s vs b_crit 2.598 (+2.0 %, ≈½ px at 240) |
| 4 | Photon ring | 72/72 azimuth bins populated — **continuous, not dotted** |
| 5 | Lensed far side | 1028 disk pixels directly above the shadow |
| 6 | Beaming | L/R gain 1.39× post-tone-map; raw g⁴ ratio 81× at ISCO |
| 7 | Differential rotation | Ω(ISCO)/Ω(r_out) = 9.00 (Kepler: 9.02) |
| 8 | Banding | residual 0.30 LSB dithered vs 0.82 un-dithered |
| 11 | Feed event | peak +90 ramp steps over 7424 px |
| 12 | Sensor centroid | worst error 0.04° over 52 lamp angles (limit 3°) |
| 15 | Reference match | bit-identical, above |

Criteria **1** (FPS), **2** (jitter), **9** (tearing / permanent shift),
**10** (touch latency), **13** (self-feed soak) and **14** (heap drift) require
the board.

### Phase 0 measurements — *to be filled in from `-e bench`*

| Measurement | Value |
|---|---|
| PSRAM sequential write | |
| PSRAM random read | |
| Flash `.rodata` random read | |
| Internal SRAM random read | |
| Panel refresh | |
| Render 240×240 | |
| Blit 240→480 | |
| Free internal heap | |
| Max stable pclk (then −20 %) | |

---

## How much detail this board can hold

Two of the three levers are free and one is a wall.

**Free — bake time only, zero runtime cost.** `--detail high` and `--detail max`
raise the per-pixel sub-sampling (3x3 to 5x5 or 6x6), the photon-ring annulus
sub-sampling (7x7 to 13x13 or 15x15), the starfield (4200 to 9000 or 12000) and
the stream stamp count (24 to 48 or 72 bezel angles). The bake goes from ~70 s
to 3-5 minutes; the firmware does not notice, because all of it lands in tables
it was already reading.

**Capped — the turbulence texture cannot exceed 256x256.** The azimuth index the
inner loop adds into is a `uint8`, so there are 256 azimuth entries and no more.
Raising it means widening that index, which costs a byte per pixel of LUT and an
extra operation in the hot loop. Architectural, not an oversight.

**The wall — render resolution.** PLAN_2 sec.3 rule 1 requires the render buffer
in internal SRAM, and the acoustic layer needs a second one. At 240x240 that is
115 KB of about 190 KB free. At 480x480 it would be 460 KB, which does not
exist, so native-resolution rendering would need a band-based restructure. And
the render pass would do 4x the work: 16.5 ms becomes ~66 ms, against a blit
that stays at ~54 ms because it writes the same 450 KB either way. Roughly
8 fps for 4x the pixels.

That trade is available and it is not obviously wrong for a screensaver, but it
is a restructure rather than a flag, so it is not done here.

The honest summary: this board is **bandwidth-limited, not detail-limited**.
Everything that lives in flash can be made richer for free. Everything that
needs another 450 KB through PSRAM every frame cannot.

## Deviations from PLAN_2, and why

These are deliberate and measured. Each one is a place where the plan's stated
design did not survive contact with the data.

1. **One hit slot, not two** (`--hit-slots`, default 1).
   The plan allocates a second disk-crossing slot for "the far side lensed over
   the top". Measured: slot 1 is set on 696 of 57,600 pixels and in **zero** of
   them is slot 0 empty — and it cannot be, structurally. The baker fills slot 0
   with the crossing *nearest the observer*, so a slot-1 hit implies a slot-0
   hit, and an optically thick disk means slot 0 always occludes slot 1. The
   over-the-top far side is itself a *first* crossing, so slot 0 already carries
   it. Dropping slot 2 saves **173 KB** of flash and a branch in the hot loop.
   Re-enable it with `--hit-slots 2` if you switch to additive compositing for a
   semi-transparent disk, which is the only way it can contribute.

2. **The sky LUT stores colour, not a panorama index.**
   The plan's `bh_sky_t` is a `uint16` index into a star panorama. A `uint16`
   caps the panorama at 65,536 texels — 256×256, i.e. 1.4°/texel, against the
   0.052°/px this frame actually needs. Stars would render as ~13 px blobs.
   Storing the lensed RGB565 colour directly costs the same 2 B/px, removes a
   64 KB table and an indirection, and gives pixel-sharp stars. The starfield is
   splatted through the lensing map in image space, so the photon-ring arcs and
   the magnification come out for free.

3. **Bezel angle ≠ disk azimuth.**
   §7 writes the stream entry alignment as though the bezel angle and the disk
   azimuth were the same quantity. That holds for a face-on disk; at the chosen
   80° inclination the disk projects to a nearly flat ellipse and streams enter
   at visibly the wrong place. `bh_feed.bezel_to_disk_azimuth()` maps a bezel
   angle to the azimuth whose outer edge actually appears there. The lensing
   then does the rest — azimuths near φ = π land at the *top* of the frame,
   because the far side arcs over the shadow, which is exactly where a lamp at
   the top bezel should feed.

4. **Sub-pixel coverage is folded into `gain`.**
   The plan asks for photon-ring supersampling to stop the ring rendering
   dotted, but a LUT stores geometry, so sub-samples cannot simply be averaged.
   Instead the baker keeps a representative (r, φ) from the dominant radius
   cluster and multiplies `gain` by the covered fraction. Because gain is a
   scalar this is *exact* area averaging for brightness. Result: 72/72 azimuth
   bins of the ring populated. The cost is that a sub-pixel-wide ring is
   correctly *dimmer* than the disk (0.55×) rather than brighter — at 240×240
   the photon ring is below the resolution limit. If you want it to read as a
   bright rim, the options in order of cost are: render at 320×320, or add the
   Phase-7 bloom.

5. **The bezel glow is ramp-coloured, not tinted.**
   The reference tints the entry glow (0.72, 0.84, 1.00). The firmware's
   single-ramp design couples colour to intensity, so on-device the glow is warm
   rather than cool. `preview.py` models the firmware, so preview and panel still
   agree; only the desktop reference differs. A second 512 B tint ramp would fix
   it if it matters.

6. **`BH_MIRROR_X` is not implemented, and cannot be as specified.**
   The plan proposes halving the LUT by mirroring columns with φ negated. The
   *geometry* is mirror-symmetric, but `gain` is not: mirroring reverses the
   handedness of the orbital velocity, so the beaming asymmetry flips. Neither
   is the starfield. At 463 KB against a 16 MB flash the saving was not worth a
   per-pixel `g` recomputation.

7. **The backlight is not driven at all, and the fade is software-only.**
   The plan has the Phase 5 fade ramp both the AXP2101 backlight rail and a
   software gain. On the 4B the backlight is GPIO4 behind an AP3032 that is
   enabled by its own pull, and *driving that pin has been observed to leave the
   screen dark* — Waveshare's own working example never touches it, and the PMU
   needs no rail sequencing on this board either. So `bh_display_set_backlight()`
   is a no-op unless you set `BL_ALLOW_DRIVE`, and the fade runs entirely on the
   LUT gain. No real loss: the plan itself notes the hole materialising out of
   black looks better than dimming the panel.

8. **The sensor ring cannot use the mux wiring §6 specifies.**
   §6 drives a 16-channel mux's four select lines plus two enables from "spare
   TCA9554 bits". There is exactly **one** spare expander bit (EXIO4) — the
   other seven are the ST7701's CS/SDA/SCL, the LCD reset, the GT911's reset and
   INT, and the speaker amp — and the only free GPIOs on the whole board are
   IO19, IO20 and IO0. Three digital lines total. The default wiring is
   therefore three CD74HC4051 8:1 muxes sharing S0..S2, each feeding one ADS1115
   single-ended input (24 channels, 20 used). §6's own alternative — two
   ADS7128 12-channel I²C ADCs, no select lines at all — also fits and is
   documented in `board_config.h`.

9. **The disk turns 3x faster, with 3x finer azimuthal turbulence.**
   PLAN_2 §5 specifies turbulence grids that are coarse in φ ("streaky"), and
   the runtime rotation was originally set to a 9 s ISCO orbit. Both choices
   optimise a *still frame* and fight the animation: gas rotates along φ, so an
   azimuthally coherent pattern slides along itself and the motion nearly
   cancels. Measured over a 250 ms window (~8 frames), only **3.1%** of disk
   pixels changed by more than 8 ramp steps — the panel read as a static image.

   Scaling the turbulence φ cell counts by 3 and shortening the ISCO orbit to
   3 s gives **36.4%** over the same window — a 12× improvement in perceived
   motion, with the radial fineness that makes it look like streaky gas intact.
   Both are bake parameters (`--turb-phi-scale`, `--isco-period`); pass
   `--turb-phi-scale 1 --isco-period 9000` for the plan verbatim.

   Neither is a physics change. The orbital period of a real black hole's ISCO
   is milliseconds for a stellar-mass one and days for M87*; any on-screen rate
   is an aesthetic choice, which §5 already concedes for `T_PEAK`.

10. **The ES8311 init sequence is not vendor-verified.**
    `board_config.h` carries a standard ADC-path init for the part, not one
    transcribed from the Waveshare demo — the same status the ST7701 table had
    before your working-build document arrived. `bh_audio_init()` fails soft: if
    nothing ACKs at 0x18 it logs and reports silence, so the acoustic layer
    simply stays dark rather than being driven by an uninitialised ADC. Build
    `-e demo-sound` to exercise the visual from a synthetic clap with no codec
    at all.

Bugs found and fixed during validation, kept here because they are the kind that
survive review: the shading ramp was built over `max(g·Tn)` while the index
encodes `g·Tn·turb`, rendering the whole disk 1.45× too dim; the turbulence
field was normalised by its own sampled min/max, so the baker and the preview
would have produced *different* textures; the trajectory stamps stored azimuths
relative to the entry angle while the firmware read them as absolute; and the
blit applied a *centred* dither before a *truncating* pack, biasing every
channel down by half an LSB.

---

## Layout

```
platformio.ini            build config; env:bench is the Phase 0 harness
assets/*.bin              baked LUTs (committed)
src/
  board_config.h          >>> pins, timings, ST7701 init -- FILL THIS IN <<<
  bh_config.h             every tunable
  bh_meta.h               GENERATED by generate_lut.py
  bh_render.{h,cpp}       the per-pixel inner loop, dual-core split
  bh_blit.{h,cpp}         2x upscale + Bayer dither into PSRAM
  bh_display.{h,cpp}      ST7701 bring-up, esp_lcd RGB panel, colour gate
  bh_touch.{h,cpp}        GT911
  bh_audio.{h,cpp}        microphone -> acoustic layer level and onsets
  bh_feed.{h,cpp}         stream overlay and bezel glow
  bh_sensor_ring.{h,cpp}  20-zone ring, calibration, reconstruction
  bh_hud.{h,cpp}          FPS / frame time / heap
  screensaver.{h,cpp}     idle state machine; the 4-function integration surface
  main.cpp
tools/
  bh_physics.py           the reference implementation: integrator + shading
  bh_feed.py              the feed model, shared by preview and baker
  blackhole_preview.py    desktop raytracer (the approved look)
  generate_lut.py         the baker
  preview.py              renders from the exact binaries -- models the firmware
  compare_host.py         firmware C vs preview, bit for bit
  check_acceptance.py     the offline acceptance criteria
  test_physics.py         integrator vs closed-form Schwarzschild
  bin2header.py           assets/*.bin -> src/bh_assets_data.cpp
test/
  bench/                  Phase 0 measurement harness
  host_render/            runs the firmware inner loop on a workstation
```

## Integration

```c
screensaver_init();                    // once, after the display is up
screensaver_tick(millis());            // every loop
screensaver_notify_activity();         // on real user input
screensaver_is_active();               // to suppress your own UI
screensaver_consumed_touch();          // swallow the dismissing touch
```

Light is never an activity signal. Only touch exits the screensaver; light feeds
the hole, and the ambient channel drives the backlight level.

## Calibration

Both are mandatory and both persist in NVS:

- `bh_ring_calibrate_uniform()` — the assembled ring under a genuinely uniform
  source (a white box or diffuser, **not** a desk lamp). GL5528 unit spread is
  2:1; without this, zone detection is meaningless, and a gradient during
  calibration bakes a phantom directional bias in permanently.
- `bh_ring_calibrate_selffeed()` — dark room; ramps the backlight rail and
  records dV/dL per channel.
