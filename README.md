<p align="center">
  <img src="assets/new-splash2.png" alt="Alt Text" width="70%">
</p>

# DX:Eternity

Built on the [DevilutionX](https://github.com/diasurgical/devilutionX) engine, this project brings greater variety, enhanced visuals and modern audio to vanilla Diablo. Free of unnecessary feature bloat or custom assets, it faithfully preserves the pace and tone of the original.


---

## Key Features

### 3D Spatial Audio, EFX Dungeon Reverb & Binaural HRTF
- **OpenAL Soft + EFX Environmental Reverb:** Every dungeon features custom acoustic reverberation profiles.
- **Dynamic Wall Occlusion:** Sound sources originating behind solid dungeon geometry are dynamically muffled using EFX low-pass filtering while preserving open-air corridor travel.
- **Surround Sound & Headphone HRTF:** Native 3D positional audio with full support for multichannel speakers and binaural HRTF.

---

### Dungeon Palette Randomization
- Dynamically randomizes color palettes across dungeons.
- Adapted and integrated from [DevilutionXRandomizer](https://github.com/stoffelkopf/DevilutionXRandomizer) by **stoffelkopf**.

<p align="center">
<img src="assets/ss-caves1.png" width="24%" alt="Caves">
<img src="assets/ss-crypt.png" width="24%" alt="Crypt">
<img src="assets/ss-hell1.png" width="24%" alt="Hell">
</p>

---

### Dynamic Weather & Environmental Atmosphere
- **Tristram**: Ambient rain, falling snow and drifting ash particles across town.
- **Interactive Ground Fog**: Volumetric mist that reacts to movement (WiP).

<p align="center"><img src="assets/ss-twn-rain.png" width="24%" alt="Tristram Rain"></p>

---

### Seamless Dungeon Branches: Hive & Crypt
*Hellfire's* dungeons are built straight into the main descent:
- **The Hive:** Accessible via stairway on **Caves Level 12**.
- **The Crypt:** Accessible via stairway on **Hell Level 14**.
- Both branches utilize pure vanilla Diablo I drop and affix tables.
- Cartoonish *Hellfire* monsters have been replaced with proper, dark-fantasy D1 counterparts while keeping their aggressive attacks and  spells.

---

### New Playable Class: The Vanguard
The Vanguard is a visual reskin of the cut *Hellfire* Barbarian class, using the Rogue's character model, animations (palette-swapped) and voice lines while retaining the exact Barbarian combat mechanics:
- **Base Attributes & Scaling:** Starts with high Strength and Vitality caps, moderate Dexterity, and a base Magic cap of 0 (cannot learn spells naturally without gear boosts).
- **Frontline Weapon Mastery:** Can wield two-handed swords, axes, and maces in one hand alongside an off-hand shield, retaining full shield-blocking mechanics. Bow damage is heavily penalized.
- **Inherent Defenses:** Gains passive Armor Class scaling per level (+1 AC per level) and natural all-resistance growth (+1% all res every 4 levels).
- **Active Skill - Adrenaline (replaces Rage)**: Temporarily grants a heavy boost to Strength, Dexterity, and Vitality for 12 seconds, followed by an immediate 12-second fatigue penalty (reduced stats) during recovery.

---

### Hell Difficulty Endgame Drops
Diablo on Hell difficulty drops these three new uniques:

| Item | Base | Stats & Mechanics |
| :--- | :--- | :--- |
| **Kadi's Fury** | Broad Sword | `+100% To Hit`, `+175% Damage`, `Fastest Attack`, `+4–16 Lightning Damage`, `Faster Walk`, `Resist All: -30%`, `Indestructable` |
| **Apostate's Crook** | War Staff | `+2 to All Spell Levels`, `+40 to Magic`, `+80 to Maximum Mana`, `Damage Reduced by 8`, `-50 to Armor Class`, `Resist All: -30%` |
| **Loxley's Bend** | Long War Bow | `Knocks Target Back`, `+40 to Dexterity`, `+30 to Maximum Damage`, `Steals 5% Mana (works on ranged hits)`, `-40% Light Radius`, `-50 to Maximum Life` |

---

### Torment Difficulty & Superior Items
- **Torment Difficulty:** Unlocked after defeating Diablo on Hell difficulty.
- **Superior Items:** Torment-exclusive, rolling 30% higher stats than magic items.


## Other Gameplay & Polish Changes

- Restores randomized walking sound effects originally commented out in the 1996 Blizzard North source code.
- Silences the repetitive Defiler monologue pop-ups upon entering the Hive.
- Killing Diablo in single player drops full boss loot and leaves the game session open, allowing you to clean up unfinished quests or explore secondary dungeon branches.
- Town entrance portals to the Catacombs, Caves and Hell are unlocked from the start of a Single Player campaign.
