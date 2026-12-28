# The collection on macOS: plan

Started 2026-12-20. Native T2K (Frogacuda's reconstruction, `src/t2k_runtime`, with the collection front end: menu,
bindings, save states, TEMPEST 2500) and native T3K build and play on the Mac (PR 1). Next: the launcher (PR 2, the
Mac list = native T2K + T3K), then arcade Tempest (t81: the MAME libretro core built as a .dylib; done, below) and TxK's PS Vita
version (the Vita3K core on Vulkan through MoltenVK; done, below). Not the emulated T2K, the TxK PC beta, Space
Giraffe or T4K. T2K's Enhanced / Remaster, the CRT and the feedback shaders draw on SDL_GPU (Metal on the
Mac): stages 1 and 2 below. Lands upstream as small PRs. The Mac build is
a personal, unsigned `.app`; no signing or notarization.

## Where it stands (probed 2026-12-20 on an M-series Mac, Apple clang, Homebrew SDL 3.4.22)

- `src/t2k_runtime/game` (76 files, ~19k lines) compiles unchanged. The only x86 code, an SSE2 path in
  native_buffers.cpp, is already guarded by `__SSE2__`.
- `tests/t2kn_state` passes against the cartridge image: 3579 steps, 103 s of game time replayed identically, 13.5 s.
- Frogacuda's plain front end (`app/desktop.cpp`, Original graphics through SDL_Renderer) builds and plays the
  attract mode in a window. The only fix needed: `gpu_timer.h` is included only on Windows, so `GPU_TIME` is
  undefined elsewhere.
- The collection front end (`app/collection/main.cpp`, target t2k_native) fails with 20 errors, all non-Windows
  code that has never been compiled: `t2k_vlm` reached only through triangle_gpu.h, the base-class errors in
  collection_window.h that follow from that, and `GPU_TIME`. crash_report.h, watchdog.h, sampler.h and the D3D
  parts of collection_crt.cpp are already `#ifdef _WIN32`.
- SDL is not in git (third_party/SDL is a local clone, 3.4.16); the Mac build needs it fetched the same way.

## Build on the Mac (phase 1, 2026-12-20)

    ln -s "<your cartridge>" "Tempest 2000 (1994).jag"     # (optional: ctest's t2kn_state; *.jag is git-ignored)
    cmake -S . -B build-mac -DCMAKE_BUILD_TYPE=Release     # fetches SDL release-3.4.16 if third_party/SDL is absent
    cmake --build build-mac -j --target t2k_native t2kn_state_test t2kn_pictures_test
    (cd build-mac && ctest)
    build-mac/t2k_native "Tempest 2000 (1994).jag" --userdata=<a test folder>

On APPLE the top-level CMakeLists builds only native T2K (cmake/Tempest2kNative.cmake). Source fixes: gpu_timer.h
and vlm_layer.h included outside Windows too; main.cpp's save-slot time without std::chrono::clock_cast (libc++ has
none) and the hang test without Sleep(INFINITE). desktop_window.h: `enhanced_graphics()` (= a GPU renderer is
there) moved out of `#ifdef _WIN32`; outside Windows it fell back to CartridgeOutput's default (true) and starting a
game threw "Enhanced draw requires a resident GPU page" (found by hand, 2026-12-20).
Results: ctest t2kn_state passes. t2kn_pictures_test, 300 s Original: 18000 pictures, last hash
`17999 299.9739 85440x0 fc80fb8308d62fe0`, identical with -ffp-contract=off (so FMA contraction on arm64 does not
touch the Original picture). To compare with a Windows build of the same commit (owner).
t2k_native plays (Original graphics), exits cleanly with --quit-after.

## Tempest 3000 on the Mac (2026-12-20)

T3K builds and plays (`build-mac/t3k`, disc from `Nuance_067/Tempest 3000.nuz` or the usual places) on SDL's GPU
renderer with Metal. Its 17 fragment shaders get a third form, MSL: `tools/build_shaders.py --msl-only` runs
spirv-cross (`brew install spirv-cross`) on each committed .spv -> src/shaders/<name>.msl + .msl.h (texture, sampler
and buffer indices = the SPIR-V bindings = SDL GPU's slots; entry point main0); each .spirv.h includes its .msl.h on
Apple. gpu_shaders.h: MSL in Code / GPU_SHADER on Apple, Fill() picks it, CreateRenderer asks for "gpu" with MSL.
Other fixes: `0x8010C3DE+row` in TempestHighScores.h (a hex number ending in E glued to + is one token in standard
C++), `__declspec(noinline)` -> `[[gnu::noinline]]` in tests/t3k_cycle_contracts.cpp.
Results: ctest 6/6 (t3k_checkpoint, t3k_controls, t3k_disc_warm with the disc, t3k_fractional_motion,
t3k_cycle_contracts, t2kn_state). `t3k --check --fine-check-limit=600`: 3858 pictures, exit 0; the title effects
and a play picture look right (web fill, glow, sparkles, HUD).

## The launcher on the Mac (2026-12-20, branch njm/macos-launcher, stacked on #46)

`build-mac/tempest`: the same launcher, listing native T2K (NATIVE / TEMPEST 2500; no Jaguar version) and T3K, plus
MORE LLAMASOFT. Same folder layout as the Windows play folder: the games beside it, game files in `game/`, settings
in `userdata/` (for a dev build: link the cartridge, the disc and, for TEMPEST 2500, `VirtualLightMachine.jag` into
`build-mac/game/`; the games look in `game/` and beside themselves). Games start with posix_spawn and are watched with waitpid; the game's window takes the front by
itself, and the launcher raises itself again when it quits.
The Windows code is untouched, fenced with `#ifdef _WIN32`: Steam / Wine / Proton, Space Giraffe, T4K, the TxK PC beta,
the window juggling, the XInput re-scan, the Steam shortcut button, and the menu's T4K / outside-Steam sections.
Shared lines changed only in form: program names as `"t2k_native" EXE`, the T2K version list's length, and
`have_front()` / `take_front()` for the front-window checks. Checked by preprocessing old and new as Windows (empty
stand-in windows.h): the token streams differ only there; t3k_compress.cpp and steam_shortcut.cpp are identical.
t3k_compress.cpp: libsndfile through dlopen on the Mac (beside the launcher, else Homebrew's), so the .iso -> .nuz
offer works there when libsndfile is installed; steam_shortcut.cpp builds (unused: no Steam roots on the Mac).
Checked: `--shot` (the list), `LAUNCHER_DRY_URL=1 --autostart=0/1` (would run t2k_native / t3k --from-launcher), and a
real start of T2K that was then ended (the launcher stayed, back in front).
Next for the launcher: the .app bundle (Tempest Collection.app with all three programs; userdata and game/ moving to
~/Library/Application Support/Tempest Collection/).

## Arcade Tempest on the Mac (2026-12-27, branch njm/macos-t81)

`build-mac/t81`: the same program, on SDL's GPU renderer (Metal) with the shared CRT. The MAME core:
`sh tools/build_mame.sh` clones libretro/mame at the pinned commit when third_party/mame-libretro is missing, applies
third_party/patches/mame-libretro, and builds `tempest_libretro.dylib` for arm64 (Makefile.libretro builds arm64 only
as a "cross" build: CROSS_COMPILE=1 + an arm64 target; ~100 s on an M3 Max); CMake's t81_runtime copies it beside t81.
Patch 0003 makes the llama_mame_* exports portable (they were __declspec only). lr_host.cpp loads cores with dlopen
and turns down GL cores on the Mac (macOS stops at GL 4.1; MAME draws in software). The launcher lists Tempest.
ROMs as on Windows: a MAME 0.289 `tempest.zip` in `game/` (old sets without the PROMs 136002-125..132 are refused).
Checked: headless play to level 3 (--autoplay); windowed with CRT off / CRT+ / CRT++; the settings menu; sound
(--wav: 48 kHz stereo, not silent); the launcher's start (LAUNCHER_DRY_URL=1).

## TxK (PS Vita) on the Mac (2026-12-27, branch njm/macos-txk, stacked on njm/macos-t81)

`build-mac/txk`. The Vita3K core: `sh tools/build_vita3k.sh` clones WizzardSK/vita3k-libretro at the pinned commit
when third_party/vita3k-libretro is missing, applies third_party/patches/vita3k-libretro (all seven as they are),
and builds `build_vita3k/lib/vita3k_libretro.dylib` as the fork's macOS CI does, with Make (~2.5 min on an M3 Max).
macOS has no GL 4.4, so the core draws with Vulkan: `src/lr_vulkan.cpp` (txk only, LR_VULKAN) loads MoltenVK
(`libMoltenVK.dylib` beside txk, else Homebrew's: `brew install molten-vk`), lets the core make its device through
its negotiation interface, and copies each picture back as XRGB8888 inside retro_run (~0.7 ms with the wait, 960x544).
CMake's txk_runtime copies the core and MoltenVK beside txk. Mac defaults and differences:
- `vita3k_memory_mapping = disabled` (txk_settings.txt overrides): the core's double-buffer write-protects guest
  pages, and on the Mac's 16 KB pages every guest write to one faulted into its "keep going" path (thousands a
  minute). The standalone Vita3K runs without mapping there too.
- The core links its own SDL (3.4.16, as ours): the Objective-C runtime warns at start of classes in both. Same code,
  and the core never starts SDL video; harmless so far.
- txk_timing (the Deck's timing lines in txk.log) is not written on the Mac; the launcher has no TxK PC beta there.
Tilt (both platforms): lr_host answers GET_SENSOR_INTERFACE; txk hands over the pad's accelerometer / gyroscope
(menu Controls > Tilt, default off), axes as the standalone Vita3K maps a gamepad's.
Game files as on Windows: the base game folder (e.g. PCSE00397, a NoNpDrm dump from ux0:app, licence included) or the
.pkg in `game/`, and the firmware in `vita_firmware/`. An update-only folder (category gp, from ux0:patch) is refused.
Checked: headless to level 1 (pictures, --wav); played by hand in a window (8BitDo Pro 3, tilt); the launcher's
card and start (LAUNCHER_DRY_URL=1).

## Enhanced / Remaster on SDL_GPU, stage 1 (2026-12-27, branch njm/macos-t2k-gpu, stacked on #47)

`app/sdl_gpu/triangle_sdl_gpu.h` (TriangleSdlGpu): triangle_gpu.h ported method for method onto SDL GPU - pages,
layers, text, erase, faces (MSAA resolved by the render pass), beams, photons, shots, blades, the ground plane, the
scan and the TEMPEST 2500 light synth. Its HLSL is in `app/sdl_gpu/shaders` (copied from triangle_gpu.h's strings,
bindings moved to SDL GPU's spaces); `python3 tools/build_t2k_gpu_shaders.py` (glslang + spirv-cross, both from
Homebrew) writes the .spv, .msl and `shaders.h` (#embed). Work is recorded into one command buffer, submitted before
the window's renderer shows a picture, after each scan and before a read-back.
desktop_window.h (non-Windows): one SDL GPU device; the window's renderer is SDL_CreateGPURenderer on it, and a
finished picture is shown by wrapping its texture (SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_POINTER), no copy.
`T2KN_NO_GPU=1` = the old SDL renderer, Original only. collection_window.h: the CRT feeds (enhanced_crt, light
trails) off on the Mac and polygon AA kept, as there is no CRT here yet.
Stage 1 left out (stage 2 below has them): store_page, the feedback / menu warp compute shaders, the CRT filter.
Checked: Remaster and Enhanced in play, live switches Remaster -> Enhanced -> Original -> Remaster, a state save and
load, the title, a death zoom, TEMPEST 2500 (light synth under the web); pools steady (T2KN_POOL_LOG); ctest 6/6.

## Stage 2: the feedback shaders and the CRT (2026-12-27, branch njm/macos-t2k-crt, stacked on stage 1)

- `app/sdl_gpu/feedback_sdl_gpu.h` (FeedbackSdlGpu): feedback_gpu.h's compute programs (title / Melt-O-Vision history,
  menu warp, logo) as SDL GPU compute passes; results are R32_UINT pictures that TriangleSdlGpu::store_page writes into
  the pages (no read-back). Sources fb_*.comp.hlsl: inputs as sampler slots, then the read-write texture (SDL's Metal
  order, so their SPIR-V is not SDL's Vulkan layout - MSL only).
- `app/sdl_gpu/crt_sdl_gpu.h` (CrtSdlGpu): collection_crt.cpp's passes (CRT+, CRT++ trails, Enhanced's layered CRT++)
  with the same shaders - app/collection/shaders compiled as they are (crt.hlsl's variants by define, EXTRA in
  build_t2k_gpu_shaders.py) plus its inline programs as crt_*.frag.hlsl. Every pipeline is made when the CRT first
  shows (each Metal pipeline costs 0.1-0.5 s the first time). scan_pages makes the CRT's feeds (light, raster, web,
  star pictures), so collection_window.h's materials are the Windows ones again.
- SDL's GPU renderer runs its own texture uploads only when it presents, after our work, so the window's gpu_source
  uploads Original pictures into textures of ours for the CRT (desktop_window.h).
- Diagnostics as on Windows: the crash report (fatal signals + std::terminate, crash_report.h), the hang watchdog
  (thread_suspend + a copy of the main thread's stack, watchdog.h) and the rate line's main-thread CPU %
  (CLOCK_THREAD_CPUTIME_ID). Both write module+offset frames along the frame-pointer chain; read them with
  `atos -o build-mac/t2k_native -l 0x100000000 0x100000000+<offset>`. T2KN_CRASH_TEST=1 / T2KN_HANG_TEST=S test them
  (a hang test window ignores SIGTERM - SDL turns it into a quit event the frozen loop never reads: kill -9).
Checked: Remaster CRT++ / CRT+ / off, Enhanced off / layered CRT++, Original CRT+ / CRT++, switched live in one run
(no picture over 50 ms, T2KN_FRAMETIMES=50); the title and zoom pictures 56/s with 0 read-backs; the menu warp;
Enhanced's title Hi-Res vs Original; TEMPEST 2500 under CRT++; ctest 6/6.

## Phases

### 1. Build on the Mac (PR 1)
- CMake: the top level and Tempest2kNative.cmake build on APPLE. Build only native T2K there (t2kn_game, t2kn_vlm,
  t2k_native, the two tests); keep the `if(WIN32)` blocks as they are. SDL: the same third_party/SDL clone at
  3.4.16, or FetchContent of that tag.
- Fix the `#ifdef` rot so the collection front end compiles: include `gpu_timer.h` (its non-Windows branch is
  empty), include `vlm_layer.h` where the collection window uses it, and fix runlog.cpp's Windows-only parts.
- ctest: t2kn_state, plus t2kn_pictures, comparing its hashes with Windows'. Floating point may differ across
  compilers and architectures (FMA contraction on arm64), so this answers whether Mac pictures match Windows bit
  for bit. If they don't, try `-ffp-contract=off` before anything else.
- Check: the collection t2k_native plays Original graphics from the Mac with `--userdata` pointing at a test folder.

### 2. Playable Mac build, Original graphics (PR 2)
- Userdata in `~/Library/Application Support/Tempest Collection/` when there is no launcher (`SDL_GetPrefPath`);
  `--userdata` still overrides. The cartridge: `--cartridge`, then userdata/game, then a first-run
  `SDL_ShowOpenFileDialog` (the choice remembered; the cartridge is never copied into the repo or bundle).
- Sound: the CoreAudio device through audio_pace (needs #36 or its successor). First check: is the high-end fuzz
  gone without Wine? `SOUND_LOG=1` shows the real clock gap; if it is over ~0.5%, add rate-based drift learning
  (the owner's suggestion on #36) as its own PR.
- Window: `SDL_WINDOW_HIGH_PIXEL_DENSITY` (Retina), full screen, and frame pacing on 120 Hz ProMotion screens,
  like the Deck's 90 Hz work: the display-rate watch lines in the log apply as they are.
- Controls: Cmd+Q / Cmd+W quit, Cmd+F full screen; Mac keyboards have no numpad (keypad bindings needed for the
  Jaguar keypad); MFi / DualSense / Xbox pads through SDL as on Windows.
- Crash and hang reports: done (stage 2 below).

### 3. The .app (done 2026-12-28, branch njm/macos-app; issue #52)
- `tools/package_macos.sh [version]` -> `dist/macos/TempestCollection-<version>-macOS.zip`: "Tempest Collection.app"
  (launcher, t2k_native, t3k, t81, txk, both cores and Homebrew's MoltenVK in Contents/MacOS; art, sounds, icon and
  licences/ in Contents/Resources) plus a README.txt. arm64, macOS 13.3+ (CMAKE_OSX_DEPLOYMENT_TARGET; the Vita3K
  core's floor). Ad-hoc signed (`codesign -s -`), not notarized. Refuses game files, firmware, saves and settings,
  and any program or core linking a library outside macOS. ~1 min with the cores built.
- `src/app_paths.h`: Programs() / Resources() / Data(). In the .app the player's files (game/, userdata/, system/,
  vita_firmware/) live in `~/Library/Application Support/Tempest Collection/` (made on first start), so replacing
  the app keeps them; beside the programs everywhere else, as before. `TEMPEST_DATA=<folder>` moves them (tests).
- `.github/workflows/macos-release.yml`: on `release: published`, runs the script with the tag on macos-15 and
  `gh release upload --clobber` the zip (nothing else in the release changes). The cores are cached (keys: their
  build scripts + patches; the cached files are the dylibs, licence texts and the Vita3K libretro headers txk
  compiles against; Vulkan's headers then come from Homebrew's vulkan-headers).
- Not in the .app: libsndfile (the launcher's T3K .iso -> .nuz compression, Homebrew's dylib pulls in five more):
  T3K reads the .iso as it is.

### 4. Enhanced / Remaster on SDL_GPU (PRs 4+, the bulk of the work)
- What moves: app/triangle_gpu.h (1463 lines, 12 inline HLSL programs: web triangles, glow, photons, shots,
  blades, text pages), feedback_gpu.h (light trails, 3 programs), collection_crt.cpp (CRT+ / CRT++, 6), the CRT
  shaders in app/collection/shaders (crt, glow, psy_trail, psy_mix), vlm_layer.h (the TEMPEST 2500 light synth),
  gpu_timer.h (D3D11 timestamp queries -> SDL_GPU has none: CPU timing only, or drop it on the Mac).
- Model: the renderer implements `tempest2000::TriangleRasterizer` (game/web_picture.h, 28 virtuals), so the game
  side does not change. Write `TriangleSdlGpu` beside `TriangleGpu`, one stage at a time, falling back to the
  Original picture for anything not yet done (the existing "renderer unavailable" path).
- Presentation: today the D3D11 device is shared with SDL_Renderer's (SDL_PROP_TEXTURE_D3D11_TEXTURE_POINTER).
  With SDL_GPU, either SDL_Renderer's "gpu" backend shares its device, or the window drops SDL_Renderer for
  SDL_GPU outright (as t3k_native.cpp does). The menu overlay is drawn with SDL_Renderer today, so this choice
  is made at the start of this phase.
- Shaders: HLSL source kept; compiled offline to SPIR-V (tools/build_shaders.py already does this for T3K) and
  to MSL / metallib (SDL_shadercross or spirv-cross; the tool is added to build_shaders.py), committed as binary +
  `#embed` headers as now. The T3K CRT shaders in src/shaders may be the same programs: check before porting
  Frogacuda's copies.
- Reference pictures: the owner's Windows screenshots of the same save states (`--winshot`-style captures), compared
  by eye and with a tolerance diff; bit-exact matches are not expected across GPUs.
- Order: Enhanced web + beams; then photons / particles / glow (Remaster); then shots, blades, text; then
  feedback trails and CRT+ / CRT++; then the TEMPEST 2500 light synth.
- Later, the owner's choice: Windows on the same SDL_GPU renderer (Direct3D 12 / Vulkan), retiring the D3D11 one
  and the d3dcompiler_47 workaround for Proton.

### 5. Optional
- A GitHub Actions macOS job that builds and runs t2kn_state if a cartridge is available (it is not on CI: the
  build and the skip path only).
- Universal binary.

## Rules that carry over
- No cartridge, BIOS or save data in git or in the .app; the player supplies the .jag (hash-checked as now).
- Scripted runs use a test userdata folder, never a player's.
- Credit Frogacuda for native T2K, as elsewhere.

## Open questions for the owner (with PR 1)
- Accept a macOS target in CMake at all, and an SDL_GPU renderer beside the D3D11 one?
- Where the Mac's userdata lives, and whether the Mac build reads the Windows collection's settings files as they
  are (same formats: settings, bindings, eeprom, states should carry over).
