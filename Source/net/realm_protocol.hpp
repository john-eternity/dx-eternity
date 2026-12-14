/**
 * @file realm_protocol.hpp
 * @brief Binary protocol framing, opcodes, and wire structures for DX:Eternity Closed Realm (dx-eternity-realm).
 *        Matches dx-eternity-realm Server/protocol/realm_protocol.hpp 1:1.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace devilution {
namespace realm {

constexpr uint32_t ProtocolMagic = 0x52455844U; // "DXER" in little-endian
constexpr uint16_t ProtocolVersion = 2U;
constexpr size_t PacketMacSize = 16U;           // 128-bit BLAKE2b authentication tag (pre-handshake only)
constexpr size_t PacketAeadTagSize = 16U;       // 128-bit Poly1305 AEAD tag
constexpr size_t PacketAeadNonceSize = 24U;     // 192-bit XChaCha20-Poly1305 IETF nonce
constexpr size_t PacketKxPublicKeySize = 32U;   // X25519 ephemeral public key
constexpr size_t PacketKxSecretKeySize = 32U;   // X25519 ephemeral secret key
constexpr uint32_t MaxPayloadSize = 65536U;     // 64 KB max plaintext payload
constexpr uint32_t MaxWirePayloadSize = MaxPayloadSize + static_cast<uint32_t>(PacketAeadTagSize); // 65552 B max AEAD ciphertext
constexpr uint16_t DefaultRealmPort = 6112U;
constexpr uint32_t kClientBuildVersion = 0x00000911U; // Beta v0.30 — Paired w/ Server 0.9l beta (Crypt 1-3 Uniques [101..114])
constexpr uint32_t ClientBuildVersion = kClientBuildVersion;

enum RealmPacketFlags : uint16_t {
	PACKET_FLAG_NONE = 0x0000U,
	PACKET_FLAG_AEAD_ENCRYPTED = 0x0001U,
};

constexpr size_t MaxHeroesPerAccount = 12U;
constexpr size_t MaxCharactersPerAccount = MaxHeroesPerAccount;
constexpr size_t MaxStashItems = 100U;               // 1 single 10x10 stash page (max 100 1x1 items)
constexpr uint16_t MaxGoldStackValue = 5000U;        // Traditional physical gold stack cap (GOLD_MAX_LIMIT)
constexpr int32_t MaxHeroInventoryGold = 200000;     // 40 inventory slots * 5,000g physical stacks
constexpr uint32_t MaxSinglePageStashGold = 300000U; // Hard limit: 300,000 gold in 1-page stash (max 60 x 5,000g stacks)
constexpr uint8_t GameSpeedNormal = 0U;              // 20 Hz (50ms)
constexpr uint8_t GameSpeedFast = 1U;                // 25 Hz (40ms, 1.25x)
constexpr uint8_t GameSpeedMaxValid = 1U;
constexpr uint8_t MinClosedRealmTickRate = 20U;      // 'Normal' DX multiplayer speed (20 ticks/sec)
constexpr uint8_t DefaultClosedRealmTickRate = 25U;  // 'Fast (x1.25)' DX multiplayer speed (25 ticks/sec, default)
constexpr uint8_t MaxClosedRealmTickRate = 25U;      // 'Fast (x1.25)' DX multiplayer speed (25 ticks/sec, hard cap)
constexpr size_t MaxPlayersPerGame = 4U;
constexpr size_t MaxCharNameLen = 32U;
constexpr uint16_t MaxRelayPayloadBytes = 2048U;
constexpr uint8_t RelayBroadcastTargetMask = 0x0FU;
constexpr size_t MaxTradeOfferItems = 8U;
constexpr uint64_t kClosedRealmTradeModifyCooldownMs = 1500ULL;
constexpr size_t MaxListedGames = 32U;
constexpr size_t MaxDropsPerKill = 4U;
constexpr size_t MaxFloorMonsters = 256U;
constexpr size_t MaxFloorObjects = 128U;
constexpr size_t MaxChatMessageLength = 160U;
constexpr size_t MaxChatHistoryBatch = 16U;
constexpr size_t MaxChannelRosterEntries = 32U;
constexpr uint32_t kClosedRealmStatElixirPriceGold = 100000U; // 100,000g per permanent stat elixir (max 1 per player per game)
constexpr uint32_t kClosedRealmRepairCostPermille = 1000U;    // 1000 = 1.0x standard repair cost

enum RealmChatMessageFlags : uint8_t {
	CHAT_FLAG_NONE = 0,
	CHAT_FLAG_WHISPER = 1U << 0,
	CHAT_FLAG_SYSTEM = 1U << 1,
	CHAT_FLAG_TORMENT_CROWN = 1U << 2,
	CHAT_FLAG_WELCOME = 1U << 3,
	CHAT_FLAG_ANNOUNCEMENT = 1U << 4,
};

enum class RealmOpcode : uint16_t {
	// System / Transport (0x00xx)
	OP_PING = 0x0001,
	OP_PONG = 0x0002,
	OP_ERROR_RESPONSE = 0x00FF,

	// Phase 2: Authentication & Binary Attestation (0x01xx)
	OP_AUTH_CHALLENGE_REQ = 0x0101,
	OP_AUTH_CHALLENGE_RESP = 0x0102,
	OP_AUTH_REGISTER_REQ = 0x0103,
	OP_AUTH_LOGIN_REQ = 0x0104,
	OP_AUTH_RESULT = 0x0105,
	OP_ATTEST_HANDSHAKE_REQ = 0x0106,
	OP_ATTEST_HANDSHAKE_RESP = 0x0107,
	OP_AUTH_RESUME_REQ = 0x0108,

	// Phase 3: Server-Vault Hero & Stash Persistence (0x02xx)
	OP_HERO_LIST_REQ = 0x0201,
	OP_HERO_LIST_RESP = 0x0202,
	OP_HERO_CREATE_REQ = 0x0203,
	OP_HERO_CREATE_RESP = 0x0204,
	OP_HERO_DELETE_REQ = 0x0205,
	OP_HERO_DELETE_RESP = 0x0206,
	OP_HERO_LOAD_REQ = 0x0207,
	OP_HERO_LOAD_RESP = 0x0208,
	OP_HERO_SAVE_REQ = 0x0209,
	OP_HERO_SAVE_RESP = 0x020A,
	OP_STASH_LOAD_REQ = 0x020B,
	OP_STASH_LOAD_RESP = 0x020C,
	OP_STASH_SAVE_REQ = 0x020D,
	OP_STASH_SAVE_RESP = 0x020E,

	// Phase 5: Game Session Registry & Server-Oracle Loot Dispensing (0x03xx)
	OP_GAME_CREATE_REQ = 0x0301,
	OP_GAME_CREATE_RESP = 0x0302,
	OP_GAME_JOIN_REQ = 0x0303,
	OP_GAME_JOIN_RESP = 0x0304,
	OP_GAME_LIST_REQ = 0x0305,
	OP_GAME_LIST_RESP = 0x0306,
	OP_FLOOR_TRANSITION_REQ = 0x0307,
	OP_FLOOR_TRANSITION_RESP = 0x0308,
	OP_MONSTER_DROP_REQ = 0x0310,
	OP_MONSTER_DROP_RESP = 0x0311,
	OP_CHEST_DROP_REQ = 0x0312,
	OP_CHEST_DROP_RESP = 0x0313,
	OP_ITEM_PICKUP_REQ = 0x0314,
	OP_ITEM_PICKUP_RESP = 0x0315,
	OP_ITEM_DROP_REQ = 0x0316,
	OP_ITEM_DROP_RESP = 0x0317,
	OP_SHOP_BUY_REQ = 0x0318,
	OP_SHOP_BUY_RESP = 0x0319,
	OP_ITEM_REPAIR_REQ = 0x031A,
	OP_ITEM_REPAIR_RESP = 0x031B,
	OP_SHOP_SELL_REQ = 0x031C,
	OP_SHOP_SELL_RESP = 0x031D,
	OP_TRADE_REQUEST_REQ = 0x0320,
	OP_TRADE_REQUEST_RESP = 0x0321,
	OP_TRADE_SET_OFFER_REQ = 0x0322,
	OP_TRADE_UPDATE_NOTIFY = 0x0323,
	OP_TRADE_CONFIRM_REQ = 0x0324,
	OP_TRADE_FINALIZE_RESP = 0x0325,
	OP_TRADE_CANCEL_REQ = 0x0326,
	OP_TRADE_CANCEL_RESP = 0x0327,
	OP_GAME_RELAY_SEND_REQ = 0x0328,
	OP_GAME_RELAY_PACKET_NOTIFY = 0x0329,
	OP_GAME_RELAY_PEERS_NOTIFY = 0x032A,
	OP_TRADE_INCOMING_NOTIFY = 0x032B, // Server->Client push: 60B TradeIncomingNotifyPayload
	OP_TRADE_CANCEL_NOTIFY = 0x032C,   // Server->Client push: 52B TradeCancelNotifyPayload

	// Lobby Static Chat Channels (General / Trade / LFG / Torment) & Whispers (0x04xx)
	OP_CHAT_JOIN_CHANNEL_REQ = 0x0401,
	OP_CHAT_JOIN_CHANNEL_RESP = 0x0402,
	OP_CHAT_SEND_REQ = 0x0403,
	OP_CHAT_SEND_RESP = 0x0404,
	OP_CHAT_POLL_REQ = 0x0405,
	OP_CHAT_POLL_RESP = 0x0406,
	OP_CHAT_CHANNEL_ROSTER_NOTIFY = 0x0407,
	OP_REALM_STATS_REQ = 0x0408,
	OP_REALM_STATS_RESP = 0x0409,
	OP_POLL_GET_ACTIVE_REQ = 0x040C,   // Client->Server: 0B (authenticated)
	OP_POLL_GET_ACTIVE_RESP = 0x040D,  // Server->Client: 448B PollActiveResponsePayload
	OP_POLL_VOTE_REQ = 0x040E,         // Client->Server: 8B PollVoteRequestPayload
	OP_POLL_VOTE_RESP = 0x040F,        // Server->Client: 448B PollActiveResponsePayload
	OP_FRIEND_LIST_REQ = 0x0410,       // Client->Server: 0B (authenticated)
	OP_FRIEND_LIST_RESP = 0x0411,      // Server->Client: 2312B FriendListResponsePayload
	OP_FRIEND_ACTION_REQ = 0x0412,     // Client->Server: 36B FriendActionRequestPayload
	OP_FRIEND_ACTION_RESP = 0x0413,    // Server->Client: 68B FriendActionResponsePayload
	OP_CHAT_ROSTER_PINGS_REQ = 0x0414,
	OP_CHAT_ROSTER_PINGS_RESP = 0x0415,
	OP_SERVER_TIME_REQ = 0x0416,       // Client->Server: 0B
	OP_SERVER_TIME_RESP = 0x0417,      // Server->Client: 16B fixed ServerTimeResponsePayload
	OP_SERVER_INFO_REQ = 0x0418,       // Client->Server: 0B (authenticated only)
	OP_SERVER_INFO_RESP = 0x0419,      // Server->Client: 40B fixed ServerInfoResponsePayload

	// Phase 6.5: Eternity Warden Runtime Memory, Module & Speedhack Attestation (0x05xx)
	OP_WARDEN_CHALLENGE_REQ = 0x0501,
	OP_WARDEN_CHALLENGE_RESP = 0x0502,
	OP_WARDEN_VERDICT_RESP = 0x0503,
};

enum class RealmStatus : uint16_t {
	OK = 0,
	ERR_MALFORMED_PACKET = 1,
	ERR_MAC_VERIFICATION_FAILED = 2,
	ERR_REPLAY_DETECTED = 3,
	ERR_ATTESTATION_FAILED = 4,
	ERR_AUTH_INVALID_CREDENTIALS = 5,
	ERR_AUTH_ACCOUNT_EXISTS = 6,
	ERR_AUTH_ACCOUNT_BANNED = 7,
	ERR_UNAUTHORIZED = 8,
	ERR_HERO_LIMIT_REACHED = 9,
	ERR_HERO_NAME_TAKEN = 10,
	ERR_HERO_NOT_FOUND = 11,
	ERR_TORMENT_LOCKED_HELL_REQUIRED = 12,
	ERR_TORMENT_LEVEL_35_REQUIRED = 13,
	ERR_DUPLICATE_KILL_OR_CHEST = 14,
	ERR_ITEM_NOT_ON_GROUND = 15,
	ERR_ANOMALY_TTK_VIOLATION = 16,
	ERR_ANOMALY_CADENCE_VIOLATION = 17,
	ERR_ANOMALY_FLOOR_GATE_VIOLATION = 18,
	ERR_SAVE_AUDIT_FAILED = 19,
	ERR_INTERNAL_DATABASE = 20,
	ERR_GAME_NOT_FOUND = 21,
	ERR_GAME_FULL = 22,
	ERR_GAME_PASSWORD_INVALID = 23,
	ERR_GAME_NAME_TAKEN = 24,
	ERR_DIFFICULTY_LEVEL_LOCKED = 25,
	ERR_CHAT_RATE_LIMITED = 26,
	ERR_CHAT_INVALID_CHANNEL = 27,
	ERR_CHAT_EMPTY_MESSAGE = 28,
	ERR_WARDEN_INTEGRITY_VIOLATION = 29,
	ERR_WARDEN_SPEEDHACK_DETECTED = 30,
	ERR_HERO_NAME_INVALID = 31,
	ERR_ACCOUNT_INVALID = 32,
	ERR_SHOP_INSUFFICIENT_GOLD = 33,
	ERR_SHOP_ITEM_INVALID = 34,
	ERR_TRADE_INVALID_TARGET = 35,
	ERR_TRADE_BUSY_OR_NONE = 36,
	ERR_TRADE_ITEM_UNOWNED = 37,
	ERR_TRADE_OFFER_CHANGED = 38,
	ERR_TRADE_COOLDOWN_ACTIVE = 39,
	ERR_RELAY_INVALID_SESSION = 40,
	ERR_RELAY_PAYLOAD_TOO_LARGE = 41,
	ERR_POLL_ALREADY_VOTED = 43,
	ERR_POLL_NOT_ACTIVE = 44,
	ERR_POLL_INVALID_OPTION = 45,
	ERR_FRIEND_NOT_FOUND = 46,
	ERR_FRIEND_INVALID_TARGET = 47,
	ERR_FRIEND_LIMIT_REACHED = 48,
	ERR_AUTH_RATE_LIMITED = 49,
	ERR_PROTOCOL_VERSION_MISMATCH = 50,
	ERR_CLIENT_BUILD_MISMATCH = 51,
	ERR_TRADE_INVENTORY_FULL = 52,
	ERR_HERO_CLASS_DISABLED = 53,
	ERR_GAME_LEVEL_RANGE = 54,
};

enum class AccountStaffRole : uint8_t {
	Player = 0,
	Mod = 1,
	Gm = 2,
	Admin = 3,
};

enum class WardenMemoryTableId : uint8_t {
	AllItemsList = 0,
	UniqueItems = 1,
	SpellsData = 2,
	MonstersData = 3,
	COUNT = 4,
};

enum WardenClientAnomalyFlags : uint32_t {
	WARDEN_FLAG_CLEAN = 0,
	WARDEN_FLAG_DEBUGGER_PRESENT = 1U << 0,
	WARDEN_FLAG_HARDWARE_BREAKPOINT = 1U << 1,
	WARDEN_FLAG_SUSPICIOUS_DLL = 1U << 2,
	WARDEN_FLAG_XOR_CANARY_MISMATCH = 1U << 3,
	WARDEN_FLAG_TEXT_SECTION_MODIFIED = 1U << 4,
	// High-16-bit non-kick telemetry flags (Server 0.8f+ parity; never OR into low 16 bits)
	WARDEN_TELEMETRY_NTDLL_HOOK = 1U << 16,
	WARDEN_TELEMETRY_CLOCK_JITTER = 1U << 19,
	WARDEN_TELEMETRY_UNBACKED_EXEC_PAGE = 1U << 20, // 0x00100000U (Guard PR #3)
	WARDEN_TELEMETRY_TEXT_COW_PAGE = 1U << 21,      // 0x00200000U (Guard PR #3)
};

enum class RealmChatChannel : uint8_t {
	General = 0,
	Trade = 1,
	LFG = 2,
	Torment = 3,
	COUNT = 4,
};

constexpr uint8_t CHAT_CHANNEL_PRIVATE_INBOX_ONLY = 0xFFU;

#pragma pack(push, 1)

struct PkItemStruct {
	uint32_t iSeed;
	uint16_t iCreateInfo;
	uint16_t idx;
	uint8_t bId;
	uint8_t bDur;
	uint8_t bMDur;
	uint8_t bCh;
	uint8_t bMCh;
	uint16_t wValue;
	uint32_t dwBuff;
};
static_assert(sizeof(PkItemStruct) == 19, "PkItemStruct must be exactly 19 bytes");

struct RealmPlayerPack {
	uint32_t dwLowDateTime;
	uint32_t dwHighDateTime;
	int8_t destAction;
	int8_t destParam1;
	int8_t destParam2;
	uint8_t plrlevel;
	uint8_t px;
	uint8_t py;
	uint8_t targx;
	uint8_t targy;
	char pName[32];
	uint8_t pClass;
	uint8_t pBaseStr;
	uint8_t pBaseMag;
	uint8_t pBaseDex;
	uint8_t pBaseVit;
	int8_t pLevel;
	uint8_t pStatPts;
	int32_t pExperience;
	int32_t pGold;
	int32_t pHPBase;
	int32_t pMaxHPBase;
	int32_t pManaBase;
	int32_t pMaxManaBase;
	int8_t pSplLvl[37];
	uint64_t pMemSpells;
	PkItemStruct InvBody[7];
	PkItemStruct InvList[40];
	int8_t _pNumInv;
	int8_t InvGrid[40];
	PkItemStruct SpdList[8];
	int8_t pTownWarps;
	int8_t pDungMsgs;
	int8_t pLvlLoad;
	uint8_t pBattleNet;
	uint8_t pManaShield;
	int8_t pDungMsgs2;
	uint8_t bIsHellfire;
	uint8_t bReserved;
	uint16_t wReflections;
	int16_t wReserved2;
	int8_t pSplLvl2[10];
	int16_t wReserved8;
	uint32_t pDiabloKillLevel;
	uint32_t pDifficulty;
	uint32_t pDamAcFlags;
	uint8_t bReserved2[16];
};
static_assert(sizeof(RealmPlayerPack) == 1262, "RealmPlayerPack must be 1262 bytes");

struct RealmCmdGItem {
	uint8_t bCmd;
	uint8_t bMaster;
	uint8_t bPnum;
	uint8_t bCursitem;
	uint8_t bLevel;
	uint8_t x;
	uint8_t y;
	uint16_t wIndx;
	uint16_t wCI;
	uint32_t dwSeed;
	uint8_t bId;
	uint8_t bDur;
	uint8_t bMDur;
	uint8_t bCh;
	uint8_t bMCh;
	uint16_t wValue;
	uint32_t dwBuff;
	uint32_t dwTime;
};
static_assert(sizeof(RealmCmdGItem) == 30, "RealmCmdGItem must be 30 bytes");

struct RealmPacketHeader {
	uint32_t magic;
	uint16_t version;
	uint16_t opcode;
	uint16_t flags;
	uint16_t reserved;
	uint32_t payloadLength;
	uint32_t sequenceNumber;
	uint8_t mac[PacketMacSize];
};
static_assert(sizeof(RealmPacketHeader) == 36, "RealmPacketHeader must be 36 bytes");
static_assert(offsetof(RealmPacketHeader, magic) == 0, "RealmPacketHeader.magic offset must be 0");
static_assert(offsetof(RealmPacketHeader, version) == 4, "RealmPacketHeader.version offset must be 4");
static_assert(offsetof(RealmPacketHeader, opcode) == 6, "RealmPacketHeader.opcode offset must be 6");
static_assert(offsetof(RealmPacketHeader, flags) == 8, "RealmPacketHeader.flags offset must be 8");
static_assert(offsetof(RealmPacketHeader, reserved) == 10, "RealmPacketHeader.reserved offset must be 10");
static_assert(offsetof(RealmPacketHeader, payloadLength) == 12, "RealmPacketHeader.payloadLength offset must be 12");
static_assert(offsetof(RealmPacketHeader, sequenceNumber) == 16, "RealmPacketHeader.sequenceNumber offset must be 16");
static_assert(offsetof(RealmPacketHeader, mac) == 20, "RealmPacketHeader.mac offset must be 20");

struct PingPongPayload {
	uint64_t clientTimestampMs;
	uint64_t serverTimestampMs;
};
static_assert(sizeof(PingPongPayload) == 16, "PingPongPayload must be 16 bytes");

struct ErrorResponsePayload {
	uint16_t requestOpcode;
	uint16_t statusCode;
	char message[124];
};
static_assert(sizeof(ErrorResponsePayload) == 128, "ErrorResponsePayload must be 128 bytes");

struct AuthChallengeResponsePayload {
	uint8_t serverNonce[32];
	uint32_t serverProtocolVersion;
	uint8_t serverEphemeralPk[PacketKxPublicKeySize];
};
static_assert(sizeof(AuthChallengeResponsePayload) == 68, "AuthChallengeResponsePayload must be 68 bytes");
static_assert(offsetof(AuthChallengeResponsePayload, serverNonce) == 0, "AuthChallengeResponsePayload.serverNonce offset must be 0");
static_assert(offsetof(AuthChallengeResponsePayload, serverProtocolVersion) == 32, "AuthChallengeResponsePayload.serverProtocolVersion offset must be 32");
static_assert(offsetof(AuthChallengeResponsePayload, serverEphemeralPk) == 36, "AuthChallengeResponsePayload.serverEphemeralPk offset must be 36");

struct AttestHandshakeRequestPayload {
	uint8_t clientNonce[32];
	uint8_t clientTextSectionHash[32];
	uint32_t clientBuildVersion;
	uint8_t clientEphemeralPk[PacketKxPublicKeySize];
	uint8_t attestationHmac[32];
};
static_assert(sizeof(AttestHandshakeRequestPayload) == 132, "AttestHandshakeRequestPayload must be 132 bytes");
static_assert(offsetof(AttestHandshakeRequestPayload, clientNonce) == 0, "AttestHandshakeRequestPayload.clientNonce offset must be 0");
static_assert(offsetof(AttestHandshakeRequestPayload, clientTextSectionHash) == 32, "AttestHandshakeRequestPayload.clientTextSectionHash offset must be 32");
static_assert(offsetof(AttestHandshakeRequestPayload, clientBuildVersion) == 64, "AttestHandshakeRequestPayload.clientBuildVersion offset must be 64");
static_assert(offsetof(AttestHandshakeRequestPayload, clientEphemeralPk) == 68, "AttestHandshakeRequestPayload.clientEphemeralPk offset must be 68");
static_assert(offsetof(AttestHandshakeRequestPayload, attestationHmac) == 100, "AttestHandshakeRequestPayload.attestationHmac offset must be 100");

struct AttestHandshakeResponsePayload {
	uint16_t statusCode;
	uint16_t reserved;
};
static_assert(sizeof(AttestHandshakeResponsePayload) == 4, "AttestHandshakeResponsePayload must be 4 bytes");
static_assert(offsetof(AttestHandshakeResponsePayload, statusCode) == 0, "AttestHandshakeResponsePayload.statusCode offset must be 0");
static_assert(offsetof(AttestHandshakeResponsePayload, reserved) == 2, "AttestHandshakeResponsePayload.reserved offset must be 2");

struct AuthCredentialsRequestPayload {
	char username[32];
	char password[64];
};
static_assert(sizeof(AuthCredentialsRequestPayload) == 96, "AuthCredentialsRequestPayload must be 96 bytes");

struct AuthResumeRequestPayload {
	uint64_t accountId;
	uint8_t sessionToken[32];
};
static_assert(sizeof(AuthResumeRequestPayload) == 40, "AuthResumeRequestPayload must be 40 bytes");

struct AuthResultPayload {
	uint16_t statusCode;
	uint16_t reserved;
	uint64_t accountId;
	uint8_t sessionToken[32];
	char message[64];
};
static_assert(sizeof(AuthResultPayload) == 108, "AuthResultPayload must be 108 bytes");

struct HeroSummaryInfo {
	uint64_t charId;
	char name[32];
	uint8_t heroClass;
	uint8_t level;
	uint8_t diabloKillLevel;
	uint8_t bIsHellfire;
	uint8_t baseStr;
	uint8_t baseMag;
	uint8_t baseDex;
	uint8_t baseVit;
};
static_assert(sizeof(HeroSummaryInfo) == 48, "HeroSummaryInfo must be 48 bytes");

struct HeroListResponsePayload {
	uint16_t statusCode;
	uint16_t heroCount;
	HeroSummaryInfo heroes[MaxHeroesPerAccount];
};
static_assert(sizeof(HeroListResponsePayload) == 4 + 48 * MaxHeroesPerAccount, "HeroListResponsePayload size check");

struct HeroCreateRequestPayload {
	char name[32];
	uint8_t heroClass;
	uint8_t bIsHellfire;
	uint16_t reserved;
};
static_assert(sizeof(HeroCreateRequestPayload) == 36, "HeroCreateRequestPayload must be 36 bytes");

struct HeroCreateResponsePayload {
	uint16_t statusCode;
	uint16_t reserved;
	HeroSummaryInfo summary;
	RealmPlayerPack pack;
};
static_assert(sizeof(HeroCreateResponsePayload) == 4 + 48 + 1262, "HeroCreateResponsePayload must be 1314 bytes");

struct HeroDeleteRequestPayload {
	uint64_t charId;
};
static_assert(sizeof(HeroDeleteRequestPayload) == 8, "HeroDeleteRequestPayload must be 8 bytes");

struct HeroDeleteResponsePayload {
	uint16_t statusCode;
	uint16_t reserved;
	uint64_t charId;
};
static_assert(sizeof(HeroDeleteResponsePayload) == 12, "HeroDeleteResponsePayload must be 12 bytes");

struct HeroLoadRequestPayload {
	uint64_t charId;
};
static_assert(sizeof(HeroLoadRequestPayload) == 8, "HeroLoadRequestPayload must be 8 bytes");

struct HeroLoadResponsePayload {
	uint16_t statusCode;
	uint16_t reserved;
	uint64_t charId;
	RealmPlayerPack pack;
};
static_assert(sizeof(HeroLoadResponsePayload) == 12 + 1262, "HeroLoadResponsePayload must be 1274 bytes");

struct HeroSaveRequestPayload {
	uint64_t charId;
	RealmPlayerPack pack;
};
static_assert(sizeof(HeroSaveRequestPayload) == 8 + 1262, "HeroSaveRequestPayload must be 1270 bytes");

struct HeroSaveResponsePayload {
	uint16_t statusCode;
	uint16_t reserved;
	uint64_t charId;
};
static_assert(sizeof(HeroSaveResponsePayload) == 12, "HeroSaveResponsePayload must be 12 bytes");

struct StashDataHeader {
	uint16_t statusCode;
	uint16_t itemCount;
	uint32_t stashGold;
};
static_assert(sizeof(StashDataHeader) == 8, "StashDataHeader must be 8 bytes");
static_assert(offsetof(StashDataHeader, statusCode) == 0, "StashDataHeader.statusCode offset must be 0");
static_assert(offsetof(StashDataHeader, itemCount) == 2, "StashDataHeader.itemCount offset must be 2");
static_assert(offsetof(StashDataHeader, stashGold) == 4, "StashDataHeader.stashGold offset must be 4");

struct StashSaveResponsePayload {
	uint16_t statusCode;
	uint16_t savedItemCount;
	uint32_t stashGold;
};
static_assert(sizeof(StashSaveResponsePayload) == 8, "StashSaveResponsePayload must be 8 bytes");
static_assert(offsetof(StashSaveResponsePayload, statusCode) == 0, "StashSaveResponsePayload.statusCode offset must be 0");
static_assert(offsetof(StashSaveResponsePayload, savedItemCount) == 2, "StashSaveResponsePayload.savedItemCount offset must be 2");
static_assert(offsetof(StashSaveResponsePayload, stashGold) == 4, "StashSaveResponsePayload.stashGold offset must be 4");

struct GameCreateRequestPayload {
	uint64_t charId;
	char gameName[32];
	char password[32];
	uint8_t difficulty;
	uint8_t maxPlayers;
	uint8_t bIsHellfire;
	uint8_t tickRate;
	uint8_t gameSpeed;
	uint8_t levelDiffEnabled; // [77] 0=disabled, 1=enabled
	uint8_t levelDiffRange;   // [78] 1..49 when enabled, 0 when disabled
};
static_assert(sizeof(GameCreateRequestPayload) == 79, "GameCreateRequestPayload must be 79 bytes");
static_assert(offsetof(GameCreateRequestPayload, charId) == 0, "GameCreateRequestPayload.charId offset must be 0");
static_assert(offsetof(GameCreateRequestPayload, gameName) == 8, "GameCreateRequestPayload.gameName offset must be 8");
static_assert(offsetof(GameCreateRequestPayload, password) == 40, "GameCreateRequestPayload.password offset must be 40");
static_assert(offsetof(GameCreateRequestPayload, difficulty) == 72, "GameCreateRequestPayload.difficulty offset must be 72");
static_assert(offsetof(GameCreateRequestPayload, maxPlayers) == 73, "GameCreateRequestPayload.maxPlayers offset must be 73");
static_assert(offsetof(GameCreateRequestPayload, bIsHellfire) == 74, "GameCreateRequestPayload.bIsHellfire offset must be 74");
static_assert(offsetof(GameCreateRequestPayload, tickRate) == 75, "GameCreateRequestPayload.tickRate offset must be 75");
static_assert(offsetof(GameCreateRequestPayload, gameSpeed) == 76, "GameCreateRequestPayload.gameSpeed offset must be 76");
static_assert(offsetof(GameCreateRequestPayload, levelDiffEnabled) == 77, "GameCreateRequestPayload.levelDiffEnabled offset must be 77");
static_assert(offsetof(GameCreateRequestPayload, levelDiffRange) == 78, "GameCreateRequestPayload.levelDiffRange offset must be 78");

struct GameJoinRequestPayload {
	uint64_t charId;
	char gameName[32];
	char password[32];
};
static_assert(sizeof(GameJoinRequestPayload) == 72, "GameJoinRequestPayload must be 72 bytes");

struct GameCreateOrJoinResponsePayload {
	uint16_t statusCode;
	uint8_t difficulty;
	uint8_t playerSlot;
	uint64_t gameId;
	uint32_t terrainInitSeed;
	uint8_t bIsHellfire;
	uint8_t maxPlayers;
	uint8_t tickRate;
	uint8_t gameSpeed;
};
static_assert(sizeof(GameCreateOrJoinResponsePayload) == 20, "GameCreateOrJoinResponsePayload must be 20 bytes");
static_assert(offsetof(GameCreateOrJoinResponsePayload, statusCode) == 0, "GameCreateOrJoinResponsePayload.statusCode offset must be 0");
static_assert(offsetof(GameCreateOrJoinResponsePayload, difficulty) == 2, "GameCreateOrJoinResponsePayload.difficulty offset must be 2");
static_assert(offsetof(GameCreateOrJoinResponsePayload, playerSlot) == 3, "GameCreateOrJoinResponsePayload.playerSlot offset must be 3");
static_assert(offsetof(GameCreateOrJoinResponsePayload, gameId) == 4, "GameCreateOrJoinResponsePayload.gameId offset must be 4");
static_assert(offsetof(GameCreateOrJoinResponsePayload, terrainInitSeed) == 12, "GameCreateOrJoinResponsePayload.terrainInitSeed offset must be 12");
static_assert(offsetof(GameCreateOrJoinResponsePayload, bIsHellfire) == 16, "GameCreateOrJoinResponsePayload.bIsHellfire offset must be 16");
static_assert(offsetof(GameCreateOrJoinResponsePayload, maxPlayers) == 17, "GameCreateOrJoinResponsePayload.maxPlayers offset must be 17");
static_assert(offsetof(GameCreateOrJoinResponsePayload, tickRate) == 18, "GameCreateOrJoinResponsePayload.tickRate offset must be 18");
static_assert(offsetof(GameCreateOrJoinResponsePayload, gameSpeed) == 19, "GameCreateOrJoinResponsePayload.gameSpeed offset must be 19");

struct GameListFilterRequestPayload {
	char searchQuery[32];
	uint8_t difficultyFilter;
	uint8_t hideFullGames;
	uint8_t hidePasswordedGames;
	uint8_t reserved;
};
static_assert(sizeof(GameListFilterRequestPayload) == 36, "GameListFilterRequestPayload must be 36 bytes");

struct GameLobbyInfo {
	uint64_t gameId;
	char gameName[32];
	uint8_t difficulty;
	uint8_t currentPlayers;
	uint8_t maxPlayers;
	uint8_t passwordProtected;
	uint8_t gameSpeed;
	uint8_t minLevel; // [45] 0 when unrestricted
	uint8_t maxLevel; // [46] 0 when unrestricted
};
static_assert(sizeof(GameLobbyInfo) == 47, "GameLobbyInfo must be 47 bytes");
static_assert(offsetof(GameLobbyInfo, gameId) == 0, "GameLobbyInfo.gameId offset must be 0");
static_assert(offsetof(GameLobbyInfo, gameName) == 8, "GameLobbyInfo.gameName offset must be 8");
static_assert(offsetof(GameLobbyInfo, difficulty) == 40, "GameLobbyInfo.difficulty offset must be 40");
static_assert(offsetof(GameLobbyInfo, currentPlayers) == 41, "GameLobbyInfo.currentPlayers offset must be 41");
static_assert(offsetof(GameLobbyInfo, maxPlayers) == 42, "GameLobbyInfo.maxPlayers offset must be 42");
static_assert(offsetof(GameLobbyInfo, passwordProtected) == 43, "GameLobbyInfo.passwordProtected offset must be 43");
static_assert(offsetof(GameLobbyInfo, gameSpeed) == 44, "GameLobbyInfo.gameSpeed offset must be 44");
static_assert(offsetof(GameLobbyInfo, minLevel) == 45, "GameLobbyInfo.minLevel offset must be 45");
static_assert(offsetof(GameLobbyInfo, maxLevel) == 46, "GameLobbyInfo.maxLevel offset must be 46");

struct GameListResponsePayload {
	uint16_t statusCode;
	uint16_t gameCount;
	GameLobbyInfo games[MaxListedGames];
};
static_assert(sizeof(GameListResponsePayload) == 1508, "GameListResponsePayload must be 1508 bytes");
static_assert(sizeof(GameListResponsePayload) == 4 + 47 * MaxListedGames, "GameListResponsePayload size check");
static_assert(offsetof(GameListResponsePayload, statusCode) == 0, "GameListResponsePayload.statusCode offset must be 0");
static_assert(offsetof(GameListResponsePayload, gameCount) == 2, "GameListResponsePayload.gameCount offset must be 2");
static_assert(offsetof(GameListResponsePayload, games) == 4, "GameListResponsePayload.games offset must be 4");

struct FloorTransitionRequestPayload {
	uint64_t gameId;
	uint8_t fromLevel;
	uint8_t toLevel;
	uint8_t tileX;
	uint8_t tileY;
};
static_assert(sizeof(FloorTransitionRequestPayload) == 12, "FloorTransitionRequestPayload must be 12 bytes");

struct FloorTransitionResponsePayload {
	uint16_t statusCode;
	uint8_t currentLevel;
	uint8_t reserved;
};
static_assert(sizeof(FloorTransitionResponsePayload) == 4, "FloorTransitionResponsePayload must be 4 bytes");

struct MonsterDropRequestPayload {
	uint64_t gameId;
	uint8_t currlevel;
	uint8_t tileX;
	uint8_t tileY;
	uint8_t isUniqueMonster;
	uint16_t monsterIndex;
	int16_t monsterTypeOrUid;
	int32_t totalDamageDealt;
	int32_t maxSingleHitDealt;
	uint32_t combatDurationMs;
};
static_assert(sizeof(MonsterDropRequestPayload) == 28, "MonsterDropRequestPayload must be 28 bytes");
static_assert(offsetof(MonsterDropRequestPayload, gameId) == 0, "MonsterDropRequestPayload.gameId offset must be 0");
static_assert(offsetof(MonsterDropRequestPayload, currlevel) == 8, "MonsterDropRequestPayload.currlevel offset must be 8");
static_assert(offsetof(MonsterDropRequestPayload, monsterIndex) == 12, "MonsterDropRequestPayload.monsterIndex offset must be 12");
static_assert(offsetof(MonsterDropRequestPayload, totalDamageDealt) == 16, "MonsterDropRequestPayload.totalDamageDealt offset must be 16");
static_assert(offsetof(MonsterDropRequestPayload, maxSingleHitDealt) == 20, "MonsterDropRequestPayload.maxSingleHitDealt offset must be 20");
static_assert(offsetof(MonsterDropRequestPayload, combatDurationMs) == 24, "MonsterDropRequestPayload.combatDurationMs offset must be 24");

enum class DungeonContainerType : uint8_t {
	ChestStandard = 0,   // Standard / Small / Medium / Large Chests (uses chestQuality = 0..2)
	Barrel = 1,          // Barrels / Urns / Pods (OBJ_BARREL, OBJ_BARRELEX, OBJ_POD, OBJ_URN)
	Sarcophagus = 2,     // Sarcophagi (OBJ_SARC)
	WeaponRack = 3,      // Weapon Racks (OBJ_WEAPONRACK)
	ArmorStand = 4,      // Armor Stands (OBJ_ARMORSTAND)
	DecapitatedBody = 5, // Decapitated Bodies / Skeletons / Corpses (OBJ_DECAP, OBJ_TNUDEM1..4, OBJ_TORTURE1..5, OBJ_PEDISTAL)
	BookshelfOrTome = 6, // Bookshelves / Bookcases / Tomes (OBJ_BOOKCASE, OBJ_BOOKCANDLE, OBJ_BOOKSTAND, OBJ_LIBBOOK)
};

struct ChestDropRequestPayload {
	uint64_t gameId;
	uint8_t currlevel;
	uint8_t tileX;
	uint8_t tileY;
	uint8_t chestQuality;
	uint16_t objectIndex;
	uint8_t containerType;
	uint8_t reserved;
};
static_assert(sizeof(ChestDropRequestPayload) == 16, "ChestDropRequestPayload must be 16 bytes");
static_assert(offsetof(ChestDropRequestPayload, gameId) == 0, "ChestDropRequestPayload.gameId offset must be 0");
static_assert(offsetof(ChestDropRequestPayload, objectIndex) == 12, "ChestDropRequestPayload.objectIndex offset must be 12");
static_assert(offsetof(ChestDropRequestPayload, containerType) == 14, "ChestDropRequestPayload.containerType offset must be 14");

struct OracleDroppedItemEntry {
	uint64_t itemUid;
	RealmCmdGItem dropCmd;
	PkItemStruct packed;
	uint8_t reserved;
};
static_assert(sizeof(OracleDroppedItemEntry) == 58, "OracleDroppedItemEntry must be 58 bytes");
static_assert(offsetof(OracleDroppedItemEntry, itemUid) == 0, "OracleDroppedItemEntry.itemUid offset must be 0");
static_assert(offsetof(OracleDroppedItemEntry, dropCmd) == 8, "OracleDroppedItemEntry.dropCmd offset must be 8");
static_assert(offsetof(OracleDroppedItemEntry, packed) == 38, "OracleDroppedItemEntry.packed offset must be 38");
static_assert(offsetof(OracleDroppedItemEntry, reserved) == 57, "OracleDroppedItemEntry.reserved offset must be 57");

struct MonsterOrChestDropResponsePayload {
	uint16_t statusCode;
	uint8_t dropCount;
	uint8_t currlevel;
	uint32_t awardedExp;
	OracleDroppedItemEntry drops[MaxDropsPerKill];
};
static_assert(sizeof(MonsterOrChestDropResponsePayload) == 8 + 58 * MaxDropsPerKill, "MonsterOrChestDropResponsePayload must be 240 bytes");
static_assert(offsetof(MonsterOrChestDropResponsePayload, statusCode) == 0, "MonsterOrChestDropResponsePayload.statusCode offset must be 0");
static_assert(offsetof(MonsterOrChestDropResponsePayload, dropCount) == 2, "MonsterOrChestDropResponsePayload.dropCount offset must be 2");
static_assert(offsetof(MonsterOrChestDropResponsePayload, currlevel) == 3, "MonsterOrChestDropResponsePayload.currlevel offset must be 3");
static_assert(offsetof(MonsterOrChestDropResponsePayload, awardedExp) == 4, "MonsterOrChestDropResponsePayload.awardedExp offset must be 4");
static_assert(offsetof(MonsterOrChestDropResponsePayload, drops) == 8, "MonsterOrChestDropResponsePayload.drops offset must be 8");

struct ItemPickupRequestPayload {
	uint64_t gameId;
	uint64_t itemUid;
	uint8_t currlevel;
	uint8_t tileX;
	uint8_t tileY;
	uint8_t reserved;
	uint32_t iSeed;
	uint16_t idx;
	uint16_t iCreateInfo;
};
static_assert(sizeof(ItemPickupRequestPayload) == 28, "ItemPickupRequestPayload must be 28 bytes");
static_assert(offsetof(ItemPickupRequestPayload, gameId) == 0, "ItemPickupRequestPayload.gameId offset must be 0");
static_assert(offsetof(ItemPickupRequestPayload, itemUid) == 8, "ItemPickupRequestPayload.itemUid offset must be 8");
static_assert(offsetof(ItemPickupRequestPayload, currlevel) == 16, "ItemPickupRequestPayload.currlevel offset must be 16");
static_assert(offsetof(ItemPickupRequestPayload, tileX) == 17, "ItemPickupRequestPayload.tileX offset must be 17");
static_assert(offsetof(ItemPickupRequestPayload, tileY) == 18, "ItemPickupRequestPayload.tileY offset must be 18");
static_assert(offsetof(ItemPickupRequestPayload, reserved) == 19, "ItemPickupRequestPayload.reserved offset must be 19");
static_assert(offsetof(ItemPickupRequestPayload, iSeed) == 20, "ItemPickupRequestPayload.iSeed offset must be 20");
static_assert(offsetof(ItemPickupRequestPayload, idx) == 24, "ItemPickupRequestPayload.idx offset must be 24");
static_assert(offsetof(ItemPickupRequestPayload, iCreateInfo) == 26, "ItemPickupRequestPayload.iCreateInfo offset must be 26");

struct ItemPickupResponsePayload {
	uint16_t statusCode;
	uint16_t reserved;
	uint64_t itemUid;
	PkItemStruct item;
};
static_assert(sizeof(ItemPickupResponsePayload) == 31, "ItemPickupResponsePayload must be 31 bytes");
static_assert(offsetof(ItemPickupResponsePayload, statusCode) == 0, "ItemPickupResponsePayload.statusCode offset must be 0");
static_assert(offsetof(ItemPickupResponsePayload, reserved) == 2, "ItemPickupResponsePayload.reserved offset must be 2");
static_assert(offsetof(ItemPickupResponsePayload, itemUid) == 4, "ItemPickupResponsePayload.itemUid offset must be 4");
static_assert(offsetof(ItemPickupResponsePayload, item) == 12, "ItemPickupResponsePayload.item offset must be 12");

struct ItemDropRequestPayload {
	uint64_t gameId;
	uint8_t currlevel;
	uint8_t tileX;
	uint8_t tileY;
	uint8_t reserved;
	PkItemStruct item;
};
static_assert(sizeof(ItemDropRequestPayload) == 31, "ItemDropRequestPayload must be 31 bytes");
static_assert(offsetof(ItemDropRequestPayload, gameId) == 0, "ItemDropRequestPayload.gameId offset must be 0");
static_assert(offsetof(ItemDropRequestPayload, currlevel) == 8, "ItemDropRequestPayload.currlevel offset must be 8");
static_assert(offsetof(ItemDropRequestPayload, tileX) == 9, "ItemDropRequestPayload.tileX offset must be 9");
static_assert(offsetof(ItemDropRequestPayload, tileY) == 10, "ItemDropRequestPayload.tileY offset must be 10");
static_assert(offsetof(ItemDropRequestPayload, reserved) == 11, "ItemDropRequestPayload.reserved offset must be 11");
static_assert(offsetof(ItemDropRequestPayload, item) == 12, "ItemDropRequestPayload.item offset must be 12");

struct ItemDropResponsePayload {
	uint16_t statusCode;
	uint16_t reserved;
	OracleDroppedItemEntry dropped;
};
static_assert(sizeof(ItemDropResponsePayload) == 62, "ItemDropResponsePayload must be 62 bytes");
static_assert(offsetof(ItemDropResponsePayload, statusCode) == 0, "ItemDropResponsePayload.statusCode offset must be 0");
static_assert(offsetof(ItemDropResponsePayload, reserved) == 2, "ItemDropResponsePayload.reserved offset must be 2");
static_assert(offsetof(ItemDropResponsePayload, dropped) == 4, "ItemDropResponsePayload.dropped offset must be 4");

struct ChatMessageEntry {
	uint64_t messageId;                  // [0..7]
	uint64_t timestampSec;               // [8..15]
	uint8_t channelId;                   // [16]
	uint8_t senderClass;                 // [17] 0=War,1=Rog,2=Sor,3=Mnk,4=Brd,5=Slayer
	uint8_t senderLevel;                 // [18] 1..50
	uint8_t senderKillLevel;             // [19] 0..4
	uint8_t flags;                       // [20] RealmChatMessageFlags
	uint8_t senderRole;                  // [21] AccountStaffRole (0=Player, 1=MOD, 2=GM, 3=ADMIN)
	uint8_t reserved[2];                 // [22..23] reserved zero
	char senderName[32];                 // [24..55]
	char text[MaxChatMessageLength];     // [56..215]
};
static_assert(sizeof(ChatMessageEntry) == 216, "ChatMessageEntry must be 216 bytes");
static_assert(offsetof(ChatMessageEntry, senderRole) == 21, "senderRole offset 21");
static_assert(offsetof(ChatMessageEntry, senderName) == 24, "senderName offset 24");
static_assert(offsetof(ChatMessageEntry, text) == 56, "text offset 56");

struct ChatJoinChannelRequestPayload {
	uint64_t charId;      // [0..7]
	uint8_t channelId;    // [8] 0=General, 1=Trade, 2=LFG, 3=Torment
	uint8_t reserved[7];  // [9..15]
};
static_assert(sizeof(ChatJoinChannelRequestPayload) == 16, "ChatJoinChannelRequestPayload must be 16 bytes");
static_assert(offsetof(ChatJoinChannelRequestPayload, channelId) == 8, "channelId offset 8");

struct ChatSendRequestPayload {
	uint8_t channelId;                   // [0]
	uint8_t reserved[7];                 // [1..7]
	char text[MaxChatMessageLength];     // [8..167]
};
static_assert(sizeof(ChatSendRequestPayload) == 168, "ChatSendRequestPayload must be 168 bytes");
static_assert(offsetof(ChatSendRequestPayload, text) == 8, "text offset 8");

struct ChatSendResponsePayload {
	uint16_t statusCode;  // [0..1]
	uint8_t channelId;    // [2]
	uint8_t reserved[5];  // [3..7]
	uint64_t messageId;   // [8..15]
};
static_assert(sizeof(ChatSendResponsePayload) == 16, "ChatSendResponsePayload must be 16 bytes");

struct ChatPollRequestPayload {
	uint64_t afterMessageId; // [0..7]
	uint8_t channelId;       // [8]
	uint8_t reserved[7];     // [9..15]
};
static_assert(sizeof(ChatPollRequestPayload) == 16, "ChatPollRequestPayload must be 16 bytes");

struct ChatChannelFeedResponsePayload {
	uint16_t statusCode;                            // [0..1]
	uint8_t channelId;                              // [2]
	uint8_t messageCount;                           // [3] 0..16
	uint16_t channelUsers;                          // [4..5]
	uint16_t reserved;                              // [6..7]
	uint64_t latestMessageId;                       // [8..15]
	ChatMessageEntry messages[MaxChatHistoryBatch]; // [16..3471]
};
static_assert(sizeof(ChatChannelFeedResponsePayload) == 3472, "ChatChannelFeedResponsePayload must be 3472 bytes");
static_assert(offsetof(ChatChannelFeedResponsePayload, latestMessageId) == 8, "latestMessageId offset 8");
static_assert(offsetof(ChatChannelFeedResponsePayload, messages) == 16, "messages offset 16");

struct ChatChannelRosterEntry {
	char heroName[32];       // [0..31]
	uint8_t heroClass;       // [32]
	uint8_t heroLevel;       // [33]
	uint8_t roleBadge;       // [34] 0=Player, 1=MOD, 2=GM, 3=ADMIN
	uint8_t diabloKillLevel; // [35] >=3 Torment Crown
};
static_assert(sizeof(ChatChannelRosterEntry) == 36, "ChatChannelRosterEntry must be 36 bytes");
static_assert(offsetof(ChatChannelRosterEntry, roleBadge) == 34, "ChatChannelRosterEntry.roleBadge offset must be 34");

struct ChatChannelRosterNotifyPayload {
	uint8_t channelId;                                       // [0]
	uint8_t entryCount;                                      // [1] 0..32
	uint16_t totalOccupants;                                 // [2..3]
	char channelName[32];                                    // [4..35]
	ChatChannelRosterEntry entries[MaxChannelRosterEntries]; // [36..1187]
};
static_assert(sizeof(ChatChannelRosterNotifyPayload) == 1188, "ChatChannelRosterNotifyPayload must be 1188 bytes");
static_assert(offsetof(ChatChannelRosterNotifyPayload, channelName) == 4, "channelName offset 4");
static_assert(offsetof(ChatChannelRosterNotifyPayload, entries) == 36, "entries offset 36");

struct WardenChallengePayload {
	uint64_t challengeId;
	uint8_t wardenNonce[16];
	uint8_t tableId;
	uint8_t reserved;
	uint16_t sliceIndex;
};
static_assert(sizeof(WardenChallengePayload) == 28, "WardenChallengePayload must be 28 bytes");
static_assert(offsetof(WardenChallengePayload, challengeId) == 0, "WardenChallengePayload.challengeId offset must be 0");
static_assert(offsetof(WardenChallengePayload, wardenNonce) == 8, "WardenChallengePayload.wardenNonce offset must be 8");
static_assert(offsetof(WardenChallengePayload, tableId) == 24, "WardenChallengePayload.tableId offset must be 24");
static_assert(offsetof(WardenChallengePayload, reserved) == 25, "WardenChallengePayload.reserved offset must be 25");
static_assert(offsetof(WardenChallengePayload, sliceIndex) == 26, "WardenChallengePayload.sliceIndex offset must be 26");

struct WardenResponsePayload {
	uint64_t challengeId;
	uint64_t clientMonotonicMs;
	uint32_t anomalyFlags;
	uint8_t sliceBlake2b[32];
};
static_assert(sizeof(WardenResponsePayload) == 52, "WardenResponsePayload must be 52 bytes");
static_assert(offsetof(WardenResponsePayload, challengeId) == 0, "WardenResponsePayload.challengeId offset must be 0");
static_assert(offsetof(WardenResponsePayload, clientMonotonicMs) == 8, "WardenResponsePayload.clientMonotonicMs offset must be 8");
static_assert(offsetof(WardenResponsePayload, anomalyFlags) == 16, "WardenResponsePayload.anomalyFlags offset must be 16");
static_assert(offsetof(WardenResponsePayload, sliceBlake2b) == 20, "WardenResponsePayload.sliceBlake2b offset must be 20");

struct WardenVerdictPayload {
	uint16_t statusCode;
	uint16_t reserved;
	uint32_t driftPermille;
	uint64_t challengeId;
};
static_assert(sizeof(WardenVerdictPayload) == 16, "WardenVerdictPayload must be 16 bytes");
static_assert(offsetof(WardenVerdictPayload, statusCode) == 0, "WardenVerdictPayload.statusCode offset must be 0");
static_assert(offsetof(WardenVerdictPayload, reserved) == 2, "WardenVerdictPayload.reserved offset must be 2");
static_assert(offsetof(WardenVerdictPayload, driftPermille) == 4, "WardenVerdictPayload.driftPermille offset must be 4");
static_assert(offsetof(WardenVerdictPayload, challengeId) == 8, "WardenVerdictPayload.challengeId offset must be 8");

struct ShopBuyRequestPayload {
	uint64_t gameId;
	PkItemStruct item;
	uint8_t reserved;
};
static_assert(sizeof(ShopBuyRequestPayload) == 28, "ShopBuyRequestPayload must be 28 bytes");
static_assert(offsetof(ShopBuyRequestPayload, gameId) == 0, "ShopBuyRequestPayload.gameId offset must be 0");
static_assert(offsetof(ShopBuyRequestPayload, item) == 8, "ShopBuyRequestPayload.item offset must be 8");
static_assert(offsetof(ShopBuyRequestPayload, reserved) == 27, "ShopBuyRequestPayload.reserved offset must be 27");

struct ShopBuyResponsePayload {
	uint16_t statusCode;   // RealmStatus::OK, ERR_SHOP_INSUFFICIENT_GOLD, ERR_SHOP_ITEM_INVALID, etc.
	uint16_t reserved;
	uint64_t itemUid;      // Newly minted item_ledger UID (InInventoryOrStash)
	uint32_t goldCost;     // Authoritative gold deducted (100,000 for stat elixirs, _iIvalue for vendor items)
	int32_t remainingGold; // Authoritative remaining player gold
	PkItemStruct item;     // Authoritative purchased item
};
static_assert(sizeof(ShopBuyResponsePayload) == 39, "ShopBuyResponsePayload must be 39 bytes");
static_assert(offsetof(ShopBuyResponsePayload, statusCode) == 0, "ShopBuyResponsePayload.statusCode offset must be 0");
static_assert(offsetof(ShopBuyResponsePayload, reserved) == 2, "ShopBuyResponsePayload.reserved offset must be 2");
static_assert(offsetof(ShopBuyResponsePayload, itemUid) == 4, "ShopBuyResponsePayload.itemUid offset must be 4");
static_assert(offsetof(ShopBuyResponsePayload, goldCost) == 12, "ShopBuyResponsePayload.goldCost offset must be 12");
static_assert(offsetof(ShopBuyResponsePayload, remainingGold) == 16, "ShopBuyResponsePayload.remainingGold offset must be 16");
static_assert(offsetof(ShopBuyResponsePayload, item) == 20, "ShopBuyResponsePayload.item offset must be 20");

struct ItemRepairRequestPayload {
	uint64_t gameId;
	PkItemStruct item;
	uint8_t isEquippedSlot; // 1 = InvBody equipped slot, 0 = InvList inventory slot
};
static_assert(sizeof(ItemRepairRequestPayload) == 28, "ItemRepairRequestPayload must be 28 bytes");
static_assert(offsetof(ItemRepairRequestPayload, gameId) == 0, "ItemRepairRequestPayload.gameId offset must be 0");
static_assert(offsetof(ItemRepairRequestPayload, item) == 8, "ItemRepairRequestPayload.item offset must be 8");
static_assert(offsetof(ItemRepairRequestPayload, isEquippedSlot) == 27, "ItemRepairRequestPayload.isEquippedSlot offset must be 27");

struct ItemRepairResponsePayload {
	uint16_t statusCode;               // RealmStatus::OK, ERR_SHOP_INSUFFICIENT_GOLD, ERR_SHOP_ITEM_INVALID, etc.
	uint16_t repairMultiplierPermille; // 1000 = 1.0x standard repair cost
	uint32_t goldCost;                 // Authoritative gold deducted
	int32_t remainingGold;             // Authoritative remaining player gold
	PkItemStruct repairedItem;         // Repaired item (bDur = bMDur)
};
static_assert(sizeof(ItemRepairResponsePayload) == 31, "ItemRepairResponsePayload must be 31 bytes");
static_assert(offsetof(ItemRepairResponsePayload, statusCode) == 0, "ItemRepairResponsePayload.statusCode offset must be 0");
static_assert(offsetof(ItemRepairResponsePayload, repairMultiplierPermille) == 2, "ItemRepairResponsePayload.repairMultiplierPermille offset must be 2");
static_assert(offsetof(ItemRepairResponsePayload, goldCost) == 4, "ItemRepairResponsePayload.goldCost offset must be 4");
static_assert(offsetof(ItemRepairResponsePayload, remainingGold) == 8, "ItemRepairResponsePayload.remainingGold offset must be 8");
static_assert(offsetof(ItemRepairResponsePayload, repairedItem) == 12, "ItemRepairResponsePayload.repairedItem offset must be 12");

struct ShopSellRequestPayload {
	uint64_t gameId;
	PkItemStruct item;
	uint8_t reserved;
};
static_assert(sizeof(ShopSellRequestPayload) == 28, "ShopSellRequestPayload must be 28 bytes");
static_assert(offsetof(ShopSellRequestPayload, gameId) == 0, "ShopSellRequestPayload.gameId offset must be 0");
static_assert(offsetof(ShopSellRequestPayload, item) == 8, "ShopSellRequestPayload.item offset must be 8");
static_assert(offsetof(ShopSellRequestPayload, reserved) == 27, "ShopSellRequestPayload.reserved offset must be 27");

struct ShopSellResponsePayload {
	uint16_t statusCode;   // RealmStatus::OK, ERR_SHOP_ITEM_INVALID, ERR_GAME_NOT_FOUND, ERR_UNAUTHORIZED
	uint16_t reserved;     // 0
	uint64_t retiredUid;   // Retired item_ledger item_uid (ConsumedOrSold)
	uint32_t goldEarned;   // Authoritative gold proceeds: max(1, effectiveValue / 4)
	int32_t remainingGold; // Updated combined verified Hero+Stash gold pool
};
static_assert(sizeof(ShopSellResponsePayload) == 20, "ShopSellResponsePayload must be 20 bytes");
static_assert(offsetof(ShopSellResponsePayload, statusCode) == 0, "ShopSellResponsePayload.statusCode offset must be 0");
static_assert(offsetof(ShopSellResponsePayload, reserved) == 2, "ShopSellResponsePayload.reserved offset must be 2");
static_assert(offsetof(ShopSellResponsePayload, retiredUid) == 4, "ShopSellResponsePayload.retiredUid offset must be 4");
static_assert(offsetof(ShopSellResponsePayload, goldEarned) == 12, "ShopSellResponsePayload.goldEarned offset must be 12");
static_assert(offsetof(ShopSellResponsePayload, remainingGold) == 16, "ShopSellResponsePayload.remainingGold offset must be 16");

struct GameRelaySendRequestHeader {
	uint64_t gameId;        // offset 0..7  (8 bytes)
	uint8_t targetMask;     // offset 8     Bitmask of destination slots 0..3 (0x0F = broadcast to all other players)
	uint8_t packetFlags;    // offset 9     Reserved (0)
	uint16_t payloadLength; // offset 10..11 Bytes immediately following header (1..MaxRelayPayloadBytes)
};
static_assert(sizeof(GameRelaySendRequestHeader) == 12, "GameRelaySendRequestHeader must be 12 bytes");
static_assert(offsetof(GameRelaySendRequestHeader, gameId) == 0, "gameId offset 0");
static_assert(offsetof(GameRelaySendRequestHeader, targetMask) == 8, "targetMask offset 8");
static_assert(offsetof(GameRelaySendRequestHeader, packetFlags) == 9, "packetFlags offset 9");
static_assert(offsetof(GameRelaySendRequestHeader, payloadLength) == 10, "payloadLength offset 10");

struct GameRelayPacketNotifyHeader {
	uint64_t gameId;        // offset 0..7  (8 bytes)
	uint8_t senderSlot;     // offset 8     Server-authenticated sender slot (0..3)
	uint8_t packetFlags;    // offset 9     Echoed from sender
	uint16_t payloadLength; // offset 10..11 Bytes immediately following header
};
static_assert(sizeof(GameRelayPacketNotifyHeader) == 12, "GameRelayPacketNotifyHeader must be 12 bytes");
static_assert(offsetof(GameRelayPacketNotifyHeader, gameId) == 0, "gameId offset 0");
static_assert(offsetof(GameRelayPacketNotifyHeader, senderSlot) == 8, "senderSlot offset 8");
static_assert(offsetof(GameRelayPacketNotifyHeader, packetFlags) == 9, "packetFlags offset 9");
static_assert(offsetof(GameRelayPacketNotifyHeader, payloadLength) == 10, "payloadLength offset 10");

struct GameRelayPeersNotifyPayload {
	uint64_t gameId;         // offset 0..7   (8 bytes)
	uint8_t selfSlot;        // offset 8
	uint8_t activeSlotMask;  // offset 9
	uint8_t maxSlots;        // offset 10
	uint8_t hostSlot;        // offset 11     Lowest active slot 0..3
	char slotNames[4][32];   // offset 12..139
	uint64_t slotCharIds[4]; // offset 140..171
};
static_assert(sizeof(GameRelayPeersNotifyPayload) == 172, "GameRelayPeersNotifyPayload must be 172 bytes");
static_assert(offsetof(GameRelayPeersNotifyPayload, selfSlot) == 8, "selfSlot offset 8");
static_assert(offsetof(GameRelayPeersNotifyPayload, activeSlotMask) == 9, "activeSlotMask offset 9");
static_assert(offsetof(GameRelayPeersNotifyPayload, maxSlots) == 10, "maxSlots offset 10");
static_assert(offsetof(GameRelayPeersNotifyPayload, hostSlot) == 11, "hostSlot offset 11");
static_assert(offsetof(GameRelayPeersNotifyPayload, slotNames) == 12, "slotNames offset 12");
static_assert(offsetof(GameRelayPeersNotifyPayload, slotCharIds) == 140, "slotCharIds offset 140");

struct TradeRequestPayload {
	uint64_t gameId;       // offset 0
	uint64_t targetCharId; // offset 8 (from GameRelayPeersNotifyPayload::slotCharIds[peerSlot])
};
static_assert(sizeof(TradeRequestPayload) == 16, "TradeRequestPayload must be 16 bytes");
static_assert(offsetof(TradeRequestPayload, targetCharId) == 8, "targetCharId offset 8");

struct TradeRequestResponsePayload {
	uint16_t statusCode;    // offset 0
	uint16_t reserved;      // offset 2
	uint64_t tradeId;       // offset 4
	uint64_t partnerCharId; // offset 12
	char partnerName[32];   // offset 20
};
static_assert(sizeof(TradeRequestResponsePayload) == 52, "TradeRequestResponsePayload must be 52 bytes");
static_assert(offsetof(TradeRequestResponsePayload, tradeId) == 4, "tradeId offset 4");
static_assert(offsetof(TradeRequestResponsePayload, partnerName) == 20, "partnerName offset 20");

struct TradeSetOfferRequestPayload {
	uint64_t gameId;                              // offset 0
	uint64_t tradeId;                             // offset 8
	uint32_t offeredGold;                         // offset 16
	uint8_t itemCount;                            // offset 20 (0 .. 8)
	uint8_t pollOnly;                             // offset 21 (1 = query current state without modifying; 0 = set/update offer)
	uint16_t reserved;                            // offset 22
	uint64_t offeredItemUids[MaxTradeOfferItems]; // offset 24 (64B; 0 if server resolves by canonical PkItemStruct match)
	PkItemStruct offeredItems[MaxTradeOfferItems]; // offset 88 (152B; canonical AllItemsList wire indices)
};
static_assert(sizeof(TradeSetOfferRequestPayload) == 240, "TradeSetOfferRequestPayload must be 240 bytes");
static_assert(offsetof(TradeSetOfferRequestPayload, offeredGold) == 16, "offeredGold offset 16");
static_assert(offsetof(TradeSetOfferRequestPayload, offeredItemUids) == 24, "offeredItemUids offset 24");
static_assert(offsetof(TradeSetOfferRequestPayload, offeredItems) == 88, "offeredItems offset 88");

struct TradeUpdateNotifyPayload {
	uint16_t statusCode;                           // offset 0
	uint8_t selfConfirmed;                         // offset 2 (1 if caller confirmed current offerHash; reset to 0 on any offer change)
	uint8_t partnerConfirmed;                      // offset 3 (1 if partner confirmed current offerHash; reset to 0 on any offer change)
	uint64_t tradeId;                              // offset 4
	uint64_t offerHash;                            // offset 12 (deterministic 64-bit BLAKE2b digest over both sides' locked offers)
	uint32_t selfGold;                             // offset 20
	uint32_t partnerGold;                          // offset 24
	uint8_t selfItemCount;                         // offset 28 (0 .. 8)
	uint8_t partnerItemCount;                      // offset 29 (0 .. 8)
	uint16_t reserved;                             // offset 30
	PkItemStruct selfItems[MaxTradeOfferItems];    // offset 32 (152B)
	PkItemStruct partnerItems[MaxTradeOfferItems]; // offset 184 (152B)
};
static_assert(sizeof(TradeUpdateNotifyPayload) == 336, "TradeUpdateNotifyPayload must be 336 bytes");
static_assert(offsetof(TradeUpdateNotifyPayload, offerHash) == 12, "offerHash offset 12");
static_assert(offsetof(TradeUpdateNotifyPayload, selfItems) == 32, "selfItems offset 32");
static_assert(offsetof(TradeUpdateNotifyPayload, partnerItems) == 184, "partnerItems offset 184");

struct TradeConfirmRequestPayload {
	uint64_t gameId;            // offset 0
	uint64_t tradeId;           // offset 8
	uint64_t expectedOfferHash; // offset 16 (must equal latest TradeUpdateNotifyPayload::offerHash)
};
static_assert(sizeof(TradeConfirmRequestPayload) == 24, "TradeConfirmRequestPayload must be 24 bytes");
static_assert(offsetof(TradeConfirmRequestPayload, expectedOfferHash) == 16, "expectedOfferHash offset 16");

struct TradeFinalizeResponsePayload {
	uint16_t statusCode;                            // offset 0
	uint8_t waitingForPartner;                      // offset 2 (1 = self confirmed, waiting for partner; 0 = finalized or failed)
	uint8_t reserved;                               // offset 3
	uint64_t tradeId;                               // offset 4
	uint64_t offerHash;                             // offset 12
	uint32_t goldReceived;                          // offset 20
	uint32_t goldSent;                              // offset 24
	int32_t remainingGold;                          // offset 28
	uint8_t receivedItemCount;                      // offset 32 (0 .. 8)
	uint8_t sentItemCount;                          // offset 33 (0 .. 8)
	uint16_t reserved2;                             // offset 34
	PkItemStruct receivedItems[MaxTradeOfferItems]; // offset 36 (152B)
};
static_assert(sizeof(TradeFinalizeResponsePayload) == 188, "TradeFinalizeResponsePayload must be 188 bytes");
static_assert(offsetof(TradeFinalizeResponsePayload, receivedItems) == 36, "receivedItems offset 36");

struct TradeCancelRequestPayload {
	uint64_t gameId;  // offset 0
	uint64_t tradeId; // offset 8 (0 = cancel any active trade in gameId involving caller)
};
static_assert(sizeof(TradeCancelRequestPayload) == 16, "TradeCancelRequestPayload must be 16 bytes");

struct TradeCancelResponsePayload {
	uint16_t statusCode; // offset 0
	uint16_t reserved;   // offset 2
	uint64_t tradeId;    // offset 4
};
static_assert(sizeof(TradeCancelResponsePayload) == 12, "TradeCancelResponsePayload must be 12 bytes");

struct RealmStatsResponsePayload {
	uint16_t statusCode;    // [0..1]   0 = OK
	uint16_t reserved;      // [2..3]   0
	uint32_t playersOnline; // [4..7]   Total authenticated sessions online (lobby + in-game)
	uint32_t playersInGame; // [8..11]  Authenticated sessions currently seated in an active game
	uint32_t activeGames;   // [12..15] Current count of active non-empty games
};
static_assert(sizeof(RealmStatsResponsePayload) == 16, "RealmStatsResponsePayload must be 16 bytes");
static_assert(offsetof(RealmStatsResponsePayload, statusCode) == 0, "statusCode offset");
static_assert(offsetof(RealmStatsResponsePayload, reserved) == 2, "reserved offset");
static_assert(offsetof(RealmStatsResponsePayload, playersOnline) == 4, "playersOnline offset");
static_assert(offsetof(RealmStatsResponsePayload, playersInGame) == 8, "playersInGame offset");
static_assert(offsetof(RealmStatsResponsePayload, activeGames) == 12, "activeGames offset");

struct ChatRosterPingEntry {
	char heroName[32]; // [0..31]  NUL-terminated character name
	uint16_t pingMs;   // [32..33] Smoothed RTT in ms (0xFFFF = unknown / not yet reported)
	uint16_t reserved; // [34..35] 0
};
static_assert(sizeof(ChatRosterPingEntry) == 36, "ChatRosterPingEntry must be 36 bytes");
static_assert(offsetof(ChatRosterPingEntry, heroName) == 0, "ChatRosterPingEntry::heroName offset");
static_assert(offsetof(ChatRosterPingEntry, pingMs) == 32, "ChatRosterPingEntry::pingMs offset");
static_assert(offsetof(ChatRosterPingEntry, reserved) == 34, "ChatRosterPingEntry::reserved offset");

struct ChatRosterPingsResponsePayload {
	uint16_t statusCode;               // [0..1]   0 = OK
	uint8_t channelId;                 // [2]      Channel ID
	uint8_t entryCount;                // [3]      0..32
	uint32_t reserved;                 // [4..7]   0
	ChatRosterPingEntry entries[32];   // [8..1159]
};
static_assert(sizeof(ChatRosterPingsResponsePayload) == 1160, "ChatRosterPingsResponsePayload must be 1160 bytes");
static_assert(offsetof(ChatRosterPingsResponsePayload, statusCode) == 0, "ChatRosterPingsResponsePayload::statusCode offset");
static_assert(offsetof(ChatRosterPingsResponsePayload, channelId) == 2, "ChatRosterPingsResponsePayload::channelId offset");
static_assert(offsetof(ChatRosterPingsResponsePayload, entryCount) == 3, "ChatRosterPingsResponsePayload::entryCount offset");
static_assert(offsetof(ChatRosterPingsResponsePayload, reserved) == 4, "ChatRosterPingsResponsePayload::reserved offset");
static_assert(offsetof(ChatRosterPingsResponsePayload, entries) == 8, "ChatRosterPingsResponsePayload::entries offset");

// Task A39: Unsolicited Escrow Trade Partner Notifications (0x032B..0x032C)
enum TradeCancelReason : uint8_t {
	TRADE_CANCEL_REASON_CANCELLED = 0,
	TRADE_CANCEL_REASON_DECLINED = 1,
	TRADE_CANCEL_REASON_DISCONNECTED = 2,
};

struct TradeIncomingNotifyPayload {
	uint64_t gameId;            // [0..7]
	uint64_t tradeId;           // [8..15]
	uint64_t initiatorCharId;   // [16..23] pass back in OP_TRADE_REQUEST_REQ to accept
	uint32_t reserved;          // [24..27]
	char initiatorName[32];     // [28..59]
};
static_assert(sizeof(TradeIncomingNotifyPayload) == 60, "TradeIncomingNotifyPayload must be 60 bytes");

struct TradeCancelNotifyPayload {
	uint64_t gameId;        // [0..7]
	uint64_t tradeId;       // [8..15]
	uint8_t reason;         // [16] TradeCancelReason
	uint8_t reserved[3];    // [17..19]
	char actorName[32];     // [20..51]
};
static_assert(sizeof(TradeCancelNotifyPayload) == 52, "TradeCancelNotifyPayload must be 52 bytes");

// Task A41: Anonymous Server Polls (0x040C..0x040F)
struct PollVoteRequestPayload {
	uint32_t pollId;        // [0..3]
	uint8_t optionIndex;    // [4] 0..3
	uint8_t reserved[3];    // [5..7]
};
static_assert(sizeof(PollVoteRequestPayload) == 8, "PollVoteRequestPayload must be 8 bytes");

struct PollActiveResponsePayload {
	uint16_t statusCode;        // [0..1]
	uint8_t hasActivePoll;      // [2] 0 = none, 1 = active
	uint8_t optionCount;        // [3] 2..4
	uint8_t hasVoted;           // [4] 0 = not voted yet, 1 = already voted
	uint8_t votedOption;        // [5] 0..3 if hasVoted==1, else 0xFF
	uint16_t reserved;          // [6..7]
	uint32_t pollId;            // [8..11]
	uint32_t totalVotes;        // [12..15]
	uint32_t optionVotes[4];    // [16..31]
	char question[160];         // [32..191]
	char options[4][64];        // [192..447]
};
static_assert(sizeof(PollActiveResponsePayload) == 448, "PollActiveResponsePayload must be 448 bytes");

// Task A42: Live Friends List & Online / In-Game Status (0x0410..0x0413)
enum FriendOnlineStatus : uint8_t {
	FRIEND_STATUS_OFFLINE = 0,
	FRIEND_STATUS_IN_LOBBY = 1,
	FRIEND_STATUS_IN_GAME = 2,
};

enum FriendActionKind : uint8_t {
	FRIEND_ACTION_ADD = 1,
	FRIEND_ACTION_REMOVE = 2,
};

enum FriendEntryFlags : uint8_t {
	FRIEND_FLAG_NONE = 0,
	FRIEND_FLAG_PRIVATE_GAME = 1U << 0,
	FRIEND_FLAG_TORMENT_CROWN = 1U << 1,
};

struct FriendStatusEntry {
	char displayName[32];       // [0..31]
	char currentGameName[32];   // [32..63]
	uint8_t status;             // [64] FriendOnlineStatus
	uint8_t heroClass;          // [65] 0..5 if online, 0xFF if offline
	uint8_t heroLevel;          // [66] 1..50 if online, 0 if offline
	uint8_t flags;              // [67] FriendEntryFlags
	uint32_t reserved;          // [68..71]
};
static_assert(sizeof(FriendStatusEntry) == 72, "FriendStatusEntry must be 72 bytes");

struct FriendListResponsePayload {
	uint16_t statusCode;            // [0..1]
	uint16_t friendCount;           // [2..3] 0..32
	uint32_t reserved;              // [4..7]
	FriendStatusEntry entries[32];  // [8..2311]
};
static_assert(sizeof(FriendListResponsePayload) == 2312, "FriendListResponsePayload must be 2312 bytes");

struct FriendActionRequestPayload {
	uint8_t action;         // [0] FriendActionKind (1=Add, 2=Remove)
	uint8_t reserved[3];    // [1..3]
	char targetName[32];    // [4..35]
};
static_assert(sizeof(FriendActionRequestPayload) == 36, "FriendActionRequestPayload must be 36 bytes");

struct FriendActionResponsePayload {
	uint16_t statusCode;    // [0..1]
	uint16_t friendCount;   // [2..3]
	char message[64];       // [4..67]
};
static_assert(sizeof(FriendActionResponsePayload) == 68, "FriendActionResponsePayload must be 68 bytes");

struct ServerTimeResponsePayload {
	uint16_t statusCode;           // [0..1]   0 = OK
	int16_t utcOffsetMinutes;      // [2..3]   Server timezone offset in minutes from UTC
	uint32_t reserved;             // [4..7]   0
	uint64_t serverUnixUtcSeconds; // [8..15]  Authoritative server Unix epoch UTC seconds
};
static_assert(sizeof(ServerTimeResponsePayload) == 16, "ServerTimeResponsePayload must be 16 bytes");

struct ServerInfoResponsePayload {
	uint16_t statusCode;           // [0..1]   0 = OK
	uint16_t protocolVersion;      // [2..3]   2
	uint32_t requiredClientBuild;  // [4..7]   0x00000906U
	char serverVersion[32];        // [8..39]  NUL-terminated (e.g. "0.8n beta")
};
static_assert(sizeof(ServerInfoResponsePayload) == 40, "ServerInfoResponsePayload must be 40 bytes");
static_assert(offsetof(ServerInfoResponsePayload, statusCode) == 0, "ServerInfoResponsePayload.statusCode offset must be 0");
static_assert(offsetof(ServerInfoResponsePayload, protocolVersion) == 2, "ServerInfoResponsePayload.protocolVersion offset must be 2");
static_assert(offsetof(ServerInfoResponsePayload, requiredClientBuild) == 4, "ServerInfoResponsePayload.requiredClientBuild offset must be 4");
static_assert(offsetof(ServerInfoResponsePayload, serverVersion) == 8, "ServerInfoResponsePayload.serverVersion offset must be 8");

#pragma pack(pop)

inline const char *StatusToString(RealmStatus status) noexcept
{
	switch (status) {
	case RealmStatus::OK:
		return "OK";
	case RealmStatus::ERR_MALFORMED_PACKET:
		return "Malformed packet payload";
	case RealmStatus::ERR_MAC_VERIFICATION_FAILED:
		return "Packet MAC verification failed";
	case RealmStatus::ERR_REPLAY_DETECTED:
		return "Packet replay or out-of-order sequence detected";
	case RealmStatus::ERR_ATTESTATION_FAILED:
		return "Official client verification failed. Please use the unmodified DX:Eternity client.";
	case RealmStatus::ERR_AUTH_INVALID_CREDENTIALS:
		return "Invalid username or password";
	case RealmStatus::ERR_AUTH_ACCOUNT_EXISTS:
		return "Account username already registered";
	case RealmStatus::ERR_AUTH_ACCOUNT_BANNED:
		return "Account is suspended";
	case RealmStatus::ERR_UNAUTHORIZED:
		return "Session not authenticated";
	case RealmStatus::ERR_HERO_LIMIT_REACHED:
		return "Maximum characters per account reached (12)";
	case RealmStatus::ERR_HERO_NAME_TAKEN:
		return "Character name is already taken on this realm";
	case RealmStatus::ERR_HERO_NOT_FOUND:
		return "Character not found in Server-Vault";
	case RealmStatus::ERR_TORMENT_LOCKED_HELL_REQUIRED:
		return "Torment difficulty requires defeating Diablo on Hell difficulty";
	case RealmStatus::ERR_TORMENT_LEVEL_35_REQUIRED:
		return "Multiplayer Torment difficulty requires Character Level 33+";
	case RealmStatus::ERR_DUPLICATE_KILL_OR_CHEST:
		return "Monster or chest loot already dispensed on this floor";
	case RealmStatus::ERR_ITEM_NOT_ON_GROUND:
		return "Item is no longer on the ground";
	case RealmStatus::ERR_ANOMALY_TTK_VIOLATION:
		return "Combat damage or TTK exceeded character ceiling";
	case RealmStatus::ERR_ANOMALY_CADENCE_VIOLATION:
		return "Kill frequency or travel distance exceeded movement ceiling";
	case RealmStatus::ERR_ANOMALY_FLOOR_GATE_VIOLATION:
		return "Floor progression gate violation";
	case RealmStatus::ERR_SAVE_AUDIT_FAILED:
		return "Character save rejected by Server-Vault anti-cheat audit";
	case RealmStatus::ERR_INTERNAL_DATABASE:
		return "Internal realm database error";
	case RealmStatus::ERR_GAME_NOT_FOUND:
		return "Game not found or has already closed";
	case RealmStatus::ERR_GAME_FULL:
		return "Game is full (4/4 players)";
	case RealmStatus::ERR_GAME_PASSWORD_INVALID:
		return "Incorrect game password";
	case RealmStatus::ERR_GAME_NAME_TAKEN:
		return "A game with that name already exists";
	case RealmStatus::ERR_DIFFICULTY_LEVEL_LOCKED:
		return "Character does not meet minimum level for this difficulty";
	case RealmStatus::ERR_CHAT_RATE_LIMITED:
		return "Chat rate limit exceeded";
	case RealmStatus::ERR_CHAT_INVALID_CHANNEL:
		return "Invalid lobby chat channel";
	case RealmStatus::ERR_CHAT_EMPTY_MESSAGE:
		return "Chat message cannot be empty";
	case RealmStatus::ERR_WARDEN_INTEGRITY_VIOLATION:
		return "Warden runtime memory or module integrity violation";
	case RealmStatus::ERR_WARDEN_SPEEDHACK_DETECTED:
		return "Warden Speedhack clock-skew violation";
	case RealmStatus::ERR_HERO_NAME_INVALID:
		return "Character name must be 2-15 letters, numbers, '-', '_', or at most one interior space";
	case RealmStatus::ERR_ACCOUNT_INVALID:
		return "Account name is invalid or reserved";
	case RealmStatus::ERR_SHOP_INSUFFICIENT_GOLD:
		return "Not enough gold on realm";
	case RealmStatus::ERR_SHOP_ITEM_INVALID:
		return "Shop item rejected by realm";
	case RealmStatus::ERR_RELAY_INVALID_SESSION:
		return "Relay game session is no longer valid";
	case RealmStatus::ERR_RELAY_PAYLOAD_TOO_LARGE:
		return "Relay packet payload exceeds maximum size";
	case RealmStatus::ERR_TRADE_INVALID_TARGET:
		return "Invalid trade target (player must be in town in this game)";
	case RealmStatus::ERR_TRADE_BUSY_OR_NONE:
		return "Trade partner is busy or trade session is no longer active";
	case RealmStatus::ERR_TRADE_ITEM_UNOWNED:
		return "Offered item could not be verified by Server-Vault";
	case RealmStatus::ERR_TRADE_OFFER_CHANGED:
		return "Trade offer changed — please review before confirming";
	case RealmStatus::ERR_TRADE_COOLDOWN_ACTIVE:
		return "Offer recently changed — please wait before confirming";
	case RealmStatus::ERR_POLL_ALREADY_VOTED:
		return "You have already voted in this poll";
	case RealmStatus::ERR_POLL_NOT_ACTIVE:
		return "No active server poll";
	case RealmStatus::ERR_POLL_INVALID_OPTION:
		return "Invalid poll option selected";
	case RealmStatus::ERR_FRIEND_NOT_FOUND:
		return "Player or friend not found";
	case RealmStatus::ERR_FRIEND_INVALID_TARGET:
		return "Invalid friend target";
	case RealmStatus::ERR_FRIEND_LIMIT_REACHED:
		return "Friends list is full (32 max)";
	case RealmStatus::ERR_AUTH_RATE_LIMITED:
		return "Too many authentication attempts; please wait before retrying";
	case RealmStatus::ERR_PROTOCOL_VERSION_MISMATCH:
		return "Client protocol version is outdated. Please update your DX:Eternity client.";
	case RealmStatus::ERR_CLIENT_BUILD_MISMATCH:
		return "Client build is outdated. Please update your DX:Eternity client build.";
	case RealmStatus::ERR_TRADE_INVENTORY_FULL:
		return "Not enough inventory space to complete trade.";
	case RealmStatus::ERR_HERO_CLASS_DISABLED:
		return "This class is not available in Beta.";
	case RealmStatus::ERR_GAME_LEVEL_RANGE:
		return "Your hero's level is outside this game's allowed level range.";
	default:
		return "Unknown realm error";
	}
}

inline constexpr const char *kOfficialReleasesUrl = "https://github.com/john-eternity/dx-eternity/releases";

inline bool IsClientUpdateOrAttestationError(RealmStatus status) noexcept
{
	return status == RealmStatus::ERR_CLIENT_BUILD_MISMATCH
	    || status == RealmStatus::ERR_PROTOCOL_VERSION_MISMATCH
	    || status == RealmStatus::ERR_ATTESTATION_FAILED;
}

inline std::string FormatClientStatusError(
    RealmStatus status,
    std::string_view clientVersion,
    std::string_view serverMessage = {})
{
	const std::string_view ver = clientVersion.empty() ? std::string_view("unknown") : clientVersion;
	if (status == RealmStatus::ERR_CLIENT_BUILD_MISMATCH
	    || status == RealmStatus::ERR_PROTOCOL_VERSION_MISMATCH) {
		std::string msg = "Your client (";
		msg.append(ver.data(), ver.size());
		msg.append(") is outdated. Please download the latest version from ");
		msg.append(kOfficialReleasesUrl);
		return msg;
	}
	if (status == RealmStatus::ERR_ATTESTATION_FAILED) {
		std::string msg = "Client verification failed (";
		msg.append(ver.data(), ver.size());
		msg.append("). Your client may be outdated \xE2\x80\x94 please download the latest version from ");
		msg.append(kOfficialReleasesUrl);
		return msg;
	}
	if (!serverMessage.empty()) {
		return std::string(serverMessage.data(), serverMessage.size());
	}
	return std::string(StatusToString(status));
}

} // namespace realm
} // namespace devilution
