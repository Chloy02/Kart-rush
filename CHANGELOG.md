<!--
SPDX-FileCopyrightText: 2026 Kart Rush contributors
SPDX-License-Identifier: CC-BY-SA-4.0
-->
# Changelog

All notable changes to Kart Rush are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [1.2.0] - 2026-12-17

v1.2, what v1.1 left: a fourth arena, Lock Yard, bots that drive on through tight lanes instead of turning in them, Lava Isle's outer-road boxes, and the fixes from v1.1's review of the title and menus.

### Added

- **The modern look everywhere in the game, not just the title:** pause is a real menu (Resume, Controls, Quit to title) over the dimmed match, with a Controls page of key icons; the HUD (standings, health and timer, kill feed, weapon panel, wrecked panel, winner banner, name tags) uses the menus' rounded panels; the results screen is a standings table with your XP bar and Play again / Back to title; and the online pages (LAN list, lobby with a roster, ready badges and the arena preview, connecting, disconnected) are menu pages over the live background. All of them take Enter/Space/pad A/mouse to select and Esc/Backspace/pad B/right-click to go back. Proving Grounds' render goldens were re-recorded for the new HUD (the 3D scene is unchanged).
- **A new arena, Lock Yard** (`--arena lock-yard`), a drained canal lock yard with nothing that kills and nothing overhead:
  - an 84 m square inside a wall, with a keeper's deck in the middle, 24 m square and 3 m high, sloped gently down on every side and corner;
  - a 9 m gate tower on the deck, the arena's landmark;
  - four drained lock basins, 21 m wide and 2.5 m deep, sunk into the ground between the deck and the walls, each with a ramp across its whole width at both ends, so every basin is a lane with a way out at either end;
  - 16 loot crystals on three levels: 4 on the deck, 8 in the corner yards and one on each basin's floor; 8 spawns, two in each corner yard;
  - no lava, no drops and no hazard stripe anywhere;
  - a card on the PLAY page, a choice in the online lobby and on the dedicated server (`--arenas lock-yard`), and one of the live title's arenas.
  - Bots pass its soak at 7 of 10 seeds, and its gate seeds (R-M4-2), with no environment deaths and all 8 weapons used. `check-all.sh`'s soak step gates it with the other arenas.
- **Lava Isle's outer-road boxes:** the 4 loot crystals at the outer road's corners, held back in v1.1, are in, so it has 16.

### Changed

- **Protocol 6:** Lock Yard is a new arena id (3), so 1.2 and 1.1 don't play together. A 1.1 game is refused with a version mismatch, and a 1.1 server is not listed on the LAN.
- **Smarter bots on Lava Isle, Sky Docks and Lock Yard** (an arena opts in; Proving Grounds' bots are unchanged, byte for byte):
  - **Lane discipline:** a bot driving on in a lane with no room to U-turn (a bridge, a wharf, the outer road, a basin) and a target behind it drives on to the next place it can turn instead of a three-point turn in the lane.
  - **Leaving is kept:** a bot that backs out of a stall keeps the point it was leaving for, instead of picking one afresh part way round and turning back.
  - Over 40 seeds, Lava Isle (now with its outer-road boxes) passes its soak at 26 of 40 (23 before) and Sky Docks at 24 of 40 (19 before). Proving Grounds' soaks are byte-identical.
- **The garage swaps only your kart's model** when you change a look, with no stall on each press.
- **In a text field,** Space and Backspace only type and delete (Backspace repeats while held), and Enter and Esc only commit and cancel, whatever else is pressed in the same frame.
- **The arena cards' pictures are drawn off-screen into a texture of their own,** never read back from the window, so a covered or minimised window can't spoil them.
- **A mouse button held while you return to the title** isn't a click there.

### Known issues

- **Bots still sometimes take 5–15 s to turn round in tight spots.** Over 10 seeds, the soak passes at 5 of 10 on Lava Isle, 7 of 10 on Sky Docks and 7 of 10 on Lock Yard, against the 9 of 10 aimed for; every arena's gate seeds pass.
- The camera still does not collide with the arena, so it can sit inside Proving Grounds' bridge deck when you drive under it.

## [1.1.0] - 2026-12-17

v1.1, menus and arenas: a live title and new menus that answer Space and the mouse, then the arena research's changes: a look and music for each arena, Sky Docks as a figure-eight and a spire on Lava Isle.

### Added

- **A live title.** Behind the menu, a practice match that nobody plays: 8 bots fight on an arena other than Proving Grounds, a new one each launch, under a camera that circles the action once every 40 s. Your kart, in its garage look, turns on a gold-rimmed pedestal to the right of the menu. The match starts again on the next arena 30 s before its end, behind a 0.3 s fade, so it never reaches the results. It plays no sound but the menu's music, awards no XP, saves nothing and reads none of your input.
- **New menus over it:**
  - **The title:** PLAY (the biggest, in the accent colour, and focused), ONLINE, GARAGE, SETTINGS, CREDITS and QUIT, in a column of rounded glass panels on the left, over a darkened side and a vignette, so the text keeps its contrast over the scene. A profile chip at the top left shows your name, your level and your XP towards the next one.
  - **PLAY:** the arenas as cards, each with a picture of the arena, then the opponents, their level, the length and START. START has the focus, so Select twice from the title starts a match with the defaults.
  - **ONLINE:** Host, Join (type an address and press Enter) and the LAN list.
  - **Motion:** a page slides and fades in over 250 ms, its items staggered, and the old one out over 180 ms; the focus eases over about 100 ms. The focused item is filled with the accent, outlined, larger and bolder, so the focus is never shown by colour alone. No animation holds input back.
  - **The prompt bar** at the bottom left shows the keys, or the pad's buttons when the pad was used last.
  - Text is at least 26 px at 1080p, and every size scales with the window.
- **The mouse in the menus:** hovering an item focuses it, but only when the mouse moves, so a resting cursor never fights the keys. A click acts on release, over the item it went down on: a card picks its arena, the left or right half of a choice steps it back or on, and anywhere else selects. Right-click goes back.
- **More keys in the menus:** Space and keypad Enter select, as Enter and the pad's A do; Backspace goes back, as Esc and the pad's B do; W, A, S and D move, as the arrows, the d-pad and the stick do. Lists wrap round.
- **Reduced motion** (Settings > Video): no slides, no camera orbit and no turning kart, only fades and cuts. It is saved as `reduced_motion` in `settings.cfg`.
- **A look for each arena:** its own palette. Lava and every edge that kills, and nothing else, wear one reserved hazard stripe; outside Proving Grounds, no rail or ramp is red, orange or yellow. Lava Isle has a basalt floor and a hazard band round its pit.
- **Music:** Lava Isle's own track (E minor, 152 bpm), and a final-minute track (C minor, 168 bpm) that takes over on every arena when 60 s are left. All five tracks are composed in code and rendered at start-up.
- **Lava Isle's spire:** a 4 m square basalt spire from the pit's floor to 8 m up, the arena's landmark. It blocks the straight line across the pit from spawn to spawn, so fights curve round the lava. It stands in the lava, out of every kart's reach, and the bots' routes do not change.
- **Sky Docks as a figure-eight:**
  - two railed L-shaped wharves, 12 m wide, join the north dock to the east one and the south dock to the west one, so every dock has a second way out by road;
  - the jump pads are re-aimed across the loops: from the north dock to the west one, and from the south dock to the east one;
  - the hub's centre block is now a drivable mound, 12 m square and 1 m high;
  - the cargo blocks are gone, and their crates and barrels with them;
  - every spawn is at least 6.2 m from an open edge and 12 m from a pad's landing or a teleporter's exit, and 4 of the 8 are on the wharves, facing along them; a teleporter now sets you down 14 m short of its gate;
  - 16 loot crystals instead of 12: 4 on the hub round the mound, a safe one and a risky one at the open tip on each dock, and 2 on each wharf.
- **Gates:** Sky Docks' bot soak is gated again (ruling R-M6-6 is lifted): at seeds 1–3 its longest stuck runs are 4.52/4.48/4.08 s, with no environment deaths. Over 10 seeds it passes at 6 of 10 (4 before), with no environment death on any. Lava Isle with its spire passes at 9 of 10 seeds, and at seeds 1–3 (stuck 3.9–4.1 s). The off-screen practice runs name `--arena proving-grounds`, now that the default has moved, so every golden holds.

### Changed

- **Protocol 5:** Sky Docks' and Lava Isle's geometry changed, and every client predicts on the server's simulation, so 1.1 and 1.0 don't play together. A 1.0 game is refused with a version mismatch, and a 1.0 server is not listed on the LAN.
- **Lava Isle is the default practice arena,** on the PLAY page and for `--practice` (`--arena` defaults to `lava-isle`). Proving Grounds stays selectable as the handling field and is unchanged: its look, its goldens and its soaks are byte-identical.
- **The title's items:** Practice is now PLAY, and Host and Join are under ONLINE.
- **The Space or pad A press that starts a match** does not fire in it: fire waits until the button is let go and pressed again.
- **In a text field,** Space types a space in your name (the address takes none), and Backspace deletes instead of going back.
- **Sky Docks' navigation digest** is re-pinned for its new layout; Lava Isle's is unchanged by the spire.

### Known issues

- **On Sky Docks, bots sometimes hesitate at the wharves' corners,** where the two ways round are about as long, so its soak passes at 6 of 10 seeds against the 9 of 10 aimed for. Its gate seeds pass, and no bot drove off an edge in any seed. Steadier route choice at those corners is v1.2 work.
- **Lava Isle's outer road has no loot crystals yet.** Four were planned at its corners, but they took its soak from 9 to 7 of 10 seeds: bots that took one turned round on the 8 m road, narrower than a kart's 13.2 m U-turn. They wait for bots that turn well in corridors (v1.2).
- The camera still does not collide with the arena, so it can sit inside Proving Grounds' bridge deck when you drive under it.
- Planned for v1.2: a hazard-free multi-level arena.

## [1.0.0] - 2026-12-16

Milestone M7, release: v1.0, the first stable release. No new features: hardening for public servers, the release's evidence and the packages.

### Added

- **Hardening for public servers:**
  - **The Boomer's charge is the server's own count** of the ticks its holder has held fire, never the one a client claims: a press starts it at 1, each held tick adds one, and anything else clears it. Every client predicts it the same way. The input's charge stays on the wire, ignored, so the protocol is still 4.
  - **A dedicated server ends a match once no human is left in it** (each has gone, or sat it out for a bot) and goes back to the lobby, so players waiting there need not wait out the bots. A game host's match plays on, since the host plays.
- **A settings file the game cannot read is never written over:** the game warns, starts from the default settings, and keeps any change in Settings for that run only. A missing file is still the first run.
- **Bots on Sky Docks:**
  - **rails on the docks' near edges** beside each bridge (8 rails, 5.25 × 0.8 × 0.25 m), where a 5 m strip of dock with the void on the hub side stranded bots turning for the bridge;
  - **the slide:** near lethal ground, a bot no longer steers for an aim closer than 8 m: its pursuit point moves on along its route, so a doorway's midpoint inside the turning circle never asks for a three-point turn by the void.
  - On Sky Docks over 10 seeds, the longest stuck run fell from 6.63 s to 5.68 s and the longest loiter from 24.25 s to 16.0 s, and Lava Isle passes at 9 of 10 seeds. Proving Grounds' soaks are byte-identical.
- **`scripts/bench-render.sh`,** the render benchmark for the release, run by a maintainer at the real GPU: a release build, then 3 practice matches of 90 s on Sky Docks (the busiest arena) with 8 karts, fullscreen at 1080p with vsync off. It passes when the medians of the frame p95 and the GPU p95 are both at most 13 ms. It refuses to open a window (exit 5) without `KR_ALLOW_WINDOW=1`; `--offscreen WxH` proves it on a private Xvfb, and `--self-test` checks its verdict.
- **The `open/64-weapons` sim bench row:** the entity cap filled with v1's own weapons (every seat at every per-owner cap) in a v1 combat match. `scripts/bench-sim.sh` holds it to 150 µs at p95, as the other cap rows.
- **`correction_max_ms`** in an ENet run's harness report: the longest client pump that ran a replay, a ceiling on the worst correction's cost, reported, never gated. The netem gate at 150 ± 20 ms with 2% loss measured 1.828 ms against ADR-004's 3 ms.
- Every package (AppImage, .deb, .rpm, Flatpak, tarball, Windows zip) ships `COPYING`, `LICENSES/` and a third-party licence manifest generated by `scripts/make-licence-manifest.sh`; `build-release.sh` fails without them, and `test-packages.sh` checks them on all 9 images. The GitHub Release uses `docs/release-notes/<tag>.md` when the tag has one.

### Changed

- **A Boomer shot's charge counts from the press the server takes:** a press that arrives after its tick shortens that shot's charge by the delay.

### Known issues

- **On Sky Docks, bots occasionally take 5 to 6 s to turn round on a bridge or by the hub's centre block.** Its bot soak stays reported, not gated (ruling R-M6-6): it passes at 4 of 10 seeds, and the misses are small (stuck at most 5.68 s against 5, loiter at most 16.0 s against 15). Proving Grounds' and Lava Isle's soaks are gated.
- The camera does not collide with the arena, so it can sit inside Proving Grounds' bridge deck when you drive under it (v1.1).

## [0.7.0] - 2026-12-16

Milestone M6, content and polish: all of v1's content, playable from real menus.

### Added

- **The title menu,** where the game now starts: Practice, Host, Join, Garage, Settings, Credits and Quit, over a turntable of your kart, with the menu music and UI sounds. The arrows, Enter and Escape drive each of its pages, as do the pad's stick or d-pad, A and B.
  - **Practice setup:** the arena, 0 to 7 opponents, their level (easy, normal or hard) and the length (2, 3 or 5 minutes).
  - **Settings:** video (fullscreen, render scale 50–100% in steps of 5, vsync), audio (master, effects and music, 0–100% in steps of 10), controls and your name (1 to 16 characters, "Player" by default). A change takes effect at once and is saved.
  - **Keyboard rebinding:** two keys each for throttle, brake, steer left, steer right, fire and pause. Escape, F11 and F12 are reserved (only Pause may have Escape), and a key already bound elsewhere swaps places with the old one. The pad's buttons are shown, not rebindable.
  - **Garage:** your kart's paint, helmet topper and wheels (10 paints, 4 toppers, 3 wheel sets), each unlocked at a level from 1 to 10. Your seat's colour stays on the stripe and the helmet, so name tags and tracers still match your kart. Online, the other players see your look.
  - **Credits:** the licences of the game, its font and its libraries.
- **`--practice`** starts practice at once, without the title, and **`--arena NAME`** picks its arena: `proving-grounds` (the default), `lava-isle` or `sky-docks`. `--host` and `--join` skip the title too.
- **Two new arenas,** made for Kart Rush:
  - **Lava Isle:** a 96 m four-fold symmetric island in a lava sea, inside a rim wall, with an 18 m lava pit in the middle and a raised plateau in each corner, reached by two ramps. A low warm sun and a dusky orange sky.
  - **Sky Docks:** a railed hub and four docks with open edges over the void, joined by railed bridges. Two jump pads throw a kart from the north dock to the east one and from the south dock to the west one, and a teleporter pair joins the far ends of the west and east docks. A high white sun and a pale haze.
  - Lava and the void wreck a kart at once; with nobody to credit within 3 s, it costs you a point, as a fall always has. A fall from Sky Docks takes about 1.7 s, so a bump off the edge is credited.
  - Each new arena has 8 spawns, 12 loot crystals and its own props, from rocks and pillars to crates, barrels, buoys and lamps, drawn through ADR-001's instanced path, one draw per kind and pass.
- **Four new weapons,** so all 8 of v1's drop from the loot crystals:
  - **Boomer:** 4 shells. Hold fire to charge and let go to lob: the range runs from 8 m to 30 m over a 1 s charge. A direct hit wrecks; the blast does 45 within 4 m.
  - **Frost Blaster:** 3 shots at 45 m/s. A hit does 10 and freezes the kart for 2.5 s: a frozen kart can neither drive nor fire, and anything that hits it, a bump included, shatters it.
  - **Overdrive:** 5 s of 45% more top speed, immunity to every hit, and a touch that wrecks. Two karts in Overdrive just bounce, and Overdrive beats the Spike Ring.
  - **Sentry:** a turret dropped behind you that lives 10 s and fires a round (2 damage) every 10 ticks at the nearest enemy in sight within 25 m.
  - The kill feed names BOOMER, FROST, SENTRY, SHATTER, OVERDRIVE and LAVA, and the HUD shows the Boomer's charge.
- **v1's loot table:** Stinger 14, Tri-Rockets 18, Pocket Mines 14, Spike Ring 10, Boomer 12, Frost Blaster 12, Overdrive 8 and Sentry 12 in 100. Practice and online matches use it, from one function on both ends of the wire.
- **Bots on the new arenas and with the new weapons:**
  - each new arena gets its navmesh, with the lava, the void, the pads and the teleporters cut out of it, so bots drive round them;
  - near lava or the void, bots slow down, keep their pursuit off the edge, and turn round in three-point turns that never back over it;
  - they charge the Boomer for the range of their target, fire the Frost Blaster as they fire rockets, ram with Overdrive, drop the Sentry near a target in sight, ram a frozen kart before it thaws, and get clear of a kart in Overdrive and of an enemy turret.
- **Our own mixer** (ADR-001): one audio stream, mixed in its callback, with 8 positional engine voices, 24 effect voices and a music voice with a 0.5 s crossfade, the master, effects and music volumes, and a soft limiter. It replaces raylib's sound pool.
  - **Engines:** a synthesised engine loop for every kart, pitched by its speed and placed by its position.
  - **Effects:** every new weapon's, the jump pads', the teleporters', the lava's and the menus' sounds, all synthesised.
  - **Music:** three tracks composed in code for Kart Rush and rendered at start-up: the menu's (F major, 96 bpm), Proving Grounds' and Lava Isle's (D minor, 144 bpm), and Sky Docks' (G major, 132 bpm). The title, the practice setup and the results play the menu's.
- **XP, levels and the save:** a match gives 20 XP for finishing, 10 for each kill (at most 20) and 30 for a win, in practice and online. Level L needs 50 × L × (L − 1) XP, up to level 20.
  - **Settings** live in `~/.config/kartrush/settings.cfg` and the **profile** (XP, matches, kills, wins and your look) in `~/.local/share/kartrush/profile.sav` (with `XDG_CONFIG_HOME` and `XDG_DATA_HOME` honoured; on Windows both in `%APPDATA%\KartRush`). Both are plain `key = value` text and are written atomically.
  - **The profile survives damage:** it carries a checksum, and each save first keeps the last good file as `profile.sav.bak`. A damaged profile is restored from that backup, or else moved aside as `profile.sav.corrupt` (never over an older one) and a fresh one started. A profile from a newer version is played but never written over. On Windows a save retries for up to 0.2 s while another program holds the file.
- **Protocol 4:** the snapshot's event kind, entity kind, wreck cause and pickup weapon grow from 3 to 4 bits, for the 8 weapons and 3 new entity kinds; `Join` and every lobby slot carry the player's 4-byte kart look; and the arena table has the three arenas. The v1 gate (8 clients at 150 ± 20 ms with 2% loss, all 8 weapons from the boxes) measured a down peak of 123.2 kbps against 256 and an up peak of 36.3 kbps against 48, with every weapon used and every kind of entity sent.
- **Tools:**
  - `--sim-match --arena NAME` and `--bench-sim --bots --arena NAME` run on any arena (bots only, off Proving Grounds), and their JSON names the arena first (`"arena"`);
  - the combat report's `"weapons_ok"` says whether all 8 weapons were used.
- **Gates:**
  - `check-all.sh`'s `soak` step: the v1 combat soak must use all 8 weapons, and normal bot soaks on Lava Isle and Sky Docks (seeds 1 to 3, 2 misses fail, all 8 weapons used) join Proving Grounds' at each level. Measured: Lava Isle passes at 3 of 3 seeds (stuck 3.98/4.47/4.02 s, no environment deaths); Sky Docks is reported, not gated (ruling R-M6-6): stuck 5.50/4.32/4.33 s and no environment deaths, but loiter 16.45/24.25/13.70 s against 15, from a navmesh node that flickers at the bridge mouths, M7's first item;
  - `test-offscreen.sh`: a smoke on each new arena, a run through the title and the practice setup into a match, and a save pair, in which the second run finds the XP the first one saved;
  - unit tests for the mixer (one of them on two threads), the music's loop seams, the settings, and a missing, corrupt, truncated, old or newer profile.
- **Rule P12:** the game writes the player's files only through `core::writeFileAtomically`, no test touches the real user directories, and the off-screen runs start from wiped ones.

### Changed

- **The game opens on the title menu,** not in a match. `--practice` starts as before, and every off-screen smoke and golden passes it.
- **Protocol 4:** 0.7 and 0.6 don't play together. A 0.6 game is refused with a version mismatch, and a 0.6 server is not listed on the LAN.
- **Practice and online matches play v1's rules,** with all 8 weapons from the loot crystals. So does `--sim-match --combat`, and with it the combat soak and Proving Grounds' bot soaks. M3's four-weapon table stays the default rules, which keep every old golden.
- **Your online name** is the one in Settings unless `--name` gives another.
- **Keyboard remapping** ships in v1 (the spec had it in v1.1).
- **Sound:** every effect plays through the mixer, at the level M3 gave it.

## [0.6.0] - 2026-12-16

Milestone M5, online play.

### Added

- **Online play over ENet,** on a LAN, friend-hosted or on a dedicated server. The server is authoritative and every client predicts the whole match and rolls back, as practice already did, so a hit or a wreck agrees for everyone.
  - **`kartrush --host`:** host a match from the game, on UDP 47831. You play on the host's own server with no lag, and the others join over the network.
  - **`kartrush --join ADDRESS[:PORT]`:** join a match by address. `--join` with no address lists the matches on the LAN.
  - `--name NAME` (at most 16 characters), `--password P` (at most 32), `--port N` (default 47831; 0 hosts on any free port) and `--bind ADDR` (the address to host on, default 0.0.0.0).
  - A player who leaves mid-match leaves an idle kart. A player who arrives during a match waits in the lobby for the next one.
- **The lobby:** the 8 seats, with each player's name (sanitised by the server) and ready flag, and the bots.
  - **R** readies you. The host changes the settings with **1** (the arena), **2** (the length: 120, 180 or 300 s), **3** (bots on or off), **4** (the bots' level) and **5** (the most players).
  - The countdown starts when the first player readies: 3 s for a game host, 10 s on the dedicated server. It ends at once when every player present is ready, and stops when nobody is.
  - Bots fill the empty seats. A joiner who has not reached the match 5 s after the start is replaced by a bot, so a match always starts.
  - 13 s after the match's end (the winner, then the results) everyone is back in the lobby.
- **LAN discovery** on UDP 47830: a game host answers it, and `--join` with no address asks every second and lists each match with its name, players, arena and whether it needs a password. A reply (41 B) is never larger than the probe it answers (64 B), and a server sends at most 32 replies a second, so it can't be used to amplify an attack.
- **`kartrush-server`, the dedicated server:** a room with no host, which runs until Ctrl+C or SIGTERM.
  - `kartrush-server [--port N] [--bind ADDR] [--arenas a,b] [--max-players N] [--bots fill|N|off] [--bot-skill L] [--password P] [--match-seconds N] [--countdown N] [--name NAME] [--lan] [--discovery-port N] [--seed N] [--once] [--report FILE]`.
  - It answers LAN discovery only with `--lan`. It rotates its `--arenas`, one per match.
  - It logs to standard error, from `kartrush-server: listening on ADDRESS:PORT` on. It never logs a password.
  - Exit status: 0 after a clean stop, 2 for a usage error, 3 when the port cannot be bound, and 1 when the `--report` file cannot be written.
- **`kartrush --net-client ADDRESS[:PORT]`** (or `--net-client --host`): a headless bot client that joins a room, plays one match with a bot driving, and prints a JSON report, with digests of its confirmed events and standings. It opens no window.
- **Protocol 3:**
  - six lobby messages (`Join`, `LobbyState`, `Ready`, `Settings`, `StartMatch` and `ReturnToLobby`), and three new reasons to refuse a player (a bad password, a full lobby, and a kick);
  - Welcome carries the match's arena, combat switch and length, and the client refuses a server whose match differs from the one the lobby announced;
  - `Join`'s first 11 bytes and `Reject` never change again, so a client of another version is always told why it was refused.
- **Safety at the network boundary:**
  - decoders accept no value out of range;
  - only the host changes the settings, and only in the lobby;
  - a server compares passwords in constant time;
  - each player's packets are limited to 120 a second (bursts of 60); a packet over 1,360 B or on an unknown channel is dropped;
  - a connection that has not joined within 5 s, or that sends 100 malformed packets, is dropped;
  - a fuzz test feeds 20,000 mutated packets to every receive path.
- **The wreck hold:** a predicted wreck is shown once it is certain (every kart's input up to it is known) or the server confirms it. Until then the kart is held where it was when the wreck happened, and a wreck that does not hold is dropped unseen. In M3's combat gate (150 ± 20 ms with 2% loss) 11 of 75 shown wrecks were undone (14.7%); with the hold, none is.
- **Orientation smoothing:** a correction to a kart's rotation now blends away at the rate a position correction does (a tenth of what is left each tick). One over 60° snaps, and one under 1° is ignored.
- **The netem gate** (`net/NetemGateRealtimeTest`): 8 bot clients play over real ENet, each through a relay on 127.0.0.1 that delays, jitters and drops their datagrams. It needs no root and no container.
  - At 150 ± 20 ms with 2% loss (a 45 s match), it gates the bandwidth budgets, at most 1 visible correction per 10 s, at most 1% shown false wrecks with at least 10 wrecks, a wreck shown within 30 ticks (p95), and at least 95% of snapshots delivered.
  - At 250 ms (a 20 s match), every client stays synced and the match completes, with the confirmed events and standings agreeing and the bandwidth within budget.
- **The online gate, `scripts/test-online.sh`:** inside the Wine container, with no network, a Linux `kartrush-server` plays a match with a Linux and a Windows client, then a Linux game host with a Windows client. Every client must finish synced, with no resync, and with the same events and standings digests as its server. `check-all.sh`'s `windows` step runs it after `test-windows.sh`; `--linux-only` and `--linux-bin DIR` run the Linux half alone.
- **The host smoke** in `scripts/test-offscreen.sh` (not with `--quick`): the game hosts on 127.0.0.1, readies, plays a 20 s match and comes back to the lobby.
- **Rule P11:** tests talk to localhost only. The test binary refuses to bind, connect or send outside 127.0.0.0/8, or to broadcast; every test port is an ephemeral one; and cross-process runs happen in a container with no network.
- **Release packages:** besides the portable tarball and the Windows zip, every release now has an AppImage, a `.deb` (Debian 10+, Ubuntu 20.04+), an `.rpm` (Fedora, RHEL/AlmaLinux/Rocky 8+) and a Flatpak bundle (runtime `org.freedesktop.Platform` 25.08 from Flathub). `scripts/build-release.sh` makes them all, and `SHA256SUMS`, from the binaries it has built and tested.
- **The tarball installs:** `install.sh` puts the game in `~/.local/bin` with a menu entry and icons, for one user and without root, and `uninstall.sh` removes it.
- **Desktop integration:** the app id `io.github.kartrush.KartRush`, a menu entry, AppStream metainfo with an OARS content rating, and a purpose-made app icon (an SVG with its PNG sizes, made by `scripts/make-icons.sh`).
- **`kartrush.exe` has the icon,** in Explorer and on the game's window and taskbar button, and version information.
- **`scripts/test-packages.sh IMAGE`:** installs the Linux packages in a clean container (the `.deb` on Debian and Ubuntu, the `.rpm` on Fedora and AlmaLinux, and the tarball and AppImage everywhere), checks that both programs print their version, and validates the installed menu entry and metainfo.
- **The release workflow,** in HillRush's design: the Linux and Windows halves build in parallel, the Linux packages are tested on 9 distributions at once (Ubuntu 20.04, 22.04 and 24.04, Debian 11 and 12, Fedora 41 and 45, AlmaLinux 8, Arch), and only a `v*` tag publishes the Release, with all six packages and one `SHA256SUMS`, once every build and test has passed. A manual run builds and tests only.

### Changed

- **Protocol 3:** 0.6 and 0.5 don't play together. A 0.5 client is refused with a version mismatch.
- **`kartrush-server` is the dedicated server,** no longer a stub.
- **A false wreck now means a wreck you saw undone.** The budget is unchanged (at most 1% of shown wrecks); the wrecks the hold dropped unseen are reported as `tentative_wrecks_dropped`.
- **At most 1 visible correction per 10 s is gated** from now on, in the netem gate; earlier gates reported it.
- **`check-all.sh`'s `windows` step** also runs `test-online.sh`, so it needs the `linux` step's binaries.
- **ENet's link proof is gone:** `net/EnetTransportTest` exercises the real transport instead.
- **CI uses the current GitHub Actions** (`actions/checkout@v7`, `upload-artifact@v7`, `download-artifact@v8`, `cache@v6`), which run on Node 24.

## [0.5.0] - 2026-12-14

Milestone M4, bots.

### Added

- **Bots:** the 7 other karts in practice are now bots that fight back.
  - **Pathfinding:** they find their way round Proving Grounds on a navigation mesh, built by Recast/Detour when the match starts, kept back from walls and drops, and reduced to a graph of 395 areas with every route worked out in advance.
  - **Driving:** they follow their route, slow for turns and near edges, reverse or turn round for a point behind them, and back out when they are stuck.
  - **Combat decisions:**
    - with no weapon (or a spent one), a bot fetches the nearest loot crystal that no other unarmed kart is closer to;
    - armed, it chases the nearest enemy and uses all four weapons: the Stinger within range and straight ahead, Tri-Rockets aimed where the target will be, Pocket Mines dropped near an enemy, and the Spike Ring to ram;
    - it never fires at a kart whose shield will outlast the shot, and it drives past a target that is too close to hit, then turns on it from range.
  - **Three difficulty levels:** easy, normal (the default) and hard. They differ in reaction time, aim, how well they use each weapon, how hard they take turns, and target choice: easy bots leave you alone while another bot is still in play, neither chasing you nor dropping mines for you.
  - **They run on the match server,** as the online server will run them, and send the same inputs as a player, so practice still goes through the same prediction and rollback code as online play.
- **Game options:** `--bot-skill easy|normal|hard` sets the bots' level, and `--scripted-karts` brings back M3's idle scripted karts instead of bots.
- **The bot gates:**
  - **the bot soak:** `kartrush --sim-match --combat --bots 8 --bot-skill L --seconds 180`, a headless match of 8 bots. It fails when a bot stays within 5 m of one spot for more than 5 s, or within 12 m for more than 15 s; when bots fall out of the arena on their own more than once; when they score fewer than 2.5 kills a minute; or when any bot takes no box. `check-all.sh`'s `soak` step runs it at all three levels, each at seeds 1, 2 and 3, and fails a level when 2 or more of its 3 runs miss a budget: about 1 seed in 50 misses one by chance, so one run alone could fail the gate after a harmless change;
  - **the difficulty test:** 4 hard bots against 4 easy ones, where hard must score at least 1.5 times as many kills;
  - **the bot net gate:** one client and 7 bots at 150 ± 20 ms with 2% loss, held to the bandwidth budgets;
  - a run-twice test: the same match gives the same bot inputs, tick for tick;
  - an off-screen bots smoke in `scripts/test-offscreen.sh`: a 30 s match against 7 bots that ends in the results.
- **`kartrush --bench-sim --bots`:** the `open/bots7` row, which times the 7 bots' thinking separately from the step. `scripts/bench-sim.sh` holds it to 100 µs a tick, at p95.
- **Rule P10:** bots read the world and never step it. `scripts/check-boundaries.sh` enforces it, and the maths gate now covers the bots' code too.

### Changed

- **Practice opponents are bots by default,** at normal. `--karts N` means you and N − 1 opponents.
- **`--armed-karts` implies `--scripted-karts`:** only the scripted karts are armed.
- The off-screen goldens and the drive smoke run with `--scripted-karts`, so the goldens are not re-recorded. The real-time smoke now plays against bots.

### Fixed

Found by M4's reviews, before this release:
- a bot no longer circles a point beside it, or a target, for ever: it slows to what its steering can turn, backs up for a point inside its turning circle, and drives past a target that is too close;
- the bot soak now also catches a bot that circles in one patch of the arena, which the 5 m stuck rule missed;
- the bot soak's input figures no longer count the empty inputs after the match's end, and the bench's think gate fails when the bots stand idle;
- a bot charging with the Spike Ring keeps to the turning speed limit when it turns round;
- easy bots no longer drop Pocket Mines for you while another bot is still in play: they already never chose you as a target.

## [0.4.0] - 2026-12-08

Milestone M3, combat.

### Added

- **Combat:** practice is now a real match. Its rules run in the simulation, on the server, and every client predicts them.
  - **Four weapons, each from a loot box:**
    - the **Stinger:** a lock-on stream of 120 rounds over 6 s at the nearest enemy in front of you; once started, it can't be stopped;
    - **Tri-Rockets:** three straight rockets, one per press, each leaving the muzzle after a 0.1 s wind-up, with a direct hit and splash damage;
    - **Pocket Mines:** three mines dropped behind you, each dealing 100 damage to the first other kart that touches it, and gone after 30 s;
    - the **Spike Ring:** 6 s of higher top speed and wider turns, in which touching a kart wrecks it.
  - **Loot boxes:** 12 amber supply crystals in Proving Grounds, each back 6 s after it is taken, with a weapon from a weighted table. You can't take one while you hold a weapon, even a spent one.
  - **Health, wrecks and respawn:** 100 HP. A wrecked kart respawns after 3 s, with a 2 s shield, at the spawn farthest from its nearest enemy.
  - **Scoring:**
    - a wreck scores +1 for the kart that did the most damage in that tick;
    - a fall out of the arena scores for the last attacker within 3 s (a bump counts), and otherwise costs the faller 1 point, never below 0;
    - hits in the same tick land together, so a trade wrecks both karts and credits both.
  - **3-minute matches** (`--match-seconds N`, 10 to 600), ending with a winner banner, then the results: the standings by score, then by fewer deaths. **Enter** plays again; **Q** quits.
  - **Opponents:** the 7 scripted karts pick up boxes but never fire. `--armed-karts` makes them fire every 1.5 s.
- **The full HUD,** in the Lilita One font (SIL Open Font License 1.1, bundled with its licence):
  - a leaderboard with your rank, your HP and the match timer, and your weapon with its ammunition;
  - name tags and health bars over the karts;
  - a kill feed, and streak and multi-kill banners;
  - while you are wrecked, who wrecked you and the respawn countdown, with the camera following your killer;
  - the results table.
- **Effects:**
  - rockets, mines, the loot crystals, Stinger tracers in the shooter's colour, the shield ring and the Spike Ring;
  - particles for explosions, hit sparks, pickups, wreck smoke and respawns, drawn in one batch per frame.
- **The first sound effects:** rocket launch, explosion, mine drop, mine blast, Stinger rounds, pickup, Spike Ring, hit, wreck, respawn and the match's end.
  - They are synthesised when the game starts, and panned and faded by distance.
  - `--no-audio` plays without sound. With no audio device, the game runs silent and logs it once.
- **Protocol 2:**
  - snapshots carry a match section: every seat's score, deaths and next spawn, and the loot boxes' timers;
  - two new events, `KartWrecked` and `LootPicked`;
  - the kill feed and the score wait for the server's confirmation, and a wreck that the server overturns fades out.
- **The combat gates:**
  - rule scenarios (trades, Spike against Spike, shields, mines and their owners, the Stinger's damage, a fall after a bump), a recorded 600-tick combat determinism run, and rollback across a wreck and a respawn;
  - `kartrush --sim-match --combat [--fire-every N]`: a headless combat match. Its report adds kills, deaths, pickups, the weapons used, whether every client's confirmed wrecks, pickups and standings agree with the server's, and the false-wreck rate;
  - the combat gate: 8 clients at 150 ± 20 ms with 2% loss, firing every 15 ticks, held to that agreement and to the bandwidth budgets;
  - a 180 s combat soak in `check-all.sh`'s `soak` step, and an off-screen combat smoke in `scripts/test-offscreen.sh` (pickups, wrecks, respawns, the end and the results);
  - `kartrush --bench-sim --combat`: the step cost in a combat match, reported.
- **Rule P9:** a run started by an agent, or on a private off-screen display, never makes a sound.

### Changed

- **Practice is a combat match** (combat is on by default). Falling out of the arena wrecks your kart instead of putting it back.
- **Space fires,** as do the gamepad's A and RB. The pause overlay lists them.
- `--autodrive` also fires, once a second.
- The off-screen goldens in `tests/fixtures/render/` are re-recorded for the loot crystals and the new HUD.

### Fixed

Found by M3's reviews, before this release:
- a Stinger, a rocket or a mine no longer goes through a wall that the kart is touching;
- a wreck that the server overturns no longer shows a respawn effect;
- on the results screen, Alt + Enter only switches fullscreen: it no longer starts a new match when Alt is let go before Enter;
- each **Enter: play again** starts a match with a new seed, so the loot boxes no longer hand out the same weapons in the same order every match (the first match of a run is unchanged);
- the combat soak (`kartrush --sim-match --combat`) now fails when no kart was wrecked or no box was taken, so a match with no fighting in it can't pass.

## [0.3.0] - 2026-11-26

Milestone M2, the first playable build.

### Added

- **Practice mode, playable in a window** (`./run.sh`, or `kartrush` with no mode flag):
  - you and 7 scripted karts drive around Proving Grounds, through the local server thread and a loopback link, so practice runs the same prediction and rollback code as online play;
  - the keyboard and a gamepad (W/S, A/D or the arrows; the left stick and the triggers);
  - a low chase camera that follows the kart's facing and does not swing round when you reverse;
  - a HUD with the FPS and the ping, and a pause overlay (Esc, with Q to quit from it);
  - F11 or Alt + Enter switch fullscreen at any time.
- **The render layer** (`src/game/render`):
  - a directional shadow map with percentage-closer filtering, vertex-coloured Lambert lighting with a hemisphere term, fog and a sky, FXAA, and a render-scale setting;
  - meshes for the arena and the karts, built from the same definitions as the collision shapes, and checked against them;
  - `Gl.cpp`, the only file that calls OpenGL, with GPU timer queries and opt-in debug output.
- **Interpolated drawing:** the client draws one tick behind its newest prediction and blends corrections away, so karts and the camera move smoothly between ticks.
- **Display and test options:**
  - `--fullscreen`, `--no-vsync`, `--render-scale S` and `--karts N`;
  - `--gl-debug`, which logs the driver's debug messages;
  - `--autodrive`, which lets a scripted driver steer your kart;
  - `--seconds N`, which quits after N seconds;
  - `--frame-report FILE`.
- **The frame report:** a JSON file with the frame and GPU times (p50, p95, p99), the display and render settings, the power state and the pass rule (p95 frame time and p95 GPU time at most 13 ms). It is how the real-GPU benchmark and the M2 exit check are judged.
- **The off-screen gate:**
  - `scripts/offscreen.sh` runs the game under a private Xvfb with a scrubbed environment, so a test can never reach your display;
  - `scripts/test-offscreen.sh` is a new `check-all.sh` step: a boot run, an 8-kart drive smoke, the fullscreen and frame-report path, the window guard, and, outside `--quick`, a real-time smoke;
  - the goldens in `tests/fixtures/render/`, recorded at 640 x 360, are compared exactly on the recording renderer and within a tolerance on another;
  - `kartrush --compare-images A.png B.png` compares two screenshots and prints the difference as JSON.
- **Play-test automation** in the game: `--script FILE` (`wait`, `wait-synced`, `press`, `release`, `tap`, `screenshot`, `log`, `quit`), `--telemetry FILE`, `--screenshot-dir DIR`, `--fixed-step` (virtual time) and `--frames N`. F12 takes a screenshot.
- **Presentation rules, enforced by `scripts/check-boundaries.sh`:** the game reads the world only through the client's `const` accessors, creates no threads, and includes raylib only from `.cpp` files.
- **A window guard:** a run started by an agent on a display that is not private exits with status 5, before any window opens.

### Changed

- **`kartrush.exe` is a GUI-subsystem program.** It borrows its parent's console for a standard stream that is not redirected, so `--version` and `--help` still print.
- **`check-all.sh` has 14 steps:** the new `offscreen` step runs after `soak`.
- **Every ctest test has a 1200 s timeout,** so a hung server thread fails the gate instead of blocking it.

### Fixed

- **The client's event ledger and backward resyncs:** after the client's clock jumped back, the ledger could cancel an event and then play it again (M1's known issue N2). It no longer does.

## [0.2.0] - 2026-11-24

Milestone M1, the headless simulation and the netcode skeleton.

### Added

- **The headless deterministic simulation (`kr_sim`):**
  - the arena collision world on Jolt Physics, used as a collision library only;
  - our own kart integrator, with a swept chassis, scripted bumps and Jacobi kart-vs-kart resolution;
  - fixed-width plain state and the entity store, with its per-owner caps and eviction;
  - quantisation, with bit-exact rollback;
  - the proving-grounds scenarios (S1's) and the determinism gates, including the Linux-versus-Wine comparison.
- **The loopback netcode skeleton (`kr_net`, protocol 1):**
  - tick-tagged inputs, delta snapshots and event delivery, in a bit-level wire format with every packet at most 1,360 B;
  - the transport interface, with a loopback transport that injects latency, jitter and loss;
  - `MatchServer` on its own fixed-step thread, with a bot hook;
  - the predicted client: rollback, replay and error smoothing.
- **The M1 gates:**
  - eight scripted karts play a match through `MatchServer` and predicted clients at 150 ms with loss, within the bandwidth and correction budgets;
  - the simulation cost gate, `scripts/bench-sim.sh`;
  - the real-time server and client tests, which run only under `check-all.sh` (not `--quick`).
- **Command-line tools in `kartrush`:**
  - `--handling-test`: the handling numbers as JSON, pinned by `tests/fixtures/handling-test.json`;
  - `--sim-match`: a headless match soak with JSON statistics, run by `check-all.sh`;
  - `--bench-sim`: the simulation's step and replay timings.

## [0.1.0] - 2026-11-04

Milestone M0, foundations.

### Added

- **The project skeleton:**
  - the CMake presets `dev`, `asan`, `ci`, `release` and `mingw-release`;
  - the vendored dependencies, each pinned by SHA-256 in `third_party/README.md`: raylib 6.2, Jolt Physics 5.6.0, ENet, Recast/Detour and doctest 2.5.3;
  - the stub `kartrush` and `kartrush-server` programs, which answer `--version` and `--help`;
  - the doctest suite.
- **The core library (`kr_core`):**
  - `Vec3`, `Quat` and `Pose` maths;
  - deterministic `det::` sin, cos, atan2, acos and exp: bit-identical on Linux and Windows, and pinned by a golden-hash test;
  - the simulation's floating-point mode (`FpEnv`: flush-to-zero and denormals-are-zero);
  - a PCG32 random number generator, and FNV-1a hashing over bytes;
  - logging (`KR_LOG_*`);
  - user paths (XDG on Linux, wide-character on Windows) and atomic file writes.
- **A start-up CPU check:** a CPU without SSE4.2 or POPCNT gets a readable message instead of a crash.
- **Build pipelines:**
  - a portable Linux release build in an AlmaLinux 8 container, which needs only glibc 2.28;
  - a statically linked MinGW-w64 cross-build for Windows;
  - the test suite under Wine.
- **The quality gate `scripts/check-all.sh`:** formatting, REUSE licence compliance, sanitizer and warnings-as-errors builds, module boundaries, a libm-free and fast-math-free simulation, start-up order, shaders, and both pipelines. `scripts/test-gates.sh` is a self-test of the gates.
- **Free-software hygiene:** GPL-3.0-or-later, REUSE 3.3 compliance, the Developer Certificate of Origin, a code of conduct and a security policy.
