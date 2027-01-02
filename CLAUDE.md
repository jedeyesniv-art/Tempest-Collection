# Tempest Collection on PC (started as "Llamasoft on the Jaguar - Tempest 2000")

Owner's project, started 2026-11-08 (same toolchain and spirit as Llamasoft on the ST, C:\LlamatronRecomp). Goal: the
best version of each game - sharp high-res graphics, high frame rates, Xbox-pad stick controls, QoL; all modes
first-class. Since 2026-11-13 a COLLECTION, all six started from one launcher (build\tempest.exe =
TempestCollection.exe): Tempest (1981 arcade, MAME core), Tempest 2000 (Jaguar, Virtual Jaguar core + our native
renderer), Tempest 3000 (Nuon: Frogacuda's native reconstruction + our GPU renderer), Space Giraffe and Tempest 4000
(the player's own PC copies, patched by small helper DLLs), TxK (PS Vita, Vita3K core).

**Details live elsewhere:** NOTES.md = every feature's findings, measurements, test switches and history (moved out
of this file 2026-11-27; search it before re-deriving anything). PLAN.md = the to-do list and plans ("Native T3K:
next", "Collection status and open items", "Ideas from Frogacuda's native T3K"). REMASTER.md = the T2K renderer.

## Rules
- PUBLIC repo: https://github.com/jedeyesniv-art/Tempest-Collection (origin, main; release v1.0.0). PUSH AND RELEASES
  ONLY WHEN THE OWNER ASKS. Commits use the GitHub no-reply email.
- Never in git or a release: game images / ROMs / BIOS / Vita firmware / save states / owner userdata / dist\ / art\
  source pictures. Jeff Minter has blessed work on these games: game-CODE reconstructions (native T3K) may go in the
  repo; game data never. The Nuance core stays built WITHOUT AOT (the AOT modules are translated game code).
  ONE EXCEPTION (owner, 2026-12-04): the RELEASE ships TxK's 2015 PC beta (`TxK VR Demo\`: the free Jan 2015 demo +
  Frogacuda's TxKLauncher, his gift; his repo carries both) - never in git; the release check allows only that folder,
  as installed (demo hash checked, no uninstall.exe / play files). Credit Frogacuda for it; the launcher links his repo.
  AND (owner, 2026-12-29): the Mac .app may carry that demo's 21 music files (the jukebox; never in git; checked against
  tools/jukebox/txkpc_music.sha256). No separate `txkpc-music` release: the Mac job unpacks Frogacuda's installer.
- Credit native T3K to **Frogacuda** (never his real name), linking https://github.com/Frogacuda/OpenMinotaur.
- Sources are in the main repo: vendored cores (third_party/virtualjaguar, NuanceResurrection; changes committed here);
  MAME + Vita3K are fetched git clones with our commits as third_party/patches/<core>/*.patch - re-export after a
  new commit in them (package_collection.ps1 warns). Never split cores into separate fork repos (owner was criticised).
- Scripted runs ALWAYS use --userdata=logs\... (never the owner's saves). THE LAUNCHER HAS NO --userdata: it always uses
  the userdata\ beside itself - from the play folder only --shot / LAUNCHER_DRY_URL=1, never a real game start
  (2026-12-04: one started the PC beta in the owner's userdata; cleaned up). Owner bug reports with a save state: copy it
  into logs\ first and test from the copy.
- OWNER'S PLAY FOLDER: C:\JohnGames\TempestCollection (hooked to Steam, played most). Since 2026-12-12 SYNCED with
  the Deck's copy by Syncthing (.stfolder; conflicts = *.sync-conflict-*): Deck states / logs show up in its userdata -
  read them from there (copy into logs\ first); a refresh reaches the Deck by itself.
  "Refresh / update the play copy" = copy the changed exes / DLLs from build\ (tempest.exe -> TempestCollection.exe)
  with a dated .bak of each replaced file; NEVER touch its userdata; then a quick run from it with --userdata=logs\...
  dist\TempestCollection is only packaging output.
- Defender 2000 moved to C:\LlamatronRecomp (2026-11-22; D2K.md there). Core fixes in virtualjaguar may belong there too.

## Working here (pitfalls that cost time)
- Python edit scripts: write them with the Write tool and run `python -I <file>` (bash heredocs mangle backslashes).
  README.md is not pure UTF-8 (a cp1252 dash): edit it as latin-1 with newline=''.
- From bash give exes forward-slash paths; check file times when a fix "shows no change" (stale screenshots).
- The exes are GUI programs: capture their stdout with PowerShell Start-Process -RedirectStandardOutput (a plain `>`
  gets nothing). Time a single run before starting a batch; put a timeout on every run; give status in long loops, and
  after 2-3 failed guesses build a measurement instead.
- Ask before spawning subagents (token cost). Window-only bugs hide from headless shots (the owner's real screenshots:
  Videos\Captures).

## Layout (details: NOTES.md "Collection, launcher and build")
- src/launcher.cpp (+ launcher_view / launcher_sound / steam_shortcut / t3k_compress): the launcher. Settings in
  userdata\launcher_settings.txt (Back opens its menu).
- src/main.cpp + host.cpp + t2k*.cpp: t2k.exe (libretro host for Virtual Jaguar, remaster renderer, stick hook).
- src/t3k_main.cpp + src/t3k_runtime/ (game/ = T3K's code reconstructed, original addresses in comments;
  native_live_host.h = the frame loop, input, nudge assist) + t3k_native.cpp (GPU renderer) + t3k_menu.cpp: t3k.exe.
- src/t2k_runtime/ (game/ = Frogacuda's native T2K, app/ = its collection front end, docs/): t2k_native.exe, the
  launcher's T2K "NATIVE" variant (NOTES.md "Native T2K: Frogacuda's reconstruction").
- src/lr_host.cpp: libretro host for DLL cores (t81.exe = MAME tempest_libretro.dll, txk.exe = vita3k_libretro.dll).
- src/sg/d3d9_proxy.cpp, src/t4k/xinput_proxy.cpp: the Space Giraffe / Tempest 4000 helpers (32-bit DLLs).
- Shared: src/menu.cpp (every program's settings menu; a game registers its page), pixfont, crt, controls (remapping),
  settings, volume (even loudness), runlog (--from-launcher logs to userdata\logs\<game>.log).
- third_party/: virtualjaguar, NuanceResurrection (vendored), mame-libretro, vita3k-libretro (clones), SDL 3.4.16,
  libsndfile, strawberry (portable Perl + MinGW for the core builds). reference/tempest2k = mwenge's T2K source.
- Game files (never in git): `Tempest 2000 (1994).jag`, Nuance_067\Tempest 3000.nuz (compressed disc; .iso also read),
  tempest.zip (MAME, merged set), game\PCSB00494 (TxK), vita_firmware\.

## Build / test
- After changing a native T2K shader: `python -I tools/t2kn_shaders.py` (they are built into the exe).
- `build.bat` (clang + Ninja in the VS 18 env) -> build\ (tempest.exe, t2k.exe, t3k.exe, t81.exe, txk.exe + tests).
  Cores: tools\build_nuance.bat, tools\build_vita3k.bat, tools/build_mame.sh, tools\build_sg_helper.bat,
  tools\build_t4k_helper.bat, tools\build_txkpc_helper.bat (TxK PC beta menu DLL, 32-bit); shaders: tools/build_shaders.py --spirv-only (HLSL -> src/shaders/<name>.spv + a <name>.spirv.h that #embeds it; SPIR-V needs the DXC release in third_party\dxc; without --spirv-only also <name>.dxil (stripped) + .dxil.h with the SDK's dxc). .gitattributes keeps .dxil / .spv binary.
- `ctest` in build\ (5 T3K tests + t2kn_state; t3k_disc_warm needs the .nuz, skips without). SMOKE TEST before packaging: `python -I tools/smoke_test.py [--only ...] [--dist]` (12 checks incl. t2kn / t2500 play, ~2 min)
  (~1 min; logs/smoke/sheet.png). Its "t3k play" can read 9.8% lit vs its 10% rule on a normal play picture.
- T2K headless: `build\t2k.exe "Tempest 2000 (1994).jag" --headless --frames=N --shot=F:f.bmp --press=F:btn[:len]
  --userdata=logs\ud` (--set=remaster=0 for full pictures). T3K: no headless mode - `t3k.exe --check
  --fine-check-limit=N` plays a scripted game in a small window (~35 s per 600); --menu=all, --winshot=N:f.bmp.
  Launcher: --select=N --press-start --shot=f.bmp, LAUNCHER_DRY_URL=1 (prints what it would start).
  Native T2K: `t2k_native.exe "Tempest 2000 (1994).jag" --userdata=logs\... --quit-after=S` (a window; game seconds),
  T2KN_STATE_TEST=S:save,S:load; ctest t2kn_state (states replay step for step).
- Packaging: tools\package_collection.ps1 [-SkipBuild] -> dist\TempestCollection (the full play folder, never publish);
  -Release -> dist\release + dist\TempestCollection-<date>.zip (no game files; ends with a check that refuses them).

## Where we are (2026-12-11)
- 2027-01-02, UNRELEASED: PRs #59 (jukebox page: d-pad volume, X / filter move the music on, hold START = reset) and #60
  ("Jukebox plays during gameplay": T81, native T2K / T2500, T3K, TxK PC beta; off by default) MERGED, both by memory, with
  our fix: a PC beta save state keeps the music's own volume (it stored the muted 0; a load un-muted it). Tested: smoke
  13/13, ctest 6/6, the switch's sound measured in the launcher (stub game), native T2K, the PC beta; page keys scripted.
  Not tried: a pad on the page, T3K's muting here. Known: a game started WITHOUT the launcher with the switch on has no
  music. Play folder refreshed (launcher, t2k_native, t3k, t81, txkpc helper; .2027-01-02b.bak).
- 2027-01-02, UNRELEASED: the Llamasoft Museum's (C:\therest) fixes since 12-29 brought over: TxK Vita core 0010 - 0014 (CPU
  optimisations really on, web shatter, file locks; core rebuilt), lane clicks with a mouse, warp drift; T4K's better music +
  soundtrack choice; native T2K sensitivity; SG DualSense; PC beta VR on SteamVR's runtime; the Mac's Vulkan copy. NOTES.md
  "Fixes brought over ... second time". Smoke 13/13, ctest 6/6. Play folder refreshed (launcher, txk + core, t2k_native, T4K + SG helpers; .2027-01-02.bak). Not tried: a Mac, a headset, a
  DualSense in SG, by hand.
- 2026-12-31, UNRELEASED: T4K's camera as close as TxK's + following the claw, kept on screen (helper PatchCamera /
  KeepClawC; launcher TEMPEST 4000 > Camera, default Close; RB swaps close / original in play). The game's own code held it back, not us. NOTES.md "T4K's
  camera". Owner to try by hand; play folder refreshed (launcher + T4K helper, .2026-12-31.bak); to be merged into the Museum (xinput_proxy.cpp + the
  launcher's t4k_camera -> "camera = 1").
- Released: **v2.1.0 (2026-12-29)** = the Mac .app + TEMPEST JUKEBOX (PRs below). Play folder = this release (all .bak files
  outside userdata deleted, owner; the files it replaced: logs\play_before_2.1.0). package_collection.ps1 copies art\panels
  by NAME: a new panel's pictures must be added there (the jukebox's were missing from the first package).
  Mac zip = built by memory on their Mac from the tag (contents checked here, not run): the release job never got a
  macOS arm64 runner (GitHub capacity, 4 tries) and was cancelled, so the job itself is STILL UNTRIED. Re-running it
  would replace memory's zip.
- 2026-12-29 (in 2.1.0): PRs #55 (Mac .app + release job; #52 closed), #56 (TEMPEST JUKEBOX) and #58 (TxK PC
  beta's music in it) MERGED, all by memory. Windows: smoke 13/13, ctest 6/6, 68 tracks listed, accented folder + Japanese
  file names OK, autoplay off, native T2K windowed when started alone. The next release needs the Vita3K DLL with patch
  0009 (in build_vita3k + build\; clone's llamasoft-vita has it) and is the Mac job's FIRST real run: watch it. Not
  tried: Y's decryption of an encrypted TxK dump on Windows. Jukebox OWNER-TESTED ("very cool"). Workflow
  files need gh's `workflow` scope (granted); GitHub refused the stacked #56 (false conflict), so it was merged with git.
- Released: **v2.0.12 (2026-12-29)** = T2K's Infinite Superzapper (native + emulated) really is infinite now (szap_avail; NOTES.md).
  PR #57 (T3K Sheepie save cheats, off by default; by memory) merged. Play folder: t2k, t2k_native, t3k refreshed
  (.2026-12-29.bak; the release has the same code). Smoke 13/13, ctest 6/6. PRs #55 (Mac .app) and #56 (Tempest Jukebox) reviewed + built here (since merged, above); changes asked: #55
  app_paths.h u8path (accented folders), #56 a launcher crash on file names outside the code page, autoplay OFF by
  default (owner).
- Released: **v2.0.11 (2026-12-28)** = #50 (TxK Vita's "Trance One" noise: core patch 0008, core rebuilt; NOTES.md) and PRs #53 / #54 /
  #49 / #51 MERGED (macOS: arcade Tempest, TxK Vita, native T2K's graphics; not tried on a Mac here). TxK Vita has Tilt in
  Controls, OFF by default (owner; #54 had it on). Smoke 13/13, ctest 6/6. Play folder not refreshed. #52: yes to a GitHub
  Actions Mac build on each release; the .app PR is to come. MAME patch 0003 changes nothing on Windows: DLL not rebuilt.
- Released: **v2.0.10 (2026-12-28)** = TxK Vita's mouse between levels and at an open web's ends (from the Museum's GitHub
  #5 / #6) + everything merged since 2.0.9 (macOS PRs #46 / #47, T4K's Shift tip). Smoke 13/13, ctest 6/6. Play folder:
  only txk.exe refreshed (the one before: logs\before_txkfix). Not tried with a real mouse / spinner.
- Released: **v2.0.9 (2026-12-26)** = the 12-25 Museum fixes (TxK Deck pace, TxK in a deep folder, TxK PC states,
  native T2K's built-in shaders, T4K Win7-8 start on the Deck + crash log, SG at 60) + T4K's ending + PR #36's sound
  (zip TempestCollection-v2.0.9.zip). Play folder = the release build (6 exes, SG + T4K helpers); all its .bak files deleted (owner).
  Not tried on a Deck by the owner: this build's TxK pace, T4K's start of the Win7-8 build.
- 2026-12-27 (in 2.0.10): PRs #46 / #47 (macOS: native T2K + T3K, launcher; MACOS.md) MERGED, both review changes done.
  Windows build of the merge: smoke 13/13, ctest 6/6, picture hash = the Mac's. build\ = this code; play folder not
  refreshed. After a T3K shader change here the committed .msl lag until --msl-only is run where spirv-cross is.
  Next from the contributor: a Mac .app reading the Windows settings / saves; maybe an SDL_GPU native T2K renderer.
- 2026-12-26 (in 2.0.10): a player missed T4K's Configure Keyboard (in the start-up window our helper
  answers; HOLD SHIFT at start shows it) - now on the launcher's T4K info card, README.md, the release README.txt
  (df383d2). Play folder: launcher + README.txt refreshed (.2026-12-26.bak). Shift OWNER-VERIFIED.
- 2026-12-26: T4K's ENDING CAN BE LEFT (from the Museum:
  after level 100 A on the "press Start" page, or the pad's Start, goes to the title; NOTES.md "T4K's ending could not
  be left"; tested on a copy with Steam kept out, not with a real level-100 finish). PR #36 (sound) MERGED. PRs #46 /
  #47 (macOS: native T2K + T3K, launcher; by memory): built + tested here on Windows (smoke 13/13, picture hash = the
  Mac's), review posted on #46 - two changes asked (build_shaders.py must not need spirv-cross, *.msl -text); owner
  agrees to a macOS target. #47's launcher OWNER-TESTED (return from a Steam game good). (Merged 2026-12-27.)
- 2026-12-25, UNRELEASED: the Llamasoft Museum's fixes to these programs brought over (TxK's pace on the Deck, native
  T2K's built-in shaders, T4K / SG helpers, TxK PC states: NOTES.md "Fixes brought over from the Llamasoft Museum").
  Play folder refreshed
  (txk, t2k_native, the SG / T4K / TxK PC helpers; .2026-12-25.bak); owner to try on the Deck.
- Released: **v2.0.8 (2026-12-16)** (native T2K Deck performance, issue #44: late pictures skipped, HUD page settles,
  bonus draws batched, own picture scanned only when shown, RAM copies by changed blocks, preview exports once a step,
  settings::NumOften; zip TempestCollection-v2.0.8.zip). Play folder: t2k_native = the release build (other exes = 2.0.7).
  Before it **v2.0.7 (2026-12-15)** (native T2K CHEATS as the Jaguar's + "Bonus round played": level's own / rings /
  tunnel / psychedelic - rounds by level 1-16 / 17-32 / 33-48 (yak.s bonies), for issue #44 (OLED Deck player: game +
  sound slow in the tunnel at 90 Hz, fine with a 60 cap = pictures over 11.1 ms, the 2.0.3 schedule slows the game;
  his log + settings + T2KN_GPU_TIMES asked for). Round 3 via the cheat = rings on black: not compared with a Jaguar
  picture yet. PR #36 (sound) updated to 2431a81: built + tested here (branch test-pr36, logs\pr36), reply posted;
  test zip attached by the owner 2026-12-15; waiting on the Mac test). Play folder = v2.0.7 (6 exes, .exe.2026-12-15.bak). Before it **v2.0.6 (2026-12-13)** (TxK PC beta VR: our menu in the headset on Back + the gameplay fixes in VR). Before it **v2.0.5 (2026-12-13)** (launcher INFO card on X per game / version = issue #30, no manuals (owner); players + controls icon row = #14; native T2K bonus-round stick = Jaguar acceleration = #41; #25 soundtrack player parked in PLAN.md). Before it **v2.0.4 (2026-12-13)** (TEMPEST 2500 Graphics Remaster / Original, spinner claw facing in T4K / TxK PC / Vita, T4K no lag with fire held on a key, CrossOver update in place + TxK PC beta DXMT launcher = PR #35 by memory; PR #36 (sound: own-format device, drift) reviewed, changes asked). Before it **v2.0.3 (2026-12-13)** (native T2K Deck erase / schedule fix + level select kept / fast / wrap, T3K infinite lives + game-over score, T4K mouse queue fix). Before it **v2.0.2 (2026-12-12)** (native T2K: Remaster particle / line trim, no stuck lower frame rate, bonus HUD flicker, rate log). Before it **v2.0.1 (2026-12-12)** (TxK PC beta web / enemy deaths / unlock cheats, native T2K zoom skip + hang watchdog). Before it **v2.0.0 (2026-12-12)** (native T2K default, TEMPEST 2500 "or Space Horse", spinner / mouse everywhere;
  README "2.0 highlights"; YouTube thumbnail art\youtube\ via tools/youtube_thumbnail.py). Before it v1.7.3 (2026-12-07).
  Was NEXT then: 2.0. Unreleased since then: native T2K (Frogacuda's port, his v3 + our
  fixes; now the launcher's DEFAULT T2K, Remaster graphics by default - t2k_version / t2k_enhanced defaults, players who
  chose keep theirs), TEMPEST 2500 (native T2K + native VLM-1; needs game\VirtualLightMachine.jag, player-supplied from
  github.com/mwenge/vlm/releases, never shipped - launcher help, README and the release texts say so), T4K spinner /
  mouse (helper + launcher TEMPEST 4000 settings), T3K spinner direction. Owner: publishing native T2K is agreed (worked
  on with Frogacuda, release discussed); credit "Frogacuda and jedeyesniv".
- Owner 2026-12-11: native T2K's reported bugs (top band, bonus clouds cut at the sides, 0.25 s hitch) are all FIXED;
  TEMPEST 2500 vetoes 9-5 / 9-6 confirmed. Launcher fix: a variant's setup help (TEMPEST 2500) was wiped by the general
  game-files check; the status line is hidden while help shows.
- Not tried by hand yet: T4K with a real spinner / the Deck trackpad; native T2K mouse in bonus rounds, Direct analog
  bonus, psychedelic bonus preview; TEMPEST 2500's cost on the Deck.
- Waiting on players: the Flip 2 player (Vulkan); TEMPEST_GPU=vulkan on the Deck; SG / T4K copies outside Steam.
- 2026-12-11 disk cleanup (95 GB -> 6.6 GB): logs\ emptied except top-level test *.state files, the owner_* state
  copies, frog_patch6, deck_sample3, gt\ud_d3d_deckcfg, t4k_savebackup*, txk_research, vlm_steer - other logs\ paths
  in NOTES / PLAN are gone. build_vita3k holds only bin\Release\vita3k_libretro.dll (the next core change = a full
  tools\build_vita3k.bat rebuild). Old build_nuance_* variants and dist\ (but the v6 Frogacuda zip) deleted.
- Play folder REFRESHED 2026-12-11 (all 6 exes, README, licences, SG helper; .2026-12-11.bak; t2k_native also
  .2026-12-11b.bak = today's first copy) and its 29 older .bak files deleted. Found on its test run: TEMPEST 2500
  crashed on EVERY quit since 12-09 (exit 0xC0000005: effects() static freed before the light synth's worker stopped)
  - fixed (vlm_layer.h; 5 clean quits).
- 2026-12-11 (later): smoke test covers native T2K + TEMPEST 2500 (play from power-on by T2KN_PRESS, picture at refresh
  1800; t2500 also needs "light synth: started", a new stderr line); remaster.cpp's dead native-T2K bridge removed
  (REMASTER_NATIVE branches, Bus / SetBus, Capture, SetPictureOfThisFrame); shaders as binary + #embed, DXIL stripped
  (DXIL 96 -> 64 KB, src/shaders 1.16 MB of hex -> 165 KB; SPIR-V byte-identical). Smoke 12/12 on Direct3D 12, T3K +
  menus 5/5 on TEMPEST_GPU=vulkan, ctest 6/6. Play folder refreshed with these (6 exes, .2026-12-11c.bak; each run
  from it with logs userdata: all exit 0).
- 2026-12-12: owner's Steam Controller under Steam Input: T4K mouse buttons dead (Steam diverts our XInputGetState
  export: the game's import now on an internal function, scripted Steam-like test passes) and the launcher lost the pad
  after T4K (SDL never re-scans Steam's returned virtual XInput pad: now polled). NOTES.md "T4K spinner / mouse". Owner
  OWNER-VERIFIED both the same day; play folder refreshed with them (launcher + T4K helper DLLs, .2026-12-12.bak).
- 2026-12-12 (later): TxK spinner / mouse - PC beta (helper: claw step patched at 0x41a21f) and PS Vita (host writes the
  claw in guest memory each frame); top speed or Unlocked, 5 bindable mouse buttons, with the pad. NOTES.md "TxK
  spinner / mouse". Scripted checks pass; owner to try by hand; play folder refreshed (txk.exe + txkpc helper, .2026-12-12.bak).
- 2026-12-12 (last): defaults - mouse top speed Unlocked (TxK PC / Vita, T4K), T3K gameplay + level-end travel 20
  ticks/s (owner's own t3k_settings.txt still has 22: theirs to change); TEMPEST 2500 launcher art (neon cover + logo,
  tools/t2500_art.py), title "TEMPEST 2500, OR SPACE HORSE". Play folder refreshed with all of it (.2026-12-12b.bak;
  art\t2500*.png new).
- 2026-12-12 (after the release): all 28 refresh .bak files in the play folder deleted (owner); it now has none
  outside userdata. logs\t4k_test deleted too.
- 2026-12-12 (later): TxK PC beta - level-end web fill fixed (menu "Level-end web", default on; owner watched it),
  "Unlock all levels" cheat; save-states-off fix for its patches. Ox heads drifting away = same code on the Vita (left
  as is, owner to compare by eye). PS Vita TxK - the same unlock cheat. NOTES.md "TxK PC beta: level-end shatter".
  Play folder refreshed (txk.exe + txkpc helper, .2026-12-12c/d.bak). Then an Ox-heads patch that turned
  out to remove the Ox's HORNS (flying obstacles, owner) - replaced by "Ox death": the Ox's 500-frame dying state
  (0x467a60) ended at once, as the Vita; owner OK (Ox gone after burst). Level-end web fix corrected (shatter shows, only the pop-back hidden), OWNER-VERIFIED on levels 1 + 34; helper refreshed (.2026-12-12g.bak). Then bugger death fixed the same way (levels 13, 21, 28, 37, 38, 78, 79, 96, 98; owner OK); flower ghost dying state ended too, then beamer + boulder (menu "Enemy deaths"; owner to try); helper refreshed (.2026-12-12j.bak).
- 2026-12-12 (late): native T2K Deck report (2.0, Remaster: end-of-bonus Excellent at 30 fps; not reproduced here). The
  in-between zoom pictures (present_history) are now dropped for the rest of a zoom screen when they can't keep up
  (owner's choice); NOTES.md "PLAYER REPORT 2026-12-12". Play folder refreshed (t2k_native .2026-12-12.bak); owner to
  try on the Deck.
- 2026-12-12 (late): LCD Deck player: native T2K freezes after 5-6 stages (v2.0, Remaster defaults, Proton
  Experimental); their log stops at start-up = a hang. No per-level growth found in the code (T2KN_POOL_LOG). Added a
  hang watchdog (watchdog.h: 5 s without a picture -> main thread stacks in the log). Exe + pdb for the player:
  logs\deck_watchdog (keep together). Play folder refreshed with it (t2k_native .2026-12-12b.bak).
- 2026-12-12 (night): owner's Deck: after a failed bonus round play stayed at 60 (90 Hz screen). Not reproduced
  (their log + states in logs\owner_deck60; display stayed 90 Hz). Added "display:" and "pictures:" rate-watch log
  lines (NOTES.md "OWNER ON THE DECK"). Exe + pdb: logs\deck_rate. Play folder refreshed (t2k_native .2026-12-12c.bak).
  Their next log: stuck at 46-55 of 90, 35-51 a second "dropped as late" -> drop rule fixed (c99500a: a late picture
  dropped only when the last went out under 3/4 of a refresh ago). Exe + pdb: logs\deck_rate2; play folder refreshed
  (.2026-12-12d.bak). Also seen: bonus-round lives row flickers between two places (in-between pictures lose the HUD
  anchors) - FIXED from the owner's state (372b43f: HUD rows anchored before drawing; a picture could be taken mid-row).
  Owner's Deck log after the drop-rule fix: 88-90 of 90. Exe + pdb: logs\deck_hud; play folder refreshed (.2026-12-12e.bak).
  Long Deck run: stuck at 73-77 of 90 for minutes (12-17/s dropped), cured by a state save (logs\owner_deck70). A
  catch-up fix (b4479df) was taken out again (owner: a hack - find the cause; they suspect a mass explosion's
  particles). Now the rate-watch line names the worst game step / picture (CPU) and T2KN_GPU_TIMES the slowest picture
  by stage (6a7d9f5). Exe + pdb: logs\deck_spikes; play folder refreshed (.2026-12-12f.bak). Owner to play on the
  Deck with T2KN_GPU_TIMES=1 and say when a drop happened. Their 20:50 bonus-tunnel drop: GPU draw stage 0.9 -> 6-9 ms
  (logs\owner_deck2050). CAUSE: Remaster particle squares / line strips 4x their lit size -> trimmed to 0.3, same
  texels (ace2ec0 particles, b9b794a lines; software renderer: tunnel draw 11.5 -> 4.4 ms, play 2.4 -> 1.8). Exe + pdb:
  logs\deck_trim; play folder refreshed (.2026-12-12g.bak). Owner to check on the Deck.
- 2026-12-12 (after 2.0.2): owner's long Deck run - better, but bonus 2 aftermath at 45-47/s (GPU "erase" 10-16 ms:
  whole-width wipes, DXVK ClearView) and stretches stuck at 72-77 cured by saves (pacing). Fixed (0292a75): erase by
  drawing black, schedule restarts when a picture is over a refresh late. Exe + pdb: logs\deck_erase; play folder
  refreshed (.2026-12-12h.bak). OWNER-VERIFIED on the Deck (no drops felt; erase at most 1.9 ms, was 10-16).
- 2026-12-12 (late): native T2K level select (owner): highest levels kept between runs (userdata t2k_native_levels.txt;
  the Jaguar reset them to 15 after every attract demo), 5x scrolling (flash only where the scroll stops), down at
  level 1 -> the top (bd30d55). Exe + pdb: logs\deck_levels; play folder refreshed (.2026-12-12i.bak). Owner to try.
- 2026-12-12 (late): T3K player report - Infinite lives cheat dead (wrote the Nuance-era lives word) and no score on the
  game-over screen (digit loop advanced on 60 Hz boundaries only) - both fixed (8bb562d); play folder refreshed
  (t3k.exe .2026-12-12.bak). Owner to try by hand.
- 2026-12-12 (late): T4K mouse player (Razer, 1800 DPI, Win10 build, Steam Input off, 0.25x / 45): claw drifts after the
  mouse stops, buttons dead; helper loads and sees the mouse. Suspect a phantom XInput pad (Synapse). Pad diagnostics
  in t4k_autostart.log (76630d9; DLLs logs\player_t4k\diag_helper); play folder helper refreshed (.2026-12-12.bak).
  CAUSE FOUND: the game handles one window message a frame, so raw mouse input from fast devices queued (claw
  stop-start, late) - helper now takes every queued WM_INPUT at once (874c176); OWNER-VERIFIED "much better";
  diagnostics stripped. Play folder helper = the diagnostic build until the next refresh.
- 2026-12-13: TEMPEST 2500 Graphics choice (player request): Remaster / Original (t2k_vlm_graphics). Original = the
  light synth blended under the Jaguar picture on the CPU (vlm_layer.h blend, the Remaster shader's rule + bend), the
  game's star draws skipped (game_memory.h skip_stars); no Web translucency there. Play folder refreshed (t2k_native .2026-12-13.bak).
- 2026-12-13: Deck spinner player: T4K + TxK PC shots from one claw end (facing never set by the mouse) - fixed (402a631).
  T4K spinner on the Deck "a delay on the output" (owner confirms; not queuing): diagnostic helper with input routes
  (t4k_helper_test.txt beside the T4K exe: mouse_route = window / claw / thread, mouse_log = 1 -> "mouse lag:" lines
  in t4k_autostart.log). PC (SendInput 500 Hz): queued ~10 ms window, ~4 claw, ~0 thread (+7 ms to the claw update).
  Play folder T4K helper refreshed (.2026-12-13.bak); owner to try the routes on the Deck. Test copy logs\t4k_lag,
  saves backup logs\t4k_savebackup4 (restored). OWNER'S DECK LOG (window route, trackpads): queued ~6 ms, claw
  ~1 ms - input not late; the felt delay = the stuck facing (claw drawn from its trailing end). Felt right with the
  new build. Same facing fix for PS Vita TxK (claw+0x418). Then: her lag only while holding fire (= keyboard X):
  key auto-repeat starved WM_INPUT in the window route (up to 328 ms) - route "claw" made the default (~4 ms);
  play folder T4K helper refreshed (.2026-12-13b.bak). Play folder refreshed: TxK PC helper + txk.exe
  (.2026-12-13.bak).
- 2026-12-13 (after 2.0.4): issue #41 - native T2K bonus rounds too twitchy on the stick (M30 d-pad as stick; owner
  agrees: "a kind of acceleration"). The stick SET the speed at once (50%); now it pushes with the Jaguar's
  acceleration (42fe5b3; measured equal to the Jaguar, +0x1000 a 60 Hz frame). Setting key t2k_bonus_push (100%).
  Play folder refreshed (t2k_native .2026-12-13b.bak); owner to try. Smoke t2kn play fails today with or without it
  (picture on level select at a high level: a connected pad held? unexplained).
- 2026-12-13 (after v2.0.5): play folder = the v2.0.5 release build (all exes, helpers, README.txt, CrossOver files;
  the release README, generic disc name) and ALL its .bak files deleted (owner). Launcher + T2K / native T2K ran
  from it with logs userdata.
- 2026-12-13: TxK PC beta VR gets the helper's work (VR player: bonus fixes were monitor-only, Back quit to the
  title): gameplay fixes each frame from the bridge's TxkSubmit, our menu on Back drawn into both eyes (game paused by
  its Start), LB = recentre / RB = the game's Back, rings pace = the demo's by default (vr_warp_steer). Tested with the
  VR exe run alone (no headset); NOTES.md "VR WITH THE HELPER'S WORK". Play folder refreshed (launcher + txkpc helper,
  .2026-12-13.bak); released as v2.0.6; a VR player to try.
- 2026-12-15 (after 2.0.7, UNRELEASED): owner's Deck = issue #44's report (intro slow, music breaking up, bonus 2 / 3
  slow, a save cures it; logs\owner_deck1215). Native T2K: (1) late pictures are SKIPPED and the picture schedule
  re-timed from the wall clock - the game is never held back (2.0.3 restarted the schedule: game 15-25% slow, sound
  short); T2KN_OLD_SCHEDULE=1 = 2.0.3's. (2) Bonus rounds' particle draws batched: the tunnel's ~55 GPU passes a
  picture -> 1 (T2KN_NO_BONUS_BATCH=1 = before). (3) Rate-watch log line: game speed %, CPU ms of game step / picture /
  presenting, read-backs; GPU totals no longer count the CRT sub-stages twice. PC: simulated slow pictures 75% -> 100%
  game speed; ctest 6/6, smoke t2kn + t2500 pass. Play folder refreshed (t2k_native .2026-12-15b.bak; exe + pdb
  logs\deck_sched). NOT measured on the Deck: owner to play intro / bonus 2 / bonus 3 with T2KN_GPU_TIMES=1
  T2KN_PICTURE_KINDS=1 and send the log. Open: why bonus 3 dropped at ~5.7 ms of GPU, the title's 5 ms game step (the
  game's own scan thrown away when in-between pictures replace it = next candidate). NOTES.md "OWNER ON THE DECK
  2026-12-15".
- 2026-12-16: owner's Deck, native T2K "stuck slow until a save / a wipe" - CAUSE FOUND (5 Deck logs,
  logs\owner_deck1216 .. 1216e; NOTES.md "OWNER ON THE DECK 2026-12-16"): once the HUD page (0x50000) holds GPU ink
  (a warp pyramid) it stays on the GPU; then (a) Page::erased grew without end - the game wipes the same HUD cells
  every frame and no draw took the list (190,000 areas, masked every scan, copied with every picture: step 4 -> 8 ms,
  main thread 42 -> 88%) until a whole clear ("Excellent" wipe) or a save; (b) every cell of the 48-row see-through
  HUD strip is layered in the scan table (scan extras 73728 words), all in the top third = one thread's band (batch
  0.55 -> 0.9 ms, bonus 3 step 11 -> 16 ms, 89 -> 72/s). Reproduced here: logs\owner_exc\exc.state, owner_pup2.
  FIXED, UNRELEASED (committed c679842): (a) a cell / a cleared row is noted once per draw (Page::written_cells,
  cleared_rows; erased max 805 -> 161 here); (b) scan_gpu's bands = every third row (waited 0.14 -> 0.08 ms here);
  (c) the HUD page SETTLES: read back by itself (as a save does) once nothing was drawn on it for 45 game steps
  (NativeBuffers::settle, T2KN_NO_SETTLE=1 = never) - extras 73728 -> 4886-9772, batch 0.30 -> 0.17 ms here, one
  read-back a pyramid, no repeats in 4 bonus / play states. Pictures same by eye, ctest 6/6,
  smoke t2kn + t2500 pass. Rate-watch line gained steps/s, scan threads (batches, work, waits), frame scans (one
  thread / drawn twice), erased areas, detail cells, scan extras, main thread %; T2KN_WORKERS=0 / spin / cycle
  (the helper threads are NOT the problem: off is worse). The 12-15 schedule + batching changes work on the Deck
  (game speed 100%, tunnel draw x1.7; owner: speed + sound right). DECK RUN 6 (10:27, fixes a + b,
  logs\owner_deck1216f; owner: "felt better, bonus 3 still struggles, improved when I saved"): 4 minutes at 89-90/s,
  erased areas max 2,466 (was 191,512), batch 0.80 with the extras on (was 0.90); the log that synced stops before
  bonus 3 and the save (complete log, logs\owner_deck1216g old.log: bonus 3 at 71-75/s, step 15.9 ms; after the
  save 84-90/s, step 11.4, batch 0.94 -> 0.65). DECK RUN 7 (10:43, logs\owner_deck1216g): NO SETTLE seen - extras
  73728 from the first pyramid to the end with 0 read-backs, bonus 3 at 70-73/s as before, 40 s with nothing drawn
  on the HUD. Either the Deck still had the 10:18 build (same 6,263,296 bytes as the 10:37 one, run started 6 min
  after it was copied) or settle is held off in real play (open text / queued draws; here it fires on loaded
  states, a pyramid EARNED in play is not scripted). Play folder NOW = a build that says which: a "HUD page (build
  <date time>): on the GPU N steps, drawn on in N, settled N times; kept by open text N, by queued draws N" line
  after each rate line (6,263,808 bytes, built 10:49:55; t2k_native .2026-12-16 / b / c / d / e / f .bak; exe + pdb
  logs\deck_hudfix). DECK RUN 8 (10:53, logs\owner_deck1216h; no "HUD page" lines = it ran the 10:37 settle
  build, so run 7 was the 10:18 one): SETTLE WORKS ON THE DECK - one read-back a pyramid (step worst 13.5 ms, no
  picture lost), extras 73728 -> 4886 in the next window, batch 0.75 -> 0.55; the bonus round 78-87/s (avg ~82),
  step 11.1-12.6 ms, batch 0.60 (runs 5-7: 70-73/s, 16 ms, 0.94) = what a save gave. STILL SHORT OF 90 there: main
  thread 70-75%, ~480 scan batches/s of 0.6 ms (4.1 scans a picture). Unexplained: the 12-15 23:40 log's old
  wording.
- 2026-12-16 (later), COMMITTED, UNRELEASED: THE GAME'S OWN PICTURE IS SCANNED ONLY WHEN SHOWN. display_refresh scanned
  it at each of the game's 60 refreshes a second though in-between pictures (scene / zoom) replaced it: 4 whole
  scans a 15/s bonus step, 2 a play step. Now skipped while a scene snapshot stands or the last picture was a zoom
  in-between; scanned when the snapshot goes (game_updated) or when a picture needs it (CartridgeRuntime::
  scan_own_picture, own_scan_stale_, last_kind_; T2KN_OWN_SCAN=1 = as before). Here: bonus 3 step 3.2 -> 1.9 ms,
  title 4.5 -> 2.3, play 1.1 -> 0.9; scan batches 630 -> 510 (bonus), 360 -> 240 (play), 389 -> 269 (zoom).
  Old / new shots the same through a bonus round's end and on the title; ctest 6/6, smoke t2kn + t2500 pass. Play
  folder = this build (6,264,320 bytes, built 11:10:23, t2k_native .2026-12-16g.bak; exe + pdb logs\deck_ownscan).
  OWNER'S DECK RUN 9 (21:27, logs\owner_deck1216i): bonus 3 "much improved" - 86-90/s (~89), step 7.4-8.0 ms (was
  11-12.6, before that 16), main thread 65-70%; play 89-90 throughout. Left per bonus picture: 2 MB game-memory copy (19% of the main
  thread's CPU here), 3 GPU scans (its own + the preview feedback's two exports), settings::Num lookups (4%).
- 2026-12-16 (evening), COMMITTED, UNRELEASED: those three cut (NOTES.md "BONUS PICTURES' LEFTOVER COSTS CUT"):
  RamImage stamped 4 KB blocks (copies 2048 -> ~22 KB, T2KN_FULL_COPY=1), the preview's feedback exports kept a
  game step (T2KN_PREVIEW_EXPORTS=1), settings::NumOften for per-picture reads. Here bonus 3 main thread 26 -> 12%.
  Play folder refreshed (t2k_native .2026-12-16h.bak; exe + pdb logs\deck_b3cost). WAITING: owner's Deck run.
- Session-by-session history up to 2026-12-09: NOTES.md "Session history".
