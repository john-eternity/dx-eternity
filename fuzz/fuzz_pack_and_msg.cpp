#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <SDL_log.h>
#include <fuzzer/FuzzedDataProvider.h>

#include "codec.h"
#include "diablo.h"
#include "init.h"
#include "inv.h"
#include "items.h"
#include "items/validation.h"
#include "levels/gendung.h"
#include "loadsave.h"
#include "monster.h"
#include "msg.h"
#include "multi.h"
#include "net/realm_client.h"
#include "nthread.h"
#include "objects.h"
#include "options.h"
#include "pack.h"
#include "pfile.h"
#include "player.h"
#include "utils/paths.h"

namespace devilution {
namespace {

enum class FuzzProfile : uint8_t {
	All = 0,
	PackSave = 1,
	MsgCmd = 2,
};

bool gInitialized = false;
FuzzProfile gProfile = FuzzProfile::All;

void ResetPlayerSlot(size_t idx)
{
	Players[idx] = {};
	Players[idx]._pClass = HeroClass::Warrior;
	Players[idx]._pLevel = 30;
	Players[idx]._pBaseStr = 100;
	Players[idx]._pStrength = 100;
	Players[idx]._pBaseDex = 80;
	Players[idx]._pDexterity = 80;
	Players[idx]._pBaseMag = 50;
	Players[idx]._pMagic = 50;
	Players[idx]._pBaseVit = 90;
	Players[idx]._pVitality = 90;
	Players[idx]._pMaxHPBase = 200 << 6;
	Players[idx]._pHPBase = 200 << 6;
	Players[idx]._pMaxHP = 200 << 6;
	Players[idx]._pHitPoints = 200 << 6;
	Players[idx]._pMaxManaBase = 80 << 6;
	Players[idx]._pManaBase = 80 << 6;
	Players[idx].plrlevel = 1;
	Players[idx].position.tile = { 25, 25 };
	Players[idx].position.future = { 25, 25 };
	Players[idx].plractive = true;
}

void ResetWorldState()
{
	ClearUniqueItemFlags();
	InitItems();
	std::memset(dItem, 0, sizeof(dItem));
	std::memset(dPiece, 0, sizeof(dPiece));
	std::memset(dObject, 0, sizeof(dObject));
	std::memset(dPlayer, 0, sizeof(dPlayer));
	std::memset(dMonster, 0, sizeof(dMonster));
	ActiveMonsterCount = 0;
	ActiveObjectCount = 0;
	for (size_t i = 0; i < Players.size(); ++i) {
		ResetPlayerSlot(i);
	}
	MyPlayerId = 0;
	MyPlayer = &Players[0];
	currlevel = 1;
	gbBufferMsgs = 0;
	gdwLargestMsgSize = sizeof(TPkt);
	gdwNormalMsgSize = sizeof(TPkt);
}

void EnsureInitialized()
{
	if (gInitialized)
		return;
	gInitialized = true;
	HeadlessMode = true;
	SDL_LogSetAllPriority(SDL_LOG_PRIORITY_CRITICAL);
	sgOptions.Graphics.hardwareCursor.SetValue(false);
	paths::SetPrefPath("/tmp/dx-eternity-fuzz-pref/");
	const char *envAssets = std::getenv("DX_FUZZ_ASSETS_DIR");
	if (envAssets != nullptr && envAssets[0] != '\0') {
		paths::SetAssetsPath(envAssets);
	}
#ifdef DX_FUZZ_ASSETS_DIR
	else {
		paths::SetAssetsPath(DX_FUZZ_ASSETS_DIR);
	}
#endif
	const char *profileEnv = std::getenv("DX_FUZZ_PROFILE");
	if (profileEnv != nullptr) {
		if (std::strcmp(profileEnv, "pack-save") == 0) {
			gProfile = FuzzProfile::PackSave;
		} else if (std::strcmp(profileEnv, "msg-cmd") == 0) {
			gProfile = FuzzProfile::MsgCmd;
		}
	}
	Players.resize(MAX_PLRS);
	gbIsMultiplayer = true;
	gbIsClosedRealm = false;
	gbIsHellfire = false;
	gbIsSpawn = false;
	sgGameInitInfo.nDifficulty = DIFF_NORMAL;
	delta_init();
	ResetWorldState();
}

void FuzzItemPackAndValidation(FuzzedDataProvider &fdp)
{
	sgGameInitInfo.nDifficulty = static_cast<_difficulty>(fdp.ConsumeIntegralInRange<uint8_t>(0, 3));
	gbIsHellfire = fdp.ConsumeBool();
	gbIsClosedRealm = fdp.ConsumeBool();
	gbIsSpawn = fdp.ConsumeBool();
	gbIsMultiplayer = fdp.ConsumeBool();
	const bool packHellfire = fdp.ConsumeBool();

	ItemPack pk {};
	const std::vector<uint8_t> raw = fdp.ConsumeBytes<uint8_t>(sizeof(pk));
	if (!raw.empty()) {
		std::memcpy(&pk, raw.data(), std::min(raw.size(), sizeof(pk)));
	}

	Item item {};
	UnPackItem(pk, Players[0], item, packHellfire);
	if (!item.isEmpty()) {
		(void)IsItemValid(item);
		(void)IsCreationFlagComboValid(item._iCreateInfo);
		(void)IsTownItemValid(item._iCreateInfo);
		(void)IsShopPriceValid(item);
		(void)IsUniqueMonsterItemValid(item._iCreateInfo, item.dwBuff);
		(void)IsDungeonItemValid(item._iCreateInfo, item.dwBuff);
		ItemPack roundTrip {};
		PackItem(roundTrip, item, packHellfire);
		RemoveInvalidItem(item);
	}

	gbIsClosedRealm = false;
	gbIsSpawn = false;
}

void FuzzNetItemAndPlayerPack(FuzzedDataProvider &fdp)
{
	sgGameInitInfo.nDifficulty = static_cast<_difficulty>(fdp.ConsumeIntegralInRange<uint8_t>(0, 3));
	gbIsHellfire = fdp.ConsumeBool();
	gbIsClosedRealm = fdp.ConsumeBool();
	gbIsMultiplayer = true;

	const bool doFullPlayer = fdp.ConsumeBool();
	if (!doFullPlayer) {
		ResetPlayerSlot(0);
		ItemNetPack netItem {};
		const std::vector<uint8_t> raw = fdp.ConsumeBytes<uint8_t>(sizeof(netItem));
		if (!raw.empty()) {
			std::memcpy(&netItem, raw.data(), std::min(raw.size(), sizeof(netItem)));
		}
		Item item {};
		(void)UnPackNetItem(Players[0], netItem, item);
	} else {
		PlayerNetPack netPlayer {};
		const std::vector<uint8_t> raw = fdp.ConsumeBytes<uint8_t>(sizeof(netPlayer));
		if (!raw.empty()) {
			std::memcpy(&netPlayer, raw.data(), std::min(raw.size(), sizeof(netPlayer)));
		}
		Players[0] = {};
		(void)UnPackNetPlayer(netPlayer, Players[0]);
		ResetPlayerSlot(0);
	}

	gbIsClosedRealm = false;
}

void FuzzCodecAndSaveHelpers(FuzzedDataProvider &fdp)
{
	const uint32_t magic = fdp.ConsumeIntegral<uint32_t>();
	(void)IsHeaderValid(magic);

	const auto rawIdx = static_cast<_item_indexes>(fdp.ConsumeIntegral<uint16_t>());
	(void)RemapItemIdxFromDiablo(rawIdx);
	(void)RemapItemIdxToDiablo(rawIdx);
	(void)RemapItemIdxFromSpawn(rawIdx);
	(void)RemapItemIdxToSpawn(rawIdx);

	gbIsMultiplayer = fdp.ConsumeBool();
	gbIsSpawn = fdp.ConsumeBool();
	const char *password = pfile_get_password();

	std::vector<uint8_t> buf = fdp.ConsumeRemainingBytes<uint8_t>();
	if (!buf.empty()) {
		// Fuzz codec_decode directly on arbitrary-length untrusted buffers, plus encode->decode round-trip.
		const size_t rawLen = std::min<size_t>(buf.size(), 4032U);
		std::vector<byte> work(rawLen);
		std::memcpy(work.data(), buf.data(), rawLen);
		(void)codec_decode(work.data(), work.size(), password);

		const size_t encodedLen = codec_get_encoded_len(rawLen);
		std::vector<byte> rt(encodedLen, byte { 0 });
		std::memcpy(rt.data(), buf.data(), rawLen);
		codec_encode(rt.data(), rawLen, encodedLen, password);
		(void)codec_decode(rt.data(), rt.size(), password);
	}
	gbIsSpawn = false;
	gbIsMultiplayer = true;
}

void FuzzMsgParseCmd(FuzzedDataProvider &fdp)
{
	ResetWorldState();
	gbIsMultiplayer = true;
	gbIsClosedRealm = fdp.ConsumeBool();
	gbIsHellfire = fdp.ConsumeBool();
	sgGameInitInfo.nDifficulty = static_cast<_difficulty>(fdp.ConsumeIntegralInRange<uint8_t>(0, 3));

	const size_t pnum = fdp.ConsumeIntegralInRange<size_t>(0, MAX_PLRS - 1);
	const std::vector<uint8_t> payload = fdp.ConsumeRemainingBytes<uint8_t>();
	if (payload.empty())
		return;

	// Exercise ParseCmd on safe headless-compatible commands and bounds checks
	// (including truncated buffers, CMD_SYNCDATA, CMD_SEND_PLRINFO, CMD_ACK_PLRINFO,
	// CMD_STRING, CMD_KNOCKBACK, CMD_DLEVEL..CMD_DLEVEL_END, and item/stat commands).
	const uint8_t cmd = payload[0];
	// Skip commands that require a fully loaded dungeon/monster table or invoke upstream app_fatal
	// in headless mode.
	if (cmd == CMD_NEWLVL || cmd == CMD_WARP || cmd == CMD_RETOWN
	    || cmd == CMD_OPENHIVE || cmd == CMD_OPENGRAVE || cmd == CMD_NAKRUL
	    || cmd == CMD_PLAYER_JOINLEVEL || cmd == CMD_PLRDEAD
	    || cmd == CMD_MONSTDAMAGE || cmd == CMD_MONSTDEATH
	    || cmd == CMD_ATTACKID || cmd == CMD_RATTACKID || cmd == CMD_SPELLID
	    || cmd == CMD_KILLGOLEM || cmd == CMD_AWAKEGOLEM
	    || (!gbIsClosedRealm && cmd >= CMD_DLEVEL && cmd <= CMD_DLEVEL_END)) {
		gbIsClosedRealm = false;
		return;
	}

	const size_t consumed = ParseCmd(pnum, reinterpret_cast<const TCmd *>(payload.data()), payload.size());
	(void)consumed;
	gbIsClosedRealm = false;
}

} // namespace
} // namespace devilution

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	using namespace devilution;
	EnsureInitialized();
	if (size == 0)
		return 0;

	FuzzedDataProvider fdp(data, size);
	if (gProfile == FuzzProfile::MsgCmd) {
		FuzzMsgParseCmd(fdp);
		return 0;
	}

	const uint8_t maxMode = (gProfile == FuzzProfile::PackSave) ? 2 : 3;
	const uint8_t mode = fdp.ConsumeIntegralInRange<uint8_t>(0, maxMode);
	switch (mode) {
	case 0:
		FuzzItemPackAndValidation(fdp);
		break;
	case 1:
		FuzzNetItemAndPlayerPack(fdp);
		break;
	case 2:
		FuzzCodecAndSaveHelpers(fdp);
		break;
	case 3:
		FuzzMsgParseCmd(fdp);
		break;
	}
	return 0;
}
