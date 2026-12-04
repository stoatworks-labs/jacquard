# jacquard

> **AI-assisted project.** This codebase was created with [Claude](https://claude.com/claude-code)
> (Anthropic), directed and reviewed by a human author. The weaving is measured rather than
> asserted: an offline harness drives the real plugin code and reads each claim back, from
> every pick matching an exhaustive search to no float running past Max Float, with ten
> negative controls that prove each check can fail, at two rasters and on a software renderer.
> In Resolume on macOS it's only been driven through Arena's REST API: v0.1.2 loads in Arena
> 7.29, and its six presets are listed, recalled exactly and drawn there as stills on a test
> picture, never watched moving. On macOS it's also loaded by
> [oxbow](https://github.com/stoatworks-labs/oxbow), which is a real FFGL host but isn't
> Resolume. On Windows v0.1.1 went through the gate in Resolume Arena 7.27.1 on software
> rendering; v0.1.2 on Windows: Arena 7.27.1 on win-lab (Mesa llvmpipe) loaded it with every control as declared and listed and recalled all 6 presets exactly; the gate passed 9 checks and failed none. The numbers are under [Status](#status).

Your clip, woven on a jacquard loom, as an FFGL effect for [Resolume](https://resolume.com)
Arena and Avenue. The jacquard loom was reading punched cards long before computers were, so
it seemed only fair to put one on a GPU.

![The test card woven: a sky of blue weft picks over a black warp with scattered ties, a white twill band at the horizon, the ground and the colour patches in orange, pale blue and black picks, and the grey ramp in black and white twills](docs/hero.png)

![The same cloth at eight times: black warp ends and lit white and pale blue weft floats stepping in a twill's diagonal, each float's ends dipping under the crossing thread](docs/close.png)

<sub>Two frames rendered by `jqtest`, the offline harness, rather than captured from Resolume:
the test card at the defaults, then at Zoom 8x.</sub>

<!-- downloads:start -->

## Download

**[v0.1.1](https://github.com/stoatworks-labs/jacquard/releases/tag/v0.1.1)** — prebuilt for macOS and Windows. Pick your platform:

<details>
<summary><b>macOS</b> — Universal (Apple Silicon + Intel)</summary>

| Build | Download | Size |
| --- | --- | --- |
| Universal (Apple Silicon + Intel) · .dmg disk image | [`jacquard-0.1.1-macos-universal.dmg`](https://github.com/stoatworks-labs/jacquard/releases/download/v0.1.1/jacquard-0.1.1-macos-universal.dmg) | 253 KB |
| Universal (Apple Silicon + Intel) · .zip archive | [`jacquard-macos-universal.zip`](https://github.com/stoatworks-labs/jacquard/releases/latest/download/jacquard-macos-universal.zip) | 212 KB |

</details>

<details>
<summary><b>Windows</b> — x64</summary>

| Build | Download | Size |
| --- | --- | --- |
| x64 · .exe installer | [`jacquard-0.1.1-windows-x86_64-setup.exe`](https://github.com/stoatworks-labs/jacquard/releases/download/v0.1.1/jacquard-0.1.1-windows-x86_64-setup.exe) | 236 KB |
| x64 · .zip archive | [`jacquard-windows-x86_64.zip`](https://github.com/stoatworks-labs/jacquard/releases/latest/download/jacquard-windows-x86_64.zip) | 129 KB |

</details>

All builds, checksums and release notes: [github.com/stoatworks-labs/jacquard/releases](https://github.com/stoatworks-labs/jacquard/releases).

macOS builds are signed and notarised and open normally. The Windows builds are unsigned, so SmartScreen warns once.

<!-- downloads:end -->

## Video

[![Jacquard: the clip woven on a jacquard loom, for Resolume](docs/video-thumb.png)](https://www.youtube.com/watch?v=oaUX1lY2bRA)

## The one idea

At every crossing in a woven cloth, one of two threads is on top: the **warp**, running
down, or the **weft**, running across. A jacquard head lifts every warp end on its own, so
you can weave any picture, but three constraints make a woven picture look woven:

1. **Colour comes from threads, not pixels.** There's one warp colour, and each row (a
   *pick*) carries **one weft colour** from the shuttles that are loaded. A pick can't be two
   colours.
2. **Floats must be tied down.** A thread that passes over or under too many crossings in
   a row snags, so no float can run longer than **Max Float**, warp or weft, on either face.
3. **Tone is carried by weave structure.** A satin shows more weft than a twill, and a twill
   more than a plain weave, so a designer assigns structures to tones.

So a jacquard encoder is an optimiser with constraints. This plugin weaves the clip pick by
pick, top to bottom the way a loom does, and chooses each pick's shuttle and lift pattern with
an exactly optimal programme under both float limits. What falls out of that:

- **The twill's diagonal in the midtones**, and a satin's smooth face near the ends of the
  range: tone is posterised into regions of one structure, each phase-aligned to the grid so
  the diagonals run straight.
- **Colour banding along the picks.** A pick is one colour across the whole width, so where
  the picture wants two hues side by side the shuttles alternate from pick to pick and mix at
  a distance. The error each crossing is left with gets carried down to the next pick until
  one pays it off.
- **Ties sprinkled through the solids.** A solid is one unbroken float. The programme ties it
  at least cost, and a tie out of satin order costs its speck twice, so the ties scatter in
  satin order. A pick's ties are always its own shuttle's colour, so a bright pick crossing a
  black ground leaves a scatter of specks. (v0.1.0 lined them up into short vertical dashes,
  which v0.1.1 fixed; see Status.)
- **A picture from across the room and thread up close.** Each crossing is drawn as its top
  thread, a lit cylinder that dips under at the end of every float, with the other thread in
  shadow in the gap. Zoom takes you from the picture to the cloth.

### The honest limit

The loom weaves top to bottom and a pick can't see the picks below it, so each pick is
exactly optimal given the picks above, but the cloth as a whole isn't a two-dimensional
optimum. Two saturated hues side by side weave as an uneven alternation rather than two clean
halves. There's one weft a pick, with no brocade or lampas mode. And the cloth is woven
afresh every frame with a memory of the last one, which holds a still clip still; how steady
it is on footage has been measured by hand, for v0.1.0 and again for v0.1.1, and isn't a
check.

## Controls

| Group | |
| --- | --- |
| **Loom** | Ends (16–320 warp threads across), Picks (0 = Auto, or up to 320), Thread Aspect (a pick's height over an end's width, 0.5–2, with Picks on Auto), Max Float (2–16 crossings). |
| **Threads** | Warp Colour, Shuttles (2–8 weft colours), Palette (Clip — k-means of the clip — Heritage Dyes, Mono, Bright), Structure (Auto by Tone, Plain, Twill, Satin). |
| **Look** | Thread Shading (the lit thread; it fades out below a few pixels a crossing), Zoom (1–8x about the centre), Mix. |

The defaults are 160 ends, square crossings, floats of at most ten, a black warp, six
shuttles dyed from the clip, structure by tone, full shading and the whole cloth in view. I
picked them by weaving Resolume's bundled demo clips through the harness; a black warp keeps
a black ground black.

## Presets in Resolume's preset menu

From v0.1.2, Resolume's own preset menu (the dropdown at the top of the effect's panel) has six
presets for SW Jacquard. Jacquard has no Preset control, so all six are Arena-only. Each sets
Ends, Thread Aspect, Max Float, Shuttles, Palette, Structure, Thread Shading and Warp Colour.
All six shade the threads fully and keep the near-black warp, and all but Steep Twill keep
square crossings:

- **Coarse Cloth**: 48 ends, so thick threads; otherwise the defaults.
- **Heritage Dyes**: the Heritage Dyes palette with all eight shuttles loaded, at 160 ends.
- **Steep Twill**: Structure Twill at 120 ends, with Thread Aspect 2: crossings twice as tall as
  they're wide, so the twill's diagonal climbs at 63.4°.
- **Satin Sheen**: Structure Satin at 200 ends: smooth faces, the tone carried mostly by the
  shuttles.
- **Two Shuttles**: two weft colours from the clip, at 96 ends, so the picture is carried almost
  entirely by structure.
- **Tightly Tied**: Max Float 2, which ties every float within two crossings: a near-checkerboard.

Thread Aspect only does anything with Picks on Auto (0). The presets leave Picks at your setting,
so with Picks above 0 every preset's crossings are the shape your Picks gives them, and Steep
Twill isn't steep.

`presets/arena.json` has the exact names and values; the
[user guide](docs/USER-GUIDE.md) says what each control does.

There's nothing to install: the first time Arena or Avenue loads Jacquard, it writes them into
`Documents/Resolume Arena/Presets/Video Effects/SW Jacquard/` (Avenue's own folders in Avenue)
before Resolume reads that folder. Loaded anywhere but Resolume, it writes nothing. No preset
touches Picks (a fixed count changes the crossing shape with the raster, so it stays yours),
Zoom (that's your framing), Mix or Arena's Opacity. Jacquard only replaces a preset it wrote and
you haven't changed: edit one and yours stays, delete one and it stays gone. Delete the
`SW Jacquard` folder to get them all back, or set `STOATWORKS_ARENA_PRESETS=off` to stop it
writing anything.

## Status

**v0.1.2, and still early days.** v0.1.1 came out on 25 September 2026, the same day as
v0.1.0, and fixed the one defect that filming v0.1.0 turned up: ties over a black ground now
scatter in satin order instead of lining up into short vertical dashes (more below). v0.1.2
adds the presets above, and:

- **It weaves each frame once, however many times Resolume draws it.** Resolume draws each
  instant two or three times (preview, output, thumbnails), and v0.1.1 wove a whole new cloth
  on every draw: on moving footage the preview, the output and the thumbnails showed different
  cloth, and the effect cost three times what it needed. Inside Resolume it now costs about a
  third of what it did (the second render-cost table, below). A repeat draw still weaves
  again if something the weave depends on has moved since: the grid (Ends, Picks, Thread
  Aspect), Max Float, Shuttles, Palette, Structure or Warp Colour. Thread Shading, Zoom and Mix
  only redraw the last weave. With one draw a frame the output is byte-identical to v0.1.1.
- **It gives Resolume's drawing state back as it found it**, and a blend Resolume left on, or a
  pixel-upload buffer it left bound, no longer garbles the cloth or stops it drawing. v0.1.1
  left up to ten pieces of state changed after every draw; under a host's blend every byte of
  the picture was wrong, and under a bound upload buffer every frame failed.
- **Adding it no longer runs a shell command or writes to disk from its constructor.** That
  took 3–5 ms, and a folder path with an apostrophe in it stopped the log being written. It now
  takes microseconds, and the log starts when the plugin first sets up its graphics. Inside
  Resolume the first instance also writes the bundled presets (above).

There's a
[user guide](https://stoatworks-labs.com/software/jacquard/guide/) ([PDF](docs/USER-GUIDE.pdf)),
a [project page](https://stoatworks-labs.com/software/jacquard/) and a
[browser demo](https://jacquard-demo.stoatworks-labs.com/). Everything below was measured on
the machine it was built on.

### Measured offline, on macOS

`tools/verify.sh` passes on this Mac (M4 Max, macOS 26.4) against a fresh universal Release
build, running every picture check at two rasters, 320×180 and 1280×720, and again at
320×180 on Apple's software renderer. From v0.1.2 that includes the checks for how Resolume
draws: each instant two or three times at one host time, sent in milliseconds, with its own
drawing state left on. Here's what it shows, in numbers:

| check | result |
| --- | --- |
| `--optimal` | 960 picks woven from 60 random cloths (4–13 ends, 2–8 shuttles, Max Float 2–6, every structure mode) and a second frame of each that remembers the first, plus 200 arbitrary integer tables: the programme's cost **equals** an exhaustive search over every shuttle and every pattern, exactly, on every one, and every table was feasible; the greedy weaver is worse on 54 of 480 |
| `--floats` | 48 cloths (four modes × card, noise, black, white × Max Float 2, 4, 6), counted on the grid and read back from the picture: **no float over the limit**, 0 infeasible picks |
| `--coverage` | each structure forced over a flat field, read from the picture over 60 × 60 crossings: warp satin 720, 3/1 twill 900, 2/1 1200, plain and 2/2 1800, 1/2 2400, 1/3 2700, weft satin 2880 — **exactly** 1/5, 1/4, 1/3, 1/2, 2/3, 3/4, 4/5; the tied solids **400 of 3,600**, one in nine, the satin minimum (612 in v0.1.0) |
| `--twill` | the autocorrelation's nearest peak at **exactly** one end across per pick down, in pixels: 45° for square crossings, 63.43° at Thread Aspect 2, 26.57° at 0.5 |
| `--shuttle` | on the card and a random picture with four shuttle sets: **0** crossings off the colour the grid says, **0** picks with two weft colours, **0** off the shuttles |
| `--distance` | 8 × 8-crossing blocks against the source, on the encoding: RMS error **0.58×** (shaded) and **0.53×** (flat) that of the best single colour at 1280×720 |
| `--resize` | through a change of raster the shuttles are bit-identical and the loom keeps its memory |
| `--alpha` | over a half-transparent card: alpha 255 everywhere at Mix 1, the source byte for byte at Mix 0, the blend to one step at Mix 0.5 |
| `--ties` | over a black ground crossed by bright picks (two figures and a bar; a disc; Max Float 6 and 10), read from the picture: a bright speck has a speck 1, 2 or 3 picks above it in the same end at most **0.52×** as often as chance (the tolerance is chance itself); v0.1.0's loom, kept as a negative control, **7.9–8.2×** |
| `--readback` | from v0.1.2: 16 frames of busy footage (a new random picture every frame), each drawn three times at one host time, in Resolume's milliseconds and again in seconds: **16** weaves in 48 draws, and **0** draws differ from the frame drawn once (v0.1.1: 48 weaves, and 47 of 48 draws differed, on up to 78.8% of pixels); Zoom moved between two draws of an instant weaves nothing and draws that frame at the new Zoom, while Max Float moved weaves; the instant again at another raster with the same grid (a thumbnail) weaves nothing, another grid weaves; a stopped clock weaves again after 8 repeats, and a clock that goes back or a host that never sends a time weaves every draw |
| `--glstate` | from v0.1.2: a host state that is none of the defaults (blend, depth test, scissor and culling on, its own program, vertex array, array buffer and textures on four units, pixel pack and unpack buffers bound, odd alignments and row lengths, a clear colour, a read framebuffer of its own) comes back unchanged from every draw, from InitGL and from DeInitGL, over four frames that allocate every buffer twice, and **0** bytes of the picture differ from a clean context's. Under v0.1.1 every draw left up to ten items changed, the host's blend changed every byte, a bound unpack buffer failed every frame, and InitGL left the host's vertex array and array buffer unbound |
| `--construct` | from v0.1.2, in its own process, twice: 50 constructions, the first **8–16 µs** (the bound is 1 ms), and none makes the log folder; after InitGL the log is there and says the plugin loaded, through a folder name with a quote in it too (v0.1.1: 3.2–5.0 ms, and under the quoted name no folder and no log) |
| repeat (verify.sh) | from v0.1.2: 12 frames of busy footage, threads shaded, drawn three times each are **byte-identical** to drawn once, in seconds and in milliseconds, and frame 11 differs from 12 so the comparison can see a difference (v0.1.1's differ) |
| `--negative` | ten perturbed models — a greedy weaver, no float limit, heavier twills, twills that do not step, two wefts a pick, the wefts swapped after the weave, a loom that forgets on a resize, a cloth that takes the clip's alpha, v0.1.0's loom (byte-identical to the v0.1.0 binary on footage), and from v0.1.2 a plugin that weaves on every draw as v0.1.1 did — each **fails** its check |
| Arena presets | from v0.1.2: the preset XML compiled in is what `presets/arena.json` says (the preset kit's `build . --check`) |
| mutation | one character of the shipped GLSL (the lift read from the wrong channel) was caught by five checks at both rasters, then reverted; for v0.1.1, one character of the C++ cost (`kOffLattice` 1 → 0) was caught by `--ties` |
| `tools/sweep.py` | all **13** controls measurably change the picture, at 320×180 and 480×270 |
| shaders | all 3 compile through `glslc`, and none uses a GLSL 4.10 reserved word |
| `--pipe` | 2.5 frames in, exactly 2 out; an unknown cue refused (exit 2); a failed render and a closed stdout exit 1, not SIGPIPE; an option steps between cues |
| the bundle | universal (`x86_64 arm64`), exports `plugMain`, ad-hoc signs; `oxbow` reports `SW Jacquard` / `JQ01` / `effect` and renders 120 frames through `plugMain` |

Render cost, best of three runs of 30 frames after a warm-up, `glFinish` both sides, on a
machine shared with other builds:

| grid | 1280×720 | 1920×1080 | 3840×2160 | of which the CPU encoder |
| --- | --- | --- | --- | --- |
| defaults, 160 × 90 crossings | 1.8 ms | 2.0 ms | 2.0 ms | 1.3 ms |
| largest, 320 × 180 crossings | 5.5 ms | 5.7 ms | 6.7 ms | 4.7 ms |

(v0.1.1's `verify.sh`, 2026-09-25, one draw a frame; v0.1.0's read 2.0–2.1 ms and 5.6–6.9 ms.
v0.1.2's run read 1.8–2.6 ms and 5.6–6.9 ms the same way: with one draw a frame nothing
changed.)

Resolume doesn't draw a frame once, though. Drawn the way it draws, each frame three times at
one host time, the figures per frame with all three draws together:

| grid | 1280×720 | 1920×1080 | 3840×2160 |
| --- | --- | --- | --- |
| defaults, 160 × 90 crossings | 6.1 → **1.8 ms** | 7.1 → **2.1 ms** | 7.8 → **2.5 ms** |
| largest, 320 × 180 crossings | 17.1 → **5.6 ms** | 17.3 → **5.8 ms** | 20.5 → **7.1 ms** |

(v0.1.1 → v0.1.2, measured for v0.1.2 on 2026-11-29.) v0.1.1 wove on every draw, so at the
largest grid it took longer than a 60 fps frame (16.7 ms). v0.1.2 weaves on the first draw of
an instant and draws that weave again for the others, so the CPU encoder's share is one
weave's, 1.4 ms and 4.9 ms.

### In Resolume Arena, on macOS

v0.1.2 in Resolume Arena 7.29: Resolume has only driven it through its REST API. It loads,
and every one of the six presets is listed under SW Jacquard and recalls exactly the values
`presets/arena.json` asks for, read back through the API. Each was drawn there as a still on a
test picture; none was watched moving, so the weave-once fix, and the other fixes above, are
proven by the harness, not in Resolume.

### In Resolume Arena, on Windows

v0.1.2 on Windows: Arena 7.27.1 on win-lab (Mesa llvmpipe) loaded it with every control as declared and listed and recalled all 6 presets exactly; the gate passed 9 checks and failed none.

The v0.1.1 DLL that release.yml built from this source loads in Resolume Arena 7.27.1 on
software rendering (win-lab, Mesa llvmpipe, no GPU) and registers as `SW Jacquard` / `JQ01` /
effect, all 19 host controls match what the plugin declares, it renders, Arena's log stays
clean, and all 14 valued controls move the picture (38 to 68 levels against a noise floor of
0). That's 9 of the fleet Arena gate's 9 checks, in one run on 2026-09-25 (v0.1.0's DLL
passed the same 9, with 35 to 66). The gate's picture is a still, so it says nothing about how
the cloth moves, and software rendering says nothing about a GPU or about speed. MSVC even
compiled it first time.

### v0.1.1: ties over black scatter

Filming v0.1.0 showed that where a bright pick crosses a black ground, the ties sat in the
same ends pick after pick. I measured the cause rather than guessing at it: the error the loom
carries down the cloth varies from end to end even over flat black, and it runs down the
ends, so a bright tie cost least in the same few ends every pick, by five times the lattice's
preference for satin order. v0.1.1 charges a tie out of satin order its speck twice, which
only the picture itself can outweigh, picks the lattice's step the way a weaver picks a satin
counter (ties as far apart as the period allows), and doubles the memory's hold on each
pick's shuttle so busy footage is no less steady. Measured over 120 frames of each of
Resolume's demo clips through `--pipe` at 960×540, v0.1.0 against v0.1.1: on the dancers, a
bright speck over black used to have a speck two picks above it 26% of the time, and now it's
0.1%. The share of pixels changing from frame to frame went from 13.2% to 11.3% there, and
no clip measured changes more than it did in v0.1.0 (the skulls 28.3% → 27.4%, SpaceUniverse
1.5% → 1.5%, a held frame 0% → 0%); the far error moved by −4% to +2%. The new `--ties`
check keeps it that way. The project video shows v0.1.0.

### What filming the release video found

The video is rendered through `jqtest --pipe` over Resolume's demo clips, on v0.1.0. Filming
found three things that are now in the guide, and the second was a defect in the code, fixed in
v0.1.1. **Plain on a grey clip loses the picture entirely**: every crossing is the same plain
weave and a pick is one shuttle, so only each pick's average is left, and a grey clip's rows
all average out the same. **Over a black ground crossed by a bright pick, the ties line up**
into short vertical dashes with dark picks between, not a satin scatter. It's there on a
single frame, so it's the per-pick weave rather than the memory (a scratch build with the
lift hold at 0 made the columns more regular, and doubled the frame-to-frame change). And
**steadiness on moving footage** in v0.1.0, measured through `--pipe` at 960×540 as the share
of pixels changing by more than 8/255 from one frame to the next: a held frame 0.00%; the dancers
(Galactucity) 10.4% in the clip and 13.2% in the cloth; the skulls 76.9% and 28.3%; Metalive
18.6% and 13.6%; SpaceUniverse 1.9% and 1.5%; Cyberspace's thin bright lines 7.5% and 16.9%,
with one frame in ten re-weaving half the picture. Those are from filming; the before-and-after
run for v0.1.1 above is a separate run, so its figures for the clips themselves differ a little.

### Not established

**In Resolume on macOS it's only been driven through Arena's REST API** (above): it loads, and
its presets list, recall and draw as stills. Everything else above was compiled, rendered and
measured offline against the real plugin class, plus an `oxbow` load; the weave-once fix, the
drawing state and the quiet constructor are proven by the harness against what Arena does, not
watched in Arena. The look on footage has been judged by eye, on Resolume's bundled demo clips
through the harness's `--pipe`, and so has "thread up close". Steadiness is measured, but it
isn't a check. There's no Preset control (the six presets are only in Resolume's own menu) and
no OpenFX port.

## Browser demo

[jacquard-demo.stoatworks-labs.com](https://jacquard-demo.stoatworks-labs.com/) runs the
plugin's own cells and render shaders in WebGL2, spliced in from `source/Shaders.cpp` by
`demo/tools/sync_shaders.py` and checked character for character by
`demo/tools/check_shaders.py` from `tools/verify.sh`. Its CPU half (the k-means that dyes the
shuttles, and the loom with its exact row programme) is a hand port to JavaScript
(`demo/loom.js`), and nothing checks a port except a person reading it. I compared it with the
C++ at v0.1.0 and again at v0.1.1: the same cloth on every crossing of 41 frames of fixed
means (black grounds included since v0.1.1), and against `jqtest --pipe` on the page's own
input frames, the same picture to within one 8-bit level, with most frames matching on every
pixel (see AGENTS.md). The same limits apply there as here: each pick is exact given the picks
above it and the cloth is greedy between picks, the float limit is enforced inside each pick,
there's one weft colour a pick, and the output alpha is 1. From v0.1.2 the page, like the
plugin, draws the last weave again when it redraws the same instant, ported by hand. Ends,
Picks, Max Float and Shuttles are dropdowns (the kit has no integer control). It's served
from `demo/` by this repo's own Worker and redeploys on every push to main.

## Build

Needs CMake 3.15+, a C++17 compiler, and the FFGL SDK submodule.

```bash
git clone --recursive https://github.com/stoatworks-labs/jacquard
cd jacquard
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
cmake --install build     # into ~/Documents/Resolume Arena/Extra Effects
```

macOS builds are universal (Apple Silicon + Intel) by default; add
`-DCMAKE_OSX_ARCHITECTURES=arm64` for a faster dev build. Windows needs GLEW via vcpkg.

## Building and testing

The offline harness renders the real plugin class headless:

```bash
./build/jqtest --out /tmp/frame.png --size 1920x1080   # the test card
./build/jqtest --list                                  # every control, kind and default
./build/jqtest --optimal                               # the programme against an exhaustive search
./build/jqtest --floats --coverage --twill             # each claim, measured on the picture
./build/jqtest --shuttle --distance --resize --alpha
./build/jqtest --ties                                  # over black, ties scatter
./build/jqtest --readback --glstate                    # three draws an instant; the host's GL state
./build/jqtest --construct                             # a constructor takes microseconds
./build/jqtest --negative                              # and the checks can fail
./build/jqtest --bench                                 # 720p, 1080p and 4K
./build/jqtest --bench --repeat 3                      # the same, drawn as Resolume draws
python3 tools/sweep.py                                 # no control is silently dead
tools/verify.sh                                        # all of it, on a fresh universal build
```

Every check takes `--size`; run it at 320×180 as well as the raster you care about, and with
`JQTEST_RENDERER=software` for the renderer CI has. CI runs the checks up to `--ties`, and
`--negative`, at 320×180; it doesn't run v0.1.2's `--readback`, `--glstate`, `--construct` or
verify.sh's repeat step, so those only run in `tools/verify.sh`. Any render can be drawn the
way Resolume draws, with `--repeat 3` (each frame three times at one host time) and
`--host-ms` (the time in milliseconds); `--source footage` gives a new random picture every
frame, which is what shows a per-draw fault. Footage goes through the real plugin with
`--pipe`, in the fleet's frame format:

```bash
ffmpeg -i in.mov -f rawvideo -pix_fmt rgba - \
  | ./build/jqtest --pipe --size 1920x1080 --script cues.txt \
  | ffmpeg -f rawvideo -pix_fmt rgba -s 1920x1080 -i - out.mov
```

The presets in Resolume's menu are written by hand in `presets/arena.json`.
`arena_presets.py build .`, from the fleet's preset kit
(stoatworks-backend/resolume-presets), turns that into the XML under `presets/arena/`, which
is committed and compiled into the plugin, and `tools/verify.sh` checks it is current.

[`CLAUDE.md`](CLAUDE.md) has the full command reference, and [`AGENTS.md`](AGENTS.md) the
model and the traps.

<!-- attributions:start -->
This project is built on other people's work — see [ATTRIBUTIONS.md](ATTRIBUTIONS.md).
<!-- attributions:end -->

## Licence

MIT — see [LICENSE](LICENSE).
