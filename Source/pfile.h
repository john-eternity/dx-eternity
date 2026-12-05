/**
 * @file pfile.h
 *
 * Interface of the save game encoding functionality.
 */
#pragma once

#include <cstdint>
#include <string>

#include "DiabloUI/diabloui.h"
#include "player.h"
#include "utils/stdcompat/string_view.hpp"

#ifdef UNPACKED_SAVES
#include "utils/file_util.h"
#else
#include "mpq/mpq_reader.hpp"
#include "mpq/mpq_writer.hpp"
#endif

namespace devilution {

#define MAX_CHARACTERS 99

extern bool gbValidSaveFile;

#ifdef UNPACKED_SAVES
struct SaveReader {
	explicit SaveReader(std::string &&dir)
	    : dir_(std::move(dir))
	{
	}

	const std::string &dir() const
	{
		return dir_;
	}

	std::unique_ptr<byte[]> ReadFile(const char *filename, std::size_t &fileSize, int32_t &error);

	bool HasFile(const char *path)
	{
		return ::devilution::FileExists((dir_ + path).c_str());
	}

private:
	std::string dir_;
};

struct SaveWriter {
	explicit SaveWriter(std::string &&dir)
	    : dir_(std::move(dir))
	{
	}

	bool WriteFile(const char *filename, const byte *data, size_t size);

	bool HasFile(const char *path)
	{
		return ::devilution::FileExists((dir_ + path).c_str());
	}

	void RenameFile(const char *from, const char *to)
	{
		::devilution::RenameFile((dir_ + from).c_str(), (dir_ + to).c_str());
	}

	void RemoveHashEntry(const char *path)
	{
		RemoveFile((dir_ + path).c_str());
	}

	void RemoveHashEntries(bool (*fnGetName)(uint8_t, char *));

private:
	std::string dir_;
};

#else
using SaveReader = MpqArchive;
using SaveWriter = MpqWriter;
#endif

/**
 * @brief Comparsion result of pfile_compare_hero_demo
 */
struct HeroCompareResult {
	enum Status : uint8_t {
		ReferenceNotFound,
		Same,
		Difference,
	};
	Status status;
	std::string message;
};

std::optional<SaveReader> OpenSaveArchive(uint32_t saveNum);
std::optional<SaveReader> OpenStashArchive();
const char *pfile_get_password();
std::unique_ptr<byte[]> ReadArchive(SaveReader &archive, const char *pszName, size_t *pdwLen = nullptr);
void pfile_write_hero(bool writeGameData = false);
bool pfile_write_hero_sync(bool writeGameData = false, std::string *outError = nullptr);

#ifndef DISABLE_DEMOMODE
/**
 * @brief Save a reference game-state (save game) for the demo recording
 * @param demo that is recorded
 */
void pfile_write_hero_demo(int demo);
/**
 * @brief Compares the actual game-state (savegame) with a reference game-state (save game from demo recording)
 * @param demo for the comparsion
 * @param logDetails in case of a difference log details
 * @return The comparsion result.
 */
HeroCompareResult pfile_compare_hero_demo(int demo, bool logDetails);
#endif

void sfile_write_stash();
bool sfile_write_stash_sync(bool forceWrite = false);

/**
 * @brief Returns true while a multi-step Closed Realm stash transfer is executing.
 * Periodic autosaves must not fire between Step 1 and Step 2.
 */
bool IsClosedRealmStashTransferInProgress();

class ScopedStashTransferGuard {
public:
	ScopedStashTransferGuard();
	~ScopedStashTransferGuard();

	ScopedStashTransferGuard(const ScopedStashTransferGuard &) = delete;
	ScopedStashTransferGuard &operator=(const ScopedStashTransferGuard &) = delete;
};

bool pfile_ui_set_hero_infos(bool (*uiAddHeroInfo)(_uiheroinfo *));
void pfile_ui_set_class_stats(unsigned int playerClass, _uidefaultstats *classStats);
uint32_t pfile_ui_get_first_unused_save_num();
bool pfile_ui_save_create(_uiheroinfo *heroinfo);
bool pfile_delete_save(_uiheroinfo *heroInfo);
void pfile_read_player_from_save(uint32_t saveNum, Player &player);
void pfile_save_level();
void pfile_convert_levels();
void pfile_remove_temp_files();
std::unique_ptr<byte[]> pfile_read(const char *pszName, size_t *pdwLen);
void pfile_update(bool forceSave);

bool IsPlayerSpellOwned(const Player &player, SpellID spellId, SpellType spellType);
void ValidatePlayerSpellBindings(Player &player, bool fallbackDefaultActive = false);
bool LoadHeroSpellPrefs(Player &player, uint32_t saveNum = UINT32_MAX);
void SaveHeroSpellPrefs(const Player &player, uint32_t saveNum = UINT32_MAX);

/**
 * @brief Sanitize a character name into a safe single-segment filename stem
 * (no path traversal, no invalid Windows filename characters, no reserved device names).
 */
std::string SanitizeLocalBackupName(string_view rawName);

/**
 * @brief Returns the dedicated local one-way backup directory path:
 * <PrefPath>/EternityRealmBackups/
 */
std::string GetLocalBackupDirectory();

/**
 * @brief Returns the full path for a character's local .sv / .hsv backup archive.
 */
std::string GetLocalBackupPath(string_view heroName);

/**
 * @brief Strictly ONE-WAY atomic local backup export of a player's current state
 * to standard DevilutionX .sv (Diablo) or .hsv (Hellfire) MPQ format inside
 * <PrefPath>/EternityRealmBackups/.
 *
 * Uses temp-file + atomic replace so crashes never corrupt an existing backup.
 * Local backups are strictly one-way and are never loaded or imported onto the Closed Realm.
 */
bool pfile_export_local_backup(Player &player, std::string *outBackupPath = nullptr, std::string *outError = nullptr);

} // namespace devilution
