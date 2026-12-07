/**
 * @file pfile.cpp
 *
 * Implementation of the save game encoding functionality.
 */
#include "pfile.h"

#include <cctype>
#include <cstdint>
#include <string>
#include <unordered_map>

#include <fmt/core.h>

#include "codec.h"
#include "engine.h"
#include "engine/load_file.hpp"
#include "init.h"
#include "loadsave.h"
#include "menu.h"
#include "mpq/mpq_common.hpp"
#include "net/realm_client.h"
#include "pack.h"
#include "playerdat.hpp"
#include "qol/realm_trade.h"
#include "qol/stash.h"
#include "utils/endian.hpp"
#include "utils/file_util.h"
#include "utils/language.h"
#include "utils/log.hpp"
#include "utils/paths.h"
#include "utils/stdcompat/abs.hpp"
#include "utils/stdcompat/string_view.hpp"
#include "utils/str_cat.hpp"
#include "utils/str_split.hpp"
#include "utils/utf8.hpp"

#ifdef UNPACKED_SAVES
#include "utils/file_util.h"
#else
#include "mpq/mpq_reader.hpp"
#endif

#if defined(_WIN64) || defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX 1
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cstdio>
#endif

namespace devilution {

#define PASSWORD_SPAWN_SINGLE "adslhfb1"
#define PASSWORD_SPAWN_MULTI "lshbkfg1"
#define PASSWORD_SINGLE "xrgyrkj1"
#define PASSWORD_MULTI "szqnlsk1"

bool gbValidSaveFile;

namespace {

/** List of character names for the character selection screen. */
char hero_names[MAX_CHARACTERS][PlayerNameLength];

std::string GetSavePath(uint32_t saveNum, string_view savePrefix = {})
{
	return StrCat(paths::PrefPath(), savePrefix,
	    gbIsSpawn
	        ? (gbIsMultiplayer ? "share_" : "spawn_")
	        : (gbIsMultiplayer ? "multi_" : "single_"),
	    saveNum,
#ifdef UNPACKED_SAVES
	    gbIsHellfire ? "_hsv" DIRECTORY_SEPARATOR_STR : "_sv" DIRECTORY_SEPARATOR_STR
#else
	    gbIsHellfire ? ".hsv" : ".sv"
#endif
	);
}

std::string GetStashSavePath()
{
	return StrCat(paths::PrefPath(),
	    gbIsSpawn ? "stash_spawn" : "stash",
#ifdef UNPACKED_SAVES
	    gbIsHellfire ? "_hsv" DIRECTORY_SEPARATOR_STR : "_sv" DIRECTORY_SEPARATOR_STR
#else
	    gbIsHellfire ? ".hsv" : ".sv"
#endif
	);
}

bool GetSaveNames(uint8_t index, string_view prefix, char *out)
{
	char suf;
	if (index < giNumberOfLevels)
		suf = 'l';
	else if (index < giNumberOfLevels * 2) {
		index -= giNumberOfLevels;
		suf = 's';
	} else {
		return false;
	}

	*fmt::format_to(out, "{}{}{:02d}", prefix, suf, index) = '\0';
	return true;
}

bool GetPermSaveNames(uint8_t dwIndex, char *szPerm)
{
	return GetSaveNames(dwIndex, "perm", szPerm);
}

bool GetTempSaveNames(uint8_t dwIndex, char *szTemp)
{
	return GetSaveNames(dwIndex, "temp", szTemp);
}

void RenameTempToPerm(SaveWriter &saveWriter)
{
	char szTemp[MaxMpqPathSize];
	char szPerm[MaxMpqPathSize];

	uint32_t dwIndex = 0;
	while (GetTempSaveNames(dwIndex, szTemp)) {
		[[maybe_unused]] bool result = GetPermSaveNames(dwIndex, szPerm); // DO NOT PUT DIRECTLY INTO ASSERT!
		assert(result);
		dwIndex++;
		if (saveWriter.HasFile(szTemp)) {
			if (saveWriter.HasFile(szPerm))
				saveWriter.RemoveHashEntry(szPerm);
			saveWriter.RenameFile(szTemp, szPerm);
		}
	}
	assert(!GetPermSaveNames(dwIndex, szPerm));
}

bool ReadHero(SaveReader &archive, PlayerPack *pPack)
{
	size_t read;

	auto buf = ReadArchive(archive, "hero", &read);
	if (buf == nullptr)
		return false;

	bool ret = false;
	if (read == sizeof(*pPack)) {
		memcpy(pPack, buf.get(), sizeof(*pPack));
		ret = true;
	}

	return ret;
}

bool EncodeHeroChecked(SaveWriter &saveWriter, const PlayerPack *pack)
{
	size_t packedLen = codec_get_encoded_len(sizeof(*pack));
	std::unique_ptr<byte[]> packed { new byte[packedLen] };

	memcpy(packed.get(), pack, sizeof(*pack));
	codec_encode(packed.get(), sizeof(*pack), packedLen, pfile_get_password());
	return saveWriter.WriteFile("hero", packed.get(), packedLen);
}

void EncodeHero(SaveWriter &saveWriter, const PlayerPack *pack)
{
	EncodeHeroChecked(saveWriter, pack);
}

SaveWriter GetSaveWriter(uint32_t saveNum)
{
	return SaveWriter(GetSavePath(saveNum));
}

SaveWriter GetStashWriter()
{
	return SaveWriter(GetStashSavePath());
}

#ifndef DISABLE_DEMOMODE
void CopySaveFile(uint32_t saveNum, std::string targetPath)
{
	const std::string savePath = GetSavePath(saveNum);
	CopyFileOverwrite(savePath.c_str(), targetPath.c_str());
}
#endif

void Game2UiPlayer(const Player &player, _uiheroinfo *heroinfo, bool bHasSaveFile)
{
	CopyUtf8(heroinfo->name, player._pName, sizeof(heroinfo->name));
	heroinfo->level = player._pLevel;
	heroinfo->heroclass = player._pClass;
	heroinfo->strength = player._pStrength;
	heroinfo->magic = player._pMagic;
	heroinfo->dexterity = player._pDexterity;
	heroinfo->vitality = player._pVitality;
	heroinfo->hassaved = bHasSaveFile;
	heroinfo->herorank = player.pDiabloKillLevel;
	heroinfo->spawned = gbIsSpawn;
}

bool GetFileName(uint8_t lvl, char *dst)
{
	if (gbIsMultiplayer) {
		if (lvl != 0)
			return false;
		memcpy(dst, "hero", 5);
		return true;
	}
	if (GetPermSaveNames(lvl, dst)) {
		return true;
	}
	if (lvl == giNumberOfLevels * 2) {
		memcpy(dst, "game", 5);
		return true;
	}
	if (lvl == giNumberOfLevels * 2 + 1) {
		memcpy(dst, "hero", 5);
		return true;
	}
	return false;
}

bool ArchiveContainsGame(SaveReader &hsArchive)
{
	if (gbIsMultiplayer)
		return false;

	auto gameData = ReadArchive(hsArchive, "game");
	if (gameData == nullptr)
		return false;

	uint32_t hdr = LoadLE32(gameData.get());

	return IsHeaderValid(hdr);
}

std::optional<SaveReader> CreateSaveReader(std::string &&path)
{
#ifdef UNPACKED_SAVES
	if (!FileExists(path))
		return std::nullopt;
	return SaveReader(std::move(path));
#else
	std::int32_t error;
	return MpqArchive::Open(path.c_str(), error);
#endif
}

#ifndef DISABLE_DEMOMODE
struct CompareInfo {
	std::unique_ptr<byte[]> &data;
	size_t currentPosition;
	size_t size;
	bool isTownLevel;
	bool dataExists;
};

struct CompareCounter {
	int reference;
	int actual;
	int max()
	{
		return std::max(reference, actual);
	}
	void checkIfDataExists(int count, CompareInfo &compareInfoReference, CompareInfo &compareInfoActual)
	{
		if (reference == count)
			compareInfoReference.dataExists = false;
		if (actual == count)
			compareInfoActual.dataExists = false;
	}
};

inline bool string_ends_with(string_view value, string_view suffix)
{
	if (suffix.size() > value.size())
		return false;
	return std::equal(suffix.rbegin(), suffix.rend(), value.rbegin());
}

void CreateDetailDiffs(string_view prefix, string_view memoryMapFile, CompareInfo &compareInfoReference, CompareInfo &compareInfoActual, std::unordered_map<std::string, size_t> &foundDiffs)
{
	// Note: Detail diffs are currently only supported in unit tests
	std::string memoryMapFileAssetName = StrCat(paths::BasePath(), "/test/fixtures/memory_map/", memoryMapFile, ".txt");

	SDL_RWops *handle = SDL_RWFromFile(memoryMapFileAssetName.c_str(), "r");
	if (handle == nullptr) {
		app_fatal(StrCat("MemoryMapFile ", memoryMapFile, " is missing"));
		return;
	}

	size_t readBytes = SDL_RWsize(handle);
	std::unique_ptr<byte[]> memoryMapFileData { new byte[readBytes] };
	SDL_RWread(handle, memoryMapFileData.get(), readBytes, 1);
	const string_view buffer(reinterpret_cast<const char *>(memoryMapFileData.get()), readBytes);

	std::unordered_map<std::string, CompareCounter> counter;

	auto getCounter = [&](const std::string &counterAsString) {
		auto it = counter.find(counterAsString);
		if (it != counter.end())
			return it->second;
		int countFromMapFile = std::stoi(counterAsString);
		return CompareCounter { countFromMapFile, countFromMapFile };
	};
	auto addDiff = [&](const std::string &diffKey) {
		auto it = foundDiffs.find(diffKey);
		if (it == foundDiffs.end()) {
			foundDiffs.insert_or_assign(diffKey, 1);
		} else {
			foundDiffs.insert_or_assign(diffKey, it->second + 1);
		}
	};

	auto compareBytes = [&](size_t countBytes) {
		if (compareInfoReference.dataExists && compareInfoReference.currentPosition + countBytes > compareInfoReference.size)
			app_fatal(StrCat("Comparsion failed. Too less bytes in reference to compare. Location: ", prefix));
		if (compareInfoActual.dataExists && compareInfoActual.currentPosition + countBytes > compareInfoActual.size)
			app_fatal(StrCat("Comparsion failed. Too less bytes in actual to compare. Location: ", prefix));
		bool result = true;
		if (compareInfoReference.dataExists && compareInfoActual.dataExists)
			result = memcmp(compareInfoReference.data.get() + compareInfoReference.currentPosition, compareInfoActual.data.get() + compareInfoActual.currentPosition, countBytes) == 0;
		if (compareInfoReference.dataExists)
			compareInfoReference.currentPosition += countBytes;
		if (compareInfoActual.dataExists)
			compareInfoActual.currentPosition += countBytes;
		return result;
	};

	auto read32BitInt = [&](CompareInfo &compareInfo, bool useLE) {
		int32_t value = 0;
		if (!compareInfo.dataExists)
			return value;
		if (compareInfo.currentPosition + sizeof(value) > compareInfo.size)
			app_fatal("read32BitInt failed. Too less bytes to read.");
		memcpy(&value, compareInfo.data.get() + compareInfo.currentPosition, sizeof(value));
		if (useLE)
			value = SDL_SwapLE32(value);
		else
			value = SDL_SwapBE32(value);
		return value;
	};

	for (string_view line : SplitByChar(buffer, '\n')) {
		if (!line.empty() && line.back() == '\r')
			line.remove_suffix(1);
		if (line.empty())
			continue;
		const auto tokens = SplitByChar(line, ' ');
		auto it = tokens.begin();
		const auto end = tokens.end();
		if (it == end)
			continue;

		string_view command = *it;

		bool dataExistsReference = compareInfoReference.dataExists;
		bool dataExistsActual = compareInfoActual.dataExists;

		if (string_ends_with(command, "_HF")) {
			if (!gbIsHellfire)
				continue;
			command.remove_suffix(3);
		}
		if (string_ends_with(command, "_DA")) {
			if (gbIsHellfire)
				continue;
			command.remove_suffix(3);
		}
		if (string_ends_with(command, "_DL")) {
			if (compareInfoReference.isTownLevel && compareInfoActual.isTownLevel)
				continue;
			if (compareInfoReference.isTownLevel)
				compareInfoReference.dataExists = false;
			if (compareInfoActual.isTownLevel)
				compareInfoActual.dataExists = false;
			command.remove_suffix(3);
		}
		if (command == "R" || command == "LT" || command == "LC" || command == "LC_LE") {
			const auto bitsAsString = std::string(*++it);
			const auto comment = std::string(*++it);
			size_t bytes = static_cast<size_t>(std::stoi(bitsAsString) / 8);

			if (command == "LT") {
				int32_t valueReference = read32BitInt(compareInfoReference, false);
				int32_t valueActual = read32BitInt(compareInfoActual, false);
				assert(sizeof(valueReference) == bytes);
				compareInfoReference.isTownLevel = valueReference == 0;
				compareInfoActual.isTownLevel = valueActual == 0;
			}
			if (command == "LC" || command == "LC_LE") {
				int32_t valueReference = read32BitInt(compareInfoReference, command == "LC_LE");
				int32_t valueActual = read32BitInt(compareInfoActual, command == "LC_LE");
				assert(sizeof(valueReference) == bytes);
				counter.insert_or_assign(std::string(comment), CompareCounter { valueReference, valueActual });
			}

			if (!compareBytes(bytes)) {
				std::string diffKey = StrCat(prefix, ".", comment);
				addDiff(diffKey);
			}
		} else if (command == "M") {
			const auto countAsString = std::string(*++it);
			const auto bitsAsString = std::string(*++it);
			string_view comment = *++it;

			CompareCounter count = getCounter(countAsString);
			size_t bytes = static_cast<size_t>(std::stoi(bitsAsString) / 8);
			for (int i = 0; i < count.max(); i++) {
				count.checkIfDataExists(i, compareInfoReference, compareInfoActual);
				if (!compareBytes(bytes)) {
					std::string diffKey = StrCat(prefix, ".", comment);
					addDiff(diffKey);
				}
			}
		} else if (command == "C") {
			const auto countAsString = std::string(*++it);
			auto subMemoryMapFile = std::string(*++it);
			const auto comment = std::string(*++it);

			CompareCounter count = getCounter(countAsString);
			subMemoryMapFile.erase(std::remove(subMemoryMapFile.begin(), subMemoryMapFile.end(), '\r'), subMemoryMapFile.end());
			for (int i = 0; i < count.max(); i++) {
				count.checkIfDataExists(i, compareInfoReference, compareInfoActual);
				std::string subPrefix = StrCat(prefix, ".", comment);
				CreateDetailDiffs(subPrefix, subMemoryMapFile, compareInfoReference, compareInfoActual, foundDiffs);
			}
		}

		compareInfoReference.dataExists = dataExistsReference;
		compareInfoActual.dataExists = dataExistsActual;
	}
}

struct CompareTargets {
	std::string fileName;
	std::string memoryMapFileName;
	bool isTownLevel;
};

HeroCompareResult CompareSaves(const std::string &actualSavePath, const std::string &referenceSavePath, bool logDetails)
{
	std::vector<CompareTargets> possibleFileToCheck;
	possibleFileToCheck.push_back({ "hero", "hero", false });
	possibleFileToCheck.push_back({ "game", "game", false });
	possibleFileToCheck.push_back({ "additionalMissiles", "additionalMissiles", false });
	char szPerm[MaxMpqPathSize];
	for (int i = 0; GetPermSaveNames(i, szPerm); i++) {
		possibleFileToCheck.push_back({ std::string(szPerm), "level", i == 0 });
	}

	SaveReader actualArchive = *CreateSaveReader(std::string(actualSavePath));
	SaveReader referenceArchive = *CreateSaveReader(std::string(referenceSavePath));

	bool compareResult = true;
	std::string message;
	for (const auto &compareTarget : possibleFileToCheck) {
		size_t fileSizeActual = 0;
		auto fileDataActual = ReadArchive(actualArchive, compareTarget.fileName.c_str(), &fileSizeActual);
		size_t fileSizeReference = 0;
		auto fileDataReference = ReadArchive(referenceArchive, compareTarget.fileName.c_str(), &fileSizeReference);
		if (fileDataActual.get() == nullptr && fileDataReference.get() == nullptr) {
			continue;
		}
		if (fileSizeActual == fileSizeReference && memcmp(fileDataReference.get(), fileDataActual.get(), fileSizeActual) == 0)
			continue;
		compareResult = false;
		if (!message.empty())
			message.append("\n");
		if (fileSizeActual != fileSizeReference)
			StrAppend(message, "file \"", compareTarget.fileName, "\" is different size. Expected: ", fileSizeReference, " Actual: ", fileSizeActual);
		else
			StrAppend(message, "file \"", compareTarget.fileName, "\" has different content.");
		if (!logDetails)
			continue;
		std::unordered_map<std::string, size_t> foundDiffs;
		CompareInfo compareInfoReference = { fileDataReference, 0, fileSizeReference, compareTarget.isTownLevel, fileSizeReference != 0 };
		CompareInfo compareInfoActual = { fileDataActual, 0, fileSizeActual, compareTarget.isTownLevel, fileSizeActual != 0 };
		CreateDetailDiffs(compareTarget.fileName, compareTarget.memoryMapFileName, compareInfoReference, compareInfoActual, foundDiffs);
		if (compareInfoReference.currentPosition != fileSizeReference)
			app_fatal(StrCat("Comparsion failed. Uncompared bytes in reference. File: ", compareTarget.fileName));
		if (compareInfoActual.currentPosition != fileSizeActual)
			app_fatal(StrCat("Comparsion failed. Uncompared bytes in actual. File: ", compareTarget.fileName));
		for (auto entry : foundDiffs) {
			StrAppend(message, "\nDiff found in ", entry.first, " count: ", entry.second);
		}
	}
	return { compareResult ? HeroCompareResult::Same : HeroCompareResult::Difference, message };
}
#endif // !DISABLE_DEMOMODE

void pfile_write_hero(SaveWriter &saveWriter, bool writeGameData)
{
	if (writeGameData) {
		SaveGameData(saveWriter);
		RenameTempToPerm(saveWriter);
	}
	PlayerPack pkplr;
	Player &myPlayer = *MyPlayer;

	PackPlayer(pkplr, myPlayer);
	EncodeHero(saveWriter, &pkplr);
	if (!gbVanilla) {
		SaveHotkeys(saveWriter, myPlayer);
		SaveHeroItems(saveWriter, myPlayer);
	}
}

void RemoveAllInvalidItems(Player &player)
{
	for (int i = 0; i < NUM_INVLOC; i++)
		RemoveInvalidItem(player.InvBody[i]);
	for (int i = 0; i < player._pNumInv; i++)
		RemoveInvalidItem(player.InvList[i]);
	for (int i = 0; i < MaxBeltItems; i++)
		RemoveInvalidItem(player.SpdList[i]);
	RemoveEmptyInventory(player);
}

} // namespace

#ifdef UNPACKED_SAVES
std::unique_ptr<byte[]> SaveReader::ReadFile(const char *filename, std::size_t &fileSize, int32_t &error)
{
	std::unique_ptr<byte[]> result;
	error = 0;
	const std::string path = dir_ + filename;
	uintmax_t size;
	if (!GetFileSize(path.c_str(), &size)) {
		error = 1;
		return nullptr;
	}
	fileSize = size;
	FILE *file = OpenFile(path.c_str(), "rb");
	if (file == nullptr) {
		error = 1;
		return nullptr;
	}
	result.reset(new byte[size]);
	if (std::fread(result.get(), size, 1, file) != 1) {
		std::fclose(file);
		error = 1;
		return nullptr;
	}
	std::fclose(file);
	return result;
}

bool SaveWriter::WriteFile(const char *filename, const byte *data, size_t size)
{
	const std::string path = dir_ + filename;
	FILE *file = OpenFile(path.c_str(), "wb");
	if (file == nullptr) {
		return false;
	}
	if (std::fwrite(data, size, 1, file) != 1) {
		std::fclose(file);
		return false;
	}
	std::fclose(file);
	return true;
}

void SaveWriter::RemoveHashEntries(bool (*fnGetName)(uint8_t, char *))
{
	char pszFileName[MaxMpqPathSize];

	for (uint8_t i = 0; fnGetName(i, pszFileName); i++) {
		RemoveHashEntry(pszFileName);
	}
}
#endif

std::optional<SaveReader> OpenSaveArchive(uint32_t saveNum)
{
	return CreateSaveReader(GetSavePath(saveNum));
}

std::optional<SaveReader> OpenStashArchive()
{
	return CreateSaveReader(GetStashSavePath());
}

std::unique_ptr<byte[]> ReadArchive(SaveReader &archive, const char *pszName, size_t *pdwLen)
{
	int32_t error;
	std::size_t length;

	std::unique_ptr<byte[]> result = archive.ReadFile(pszName, length, error);
	if (error != 0)
		return nullptr;

	std::size_t decodedLength = codec_decode(result.get(), length, pfile_get_password());
	if (decodedLength == 0)
		return nullptr;

	if (pdwLen != nullptr)
		*pdwLen = decodedLength;

	return result;
}

const char *pfile_get_password()
{
	if (gbIsSpawn)
		return gbIsMultiplayer ? PASSWORD_SPAWN_MULTI : PASSWORD_SPAWN_SINGLE;
	return gbIsMultiplayer ? PASSWORD_MULTI : PASSWORD_SINGLE;
}

namespace {

int gClosedRealmStashTransferDepth = 0;

} // namespace

bool IsClosedRealmStashTransferInProgress()
{
	return gClosedRealmStashTransferDepth > 0;
}

ScopedStashTransferGuard::ScopedStashTransferGuard()
{
	++gClosedRealmStashTransferDepth;
}

ScopedStashTransferGuard::~ScopedStashTransferGuard()
{
	if (gClosedRealmStashTransferDepth > 0)
		--gClosedRealmStashTransferDepth;
}

bool pfile_write_hero_sync(bool writeGameData, std::string *outError)
{
	if (gbIsClosedRealm) {
		if (Players.empty() || MyPlayer == nullptr) {
			if (outError != nullptr)
				*outError = "No active player.";
			return false;
		}
		// Drain any in-flight async item RPC BEFORE packing so we never overwrite the
		// server with a stale pre-reply PlayerPack or trigger a nested pfile_update().
		GetRealmClient().WaitForPendingAsyncItemRpc(/*flushDeferredSave=*/false);
		GetRealmClient().ClearTrailingAsyncHeroSavePending();
		PlayerPack pkplr {};
		Player &myPlayer = *MyPlayer;
		SaveHeroSpellPrefs(myPlayer);
		myPlayer._pGold = CalculateGold(myPlayer);
		GetRealmClient().SealLocalPlayerGuardStats();
		PackPlayer(pkplr, myPlayer);
		pkplr.pDifficulty = sgGameInitInfo.nDifficulty;
		std::string errMsg;
		const bool ok = GetRealmClient().SaveHero(GetRealmClient().GetActiveCharId(), pkplr, errMsg);
		if (outError != nullptr)
			*outError = errMsg;
		// Beta v0.9f: automatic local .dxe_bak backup writes paused (Server-Vault authoritative).
		return ok;
	}
	if (MyPlayer != nullptr) {
		SaveHeroSpellPrefs(*MyPlayer);
	}
	SaveWriter saveWriter = GetSaveWriter(gSaveNumber);
	pfile_write_hero(saveWriter, writeGameData);
	return true;
}

void pfile_save_hero_async()
{
	if (!gbIsClosedRealm || Players.empty() || MyPlayer == nullptr)
		return;
	if (GetRealmClient().HasInGameDisconnectPending())
		return;
	if (GetRealmClient().IsAsyncItemRpcInFlight()) {
		GetRealmClient().MarkDeferredHeroSave(/*forceSave=*/false);
		GetRealmClient().MarkTrailingAsyncHeroSavePending();
		return;
	}
	if (!MyPlayer->HoldItem.isEmpty()
	    || IsHoldItemFromStash()
	    || HasCommittedStashSnapshot()
	    || IsClosedRealmStashTransferInProgress()
	    || IsRealmTradeOpen) {
		GetRealmClient().MarkTrailingAsyncHeroSavePending();
		return;
	}

	PlayerPack pkplr {};
	Player &myPlayer = *MyPlayer;
	myPlayer._pGold = CalculateGold(myPlayer);
	GetRealmClient().SealLocalPlayerGuardStats();
	PackPlayer(pkplr, myPlayer);
	pkplr.pDifficulty = sgGameInitInfo.nDifficulty;
	GetRealmClient().SaveHeroAsync(GetRealmClient().GetActiveCharId(), pkplr);
}

void pfile_write_hero(bool writeGameData)
{
	pfile_write_hero_sync(writeGameData);
}

#ifndef DISABLE_DEMOMODE
void pfile_write_hero_demo(int demo)
{
	std::string savePath = GetSavePath(gSaveNumber, StrCat("demo_", demo, "_reference_"));
	CopySaveFile(gSaveNumber, savePath);
	auto saveWriter = SaveWriter(savePath.c_str());
	pfile_write_hero(saveWriter, true);
}

HeroCompareResult pfile_compare_hero_demo(int demo, bool logDetails)
{
	std::string referenceSavePath = GetSavePath(gSaveNumber, StrCat("demo_", demo, "_reference_"));

	if (!FileExists(referenceSavePath.c_str()))
		return { HeroCompareResult::ReferenceNotFound, {} };

	std::string actualSavePath = GetSavePath(gSaveNumber, StrCat("demo_", demo, "_actual_"));
	{
		CopySaveFile(gSaveNumber, actualSavePath);
		SaveWriter saveWriter(actualSavePath.c_str());
		pfile_write_hero(saveWriter, true);
	}

	return CompareSaves(actualSavePath, referenceSavePath, logDetails);
}
#endif

bool sfile_write_stash_sync(bool forceWrite)
{
	if (!forceWrite && !Stash.dirty)
		return true;

	if (gbIsClosedRealm) {
		if (!forceWrite && (IsHoldItemFromStash() || HasCommittedStashSnapshot()))
			return true;
		if (GetRealmClient().SaveStashToRealm()) {
			Stash.dirty = false;
			return true;
		}
		return false;
	}

	SaveWriter stashWriter = GetStashWriter();

	SaveStash(stashWriter);

	Stash.dirty = false;
	return true;
}

void sfile_write_stash()
{
	sfile_write_stash_sync(false);
}

bool pfile_ui_set_hero_infos(bool (*uiAddHeroInfo)(_uiheroinfo *))
{
	memset(hero_names, 0, sizeof(hero_names));

	if (gbIsClosedRealm) {
		GetRealmClient().ClearSlotCharIds();
		std::vector<realm::HeroSummaryInfo> realmHeroes;
		std::string errMsg;
		if (!GetRealmClient().ListHeroes(realmHeroes, errMsg))
			return false;

		for (std::size_t i = 0; i < realmHeroes.size() && i < MAX_CHARACTERS; ++i) {
			const auto &rh = realmHeroes[i];
			GetRealmClient().SetSlotCharId(static_cast<uint32_t>(i), rh.charId);
			CopyUtf8(hero_names[i], rh.name, sizeof(hero_names[i]));

			_uiheroinfo uihero {};
			uihero.saveNumber = static_cast<uint32_t>(i);
			CopyUtf8(uihero.name, rh.name, sizeof(uihero.name));
			uihero.level = rh.level;
			uihero.heroclass = static_cast<HeroClass>(rh.heroClass);
			uihero.herorank = rh.diabloKillLevel;
			uihero.strength = rh.baseStr;
			uihero.magic = rh.baseMag;
			uihero.dexterity = rh.baseDex;
			uihero.vitality = rh.baseVit;
			uihero.hassaved = false;
			uihero.spawned = gbIsSpawn;
			uiAddHeroInfo(&uihero);
		}
		return true;
	}

	for (uint32_t i = 0; i < MAX_CHARACTERS; i++) {
		std::optional<SaveReader> archive = OpenSaveArchive(i);
		if (archive) {
			PlayerPack pkplr;
			if (ReadHero(*archive, &pkplr)) {
				_uiheroinfo uihero;
				uihero.saveNumber = i;
				strcpy(hero_names[i], pkplr.pName);
				bool hasSaveGame = ArchiveContainsGame(*archive);
				if (hasSaveGame)
					pkplr.bIsHellfire = gbIsHellfireSaveGame ? 1 : 0;

				Player &player = Players[0];

				UnPackPlayer(pkplr, player);
				LoadHeroItems(player);
				RemoveAllInvalidItems(player);
				CalcPlrInv(player, false);

				Game2UiPlayer(player, &uihero, hasSaveGame);
				uiAddHeroInfo(&uihero);
			}
		}
	}

	return true;
}

void pfile_ui_set_class_stats(unsigned int playerClass, _uidefaultstats *classStats)
{
	classStats->strength = PlayersData[playerClass].baseStr;
	classStats->magic = PlayersData[playerClass].baseMag;
	classStats->dexterity = PlayersData[playerClass].baseDex;
	classStats->vitality = PlayersData[playerClass].baseVit;
}

uint32_t pfile_ui_get_first_unused_save_num()
{
	uint32_t saveNum;
	for (saveNum = 0; saveNum < MAX_CHARACTERS; saveNum++) {
		if (hero_names[saveNum][0] == '\0')
			break;
	}
	return saveNum;
}

namespace {

bool IsReservedClosedRealmNamePfile(string_view name)
{
	if (name.empty())
		return true;

	std::string lowerName(name.data(), name.size());
	for (char &ch : lowerName) {
		ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
	}

	constexpr string_view kReservedWords[] = {
		"eternity",
		"diablo",
		"official",
		"support",
		"blizzard",
		"admin",
		"moderator",
		"warden",
		"system",
		"staff",
	};

	for (string_view word : kReservedWords) {
		if (lowerName.find(word.data(), 0, word.size()) != std::string::npos)
			return true;
	}

	return false;
}

} // namespace

bool pfile_ui_save_create(_uiheroinfo *heroinfo)
{
	PlayerPack pkplr;

	uint32_t saveNum = heroinfo->saveNumber;
	if (saveNum >= MAX_CHARACTERS)
		return false;
	heroinfo->saveNumber = saveNum;

	giNumberOfLevels = 25;

	if (gbIsClosedRealm) {
		if (IsReservedClosedRealmNamePfile(heroinfo->name)) {
			hero_names[saveNum][0] = '\0';
			GetRealmClient().SetSlotCharId(saveNum, 0);
			return false;
		}

		realm::HeroSummaryInfo summary {};
		std::string errMsg;
		if (!GetRealmClient().CreateHero(heroinfo->name, static_cast<uint8_t>(heroinfo->heroclass), summary, pkplr, errMsg)
		    || summary.charId == 0) {
			hero_names[saveNum][0] = '\0';
			GetRealmClient().SetSlotCharId(saveNum, 0);
			return false;
		}

		GetRealmClient().SetSlotCharId(saveNum, summary.charId);
		CopyUtf8(hero_names[saveNum], summary.name, sizeof(hero_names[saveNum]));

		if (Players.empty())
			Players.resize(1);
		Player &player = Players[0];
		// If the server returned a minimally-initialized RealmPlayerPack without starting gear, initialize via CreatePlayer
		const bool hasNoEquippedWeapon = (pkplr.InvBody[INVLOC_HAND_LEFT].idx == 0xFFFF && pkplr.InvBody[INVLOC_HAND_RIGHT].idx == 0xFFFF);
		if (hasNoEquippedWeapon && pkplr._pNumInv == 0) {
			CreatePlayer(player, heroinfo->heroclass);
			CopyUtf8(player._pName, summary.name, PlayerNameLength);
			player._pGold = CalculateGold(player);
			PackPlayer(pkplr, player);
			std::string saveErr;
			GetRealmClient().SaveHero(summary.charId, pkplr, saveErr);
		} else {
			UnPackPlayer(pkplr, player);
			if (player._pMaxHP <= 0 || player._pHitPoints <= 0) {
				CreatePlayer(player, heroinfo->heroclass);
				CopyUtf8(player._pName, summary.name, PlayerNameLength);
				player._pGold = CalculateGold(player);
				PackPlayer(pkplr, player);
			}
			RemoveAllInvalidItems(player);
			CalcPlrInv(player, false);
		}
		GetRealmClient().CacheSlotHeroPack(saveNum, pkplr);
		Game2UiPlayer(player, heroinfo, false);
		// Beta v0.9f: automatic local .dxe_bak backup writes paused.
		return true;
	}

	SaveWriter saveWriter = GetSaveWriter(saveNum);
	saveWriter.RemoveHashEntries(GetFileName);
	CopyUtf8(hero_names[saveNum], heroinfo->name, sizeof(hero_names[saveNum]));

	Player &player = Players[0];
	CreatePlayer(player, heroinfo->heroclass);
	CopyUtf8(player._pName, heroinfo->name, PlayerNameLength);
	PackPlayer(pkplr, player);
	EncodeHero(saveWriter, &pkplr);
	Game2UiPlayer(player, heroinfo, false);
	SaveHeroSpellPrefs(player, saveNum);
	if (!gbVanilla) {
		SaveHotkeys(saveWriter, player);
		SaveHeroItems(saveWriter, player);
	}

	return true;
}

bool pfile_delete_save(_uiheroinfo *heroInfo)
{
	uint32_t saveNum = heroInfo->saveNumber;
	if (gbIsClosedRealm) {
		if (saveNum < MAX_CHARACTERS) {
			std::string errMsg;
			if (!GetRealmClient().DeleteHero(GetRealmClient().GetSlotCharId(saveNum), errMsg))
				return false;
			hero_names[saveNum][0] = '\0';
			GetRealmClient().SetSlotCharId(saveNum, 0);
		}
		return true;
	}
	if (saveNum < MAX_CHARACTERS) {
		hero_names[saveNum][0] = '\0';
		RemoveFile(GetSavePath(saveNum).c_str());
	}
	return true;
}

void pfile_read_player_from_save(uint32_t saveNum, Player &player)
{
	PlayerPack pkplr {};
	if (gbIsClosedRealm) {
		std::string errMsg;
		uint64_t charId = GetRealmClient().GetSlotCharId(saveNum);
		if (charId == 0)
			charId = GetRealmClient().GetActiveCharId();
		RealmTraceLog("[3] pfile_read_player_from_save saveNum=%u charId=%llu",
		    static_cast<unsigned>(saveNum), static_cast<unsigned long long>(charId));
		if (!GetRealmClient().LoadHero(charId, pkplr, errMsg)) {
			RealmTraceLog("[3] LoadHero failed (%s) -> attempting cached fallback pack", errMsg.c_str());
			if (!GetRealmClient().GetFallbackHeroPack(saveNum, charId, pkplr)) {
				CreatePlayer(player, HeroClass::Warrior);
				if (saveNum < MAX_CHARACTERS && hero_names[saveNum][0] != '\0')
					CopyUtf8(player._pName, hero_names[saveNum], PlayerNameLength);
				player._pGold = CalculateGold(player);
				PackPlayer(pkplr, player);
			}
		}

		gbValidSaveFile = false;
		RealmTraceLog("[5] UnPackPlayer start: name='%s' class=%d lvl=%d",
		    pkplr.pName, static_cast<int>(pkplr.pClass), static_cast<int>(pkplr.pLevel));
		UnPackPlayer(pkplr, player);
		if (player._pMaxHP <= 0 || player._pHitPoints <= 0) {
			const auto fallbackClass = (pkplr.pClass <= static_cast<uint8_t>(HeroClass::Barbarian))
			    ? static_cast<HeroClass>(pkplr.pClass)
			    : HeroClass::Warrior;
			CreatePlayer(player, fallbackClass);
			if (pkplr.pName[0] != '\0')
				CopyUtf8(player._pName, pkplr.pName, PlayerNameLength);
		}
		RemoveAllInvalidItems(player);
		CalcPlrInv(player, false);
		GetRealmClient().CacheSlotHeroPack(saveNum, pkplr);
		// Beta v0.9f: automatic local .dxe_bak backup writes paused.
		RealmTraceLog("[5] UnPackPlayer & CalcPlrInv complete: hp=%d/%d lvl=%d",
		    player._pHitPoints >> 6, player._pMaxHP >> 6, static_cast<int>(player._pLevel));
		return;
	}

	{
		std::optional<SaveReader> archive = OpenSaveArchive(saveNum);
		if (!archive)
			app_fatal(_("Unable to open archive"));
		if (!ReadHero(*archive, &pkplr))
			app_fatal(_("Unable to load character"));

		gbValidSaveFile = ArchiveContainsGame(*archive);
		if (gbValidSaveFile)
			pkplr.bIsHellfire = gbIsHellfireSaveGame ? 1 : 0;
	}

	UnPackPlayer(pkplr, player);
	LoadHeroItems(player);
	RemoveAllInvalidItems(player);
	CalcPlrInv(player, false);
}

void pfile_save_level()
{
	SaveWriter saveWriter = GetSaveWriter(gSaveNumber);
	SaveLevel(saveWriter);
}

void pfile_convert_levels()
{
	SaveWriter saveWriter = GetSaveWriter(gSaveNumber);
	ConvertLevels(saveWriter);
}

void pfile_remove_temp_files()
{
	if (gbIsMultiplayer)
		return;

	SaveWriter saveWriter = GetSaveWriter(gSaveNumber);
	saveWriter.RemoveHashEntries(GetTempSaveNames);
}

void pfile_update(bool forceSave)
{
	static Uint32 prevTick;

	if (!gbIsMultiplayer)
		return;

	if (gbIsClosedRealm) {
		if (GetRealmClient().IsAsyncItemRpcInFlight()) {
			const Uint32 nowTick = SDL_GetTicks();
			if (forceSave || nowTick - prevTick > 60000) {
				GetRealmClient().MarkDeferredHeroSave(forceSave);
			}
			return;
		}
		// BUG-CR-21 Zero-Cursor-Limbo: Never persist Hero or Stash while any item is floating
		// on HoldItem or a deferred Stash snapshot is active, or during an in-flight transfer.
		if ((MyPlayer != nullptr && !MyPlayer->HoldItem.isEmpty())
		    || IsHoldItemFromStash()
		    || HasCommittedStashSnapshot()
		    || (!forceSave && IsClosedRealmStashTransferInProgress())
		    || (!forceSave && IsRealmTradeOpen)
		    || (!forceSave && GetRealmClient().IsAsyncHeroSaveInFlight())) {
			return;
		}
		bool deferredForce = false;
		if (GetRealmClient().ConsumeDeferredHeroSave(deferredForce)) {
			forceSave = forceSave || deferredForce;
			if (!forceSave) {
				// Deferred periodic save: run immediately on next tick even if prevTick was recent.
				prevTick = SDL_GetTicks() - 60001U;
			}
		}
		if (!forceSave && GetRealmClient().ShouldFlushTrailingAsyncHeroSave(SDL_GetTicks(), /*holdItemBlocked=*/false)) {
			prevTick = SDL_GetTicks() - 60001U;
		}
	}

	Uint32 tick = SDL_GetTicks();
	if (!forceSave && tick - prevTick <= 60000)
		return;

	prevTick = tick;
	if (gbIsClosedRealm && !forceSave) {
		if (!Players.empty() && MyPlayer != nullptr && !GetRealmClient().HasInGameDisconnectPending()) {
			PlayerPack pkplr {};
			Player &myPlayer = *MyPlayer;
			myPlayer._pGold = CalculateGold(myPlayer);
			GetRealmClient().SealLocalPlayerGuardStats();
			PackPlayer(pkplr, myPlayer);
			pkplr.pDifficulty = sgGameInitInfo.nDifficulty;
			GetRealmClient().SaveHeroAsync(GetRealmClient().GetActiveCharId(), pkplr);
		}
		sfile_write_stash();
		return;
	}
	pfile_write_hero();
	sfile_write_stash();
}

namespace {

bool IsWindowsReservedDeviceName(string_view name)
{
	std::string upper;
	upper.reserve(name.size());
	for (char ch : name) {
		upper.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
	}

	if (upper == "CON" || upper == "PRN" || upper == "AUX" || upper == "NUL")
		return true;

	if (upper.size() == 4
	    && (upper.compare(0, 3, "COM") == 0 || upper.compare(0, 3, "LPT") == 0)
	    && upper[3] >= '1' && upper[3] <= '9') {
		return true;
	}

	return false;
}

#ifndef UNPACKED_SAVES
bool AtomicReplaceFile(const char *from, const char *to)
{
#if defined(NXDK)
	return ::MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING) != 0;
#elif defined(_WIN64) || defined(_WIN32)
	const auto fromUtf16 = ToWideChar(from);
	const auto toUtf16 = ToWideChar(to);
	if (fromUtf16 == nullptr || toUtf16 == nullptr) {
		LogError("UTF-8 -> UTF-16 conversion error code {}", ::GetLastError());
		return false;
	}
	return ::MoveFileExW(fromUtf16.get(), toUtf16.get(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
	return std::rename(from, to) == 0;
#endif
}
#endif

} // namespace

std::string SanitizeLocalBackupName(string_view rawName)
{
	constexpr size_t MaxBackupStemLength = 64;
	std::string sanitized;
	sanitized.reserve(std::min<size_t>(rawName.size(), MaxBackupStemLength));

	for (char ch : rawName) {
		const unsigned char uch = static_cast<unsigned char>(ch);
		if (uch < 0x20 || uch == 0x7F)
			continue;

		const bool isForbidden = (ch == '/' || ch == '\\' || ch == ':' || ch == '*'
		    || ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|' || ch == '.');
		if (isForbidden) {
			if (!sanitized.empty() && sanitized.back() != '_')
				sanitized.push_back('_');
			continue;
		}
		sanitized.push_back(ch);
	}

	// Trim leading and trailing spaces and underscores (also ensures no trailing dot/space on Windows).
	size_t start = 0;
	while (start < sanitized.size() && (sanitized[start] == ' ' || sanitized[start] == '_'))
		++start;
	size_t end = sanitized.size();
	while (end > start && (sanitized[end - 1] == ' ' || sanitized[end - 1] == '_'))
		--end;
	sanitized = sanitized.substr(start, end - start);

	if (sanitized.size() > MaxBackupStemLength) {
		size_t cut = MaxBackupStemLength;
		while (cut > 0 && (static_cast<unsigned char>(sanitized[cut]) & 0xC0) == 0x80)
			--cut;
		sanitized.resize(cut);
		while (!sanitized.empty() && (sanitized.back() == ' ' || sanitized.back() == '_'))
			sanitized.pop_back();
	}

	if (sanitized.empty())
		return "hero";

	if (IsWindowsReservedDeviceName(sanitized))
		return StrCat("hero_", sanitized);

	return sanitized;
}

std::string GetLocalBackupDirectory()
{
	std::string dir = paths::PrefPath();
	if (!dir.empty() && dir.back() != '/' && dir.back() != '\\')
		dir.push_back(DirectorySeparator);
	dir.append("EternityRealmBackups");
	dir.push_back(DirectorySeparator);
	return dir;
}

std::string GetLocalBackupPath(string_view heroName)
{
	const std::string sanitizedName = SanitizeLocalBackupName(heroName);
	return StrCat(
	    GetLocalBackupDirectory(),
	    sanitizedName,
#ifdef UNPACKED_SAVES
	    gbIsHellfire ? "_hsv" DIRECTORY_SEPARATOR_STR : "_sv" DIRECTORY_SEPARATOR_STR
#else
	    gbIsHellfire ? ".hsv" : ".sv"
#endif
	);
}

bool pfile_export_local_backup(Player &player, std::string *outBackupPath, std::string *outError)
{
	if (IsClosedRealmItemRpcLocked()) {
		if (outError != nullptr)
			*outError = "Cannot back up while an item transaction is in progress.";
		return false;
	}
	if (player._pName[0] == '\0' || player._pLevel < 1 || !player.plractive) {
		if (outError != nullptr)
			*outError = "Cannot back up an uninitialized or inactive character.";
		LogVerbose("Local backup skipped: uninitialized or inactive hero (nameEmpty={}, level={}, active={})",
		    player._pName[0] == '\0', static_cast<int>(player._pLevel), player.plractive);
		return false;
	}

	const std::string backupDir = GetLocalBackupDirectory();
	RecursivelyCreateDir(backupDir.c_str());
	if (!DirectoryExists(backupDir.c_str())) {
		if (outError != nullptr)
			*outError = StrCat("Failed to create backup directory: ", backupDir);
		LogError("Local backup failed: unable to create directory {}", backupDir);
		return false;
	}

	const std::string finalPath = GetLocalBackupPath(player._pName);

	PlayerPack pkplr {};
	PackPlayer(pkplr, player);
	pkplr.pGold = SDL_SwapLE32(CalculateGold(player));
	// Standard DevilutionX .sv archives in Diablo mode use Diablo-remapped item indices
	// and bIsHellfire = 0, matching SaveHeroItems() and native DevilutionX expectations.
	if (!gbIsHellfire && gbIsClosedRealm) {
		for (int i = 0; i < NUM_INVLOC; i++)
			PackItem(pkplr.InvBody[i], player.InvBody[i], /*isHellfire=*/false);
		for (int i = 0; i < pkplr._pNumInv; i++)
			PackItem(pkplr.InvList[i], player.InvList[i], /*isHellfire=*/false);
		for (int i = 0; i < MaxBeltItems; i++)
			PackItem(pkplr.SpdList[i], player.SpdList[i], /*isHellfire=*/false);
		pkplr.bIsHellfire = 0;
	}

#ifdef UNPACKED_SAVES
	RecursivelyCreateDir(finalPath.c_str());
	if (!DirectoryExists(finalPath.c_str())) {
		if (outError != nullptr)
			*outError = StrCat("Failed to create backup directory: ", finalPath);
		return false;
	}
	bool writeOk = false;
	{
		SaveWriter saveWriter(std::string(finalPath));
		writeOk = EncodeHeroChecked(saveWriter, &pkplr);
		if (writeOk && !gbVanilla) {
			SaveHotkeys(saveWriter, player);
			SaveHeroItems(saveWriter, player);
		}
	}
	if (!writeOk) {
		if (outError != nullptr)
			*outError = StrCat("Failed to write backup streams into: ", finalPath);
		return false;
	}
#else
	const std::string tempPath = StrCat(finalPath, ".tmp");
	if (FileExists(tempPath.c_str()))
		RemoveFile(tempPath.c_str());

	// Probe writability before constructing MpqWriter (whose constructor calls app_fatal on open error).
	FILE *probe = OpenFile(tempPath.c_str(), "wb");
	if (probe == nullptr) {
		if (outError != nullptr)
			*outError = StrCat("Failed to open temporary backup file for writing: ", tempPath);
		LogError("Local backup failed: unable to create temp file {}", tempPath);
		return false;
	}
	std::fclose(probe);

	bool writeOk = false;
	{
		SaveWriter saveWriter(tempPath);
		writeOk = EncodeHeroChecked(saveWriter, &pkplr);
		if (writeOk && !gbVanilla) {
			SaveHotkeys(saveWriter, player);
			SaveHeroItems(saveWriter, player);
		}
	}

	std::uintmax_t writtenSize = 0;
	if (!writeOk || !GetFileSize(tempPath.c_str(), &writtenSize) || writtenSize == 0) {
		RemoveFile(tempPath.c_str());
		if (outError != nullptr)
			*outError = StrCat("Failed to write backup archive: ", tempPath);
		LogError("Local backup failed: incomplete write for {}", tempPath);
		return false;
	}

	if (!AtomicReplaceFile(tempPath.c_str(), finalPath.c_str())) {
		RemoveFile(tempPath.c_str());
		if (outError != nullptr)
			*outError = StrCat("Failed to atomically commit backup file: ", finalPath);
		LogError("Local backup failed: atomic rename {} -> {} failed", tempPath, finalPath);
		return false;
	}
#endif

	if (outBackupPath != nullptr)
		*outBackupPath = finalPath;
	LogVerbose("Local backup exported: {}", finalPath);
	return true;
}

} // namespace devilution
