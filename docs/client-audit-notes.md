# DX:Eternity Closed Realm — Client Sync Notes (Server Security Audit)

This document tracks every wire protocol addition, behavioral requirement, and server-side enforcement change made during the Closed Realm Security Audit (`/misc/server-audit.md`) so the DX:Eternity client stays 100% in sync with the server.

---

## Phase 1, Point 1 (`P1P1`) — Remove Phantom Gold Allowances (`SEC-01`, `SEC-02`)

**Status:** Implemented & Verified on Server.

### What Changed on the Server
1. **Zero Phantom Gold Padding Everywhere:**
   - Removed the old `350,000g` post-kill "vendor sell allowance" from `OP_SHOP_BUY_REQ`, `OP_ITEM_REPAIR_REQ`, `OP_TRADE_SET_OFFER`, `OP_TRADE_CONFIRM`, and `OP_HERO_SAVE_REQ`.
   - Removed the old `+ 300,000g` phantom allowance from `OP_STASH_SAVE_REQ`.
   - Gold conservation is now strictly exact across the entire account:
     - **In-Game Pool:** `sessionStartGold + sessionStartStashGold + verifiedGoldDropped + verifiedGoldSold + verifiedTradeGoldReceived - verifiedGoldSpent` (plus other non-active account heroes' DB gold when validating shared Stash).
     - **Lobby Stash Save:** `existingStashGold + sum(allAccountHeroes.gold)`.
2. **Immediate Authoritative Gold Persistence:**
   - `OP_TRADE_CONFIRM` (finalized), `OP_SHOP_BUY_REQ`, `OP_ITEM_REPAIR_REQ`, and `OP_SHOP_SELL_REQ` now immediately persist gold deltas to SQLite `characters.gold` (and physical gold piles in `characters.pack_blob`), closing Alt-F4 disconnect rollbacks.
3. **New Authoritative Vendor Sell RPC (`OP_SHOP_SELL_REQ = 0x031C` / `OP_SHOP_SELL_RESP = 0x031D`):**
   - Because phantom vendor-sell padding is gone, **selling items to town vendors (Griswold / Adria / Pepin) MUST go through `OP_SHOP_SELL_REQ`** so the server retires the item's `item_ledger` row and credits the authoritative proceeds (`max(1, effectiveValue / 4)`) to `verifiedGoldSold` and the hero's SQLite gold balance.
   - Selling locally without calling `OP_SHOP_SELL_REQ` will cause the next `OP_HERO_SAVE_REQ` or `OP_STASH_SAVE_REQ` to fail with `ERR_SAVE_AUDIT_FAILED` (excess unbacked gold) and leave the sold item's ledger row unretired.

### Wire Protocol Spec (`Server/protocol/realm_protocol.hpp`)
- **Opcodes:**
  - `OP_SHOP_SELL_REQ  = 0x031C` (Client -> Server, **28 bytes**, `#pragma pack(push, 1)`)
  - `OP_SHOP_SELL_RESP = 0x031D` (Server -> Client, **20 bytes**, `#pragma pack(push, 1)`)
- **Request (`ShopSellRequestPayload`, 28 bytes):**
  - `[0..7]`   `uint64_t gameId` — active game ID
  - `[8..26]`  `PkItemStruct item` (19 bytes) — packed item being sold
  - `[27]`     `uint8_t reserved` — `0`
- **Response (`ShopSellResponsePayload`, 20 bytes):**
  - `[0..1]`   `uint16_t statusCode` — `0 = OK`, `ERR_SHOP_ITEM_INVALID`, `ERR_GAME_NOT_FOUND`, `ERR_UNAUTHORIZED`
  - `[2..3]`   `uint16_t reserved` — `0`
  - `[4..11]`  `uint64_t retiredUid` — retired `item_ledger` `item_uid` (`ConsumedOrSold`)
  - `[12..15]` `uint32_t goldEarned` — authoritative gold proceeds (`max(1, effectiveValue / 4)`)
  - `[16..19]` `int32_t  remainingGold` — updated combined verified Hero+Stash gold pool
- **Server Validation Rules on `OP_SHOP_SELL_REQ`:**
  - Player must be in Town (`currentLevel == 0`).
  - Item must pass `VerifyPackedItemIntegrity` and cannot be `IDI_GOLD`.
  - Item must have an active `InInventoryOrStash` row in `item_ledger` owned by the hero (or another hero on the same account for stash-withdrawn items), which is atomically transitioned to `ConsumedOrSold`.
  - Proceeds are `max(1, (item._iIdentified ? item._iIvalue : item._ivalue) / 4)`.
- **Client Action Required:**
  - Wire Griswold / Adria / Pepin sell actions in Closed Realm mode to send `OP_SHOP_SELL_REQ (0x031C)` before removing the item from inventory and crediting `resp.goldEarned` gold piles.
  - If `resp.statusCode != OK`, abort the local sell and show a status message instead of modifying local inventory/gold.
  - Note: Selling normal stock potions/scrolls (which have no `item_ledger` row unless bought via `OP_SHOP_BUY_REQ`) will be rejected by `OP_SHOP_SELL_REQ` unless they have an owned ledger row; do not credit local gold if `OP_SHOP_SELL_REQ` fails.

---

## Phase 1, Point 2 (`P1P2`) — Block `CF_TOWN` Forgery (`SEC-03`)

**Status:** Implemented & Verified on Server.

### What Changed on the Server
1. **Zero Wire Protocol Changes:** No opcodes or structs were added or modified.
2. **Universal `item_ledger` Provenance Enforcement (`RequiresItemLedgerProvenance`):**
   - Removed ALL `CF_TOWN`, `CF_USEFUL`, `isUsable()`, and `ItemType::Misc` bypasses from:
     - `OP_ITEM_DROP_REQ` (`HandleItemDrop`)
     - `OP_STASH_SAVE_REQ` (`SaveStash`)
     - `OP_HERO_SAVE_REQ` (`AuditCharacterSaveConservation`, now also auditing belt `SpdList[0..7]`!)
     - `OP_ITEM_REPAIR_REQ` (`HandleItemRepair`)
   - **ONLY** the following items are exempt from `item_ledger` provenance:
     - `IDI_GOLD` (governed by strict gold conservation)
     - `IDI_EAR` (0g cosmetic PvP ear)
     - Normal stock potions & scrolls (`IsStockTownConsumableOrScroll`: `IDI_HEAL`, `IDI_FULLHEAL`, `IDI_MANA`, `IDI_FULLMANA`, `IDI_PORTAL`, `IDI_RESURRECT`, `IDI_IDENTIFY`, and normal unequipable `IMISC_HEAL/FULLHEAL/MANA/FULLMANA/REJUV/FULLREJUV/SCROLL/SCROLLT`)
   - **EVERY** equippable item (including Griswold / Wirt / Adria / Pepin `CF_TOWN` gear), **EVERY** Stat Elixir (`IMISC_ELIXSTR`, `IMISC_ELIXMAG`, `IMISC_ELIXDEX`, `IMISC_ELIXVIT`), and **EVERY** Spellbook (`IMISC_BOOK`) now **unconditionally requires an owned `item_ledger` row** across hero save (inventory, equipped body, AND belt `SpdList`), stash save, ground drop, and repair.
3. **Account-Aware Stash-Withdrawal Ground Drop:**
   - `TransitionOwnedItemToGround` now supports transitioning an `InInventoryOrStash` ledger row owned by any hero on the same `accountId` (preferring the active hero first), so legitimately bought/looted items transferred via the shared Account Stash can be dropped on the ground by alts without error.

### Client Action Required
1. **ALL Vendor Purchases Must Use `OP_SHOP_BUY_REQ (0x0318)`:**
   - Any equippable town item (`CF_SMITH`, `CF_SMITHPREMIUM`, `CF_BOY`, `CF_WITCH`, `CF_HEALER`), **any Stat Elixir**, and **any Spellbook** bought from Griswold, Wirt, Adria, or Pepin **MUST** be purchased through `OP_SHOP_BUY_REQ (0x0318)` (which deducts gold and mints the `item_ledger` row).
   - The client MUST place the exact returned `ShopBuyResponsePayload::item` (preserving `idx`, `iCreateInfo`, `iSeed`, `dwBuff`) into inventory/belt.
   - If the client ever skips `OP_SHOP_BUY_REQ` for a town equippable item, Stat Elixir, or Spellbook, the server will reject `OP_ITEM_DROP_REQ`, `OP_STASH_SAVE_REQ`, `OP_HERO_SAVE_REQ`, and `OP_ITEM_REPAIR_REQ` with `ERR_SAVE_AUDIT_FAILED` / `ERR_SHOP_ITEM_INVALID`.
2. **Normal Stock Potions & Scrolls:**
   - Normal Healing/Mana/Rejuv potions and Scrolls (Town Portal, Identify, Resurrect, etc.) remain exempt from `item_ledger` provenance, so existing potion/scroll drops, belt slots, and saves continue to work seamlessly.
3. **Stat Elixirs in Belt (`SpdList[0..7]`):**
   - Belt slots are now audited for `item_ledger` provenance too; Stat Elixirs purchased via `OP_SHOP_BUY_REQ` can be placed in inventory, belt, or stash freely as long as the exact server-minted `PkItemStruct` is preserved.

---

## Phase 1, Point 3 (`P1P3`) — Global Account Item Conservation & Stash-vs-Hero Anti-Dupe (`SEC-04`)

**Status:** Implemented & Verified on Server.

### What Changed on the Server
1. **Zero Wire Protocol Changes:** No opcodes or structs were added or modified.
2. **Global Account Item Conservation Inside `BEGIN IMMEDIATE` Transactions:**
   - Both `OP_STASH_SAVE_REQ` (`RealmVaultManager::SaveStash`) and `OP_HERO_SAVE_REQ` (`RealmVaultManager::SaveHero` / `AuditCharacterSaveConservation`) now execute inside atomic SQLite `BEGIN IMMEDIATE ... COMMIT` transactions.
   - On every `OP_STASH_SAVE_REQ`, the server sums copies of every tracked item across **ALL** saved characters on the account (`characters.player_pack_blob` across `InvBody`, `InvList`, and `SpdList`) **PLUS** the incoming `stashes.stash_blob`, and rejects with `ERR_SAVE_AUDIT_FAILED` if `stashCopies + heroCopies > CountAccountLedgerCopies(accountId, item)`.
   - On every `OP_HERO_SAVE_REQ`, the server likewise enforces `incomingHeroCopies + stashCopies + otherHeroesCopies <= CountAccountLedgerCopies(accountId, item)` inside the same atomic write transaction, blocking stale hero save replays after cross-hero transfers.
   - `RealmDatabase::DeleteCharacter` is now wrapped in an atomic `BEGIN IMMEDIATE ... COMMIT` transaction so stash provenance reassignment and character/ledger deletion cannot partially fail.

### Client Action Required (Strict Save Ordering for Stash Transfers!)
- **Depositing an item from Hero -> Stash:**
  1. Remove the item from the Hero's inventory/equipment/belt locally and send **`OP_HERO_SAVE_REQ` FIRST**.
  2. Wait for `OP_HERO_SAVE_RESP` (`statusCode == OK`).
  3. **ONLY THEN** send **`OP_STASH_SAVE_REQ`** containing the deposited item.
  - Sending `OP_STASH_SAVE_REQ` before `OP_HERO_SAVE_REQ` removes the item from the Hero's saved snapshot will now be **rejected with `ERR_SAVE_AUDIT_FAILED`**.
- **Withdrawing an item from Stash -> Hero:**
  1. Remove the item from Stash locally and send **`OP_STASH_SAVE_REQ` FIRST**.
  2. Wait for `OP_STASH_SAVE_RESP` (`statusCode == OK`).
  3. **ONLY THEN** send **`OP_HERO_SAVE_REQ`** containing the withdrawn item.
- **Cross-Hero Transfer (Hero A -> Stash -> Hero B):**
  - Follow **Hero A Save (empty) -> Stash Save (with item) -> Stash Save (empty) -> Hero B Save (with item)**. Never issue Hero and Stash saves out of order or in parallel.

---

## Phase 1, Point 4 (`P1P4`) — Floor/Proximity Gates, Trade Receipt Archive, Tile Bounds & Vanguard Equip Rules (`SEC-09`, `SEC-10`)

**Status:** Implemented & Verified on Server.

### What Changed on the Server
1. **Zero Wire Protocol Changes:** No opcodes or structs were added or modified.
2. **Same-Floor Pickup Gate (`OP_ITEM_PICKUP_REQ`):**
   - Now enforces `req.currlevel <= MaxDungeonLevel`, `player->currentLevel == req.currlevel`, AND `player->visitedFloors.test(req.currlevel)` before allowing pickup.
   - Attempting to pick up an item on any floor other than the player's current floor is rejected with `ERR_ANOMALY_FLOOR_GATE_VIOLATION`.
3. **Town-Only Shop & Repair Gates (`OP_SHOP_BUY_REQ`, `OP_ITEM_REPAIR_REQ`):**
   - Both `OP_SHOP_BUY_REQ` and `OP_ITEM_REPAIR_REQ` now require `player->currentLevel == 0` (Tristram Town), matching `OP_SHOP_SELL_REQ`.
   - Calling shop buy or repair from any dungeon floor (`currlevel != 0`) is rejected with `ERR_ANOMALY_FLOOR_GATE_VIOLATION`.
4. **Same-Floor Trade Gate & Completed-Trade Archive (`OP_TRADE_REQUEST_REQ`, `OP_TRADE_SET_OFFER_REQ`, `OP_TRADE_CONFIRM_REQ`):**
   - Both traders must be on the **same floor** (`playerA->currentLevel == playerB->currentLevel`) to initiate, accept, modify offers, or confirm/settle a trade; floor mismatch returns `ERR_ANOMALY_FLOOR_GATE_VIOLATION`.
   - Upon trade settlement, the trade is immediately purged from `game.activeTrades` and its finalized receipts are stored in a bounded per-game archive (`completedTradeReceipts`, max 64 entries) keyed strictly by **explicit `tradeId > 0`**.
   - Sending `OP_TRADE_CONFIRM_REQ` with `tradeId == 0` will **never** match or replay a prior completed trade.
5. **Dungeon Tile Coordinate Bounds (`OP_MONSTER_DROP_REQ`, `OP_CHEST_DROP_REQ`, `OP_ITEM_DROP_REQ`):**
   - All three drop handlers now strictly enforce `tileX < 112 && tileY < 112` (Diablo 1 `MAXDUNX = MAXDUNY = 112`), rejecting out-of-bounds coordinates with `ERR_MALFORMED_PACKET`.
   - Multi-item Hell/Torment Diablo exclusive drops clamp `tileX + i` to `<= 111`.
6. **Vanguard (`HeroClass::Barbarian`) Equipment Validation (`ValidatePlayerPackSnapshot`):**
   - Removed the stale 2H Sword/Mace `ILOC_ONEHAND` override and disallowed Barbarian/Vanguard dual-wielding and 2H+Shield combinations.
   - Only `HeroClass::Bard` may dual-wield two non-shield weapons; Vanguard may equip either a 2H weapon with an empty off-hand OR a 1H weapon + Shield.

### Client Action Required
1. **Always Send `OP_FLOOR_TRANSITION_REQ` Before Town/Floor Actions:**
   - Ensure `OP_FLOOR_TRANSITION_REQ` completes (returning to `currlevel = 0` via Town Portal or stairs) **before** sending `OP_SHOP_BUY_REQ`, `OP_SHOP_SELL_REQ`, `OP_ITEM_REPAIR_REQ`, or initiating a Town trade.
   - Ensure `OP_FLOOR_TRANSITION_REQ` for a dungeon floor completes **before** sending `OP_ITEM_PICKUP_REQ` or `OP_ITEM_DROP_REQ` on that floor.
2. **Pass Explicit `tradeId` When Polling Completed Trade Receipts:**
   - When Player A polls `OP_TRADE_CONFIRM_REQ` to collect their finalized receipt after Player B settles, always pass the non-zero `tradeId` returned by `OP_TRADE_REQUEST_RESP` (`tradeId == 0` only targets an active, uncompleted trade).
   - Cancel or block the local trade UI if either player leaves the current floor.
3. **Clamp Drop Coordinates to `[0..111]`:**
   - Never send `tileX >= 112` or `tileY >= 112` in `OP_MONSTER_DROP_REQ`, `OP_CHEST_DROP_REQ`, or `OP_ITEM_DROP_REQ`.
4. **Vanguard Equipment Parity:**
   - Matches the DX:Eternity Vanguard rework: 2H weapon + Shield and dual-wielding two 1H weapons on `HeroClass::Barbarian` will be rejected on `OP_HERO_SAVE_REQ` with `ERR_SAVE_AUDIT_FAILED`.

---

## Phase 2, Point 1 (`P2P1`) — Eliminate Active-Game Rebinding & Split Idle Timeouts (`SEC-06`, `SEC-08`)

**Status:** Implemented & Verified on Server.

### What Changed on the Server
1. **Zero Wire Protocol Changes:** No opcodes or structs were added or modified.
2. **Removed `GAME_SESSION_REBIND` Completely:**
   - `OP_AUTH_RESUME_REQ (0x0104)` now restores a **Lobby session ONLY** (`activeGameId == 0`, `activeCharId == 0`). It will **never** re-attach a resumed TCP socket back into an active lockstep game.
   - Whenever an active-game socket disconnects, times out, or is superseded by a new login or `OP_AUTH_RESUME_REQ`, the server immediately calls `LeaveCurrentGame(...)` and broadcasts `OP_GAME_RELAY_PEERS_NOTIFY` (`activeSlotMask` updated) to remaining peers so lockstep never freezes on a ghost slot.
   - **10-Second One-Shot Exit-Save Preserved:** If a player drops or leaves a game, resuming into the Lobby within 10 seconds still preserves their unconsumed one-shot exit-save snapshot so their final earned XP/gold/items can still be saved once via `OP_HERO_SAVE_REQ` from the Lobby (without re-entering the lockstep game).
3. **`OP_AUTH_RESUME_REQ` Hardening:**
   - Now enforces the same `MaxAuthAttemptsPerSession = 3` per-connection limit and rejects already-authenticated sockets (disconnecting on violation), matching `OP_AUTH_LOGIN_REQ`.
4. **Split Idle Timeouts:**
   - **In-Game (`activeGameId != 0`):** `20 seconds` (`inGameIdleTimeoutMs_ = 20000`) — dead/half-open lockstep peers are evicted within 20s and remaining peers receive `OP_GAME_RELAY_PEERS_NOTIFY` immediately.
   - **Authenticated Lobby (`activeGameId == 0`):** `180 seconds` (`IdleSessionTimeoutMs = 180000`) unchanged.
   - **Unauthenticated Pre-Auth:** `10 seconds` (`PreAuthTimeoutMs = 10000`) unchanged.

### Client Action Required
1. **Treat In-Game Disconnects as Permanent Game Leaves (No Mid-Game Rebind):**
   - If an in-game `OP_GAME_RELAY_POLL` / `OP_PING` / TCP read or write fails while in an active game, **drop the player cleanly back to the Closed Realm Lobby / Main Menu** rather than trying to silently resume mid-dungeon via `OP_AUTH_RESUME_REQ`.
   - After reconnecting to the Lobby via `OP_AUTH_RESUME_REQ`, the client may still issue one final `OP_HERO_SAVE_REQ` within 10 seconds to persist last-known progress, and then the player can rejoin the game normally from the Lobby game list via `OP_GAME_JOIN_REQ` if desired.
2. **Disable Local Fallback Loot Drops in Closed Realm Mode:**
   - When `gbIsClosedRealm == true`, never fall back to local client-side item spawning if a monster/chest drop RPC fails due to disconnect — drop back to Lobby instead (any locally spawned item would fail `item_ledger` provenance anyway).
3. **Keep In-Game Keepalive / Heartbeat Under 20 Seconds:**
   - Ensure the in-game client sends `OP_PING` or relay traffic at least every **5–10 seconds** (well below the new 20s in-game idle timeout).

---

## Phase 2, Point 3 (`P2P3`) — Async Argon2id Worker Pool, Per-IP Limits & Login Backoff

**Status:** Implemented & Verified on Server.

### What Changed on the Server
1. **Wire Protocol Addition (Status Code Only):** No opcodes or payload structs were changed; added `ERR_AUTH_RATE_LIMITED = 49` to `RealmStatusCode`.
2. **Non-Blocking 2-Thread Argon2id Auth Worker Pool:**
   - `OP_AUTH_REGISTER_REQ` and `OP_AUTH_LOGIN_REQ` now run libsodium Argon2id hashing/verification on a dedicated 2-thread background worker pool with a bounded queue (`max 16 pending` jobs), waking the main `poll()` loop via `eventfd` on Linux.
   - Active games, lockstep relay packets, and `OP_PING` heartbeats no longer stall during concurrent logins.
   - Reserved/impersonation account names (`IsReservedOrScamName`) are rejected immediately with `ERR_ACCOUNT_INVALID` (`32`) before queueing Argon2id work.
   - If the auth queue is temporarily full (16 pending jobs) or a single socket sends a second auth request while one is already in flight, the server returns `OP_AUTH_RESULT` with `ERR_AUTH_RATE_LIMITED` (`49`).
3. **Per-IP Connection Caps & Raised Linux Capacity:**
   - Enforces max **4 concurrent connections per IP** and max **2 concurrent unauthenticated connections per IP** at `accept()`.
   - Raised `MaxConcurrentSessions` on Linux (`poll()`) from `60` to `512` (Windows remains `60` due to Winsock `select()` `FD_SETSIZE`).
4. **Per-IP Failed-Login Exponential Backoff:**
   - After 5 consecutive failed logins/resumes from the same IP, subsequent auth attempts from that IP return `OP_AUTH_RESULT` with `ERR_AUTH_RATE_LIMITED` (`49`) (exponential backoff starting at 2s, capped at 60s) before Argon2id runs. A successful auth clears the IP's backoff state.

### Client Action Required
1. **Handle `ERR_AUTH_RATE_LIMITED` (`49`) on `OP_AUTH_RESULT`:**
   - Display `AuthResultPayload::message` cleanly in the Login / Register UI (e.g., *"Too many failed login attempts; please wait before retrying"* or *"Authentication server busy; please retry shortly"*) and disable rapid auto-retry loops.
2. **Do Not Pipeline Multiple Auth Requests on One Socket:**
   - Wait for `OP_AUTH_RESULT` before sending another login/register request on the same connection, and close superseded/abandoned TCP sockets promptly so clients behind a shared NAT stay within the 4-connections-per-IP / 2-unauthenticated-per-IP limits.

---

## Section 3 — Lobby Stat/Elixir Freeze, Updater & Admin Hardening

**Status:** Implemented & Verified on Server.

### What Changed on the Server
1. **Zero Wire Protocol Changes:** No opcodes, status codes, or payload structs were added or modified.
2. **Strict Lobby Stat & Elixir Freeze (`OP_HERO_SAVE_REQ`):**
   - Pure Lobby saves (`activeGameId == 0` with no pending 10s post-disconnect exit-save window) now strictly freeze `_pBaseStr`, `_pBaseMag`, `_pBaseDex`, `_pBaseVit`, `_pStatPts`, and elixir gain; any positive stat/elixir delta in Lobby is rejected with `ERR_SAVE_AUDIT_FAILED`.
   - In-game saves and the one-shot 10s post-disconnect exit save enforce cumulative elixir conservation against `sessionStartHeldElixirs + purchasedInGame` (`<= 4` purchased per game).

### Client Action Required
- **None for honest clients:** Level-up stat allocation and Stat Elixir consumption already occur in-game (`activeGameId != 0`), and the one-shot 10s post-leave exit save continues to accept stats backed by elixirs held at game start or purchased during that game. Do not mutate base stats or `_pStatPts` while in the Lobby outside of an active game or exit-save window.

