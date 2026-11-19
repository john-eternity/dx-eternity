<p align="center">
  <img src="assets/new-splash2.png" alt="Eternity Splash" width="70%">
</p>

# DX:Eternity
Built on the [DevilutionX](https://github.com/diasurgical/devilutionX) engine, **DX:Eternity** is *Hellfire* done right: instead of cutting the weird stuff out of Hellfire, it brings the good parts into vanilla Diablo. It adds more variety, new visual effects and modern audio - free of bloat or custom assets, while keeping the pace and tone of the original.

---

## Key Features


### Closed Realm Server (in development)
A hybrid closed-realm architecture designed to eliminate save editing, item duplication and drop manipulation while maintaining low hosting overhead.
By decoupling game simulation from the realm, client hardware handles local dungeon pathfinding and rendering while the server acts as an authoritative turn relay, loot oracle, 
character vault and real-time anti-cheat auditor.
<!--
- Zero local save files. Characters persist directly into SQLite3 WAL storage, eliminating trainer and client memory modifications.
- Account stash backed by real-time gold ledgers and atomic cross-container anti-dupe checks across inventory, stash, and alternate characters.
- Server-Authoritative Drops: Monster and chest loot rolls are executed server-side via a protected RealmSecretSalt, making drop injection and spoofing impossible.
- Authoritative Shop RPCs: Vendor inventories, item repairs, and 100k stat elixirs are minted and deducted via server-side RPC validation.
- Absorbs ~200ms network jitter alongside non-blocking async drop queues to eliminate hitching over unstable internet connections.
- Server enforces strict single-hit ceilings, sustained DPS caps, boss Time-To-Kill (TTK) floors, and topological dungeon progression gates.
- Tile-Velocity Cadence Checks: Continuous movement verification audits packet timestamps against legal grid-traversal limits, instantly neutralizing teleportation and desync exploits.
- Runtime Memory Attestation: Periodic server pushes scan client RAM slices for modified core tables, hardware breakpoints, Cheat Engine hooks, and clock-skew speedhacks (>1.20x).
-->

---

###  Weather & Environmental Effects
- **Tristram**: Ambient rain, falling snow and drifting ash particles across town.
- **Interactive Ground Fog**: Volumetric mist that reacts to movement (WiP).

<p align="center"><img src="assets/ss-twn-rain.png" width="24%" alt="Tristram Rain"></p>

---

### New Dungeon Color Palettes
- Randomized color palettes for each dungeon level from a hand-crafted pool.
- Adapted and integrated from [DevilutionXRandomizer](https://github.com/stoffelkopf/DevilutionXRandomizer) by **stoffelkopf**.

<p align="center">
<img src="assets/ss-caves1.png" width="24%" alt="Caves">
<img src="assets/ss-crypt.png" width="24%" alt="Crypt">
<img src="assets/ss-hell1.png" width="24%" alt="Hell">
</p>

---


### Torment Difficulty & Superior Items
- **Torment Difficulty:** Unlocked after defeating Diablo on Hell difficulty.
- **Superior Items:** Torment-exclusive, rolling 30% higher stats than magic items.
---

### Reworked Class Skills (WiP)
Active cooldown skills with radial HUD timers. **Power and cooldown scale exponentially** with level, starting on a 10-minute cooldown and ramping past level 34 into endgame (20–25s cooldown at level 50):
| Class | Skill | Duration / CD | Effects |
| :--- | :--- | :--- | :--- |
| **Warrior** | **Bulwark** *(Repair)* | 10s / 25s | +40% AC, +25% All Res (85% cap), -30% damage taken, reflects `2×Lvl` melee damage |
| **Rogue** | **Deadeye** *(Disarm)* | 10s / 22s | Piercing arrows, 35% crit (2× physical), +50 To-Hit, faster bow speed; traps disarm passively |
| **Sorcerer** | **Arcane Surge** *(Recharge)* | 8s / 25s | +3 All Spell Levels, -50% mana cost, faster cast, lowers monster immunities to 75% res |
| **Monk** | **Inner Focus** *(Search)* | 10s / 22s | Unarmed/staff dodge, faster attack & walk speed, life & mana leech |
| **Vanguard** | **Adrenaline** *(Rage)* | 12s / 20s | `+1.5×Lvl` STR & VIT, `+1×Lvl` DEX, hit-recovery immunity |

---

### Seamless Hive & Crypt
*Hellfire's* dungeons are built straight into the labirynth:
- **The Hive:** Accessible via stairway on **Caves Level 12**.
- **The Crypt:** Accessible via stairway on **Hell Level 14**.
- Cartoonish *Hellfire* monsters have been replaced with D1 counterparts while keeping their attacks and spells.
- Pure vanilla Diablo I drop and affix tables in both dungenos.
---


### 3D Spatial Audio, EFX Dungeon Reverb & Headphone mode
- Custom reverberation for every dungeon.
- Surround sound with full support for multichannel speakers and headphones (HRTF).

---

### The Vanguard Class
Reworked from the cut *Hellfire* Barbarian using recolored Rogue assets:
- High Strength and Vitality caps, moderate Dexterity and a base Magic cap of 0.
- Can wield two-handed weapons in one hand alongside a shield.
- Without a shield: gains `+VIT/2` AC, plus `+STR/5` To-Hit with 2H weapons.
- Gains passive +1 AC per level, +1% all res every 4 levels, and a higher hit-recovery threshold (`Lvl + (STR + VIT)/8`).
- Active Skill - **Adrenaline** (replaces Rage, details above).

---

### Hell Difficulty Endgame Drop (WiP)
Diablo on Hell/Torment difficulties drops these new uniques (to be balanced):

| Item | Base | Stats & Mechanics |
| :--- | :--- | :--- |
| **Kadi's Fury** | Broad Sword | `+100% To Hit`, `+175% Damage`, `Fastest Attack`, `+25–50 Unresistable Lightning Damage`, `Indestructible`, `Resist All: -30%`, $\color{yellow}\text{Faster Walk}$ |
| **Omen** | War Staff | `+2 to All Spell Levels`, `+40 to Magic`, `+80 to Maximum Mana`, `Damage Reduced by 8`, `-50 to Armor Class`, `Resist All: -30%`, $\color{yellow}\text{10\\% chance on strike to unleash an apocalypse}$ |
| **Loxley** | Long War Bow | `Knocks Target Back`, `+40 to Dexterity`, `+30 to Maximum Damage`, `Steals 5% Mana (works on ranged hits)`, `-40% Light Radius`, `-50 to Maximum Life`, $\color{yellow}\text{15\\% chance to release an acid pool on hit}$ |
| **Worldbreaker** | Great Axe | `+100% To Hit`, `+200% Damage`, `+50 to Vitality`, `Fast Attack`, `Resist All: -30%`, `Cannot Use Shields`, $\color{yellow}\text{360-degree adjacent cleave; 10\\% chance per swing for a brief Stone Curse nova}$ |
| **Serenity** | Quarter Staff | `+100% To Hit`, `+175% Damage`, `Fastest Attack`, `+30 to Dexterity`, `Steals 5% Life`, `Resist All: -30%`, $\color{yellow}\text{15\\% chance on strike to release a Flash burst}$ |
---


## Other Gameplay & Polish Changes

- Restores randomized walking sound effects originally commented out in the 1996 Blizzard North source code.
- Silences the repetitive Defiler monologue pop-ups upon entering the Hive.
- Killing Diablo in single player drops full boss loot and leaves the game open.
- Town shortcuts to the Catacombs, Caves and Hell are unlocked from the start of a Single Player campaign.
