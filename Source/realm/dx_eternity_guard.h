/**
 * @file dx_eternity_guard.h
 * @brief Public C-ABI interface for `dx-eternity-guard` (AUDIT2-G1, 12 exports).
 *        Official release builds link the private static archive `libdx_eternity_guard-win64.a`.
 *        Open-source builds (`-DDX_USE_GUARD_STUB=ON`) compile `dx_eternity_guard_stub.cpp`,
 *        which fails closed for all Closed Realm attestation and Warden operations.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum DxGuardRealmLimits {
	DX_GUARD_EXPECTED_ALL_ITEMS_COUNT = 170U,    // AllItemsList[170]
	DX_GUARD_EXPECTED_UNIQUE_ITEMS_COUNT = 114U, // Includes Worldbreaker (index 113)
	DX_GUARD_EXPECTED_SPELLS_COUNT = 52U,
	DX_GUARD_EXPECTED_MONSTERS_COUNT = 138U,
	DX_GUARD_MIN_TICK_RATE = 20U,
	DX_GUARD_DEFAULT_TICK_RATE = 25U,
	DX_GUARD_MAX_TICK_RATE = 25U,
	DX_GUARD_MAX_GOLD_STACK = 5000U,
	DX_GUARD_MAX_INVENTORY_GOLD = 200000U,
	DX_GUARD_MAX_STASH_ITEMS = 100U,
	DX_GUARD_MAX_STASH_GOLD = 5000000U,
} DxGuardRealmLimits;

typedef enum DxGuardTableLayoutMode {
	DX_GUARD_TABLE_LAYOUT_CLIENT = 0U,
	DX_GUARD_TABLE_LAYOUT_SERVER_COMPACT = 1U,
} DxGuardTableLayoutMode;

typedef enum DxGuardWardenAnomalyFlags {
	WARDEN_FLAG_CLEAN = 0U,
	WARDEN_FLAG_DEBUGGER_PRESENT = 1U << 0,
	WARDEN_FLAG_HARDWARE_BREAKPOINT = 1U << 1,
	WARDEN_FLAG_SUSPICIOUS_DLL = 1U << 2,
	WARDEN_FLAG_XOR_CANARY_MISMATCH = 1U << 3,
	WARDEN_FLAG_TEXT_SECTION_MODIFIED = 1U << 4,
} DxGuardWardenAnomalyFlags;

typedef enum DxGuardTelemetryFlags {
	DX_GUARD_TELEMETRY_NONE = 0U,
	DX_GUARD_TELEMETRY_NTDLL_AV_HOOK = 1U << 0,
	DX_GUARD_TELEMETRY_NTDLL_QPC_HOOK = 1U << 1,
	DX_GUARD_TELEMETRY_CLOCK_SLEEP_PAUSED = 1U << 2,
	DX_GUARD_TELEMETRY_UNBACKED_EXEC_PAGE = 1U << 3,
	DX_GUARD_TELEMETRY_TEXT_COW_PAGE = 1U << 4,
} DxGuardTelemetryFlags;

typedef struct DxGuardEngineTableView {
	const void *allItemsList;
	size_t allItemsCount;
	size_t allItemsStride;
	const void *uniqueItemsList;
	size_t uniqueItemsCount;
	size_t uniqueItemsStride;
	const void *spellsDataList;
	size_t spellsDataCount;
	size_t spellsDataStride;
	const void *monstersDataList;
	size_t monstersDataCount;
	size_t monstersDataStride;
	uint32_t clientBuildVersion;
	uint32_t tableLayoutMode;
} DxGuardEngineTableView;

typedef struct DxGuardPlayerStatSnapshot {
	int32_t pGold;
	int32_t pExperience;
	int32_t pBaseStr;
	int32_t pBaseMag;
	int32_t pBaseDex;
	int32_t pBaseVit;
	int32_t pLevel;
	int32_t pStatPts;
	uint32_t pDiabloKillLevel;
} DxGuardPlayerStatSnapshot;

#pragma pack(push, 1)
typedef struct DxGuardAttestHandshakeRequestV2 {
	uint8_t clientNonce[32];           // offset 0
	uint8_t clientTextSectionHash[32]; // offset 32
	uint32_t clientBuildVersion;       // offset 64
	uint8_t clientEphemeralPk[32];     // offset 68
	uint8_t attestationHmac[32];       // offset 100
} DxGuardAttestHandshakeRequestV2;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(void *) != 8 || sizeof(DxGuardEngineTableView) == 104,
    "DxGuardEngineTableView must be 104 bytes on x64");
static_assert(sizeof(DxGuardPlayerStatSnapshot) == 36,
    "DxGuardPlayerStatSnapshot must be 36 bytes");
static_assert(sizeof(DxGuardAttestHandshakeRequestV2) == 132,
    "DxGuardAttestHandshakeRequestV2 must be 132 bytes");
static_assert(offsetof(DxGuardAttestHandshakeRequestV2, clientNonce) == 0,
    "clientNonce must be at offset 0");
static_assert(offsetof(DxGuardAttestHandshakeRequestV2, clientTextSectionHash) == 32,
    "clientTextSectionHash must be at offset 32");
static_assert(offsetof(DxGuardAttestHandshakeRequestV2, clientBuildVersion) == 64,
    "clientBuildVersion must be at offset 64");
static_assert(offsetof(DxGuardAttestHandshakeRequestV2, clientEphemeralPk) == 68,
    "clientEphemeralPk must be at offset 68");
static_assert(offsetof(DxGuardAttestHandshakeRequestV2, attestationHmac) == 100,
    "attestationHmac must be at offset 100");
#endif

bool DxGuard_Initialize(const DxGuardEngineTableView *tables);
uint32_t DxGuard_GetTelemetryFlags(void);
void DxGuard_NotifyCanaryState(bool canaryValid);
void DxGuard_SealPlayerStats(const DxGuardPlayerStatSnapshot *snapshot);
bool DxGuard_VerifyPlayerStats(const DxGuardPlayerStatSnapshot *liveSnapshot);
bool DxGuard_ValidateTickRate(uint32_t liveTickRate);
bool DxGuard_ValidateGoldAndStashBounds(
    int32_t inventoryGold,
    uint32_t stashItemCount,
    uint32_t stashGold);
bool DxGuard_BuildAttestationHandshake(
    const uint8_t serverNonce32[32],
    void *outHandshakePayload100,
    uint8_t outSessionTrafficKey32[32]);
bool DxGuard_AnswerWardenChallenge(
    const void *challengePayload28,
    void *outResponse52);
bool DxGuard_ComputePacketMac(
    const uint8_t headerBytes16[16],
    const void *payload,
    size_t payloadLen,
    const uint8_t *customKey32,
    uint8_t outMac16[16]);
bool DxGuard_ComputeOnDiskTextHash(uint8_t outHash[32]);
bool DxGuard_BuildAttestationHandshakeV2(
    const uint8_t serverNonce[32],
    const uint8_t serverEphemeralPk[32],
    const uint8_t clientEphemeralPk[32],
    uint32_t clientBuildVersion,
    DxGuardAttestHandshakeRequestV2 *outReq);

#ifdef __cplusplus
} // extern "C"
#endif
