# Testing sh23ds

Four kinds of test cover the port: the smoke run after every change, the warp autotest over every door,
the playthrough suite that plays the game from New Game to each ending, and passes on a real console.
The first three run headless in Azahar's libretro core on a Mac; the console pass is by hand.

Everything below assumes a build (`port/build.sh`), the lr3ds frontend (`clang -O2 -Wall -o
tools/lr3ds/lr3ds tools/lr3ds/lr3ds.c -framework OpenGL`), `AZAHAR_CORE` pointing at
`azahar_libretro.dylib` when it is not in the default place, and the game data on the virtual SD at
`.lr3ds/save/Azahar/sdmc/3ds/sh23ds/` with any file named `.lr3ds/save/Azahar/sdmc/3ds/dspfirm.cdc`.
Every run uses the software renderer and the emulated CPU at 100 %, the strictest settings Azahar has.

## What to run

| When | Run | Time on an M4 Max |
| --- | --- | --- |
| While working on something | a script of a few `pt` lines that loads the save just before it (`pt load c08`), `tests/playtest/run.py <name>` | 1 to 10 s |
| After every change | `tools/lr3ds/smoke.sh`, and look at the sheet | about 1 min |
| A piece of work is done | `tests/playtest/run.py --changed` | 1 to 3 min |
| Before a merge or a release | `tests/playtest/run.py --fresh all`, `tests/ui/capture.sh` | about 8 min and 1.5 min |

Every runner above gives each run an emulator and a virtual SD of its own and plays them side by side.
What is left is the length of one playthrough: the emulator plays about 17 times faster than a console
while nothing is drawn (`pt fast 1`) and slower than one when the Mac's CPU draws every pixel, and a
run can't be divided, so a shorter script saves more than anything else. `lr3ds` runs the emulator's
worker jobs on its main thread ("Jobs inline" in `lr3ds.c`): without that, drawing is mostly lock
traffic and a busy Mac makes files load late in game time. It knows one build of the core (Azahar
2127.1, macOS arm64) and says so when it gets another; `--core-threads` turns it off.

Quit every emulator when its run is done; the headless runs exit on their own.

## Smoke run (every change)

```sh
tools/lr3ds/smoke.sh                       # New 3DS model
LR3DS_MODEL="Old 3DS" tools/lr3ds/smoke.sh # the original 3DS model and the Old 3DS profile
```

Twelve scenarios: the title, New Game into the prologue, the observation deck, an apartment door, a
jammed door, a save point, Continue, healing, Born From a Wish, an indoor cutscene, Angela's scene in
the cemetery (outdoor tiles and a voice) and the pause menu. It fails when a run does not reach its last
frame, and when Azahar logged something it lets pass but a console stops on: a read of unmapped memory
(a NULL pointer) or `svcBreak` (citro3d's own checks, such as deleting a render target inside a frame).
The playthrough runner (`tests/playtest/pt.sh`) fails on the same lines. It writes PNGs and a contact sheet
(`sheet.png`) to `.lr3ds/smoke/`. Look at the sheet: the test cannot tell a black screen from a picture.

## Warp autotest (area, door or streaming changes)

`autotest warps <first> <count>` in `debug.txt` loads door and warp destinations in turn and logs each
to `autotest.txt` on the SD card: missing textures, missing camera roads, load time, crashes. There are
570 destinations. Add `perf` to measure each room as well (see PERFORMANCE.md, "Every room"); a long
sweep can run in short pieces, since measured rooms are remembered in `autoperf_seen.txt`.

```sh
SD=.lr3ds/save/Azahar/sdmc/3ds/sh23ds
printf 'logos 0\nautotest warps 0 570\n' > $SD/debug.txt
tools/lr3ds/run.sh 3000 --frames 400000 --stop-on "$SD/autotest.txt:# done"
rm $SD/debug.txt
```

The log ends with `# done, next N`. With `first` above 0 the file is appended to, so a run can go in
pieces. PROGRAMS.md, "Autotest", explains each column.

Add `stuck` instead of `perf` for the stuck scan (PROGRAMS.md, "Autotest").

### Do the GPU shortcuts change the picture?

Add `compare` instead of `perf` after touching anything `gpuopt` switches (PERFORMANCE.md), on the emulator **and on
a console**: of the shortcuts tried so far the early depth test looked right on Azahar and drew rubbish on a New
3DS XL. In each room, from four sides, the game freezes a frame and draws it plainly, with all shortcuts, with
all of them again and with each one alone, and compares the pictures (`main.c` `compare_frames`). A line of
`autotest.txt` reads `view ca15 0 all 74779/5/36 again 0/0/0 map 0/0/0 ...`: pixels that differ from the plain
picture, by more than 16 of 255, and the largest difference. `again` is against `all`, so anything there is
something that moves by itself. Pictures that differ much are saved as `frame_<n>_all.bmp` and
`frame_<n>_plain.bmp`. `steady` draws the shipped way ten times in a row instead, to catch flicker.

A new game has no flashlight, so the rooms above are the unlit ones: `autotest warps 0 570 compare lit` gives James the
light. The same day with it, 234 rooms, 1,768 views: as above, but the see-through parts' order 27 pixels at most, the soft filter
by up to 59 of 255 on 1,541 pixels (bw09: looked at, the same to the eye at five times the size), and the walls left out of the shadow volumes
change 1 to 48 pixels in some 30 views, dots along a shadow's edge, with two larger: 491 pixels by 2 of 255 on a wall that
is all but black (th05) and 143 pixels, 10 of them by more than 16 (ru53, one run in ten).
On a New 3DS XL (2026-12-24, 11 rooms without and with the light, 88 views): the map, the buffer switches, the early
start and the vertices in video memory 0 pixels, the shadow walls 12 pixels by at most 8 in one view. The order of the
map's triangles shows there and not in Azahar: 150 to 2,000 pixels a view by 4 or 5 of 255, where the GPU rounds a
triangle's colours by its first corner (assumed), and up to 7 on edges in the streets by up to 60. For fights and scenes, `pt compare 100` in a playtest script runs the same test on the frame it stands at and
on every hundredth after it, in `pt fast` too. A negative number, `pt compare -100`, draws ten frames in a row as the game does
in place of the ways one by one (`steady`). Views where `again` or `plain2` is not 0 hold something that goes on
with every drawing (a flash, the motion blur) and say nothing. Thirteen fights and walks, 783 steady views: the shadow walls
10 pixels at most, the map, the buffer switches, the early start and the vertices in VRAM none.

2026-12-24, New 3DS XL, 11 rooms, 44 views: ten frames in a row identical; against the plain picture the fog and
the soft filter are off by up to 16, and at most 6 pixels by more than 16 (edges of the map's triangles
that share a depth, drawn in another order).

2026-12-24, Azahar, every door and warp: 234 rooms, 1,768 views. The map's culling and near-to-far split, the
buffer switches, the early kick and the vertices in VRAM: no pixel differs. The see-through parts' order and
the skipped characters: 12 pixels at most, by up to 8 of 255 (30 views). The fog's fade and cut sprites: up to
10. The soft filter in one draw for five is the only one that goes over 16: in 125 views, on 391 pixels at
most, by up to 46. Five of those views were looked at (cc53, cc76, ap92, ps189, ru73): the finest detail, such
as leaves, chain-link and an exit sign's letters, comes out slightly softer or harder, which takes a zoom to see.

Last full pass: 2026-10-27 on the New 3DS model, all 570 load with textures and camera roads; two have
no floor, as on the PC: the lake (499) and the Dog ending's room (493, qp05: the PC has no collision for
qp, whose rooms only hold scenes; 0.2.2 sent that door to er01 instead). Before that, 2026-10-18, all
570 on both models.

## Playthrough suite (story, program or combat changes)

`port/source/playtest.c` plays the game from scripts of `pt` lines (the README's debug table lists
them). The scripts and their runners are in `tests/playtest/`; logs and generated scripts go to
`.lr3ds/playtest/`.

`tests/playtest/run.py` runs any of them side by side: `run.py chain`, `walk`, `boss`, `bossgod`,
`endings`, `all`, script names or patterns (`'b04*'`), or `--changed`. Chapters start from the saves the
last passing run left; `--fresh` plays them through in order instead, which a change to the save layout or
to what one chapter hands the next needs. The shell runners below play one script at a time on one SD.

| Runner | What it plays | Time, one at a time |
| --- | --- | --- |
| `pt.sh <name> [frames]` | one script | |
| `run_chain.sh` | the critical path by teleport (`c01`..`c10`, `pt fast 1` draws nothing), the six endings from `c10`'s save, then Born From a Wish (`c11`) | about 1 minute (`run.py chain`: 16 s) |
| `run_walk.sh` | the critical path on foot (`w01`..`w10`, `pt walkmode 1`, James walks to every trigger over a nav grid), then Born From a Wish (`w11`). `FROM=w05` starts later | about 7 minutes (w08, the prison and labyrinth, takes 3, which is also what `run.py walk` takes) |
| `run_levels.sh` | the walk and the endings on other difficulty levels: `TAG=hard RIDDLE=2 ACTION=3` and so on (see the file) | about 17 minutes each |
| `run_boss.sh` | the boss fights with James' own weapons from the chain's saves: `b*g` in god mode (does each fight end the PC's way), `b*` without (balance) | `run.py boss`: about 1 minute. A lost fight ends its script; a `b*` script without god mode is tried up to 5 times, since any win shows the fight can be won. `b10` (the hotel pair without god mode) is not in the suite: the driver cannot win it |

Each chapter loads the save the previous one made (`pt save` / `pt load`, kept on the SD card under
`pt/`), so run a chain in order once before running single chapters. `SLOT=2` or `SLOT=3` uses
`.lr3ds/save2` or `save3` as the SD card, which lets two runs go side by side; give each copy the pack
(an APFS clone, `cp -c -R`, costs no space) and the saves its scripts load. The logs and
`walk_summary.txt` are shared by every slot, so a run on another slot overwrites them.

The Cheats tab's story points (`UI.md` "Cheats") are the chain's saves: `c01`..`c10` at the end of
each chapter and the ones made partway (`c03b`, `c04b`, `c05p`, `c05b`, `c06b`, `c07s`, `c07p`, `c07l`,
`c07d`, `c07e`, `c09h`, `c09v`, `c09p`; `tools/cheat_saves.py` lists them with their names). After a
change to the save layout (`main.c` `SaveFile`) or to the chain's scripts, run the chapters one after
the other so each loads the save the one before has just made (`for c in c01_prologue c02_town ...;
do tests/playtest/run.py $c; done`, or `SLOT=chain tests/playtest/run_chain.sh`) and then
`tools/cheat_saves.py`, which writes `port/source/cheatsaves.c` from them; the game refuses story
points of another save size. A new point also wants its name and line in `i18n.c`.

The walker steers James the 3D way, so play takes Rotational Style while it steers
(`playtest_steering`), whatever the Options say. Puzzles are played with the chain's answers
(`pt prog <puzzle> ...` and presses); the keypad, coins and music box, whose answers the riddle level
fixes, give each level's steps with `pt riddle <levels> <command>`.

A script passes when it reaches `# end of script` with no `FAIL` line; `pt.sh` prints
`<name>: pass N fail N finished 1`.

### Last results (2026-12-13)

`run.py all` twice on the build with the music's enemy and low-health pages, the footstep rooms, the
sirens, the lift's sounds and the looping streamed effects: 38 of 38 both times (about 290 s; `b08`
on its second try once), and the smoke run 12 of 12. The test card's `se.bnk` was converted again
for the loop points. New checks in the scripts: `b04` / `b04g` expect the siren to loop until
Pyramid Head has gone, then flag 526 and a calm music page; `b07g` expects the siren still looping
when the Flesh Lips are dead and `c07_otherhospital` expects it gone five seconds after the hospital
has turned; `c03_apart` expects the clock hands' loop while the face is open and none after. None
of it was listened to, and nothing of this has run on a console.

`pt expect bodies N` counts the story's dead that lie there (status 13 and 14): `w03` expects the two
Mannequins in 307, `w04` the Lying Figure on the stairs, `w08` the Abstract Daddy and `w10` the two
Pyramid Heads, each as its scene ends.

### Results of 2026-12-12

`run.py all` on the New 3DS model, on the build with the two Pyramid Head fights checked against the
PC and the 23 story points: 38 of 38 scripts in about 200 s (the chain, the six endings, the walk,
Born From a Wish and the boss suite), three runs of it with one stray failure between them (`w03`'s
route out of the courtyard once, not seen again), and the smoke run 12 of 12. In the boss suite
`b08` usually needs two or three of its five tries (Eddie shoots the driver's James); the others pass
on the first. `b10` is not in the suite (STATUS.md, "Playthrough"). Each of the eleven new story
points was loaded and looked at (James free in the right room). `tests/ui/capture.sh` takes every
picture but its text check reports cut French lines. Nothing of this has run on a console.

### Results of 2026-10-27

New 3DS model, on the build with the player-report fixes and 3D unless a line says otherwise:

- The teleport chain, all six endings and Born From a Wish pass (17 scripts).
- The whole walk passes, `w01` to `w11`. The forest step that broke after 0.1.2 was the walker's
  turning: it now always steers the Rotational way (`playtest_steering`).
- Beginner (riddle 0, action 0), hard (riddle 2, action 3) and the extra riddle level pass the walk and
  the endings (17 scripts each); `w10`'s `ev 2` step in ru13 passes on all three, on the final build
  of the day (the stuck fix, the voice clock, the Leave ending's light).
- The smoke run passes on the Old 3DS model too.
- The smoke run passes with the slider down and with it at the top (`--opt citra_factor_3d=100`, both
  eyes drawn).
- Not run: the easy action level, other riddle and action combinations, and the boss suite without
  god mode since 0.1.2.

Puzzle answers are set with debug keys before the scripts play them, and the ending scripts set the
Maria escort and damage counters, which the teleport chapters do not build up as a player would.

## Browser packer (converter or packer-page changes)

`site/packer.html` runs the converters in Pyodide (tools/packer-web/README.md). Three checks, all on the
real game folder:

- `tools/texenc/check.py <pack>`: every texture of a native pack (built with its png folders) re-encoded
  by `t3x.py` + texenc against tex3ds's file. Header and level 0 byte for byte at high quality,
  mipmaps by PSNR.
- `node tools/packer-web/run.mjs "Silent Hill 2" <out>` then `compare.py <out> <native pack>`: the
  whole engine in Node, compared file by file. Fails on a missing file or on any difference outside
  textures and movies.
- `node tools/packer-web/e2e.mjs "Silent Hill 2" <dir>`: the page in headless Chrome, from the folder
  input to the saved zip.

Last run 2026-10-19: all three pass, and the smoke run passes on the zip the page made. The numbers are
in tools/packer-web/README.md.

## Interface

`tests/ui/capture.sh [names]` takes a screenshot of both screens in every interface state of
`UI.md` (title, the first run's two steps, levels, play, the quick slots, pause and its question,
each Options tab with an explainer, Control Type dimmed under the Behind camera, items and Examine,
memos, map, a message, the save files, a cutscene) into `.lr3ds/ui/`, with a contact sheet, then
runs the text check (`textcheck 1`, `UI.md` "Text that always fits") and fails on any cut line;
`tests/ui/capture.sh textcheck` runs the check alone. Taps follow `touchui.c`'s layout,
so a layout change means checking the coordinates in the script.

## Item audit

`tests/playtest/item_audit.py [stage ...]` takes every pickup the stages lay down (the PC's gi_list,
`events.json` "items") in Azahar the way a player does (`pt pickup`): a new game per stage, then each
pickup without the flashlight, then the ones left with it. It writes `.lr3ds/playtest/audit/items.tsv`.
`FLAGS=251` sets story flags first, for the pickups that only lie later (condition type 1); `SLOT=2`
runs it on the second virtual SD. On 2026-10-29 every pickup lying in a new game was taken: 109
without the flashlight (57 in lit rooms, 52 in dark rooms shown by a room light), 81 with it, and the
35 that wait for flag 251 with the flashlight; a fallback standing place covers hp17's washbasin.
`tests/playtest/item_shots.py` and `model_shots.py` take a picture of every pickup and every placed
model (`pt pickup <i> shot`, `pt view <x y z>`, the models' rooms from the converter's room lookup)
into `.lr3ds/playtest/audit/`.

## Hands-free console tests

`tools/console/console.py` puts builds and pack files on a New 3DS, runs playtest scripts there and gets
the logs back without anyone touching the console. The parts, all 3DS-only:

- **The boot agent** (`tools/console/agent/`) takes the place of `/boot.3dsx`, which Luma3DS starts
  whenever a `.3dsx` ends. It keeps the link open on TCP port 17492. START opens the Homebrew
  Launcher, kept as `/boot_launcher.3dsx`; SELECT+X held for 3 seconds puts it back for good, as
  `console.py uninstall` does.
- **The development build** (`port/build.sh DEVLINK=1`, `port/sh23ds-dev.3dsx`) has the same link in
  the game (`port/source/devlink.c`). Releases are built without it.
- **Recovery**: a crash in the game's own code, `svcBreak` or a main loop that stands for 30 seconds
  writes `crash.txt` (registers, the callers on the stack, the loop's last steps) and restarts the
  console. (The playthrough driver's search for a way across the town takes longer than that on a
  console; it tells the watch it is at work, `devlink_beat`.) With Luma's autoboot it comes back in the agent (the kernel resets the hardware: after a
  restart through APT, Luma leaves the autoboot out and the console ends at the HOME Menu). A crash in
  the system's own code still ends on Luma's screen, which waits for a button.

Set up once:

1. `tools/console/build.sh`
2. Press Y in the Homebrew Launcher, then `N3DS_IP=<address> tools/console/console.py install`. It
   makes the key both sides share (`.lr3ds/console/devlink.key`, on the card in
   `/3ds/sh23ds/devlink.key`); without it the console refuses every command.
3. In Luma's configuration (hold SELECT while the console starts) set the homebrew autoboot to 3DS
   (`autoboot_mode = 3ds` in `/luma/config.ini`), so that a restart ends in the agent.
4. Leave the console on its charger with the Wi-Fi on.

Then, from any checkout:

| Command | What it does |
| --- | --- |
| `console.py test c01_prologue c02_town` | the build and each script, logs in `.lr3ds/console/<time>-<name>/`, exit code 1 when one fails |
| `console.py test scene.txt --seconds 40` | the same with any `debug.txt` (a `spawn` and some `dumpframe` lines), stopped after 40 s |
| `console.py test --draw w02 w06` | the walk scripts with every frame drawn at the game's speed, to measure them; `tools/console/perfsum.py <log folder ...>` sums up the frame times by room and names the slow frames |
| `console.py run` | the build with the console's own `debug.txt`, for playing by hand |
| `console.py sync --dry-run`, `sync` | the pack files that differ from the test SD card's pack (`--pack` for another); `test --sync` and `run --sync` do it first |
| `console.py paks --pack DIR` | DIR's archives (`tools/sh2conv/pak.py`), built on the console from its own loose files and checked against DIR's by checksum |
| `console.py info`, `log`, `crash` | what runs, its log, the last crash with function names |
| `console.py fault break` | makes the running game fail on purpose, to check the recovery (`crash`, `thread`, `break`, `freeze`) |

`sync` compares sizes and checksums. The first one reads the whole pack on the console (minutes); later
ones only list it, as long as the card's `files.txt` is the one the last sync saw. After changing single
pack files on the card by hand, add `--recheck`. More than 300 MB needs `--big`; the Wi-Fi moves about
0.6 MB/s, so copy a whole new pack to the SD card instead. `--delete` removes files the pack no longer
has; `--dry-run` names them.

A test moves the player's saves, options, controls and `debug.txt` aside on the card and puts them back
afterwards, with a copy in `.lr3ds/console/player/`. When it is cut off, the next `run`, `test` or
`sync`, or `console.py restore`, puts them back. The link checks the key but does not encrypt, so use it
on a network you trust.

## On a console

Every build and checkpoint is tested on a New 3DS (from 2026-10-19). `tools/console/deploy.sh`
sends a build over Wi-Fi and fetches the logs, with `N3DS_IP` set to the console's address:
`link` runs `port/sh23ds.3dsx` through the Homebrew Launcher's netloader (Y in the launcher; with
Docker not running, or `N3DS_LINK=py`, it sends it with `tools/console/netload.py` instead),
`put <file>` uploads over FTP (ftpd on the console, port 5000), `pull` fetches `perf.txt`, the
option files and any frame dumps into `.lr3ds/console/`.

In the game, SELECT held with R steps through the fog test (`fog.c`, 13 modes: normal, then one
part of the fog sprites' drawing taken away at a time; its name shows top left for three seconds).
The sprites' console flashes (opaque white rectangles, worst on the town roads) are suspected to
be the sprites past the far plane or before the near plane, which the fog now cuts to both planes
on the CPU (2026-10-19); console confirmation pending.

With `debughud 1` in `debug.txt`, SELECT held with L steps through the map test (`main.c` `s_map_test`, 7 modes: normal, nearest
filtering, no texture, no flashlight stage, no fog, flat colour without fog, this room only). Its
name stays top left while a mode other than normal is on, and `perf.txt` logs each change. It is
for the light lines along the ground's triangle edges (V18), which show on a console and not in
Azahar: the mode that takes them away names the part that draws them.

Nothing has been measured on a console yet, and it is the biggest open question. Version 0.1.1 ran on
one console once; 0.1.2 fixes what that showed (characters too dark, cutscene audio stutter, left and
right swapped, the flashlight button before the flashlight), but those fixes need confirming.

Put `debughud 1` and `perflog 1` in `debug.txt` (SELECT twice shows or hides the debug page in play),
then send back `perf.txt` from `sdmc:/3ds/sh23ds/` and a photo of the debug page. Worth checking, in
order:

1. The 0.1.2 fixes: James and the enemies lit as in Azahar, no stutter in the first Angela scene,
   turning and positional sound the right way round.
2. The audio line on the debug page says `core 2` on a New 3DS (`core -2` means the fallback), and its
   `gaps` count stays at 0 in cutscenes and area changes.
3. Frame times (`frame max` in `perf.txt`) in the town walk (cb03 west to cb19), a fog room (the
   observation deck), a dark room with the flashlight and an enemy (shadow volumes), and the hospital's
   busiest rooms (hp198, hp202). Azahar does not time the GPU, so these are the first real numbers;
   `quality.h` has the knobs if a scene is too slow.
4. Area changes and streamed town tiles: how long the black frame lasts, and whether walking fast
   through the town ever shows a missing tile (the reader has about 7000 units of walking to load one).
5. Movies: the picture sits right (MOVIES.md, the Y2R line nudge), the sound keeps in sync.
6. On an original 3DS: the Old 3DS profile is picked, frame times hold 30 fps, music and movies keep
   up at 268 MHz, and the Circle Pad Pro works if there is one.
7. The textures at the PC's sizes, the Picture and the supersampling (VISUALS.md, "On a console"):
   `2x soft` or `2x2 soft` in lit rooms with `gpu` under 14 ms, `1x soft` in the fog, Soft against
   Sharp, no lines along the ground's quad edges, and the `refine` lines after doors.

`tools/lr3ds` can't stand in for these: Azahar finishes Y2R conversions at once, does not count GPU
time, and serves SD reads faster than most cards (`sdthrottle <KB/s> [open ms]` in `debug.txt` simulates
a slow card, see PERFORMANCE.md, "Slow SD cards").
