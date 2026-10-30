# Smash Karts teardown: mechanics, feel and tech

Snapshot: 2026-10-23. Covers web build 2.16.053 (Unity 2022.3.62f2) and iOS/Android v2.16.0, during Season 22.
Purpose: R&D for an **original** game in the same genre. We copy no names, art, sounds or code.
The game mechanics described here are genre conventions.

**Source tags**

| Tag | Meaning |
|---|---|
| [OFFICIAL] | Tall Team: patch notes (the App Store version history), store copy, website, interviews |
| [PORTAL] | The Poki and CrazyGames publisher pages |
| [CLIENT] | Library and scene *names* read from files the web client serves publicly. No game logic was decompiled. |
| [WIKI] | The fan wiki; its numbers are player measurements |
| [PLAYER] | Reddit (through archive.org), store reviews, YouTube creators |

**Confirmed vs inferred:** facts carry their source tag. Anything marked *inferred* is our own reading.

**Most-used sources**
- App Store page, whose version history serves as the patch notes: https://apps.apple.com/us/app/smashkarts-io/id1473010859 (archived copies cover 2021–2024)
- Poki: https://poki.com/en/g/smash-karts
- Fan wiki: https://smash-karts.fandom.com/wiki/
- Tall Team: https://tall.team/games
- Interview with the co-founder: https://raybrowser.com/blog/interview-tall-team-co-founder-john-halloran

---

## 1. Overview

**Developer**
- Tall Team, Dublin. Co-founder John Halloran previously worked at PopCap/EA.
- The studio calls the game a "Multiplayer Online Kart Battle Arena". [OFFICIAL]

**Release history**
- Web: March/April 2020.
- iOS/Android: 13 May 2021.
- Seasons began in May 2023.

**Platforms**
- Browser: desktop and mobile, also installable as a PWA.
- Portals: Poki and CrazyGames.
- iOS and Android.
- **Not on Steam or consoles.**

**Tech stack** [CLIENT]
- **Engine:** Unity 2022.3, built to WebGL/WASM with IL2CPP.
- **Networking:** **Photon PUN 2** on Photon Cloud, over WebSocket on the web. No Fusion or Quantum.
- **Accounts and backend:** Firebase handles sign-in, the Realtime Database and Cloud Functions.
- **Payments:** Xsolla on web, Unity IAP on mobile.
- **Other libraries:** Anti-Cheat Toolkit, DOTween, Curvy Splines, Unity AI Navigation (NavMesh), Mesh Baker.

**Business model**
- Free-to-play. Ads are about 70–80% of revenue (2023). [OFFICIAL]
- Ads show on the death screen for 5–7 s, plus rewarded videos.
- In-app purchases for coins, gems and character tokens.

**Scale**
- 30M+ players by 2023.
- About 342k Discord members (2026-10-23).
- Rated 4.4 on Poki (1.5M votes) and 4.8 on iOS.

**Design pillars** [OFFICIAL, Halloran, July 2025]
- *"you can jump into a match and be on equal footing, whether you've played for one hour or five years"*
- *"No items that you buy or spin for, will ever improve your performance"*
- Skill comes from "car mechanics".
- Must run "from low-powered Chromebooks to high-end desktops".

## 2. Match structure

**Core rules**
- **Public free-for-all:** up to 8 players, **3 minutes, 1 point per smash (kill)**, most kills wins. [OFFICIAL]
- **Respawn:** about 3 s after death. [PORTAL] Respawn by pressing a key once the countdown ends; the wiki says 5–6 s in CTF.
- **Spawn shield:** a short spawn shield, which attacking does **not** cancel. [WIKI]
- **Death flow:** "You were smashed by X's Rockets" → the camera follows your killer → ad → respawn.
- **Falling off** a sky arena costs 1 point. [OFFICIAL]
- **Lava** kills instantly.

**Modes**

| Mode | Added | Rules |
|---|---|---|
| Teams | 2021 | 4v4, Red vs Blue |
| Score Target | 2021 | First to 10 solo or 20 for teams |
| Gem Collector | 2021 | First to 10 gems; you drop gems when smashed |
| Hat Holder | 2022 | The carrier is slowed and can't pick up items |
| Capture the Flag | 2022 | First to 3 captures; the carrier is slowed and can't pick up weapons |
| Arms Race | 2025 | 6 weapons in sequence |
| Kart Krusher | 2025 | One player is a ramming juggernaut |

Seasonal modes come and go. [OFFICIAL/WIKI]

**Private rooms**
- Shared by link; settings for mode, arena, weapon set, match length and 1–24 players.
- Modifiers: Big Karts, Super Speed, Low Gravity.
- No XP in private rooms.

**Bots**
- They top up public lobbies (*inferred*: to about 5 karts).
- They drive slower than players, "slow enough they do not drift", and use weapons less often. [WIKI]

**Streak call-outs**
- At 3, 5, 7, 10, 15… kills without dying.
- Multi-kill banners for rapid kills.

**End of match**
- The winner's celebration plays, then the leaderboard. [CLIENT/WIKI]

**Pace** (*inferred*): strong players reach 17–21 kills in 3 minutes, about **one kill every 9–10 s**.

## 3. Kart handling and physics feel

**Inputs** [WIKI/Drifted]
- **Four only:** throttle, brake/reverse, steer, and fire (hold to charge lobbed weapons).
- No jump, handbrake, drift or boost button.

**How it feels**
- *"smooth and fun arcade-based kart handling… no handbrake… designed to drift predictably around corners and feel super responsive… not particularly fast, they're not meant to be"* (Drifted review, 2026).
- Critics say: "too drifty… on keyboard", "karts… move too slowly".

**Drifting is emergent** (*inferred*)
- It is sideways slip from the physics, not a Mario-Kart drift-boost; no mini-turbo exists.
- Bots avoid drifting by driving slower.

**W-tapping**
- Tapping throttle turns "significantly faster" than holding it. [WIKI]
- *Inferred:* steering is sensitive to speed and throttle, and grip is lost under power.

**Reverse is a core tactic**
- Backing away from ramming buffs, reverse-firing the homing machine gun, carrying the flag home backwards.
- *Inferred:* reverse speed is about 50–70% of forward speed.

**Speed changes**
- Star about +45%, Spiky about +25% (both harder to steer).
- Flag and hat carriers are slowed. [WIKI/OFFICIAL]

**Air**
- Only from ramps, jump pads, speed ramps and drops.
- Jump pads sometimes launch karts sideways (a player complaint).
- *Inferred:* little or no air control.

**Collisions**
- Karts are solid to each other, teammates included; players complain teammates push them off the map.
- Ramming does no damage, except for ramming buffs and frozen karts, which shatter.
- Smashed karts are thrown and flipped into the air.

**Hazards**
- Lava, void edges, crushers (Toxic Towers), teleporters (Star Warp Station).
- Some decorative hazards have no hitbox.

**Camera**
- Low third-person chase camera.
- It does **not** swing round in reverse ("you can't see anything behind you").
- Follows the killer on death.

**No published handling numbers.** Measure them in private rooms if needed; see Open questions.

## 4. Weapons and power-ups

**Getting weapons**
- One random weapon per **"?" loot box** at fixed points; boxes were made easier to collect in 2022.
- No default weapon.
- No pickups while carrying the hat or flag.

**Damage**
- **Karts have about 100 HP**, with health bars in the HUD and over karts.
- **No health pickups.** Whether health regenerates is unknown.

**Rarity**
- Five tiers (Poki stars). The drop weights are unknown.

**The 12 weapons** (fan-measured numbers [WIKI])

| Weapon | Mechanism | Ammo / duration | Behaviour and damage |
|---|---|---|---|
| Machine Gun | **Homing stream**, front-mounted | ~170 rounds over 6.5 s; can't stop once firing | Locks onto the nearest enemy; damage falls with distance; about 1.2 per round, about 3 s of point-blank fire to kill. Most common. Players dislike its dominance (about 25% of round time). |
| Bullets | Straight bursts | 9 bursts × 3 | About 7 per round; spreads with range and in the air; loud |
| Rockets | Straight, 3 rockets | 3 | About 50 direct (2 kill), 10–25 splash; spread at range |
| Cannon Balls | **Lobbed, hold to throw further** | 4 | Direct hit kills; splash up to about 45, large radius |
| Nuke | Slow straight shot | 1 | Direct hit kills; victims explode in a chain; nearly silent |
| Lob-Grenuke | Thrown sticky timed bomb | 1 | Sticks to walls and ceilings; triggered by proximity (with an alarm) or the fuse; splash up to about 80 |
| Snowball Blaster | 3-shot spread | 3 | About 20 damage plus a **freeze for 2–3 s**; frozen karts shatter when hit; cancels Spiky |
| Mines | Dropped behind | 3 | 100 damage (one-shot), blink red to enemies, despawn after a while |
| Spiky-Go-Round | **Ramming buff**: 5 orbiting maces | 6 s | Contact kills; +25% speed; still vulnerable to projectiles |
| Star (Invincibility) | **Ramming buff** | 5 s | Immune to damage; contact kills; +45% speed; ignores traps |
| Fake Loot Box | Dropped trap | 1 | Looks like a box; instant kill; enemies see a yellow tint |
| Lob Sentry | **Deployable turret** | ? | Added Aug–Oct 2026; "a flying machine gun" you place |

**Counters**
- Spawn shield, Star, reversing away, snowball vs. Spiky, outrunning fuses.
- No friendly fire from your own or teammates' traps.

**Balance history** [OFFICIAL]
- Area-of-effect tweaks (2021).
- Machine-gun rebalance (2023).
- An "Anything But Machine Guns" room option (2022).
- Snowball drop-rate fixes (2025).

## 5. Arenas

About 20 arenas, rotated daily, plus CTF variants. [OFFICIAL/WIKI/CLIENT]

| Arena | Layout traits |
|---|---|
| Smash Island | Small, symmetric, central lava square. Most popular. |
| The Gravel Pit | Enclosed, inescapable |
| Steky's Speedway | Race track with ramps and an underpass; the practice map |
| Slick 'n Slide | High-diving platform, enormous slide |
| Smash Fort | Castle, moat, multiple heights, secret passage |
| Sky Arenas (Pinball / Dropzone / Showdown) | Floating, **sized by player count** (2–4 / 4–8 / 8+); falling costs a point; jump pads |
| Lava Pit | Two levels, a drop hole, three ramps; lava kills |
| Space Station(s) | Boost pads, "hyper-jumps", low ceilings that block lobbed shots; CTF across space via launch ramps |
| Snowpark, Snow Shrine | Ice islands, cavern underneath, speed-boost ramps |
| Skatepark | Ramps and grind rails |
| Boneyard Basin, The Sand Box, Kartuga | Themed islands (fossils, a giant toy garden, pirate ship) |
| Toxic Towers | Two rooftops, crushers |
| Star Warp Station | Dome with **teleporters** |

**Loot boxes**
- Single boxes at many fixed points: corners, ramps, open areas; CTF bases are ringed with them.
- Respawn time unknown.

## 6. Progression and meta

- **XP** per smash, more for killing humans. Levels reach 200 and unlock categories: hats, kart colours, celebrations, toppers, wheels.
- **Cosmetics only:**
  - Characters (from a token "claw machine" gacha), hats, kart colours, wheels, toppers, celebrations, name colours.
  - 3 saved loadouts.
- **Currencies:** coins, gems (premium), character tokens.
- **Seasons:** about 58 days, with a premium Smash Pass, spinners and seasonal leaderboards.
- **Social:**
  - Friends list and room links.
  - Region selection.
  - **No text chat.**
  - **No skill-based matchmaking** (players complain).

## 7. Controls

- **Keyboard:** W/↑ throttle, S/↓ brake then reverse, A/D or ←/→ steer, **Space** fire (hold to charge lobs). The mouse is for menus only.
- **Gamepad:** any standard controller (since 2023).
- **Touch:** pedal layout (auto-forward), joystick or steering wheel; landscape only.

## 8. Art, audio and HUD

**Art**
- Low-poly, flat or softly shaded 3D, **no outlines** (not cel-shaded).
- Saturated candy palette.
- Toy-like chunky shapes; big-headed animal and novelty drivers.
- Puffy cartoon explosions, skid marks.
- Quality is auto-detected.

**Audio**
- Every weapon sounds different (loud bullets, a silent nuke, an alarm on the grenuke).

**HUD**

| Position | Contents |
|---|---|
| Top-left | Rank ("1st / 5") and a compact leaderboard |
| Top-centre | Health bar and countdown timer |
| Top-right | XP-multiplier badge, **FPS and PING** |
| Bottom-right | Large weapon button with ammo count |
| Over each kart | Name, level and health bar |
| Messages | Kill feed, streak and multi-kill banners |

**No minimap.**

## 9. Netcode

**Confirmed** [CLIENT/PLAYER]
- **Photon PUN 2**: a relay through Photon Cloud, with **no game simulation on a server**.
- The economy runs on Firebase.
- High-ping kicks.
- Persistent **hit-registration complaints:**
  - *"I hit someone with 2/3 rockets and they survive, someone hits me with 1/3 rockets and I die… out of the visible blast radius"*
  - Two Spiky karts collide and only one dies.
  - Both players die in a trade.
- **Visible cheating:** god mode, speed hacks, invisible players. The only defences are an anti-cheat library on the client and player reports.

**Inferred**
- Each client controls its own kart.
- A "master client" runs bots, loot boxes and the timer.
- Hits are decided on the clients without lag compensation. That matches every complaint above.

---

## Design implications for our game

1. **Copy the loop, which is the heart of it:**
   - 3-minute FFA, up to 8 karts, bots fill empty seats.
   - 1 point per kill, about 3 s respawn with a spawn shield, the camera follows your killer.
   - Later modes: Teams 4v4, Score Target, CTF.
2. **The handling target:**
   - **Four inputs** (throttle, brake/reverse, steer, fire with hold-to-charge). No drift or jump buttons.
   - Slip-drift that **emerges** at speed and is predictable.
   - Steering that responds to speed and throttle.
   - A strong reverse (about 60% of forward speed); low top speed and high grip in small arenas.
   - Air only from geometry; landings that forgive (little air control, self-righting).
   - Solid kart-to-kart contact; dead karts flung and flipped.

   These need a physics model whose **lateral grip curve is an explicit tuning knob** (ADR-003).
3. **Weapons:** 100 HP. The 12 weapons reduce to **six mechanisms**, so the weapon system is data-driven over them:
   - homing stream
   - straight projectile
   - lobbed projectile with charge
   - dropped trap
   - ramming buff
   - deployable

   **Status effects:** freeze, invulnerable, speed multiplier.
4. **Arenas are data:**
   - Static geometry, kill volumes (lava, void), jump pads, boost pads, teleporters.
   - Spawn points and loot-box points, plus a navigation graph for bots.

   The physics shapes and the render meshes are built from the same definition.
5. **Netcode is our chance to beat the original.** Its top complaints (inconsistent hits, trades, cheating) are what client authority produces. A **server-authoritative** simulation (ADR-004) removes that whole class. Treat it as a deliberate selling point, not a cost.
6. **Performance class:** the original targets Chromebooks. Our bar is **60 FPS at 1080p on Intel Iris Xe** (the dev machine) with flat, soft shading and no outlines.
7. **HUD:**
   - Rank and leaderboard (top-left), health and timer (top-centre), ping and FPS (top-right), weapon and ammo (bottom-right).
   - Name and health over karts.
   - Kill feed and streak banners.
   - No minimap.
8. **Deliberately out of scope:** ads, premium currency, gacha, battle pass, cloud accounts. Progression stays local, as in HillRush: XP, levels and coin-bought **cosmetics only**, which honours the original's own "no pay-to-win" pillar.
9. **Keep the IP clean, as HillRush did:**
   - Original names for the game, weapons, arenas, characters and streak call-outs ("Smash", "Smashosaurus" and so on are theirs).
   - Original art and sound.
   - An "inspired by" credit.

## Open questions (need measurement or a decision)

1. **Handling numbers:** top and reverse speed, acceleration, turn rate. Time them in a private room if we want to match the feel; otherwise tune our own.
2. **Loot boxes:** respawn time and drop weights. These are our own design choices anyway.
3. **Health and respawn:** whether health regenerates; the exact respawn delay and spawn-shield length.
4. **Knockback:** whether non-lethal explosions push karts, and who gets the credit for knock-off kills.
5. **Lob Sentry:** its exact behaviour.
