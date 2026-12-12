<p align="center">
  <img src="assets/eternity-icon.png" alt="Splash" width="40%">
</p>




# What is Eternity?
_Eternity_ is a **Diablo** expansion built for long-term replayability, bringing the good parts of _Hellfire_ into vanilla alongside its own original content. It filters out the silly stuff and reworks what's left, keeping the original atmosphere intact.


Built on the [DevilutionX](https://github.com/diasurgical/devilutionX) engine.

---


### Installation

1. Create an `Eternity` folder and copy your [legally obtained](https://www.gog.com/en/game/diablo) `DIABDAT.MPQ`, `hellfire.mpq`, `hfmonk.mpq`, `hfmusic.mpq`, and `hfvoice.mpq` files into it.
2. Download and extract the [latest Eternity release ZIP](https://github.com/john-eternity/dx-eternity/releases/latest) into that folder and run `dx-eternity.exe`.
3. (optional) **Closed realm IP/address:** _realm.dxeternity.net_ or *89.144.32.160*
4. (optional) Use launcher.exe for easy updates and launching.
<details> <summary><b>Windows warnings</b></summary>
Windows flags this .exe because it's unsigned not because it detected malware. Removing these warnings requires a paid 
certificate. You can scan dx-eternity.exe on https://virustotal.com
before running it.

- **Windows SmartScreen ("Windows protected your PC")**  
   Click **More info** -> **Run anyway**.
   
- **Windows 11 Smart App Control**  
   Go to **Windows Security** -> **App & browser control** -> **Smart App Control settings** -> **Off**.  
   > **Warning:**  On older Windows 11 builds, turning this off is permanent unless you reset/reinstall Windows (newer 2026 Windows 11 updates allow
   > toggling it back on).
<!-- - **Missing `dx-eternity.exe` after extracting?**  
   > Windows Defender (or another antivirus) may silently quarantine unsigned .exe files on unzip. Open **Windows Security** -> **Virus & threat
   > protection** -> **Protection history**, find the file and click **Actions** -> **Restore** (or add your `Eternity` folder to exclusions).
   -->
</details>

# Features

### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Closed Realm (hybrid relay server)
Closed server built to stop save editing, duping and hacked drops. Your machine runs game, while the server rolls the loot, syncs multiplayer, checks for cheats in real time and stores the characters. <details> <summary><b>More</b></summary>

- Tracks gold and items across your inventory, stash and alts in real time to block duping
- Vendor stock and item repairs are checked and processed by the server
- Flags impossible damage, unrealistic kill speeds and skipped dungeon levels
- Continuously tracks walking speed and position to catch teleport and desync hacks
- Smooth gameplay up to ~200ms ping
- Trade system
</details>



### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Tristram Weather
- Ambient rain, falling snow and drifting ash particles across town
- Day & night cycle
  
<div align="center">
<img src="assets/ss-twn-rain.png" width="24%" alt="Tristram Rain"><img src="assets/ss-twn-snw.png" width="24%" alt="Tristram Snow">
</div> 



### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> New Dungeon Color Palettes
- New color palettes for dungeons, randomized from a hand-crafted pool.
- Adapted from [DevilutionXRandomizer](https://github.com/stoffelkopf/DevilutionXRandomizer) by **stoffelkopf**.

<p align="center">
<img src="assets/ss-pal-hell.png" width="18%" alt="Hell">
<img src="assets/ss-pal-cave.png" width="18%" alt="Cave">
<img src="assets/ss-pal-cath.png" width="18%" alt="Cathedral">
<img src="assets/ss-pal-crypt.png" width="18%" alt="Crypt">

</p>

### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Reworked Hive & Crypt + Andariel
- **Andariel** (a toxic succubus) replaces Na-Krul as the Crypt boss, complete with a restored cut quest
- **The Crypt** is accessible from both Tristram and a two-way shortcut at Hell Level 15 ↔ Crypt Level 4, giving you two routes to kill Diablo and Andariel in a single run
- The Hive has been condensed into a single-level zone, **Defiler's Lair**, with reworked visuals and new abilities for the _Defiler_, accessible via Caves Level 12
- Cartoonish *Hellfire* monsters have been replaced with new D1 variants on both dungeons

### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Torment Difficulty & Superior Items
- Torment - unlocked after defeating Diablo on Hell difficulty and reaching level 33.
- 10% chance for magic items to roll $\mathbf{\color{#FFFF64}\text{Superior}}$ (guaranteed max stats)


### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> The Slayer & Monk
$\mathbf{\color{#C41E3A}\text{Slayer}}$ is a cut *Hellfire* Barbarian using recolored Rogue model & reworked as a two-handed bruiser:
- High Strength and Vitality caps, moderate Dexterity and a base Magic cap of 0
- Gains `+VIT/2` AC, plus `+STR/5` To-Hit with 2H weapons
- Gains passive +1% all res every 4 levels, a higher hit recovery threshold (`Lvl + (STR + VIT)/8`) and `+Lvl / 4` innate AC
- Active Skill - **Adrenaline** (replaces Rage, details below)

<div align="center">
<img src="assets/ss-slayer.png" width="24%" alt="Slayer">
<img src="assets/ss-slayer2.png" width="24%" alt="Slayer">
<img src="assets/ss-slayer3.png" width="24%" alt="Slayer">
</div>
<br>

The $\mathbf{\color{#00FF98}\text{Monk}}$ is also included, rebalanced for vanilla.


### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Reworked Class Skills
Power scales with level:

| Class | Skill | Duration / CD | Effects |
| :--- | :--- | :--- | :--- |
| **Diablo** | | | |
| $\mathbf{\color{#C69B6D}\text{Warrior}}$ | **Bulwark** *(Repair)* | 10s / 25s | +35% Armor Class, +20% All Resistances (max 85%), -25% damage taken, Hit-recovery immunity |
| $\mathbf{\color{#FFF468}\text{Rogue}}$ | **Deadeye** *(Disarm)* | 10s / 25s | +40 Ranged To-Hit, Faster Attack, 20% critical strike chance, Piercing arrows, Passive trap disarming |
| $\mathbf{\color{#3FC7EB}\text{Sorcerer}}$ | **Arcane Surge** *(Recharge)* | 8s / 25s | +2 to all spell levels, Faster cast speed, reduces immunities to 75% resistance |
| $\mathbf{\color{#00FF98}\text{Monk}}$ | **Inner Focus** *(Search)* | 10s / 25s | Fastest Attack (unarmed/staff), faster walk speed, +15% dodge chance (unarmed or staff only), 35% crit (2x, unarmed/staff), 8% life leech on hit, 6% mana leech on hit |
| $\mathbf{\color{#C41E3A}\text{Slayer}}$ | **Adrenaline** *(Rage)* | 10s / 25s | +20% melee damage, faster walk speed, faster hit recovery, +5% max HP restored per melee kill |



### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Modern Audio
- Surround sound with support for multichannel speakers and headphones (HRTF)
- Custom reverb for every dungeon



### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> New Uniques
**Diablo** & **Andariel** on Hell & Torment difficulties drop these new ~~legendary~~ unique weapons:

**Diablo**

| Item | Base | Stats & Mechanics |
| :--- | :--- | :--- |
| $\mathbf{\color{#C69B6D}\text{Kadi's Fury}}$ | Broad Sword | `+100% To Hit`, `+175% Damage`, `Fastest Attack`, `+25–50 Unresistable Lightning Damage`, `Indestructible`, `Resist All: -30%`, $\color{yellow}\text{Fastest Walk}$ |
| $\mathbf{\color{#3FC7EB}\text{Omen}}$ | Composite Staff | `+2 to All Spell Levels`, `+40 to Magic`, `+80 to Maximum Mana`, `Damage Reduced by 8`, `-50 to Armor Class`, `Resist All: -30%`, $\color{yellow}\text{10\% chance on melee or spell hit to unleash an apocalypse}$ |
| $\mathbf{\color{#FFF468}\text{Loxley}}$ | Long War Bow | `Knocks Target Back`, `+40 to Dexterity`, `+30 to Maximum Damage`, `Steals 5% Mana (works on ranged hits)`, `-40% Light Radius`, `-50 to Maximum Life`, $\color{yellow}\text{15\% chance to release an acid pool on hit}$ |

**Andariel**

| Item | Base | Stats & Mechanics |
| :--- | :--- | :--- |
| $\mathbf{\color{#C41E3A}\text{Worldbreaker}}$ | Great Axe | `+100% To Hit`, `+200% Damage`, `+25 to Vitality`, `Fast Attack`, `Resist All: -30%`, $\color{yellow}\text{360-degree adjacent cleave (50\% dmg); 10\% chance for a brief Stone Curse nova}$ |
| $\mathbf{\color{#00FF98}\text{Serenity}}$ | War Staff | `+100% To Hit`, `+150% Damage`, `Faster Attack`, `+20 to Dexterity`, `Steals 5% Life`, `Resist All: -30%`, $\color{yellow}\text{Monk 3-tile staff cleave deals 40\\% damage with 0 adjacent To-Hit penalty}$ |



### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Reworked Class Skills
Power scales with level:

| Class | Skill | Duration / CD | Effects |
| :--- | :--- | :--- | :--- |
| **Diablo** | | | |
| $\mathbf{\color{#C69B6D}\text{Warrior}}$ | **Bulwark** *(Repair)* | 10s / 25s | +35% Armor Class, +20% All Resistances (max 85%), -25% damage taken, Hit-recovery immunity |
| $\mathbf{\color{#FFF468}\text{Rogue}}$ | **Deadeye** *(Disarm)* | 10s / 25s | +40 Ranged To-Hit, Faster Attack, 20% critical strike chance, Piercing arrows, Passive trap disarming |
| $\mathbf{\color{#3FC7EB}\text{Sorcerer}}$ | **Arcane Surge** *(Recharge)* | 8s / 25s | +2 to all spell levels, Faster cast speed, reduces immunities to 75% resistance |

**Andariel**
| Class | Skill | Duration / CD | Effects |
| :--- | :--- | :--- | :--- |
| $\mathbf{\color{#00FF98}\text{Monk}}$ | **Inner Focus** *(Search)* | 10s / 25s | Fastest Attack (unarmed/staff), faster walk speed, +15% dodge chance (unarmed or staff only), 35% crit (2x, unarmed/staff), 8% life leech on hit, 6% mana leech on hit |
| $\mathbf{\color{#C41E3A}\text{Slayer}}$ | **Adrenaline** *(Rage)* | 10s / 25s | +20% melee damage, faster walk speed, faster hit recovery, +5% max HP restored per melee kill |

---


### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Other Changes

- Restores randomized walking sound effects originally commented out in the 1996 Blizzard North source code
- Key binds persist between games
- 'Repair equipped' at Griswold's
- Silences the repetitive Defiler monologue upon entering the Hive
- Killing Diablo drops full boss loot + leaves the game open
- Shortcuts to dungeons are unlocked in single player on Nightmare and Hell
