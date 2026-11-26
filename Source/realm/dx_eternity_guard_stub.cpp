/**
 * @file dx_eternity_guard_stub.cpp
 * @brief Open-source fail-closed stub implementation of the 12-symbol `dx-eternity-guard` C-ABI.
 *        Used ONLY when building with `-DDX_USE_GUARD_STUB=ON`. Never grants Closed Realm access.
 */

#include "realm/dx_eternity_guard.h"

#include <cstring>

extern "C" {

bool DxGuard_Initialize(const DxGuardEngineTableView *tables)
{
	(void)tables;
	return false;
}

uint32_t DxGuard_GetTelemetryFlags(void)
{
	return DX_GUARD_TELEMETRY_NONE;
}

void DxGuard_NotifyCanaryState(bool canaryValid)
{
	(void)canaryValid;
}

void DxGuard_SealPlayerStats(const DxGuardPlayerStatSnapshot *snapshot)
{
	(void)snapshot;
}

bool DxGuard_VerifyPlayerStats(const DxGuardPlayerStatSnapshot *liveSnapshot)
{
	(void)liveSnapshot;
	return false;
}

bool DxGuard_ValidateTickRate(uint32_t liveTickRate)
{
	return liveTickRate >= DX_GUARD_MIN_TICK_RATE && liveTickRate <= DX_GUARD_MAX_TICK_RATE;
}

bool DxGuard_ValidateGoldAndStashBounds(
    int32_t inventoryGold,
    uint32_t stashItemCount,
    uint32_t stashGold)
{
	return inventoryGold >= 0
	    && static_cast<uint32_t>(inventoryGold) <= DX_GUARD_MAX_INVENTORY_GOLD
	    && stashItemCount <= DX_GUARD_MAX_STASH_ITEMS
	    && stashGold <= DX_GUARD_MAX_STASH_GOLD;
}

bool DxGuard_BuildAttestationHandshake(
    const uint8_t serverNonce32[32],
    void *outHandshakePayload100,
    uint8_t outSessionTrafficKey32[32])
{
	(void)serverNonce32;
	if (outHandshakePayload100 != nullptr)
		std::memset(outHandshakePayload100, 0, 100);
	if (outSessionTrafficKey32 != nullptr)
		std::memset(outSessionTrafficKey32, 0, 32);
	return false;
}

bool DxGuard_AnswerWardenChallenge(
    const void *challengePayload28,
    void *outResponse52)
{
	(void)challengePayload28;
	if (outResponse52 != nullptr)
		std::memset(outResponse52, 0, 52);
	return false;
}

bool DxGuard_ComputePacketMac(
    const uint8_t headerBytes16[16],
    const void *payload,
    size_t payloadLen,
    const uint8_t *customKey32,
    uint8_t outMac16[16])
{
	(void)headerBytes16;
	(void)payload;
	(void)payloadLen;
	(void)customKey32;
	if (outMac16 != nullptr)
		std::memset(outMac16, 0, 16);
	return false;
}

bool DxGuard_ComputeOnDiskTextHash(uint8_t outHash[32])
{
	if (outHash != nullptr)
		std::memset(outHash, 0, 32);
	return false;
}

bool DxGuard_BuildAttestationHandshakeV2(
    const uint8_t serverNonce[32],
    const uint8_t serverEphemeralPk[32],
    const uint8_t clientEphemeralPk[32],
    uint32_t clientBuildVersion,
    DxGuardAttestHandshakeRequestV2 *outReq)
{
	(void)serverNonce;
	(void)serverEphemeralPk;
	(void)clientEphemeralPk;
	(void)clientBuildVersion;
	if (outReq != nullptr)
		std::memset(outReq, 0, sizeof(*outReq));
	return false;
}

} // extern "C"
