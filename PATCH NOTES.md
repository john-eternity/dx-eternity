## Beta v0.40 *(Dec 18, 2026)*

- Fixed an issue where normal monster unique drops could turn into boss-exclusive uniques
- Renamed the Crypt 2 Skullwing unique monster to Dreadskull
- Compact ground item icons now apply only in Filtered label mode; All mode and holding Alt now show full text labels
- Fixed Exocet/Diablo font rendering in the Lobby and Party HUD
- Worldbreaker now uses its dedicated unique artwork 
- Elixir of Magic now renders in hot pink to stand out clearly from other elixirs
- Added hero victory line upon defeating Andariel for Warrior, Rogue, Sorcerer and Slayer

## Beta v0.30 *(Dec 14, 2026)*
- Added 14 unique monsters to **The Crypt** (one for each monster type)
- Added automap opacity adjustment (`Shift + Scroll`)
- Upgraded the multiplayer Party HUD to true-color rendering and  added `H` hotkey to toggle the Party HUD on or off
- Item highlight toggle (ctrl) now cycles through 3 modes (`Off` -> `Filtered` -> `All`), where `Filtered` hides plain normal white gear 
- Added compact ground labels for potions, scrolls, books and elixirs, plus shorter gold text
- **Gillian's** menu now defaults to _Access Storage_

Back-ported from DevilutionX 1.5.5 patch:
- Prevented attacking already-dead monsters
- Fixed **Auto Refill Belt** behavior and made player **Ears** usable
- Guarded against local single-player/open-multiplayer stash corruption
- Enabled `Ctrl +  Scroll` wheel for map zoom



## Beta v0.20 *(Dec 13, 2026)*
- Overhauled **The Hive**:
  - Condensed into a single-level zone, **Defiler's Lair** (accessible via Caves Level 12), with a fixed custom palette and new abilities for the Defiler
  - The Defiler now drops 3–4 magic items (10% **Superior** chance still applies) plus an increased chance for a classic endgame unique
- Griswold's menu now defaults to **Repair equipped** when gear needs repair, otherwise **Sell items** (and moves to **Sell items** after repairing)
- Added a party HUD in the top-left showing class-colored names, locations and HP bars
- Added obstacle sliding to gamepad movement so characters no longer get stuck on corners and obstacles
- Added gamepad navigation in the Closed Realm lobby
- All five class skills now share a single activation sound
- Fixed several AI issues in the Andariel encounter

## Beta v0.10r *(Dec 10, 2026)*
- Added a Tristram Crypt entrance and a **Hell Level 15 <-> Crypt Level 4** connection to speed up double-boss runs and open up two routes
- Improved **Andariel** with a custom boss arena, a new bodyguard, Fire Resistance and immunity to Stone Curse/Stone Nova
- Upgraded **Diablo's** AI to cast Fire Bone Spirit and Guardian
- Added **Serenity**, a unique War Staff with 40% Monk cleave damage

Th new unique weapons are now split between Diablo and Andariel (Hell/Torment only):
- **Diablo** drops weapons for vanilla classes (Kadi's Fury, Loxley, Omen)
- **Andariel** drops weapons for Slayer and Monk (Worldbreaker, Serenity)
- **Smart drop weighting:** If a boss's pool includes a weapon for the killer's class, it has a 65% chance to roll that weapon over the others
- **Drop rate & bad-luck protection:** Base drop chance increased from 0.5% to **5.0%**, gaining **+2.5%** per eligible kill without a drop (resets account-wide upon any boss-unique drop)

## Beta v0.10j *(Dec 8, 2026)*
- **Andariel** replaces Na-Krul as The Crypt boss
- **New Quest - *"The Maiden of Anguish"*:** Restored unused quest, given by **Gillian**
- **Monk:** Now available!
- Converted **Quarter Staff** and **War Staff** into two-handed melee weapons with higher physical damage and Strength/Dexterity requirements instead of spell charges (no longer sold or recharged by Adria). Moved **Mindcry** and **Omen** to **Composite Staff**
- Party members can now use Town Portals to floors opened by teammates. Increased in-game idle timeout to `120` seconds
- **Crypt Level 4:** Fixed monster pool limits so melee and ranged enemies spawn reliably alongside Andariel (capped excess ranged spawns)
- Removed micro-freezes when picking up or dropping items on Closed Realm.

## Beta v0.10d *(Dec 6, 2026)*
- Reduced multiplayer micro-stutters and input hiccups
- Added quad surround upmix for Tristram weather and elevated thunder on multichannel speakers and HRTF headphones
- Added custom sword and axe swing sound effects for the **Slayer**
- Fixed HRTF muffling mono UI, speech, and 2D sound effects
- Fixed class skill icon sizes.

## Beta v0.10c *(Dec 6, 2026)*
- **Torment:** Tristram dungeon shortcuts now open by level (**Level 8** Catacombs, **Level 13** Caves, **Level 17** Hell) or when unlocked during the active session
- Improved audio stream memory handling and stability

## Beta v0.10b *(Dec 5–6, 2026)*
- Opened Tristram dungeon shortcuts for boosted characters on **Torment**

## Beta v0.10a *(Dec 5, 2026)*
- Added automatic one-way local backups for Closed Realm characters in `%appdata%\diasurgical\devilution\EternityRealmBackups` (rename to `multi_X.sv` for offline/LAN use)
- Added `launcher.exe` for automatic patching

## Beta v0.9z *(Dec 4, 2026)*
- **Closed Realm:** Server-rolled loot, anti-cheat/anti-dupe protection, server-stored characters, shared stash, and player trading
- **Hive & Crypt:** Integrated into the main labyrinth (Caves Level 12 → Hive; Hell Level 14 → Crypt), with Hellfire monsters replaced by Diablo variants
- **The Slayer:** Two-handed melee class with `+VIT/2` AC, `+STR/5` 2H To-Hit, `+1` AC/level, `+1%` All Resistances per 4 levels, higher hit recovery threshold, and **Adrenaline**
- **Reworked Class Skills:** **Bulwark** (Warrior), **Deadeye** (Rogue), **Arcane Surge** (Sorcerer), **Inner Focus** (Monk), and **Adrenaline** (Slayer)
- **Torment & Superior Items:** Unlocked at Level 33+ after killing Diablo on Hell; `10%` chance for magic items to roll **Superior** (maxed stats)
- **New Hell/Torment Diablo Uniques:** **Kadi's Fury**, **Omen**, **Loxley**, and **Worldbreaker**
- **Atmosphere & QoL:** Tristram weather (rain, snow, ash), day/night cycle, randomized dungeon palettes, surround/HRTF audio with per-dungeon reverb, persistent keybinds, *Repair Equipped* at Griswold's, full Diablo loot without closing the game, and unlocked Single Player Nightmare/Hell dungeon shortcuts

