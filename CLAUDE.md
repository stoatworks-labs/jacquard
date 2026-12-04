# jacquard

The picture woven on a jacquard loom, as an FFGL **effect** for Resolume Arena/Avenue.
C++/GLSL, CMake MODULE → universal `.bundle` (macOS) + Windows `.dll`. MIT.
v0.1.1, released 2026-09-25 (tranche five; v0.1.0 the same day) at github.com/stoatworks-labs/jacquard;
v0.1.2 next (one weave an instant, the host's GL state given back, no shell at load, six
Arena presets). In Resolume on macOS only driven through REST (Arena 7.29: loads, presets
listed, recalled and drawn as stills); v0.1.1 gated in Arena on Windows (see AGENTS.md);
v0.1.2 on Windows: Arena 7.27.1 on win-lab (Mesa llvmpipe) loaded it with every control as declared and listed and recalled all 6 presets exactly; the gate passed 9 checks and failed none.

Read `AGENTS.md` before changing the encoder, the loom, the structures or the render pass.

## Commands (CMake)
- Configure: `cmake -B build -DCMAKE_BUILD_TYPE=Release`
- Fast dev build: add `-DCMAKE_OSX_ARCHITECTURES=arm64`
- Universal (what ships): `cmake -B build-universal -DCMAKE_BUILD_TYPE=Release`
- Build: `cmake --build build --parallel`
- Install into Arena: `cmake --install build` — **not run from a session**, it writes
  into `~/Documents/Resolume Arena/Extra Effects`
- Render a frame offline: `./build/jqtest --out /tmp/f.png --size 1920x1080`
  (`--source card|noise|grey|halves|figures|disc|footage`, `--frames N`; prints the shuttles
  it used; `footage` is a new random picture every frame, busy enough to show a per-draw
  fault that the slowly moving card hides)
- As Resolume draws, in any mode: `--repeat N` draws every frame N times at one host time;
  `--host-ms` sends the host time in milliseconds (default seconds)
- Set anything by name: `--set "Ends=240" --set "Structure=2" --set "Warp Colour=0.9"`
  (0..1 for sliders, the real integer for integers, the element index for options:
  Palette 0 Clip, 1 Heritage Dyes, 2 Mono, 3 Bright; Structure 0 Auto by Tone, 1 Plain,
  2 Twill, 3 Satin; Picks 0 is Auto)
- List parameters, kinds, defaults and ranges: `./build/jqtest --list`
- The exact GLSL the plugin compiles: `./build/jqtest --dump-shaders DIR`
- Per-pick shuttle choices on a render: `JQTEST_DEBUG=1 ./build/jqtest --out /dev/null`
- Footage through the real plugin — **`--pipe`**, raw RGBA frames in, raw RGBA frames
  out, with `--size WxH` and an optional `--script` of `frame Parameter Name value` cues;
  sliders ramp between cues, options, booleans, integers and events STEP; a cue naming no
  parameter is refused with exit 2, a partial frame at the end of stdin ends the stream
  cleanly, a failed render (`--fail-render-at N`) or a closed stdout exits 1 (SIGPIPE is
  ignored, so `| head -c 1` gives 1, not 141):
  `ffmpeg … -f rawvideo -pix_fmt rgba - | ./build/jqtest --pipe --size 1920x1080 [--script cues.txt] | ffmpeg …`

## Verify
- Everything: `tools/verify.sh` (fresh universal build + glslc + a reserved-word grep +
  the demo's shaders + names + optimal + 11 checks at 320x180 AND 1280x720 + the same 11 on
  the software renderer + the --pipe contract + construct (twice) + repeat + two sweeps +
  bench once and three draws an instant + the bundle, its version against CMakeLists.txt +
  oxbow + the Arena presets)
- A repeat draw of an instant weaves nothing and draws what one draw would:
  `./build/jqtest --readback` (16 frames of footage x 3 draws in ms and in seconds: 16
  weaves, every draw byte-identical to drawn once; a moved Zoom or a same-grid thumbnail
  weaves nothing, a moved Max Float or another grid weaves; a stopped clock weaves again
  after `kMaxRepeats` 8; a clock going back or no clock weaves every draw)
- The host's GL state comes back, and none of it reaches the passes:
  `./build/jqtest --glstate` (four dirtied passes, a pixel unpack buffer bound among them,
  around every draw, then InitGL and DeInitGL; the picture against a clean context's)
- A constructor takes microseconds and makes no folder: `./build/jqtest --construct`
  (needs `JACQUARD_LOG_DIR` naming a folder that does not exist yet; unset, `main()` makes
  one with a quote in its name. It must be the process's first `Jacquard`, so `main()` runs
  it first)
- verify.sh's repeat step: 12 frames of `--source footage` at 320x180 drawn `--repeat 3`,
  and `--repeat 3 --host-ms`, are byte-identical PNGs to `--repeat 1`; frame 11 must differ
  from 12
- Every woven pick equals an exhaustive search, exactly (no GL): `./build/jqtest --optimal`
- No float past Max Float, on the grid and read from the picture: `./build/jqtest --floats`
- Each structure's weft ratio on a flat field, exactly: `./build/jqtest --coverage`
- The twill's diagonal at atan( pick height / end width ): `./build/jqtest --twill`
- One weft colour a pick, a shuttle's: `./build/jqtest --shuttle`
- From a distance, nearer the picture than any single colour: `./build/jqtest --distance`
- The shuttles and the loom's memory survive a resize: `./build/jqtest --resize`
- Over a black ground the ties scatter, read from the picture: `./build/jqtest --ties`
  (`--source figures|disc` renders its grounds; `--perturb 256` is v0.1.0's loom exactly)
- The checks can fail: `./build/jqtest --negative` (ten); one perturbation verbosely:
  `./build/jqtest --perturb BITS --floats` (bits in `Weave.h`; 512 is
  `kPerturbWeavePerDraw`, every draw weaving as in v0.1.1). `--glstate` and `--construct`
  have no bit; they were shown failing on v0.1.1's code
- Names ≤ 16 characters and unique: `./build/jqtest --names`
- Every check takes `--size WxH`; `JQTEST_RENDERER=software` asks for Apple's software
  renderer. CI (`.github/workflows/ci.yml`) runs `--optimal`, `--names`, `--floats` to
  `--ties` and `--negative` at 320x180, and the sweep; it does NOT run `--readback`,
  `--glstate`, `--construct` or the repeat step (its `--negative` includes the new control).
  Run verify.sh
- No dead controls: `python3 tools/sweep.py` (`--size WxH`, `--jobs N`)
- Render cost: `./build/jqtest --bench` (defaults and the largest grid; best of three), and
  `--bench --repeat 3` as Resolume draws (CPU summed over every draw; the repeats weave
  nothing)
- What a host sees: `~/Projects/resolume/oxbow/build/oxbow probe build-universal/Jacquard.bundle`
- The version: verify.sh's plist step reads it from `CMakeLists.txt`'s `VERSION` (no longer a
  hard-coded 0.1.1) and checks the plist and `StoatworksAbout.h`'s `versionFallback` against
  it. Bumping the version is those two files, not verify.sh
- The Arena presets are current: verify.sh's "Arena presets" step runs the kit's
  `arena_presets.py build . --check` (kit path overridable with `ARENA_PRESETS_KIT`;
  skipped loudly without the backend checkout)

## Arena presets
- SW Jacquard (`presets/arena/Video Effects/SW Jacquard/`) has six, all Arena-only (there
  is no Preset control): Coarse Cloth, Heritage Dyes, Steep Twill, Satin Sheen, Two
  Shuttles, Tightly Tied. Ledger `JQ01` (`arena_presets_embed(jacquard_core … JQ01)`).
- **`presets/arena.json` is hand-written.** Edit it, then
  `python3 ~/Projects/infrastructure/stoatworks-backend/resolume-presets/arena_presets.py build <worktree>`
  for `presets/arena/**.xml`, compiled in by `cmake/ArenaPresets.cmake`. Commit both: the
  build only embeds the XML. Values as Arena holds them (`presets/arena-schema.json`):
  integers real, Thread Aspect a 0..1 slider (1.0 is 2), choices by option NAME.
- `keep`: Picks, Zoom, Mix, Opacity. Thread Aspect does nothing while Picks is above 0.
  The About block is never carried.
- `presets/arena-schema.json` is `arena_presets.py harvest <worktree>` against a running
  Arena; redo it when a control changes. `check` and `shots` need Arena restarted on the
  new build.
- `source/ArenaPresets.{h,cpp}` and `cmake/ArenaPresets.cmake` are vendored by the kit's
  `sync.sh`; edit the master. The constructor calls `installBundled`, which writes only
  inside Arena/Avenue, once per process, and never deletes: keep preset names stable once
  shipped.

## Notes
- **The encoder runs on the CPU**, from a read-back of one linear mean per crossing
  (at most 320 x 320). The row programme is integer arithmetic and the harness proves it
  against an exhaustive search on every pick of 120 small woven cloths; that is not a
  shader. Cost: about 1.4 ms a frame at the defaults, about 5 ms at the largest grid, once
  an instant however many times the host draws it.
- **A stateful CPU effect must guard by host time.** Resolume draws every instant 2-3 times
  (preview, output, thumbnails) at one SetTime. `Jacquard::repeatDraw`: a step under
  `kRepeatSeconds` (0.0005, raw units: a repeat is exactly 0 in s or ms), and not back, is
  a repeat for up to `kMaxRepeats` (8) in a row; more is a stopped clock. A repeat draws the
  last weave's lift texture unless the `WeaveKey` moved (grid, Max Float, Shuttles, Palette,
  Structure, Warp Colour, test hooks); Thread Shading, Zoom and Mix never weave. No SetTime
  at all: every draw weaves. Before v0.1.2 every draw wove and both memories stepped per
  call, so preview and output were different cloth.
- **Only busy footage shows a per-draw fault.** The test card moves slowly and the loom's
  memory settles, so a second weave of the instant looks like the first. Test repeats with
  `--source footage`.
- **`HostGLState` (`GLState.h`)** wraps InitGL, ProcessOpenGL and DeInitGL: the host's
  state saved on entry and restored on every return (viewport, clear colour, blend/depth/
  scissor/cull, program, VAO, array buffer, pack/unpack buffers, alignments and row lengths,
  draw and read framebuffers, active unit, units 0-1), and blend, depth, scissor and cull
  off, no pixel buffer bound, for the passes. **A host's bound unpack buffer turns the
  allocation's null pointer into an offset**: ProcessOpenGL failed every frame. `--glstate`
  dirties all of it first.
- **Never call `diag::init` from the constructor** (it makes the folder and writes a line):
  InitGL calls it, and the folder is made with mkdir(2), never a shell (`mkdir -p` through
  `std::system` took 3-5 ms and broke on a quote in the path). The one exception is the
  preset installer inside Arena/Avenue, whose logger calls `diag::init` itself.
- **Picks are woven top to bottom**, as a loom weaves them. The column constraint enters
  each pick as forbidden crossings; the complement of the pick above always satisfies
  them, so no pick is ever infeasible.
- **Costs are measured on the sRGB encoding**, and the error carried down the cloth is
  carried on the encoding too, clamped to the range the threads span. Linear light made
  every pick black; a clamped target made every pick grey (AGENTS.md, traps).
- **A tie off the satin lattice pays for its speck twice** (kOffLattice, v0.1.1). Without it
  the carry, which varies from end to end even over flat black, placed each bright pick's
  ties in the same ends and they lined up into vertical dashes (AGENTS.md, traps). The
  lattice step is a satin counter (ties farthest apart), not the first coprime step.
- **The loom remembers its last frame** (lifts, shuttles, structures) as small integer
  costs in each pick's table, so a still clip holds still. It forgets when the grid, the
  shuttle count or the structure mode changes.
- **Thread Shading fades out below about 4 pixels a crossing** (fully off at 2), by
  design: the sweep runs it at 40 ends.
- **Output alpha is 1** where the cloth is; Mix blends the whole RGBA with the source.
- **`Perturb` bits and the forced structure are test hooks**, always at rest in the plugin.
- **Parameter names must be unique** — `--set` and the sweep find them by name.
- `SetParamInfo` clamps a STANDARD default into 0..1 before `SetParamRange` can widen
  it, so Ends, Picks, Max Float and Shuttles are `FF_TYPE_INTEGER`. Options are mapped
  by index in `Controls.cpp`; an option's range reads back 0..1.
- Override `SetTextParameter` to return FF_SUCCESS for the About block, or no host can
  instantiate the plugin at all.
- `jacquard_core` is an OBJECT library, not STATIC — the plugin registers itself from a
  file-scope constructor nothing references by name.
- `FFGLScopedFBOBinding.h` is not in the umbrella header; include `<ffglex/FFGLScopedFBOBinding.h>`.
- Never name anything `far` or `near` (windef.h macros on MSVC) or use GLSL 4.10's
  reserved words (`packed` included); no `M_PI`.
- macOS build must be universal. Verify with `lipo`, never the build log.
- FFGL id is `JQ01`, display name `SW Jacquard`.

## Not done yet
- **In Resolume on macOS, only driven through REST**: v0.1.2 loaded in Arena 7.29, all six
  presets listed and recalled exactly (`arena_presets.py check`) and drawn as stills
  (`shots`), never checked moving; the v0.1.2 fixes are proven by the harness, not in
  Arena. Otherwise only `oxbow` has loaded it on macOS. On Windows v0.1.1 passes the
  fleet's Arena gate on llvmpipe (see AGENTS.md); v0.1.2 on Windows: Arena 7.27.1 on win-lab (Mesa llvmpipe) loaded it with every control as declared and listed and recalled all 6 presets exactly; the gate passed 9 checks and failed none.
- `StoatworksAbout.h`, `ATTRIBUTIONS.md` and `.github/ISSUE_TEMPLATE/` are GENERATED by the
  backend's sync scripts; the user guide is `docs/USER-GUIDE.md` (the PDF is generated).
- No OpenFX port, no Preset control (the six presets are Arena-only).
- The read-back is synchronous; asynchronous would put the weave a frame behind (an open
  question in AGENTS.md).
- No brocade or lampas mode (a second weft a pick).

## Browser demo

`demo/` is the page at **jacquard-demo.stoatworks-labs.com**, deployed from
`wrangler.toml` (a Worker route over a proxied `AAAA 100::` DNS record, not a
custom domain) with `cf-run npx wrangler deploy` or by any push to main — no build
step; what is committed is what is served. `demo/vendor/` is copied in by
`~/Projects/infrastructure/stoatworks-backend/resolume-demo/sync.sh jacquard` and
is not a place to edit.
- **A shader or constant change in the plugin: `python3 demo/tools/sync_shaders.py`**
  (splices Shaders.cpp's bodies into `demo/plugin.js`, and Loom.h's, Controls.h's and
  Palette.h's constants, the swatches and the option names into `demo/loom.js`), then
  `python3 demo/tools/check_shaders.py` (in verify.sh). Never hand-edit the generated blocks.
- **`demo/loom.js` is a hand port** of Controls.cpp, Palette.cpp, Weave.cpp, Encoder.cpp
  and Loom.cpp (every float op in `Math.fround`); change it by hand with the C++. Only a
  reader checks it. `demo/plugin.js` also ports v0.1.2's repeat guard and weave key by
  hand.
- Verify a deploy **by content**:
  `curl -s 'https://jacquard-demo.stoatworks-labs.com/?cb=1' | grep -o '<title>[^<]*'`.

## Diagnostics

`source/Diag.{h,cpp}` — log file only, no crash handler (this runs inside Resolume).
The folder (mkdir(2), never a shell) and the file are made by the first line logged:
InitGL's, or inside Resolume the preset installer's when it has something to report.

    ~/Library/Logs/jacquard/jacquard.YYYY-MM-DD.log        (macOS)
    %LOCALAPPDATA%\jacquard\logs\jacquard.YYYY-MM-DD.log   (Windows)
