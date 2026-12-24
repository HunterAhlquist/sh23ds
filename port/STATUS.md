# sh23ds port status

Goal: Silent Hill 2 Director's Cut (PC) running natively on the New 3DS and, with lighter settings, the
original 3DS (real hardware and Azahar), as an installable `.cia` / `.3dsx` that uses the player's own
game data, with the Enhanced Edition's fixes folded in where they apply.

Last updated 2026-12-23: the hands-free console tests (`TESTING.md`), the work left in other branches,
upstream's 0.3.0 reports and sound from the PC merged into one tree, and the first pass over the gaps
below with a New 3DS XL running the tests. The entries under Testing say what came when.

## Where it stands

Every part of the game is in, and in Azahar the whole game plays from New Game to each of the six endings
and through Born From a Wish, on foot, without debug help. What is left falls in three groups, in this
order of weight: testing on real consoles (a New 3DS XL runs tests by itself since 2026-12-23; no
original 3DS yet), a tail of PC behaviours that are not
ported or only approximated (listed under "Gaps" with the code that holds each one), and features of the
PC renderer the port never had (specular, 3D trees). The subsystem notes (PROGRAMS, ENEMIES,
CUTSCENES, MOVIES, SOUND, EE_FIXES, PERFORMANCE, OLD3DS, CONTROLS) hold the detail; this page is the
summary and the list of what to do next. How to run the tests is in TESTING.md.

## How it is built

| Piece | Where | Notes |
| --- | --- | --- |
| 3DS app | `port/` | C, libctru + citro3d. `./build.sh` (devkitARM in Docker), `./package.sh` makes `sh23ds.cia` and `dist/` |
| Asset converter | `tools/sh2conv/` (`pack.py` is the step list) | Reads the user's `Silent Hill 2` folder (`gameversion.py` checks the DC exe's MD5, names any other release and compares the data folder's file sizes), writes the SD pack; `tools/make_pack.sh` runs it natively, `tools/packer/` in a Docker image (ghcr.io/ankushkun/sh23ds-packer) and `site/packer.html` in the browser (Pyodide, ffmpeg.wasm and `tools/texenc`, see `tools/packer-web/README.md`) |
| Headless tests | `tools/lr3ds/`, `tests/playtest/` | Azahar's libretro core with the software renderer at 100 % clock, scripted input and screenshots; the smoke run and the playthrough suite (TESTING.md) |
| Decomp tooling | `tools/*.py`, `sh2-3ds-port-kit/` | PS2 beta DWARF names and types for the Ghidra project, PC to PS2 name mapping (`docs/RESEARCH.md`) |
| Website | `site/` | GitHub Pages, deployed on push |

Pack layout: `bg/<area>/<room>.s3m` (geometry), `.s3l` (collision), `tex/<id>.t3x` (ETC1/ETC1A4, the
PC's 512 px, mipmaps), `area.idx`; `chr/<folder>/<model>.s3c` + `.s3a` + `tex/`; `demo/`, `movie/`, `sound/`,
`events/`, `fog/`, `pic/`, `map/`, `effect/`. The packers put most of these files into archives, `pak/*.pak`
(`tools/sh2conv/pak.py`, `pak.c`).

## Working (tested in Azahar)

### World and rendering

- All 17 areas (16 in `data/bg` plus the DC-only `ma`): geometry, ETC1 textures at the PC's 512 px
  sampled down to 256 and no further (the PC samples one level, 0x459320; the whole mip chain of the
  atlases lined the ground; `VISUALS.md`), decals (drawn after
  the characters, as the PC's ordering table does, so a chain-link fence in front of them covers
  them), the transparent pass, map part switches with their flags (traffic lights, the clock room, stairwell lights;
  `stageparts.c`), stage-placed models such as the lobby music box and its figure boxes (`stagemdl.c`),
  set up as the PC's stay objects (0x554710): turned half round on top of their own turn and the
  items scaled by kind (the keys up to 3 times), so the flashlight shows at the 205 mannequin's collar.
- The town, forest and lake stream their tiles: touching tiles within 7000 units stay resident, the
  primary tile follows James, and the area-wide `<area>GB.cam` roads load first, as on the PC.
- Lighting as on the PC (`envlight.c`, `tools/sh2conv/LIGHTING.md`): the per-room DrawEnvData record,
  three directional lights per vertex, the material modes, the fog curve, clip planes, clear colour,
  James' flashlight as a fragment spotlight. The Brightness Level is the PC's gamma ramp (0x47cb30,
  0x47ca50): the finished top screen times k / 128, level 3 unchanged (`main.c` draw_brightness).
- The stages' PreDraw fog and clip (`stagefog.c`): the scenes that see further or closer than the
  room record (the hotel from the boat, demo 0x4d, at 20000 then 35000; the Leave ending's road; the
  Maria ending's deck; Eddie's fight; the hospital passage), set every frame before the projection.
- Character lighting (`chrlight.c`): the room's parallel lights plus each character's strongest point and
  spot lights by the PC's influence formula, kept inside the GPU's 8-bit light range; a character near
  a record light brighter than twice that range (ap50's red one on Pyramid Head, rr33's lamp) is lit at
  a quarter and multiplied by four, as the PC's shader adds its lights unclamped.
- The fog particle layer (`fog.c`, from the PS2 Fog module in the DC exe): drifting sprites, the screen
  layer, the `.fcl` areas, wind, the density grid, James pushing the fog, the wall test and blow points.
- The PC's five European languages (English, French, German, Italian, Spanish) with its Language
  row in Options; the console's language is the default, as the PC takes the system's (0x4f6cc0).
- Back faces culled as on the PC (D3DCULL_CW, 0x406ef0), for the map and for model parts with the cull
  flag, so cameras that stand outside a room see through its outer walls.
- Open areas stream, stand on and warp to only the blocks the PC's grid tables name (0x494ef0, tables
  0x88e568 to 0x88e7f0; `main.c` `k_grid`). The floating trunks by the cemetery lake (GitHub #4) were
  `ca02`, a grove no cell names, which the port had streamed as a neighbour of ca13.
- Map columns (poles, tree trunks: the `.cld` columns) push James, Maria, enemies and the boat as
  0x522de0 does.
- Stencil shadow volumes from the `.kg1` models in James' flashlight, and drop shadows (`shadow.c`).
- Blood (`blood.c`): hit sprays, drops, floor stains, pools and bloody footprints; the noise effect
  (`noise.c`); the PC's font (`font.c`).

### Camera, controls and movement

- The PC camera module in C (`game/view/sh2cam.c`, 86 of 100 functions, see its `PORTING_NOTES.md`),
  driven by the rooms' `.cam` roads: chase, settle, fixed and locus cameras, the road-driven field of
  view, View Control (search view held or toggled).
- James' locomotion from the PC (`move.c`): turning on the spot, walk, back, strafe, three run speeds with
  stamina, the quick turn, idles, with the PC's speeds and transitions; clip crossfades in the PC's three
  modes; head turning toward targets; Rotational and Directional control styles.
- Two complete button layouts (New 3DS with the C-Stick, ZL and ZR; Old 3DS) and a Buttons page that
  remaps them (`controls.c`, `CONTROLS.md`).
- The PC's pad reading (0x52e110) and Analog run; run3 only out of doors and the 1.3x walk turn in the
  0x8bcce0 rooms (0x556490); the weapon comes up only from standing (0x557100).
- Lock-on as on the PC: the candidate list, the lock kept while any candidate is in clear sight, Target
  left and right (0x54f100), PlayerCheckAimingToEnemy turning (0x5568c0); walking, backing off,
  strafing and running under the weapon by grip flag (0x6cf7cc) with the upper body on its own clip;
  the PC camera gets James' candidates and lower status.
- A port-only behind camera (`tpcam.c`, Options > Controls > Camera: Original or Behind, also asked on the first run): orbit with the
  C-Stick (the D-Pad on an Old 3DS, a drag on the touch screen on both), the Look key recentres,
  over the shoulder when aiming, camera-relative movement; scenes and scripted shots keep the PC camera.
  It stops in front of the room's drawn geometry too (`camray.c`), not only the collision's walls.
- Collision from the `.cld` with the PC's floor and wall rules (James climbs stairs to the highest floor
  within a step; the ceiling list does not push). A frame's move goes in steps of at most 60 units and
  never crosses a wall (`walk_move`), so a run on a slow frame no longer takes James through a thin wall;
  if he still ends up somewhere he can't walk out of, a second of holding the stick takes him back to
  the last open place he stood (`unstick_update`).

### Story, events and programs

- Stage events (`events.c`): the PC's EventCheck order, triggers, flags, door warps, locked / jammed /
  unlock results, item pickups, save points, the needs-light bit.
- Stage programs (`prog*.c`, `PROGRAMS.md`): every `ev_prog` entry a player can reach in stages 2..58,
  all puzzles (with their overlay sprites), questions, item use and combining, elevators, the endings'
  score and decision, all six endings, the results screen and rank, clear data, the eight secret items,
  New Game+ with the extra riddle level, and Born From a Wish (four of its programs reconstructed, since
  the PC keeps stages 57 and 58 encrypted).
- Stage init, room and per-frame code where the story needs it (`prog_stagefn.c`): the well wall, the
  labyrinth lift and cube room, the hotel's last corridor, the prison cell bars.
- The characters the stages and programs place outside the scenes (`npc.c`): Angela at the graves,
  in the labyrinth and on the burning stairs, Eddie, Laura, Maria in her cell and the day room bed,
  Mary at the window or on the bed before the last boss; deleted where the programs delete them.
- The lake boat, rowed with the PC's controls (`boat.c`).
- Items with their names and texts, the map (`map.c`) with owned maps, markers and floors, the memo list
  with stills and overlays, healing as on the PC.
- Ten save files on the PC's save and load screens (save v6; older saves load), Continue picks the one
  with the most play time.

### Combat and characters

- Characters' transparent parts (hair, fringes, eyelashes: the `.mdl`'s transparent primitives) drawn
  blended after the opaque ones (0x504a50).
- James' weapons: handgun, shotgun and rifle (aim, lock-on and switching as on the PC, ammo from items),
  plank, steel pipe, great knife, chainsaw, Hyper Spray (`combat.c`); the stomp, holds with the struggle
  meter, the PC's damage values and health per difficulty.
- Every enemy and boss (`enemy.c`, `ENEMIES.md`): Lying Figures, Mannequins, nurses, creepers on floors,
  walls and ceilings (round corners), Pyramid Head's scripted encounters and fights, the Abstract Daddy,
  Eddie, the Flesh Lips, Mary, the Mandarin; regeneration, hard-mode ambushes, the PC's path search.
  Their sight and pace take the PC's light row (lit place, dark with or without the light), and every
  change of anime crossfades over 8 frames as 0x538920 mode 4 does.
- Maria as a companion (`maria.c`) and as the Born From a Wish player with her revolver and knife.
- Item pickups as on the PC: their models lie in the rooms (0x490080), `EventItemConditionCheck`
  (0x48cb20) decides which exist (35 town pickups only at night, flag 251), and in a dark room James
  needs the flashlight to take one (0x48e520) unless a room light shows it (0x507e00, `chrlight_lit`:
  the strongest light the model is drawn with over 0.1, as the drink at Wood Side's stairs). A
  port-only reach assist (`events.c`) takes the nearest pickup or Action point event within 650 units
  and 60 degrees of his facing, with no wall between, when a press meets nothing under the PC's own 400
  units and 30 degrees from 50 ahead (0x48b980); the light and height tests stay. Packs from
  before the condition was packed use a table of those pickups' flags. The item audit
  (`tests/playtest/item_audit.py`) takes every pickup in Azahar. Save points say James' line about the
  red square once in the game (flag 5, 0x48c680), not once per save point.
- The parts models swap (0x50dfc0): one right and one left hand of James' eighteen by weapon and state,
  the flashlight on his chest once he has it (0x52f6a0, in scenes 0x540d80), Maria's in Born From a Wish
  (0x549050). Packs from before the converter kept the pose index still get James' gameplay model right.

### Cutscenes, movies and sound

- All 128 in-engine cutscenes (`demo.c`, `CUTSCENES.md`): scene cameras, motion data, face morphs, scene
  lights, voices clock-synced, subtitles, chained and branching scenes, START to skip.
- Every FMV (`movie.c`, MPEG-1 through pl_mpeg and Y2R), including the endings, credits, boss movies and
  the title's attract movie; half-size movies for the Old 3DS if packed.
- Music: ADX and AIX with every layer at its gain, per-stage pages and area fades as on the PC, the
  stages' `bgm_control` (all 25, the scene and story pages and the fixed mixes at 0x8a9eb8), the
  programs' page sets and the duck under scenes; a music file that can't be read is tried again and
  named on the touch screen, as is a missing `dspfirm.cdc`; sound
  effects with the PC's tables, distance curve, doors and footsteps per floor (`SOUND.md`); BGM and SE
  volume options. Music, voices and movies are brought to one loudness per kind from the pack's
  measurements, through a peak limiter, effects up to 6 dB louder (3DS-only, `SOUND.md` "Levels").

### Screens and interface

- Every text of the port's own screens follows the language in effect (`tr()`, `UI.md` "Language");
  the item screen freezes the whole game and has the radio's switch and volume; movies play the
  stage's music and show subtitles (`MOVIES.md`).
- The PC's start-up logos, title with its logo pulse, scenario and level screens, Movie Menu, attract
  mode, game over, every setting of the PC's options screens (Bullet Adjust after a clear), regrouped
  into the port's five tabs.
- The two screens split as `UI.md` sets out: every list on the touch screen, the thing itself on top
  (the item's model and text, the chosen save file, the memo, the map), nothing drawn twice. The
  chosen setting is explained there: what it does, what each value changes, with animated drawings
  for the ones with two values (`figures.c`) and a note when another setting overrides it.
- A first run (`setup.c`, 3DS-only): after the logos, once, Camera and then Control Type side by side
  with their drawings; Control Type is skipped after Behind. The touch screen in the PC front end's look (`touchui.c`): grain, the red selection
  band, button prompts that show the bound button. The play page: the mini map with zoom, condition,
  the weapon (tap: next weapon), the healing items as quick slots, each part shown from the first
  time James needs it (3DS-only, `UI.md` "The play page"). Messages and subtitles on top
  by default. The debug page sits behind SELECT twice.

### Platform and performance

- Textures at the PC's sizes on the New 3DS and the earlier caps on the Old 3DS (`t3xcap.c`), the top
  screen supersampled 2x or 2x2 as far as the GPU has the time (`supersample.c`), and the Picture's
  soft pass on both models (`picture.c`, Display tab, Soft or Sharp), both 3DS-only; see `VISUALS.md`.
- `.cia` and `.3dsx`; New 3DS at 804 MHz with L2 and the 124 MB mode, the Old 3DS in its 64 MB mode with
  a Low quality profile and a 30 fps cap (`profile.c`, `OLD3DS.md`).
- Music decoded on its own thread (core 2 when allowed), tiles, models and sound read on worker threads,
  room changes in about 250 ms in Azahar, audio read ahead in 64 KB pieces (`PERFORMANCE.md`).
- Every Enhanced Edition fix that applies, always on (`EE_FIXES.md`); the packer reads installed EE packs
  (`tools/sh2conv/EE_PACKS.md`).
- The packer runs in Docker, natively or in the player's browser (`site/packer.html`): the same
  converters, with nothing uploaded; checked file by file against the native packer.
- Stereoscopic 3D on the top screen (`stereo.c`): while the slider is up the world is drawn once per
  eye, with the screen plane a third of the way to what the camera looks at and 11.5 px between the eyes
  for far points at the slider's top. Text, menus, fades and the grain sit at the screen plane. The
  Display tab's row 3D (`stereo3d`) is on by default; Auto picks 60 or 30 fps by the GPU's time as
  in 2D. The map is culled per eye in runs of 32 triangles, which leaves the picture as it was (2D
  frames byte-identical) and sends 3 to 6 times fewer map vertices in the town and the forest.

## Testing

Details and commands are in TESTING.md. In short:

- 2026-12-24, a night of walks, fights and doors on a New 3DS XL and in Azahar (PERFORMANCE.md has the
  numbers). In Azahar the last build passes the smoke run, and the story and boss suites 27 of 27 on both
  models; 234 rooms look the same with the GPU shortcuts on and off, but for the finest detail under the
  soft filter (TESTING.md). On the console 15 doors took 6.4 s of black in all, 37.3 before the archives. The freeze at the
  end of `hp_ele` is gone there with the hold on freed memory (`gpufree.c`), in the walk and in the run that
  forced it every time; the fight with the two Pyramid Heads (ru25) takes 8.5 ms of the GPU, 21 at most,
  where it took 17 to 22 before the shadow volumes lost the walls that cancel.
- 2026-12-23, on a New 3DS XL without a button press (`tools/console/console.py`): builds and changed
  pack files go over Wi-Fi, playtest scripts and timed scenes run and bring their logs back, and a
  crash (on the main thread, on another one, or an abort) is back in the test agent after 28 to 30 s,
  a freeze after 57 s, 30 of them the watchdog's. Started this way the game has the 124 MB mode
  (91 MB + 32 MB). `c01` passes on it.
- 2026-12-23, the merged tree in Azahar: smoke run 12 of 12; the story from New Game, the endings, the
  walk and the bosses 37 of 38, the hotel's two Pyramid Heads in god mode (`b10g`) being the one.

- 2026-12-13, sound from the PC: the music's enemy-near and low-health pages (0x515690), James'
  footstep sounds by room (0x54a9a0), levels the stage code sets (0x516640: the stairwell's and the
  hospital's siren, the labyrinth lift, room 208's clock, the clock's hands, the lift quiz's hum),
  flag 526 after the stairwell fight, the lift's gate shake and camera noise, flag 653 for a lift
  that is already down (the port set 605), the three attic voices of Born From a Wish, and loop
  points for the streamed effects that have them (converter and player). `run.py all` 38 of 38
  twice and the smoke run 12 of 12 in Azahar, with new checks for the sirens and the loops; not
  listened to and not run on a console.

- 2026-12-12, the two Pyramid Head fights against the PC: the stairwell one's exit (0x4c05e0: he goes
  on swinging at a James who stays on the stairs' side, walks down the flooded stairs through the wall
  that stopped him halfway, where the port used to walk him off whatever James did), his swings' speed
  by difficulty and endurance (0x4bebd0); the hotel pair's thrust as a line along the spear in place
  of a 46 degree arc, their run of swings ending at the blow that lands (it struck every loop, 50 a
  time), the PC's rule for when they swing (0x4bc6b0) in place of a 30 % roll, and on normal the end
  of their clock waiting for a blow (0x4bc420). The Cheats tab has 23 story points (11 new: Blue
  Creek, the stairwell's door, the hospital's 3F and basement, the Historical Society, the prison, the
  labyrinth's lift, east and north, the hotel's 1F, the otherworld hotel). Azahar only.
- 2026-12-12, two bosses and Maria against the PC, found with the boss scripts: the stairwell Pyramid
  Head leaves when his clock runs out even in the middle of a swing (0x4c0b00 only waits while he holds
  James; with James in reach he never left), the chasing one's cool-down starts when his spear meets
  Maria and not only James (0x4a6000), so he no longer thrusts again at once, and Maria gets a point of
  health back every second (0x52d280), not only half a point while tired. Azahar only.
- 2026-12-09, the fixes for the players' reports on 0.3.0, on a fresh native pack: smoke run 12 of 12
  on both the old and the new build, the teleport chain 17 of 17 (the prison and lift chapter
  included, with the battery now turning the beam off), and before/after captures of each fix
  (`.lr3ds/media`, local). A nurse beside James now leaves 2.5 s between blows where it left about
  1 s, and the red veil no longer stays up between them; the lift's maps move through the ride and
  its bottom room is drawn. Azahar only; console run pending.
- 2026-10-31, the controls: one layout on both consoles (L aim, R quick turn, the D-Pad look, next
  weapon, quick heal, map; no D-Pad walking), Quick heal (the cancel sound when it can't), the play
  page's Attack / Check hint, Look as a toggle by default, Aim and Action pressed together attacking
  as the weapon is ready, and a Controls page that ends the first run. One Button (A alone attacking
  an enemy ahead) was tried and taken out the same day: an enemy behind room 205's flashlight kept
  it from being picked up (console). Playtest scripts press game keys whatever is bound. Azahar only.
- 2026-10-31, enemy timing against the PC (`enemy.c`): the rolls and counters the PC makes once a
  call (wanders, retargets, idle noises, the communication queue, the size easing, the hit-back) now
  count the PC's 30 fps calls, so they no longer run twice as often at 60 fps; the Lying Figure spits
  at a fifth of the chance below hard when James has no rounds (0x4c4010, 0x4a6340) and its crawl grab
  lands once a pass (0x4c5800, +0x10 bit 0x200), the two causes of attacks coming back to back; the
  stand waits are the PC's whole loops (0x4c42c0, 0x4c1400, the nurse's 0x4ba000); Mannequins have
  their full health (x0.7 only for status 9, 0x4c15c0) and their own walk rate (0x4c11d0); the health
  spread covers only the kinds 0x4a5b50 spreads, with the building multipliers of 0x4a5860. Damage
  and James' attack power already matched; an adjacent Mannequin still swings about every 2.4 s, as
  on the PC. Azahar only.
- 2026-10-31, James' combat timing against the PC (`combat.c`, `move.c`): a blow that meets an
  enemy plays back only on Normal and Hard and never off a downed one (0x5350d0), from the PC's own
  rebound entries (the plank's 366 / 372, the pipe's 412 / 418, the heavy swings' and the lunge's;
  0x52fae0), so a hit recovers in 0.6 s, not 0.85; the next swing after the follow-through waits for
  its end (0x5569b0) with the Enhanced Edition's 0.3 s tap buffer; a handgun or revolver press from
  frame 9 of a shot queues the next (0x544ac0, 0x558bd0); the walk's clip rate at part tilt is the
  PC's fixed offset (0x54bd70, 0x54c0e0, the 2D movers); stamina counts 60 Hz refreshes, 10 s of
  running (0x54cf10). Movement speeds, turn rates and attack power already matched. Azahar only.
- 2026-10-31, characters keep apart (`enemy_push_apart`, clCollectCharaALL 0x525ed0) and close blows
  land (the PC's sweep from bone 0, 0x543b10); the stomp plays 11021 (0x549e20), not the pipe's
  11040. Only the Lying Figure, Mannequin, nurse and creeper have push columns (the others keep the
  port's one-sided stop; the boat is not in the push, Maria is, weight 2 as 0x53a170 gives her);
  enemy columns stand on the feet,
  not the root bone (within 70); James dying in a hold keeps radius 0 without the PC's killing-attack
  test (54, 61); the Lying Figure's hit cylinder is still the port's wider one. Azahar only.
- 2026-10-31, the lens flare (`lensflare.c`, kari_shLensFlareEffect_Draw 0x510040, shLensFlareExec
  0x511db0): round James' lamp and room 205's spot, with the PC's Lens Flare option (0xa36000, on);
  `effect/lensflare.t3x` from the packer's ui step. Port stand-ins: the lamp's visibility is a ray
  through the rooms' triangles (camray) in place of the PC's depth readback (0x511170), no flare in
  cutscenes or for the mirror's James (0x546280), and its rates follow dt. On Soft it is drawn on the
  screen after the soft pass, with no depth test (drawn into the pass's scene texture it came out as a
  dark disc on a New 3DS). The map shadow models
  (`.kg2`) and placed props cast flashlight shadows (shadows step); the barred gates of Wood Side
  throw theirs. Azahar only; console run pending.
- 2026-10-31, room 205's light (`main.c` room_spot, `LIGHTING.md`): the flashlight lying on the
  mannequin lights the back wall in place of James' beam until it is taken, lights James too, and
  casts his shadow (`hhh_jms.kg1`, the PC's pairing) and his weapon's on the wall; James' beam is the
  PC's formula (cookie, N.L, doubled, lamp on his hand, no 1.2). Compared in Azahar with the PC's
  footage of the room; console run pending.
- 2026-10-31, a door's black screen froze a New 3DS twice (Wood Side 2F hall to room 205, Soft at 2x).
  The watchdog's `stall.txt` stopped at the first frame after the room load, waiting for the GPU:
  `gpu_sync` (C3D_FrameSync) only waited for a refresh, and the hall's 18.6 ms of GPU work outlasted
  it, so the old room's buffers were freed and refilled while the GPU still drew them. `gpusync.h`
  now waits for the GPU's queue. Console run pending.
- 2026-10-30, the soft pass from a texture target, drawn with the movie's program (`VISUALS.md`): two
  versions froze a New 3DS on their first frame of Soft (Sharp played); this one keeps the frame one
  command list and draws with two vertex attributes like every other draw. Azahar with the
  console's saves and options, 2D, 3D and 2x, smoke run 12 of 12 on both models. On the console Soft
  plays; the whole filter looked out of focus there, so Soft now keeps half of it (`softness`).
- 2026-10-30, the Picture and the 2x2 step (`VISUALS.md`): the copy matches Sharp, the ladder climbs to
  2x2, 3D and the Old 3DS model run `1x soft`, smoke run 12 of 12 on both models. Azahar cannot show
  the filter (its renderer samples without filtering). Not run on a console.
- 2026-10-29, textures at the PC's sizes and the supersampling (`VISUALS.md`): smoke run 12 of 12 on both models on
  a pack converted again at the new sizes, doors within 0.1 s of the old pack's black screen on a
  5 MB/s card, the Old 3DS model drawing the new pack as it drew the old. Not run on a console.

Earlier results, as of 2026-10-18:

- Smoke run: 12 of 12 scenarios on both console models (0.1.2, rerun during the clean-up), and on a
  pack the browser packer made.
- Browser packer: the whole game in about 7 minutes with three workers in Chrome; the result matches
  the native packer's file by file within the expected encoder differences (tools/packer-web/README.md).
- Warp autotest: all 570 door and warp destinations load on both models, with textures, camera roads
  and, except the lake (which has no collision on the PC either), a floor.
- Playthrough suite (`tests/playtest/`): on 0.1.2 the teleport chain, all six endings and Born From
  a Wish pass. The walk on foot passed in full on the build before 0.1.2's console fixes (and on
  beginner, hard and extra riddle all but one step of `w10`), but on 0.1.2 it breaks in the forest in
  `w02`; see Gaps.
- Frame rate in Azahar: no frame over 33 ms after a room load in any of 229 rooms on the New 3DS model
  (60 fps target, slowest 18.9 ms) or 228 on the Old 3DS model (30 fps target).
- Real consoles: 0.1.1 ran once on a console; 0.1.2 fixes what it showed (characters too dark, cutscene
  audio stutter, left and right swapped, the flashlight button before the flashlight). Since 2026-12-23 a
  New 3DS XL runs tests by itself: every room was measured in four directions (`PERFORMANCE.md`, "On a New
  3DS XL"). Nothing has run on an original 3DS.

## Gaps

Ordered by weight. Each line names where the work starts.

### 1. Real hardware

- **Smoke and shadows flicker for single frames in a heavy fight, on the console only; cause unknown.** Ten frames in a row
  of the same moment, drawn as the game draws them (`pt compare -N`, New 3DS XL, 2026-12-24): in 67 views of the two
  Pyramid Heads (ru25) 4 of 603 frames differ from the first, in 2 views, by up to 2,544 pixels; the puff at the gun is near
  black in place of pale. In the test's plain way (`gpuopt` 0) all shadows were missing at times. The volumes sent were the same
  bit for bit in pictures with and without them. With every wall of the volumes (`gpuopt` 95) it is more frequent, 13 of 441
  frames in 3 of 49 views. Firing in a room without enemies: 1 of 1,188, by 3 pixels. Azahar never shows it. Not the cure:
  a split of the command list before the darkening quad and before the effects, so that the GPU is idle (18 of 342 frames), and
  writing back and emptying the framebuffer's caches there (a room without enemies then lost parts of its shadows).
- A New 3DS pass with `perflog`: frame and GPU time in the town, fog rooms, shadow rooms and the busiest
  hospital rooms; core 2 for audio; audio gaps; SD read and tile load times; movie decoding and the Y2R
  line nudge (TESTING.md, "On a console").
- The same on an original 3DS at 268 MHz, music and movies on core 0, and the Circle Pad Pro.
- Enemy models and stage events still load during the black frame of a room change.
- 3D: GPU time with both eyes in the fogged town and forest after the map culling and the fog's area
  budget (aim: under 24 ms, from 30 to 34 before), whether the indoor rooms hold 60, the fog's look
  in 3D against 2D, depth comfort and ghosting in the dark scenes, the barrier switching with the
  slider, and the lake light's glow (PERFORMANCE.md "3D" has the test plan).

### 2. Playthrough

- The hotel's two Pyramid Heads are only played in god mode (`b10g`): the driver's James dies in `b10`
  every time, between two spears with 300 s to last on normal. Their attack rules were checked
  against the PC on 2026-12-12 (the thrust a line, the swings ending at the blow that lands, 0x4bc6b0's
  rule for the swings), so what is left is the driver's play: it stands to shoot while they close at
  900 a second. Whether the fight is fair without god mode is for a player to say; `b10` is not in
  the boss suite for that reason. The others can be won with James' own weapons (`b02`, `b04`, `b07`,
  `b08`, `bmary`; `b04` in 12 of 12 tries, `b08` about once in 10 to 40 tries (2026-12-23), which is the driver's play).
- The easy action level and the other riddle and action combinations have never been run.
- Puzzles are solved with preset answers; the Maria escort and damage counters are set by the ending
  scripts rather than built up.

### 3. PC logic not ported or approximated

- The stages' PreDraw functions (`stagefog.c`; Stage_Data +0x34, PS2 `gfw_func`): their fog, clip,
  map lights 1 and 2 (0x47b6c0) and ambient terms are ported, with EvProgAngelaInGrave's fog (0x5a0740)
  and the town's night fog start (0x47cc50). A scan of every call to
  0x47cc10..0x47cc40 and every write to the fog and clip globals finds no other writer except
  0x5996e0 (near 100, the closet scene's slats, called by stage 9's PostDraw 0x599b30; the clip is not
  applied). The characters' lights they set (0x47adf0) and the point light counts are ported too
  (`chrlight.c`); the record's point light of 0x6000d for stages 48 to 51 is not in the pack. Not ported:
  the reflection light of demo 0x15 (0x5945d0), whose direction is only known as the scene runs.
  The stage state 0x48c9d0 (Ghidra's "RadioNoise") is ported in `stagefog.c` for them. SpecDraw is
  empty but for stage 51's clip (ported). CharaDraw_Hook (`stagefog_chara`) darkens the characters in the
  tunnel's scenes 6 and 7 (stage 5, 0x59eea0) and away from the window of Blue Creek 208/209 (stage 11,
  0x596b30, whose copy of the tunnel's rule for a scene 6 it never plays is left out). The
  draw the PC adds before the scene of stages 48 to 51 (0x441530, a black square under the tower) is
  left out: Enhanced Edition removes it from the fight, and it does not show from the stairs.
- The 2D filters (`screenfx.c`, `picture.c`; the stages' PostDraw functions and the dispatcher
  0x479840). Differences: the blur's four taps lie on a diagonal with 0x477a60's spread; the motion
  blur starts from its first frame, where the PC mixes in the last picture it was used for; it also
  ends on a change of stage; the grain goes on after the filter; room 312's glow ignores 0x47dc70
  (0x1f83df0, not understood); the slats take 0x934d94 bit 0x40 as set during a scene.
- The rain (`weather.c`, 0x4edcc0 and 0x4ee060): a line is a quad one of the 240 rows' pixels wide,
  and the floor a cluster splashes on is looked up when it starts.
- Which indoor tile is primary, and so whose light record is used (`main.c` `room_encloses`): the
  PC lights by byte 0 of the room's map list at 0x88e210 (FUN_00494ef0, room id from FUN_00494db0),
  which the pack does not carry. The port goes by the tile James stands in, and never makes primary
  a tile whose bounds hold the primary's: ru74 around ru73 (the final boss roof, which turned dark
  for good once James was placed or stepped past ru73's bounds by the fence) and ps67 around ps66,
  both extra maps of their PC room.
- The item screen's turning 3D models (`itemview.c`) are the port's own (3DS-only): the PC's item menu
  (0x475230 and all it calls, 0x46a4f0 to 0x475fa0) draws 2D icons and text only, and the game data's
  menu models (x_*.mdl) are loaded by no code. The port takes an item's model by the pickup table
  ITEM_KINDS (0x892640, read by 0x4a1f10 and 0x4a1fb0), the clock key's and the two eggs' by name
  (`stagemodels.py` ITEM_MODEL_BY_NAME), and shows the PC's icon (`main.c` draw_item_icon) for items
  without a model and for Mary's photo and letter, whose pictures change during the game.
- Controls (`move.c`, `combat.c`, `main.c`): the arms' aim pitch and the shotgun's three aim heights
  (0x535a90); 0x1fba908/0x1fba904 bit 0x40 freeing the gait mid-attack (the port keeps it for the whole attack);
  the 2D type still turns during the attacks of grips 1, 3, 7, 8 and 9, where 0x558830 does not; the 2D
  type's Camera Cuts option defaults to the port's own
  Keep Heading (0x547bf0 takes the new camera once the stick turns 30 degrees or is let go, the
  option's "PC" value; Keep Heading keeps the heading while the stick turns towards the new camera's
  way of it, and holds the old camera 0.25 s after release: `move.c`); the auto-ready distance uses the feet (the PC uses James'
  0xa0); the back-off turn reversal option (0x1dbec01). The camera's slots hold enemies only (no Maria or items) and drop dying ones at once (dead_timer 1.5 s);
  every live enemy counts as active (status bit 0x400); the look line (0x527850) is `col_clamp_ray`
  at chest height. The behind camera's rates and distances are the port's own.
- A wall's facing is tested in the ground plane against its footprint; the PC uses the full plane at
  the column's height (feet minus 50 for James), which differs only for the 17 of 11,324 pushing .cld
  walls that lean more than a degree. The playtest planner (`playnav.c`) treats walls as two-sided.
- Map transparent parts are sorted nearest first (`mapsort.c`, 0x5b4ac0). Inside a mesh they follow the
  file's order as on the PC in packs converted since 2026-12-24, the material's order in older ones. Map
  mode set 2 (0x5b2f20, alpha test off) is not modelled.
- The stages' per-frame walls (`stagewalls.c`, `clAddDynamicWall` 0x5228e0: the town's barricades and
  street ends, the forest, the lake edge and story-flag walls in fifteen stages, read from
  `events/stagewalls.bin`) and the rooms' walls stop James only from their front, as the PC's do
  (0x522b50; packs made before S3L and stagewalls.bin version 2 keep two-sided walls); the PC tests
  the previous frame's list where the port tests the current one. `clAddDynamicFloor` (0x522910) is
  ported (`col_extra_floor`); two planes in each of stage 21's lists are left out: a ledge top James
  cannot reach and a slope 25 units past its face.
- Pyramid Head behind the bars (stage 7, `enemy.c` `red_bars_glow`) has two touches of the port's
  own over the PC's light on him (ap50's red record light, ported): a red point light behind him as
  seen from the camera, which catches his outline, and a soft red haze behind him (`roomfx.c`
  `roomfx_glow`, one additive quad that the bars, walls and fog cut). Both only while he stands
  there.
- The Cheats tab (`UI.md` "Cheats": the Konami code, Infinite Ammo, Never Die, Give All Weapons,
  Story Point, Ending) is the port's own, for testing. Its ending choice overrides the result of
  `s44_ending_decision` (0x576660) rather than steering the scores it reads, and its story points are
  the playtest chain's saves (`tools/cheat_saves.py`), to be made again when the save layout changes.
- Getting James out of a place he can't leave (`main.c` `unstick_update`) is the port's own. The
  autotest's stuck scan still finds 4 at the worst frame time (ma41, and three in ca12 and ps149
  that start inside solid blocks).
- In 3D the fog's sprites are held to 3 screens of area per eye (`fog.c` `stereo_thin`, the
  `fog_fill_3d` knob): the far ones are all drawn, the large near ones each with a chance that keeps
  the total, at their alpha over that chance up to twice. On the fogged roads that is about a third
  of the area 2D draws, so the near fog is patchier and slightly thinner than in 2D. The PC draws one
  view.
- Enemy spawn conditions: `condition_ok` (`enemy.c`, the Enemy_List row test 0x48f5b0) has every code
  the PC tests (2026-12-12: 0x580 and 0x280's test of James' x, 0x200's flashlight). The two x tests
  read where James stands as the room loads (`enemy_james_at`); checked only by the chain's rooms
  (stages 36 and 44), not by eye.
- Stage 17 has no program table (`prog_hospital.c`, `{ 1, NULL }`); stage 4's program 7
  (0x59fcd0) is a trial version's end behind flag 662, which nothing sets (`prog_town.c`). Two other NULL entries are an empty function and code no
  event runs.
- Stage room code: the keep sounds of the stage code (`prog_keep_sound`) are not halved in the
  menus, and the hospital's siren is stopped once it has faded out where the PC leaves it playing
  unheard; it is also started by the stage code when a state begins inside the fight (a port
  addition for the Story Points). The lift moves its maps (ps67..ps69, 0x47d710) as the PC does; the
  behind camera's rays (`camray.c`) still test those maps where they were loaded, not where they are
  drawn.
- The characters placed in play (`npc.c`): Angela, Eddie, Laura, Maria in her cell and the day room
  bed, and Mary before the last boss are drawn where the room functions and the programs put them,
  playing their motion, with their props (Mary's letter, the pizza, Eddie's gun) and Maria waiting in
  the park. As on the PC, their handlers set no push column (James walks through them) and turn no
  head. Not ported: EvProgMaryBeforeBattle's swap between Mary and the boss during its scene
  (0x43eac0, 0x43fe30, 0x440c80, 0x574860); the port only deletes Mary when the scene ends. The letter,
  the pizza and Maria in the park need a pack of format 3 (motions 0x282b, 0x282d and 0xd4d).
- Radio (`radio.c`, 0x4a6ce0): +0x148 bit 2, one on the floor (x0.8), is read as `enemy_is_down`, not
  tracked bit by bit. By the PC's code the Abstract Daddy boss (status 6, which starts in Chase) never
  sets bit 0, so it is silent on the radio; not checked against footage. The Mannequin type 4 of
  0x4a5860 (game modes 9..13) is not made, so 0x4a8750 mode 2's arg 1 branch for it is left out.
- Enemies (`enemy.c`): creepers climbing from a wall onto the ceiling or slopes; Eddie's deepest cover
  (0x4aa800; the freezer's carcasses are not in the collision); the moths' sound stays where it began
  (0x516640). Holds assume the PC ran them at 30 fps.
- Stomping a body James killed, again and again until he walks 1000 units away (`enemy.c`
  `enemy_corpse_stompable`): the port's choice; the PC never offers a dead body (0x542a10).
- Maria (`maria.c`): the test for an enemy about is a stand-in (James' alert, within 8000), and her look
  line is at one height; appear points in streamed town tiles; being drawn behind the pause menu.
  In Born From a Wish, her hurt voice by damage state and her ground speeds from the
  PC's table. Enemy blows on her have run in no test since their attack ids pick her motion.
- Music (`bgm.c`): a skipped scene before the last battle starts the boss theme at its intro's peak and sets flag 531 (3DS-only; the PC plays on from the file's start, and its Maria ending skipped before frame 600 has a silent battle).
- The hospital elevator's radio quiz plays as a voice track over the game view.
- Cutscenes (`demo.c`): the scenes' lights go where DdsPlay (0x4a0560, 0x4a0f30) puts them, on the
  characters and the map (point lights on the characters only, as on the PC); transparent
  cluster maps are not morphed (the converter); agl_himei is a best fit. The PC picks a character's lights
  at its first bone (0x50d900), play here at the feet.
- Sound: a streamed effect
  that loops needs a pack whose sound was converted after 2026-12-12 (`SOUND.md`); a few
  unconfirmed sound labels (`ENEMIES.md`); the entry sounds of Born From a Wish are not positional.
- EvProgUseDryCell (0x586f40) spawns the creeper room's rows after the item message, where the PC
  creates them before it, and the PC's 0x148 bit 0x400 on them is not ported.
- Characters (`chr.c`): transparent triangles are sorted far to near (0x503e10); the moths, and a frame
  whose index store is full, keep the file's order. Opaque parts are
  not alpha-tested, where the PC tests above 0 (0x4ffa30), because ETC1A4 keeps only 4 bits of alpha.
- Fog sprites: the fade from centre to edge comes from the procedural texture unit instead of the
  vertex colour (the PC's 0x488a80 fan); the same image, chosen to avoid the flat white blocks consoles
  showed with Complex fog. Console confirmation pending.
- Untextured map materials (texture id 0) draw black, as the PC's empty stage-0 texture does; how the
  PC's loader resolves id 0 is assumed, not traced.
- Column collision (`.cld` columns: poles, trunks) pushes characters as 0x522de0 does; the camera does
  not test columns (clCheckHitEyeVectorBGColumn).
- The stairwell Pyramid Head's exit (`red_leave`, 0x4c05e0): on the last stretch he goes down into the
  water at 500 a second (+0x38); that +0x10 bit 1 is what lets go of the floor is assumed, its test
  was not found. The fight's end leaves out 0x4c0b00's flag bit 8.
- The hotel Pyramid Heads' thrust (`thrust_hit`, attack 55) runs along the spear (bone 36, 0x53c830,
  0x544170) at this frame's place; the PC's goes to the tip of the frame before and stops at a wall.
- The endings' stairwell collapse (0x440470) and walls (0x440ad0) are ported but untested while
  climbing; the effect task 0x4ee470 that 0x4ed6f0 frees is not ported.
- Languages: Japanese is not packed. The PC's options never offer it (0x4630c0 cycles 1..5) and its
  locale default never picks it (0x4f6cc0); its text needs about 1,800 full-width glyphs per font. The
  port's own texts (touch prompts, the tab names, the explainer's lines and the port's rows, the first
  run, the save screen's lines, the map legend) stay English; the PC's setting and value names come
  translated from the game. Not ported per language: the save screen's date order (0x44f4d0), the
  Italian and Spanish offset of its level text (0x452890), the options value column (0x463b33) and
  the UFO ending's captions (0x5785d0).
- Room effects (`roomfx.c`): only rooms 0xaa and 0x0e of the AutoPost table (0x8942c8) are ported.
  The lake's light is drawn 1000 units from the eye instead of in screen space; the sign of its spin
  and its order against the fog layer are assumed.
- The arms raised toward the locked target (`combat.c` `arm_update`, 0x535a90
  PlayerCheckBothArmsAngle): the angle, its limits, its easing and the bones it turns (0x551820, by the weapon's
  grip) are the PC's. The target's height is the middle of its hit column (the PC
  reads +0xa4, center_y), the PC's list of clip frames left out is cut to the raise, ready and shot
  states. The shotgun's three aim variants by that angle (DAT_01fbacb5, clips 251 to 266 of the
  table at 0x6cecd8, picked in 0x52fae0 PlayerCheckAnimeUpper) are ported, with no bone
  turned on top of them, as on the PC (0x551820); the port plays the turn
  between two variants whenever the variant changes (the PC's condition on DAT_01fbacb0 is not
  traced).
- The gunshot (`roomfx.c` `roomfx_gunshot`, ef_common.cpp effect types 4 and 5 from 0x4efd70): its flash
  (0x509f40) lights the map (0x47a540), and in dark rooms James (0x508060) and the beam on the others
  (0x5083f0, 0x508690; `chrlight.c`), whose light is held to 4 x the texture. The axis of
  its flame and smoke is the line from the gun's bone 0 to its muzzle, where 0x545c80 turns
  a per-grip point 500 out along the weapon's bone; the spokes' turn about it (0x4f2fd0's matrix) is
  assumed.
- Water (`water.c`): the fade to grey 70 is the GPU's fog with a table of the PC's line, where the PC
  fades per vertex (0x4d45e0, 0x4d2fe0); the Old 3DS rebuilds the water's vertices 15 times a second;
  the light override 0x945938 (0x47af80) is not read (no lake scene sets it). Flooded rooms: class 28 (room
  0x62, the well) is not ported, and the waves and splashes start at James' and Maria's place rather than at
  the foot. The step's drops and rings (0x4eb7c0) need a pack converted since 2026-12-24. The boat mask (classes 22 and 23, 0x4e0640 / 0x4e02b0) is drawn just before the lake; the order of
  the PC's Effect2 list between the two is not traced. In the boat scenes (boat1, boat2) it follows
  the scene's own boat, character 0x10b.
- The lights' gain of 1.2 over the PC's shader output (`main.c` bright_scale) is the port's, from
  0.1.2, at every Brightness Level. Movies (`movie.c`) do not get the brightness pass, which the
  PC's gamma ramp also covers.
- Shadows (`shadow.c`): the flashlight, an event's spot and the dark rooms' cutscenes cast them, and the drop
  shadows lie under everyone in lit rooms, their cutscenes included (0x5adbf0, 0x5add90). Not ported:
  the shadows James throws on himself (light kinds 1 to 3 and 8, 0x5acaf0). In the drop shadows the floor
  counts as level (the PC tilts them with it, 0x5a6ad0), and of the per-map exclusions (0x5abcd0) the
  slope test of apartment map 0x40 and prison map 0x25's 0x542e60 are left out. For other people than James
  the floor (+0xc8) is taken as 0 in scenes without a fixed one: nothing found writes it.
  Besides characters (16 a frame, sh2shd_add_char 0x5a5c70) the PC casts from up to four loaded maps'
  shadow models, the `.kg2` next to each map (0x512e40, sh2shd_add_map 0x5a4ed0, 0x5a8630), with
  per-map clip kinds and lengths (sh2shd_get_shadow_env_bg 0x5ac0a0: the 3F bars cast every
  geometry, 8000 long), and from stage-placed props with a `.kg1` (kinds 0x4xx and 0x5xx, never the
  pickups); all ported (`shadow.c`, `stagemdl.c`, `stageparts.c` for the stage code's switches).
  Not ported: the light kinds of 0x5ad1e0 for props (they take the flashlight spot like the
  enemies), and the own-light rooms other than ap42 and 312 with the flashlight off. The map volumes
  are the port's closed, depth-fail ones, started 4 units behind their face and capped at 6144
  triangles a frame; a volume that does not fit is dropped whole, and no far cap goes past the
  camera's far plane less 300 (`shadow_view`): on a console, far caps clipped there and caps cut off
  at the budget left hard dark wedges flickering over the walls of room 205 (2026-10-31). 0x5aad70's two room lights are ported (`shadow_frame`):
  room 312 (rr91) casts from far above (light kind 4, as a parallel light), ap42 with the flashlight
  off from its lamp, which has not been seen casting in Azahar. 0x5a5860 (apartments) is not ported. James'
  shadow comes from `hhh_jms.kg1` (the PC's pairing, 0x493260) with his own light (0x5acaf0): the
  drop shadow and room 205's spot are ported; the self shadows under his flashlight (kinds 1 to 3,
  0x5aa4b0, a planar volume falling under him) and the per-map overrides of 0x5acaf0 are not. Room
  205's spot casts in the port as the PC's footage shows, though 0x5a8370 read alone would clear it.
- The mansion's record spots (glb 0x10, 0x508a90) are not in the pack: `lighting.py` `chr_lights` skips them.
- Pickups (`events.c`): a stack of an item holds
  255 in the port (a byte per item in the save), where ItemGet caps it at 999, which only Bullet Adjust
  x3 reaches.
- The controls (`controls.c`, `CONTROLS.md`): one default layout for every button both consoles
  have (L aim, R quick turn, the D-Pad look, next weapon, quick heal and map; the Circle Pad alone
  moves James), where the PC binds keys of its own and its direction keys walk him; View Control
  defaults to Switch. Quick heal (D-Pad left) has no PC key, and an Action press during the raise is
  kept for the moment the weapon is ready (`s_raise_press`). The first run ends on a Controls page
  (`setup.c`), shown once to players who had made the choices before it. Analog Walk/Run runs past a
  tilt of 110 and walks again only below 95 (`move_keys`, 3DS-only: the Circle Pad's reading wanders
  at a steady tilt); the 110 itself has no PC address yet. The play page's Action prompt says Stomp
  with a downed enemy in reach, on the Aim button until Aim is held, then on Action (3DS-only).
- James' death (`combat.c` `die_range`): the PC's choice of damage motion for the killing blow is in
  the encrypted 0x56e456 (after 0x534700); the port plays the knockdown (anime 112, which ends
  standing again) from the set's fall to its last frame on the floor and holds it there, as the PC
  holds the damage motion once 0x1fbad17 is set (0x559100). Blows that hurt always play anime 121,
  where the PC chooses among 121 to 130 (122 and 123 last about 0.6 s, 121 holds him 1.2 s) inside
  the encrypted 0x534700; the v1.0 exe would show the choice. After a blow James can't be hurt
  again for a second (`s_invuln`), a timer with no PC address: 0x5350d0 shows none, and the PC's
  damage motion (0x1fbad18) may be the whole of it. The PC's busy state is ported (0x542e00,
  `combat_james_busy`): no enemy starts an attack or a grab during the damage motion or the 2 s after
  it ends (0x1fbacdc, 0x547bf0), and only a blow that starts the damage motion turns into a hold. A swing does not play back off a wall
  (0x5350d0 with +0x124 2 or 3), only off an enemy.
- Model parts (`combat_set_parts`, `demo.c`): James' left hand reads the port's states for the PC's
  upper-body ones, so walking into a wall counts as walking, being held as DAMAGE, a reload as ATTACK,
  every scene as EVENT with a non-standing motion, and the plank's two-handed frames 8..21 count from the
  start of the port's heavy swing clip; his status bit 0x8000, which also hides the flashlight, isn't
  kept. Pyramid Head's Great Knife (pose 3) follows 0x53d3d0: hidden behind the bars (status 0xc) and
  in the closet scene (sankaku), shown otherwise. Packs made before the converter kept the pose index get the parts of every
  swapping model (`lll`, `hll`, `hhl`, `hhh` James and `lxx_mar`) from a layout table.
- Options (`optmenu.c`): the PC's pages and their layout (0x461600, 0x464eb0, the panel 0x45e750)
  give way to the port's five tabs and its top-screen explainer (`UI.md` "Options"); the settings,
  their names, values and defaults are the PC's. The explainer's text, the first run (`setup.c`) and
  three rows that each stand for two settings (Walk/Run Control with the Enhanced Edition's toggle,
  Noise Effect with its PS2 style, Heavy Attack for hold to stomp and the light and heavy swings) are
  the port's.
- The map screen (`map.c`) fills the top screen's width where the PC fills its 4:3 middle, a fifth of
  the zoomed-out sheet out of sight at a time (`PROGRAMS.md` "Map screen").
- Stills fill the top screen's width where the PC shows them 4:3, losing a tenth of their height at
  the top and at the bottom; a puzzle's sprites scale with them (`PROGRAMS.md` "Pictures").

- Steam and dust (`roomfx.c`, Effect2 classes 53 to 55): the flashlight's scaling of their alpha
  (0x4ca200) is left out (both rooms are lit).
- Radio (`radio.c`): SE 10009 / 10002 for the item screen are assumed from the
  PC's tables; its switch and volume ride in slot 255 of the saved item counts (the PC has its own
  bytes for them, 0x1f7d407 / 0x1f7d408); its four loops only hold a voice while they are audible.
- Text in other languages (`i18n.c`) is the port's own wording for what the PC never had: the
  missing-game-data screen and the console debug text stay English.

### 4. Renderer features the port does not have

`VISUALS.md` orders these by what they show against their GPU cost. Reflections on the
map, 3D trees. EE_FIXES.md lists the EE options waiting
on each. The lake (Effect2 class 42, 0x4d5210) and the cemetery lake (class 43, 0x4d3c20)
surfaces are drawn (`water.c`), and so is the indoor water (classes 27 and 29 to 41: the hotel,
labyrinth, apartments, Strange Area and the final boss room, textured via 0x4d0d70 / 0x4d1a40, with
waves from James' steps). The burning stairs' flames and smoke (Effect2 classes 46 to 49 and 52) and the
lake's guiding light (class 56) are ported in `roomfx.c`, and the boat's water mask (classes 22
and 23) in `water.c`.

### 5. Smaller things

- While rowing, the lake's water sometimes goes black for about a frame on the console (reported
  2026-12-08; not seen in Azahar). Not the water's room reset (the room stays 0xe and the water
  shown over 90 s of logged rowing) and not a buffer race (the frame waits for the GPU). In Azahar a missing
  surface shows grey 70 and lost fog 56, so neither is the black. Next step: a console build that logs the water, mask and fog state on the frame it happens.
- The item screen shows the PC item menu's 2D icon (itemmenu2.tex, cut by the table at 0x7f65c0 /
  0x7f63e0 as 0x475db0 does) where an item has no 3D model, and always for Mary's photo and letter
  (3DS-only, section 3). Six items have no menu model in the game data: the photo of Mary (20, kind
  0x70c), Laura's letter (22), Angela's knife (24) and the dog, examination room and room 204 keys
  (25, 33, 44); all six have icons. The DC dropped the model table entries of the plank, the radio,
  the piece of hair, Mary's letter, the old bronze key and the revolver; the converter finds those
  by the kind each model file names (`stagemodels.py`). A pack built before 2026-12-07 has neither
  those models nor the icons, and has no `pack.txt`, so the play page asks for a new pack. Born From a Wish uses its own sheet (itemmenux.tex, 0x475fa0's table at
  0x7f6748 / 0x7f6700).
- Examine shows the PC item menu's pictures (`main.c` INV_PICS: 0x471590 cases 9 to 0xb, 0x46a850):
  the letters, the books and the birthday card page by page, the photo, keys, coins, rings and tablets
  over their own text, the coins with their other side on the extra riddle level. The PC draws the
  text of a close-up in its own place, the port in a dark band at the foot of the screen.
- Item models on the item screen drew black on a console after their first frame (2026-12-07):
  citro3d writes a light environment's registers only when it changed, not when it is bound again,
  so from the second frame the model was lit by what the room's character lights had left.
  `itemview.c` now marks its environment to be written on every draw; Azahar never showed the black,
  so this still needs a console check.
- No PC stop animations; stopping is a speed ramp-down.
- The EE packs are tested only on a synthetic copy built in the packs' layout, never on the real packs.
- The cube room's arms sit 75 units lower than the PC's added floors.

## Decomp status

- Ghidra project `~/ghproj/sh2dc`: imports named behind SecuROM, 6,620 functions, module tags, 28,104 PS2
  types (one category per source file, layouts verified: `_VC_ROAD_DATA` 128, `_CL_CLDHEADER` 372,
  `SubCharacter.pos` at +0x1C).
- Names: 30 from assert line numbers (`data/dc/ps2_assert_labels.json`), plus order alignment within files
  (`tools/align_names.py`). Alignment is only trusted between consecutive anchors: PC `vc_main.c` is
  partly reordered compared to the PS2 beta (`vcExecCamera` moved to the end).
- The work goes subsystem by subsystem, with the PC address of every ported function in a comment.
