# D8 — Crypt & Hive Vanilla Monster Palette Swaps & Custom Display Names

- **Branch:** `feature/crypt-hive-monster-variants`
- **Implementation Commit:** `7c24531fc3dcb927bd906d6a0a2df49dd2059ec7` (`7c24531`)
- **PR URL:** https://github.com/john-eternity/dx-eternity/pull/new/feature/crypt-hive-monster-variants

---

## Scope & Architecture

All overrides are **strictly client-side visual and display-name overrides** keyed off the active `leveltype` (`DTYPE_NEST` / `DTYPE_CRYPT`):

- Global `MonstersData[]` is never mutated (`sizeof(MonsterData) == 88` Guard table stride and contents unchanged).
- All 18 overrides apply exclusively to normal vanilla Diablo 1 monster replacements spawning in Hive (`DTYPE_NEST`, Levels 17–20) and Crypt (`DTYPE_CRYPT`, Levels 21–24).
- Native Hellfire/unused-art monsters (`MT_ARACHNON`, `MT_SPIDLORD`, `MT_FELLTWIN`, `MT_INVILORD`, `MT_TORCHANT`, `MT_LRDSAYTR`, `MT_BIGFALL`, `MT_SKLWING`, `MT_BONEDEMN`), `MT_GOLEM`, and unique bosses (`Hork Demon`, `The Defiler`, `Na-Krul`) are untouched.
- Vanilla dungeons (`DTYPE_TOWN`, `DTYPE_CATHEDRAL`, `DTYPE_CATACOMBS`, `DTYPE_CAVES`, `DTYPE_HELL`) remain 100% identical even after transitioning between Crypt/Hive and vanilla floors in the same session.
- Unique monster `.trn` loading (`InitTRNForUniqueMonster`), rendering (`monster.uniqueMonsterTRN`), unique missile color matching (`missile._miUniqTrans`), and unique boss names are preserved without modification.

---

## Complete Variant Mapping Table (8 Hive + 10 Crypt)

| Vanilla Monster (`_monster_id` / Base Sprite) | Dungeon | Custom Name (EN) | Custom Name (PL) | `.trn` Asset / Source |
|---|---|---|---|---|
| Illusion Weaver (`MT_UNRAV` / `sneak\sneak`) | Hive (`DTYPE_NEST`) | Acid Stalker | Kwasowy Łowca | Procedural ramp-preserving `.trn` in `Source/engine/trn.cpp` (`kDungeonMonsterVariants`) — acid/olive-green hide & sickly flesh |
| Obsidian Lord (`MT_HELLBOAR` / `rhino\rhino`) | Hive (`DTYPE_NEST`) | Chitin Charger | Chitynowy Taran | Procedural ramp-preserving `.trn` in `Source/engine/trn.cpp` (`kDungeonMonsterVariants`) — dark olive chitin, raw flesh accents & ivory tusks |
| Fire Drake (`MT_STINGER` / `snake\snake`) | Hive (`DTYPE_NEST`) | Bile Viper | Żmija Żółciowa | Procedural ramp-preserving `.trn` in `Source/engine/trn.cpp` (`kDungeonMonsterVariants`) — acid-bile green scales & bruised flesh belly |
| Blood Stone (`MT_PSYCHORB` / `magma\magma`) | Hive (`DTYPE_NEST`) | Hive Sporeling | Zarodnik Roju | Procedural ramp-preserving `.trn` in `Source/engine/trn.cpp` (`kDungeonMonsterVariants`) — pale necrotic flesh & toxic bile fissures |
| Lava Maw (`MT_HORKSPWN` / `acid\acid`) | Hive (`DTYPE_NEST`) | Flesh Maw | Krwiopaszczy | Procedural ramp-preserving `.trn` in `Source/engine/trn.cpp` (`kDungeonMonsterVariants`) — raw hive-flesh, crimson maw & acid pustules |
| Azure Drake (`MT_VENMTAIL` / `snake\snake`) | Hive (`DTYPE_NEST`) | Venom Fang | Jadowity Kieł | Procedural ramp-preserving `.trn` in `Source/engine/trn.cpp` (`kDungeonMonsterVariants`) — deep crimson chitin, amber crest & pale bone spines |
| Hell Stone (`MT_NECRMORB` / `magma\magma`) | Hive (`DTYPE_NEST`) | Blight Husk | Skorupa Zarazy | Procedural ramp-preserving `.trn` in `Source/engine/trn.cpp` (`kDungeonMonsterVariants`) — dark umber chitin husk & visceral crimson core |
| Maelstrom (`MT_LASHWORM` / `thin\thin`) | Hive (`DTYPE_NEST`) | Hive Wraith | Upiór Roju | Procedural ramp-preserving `.trn` in `Source/engine/trn.cpp` (`kDungeonMonsterVariants`) — luminous bile-green aura & pale ivory wisps |
| Bone Gasher (`MT_GRAVEDIG` / `scav\scav`) | Crypt (`DTYPE_CRYPT`) | Tomb Gnawer | Grobowy Gryzoń | Procedural ramp-preserving `.trn` in `Source/engine/trn.cpp` (`kDungeonMonsterVariants`) — spectral slate-blue hide & bleached bone highlights |
| Horror Captain (`MT_TOMBRAT` / `skelsd\sklsr`) | Crypt (`DTYPE_CRYPT`) | Crypt Warden | Strażnik Krypty | Procedural ramp-preserving `.trn` in `Source/engine/trn.cpp` (`kDungeonMonsterVariants`) — spectral frost-bone & tarnished silver steel |
| Firebat (`MT_FIREBAT` / `bat\bat`) | Crypt (`DTYPE_CRYPT`) | Cinder Wing | Skrzydło Popiołu | Procedural ramp-preserving `.trn` in `Source/engine/trn.cpp` (`kDungeonMonsterVariants`) — bleached bone-ash wings & cursed ember-gold accents |
| Counselor (`MT_LICH` / `mage\mage`) | Crypt (`DTYPE_CRYPT`) | Crypt Acolyte | Akolita Krypty | Procedural ramp-preserving `.trn` in `Source/engine/trn.cpp` (`kDungeonMonsterVariants`) — spectral sapphire robes & bone-silver trim |
| Lava Lord (`MT_CRYPTDMN` / `magma\magma`) | Crypt (`DTYPE_CRYPT`) | Obsidian Fiend | Obsydianowy Bies | Procedural ramp-preserving `.trn` in `Source/engine/trn.cpp` (`kDungeonMonsterVariants`) — charcoal-obsidian stone & spectral cyan core |
| Hellbat (`MT_HELLBAT` / `bat\bat`) | Crypt (`DTYPE_CRYPT`) | Dread Wing | Skrzydło Grozy | Procedural ramp-preserving `.trn` in `Source/engine/trn.cpp` (`kDungeonMonsterVariants`) — midnight indigo wings & cursed blood-crimson |
| Advocate (`MT_ARCHLICH` / `mage\mage`) | Crypt (`DTYPE_CRYPT`) | Tomb Lich | Grobowy Lisz | Procedural ramp-preserving `.trn` in `Source/engine/trn.cpp` (`kDungeonMonsterVariants`) — bleached bone-white robes & cursed crimson/gold trim |
| Flayed One (`MT_BICLOPS` / `fat\fat`) | Crypt (`DTYPE_CRYPT`) | Crypt Butcher | Rzeźnik Krypty | Procedural ramp-preserving `.trn` in `Source/engine/trn.cpp` (`kDungeonMonsterVariants`) — pallid corpse ash-bone & dark crimson-iron |
| Black Death (`MT_FLESTHNG` / `zombie\zombie`) | Crypt (`DTYPE_CRYPT`) | Cursed Dead | Przeklęty Zmarły | Procedural ramp-preserving `.trn` in `Source/engine/trn.cpp` (`kDungeonMonsterVariants`) — spectral frost-pallor flesh & obsidian burial shroud |
| Blood Knight (`MT_REAPER` / `black\black`) | Crypt (`DTYPE_CRYPT`) | Crypt Knight | Rycerz Krypty | Procedural ramp-preserving `.trn` in `Source/engine/trn.cpp` (`kDungeonMonsterVariants`) — bone-silver plate, spectral azure cloak & gold filigree |

### Localization Notes
- This overlay repository does not track `.po` files (translations ship in upstream `devilutionx.mpq`), so every custom name is annotated with `P_("monster", ...)` and routed through `pgettext("monster", ...)` first (honoring any `.mo`/`.gmo` catalog entry), with a built-in Polish (`pl`) fallback in `GetDungeonMonsterVariantName` (`Source/engine/trn.cpp:792-811`).

---

## Touched Files Summary

- `Source/engine/trn.hpp:11-35`: Added includes (`levels/gendung.h`, `monstdat.h`, `utils/stdcompat/string_view.hpp`) and declared `GetDungeonMonsterVariantTRN` (`:32`) and `GetDungeonMonsterVariantName` (`:33`).
- `Source/engine/trn.cpp:20-443, 778-811`: Implemented ramp-preserving 256-byte `.trn` generator (`ApplyRampMapping`, `BuildDungeonMonsterTRN`), the 18-entry `kDungeonMonsterVariants` table, cached table builder `GetDungeonMonsterVariantTables`, and `leveltype`-keyed lookup functions `GetDungeonMonsterVariantTRN` and `GetDungeonMonsterVariantName`.
- `Source/monster.h:320-325`: Changed `Monster::name()` from inline to out-of-line declaration.
- `Source/monster.cpp:26, 101-130, 3462-3466, 4845-4854`: Extracted `ApplyMonsterTRN` (also skipping unused walk animation `i == 1` for `MT_LICH`/`MT_ARCHLICH`), wired `GetDungeonMonsterVariantTRN` into `InitMonsterGFX`, and implemented `Monster::name()` checking `uniqueType != UniqueMonsterType::None` first so unique boss names are always preserved.

---

## Build, Tests & Parity Verification

- **Build & Warnings:** Full CMake + Ninja build (`RelWithDebInfo`, GCC 13.3 C++20 `-Wall -Wextra`) and strict Clang syntax/warning check (`-Wall -Wextra -Wshadow`) on all touched files passed with **zero new warnings**. `tools/sync-overlay.py --check` reported `PARITY OK (0 diffs)`.
- **Unit & Integration Tests:**
  - Dedicated D8 GoogleTest suite (`d8_monster_variants_test`, **5/5 passed**): verified all 18 EN + PL names, concise lengths, strict isolation for `DTYPE_TOWN`/`DTYPE_CATHEDRAL`/`DTYPE_CATACOMBS`/`DTYPE_CAVES`/`DTYPE_HELL`, cross-dungeon isolation, native Hellfire/boss exclusion, `.trn` mathematical invariants (`0..127` identity, `255 -> 0`, `128..254` single-ramp monotone brightness, distinct sibling pairs), `Monster::name()` level-transition round-trip and unique-boss preservation, and `static_assert(sizeof(MonsterData) == 88)`.
  - Upstream DevilutionX `ctest` suite: **209/218 passed** (0 regressions; the 9 failures are pre-existing DX:Eternity divergences in `Drlg_l3`/`Drlg_l4`, `Stores`, `Writehero`, `PackTest`/`NetPackTest`, and `Timedemo` requiring `diabdat.mpq`).
- **Zero Gameplay / Save / Closed Realm Impact Confirmed:**
  - `Source/monstdat.cpp`, `Source/monstdat.h`, `Source/loadsave.cpp`, `Source/pack.cpp`, `Source/msg.cpp`, `Source/net/*`, `Source/realm/*`, `dx-eternity-guard`, and `dx-eternity-realm` are **100% unmodified**.
  - Global `MonstersData[]` is never mutated (`sizeof(MonsterData) == 88` Guard table stride and contents unchanged).
  - Unique monster `.trn` loading (`InitTRNForUniqueMonster`), rendering (`monster.uniqueMonsterTRN`), and unique missile color matching (`missile._miUniqTrans`) remain completely untouched.
