<p align="center">
  <img src="assets/new-splash2.png" alt="Splash" width="70%">
</p>

# DX:Eternity




Built on the [DevilutionX](https://github.com/diasurgical/devilutionX) engine, **Eternity** is a Diablo expansion that does _Hellfire_ right and goes far beyond it. Instead of cutting the weird stuff out of Hellfire, it brings the good parts into vanilla Diablo. Free of bloat, it adds more variety, new visual effects and modern audio output while keeping the pace and tone of the original.

---

## Key Features


### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Closed Realm Server Closed Realm Server (in development)
A lightweight closed realm built to stop save editing, item duping, and hacked drops. Your PC handles running the game, while the server stores your characters, rolls all loot drops, syncs multiplayer, and checks for cheats in real time. <details> <summary><b>Details</b></summary>

- Characters are stored on the server
- Tracks gold and items across your inventory, stash and alts in real time to block item duping
- Drops are rolled on the server so players can't spawn or fake items
- Vendor stock and item repairs are checked and processed by the server
- Smooth gameplay up to ~200ms ping
- Flags impossible damage, unrealistic boss kill speeds and skipped dungeon levels
- Continuously tracks walking speed and position to catch teleport and desync hacks
</details>

---

### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Tristram Weather
- Ambient rain, falling snow and drifting ash particles across town
- Day & night cycle
  
<div align="center">
<img src="assets/ss-twn-rain.png" width="24%" alt="Tristram Rain"><img src="assets/ss-twn-snw.png" width="24%" alt="Tristram Snow">
</div> 

---

### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> New Dungeon Color Palettes
- New color palettes for each dungeon level, randomized from a hand-crafted pool.
- Adapted and integrated from [DevilutionXRandomizer](https://github.com/stoffelkopf/DevilutionXRandomizer) by **stoffelkopf**.

<p align="center">
<img src="assets/ss-caves1.png" width="24%" alt="Caves">
<img src="assets/ss-crypt.png" width="24%" alt="Crypt">
<img src="assets/ss-hell1.png" width="24%" alt="Hell">
</p>

---

### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Seamless Hive & Crypt
*Hellfire's* dungeons are built straight into the labirynth:
- **The Hive:** Accessible via stairway down on **Caves Level 12**
- **The Crypt:** Accessible via stairway up on **Hell Level 14**
- Cartoonish *Hellfire* monsters have been replaced with D1 counterparts while keeping their attacks and spells
- Pure vanilla Diablo I drop and affix tables
---

### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Torment Difficulty & Superior Items
- **Torment Difficulty:** Unlocked after defeating Diablo on Hell difficulty.
- **Superior Items:** Torment-exclusive, rolling 30% higher stats than magic items
---

### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> The Slayer & Monk
The cut *Hellfire* Barbarian using recolored Rogue assets, reworked as a two-handed bruiser:
- High Strength and Vitality caps, moderate Dexterity and a base Magic cap of 0
- Gains `+VIT/2` AC, plus `+STR/5` To-Hit with 2H weapons
- Gains passive +1 AC per level, +1% all res every 4 levels, and a higher hit-recovery threshold (`Lvl + (STR + VIT)/8`)
- Active Skill - **Adrenaline** (replaces Rage, details below)
- 
The **Monk** is also included, rebalanced for vanilla.

<div align="center">
<img src="assets/ss-slayer.png" width="24%" alt="Slayer">
</div>
  
<div align="center">
<img src="assets/ss-slayer.png" width="24%" alt="Slayer">
</div>

---

### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Reworked Class Skills (WiP)
Active cooldown skills with radial HUD timers. **Power and cooldown scale exponentially** with level, starting on a 10-minute cooldown and ramping past level 34 into endgame (20–25s cooldown at level 50, starting once the effect ends):
| Class | Skill | Duration / CD | Effects |
| :--- | :--- | :--- | :--- |
| **Warrior** | **Bulwark** *(Repair)* | 10s / 25s | +40% AC, +25% All Res (85% cap), -30% damage taken, reflects `2×Lvl` melee damage |
| **Rogue** | **Deadeye** *(Disarm)* | 10s / 22s | Piercing arrows, 35% crit (2× physical), +50 To-Hit, faster bow speed; traps disarm passively |
| **Sorcerer** | **Arcane Surge** *(Recharge)* | 8s / 25s | +3 All Spell Levels, -50% mana cost, faster cast, lowers monster immunities to 75% res |
| **Monk** | **Inner Focus** *(Search)* | 10s / 22s | Unarmed/staff dodge, faster attack & walk speed, life & mana leech |
| **Slayer** | **Adrenaline** *(Rage)* | 12s / 20s | `+1.5×Lvl` STR & VIT, `+1×Lvl` DEX, Faster Walk (+35%), hit-recovery immunity |

---


### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Modern Audio (via OpenAL + EFX)
- Surround sound with support for multichannel speakers and headphones (HRTF)
- Custom reverb for every dungeon

---

### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> New Uniques
**Diablo** on Hell & Torment difficulties drops these new ~~legendary~~ unique weapons (to be balanced):

| Item | Base | Stats & Mechanics |
| :--- | :--- | :--- |
| **Kadi's Fury** | Broad Sword | `+100% To Hit`, `+175% Damage`, `Fastest Attack`, `+25–50 Unresistable Lightning Damage`, `Indestructible`, `Resist All: -30%`, $\color{yellow}\text{Fastest Walk}$ |
| **Omen** | Quarter Staff | `+2 to All Spell Levels`, `+40 to Magic`, `+80 to Maximum Mana`, `Damage Reduced by 8`, `-50 to Armor Class`, `Resist All: -30%`, $\color{yellow}\text{10\\% chance on strike to unleash an apocalypse}$ |
| **Loxley** | Long War Bow | `Knocks Target Back`, `+40 to Dexterity`, `+30 to Maximum Damage`, `Steals 5% Mana (works on ranged hits)`, `-40% Light Radius`, `-50 to Maximum Life`, $\color{yellow}\text{15\\% chance to release an acid pool on hit}$ |
| **Worldbreaker** | Great Axe | `+100% To Hit`, `+200% Damage`, `+50 to Vitality`, `Fast Attack`, `Resist All: -30%`, $\color{yellow}\text{360-degree adjacent cleave; 10\\% chance for a brief Stone Curse nova}$ |
| **Serenity** | War Staff | `+100% To Hit`, `+175% Damage`, `Fastest Attack`, `+30 to Dexterity`, `Steals 5% Life`, `Resist All: -30%`, $\color{yellow}\text{15\\% chance on strike to release a Flash burst}$ |
---


### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Other Changes

- Restores randomized walking sound effects originally commented out in the 1996 Blizzard North source code
- Silences the repetitive Defiler monologue pop-ups upon entering the Hive
- Killing Diablo drops full boss loot + leaves the game open in single player
- Town shortcuts to all dungeons are unlocked from the start of a single player campaign on Nightmare and Hell
