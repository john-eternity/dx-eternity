#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <thread>
#include <vector>

#include <SDL.h>
#include <fmt/format.h>
#include <sodium.h>

#include "DiabloUI/diabloui.h"
#include "DiabloUI/eternity_lobby.hpp"
#include "DiabloUI/realm_nav.hpp"
#include "DiabloUI/selok.h"
#include "controls/input.h"
#include "controls/menu_controls.h"
#include "diablo.h"
#include "effects.h"
#include "engine/palette.h"
#include "engine/render/text_render.hpp"
#include "net/realm_client.h"
#include "options.h"
#include "stores.h"
#include "storm/storm_net.hpp"
#include "utils/display.h"
#include "utils/file_util.h"
#include "utils/language.h"
#include "utils/paths.h"
#include "utils/sdl_geometry.h"
#include "utils/utf8.hpp"

namespace devilution {

int provider;
const char *ConnectionNames[] {
	"ZeroTier",
	N_("Client-Server (TCP)"),
	N_("Offline"),
	N_("Closed Realm"),
};

namespace {

char selconn_MaxPlayers[64];
char selconn_Description[256];
char selconn_Gateway[136];
bool selconn_ReturnValue = false;
bool selconn_EndMenu = false;
GameData *selconn_GameData;

std::vector<std::unique_ptr<UiListItem>> vecConnItems;
std::vector<std::unique_ptr<UiItemBase>> vecSelConnDlg;

#define DESCRIPTION_WIDTH 205

void SelconnEsc();
void SelconnFocus(int value);
void SelconnSelect(int value);

constexpr const char *kLegacySavedCredentialsFilename = "realm_credentials.txt";
constexpr const char *kSavedAccountsIniFilename = "realm_accounts.ini";
constexpr std::size_t kMaxSavedRealmAccounts = 8;

struct SavedRealmAccount {
	std::string accountName;
	std::string password;
	uint64_t lastUsed = 0;
};

struct ScopedBufferZero {
	void *ptr = nullptr;
	std::size_t len = 0;
	ScopedBufferZero(void *p, std::size_t n) noexcept
	    : ptr(p)
	    , len(n)
	{
	}
	~ScopedBufferZero() noexcept
	{
		if (ptr != nullptr && len > 0) {
			sodium_memzero(ptr, len);
		}
	}
};

struct ScopedStringZero {
	std::string &str;
	explicit ScopedStringZero(std::string &s) noexcept
	    : str(s)
	{
	}
	~ScopedStringZero() noexcept
	{
		if (!str.empty()) {
			sodium_memzero(&str[0], str.size());
			str.clear();
		}
	}
};

void StripTrailingNewline(char *str)
{
	if (str == nullptr)
		return;
	std::size_t len = std::strlen(str);
	while (len > 0 && (str[len - 1] == '\r' || str[len - 1] == '\n')) {
		str[--len] = '\0';
	}
}

bool EqualsIgnoreCaseAscii(const std::string &a, const std::string &b)
{
	if (a.size() != b.size())
		return false;
	for (std::size_t i = 0; i < a.size(); ++i) {
		if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
			return false;
	}
	return true;
}

int HexDigitValue(char ch)
{
	if (ch >= '0' && ch <= '9')
		return ch - '0';
	if (ch >= 'a' && ch <= 'f')
		return 10 + (ch - 'a');
	if (ch >= 'A' && ch <= 'F')
		return 10 + (ch - 'A');
	return -1;
}

std::string EncodeHexObfuscated(const std::string &plain)
{
	static constexpr char kHex[] = "0123456789ABCDEF";
	static constexpr uint8_t kMask = 0x5AU;
	std::string out;
	out.reserve(plain.size() * 2);
	for (std::size_t i = 0; i < plain.size(); ++i) {
		const uint8_t b = static_cast<uint8_t>(plain[i]) ^ static_cast<uint8_t>(kMask + (i * 13U));
		out.push_back(kHex[(b >> 4) & 0x0FU]);
		out.push_back(kHex[b & 0x0FU]);
	}
	return out;
}

bool DecodeHexObfuscated(const std::string &hex, std::string &outPlain)
{
	outPlain.clear();
	if ((hex.size() % 2) != 0)
		return false;
	static constexpr uint8_t kMask = 0x5AU;
	outPlain.reserve(hex.size() / 2);
	for (std::size_t i = 0; i < hex.size(); i += 2) {
		const int hi = HexDigitValue(hex[i]);
		const int lo = HexDigitValue(hex[i + 1]);
		if (hi < 0 || lo < 0)
			return false;
		const uint8_t b = static_cast<uint8_t>((hi << 4) | lo);
		const uint8_t decoded = b ^ static_cast<uint8_t>(kMask + ((i / 2) * 13U));
		outPlain.push_back(static_cast<char>(decoded));
	}
	return true;
}

std::string PercentEscapeIniValue(const std::string &in)
{
	static constexpr char kHex[] = "0123456789ABCDEF";
	std::string out;
	out.reserve(in.size());
	for (unsigned char ch : in) {
		if (ch < 0x20U || ch > 0x7EU || ch == '%' || ch == '=' || ch == '[' || ch == ']' || ch == ';' || ch == '#') {
			out.push_back('%');
			out.push_back(kHex[(ch >> 4) & 0x0FU]);
			out.push_back(kHex[ch & 0x0FU]);
		} else {
			out.push_back(static_cast<char>(ch));
		}
	}
	return out;
}

std::string PercentUnescapeIniValue(const std::string &in)
{
	std::string out;
	out.reserve(in.size());
	for (std::size_t i = 0; i < in.size(); ++i) {
		if (in[i] == '%' && i + 2 < in.size()) {
			const int hi = HexDigitValue(in[i + 1]);
			const int lo = HexDigitValue(in[i + 2]);
			if (hi >= 0 && lo >= 0) {
				out.push_back(static_cast<char>((hi << 4) | lo));
				i += 2;
				continue;
			}
		}
		out.push_back(in[i]);
	}
	return out;
}

bool LoadLegacyRealmCredentials(
    char *outUser,
    std::size_t userSize,
    char *outPass,
    std::size_t passSize,
    std::string *outLegacyPath = nullptr)
{
	if (outUser != nullptr && userSize > 0)
		outUser[0] = '\0';
	if (outPass != nullptr && passSize > 0)
		outPass[0] = '\0';
	if (outLegacyPath != nullptr)
		outLegacyPath->clear();

	std::string matchedPath = paths::BasePath() + kLegacySavedCredentialsFilename;
	FILE *fp = OpenFile(matchedPath.c_str(), "rb");
	if (fp == nullptr) {
		matchedPath = paths::PrefPath() + kLegacySavedCredentialsFilename;
		fp = OpenFile(matchedPath.c_str(), "rb");
	}
	if (fp == nullptr)
		return false;

	char line1[64] {};
	char line2[64] {};
	ScopedBufferZero zeroLine2(line2, sizeof(line2));
	const bool hasLine1 = std::fgets(line1, sizeof(line1), fp) != nullptr;
	const bool hasLine2 = std::fgets(line2, sizeof(line2), fp) != nullptr;
	std::fclose(fp);

	if (!hasLine1 || !hasLine2)
		return false;

	StripTrailingNewline(line1);
	StripTrailingNewline(line2);
	if (line1[0] == '\0' || line2[0] == '\0')
		return false;

	if (outUser != nullptr && userSize > 0)
		CopyUtf8(outUser, line1, userSize);
	if (outPass != nullptr && passSize > 0)
		CopyUtf8(outPass, line2, passSize);
	if (outLegacyPath != nullptr)
		*outLegacyPath = std::move(matchedPath);
	return true;
}

bool SaveSavedRealmAccounts(const std::vector<SavedRealmAccount> &accounts)
{
	const std::string primaryPath = paths::PrefPath() + kSavedAccountsIniFilename;
	FILE *fp = OpenFile(primaryPath.c_str(), "wb");
	if (fp == nullptr) {
		const std::string fallbackPath = paths::BasePath() + kSavedAccountsIniFilename;
		fp = OpenFile(fallbackPath.c_str(), "wb");
	}
	if (fp == nullptr)
		return false;

	const std::size_t count = std::min(accounts.size(), kMaxSavedRealmAccounts);
	std::fprintf(fp, "[EternityRealmAccounts]\n");
	std::fprintf(fp, "Count=%zu\n", count);
	for (std::size_t i = 0; i < count; ++i) {
		const std::string escapedName = PercentEscapeIniValue(accounts[i].accountName);
		const std::string encodedPass = EncodeHexObfuscated(accounts[i].password);
		std::fprintf(fp, "Account%zu=%s\n", i, escapedName.c_str());
		std::fprintf(fp, "Pass%zu=%s\n", i, encodedPass.c_str());
		std::fprintf(fp, "LastUsed%zu=%llu\n", i, static_cast<unsigned long long>(accounts[i].lastUsed));
	}
	const bool writeOk = (std::ferror(fp) == 0);
	const bool closeOk = (std::fclose(fp) == 0);
	return writeOk && closeOk;
}

std::vector<SavedRealmAccount> LoadSavedRealmAccounts()
{
	std::vector<SavedRealmAccount> accounts;

	const std::string primaryPath = paths::PrefPath() + kSavedAccountsIniFilename;
	FILE *fp = OpenFile(primaryPath.c_str(), "rb");
	if (fp == nullptr) {
		const std::string fallbackPath = paths::BasePath() + kSavedAccountsIniFilename;
		fp = OpenFile(fallbackPath.c_str(), "rb");
	}

	if (fp != nullptr) {
		bool inSection = false;
		SavedRealmAccount slots[kMaxSavedRealmAccounts];
		bool hasName[kMaxSavedRealmAccounts] {};
		bool hasPass[kMaxSavedRealmAccounts] {};

		char lineBuf[256] {};
		while (std::fgets(lineBuf, sizeof(lineBuf), fp) != nullptr) {
			StripTrailingNewline(lineBuf);
			std::string line(lineBuf);
			if (line.empty() || line[0] == ';' || line[0] == '#')
				continue;
			if (line.front() == '[' && line.back() == ']') {
				inSection = (line == "[EternityRealmAccounts]");
				continue;
			}
			if (!inSection)
				continue;

			const std::size_t eq = line.find('=');
			if (eq == std::string::npos)
				continue;
			const std::string key = line.substr(0, eq);
			const std::string val = line.substr(eq + 1);

			if (key.rfind("Account", 0) == 0 && key.size() > 7) {
				const unsigned long idx = std::strtoul(key.c_str() + 7, nullptr, 10);
				if (idx < kMaxSavedRealmAccounts) {
					slots[idx].accountName = PercentUnescapeIniValue(val);
					hasName[idx] = !slots[idx].accountName.empty();
				}
			} else if (key.rfind("Pass", 0) == 0 && key.size() > 4) {
				const unsigned long idx = std::strtoul(key.c_str() + 4, nullptr, 10);
				if (idx < kMaxSavedRealmAccounts) {
					std::string decoded;
					if (DecodeHexObfuscated(val, decoded)) {
						slots[idx].password = std::move(decoded);
						hasPass[idx] = true;
					}
				}
			} else if (key.rfind("LastUsed", 0) == 0 && key.size() > 8) {
				const unsigned long idx = std::strtoul(key.c_str() + 8, nullptr, 10);
				if (idx < kMaxSavedRealmAccounts) {
					slots[idx].lastUsed = static_cast<uint64_t>(std::strtoull(val.c_str(), nullptr, 10));
				}
			}
		}
		std::fclose(fp);

		for (std::size_t i = 0; i < kMaxSavedRealmAccounts; ++i) {
			if (hasName[i] && hasPass[i]) {
				accounts.push_back(std::move(slots[i]));
			}
		}
	}

	// Migrate legacy single-account realm_credentials.txt if new INI is empty
	if (accounts.empty()) {
		char legacyUser[32] {};
		char legacyPass[32] {};
		ScopedBufferZero zeroLegacyPass(legacyPass, sizeof(legacyPass));
		std::string legacyPath;
		if (LoadLegacyRealmCredentials(legacyUser, sizeof(legacyUser), legacyPass, sizeof(legacyPass), &legacyPath)) {
			SavedRealmAccount migrated;
			migrated.accountName = legacyUser;
			migrated.password = legacyPass;
			migrated.lastUsed = static_cast<uint64_t>(std::time(nullptr));
			accounts.push_back(std::move(migrated));
			if (SaveSavedRealmAccounts(accounts) && !legacyPath.empty()) {
				std::remove(legacyPath.c_str());
			}
		}
	}

	return accounts;
}

void UpsertSavedRealmAccount(std::vector<SavedRealmAccount> &accounts, const char *username, const char *password)
{
	if (username == nullptr || username[0] == '\0' || password == nullptr || password[0] == '\0')
		return;

	const std::string userStr(username);
	const std::string passStr(password);
	accounts.erase(
	    std::remove_if(accounts.begin(), accounts.end(), [&](const SavedRealmAccount &entry) {
		    return EqualsIgnoreCaseAscii(entry.accountName, userStr);
	    }),
	    accounts.end());

	SavedRealmAccount entry;
	entry.accountName = userStr;
	entry.password = passStr;
	entry.lastUsed = static_cast<uint64_t>(std::time(nullptr));
	accounts.insert(accounts.begin(), std::move(entry));

	if (accounts.size() > kMaxSavedRealmAccounts) {
		accounts.resize(kMaxSavedRealmAccounts);
	}
	SaveSavedRealmAccounts(accounts);
}

void DeleteSavedRealmAccount(std::vector<SavedRealmAccount> &accounts, std::size_t index)
{
	if (index >= accounts.size())
		return;
	accounts.erase(accounts.begin() + static_cast<std::ptrdiff_t>(index));
	SaveSavedRealmAccounts(accounts);
}

uint8_t FindNearestUiPaletteIndex(uint8_t r, uint8_t g, uint8_t b)
{
	uint8_t bestIdx = 0;
	int bestDist = 0x7FFFFFFF;
	for (int i = 0; i < 256; ++i) {
		const int dr = static_cast<int>(orig_palette[i].r) - static_cast<int>(r);
		const int dg = static_cast<int>(orig_palette[i].g) - static_cast<int>(g);
		const int db = static_cast<int>(orig_palette[i].b) - static_cast<int>(b);
		const int dist = dr * dr + dg * dg + db * db;
		if (dist < bestDist) {
			bestDist = dist;
			bestIdx = static_cast<uint8_t>(i);
		}
	}
	return bestIdx;
}

void FillSurfaceRect(const Surface &out, const SDL_Rect &rect, uint8_t color)
{
	const int x0 = std::max<int>(0, rect.x);
	const int y0 = std::max<int>(0, rect.y);
	const int x1 = std::min<int>(out.w(), rect.x + rect.w);
	const int y1 = std::min<int>(out.h(), rect.y + rect.h);
	if (x0 >= x1 || y0 >= y1)
		return;
	const std::size_t span = static_cast<std::size_t>(x1 - x0);
	for (int y = y0; y < y1; ++y) {
		std::memset(out.at(x0, y), color, span);
	}
}

void DrawSurfaceBorder(const Surface &out, const SDL_Rect &rect, uint8_t color)
{
	if (rect.w <= 0 || rect.h <= 0)
		return;
	const int x0 = rect.x;
	const int y0 = rect.y;
	const int x1 = rect.x + rect.w - 1;
	const int y1 = rect.y + rect.h - 1;
	for (int x = x0; x <= x1; ++x) {
		out.SetPixel({ x, y0 }, color);
		out.SetPixel({ x, y1 }, color);
	}
	for (int y = y0; y <= y1; ++y) {
		out.SetPixel({ x0, y }, color);
		out.SetPixel({ x1, y }, color);
	}
}

bool PointInSdlRect(int x, int y, const SDL_Rect &rect)
{
	return x >= rect.x && x < rect.x + rect.w && y >= rect.y && y < rect.y + rect.h;
}

bool RunTextPromptDialog(const char *heading, const char *prompt, const char *descText, char *buffer, std::size_t maxLen, bool allowEmpty, bool isPassword = false, bool *ioMaskPassword = nullptr, bool compactWideInput = false)
{
	std::vector<std::unique_ptr<UiItemBase>> dlg;
	bool accepted = false;
	bool done = false;
	bool localMask = true;
	bool *maskState = (ioMaskPassword != nullptr) ? ioMaskPassword : &localMask;

	LoadBackgroundArt("ui_art\\selgame");
	UiAddBackground(&dlg);
	UiAddLogo(&dlg);

	const Point uiPosition = GetUIRectangle().position;

	char wrappedDesc[256];
	CopyUtf8(wrappedDesc, WordWrapString(descText, DESCRIPTION_WIDTH), sizeof(wrappedDesc));

	SDL_Rect rectTitle = { (Sint16)(uiPosition.x + 24), (Sint16)(uiPosition.y + 161), 590, 35 };
	dlg.push_back(std::make_unique<UiArtText>(heading, rectTitle, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

	SDL_Rect rectDescLabel = { (Sint16)(uiPosition.x + 35), (Sint16)(uiPosition.y + 211), 205, 192 };
	dlg.push_back(std::make_unique<UiArtText>(_("Realm Info:").data(), rectDescLabel, UiFlags::FontSize24 | UiFlags::ColorUiSilver));

	SDL_Rect rectDesc = { (Sint16)(uiPosition.x + 35), (Sint16)(uiPosition.y + 256), DESCRIPTION_WIDTH, 192 };
	dlg.push_back(std::make_unique<UiArtText>(wrappedDesc, rectDesc, UiFlags::FontSize12 | UiFlags::ColorUiSilverDark, 1, 16));

	SDL_Rect rectPrompt = { (Sint16)(uiPosition.x + 305), (Sint16)(uiPosition.y + 211), 285, 33 };
	dlg.push_back(std::make_unique<UiArtText>(prompt, rectPrompt, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

	const SDL_Rect rectEdit = compactWideInput
	    ? SDL_Rect { (Sint16)(uiPosition.x + 275), (Sint16)(uiPosition.y + 314), 335, 33 }
	    : SDL_Rect { (Sint16)(uiPosition.x + 305), (Sint16)(uiPosition.y + 314), 285, 33 };
	const UiFlags editFlags = compactWideInput
	    ? (UiFlags::AlignCenter | UiFlags::FontSize12 | UiFlags::VerticalCenter | UiFlags::ColorUiGold)
	    : (UiFlags::FontSize24 | UiFlags::ColorUiGold);
	auto editItem = std::make_unique<UiEdit>(prompt, buffer, maxLen, allowEmpty, rectEdit, editFlags, isPassword && *maskState, compactWideInput);
	UiEdit *editPtr = editItem.get();
	dlg.push_back(std::move(editItem));

	static UiEdit *sEditPtr = nullptr;
	static UiArtTextButton *sToggleBtnPtr = nullptr;
	static bool *sMaskState = nullptr;
	sEditPtr = editPtr;
	sToggleBtnPtr = nullptr;
	sMaskState = maskState;

	if (isPassword) {
		SDL_Rect rectToggle = { (Sint16)(uiPosition.x + 305), (Sint16)(uiPosition.y + 365), 285, 28 };
		const char *initialToggleText = *maskState ? _("Show Password").data() : _("Hide Password").data();
		auto toggleBtn = std::make_unique<UiArtTextButton>(
		    initialToggleText,
		    []() {
			    if (sEditPtr == nullptr || sMaskState == nullptr)
				    return;
			    *sMaskState = !*sMaskState;
			    sEditPtr->m_masked = *sMaskState;
			    if (sToggleBtnPtr != nullptr) {
				    sToggleBtnPtr->SetText(*sMaskState ? _("Show Password") : _("Hide Password"));
			    }
		    },
		    rectToggle,
		    UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize12 | UiFlags::ColorUiSilver);
		sToggleBtnPtr = toggleBtn.get();
		dlg.push_back(std::move(toggleBtn));
	}

	SDL_Rect rectOk = { (Sint16)(uiPosition.x + 299), (Sint16)(uiPosition.y + 427), 140, 35 };
	dlg.push_back(std::make_unique<UiArtTextButton>(_("OK"), &UiFocusNavigationSelect, rectOk, UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize30 | UiFlags::ColorUiGold));

	SDL_Rect rectCancel = { (Sint16)(uiPosition.x + 449), (Sint16)(uiPosition.y + 427), 140, 35 };
	dlg.push_back(std::make_unique<UiArtTextButton>(_("CANCEL"), &UiFocusNavigationEsc, rectCancel, UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize30 | UiFlags::ColorUiGold));

	static bool *sAccepted = nullptr;
	static bool *sDone = nullptr;
	sAccepted = &accepted;
	sDone = &done;

	UiInitList(
	    nullptr,
	    [](int) {
		    *sAccepted = true;
		    *sDone = true;
	    },
	    []() {
		    *sAccepted = false;
		    *sDone = true;
	    },
	    dlg);

	while (!done) {
		UiClearScreen();
		UiPollAndRender([isPassword](SDL_Event &event) -> bool {
			if (isPassword && event.type == SDL_KEYDOWN && (event.key.keysym.sym == SDLK_TAB || event.key.keysym.sym == SDLK_F2)) {
				if (sToggleBtnPtr != nullptr) {
					sToggleBtnPtr->Activate();
					return true;
				}
			}
			return false;
		});
	}
	sEditPtr = nullptr;
	sToggleBtnPtr = nullptr;
	sMaskState = nullptr;
	UiInitList_clear();
	ArtBackground = std::nullopt;
	return accepted;
}

bool RunRealmCredentialsDialog(
    bool isRegister,
    char *userBuf,
    std::size_t userMaxLen,
    char *passBuf,
    std::size_t passMaxLen,
    bool &maskPassword,
    std::vector<SavedRealmAccount> &savedAccounts)
{
	std::vector<std::unique_ptr<UiItemBase>> baseDlg;
	std::vector<std::unique_ptr<UiItemBase>> emptyUiList;

	LoadBackgroundArt("ui_art\\selgame");
	UiAddBackground(&baseDlg);
	UiAddLogo(&baseDlg);

	const Point uiPosition = GetUIRectangle().position;

	const char *heading = isRegister ? _("Create Realm Account").data() : _("Realm Account Login").data();
	char descBuf[320] {};
	std::snprintf(
	    descBuf,
	    sizeof(descBuf),
	    "Server:\n%s:%u\n\n%s",
	    sgOptions.Network.szRealmHost[0] != '\0' ? sgOptions.Network.szRealmHost : kDefaultClosedRealmHost,
	    static_cast<unsigned>(*sgOptions.Network.realmPort != 0 ? *sgOptions.Network.realmPort : 6112),
	    isRegister
	        ? "Usernames: 3-20 chars.\nTab switches fields.\nF2 toggles password."
	        : "Click v beside Account Name to pick a saved account.\nTab switches fields.\nF2 toggles password.");
	char wrappedDesc[320] {};
	CopyUtf8(wrappedDesc, WordWrapString(descBuf, DESCRIPTION_WIDTH), sizeof(wrappedDesc));

	SDL_Rect rectTitle = { (Sint16)(uiPosition.x + 24), (Sint16)(uiPosition.y + 161), 590, 35 };
	baseDlg.push_back(std::make_unique<UiArtText>(heading, rectTitle, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

	SDL_Rect rectDescLabel = { (Sint16)(uiPosition.x + 35), (Sint16)(uiPosition.y + 211), 205, 30 };
	baseDlg.push_back(std::make_unique<UiArtText>(_("Realm Info:").data(), rectDescLabel, UiFlags::FontSize24 | UiFlags::ColorUiSilver));

	SDL_Rect rectDesc = { (Sint16)(uiPosition.x + 35), (Sint16)(uiPosition.y + 256), DESCRIPTION_WIDTH, 192 };
	baseDlg.push_back(std::make_unique<UiArtText>(wrappedDesc, rectDesc, UiFlags::FontSize12 | UiFlags::ColorUiSilverDark, 1, 16));

	// Layout rects (zero overlap across Account, Dropdown, Password, Show Password, OK/CANCEL)
	const SDL_Rect rectUserLabel = { (Sint16)(uiPosition.x + 305), (Sint16)(uiPosition.y + 206), 285, 20 };
	const SDL_Rect rectUserBox = isRegister
	    ? SDL_Rect { (Sint16)(uiPosition.x + 305), (Sint16)(uiPosition.y + 228), 285, 30 }
	    : SDL_Rect { (Sint16)(uiPosition.x + 305), (Sint16)(uiPosition.y + 228), 248, 30 };
	const SDL_Rect rectDropdownBtn = { (Sint16)(uiPosition.x + 557), (Sint16)(uiPosition.y + 228), 33, 30 };
	const SDL_Rect rectPassLabel = { (Sint16)(uiPosition.x + 305), (Sint16)(uiPosition.y + 272), 285, 20 };
	const SDL_Rect rectPassBox = { (Sint16)(uiPosition.x + 305), (Sint16)(uiPosition.y + 294), 285, 30 };
	const SDL_Rect rectShowPassBtn = { (Sint16)(uiPosition.x + 305), (Sint16)(uiPosition.y + 336), 285, 26 };
	const SDL_Rect rectOkBtn = { (Sint16)(uiPosition.x + 299), (Sint16)(uiPosition.y + 427), 140, 35 };
	const SDL_Rect rectCancelBtn = { (Sint16)(uiPosition.x + 449), (Sint16)(uiPosition.y + 427), 140, 35 };

	constexpr int kDropdownRowHeight = 20;
	constexpr int kDropdownPadY = 3;
	constexpr int kDeleteBtnWidth = 22;

	// Palette-matched dark Gothic colors for the active selgame.pcx palette
	const uint8_t colBgPanel = FindNearestUiPaletteIndex(12, 10, 10);
	const uint8_t colBgBox = FindNearestUiPaletteIndex(20, 16, 14);
	const uint8_t colBgHover = FindNearestUiPaletteIndex(58, 42, 20);
	const uint8_t colSelHighlight = FindNearestUiPaletteIndex(108, 80, 32);
	const uint8_t colCaret = FindNearestUiPaletteIndex(244, 212, 128);
	const uint8_t colBorderIdle = FindNearestUiPaletteIndex(108, 90, 62);
	const uint8_t colBorderActive = FindNearestUiPaletteIndex(224, 184, 88);
	const uint8_t colInnerLine = FindNearestUiPaletteIndex(48, 38, 26);
	const uint8_t colDangerHover = FindNearestUiPaletteIndex(132, 26, 22);

	int activeField = (userBuf[0] != '\0' && passBuf[0] == '\0') ? 1 : 0; // 0 = Account Name, 1 = Password, -1 = Button focused
	int focusControl = activeField; // 0 = Account Name, 1 = Password, 2 = Show/Hide Password, 3 = OK, 4 = CANCEL
	std::size_t fieldCaret[2] = { std::strlen(userBuf), std::strlen(passBuf) };
	std::size_t fieldSelAnchor[2] = { fieldCaret[0], fieldCaret[1] };
	bool draggingFieldSel = false;
	uint32_t caretResetTick = SDL_GetTicks();
	uint32_t lastFieldClickTick = 0;
	int lastFieldClickIdx = -1;
	bool dropdownOpen = false;
	int dropdownSelected = 0;
	int pressedBtn = 0; // 1 = OK, 2 = CANCEL
	bool accepted = false;
	bool done = false;

	auto getFieldBuf = [&](int f) -> char * { return (f == 0) ? userBuf : passBuf; };
	auto getFieldMaxLen = [&](int f) -> std::size_t { return (f == 0) ? userMaxLen : passMaxLen; };
	auto getFieldBox = [&](int f) -> const SDL_Rect & { return (f == 0) ? rectUserBox : rectPassBox; };

	auto getFieldDisplay = [&](int f) -> std::string {
		const char *raw = getFieldBuf(f);
		const std::size_t len = std::strlen(raw);
		if (f == 1 && maskPassword)
			return std::string(len, '*');
		return std::string(raw, len);
	};

	auto clampFieldCursor = [&](int f) {
		const std::size_t len = std::strlen(getFieldBuf(f));
		if (fieldCaret[f] > len)
			fieldCaret[f] = len;
		if (fieldSelAnchor[f] > len)
			fieldSelAnchor[f] = len;
	};

	auto getFieldSelRange = [&](int f) -> std::pair<std::size_t, std::size_t> {
		clampFieldCursor(f);
		const std::size_t lo = std::min(fieldCaret[f], fieldSelAnchor[f]);
		const std::size_t hi = std::max(fieldCaret[f], fieldSelAnchor[f]);
		return { lo, hi };
	};

	auto setFieldCaret = [&](int f, std::size_t pos, bool keepSelection) {
		const std::size_t len = std::strlen(getFieldBuf(f));
		const std::size_t clamped = std::min(pos, len);
		fieldCaret[f] = clamped;
		if (!keepSelection)
			fieldSelAnchor[f] = clamped;
		caretResetTick = SDL_GetTicks();
	};

	auto selectAllField = [&](int f) {
		const std::size_t len = std::strlen(getFieldBuf(f));
		fieldSelAnchor[f] = 0;
		fieldCaret[f] = len;
		caretResetTick = SDL_GetTicks();
	};

	auto deleteFieldSelection = [&](int f) -> bool {
		auto [lo, hi] = getFieldSelRange(f);
		if (lo >= hi)
			return false;
		char *buf = getFieldBuf(f);
		const std::size_t len = std::strlen(buf);
		std::memmove(buf + lo, buf + hi, len - hi + 1);
		fieldCaret[f] = lo;
		fieldSelAnchor[f] = lo;
		caretResetTick = SDL_GetTicks();
		return true;
	};

	auto insertTextIntoField = [&](int f, const char *src) {
		if (src == nullptr)
			return;
		char *buf = getFieldBuf(f);
		const std::size_t maxLen = getFieldMaxLen(f);
		std::string clean;
		for (const char *p = src; *p != '\0'; ++p) {
			const unsigned char ch = static_cast<unsigned char>(*p);
			if (ch < 0x20U || ch == 0x7FU)
				continue;
			clean.push_back(static_cast<char>(ch));
		}
		if (clean.empty())
			return;

		deleteFieldSelection(f);
		clampFieldCursor(f);
		std::string s(buf);
		const std::size_t pos = std::min(fieldCaret[f], s.size());
		const std::size_t remaining = (s.size() < maxLen) ? (maxLen - s.size()) : 0;
		if (remaining > 0) {
			if (clean.size() > remaining)
				clean.resize(remaining);
			s.insert(pos, clean);
			std::memcpy(buf, s.c_str(), s.size() + 1);
			fieldCaret[f] = pos + clean.size();
			fieldSelAnchor[f] = fieldCaret[f];
		}
		caretResetTick = SDL_GetTicks();
	};

	auto hitTestFieldIndex = [&](int f, int mx) -> std::size_t {
		const std::string display = getFieldDisplay(f);
		if (display.empty())
			return 0;
		const int textOriginX = getFieldBox(f).x + 8;
		const int relX = mx - textOriginX;
		if (relX <= 0)
			return 0;

		int prevW = 0;
		for (std::size_t i = 1; i <= display.size(); ++i) {
			const int curW = GetLineWidth(string_view(display.data(), i), GameFont24, 1);
			const int mid = (prevW + curW) / 2;
			if (relX < mid)
				return i - 1;
			prevW = curW;
		}
		return display.size();
	};

	auto renderCredentialBox = [&](const Surface &out, int f, const SDL_Rect &boxRect) {
		const bool isActive = (activeField == f);
		clampFieldCursor(f);
		FillSurfaceRect(out, boxRect, colBgBox);
		DrawSurfaceBorder(out, boxRect, isActive ? colBorderActive : colBorderIdle);

		const std::string display = getFieldDisplay(f);
		const Rectangle textRect = MakeRectangle(boxRect).inset({ 8, 1 });
		const int textOriginX = textRect.position.x;
		const int boxInnerRight = boxRect.x + boxRect.w - 4;
		const auto [selLo, selHi] = getFieldSelRange(f);
		const bool hasSel = isActive && !dropdownOpen && (selLo < selHi);

		if (hasSel) {
			const int selStartPx = (selLo > 0) ? GetLineWidth(string_view(display.data(), selLo), GameFont24, 1) : 0;
			const int selEndPx = GetLineWidth(string_view(display.data(), selHi), GameFont24, 1);
			const int rx0 = std::max<int>(boxRect.x + 2, textOriginX + selStartPx - 1);
			const int rx1 = std::min<int>(boxInnerRight, textOriginX + selEndPx + 2);
			if (rx1 > rx0) {
				SDL_Rect selRect {
					static_cast<Sint16>(rx0),
					static_cast<Sint16>(boxRect.y + 3),
					static_cast<Uint16>(rx1 - rx0),
					static_cast<Uint16>(std::max(1, boxRect.h - 6))
				};
				FillSurfaceRect(out, selRect, colSelHighlight);
			}
		}

		if (!display.empty()) {
			DrawString(out, display, textRect, UiFlags::FontSize24 | UiFlags::ColorUiGold | UiFlags::VerticalCenter);
		}

		if (isActive && !dropdownOpen && !hasSel) {
			const bool showCaret = (((SDL_GetTicks() - caretResetTick) / 530U) % 2U) == 0U;
			if (showCaret) {
				const int caretPx = (fieldCaret[f] > 0)
				    ? GetLineWidth(string_view(display.data(), fieldCaret[f]), GameFont24, 1)
				    : 0;
				const int cx = std::min<int>(boxInnerRight - 2, textOriginX + caretPx);
				SDL_Rect caretRect {
					static_cast<Sint16>(cx),
					static_cast<Sint16>(boxRect.y + 4),
					2,
					static_cast<Uint16>(std::max(1, boxRect.h - 8))
				};
				FillSurfaceRect(out, caretRect, colCaret);
			}
		}
	};

	auto getDropdownRect = [&]() -> SDL_Rect {
		const int rows = std::max<int>(1, static_cast<int>(savedAccounts.size()));
		const int h = rows * kDropdownRowHeight + kDropdownPadY * 2;
		return SDL_Rect { (Sint16)(uiPosition.x + 305), (Sint16)(uiPosition.y + 260), 285, (Uint16)h };
	};

	auto selectSavedAccount = [&](std::size_t idx) {
		if (idx >= savedAccounts.size())
			return;
		CopyUtf8(userBuf, savedAccounts[idx].accountName, userMaxLen + 1);
		CopyUtf8(passBuf, savedAccounts[idx].password, passMaxLen + 1);
		fieldCaret[0] = std::strlen(userBuf);
		fieldSelAnchor[0] = fieldCaret[0];
		fieldCaret[1] = std::strlen(passBuf);
		fieldSelAnchor[1] = fieldCaret[1];
		draggingFieldSel = false;
		dropdownOpen = false;
		caretResetTick = SDL_GetTicks();
		effects_play_sound(IS_TITLSLCT);
	};

	// Keep gUiList null (100% safe against dangling gUiList dereferences)
	UiInitList(nullptr, nullptr, nullptr, emptyUiList);
#ifndef __SWITCH__
	SDL_StartTextInput();
#endif

	while (!done) {
		UiClearScreen();
		UiRenderItems(baseDlg);

		const Surface out(DiabloUiSurface());

		// Account Name label & input box
		DrawString(out, _("Account Name"), MakeRectangle(rectUserLabel), UiFlags::FontSize12 | UiFlags::ColorUiSilver);
		renderCredentialBox(out, 0, rectUserBox);

		// Saved Accounts dropdown toggle button (Login mode)
		if (!isRegister) {
			const bool hovered = PointInSdlRect(MousePosition.x, MousePosition.y, rectDropdownBtn);
			FillSurfaceRect(out, rectDropdownBtn, (dropdownOpen || hovered) ? colBgHover : colBgBox);
			DrawSurfaceBorder(out, rectDropdownBtn, (dropdownOpen || hovered) ? colBorderActive : colBorderIdle);
			const UiFlags arrowColor = savedAccounts.empty() ? UiFlags::ColorUiSilverDark : UiFlags::ColorUiGold;
			DrawString(out, dropdownOpen ? "^" : "v", MakeRectangle(rectDropdownBtn), UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize24 | arrowColor);
		}

		// Password label & input box
		DrawString(out, _("Password"), MakeRectangle(rectPassLabel), UiFlags::FontSize12 | UiFlags::ColorUiSilver);
		renderCredentialBox(out, 1, rectPassBox);

		// Show/Hide Password button
		{
			const bool hovered = !dropdownOpen && PointInSdlRect(MousePosition.x, MousePosition.y, rectShowPassBtn);
			const bool kbFocused = !dropdownOpen && (focusControl == 2);
			FillSurfaceRect(out, rectShowPassBtn, (hovered || kbFocused) ? colBgHover : colBgPanel);
			DrawSurfaceBorder(out, rectShowPassBtn, (hovered || kbFocused) ? colBorderActive : colBorderIdle);
			if (kbFocused) {
				SDL_Rect inner = { (Sint16)(rectShowPassBtn.x + 1), (Sint16)(rectShowPassBtn.y + 1), (Uint16)(rectShowPassBtn.w - 2), (Uint16)(rectShowPassBtn.h - 2) };
				DrawSurfaceBorder(out, inner, colCaret);
			}
			DrawString(
			    out,
			    maskPassword ? _("Show Password") : _("Hide Password"),
			    MakeRectangle(rectShowPassBtn),
			    UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize12 | ((hovered || kbFocused) ? UiFlags::ColorUiGold : UiFlags::ColorUiSilver));
		}

		// OK & CANCEL buttons
		{
			const bool okHovered = !dropdownOpen && PointInSdlRect(MousePosition.x, MousePosition.y, rectOkBtn);
			const bool cancelHovered = !dropdownOpen && PointInSdlRect(MousePosition.x, MousePosition.y, rectCancelBtn);
			const bool okFocused = !dropdownOpen && (focusControl == 3);
			const bool cancelFocused = !dropdownOpen && (focusControl == 4);
			const bool canSubmit = (userBuf[0] != '\0' && passBuf[0] != '\0');
			if (okFocused) {
				DrawSurfaceBorder(out, rectOkBtn, colBorderActive);
				SDL_Rect inner = { (Sint16)(rectOkBtn.x + 1), (Sint16)(rectOkBtn.y + 1), (Uint16)(rectOkBtn.w - 2), (Uint16)(rectOkBtn.h - 2) };
				DrawSurfaceBorder(out, inner, colCaret);
			}
			if (cancelFocused) {
				DrawSurfaceBorder(out, rectCancelBtn, colBorderActive);
				SDL_Rect inner = { (Sint16)(rectCancelBtn.x + 1), (Sint16)(rectCancelBtn.y + 1), (Uint16)(rectCancelBtn.w - 2), (Uint16)(rectCancelBtn.h - 2) };
				DrawSurfaceBorder(out, inner, colCaret);
			}
			DrawString(
			    out,
			    _("OK"),
			    MakeRectangle(rectOkBtn),
			    UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize30 | (canSubmit ? ((okHovered || okFocused) ? UiFlags::ColorUiGold : UiFlags::ColorUiGoldDark) : UiFlags::ColorUiSilverDark));
			DrawString(
			    out,
			    _("CANCEL"),
			    MakeRectangle(rectCancelBtn),
			    UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize30 | ((cancelHovered || cancelFocused) ? UiFlags::ColorUiGold : UiFlags::ColorUiGoldDark));
		}

		// Open Saved Accounts dropdown list (rendered last before mouse cursor)
		if (dropdownOpen && !isRegister) {
			const SDL_Rect ddRect = getDropdownRect();
			FillSurfaceRect(out, ddRect, colBgPanel);
			DrawSurfaceBorder(out, ddRect, colBorderActive);
			SDL_Rect innerRect = { (Sint16)(ddRect.x + 1), (Sint16)(ddRect.y + 1), (Uint16)(ddRect.w - 2), (Uint16)(ddRect.h - 2) };
			DrawSurfaceBorder(out, innerRect, colInnerLine);

			if (savedAccounts.empty()) {
				SDL_Rect emptyRow = { (Sint16)(ddRect.x + 6), (Sint16)(ddRect.y + kDropdownPadY), (Uint16)(ddRect.w - 12), kDropdownRowHeight };
				DrawString(out, _("No saved accounts"), MakeRectangle(emptyRow), UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize12 | UiFlags::ColorUiSilverDark);
			} else {
				for (std::size_t i = 0; i < savedAccounts.size(); ++i) {
					const int rowY = ddRect.y + kDropdownPadY + static_cast<int>(i) * kDropdownRowHeight;
					SDL_Rect rowRect = { (Sint16)(ddRect.x + 2), (Sint16)rowY, (Uint16)(ddRect.w - 4), kDropdownRowHeight };
					SDL_Rect delRect = { (Sint16)(ddRect.x + ddRect.w - kDeleteBtnWidth - 2), (Sint16)rowY, kDeleteBtnWidth, kDropdownRowHeight };
					SDL_Rect nameRect = { (Sint16)(ddRect.x + 8), (Sint16)rowY, (Uint16)(ddRect.w - kDeleteBtnWidth - 12), kDropdownRowHeight };

					const bool rowHovered = PointInSdlRect(MousePosition.x, MousePosition.y, rowRect);
					const bool delHovered = PointInSdlRect(MousePosition.x, MousePosition.y, delRect);
					if (rowHovered) {
						dropdownSelected = static_cast<int>(i);
					}
					if (rowHovered || static_cast<int>(i) == dropdownSelected) {
						FillSurfaceRect(out, rowRect, colBgHover);
					}

					DrawString(
					    out,
					    savedAccounts[i].accountName,
					    MakeRectangle(nameRect),
					    UiFlags::VerticalCenter | UiFlags::FontSize12 | ((rowHovered || static_cast<int>(i) == dropdownSelected) ? UiFlags::ColorUiGold : UiFlags::ColorUiSilver));
					if (delHovered) {
						FillSurfaceRect(out, delRect, colDangerHover);
					}
					DrawString(
					    out,
					    "x",
					    MakeRectangle(delRect),
					    UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize12 | (delHovered ? UiFlags::ColorUiGold : UiFlags::ColorUiSilverDark));
				}
			}
		}

		UiPollAndRender([&](SDL_Event &event) -> bool {
			auto pasteIntoActiveField = [&]() {
				char *clip = SDL_GetClipboardText();
				if (clip != nullptr) {
					insertTextIntoField(activeField, clip);
					SDL_free(clip);
				}
			};

			if (event.type == SDL_TEXTINPUT) {
				if (dropdownOpen || activeField < 0 || activeField > 1)
					return true;
				insertTextIntoField(activeField, event.text.text);
				return true;
			}

			if (event.type == SDL_KEYDOWN) {
				const SDL_Keycode sym = event.key.keysym.sym;
				const Uint16 mod = event.key.keysym.mod;
				const bool ctrlHeld = (mod & (KMOD_CTRL | KMOD_GUI)) != 0;
				const bool shiftHeld = (mod & KMOD_SHIFT) != 0;

				auto activateFocusedButton = [&]() {
					if (focusControl == 2) {
						maskPassword = !maskPassword;
						effects_play_sound(IS_TITLEMOV);
					} else if (focusControl == 3) {
						if (userBuf[0] != '\0' && passBuf[0] != '\0') {
							accepted = true;
							done = true;
							effects_play_sound(IS_TITLSLCT);
						} else {
							focusControl = (userBuf[0] == '\0') ? 0 : 1;
							activeField = focusControl;
							setFieldCaret(activeField, std::strlen(getFieldBuf(activeField)), false);
							effects_play_sound(IS_TITLEMOV);
						}
					} else if (focusControl == 4) {
						accepted = false;
						done = true;
						effects_play_sound(IS_TITLEMOV);
					}
				};

				if (sym == SDLK_ESCAPE) {
					if (dropdownOpen) {
						dropdownOpen = false;
						effects_play_sound(IS_TITLEMOV);
					} else {
						accepted = false;
						done = true;
						effects_play_sound(IS_TITLEMOV);
					}
					return true;
				}

				if (sym == SDLK_F2) {
					maskPassword = !maskPassword;
					effects_play_sound(IS_TITLEMOV);
					return true;
				}

				if (sym == SDLK_TAB) {
					dropdownOpen = false;
					draggingFieldSel = false;
					focusControl = shiftHeld ? ((focusControl + 4) % 5) : ((focusControl + 1) % 5);
					activeField = (focusControl <= 1) ? focusControl : -1;
					if (activeField >= 0) {
						setFieldCaret(activeField, std::strlen(getFieldBuf(activeField)), false);
					}
					effects_play_sound(IS_TITLEMOV);
					return true;
				}

				if (dropdownOpen && !savedAccounts.empty()) {
					if (sym == SDLK_UP) {
						dropdownSelected = (dropdownSelected + static_cast<int>(savedAccounts.size()) - 1) % static_cast<int>(savedAccounts.size());
						effects_play_sound(IS_TITLEMOV);
						return true;
					}
					if (sym == SDLK_DOWN) {
						dropdownSelected = (dropdownSelected + 1) % static_cast<int>(savedAccounts.size());
						effects_play_sound(IS_TITLEMOV);
						return true;
					}
					if (sym == SDLK_RETURN || sym == SDLK_KP_ENTER) {
						selectSavedAccount(static_cast<std::size_t>(dropdownSelected));
						return true;
					}
					return true;
				}

				if (sym == SDLK_SPACE && activeField < 0) {
					activateFocusedButton();
					return true;
				}

				if (sym == SDLK_RETURN || sym == SDLK_KP_ENTER) {
					if (activeField < 0) {
						activateFocusedButton();
						return true;
					}
					if (activeField == 0 && passBuf[0] == '\0') {
						activeField = 1;
						focusControl = 1;
						setFieldCaret(1, std::strlen(passBuf), false);
						effects_play_sound(IS_TITLEMOV);
					} else if (userBuf[0] != '\0' && passBuf[0] != '\0') {
						accepted = true;
						done = true;
						effects_play_sound(IS_TITLSLCT);
					}
					return true;
				}

				if (activeField < 0 || activeField > 1) {
					return false;
				}

				if (sym == SDLK_a && ctrlHeld) {
					selectAllField(activeField);
					return true;
				}

				if ((sym == SDLK_v && ctrlHeld) || (sym == SDLK_INSERT && shiftHeld)) {
					pasteIntoActiveField();
					return true;
				}

				// Allow copying and cutting on BOTH Login and Password fields (copies underlying text while preserving screen masking)
				if ((sym == SDLK_c && ctrlHeld) || (sym == SDLK_INSERT && ctrlHeld)) {
					const char *buf = getFieldBuf(activeField);
					const std::size_t len = std::strlen(buf);
					if (len > 0) {
						const auto [lo, hi] = getFieldSelRange(activeField);
						if (lo < hi) {
							const std::string slice(buf + lo, hi - lo);
							SDL_SetClipboardText(slice.c_str());
						} else {
							SDL_SetClipboardText(buf);
						}
					}
					return true;
				}

				if (sym == SDLK_x && ctrlHeld) {
					char *buf = getFieldBuf(activeField);
					const std::size_t len = std::strlen(buf);
					if (len > 0) {
						const auto [lo, hi] = getFieldSelRange(activeField);
						if (lo < hi) {
							const std::string slice(buf + lo, hi - lo);
							SDL_SetClipboardText(slice.c_str());
							deleteFieldSelection(activeField);
						} else {
							SDL_SetClipboardText(buf);
							buf[0] = '\0';
							setFieldCaret(activeField, 0, false);
						}
					}
					return true;
				}

				if (sym == SDLK_LEFT || sym == SDLK_RIGHT || sym == SDLK_HOME || sym == SDLK_END) {
					clampFieldCursor(activeField);
					const std::size_t len = std::strlen(getFieldBuf(activeField));
					const auto [lo, hi] = getFieldSelRange(activeField);
					const std::size_t cur = fieldCaret[activeField];
					if (sym == SDLK_HOME) {
						setFieldCaret(activeField, 0, shiftHeld);
					} else if (sym == SDLK_END) {
						setFieldCaret(activeField, len, shiftHeld);
					} else if (sym == SDLK_LEFT) {
						if (!shiftHeld && lo < hi) {
							setFieldCaret(activeField, lo, false);
						} else {
							setFieldCaret(activeField, (cur > 0) ? (cur - 1) : 0, shiftHeld);
						}
					} else if (sym == SDLK_RIGHT) {
						if (!shiftHeld && lo < hi) {
							setFieldCaret(activeField, hi, false);
						} else {
							setFieldCaret(activeField, (cur < len) ? (cur + 1) : len, shiftHeld);
						}
					}
					return true;
				}

				if (sym == SDLK_BACKSPACE || sym == SDLK_DELETE) {
					if (!deleteFieldSelection(activeField)) {
						clampFieldCursor(activeField);
						char *buf = getFieldBuf(activeField);
						const std::size_t len = std::strlen(buf);
						const std::size_t cur = fieldCaret[activeField];
						if (sym == SDLK_BACKSPACE && cur > 0) {
							std::memmove(buf + cur - 1, buf + cur, len - cur + 1);
							setFieldCaret(activeField, cur - 1, false);
						} else if (sym == SDLK_DELETE && cur < len) {
							std::memmove(buf + cur, buf + cur + 1, len - cur);
							setFieldCaret(activeField, cur, false);
						}
					}
					return true;
				}
				return false;
			}

			if (event.type == SDL_MOUSEMOTION && draggingFieldSel && activeField >= 0 && activeField <= 1) {
				const std::size_t idx = hitTestFieldIndex(activeField, event.motion.x);
				setFieldCaret(activeField, idx, true);
				return true;
			}

			if (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT) {
				const int mx = event.button.x;
				const int my = event.button.y;

				if (!isRegister && PointInSdlRect(mx, my, rectDropdownBtn)) {
					draggingFieldSel = false;
					dropdownOpen = !dropdownOpen;
					dropdownSelected = 0;
					effects_play_sound(IS_TITLEMOV);
					return true;
				}

				if (dropdownOpen && !isRegister) {
					const SDL_Rect ddRect = getDropdownRect();
					if (PointInSdlRect(mx, my, ddRect)) {
						if (!savedAccounts.empty()) {
							const int relY = my - (ddRect.y + kDropdownPadY);
							if (relY >= 0) {
								const std::size_t rowIdx = static_cast<std::size_t>(relY / kDropdownRowHeight);
								if (rowIdx < savedAccounts.size()) {
									const int rowY = ddRect.y + kDropdownPadY + static_cast<int>(rowIdx) * kDropdownRowHeight;
									SDL_Rect delRect = { (Sint16)(ddRect.x + ddRect.w - kDeleteBtnWidth - 2), (Sint16)rowY, kDeleteBtnWidth, kDropdownRowHeight };
									if (PointInSdlRect(mx, my, delRect)) {
										DeleteSavedRealmAccount(savedAccounts, rowIdx);
										if (savedAccounts.empty())
											dropdownOpen = false;
										else if (dropdownSelected >= static_cast<int>(savedAccounts.size()))
											dropdownSelected = static_cast<int>(savedAccounts.size()) - 1;
										effects_play_sound(IS_TITLEMOV);
									} else {
										selectSavedAccount(rowIdx);
									}
								}
							}
						} else {
							dropdownOpen = false;
						}
						return true;
					}
					// Click outside closes the dropdown without triggering controls underneath
					dropdownOpen = false;
					return true;
				}

				if (PointInSdlRect(mx, my, rectUserBox) || PointInSdlRect(mx, my, rectPassBox)) {
					const int clickedField = PointInSdlRect(mx, my, rectUserBox) ? 0 : 1;
					const uint32_t nowTick = SDL_GetTicks();
					const bool isDoubleClick = (event.button.clicks >= 2)
					    || (lastFieldClickIdx == clickedField && (nowTick - lastFieldClickTick) <= 400U);
					lastFieldClickIdx = clickedField;
					lastFieldClickTick = nowTick;

					activeField = clickedField;
					focusControl = clickedField;
					if (isDoubleClick && getFieldBuf(clickedField)[0] != '\0') {
						selectAllField(clickedField);
						draggingFieldSel = false;
					} else {
						const std::size_t idx = hitTestFieldIndex(clickedField, mx);
						setFieldCaret(clickedField, idx, false);
						draggingFieldSel = true;
					}
					return true;
				}
				if (PointInSdlRect(mx, my, rectShowPassBtn)) {
					draggingFieldSel = false;
					maskPassword = !maskPassword;
					effects_play_sound(IS_TITLEMOV);
					return true;
				}
				if (PointInSdlRect(mx, my, rectOkBtn)) {
					draggingFieldSel = false;
					pressedBtn = 1;
					return true;
				}
				if (PointInSdlRect(mx, my, rectCancelBtn)) {
					draggingFieldSel = false;
					pressedBtn = 2;
					return true;
				}
				draggingFieldSel = false;
				pressedBtn = 0;
				return true;
			}

			if (event.type == SDL_MOUSEBUTTONUP && event.button.button == SDL_BUTTON_LEFT) {
				draggingFieldSel = false;
				const int mx = event.button.x;
				const int my = event.button.y;
				const int wasPressed = pressedBtn;
				pressedBtn = 0;

				if (wasPressed == 1 && PointInSdlRect(mx, my, rectOkBtn)) {
					if (userBuf[0] != '\0' && passBuf[0] != '\0') {
						accepted = true;
						done = true;
						effects_play_sound(IS_TITLSLCT);
					}
					return true;
				}
				if (wasPressed == 2 && PointInSdlRect(mx, my, rectCancelBtn)) {
					accepted = false;
					done = true;
					effects_play_sound(IS_TITLEMOV);
					return true;
				}
				return true;
			}

			if (event.type != SDL_KEYDOWN && event.type != SDL_KEYUP && event.type != SDL_TEXTINPUT
			    && event.type != SDL_MOUSEBUTTONDOWN && event.type != SDL_MOUSEBUTTONUP && event.type != SDL_MOUSEMOTION) {
				for (const MenuAction action : GetMenuActions(event)) {
					switch (action) {
					case MenuAction_SELECT:
						if (dropdownOpen && !savedAccounts.empty()) {
							selectSavedAccount(static_cast<std::size_t>(dropdownSelected));
						} else if (userBuf[0] != '\0' && passBuf[0] != '\0') {
							accepted = true;
							done = true;
							effects_play_sound(IS_TITLSLCT);
						} else if (activeField == 0 && passBuf[0] == '\0') {
							activeField = 1;
							effects_play_sound(IS_TITLEMOV);
						}
						return true;
					case MenuAction_BACK:
						if (dropdownOpen) {
							dropdownOpen = false;
							effects_play_sound(IS_TITLEMOV);
						} else {
							accepted = false;
							done = true;
							effects_play_sound(IS_TITLEMOV);
						}
						return true;
					case MenuAction_UP:
						if (dropdownOpen && !savedAccounts.empty()) {
							dropdownSelected = (dropdownSelected + static_cast<int>(savedAccounts.size()) - 1) % static_cast<int>(savedAccounts.size());
							effects_play_sound(IS_TITLEMOV);
						} else {
							focusControl = (focusControl + 4) % 5;
							activeField = (focusControl <= 1) ? focusControl : -1;
							effects_play_sound(IS_TITLEMOV);
						}
						return true;
					case MenuAction_DOWN:
						if (dropdownOpen && !savedAccounts.empty()) {
							dropdownSelected = (dropdownSelected + 1) % static_cast<int>(savedAccounts.size());
							effects_play_sound(IS_TITLEMOV);
						} else {
							focusControl = (focusControl + 1) % 5;
							activeField = (focusControl <= 1) ? focusControl : -1;
							effects_play_sound(IS_TITLEMOV);
						}
						return true;
					default:
						break;
					}
				}
			}

			return false;
		});
	}

#ifndef __SWITCH__
	SDL_StopTextInput();
#endif
	UiInitList_clear();
	ArtBackground = std::nullopt;
	SDL_Event drainEvent;
	while (PollEvent(&drainEvent) != 0) {
	}
	return accepted;
}

bool RunClosedRealmAccountDialog()
{
	std::vector<SavedRealmAccount> savedAccounts = LoadSavedRealmAccounts();
	bool savePasswordEnabled = std::any_of(savedAccounts.begin(), savedAccounts.end(), [](const SavedRealmAccount &acc) {
		return !acc.password.empty();
	});
	bool maskPassword = true;
	std::size_t selectedMenuItem = 0;

	while (true) {
		std::vector<std::unique_ptr<UiListItem>> items;
		std::vector<std::unique_ptr<UiItemBase>> dlg;
		int chosenAction = -1;
		bool menuDone = false;

		LoadBackgroundArt("ui_art\\selgame");
		UiAddBackground(&dlg);
		UiAddLogo(&dlg);

		const Point uiPosition = GetUIRectangle().position;

		char infoBuf[256];
		std::snprintf(
		    infoBuf,
		    sizeof(infoBuf),
		    "Server:\n%s:%u\n\nSaved accounts: %zu / %zu\n\nWarning: Only save passwords on a private machine you trust.",
		    sgOptions.Network.szRealmHost[0] != '\0' ? sgOptions.Network.szRealmHost : kDefaultClosedRealmHost,
		    static_cast<unsigned>(*sgOptions.Network.realmPort != 0 ? *sgOptions.Network.realmPort : 6112),
		    savedAccounts.size(),
		    kMaxSavedRealmAccounts);
		CopyUtf8(infoBuf, WordWrapString(infoBuf, DESCRIPTION_WIDTH), sizeof(infoBuf));

		SDL_Rect rectTitle = { (Sint16)(uiPosition.x + 24), (Sint16)(uiPosition.y + 161), 590, 35 };
		dlg.push_back(std::make_unique<UiArtText>(_("Closed Realm").data(), rectTitle, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

		SDL_Rect rectDescLabel = { (Sint16)(uiPosition.x + 35), (Sint16)(uiPosition.y + 211), 205, 192 };
		dlg.push_back(std::make_unique<UiArtText>(_("Realm Status:").data(), rectDescLabel, UiFlags::FontSize24 | UiFlags::ColorUiSilver));

		SDL_Rect rectDesc = { (Sint16)(uiPosition.x + 35), (Sint16)(uiPosition.y + 256), DESCRIPTION_WIDTH, 192 };
		dlg.push_back(std::make_unique<UiArtText>(infoBuf, rectDesc, UiFlags::FontSize12 | UiFlags::ColorUiSilverDark, 1, 16));

		SDL_Rect rectHeader = { (Sint16)(uiPosition.x + 300), (Sint16)(uiPosition.y + 211), 295, 33 };
		dlg.push_back(std::make_unique<UiArtText>(_("Realm Account").data(), rectHeader, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

		const char *savePassLabel = savePasswordEnabled ? _("Save Password: ON").data() : _("Save Password: OFF").data();
		const char *maskPassLabel = maskPassword ? _("Show Password").data() : _("Hide Password").data();
		items.push_back(std::make_unique<UiListItem>(_("Log In"), 0, UiFlags::ColorUiGold));
		items.push_back(std::make_unique<UiListItem>(_("Create Account"), 1, UiFlags::ColorUiGold));
		items.push_back(std::make_unique<UiListItem>(_("Change Server IP"), 2, UiFlags::ColorUiGold));
		items.push_back(std::make_unique<UiListItem>(savePassLabel, 3, UiFlags::ColorUiGold));
		items.push_back(std::make_unique<UiListItem>(maskPassLabel, 4, UiFlags::ColorUiGold));

		dlg.push_back(std::make_unique<UiList>(items, items.size(), uiPosition.x + 305, (uiPosition.y + 260), 285, 26, UiFlags::AlignCenter | UiFlags::FontSize24));

		SDL_Rect rectOk = { (Sint16)(uiPosition.x + 299), (Sint16)(uiPosition.y + 427), 140, 35 };
		dlg.push_back(std::make_unique<UiArtTextButton>(_("OK"), &UiFocusNavigationSelect, rectOk, UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize30 | UiFlags::ColorUiGold));

		SDL_Rect rectCancel = { (Sint16)(uiPosition.x + 449), (Sint16)(uiPosition.y + 427), 140, 35 };
		dlg.push_back(std::make_unique<UiArtTextButton>(_("CANCEL"), &UiFocusNavigationEsc, rectCancel, UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize30 | UiFlags::ColorUiGold));

		static int *sChosen = nullptr;
		static bool *sMenuDone = nullptr;
		sChosen = &chosenAction;
		sMenuDone = &menuDone;

		UiInitList(
		    nullptr,
		    [](int idx) {
			    *sChosen = idx;
			    *sMenuDone = true;
		    },
		    []() {
			    *sChosen = -1;
			    *sMenuDone = true;
		    },
		    dlg,
		    true,
		    nullptr,
		    nullptr,
		    selectedMenuItem);

		while (!menuDone) {
			UiClearScreen();
			UiPollAndRender();
		}
		UiInitList_clear();
		ArtBackground = std::nullopt;

		if (chosenAction < 0) {
			DrainPendingInputEvents();
			return false;
		}

		selectedMenuItem = static_cast<std::size_t>(chosenAction);

		if (chosenAction == 4) {
			maskPassword = !maskPassword;
			continue;
		}

		if (chosenAction == 3) {
			savePasswordEnabled = !savePasswordEnabled;
			continue;
		}

		if (chosenAction == 2) {
			static_assert(RealmClient::kMaxRealmHostInputLength <= sizeof(sgOptions.Network.szRealmHost) - 1, "Realm host prompt exceeds szRealmHost buffer");
			char hostBuf[RealmClient::kMaxRealmHostInputLength + 1] {};
			CopyUtf8(hostBuf, sgOptions.Network.szRealmHost[0] != '\0' ? sgOptions.Network.szRealmHost : kDefaultClosedRealmHost, sizeof(hostBuf));
			if (RunTextPromptDialog(
			        _("Closed Realm Server").data(),
			        _("Enter Server IP").data(),
			        _("Enter the IPv4 address or hostname (optional :port) of the Closed Realm server (also saved in diablo.ini under [Network] Realm Host).").data(),
			        hostBuf,
			        RealmClient::kMaxRealmHostInputLength,
			        false,
			        false,
			        nullptr,
			        true)) {
				const uint16_t currentPort = *sgOptions.Network.realmPort != 0 ? *sgOptions.Network.realmPort : 6112;
				std::string cleanHost;
				uint16_t cleanPort = currentPort;
				if (!RealmClient::ParseRealmHostPort(hostBuf, currentPort, cleanHost, cleanPort)) {
					cleanHost = kDefaultClosedRealmHost;
					cleanPort = currentPort;
				}
				CopyUtf8(sgOptions.Network.szRealmHost, cleanHost, sizeof(sgOptions.Network.szRealmHost));
				sgOptions.Network.realmPort.SetValue(cleanPort);
				GetRealmClient().SetServerEndpoint(cleanHost, cleanPort);
				SaveOptions();
			}
			continue;
		}

		const bool isRegister = (chosenAction == 1);
		char userBuf[32] {};
		char passBuf[32] {};
		ScopedBufferZero zeroPassBuf(passBuf, sizeof(passBuf));
		if (!isRegister) {
			if (!savedAccounts.empty()) {
				CopyUtf8(userBuf, savedAccounts[0].accountName, sizeof(userBuf));
				if (savePasswordEnabled)
					CopyUtf8(passBuf, savedAccounts[0].password, sizeof(passBuf));
			} else if (sgOptions.Network.szRealmUsername[0] != '\0') {
				CopyUtf8(userBuf, sgOptions.Network.szRealmUsername, sizeof(userBuf));
			}
		}

		if (!RunRealmCredentialsDialog(isRegister, userBuf, 20, passBuf, 24, maskPassword, savedAccounts)) {
			continue;
		}

		{
			const uint16_t currentPort = *sgOptions.Network.realmPort != 0 ? *sgOptions.Network.realmPort : 6112;
			std::string cleanHost;
			uint16_t cleanPort = currentPort;
			if (!RealmClient::ParseRealmHostPort(
			        sgOptions.Network.szRealmHost[0] != '\0' ? sgOptions.Network.szRealmHost : kDefaultClosedRealmHost,
			        currentPort,
			        cleanHost,
			        cleanPort)) {
				cleanHost = kDefaultClosedRealmHost;
				cleanPort = currentPort;
			}
			CopyUtf8(sgOptions.Network.szRealmHost, cleanHost, sizeof(sgOptions.Network.szRealmHost));
			sgOptions.Network.realmPort.SetValue(cleanPort);
			GetRealmClient().SetServerEndpoint(cleanHost, cleanPort);
		}

		UiInitList_clear();
		ArtBackground = std::nullopt;
		std::string errMsg;
		bool ok = false;
		bool cancelledByUser = false;
		{
			const std::string authUser(userBuf);
			std::string authPass(passBuf);
			ScopedStringZero zeroAuthPass(authPass);
			GetRealmClient().ClearCancelConnect();
			RunRealmTransitionOverlay(
			    "Opening Portal",
			    [&]() {
				    ok = isRegister
				        ? GetRealmClient().RegisterAccount(authUser, authPass, errMsg)
				        : GetRealmClient().LoginAccount(authUser, authPass, errMsg);
			    },
			    [&]() {
				    cancelledByUser = true;
				    GetRealmClient().RequestCancelConnect();
			    },
			    "Press Esc to Cancel",
			    /*fadeOutOnSuccess=*/true,
			    []() -> std::string {
				    return GetRealmClient().IsConnected() ? "Entering the Realm" : "Opening Portal";
			    });
			GetRealmClient().ClearCancelConnect();
		}

		if (ok) {
			CopyUtf8(sgOptions.Network.szRealmUsername, userBuf, sizeof(sgOptions.Network.szRealmUsername));
			SaveOptions();
			if (savePasswordEnabled) {
				UpsertSavedRealmAccount(savedAccounts, userBuf, passBuf);
			}
			SDL_Event drainEvent;
			while (PollEvent(&drainEvent) != 0) {
			}
			return true;
		}

		ClearRealmTransitionFadeOut();
		if (cancelledByUser && errMsg.empty())
			errMsg = "Connection cancelled.";
		else if (errMsg.empty())
			errMsg = "Could not reach Eternal Realm server.";
		UiSelOkDialog(_("Closed Realm").data(), errMsg.c_str(), false);
	}
}

void SelconnLoad()
{
	LoadBackgroundArt("ui_art\\selconn");

#ifndef NONET
	vecConnItems.push_back(std::make_unique<UiListItem>(_(ConnectionNames[SELCONN_REALM]), SELCONN_REALM));
#ifndef DISABLE_ZERO_TIER
	vecConnItems.push_back(std::make_unique<UiListItem>(ConnectionNames[SELCONN_ZT], SELCONN_ZT));
#endif
#ifndef DISABLE_TCP
	vecConnItems.push_back(std::make_unique<UiListItem>(_(ConnectionNames[SELCONN_TCP]), SELCONN_TCP));
#endif
#endif
	vecConnItems.push_back(std::make_unique<UiListItem>(_(ConnectionNames[SELCONN_LOOPBACK]), SELCONN_LOOPBACK));

	UiAddBackground(&vecSelConnDlg);
	UiAddLogo(&vecSelConnDlg);

	const Point uiPosition = GetUIRectangle().position;

	SDL_Rect rect1 = { (Sint16)(uiPosition.x + 24), (Sint16)(Sint16)(uiPosition.y + 161), 590, 35 };
	vecSelConnDlg.push_back(std::make_unique<UiArtText>(_("Multi Player Game").data(), rect1, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

	SDL_Rect rect2 = { (Sint16)(uiPosition.x + 35), (Sint16)(uiPosition.y + 218), DESCRIPTION_WIDTH, 21 };
	vecSelConnDlg.push_back(std::make_unique<UiArtText>(selconn_MaxPlayers, rect2, UiFlags::FontSize12 | UiFlags::ColorUiSilverDark));

	SDL_Rect rect3 = { (Sint16)(uiPosition.x + 35), (Sint16)(uiPosition.y + 256), DESCRIPTION_WIDTH, 21 };
	vecSelConnDlg.push_back(std::make_unique<UiArtText>(_("Requirements:").data(), rect3, UiFlags::FontSize12 | UiFlags::ColorUiSilverDark));

	SDL_Rect rect4 = { (Sint16)(uiPosition.x + 35), (Sint16)(uiPosition.y + 275), DESCRIPTION_WIDTH, 66 };
	vecSelConnDlg.push_back(std::make_unique<UiArtText>(selconn_Description, rect4, UiFlags::FontSize12 | UiFlags::ColorUiSilverDark, 1, 16));

	SDL_Rect rect5 = { (Sint16)(uiPosition.x + 30), (Sint16)(uiPosition.y + 356), 220, 31 };
	vecSelConnDlg.push_back(std::make_unique<UiArtText>(_("Realm Gateway").data(), rect5, UiFlags::AlignCenter | UiFlags::FontSize24 | UiFlags::ColorUiSilver, 0));

	SDL_Rect rect6 = { (Sint16)(uiPosition.x + 35), (Sint16)(uiPosition.y + 393), DESCRIPTION_WIDTH, 21 };
	vecSelConnDlg.push_back(std::make_unique<UiArtText>(selconn_Gateway, rect6, UiFlags::AlignCenter | UiFlags::FontSize12 | UiFlags::ColorUiSilverDark));

	SDL_Rect rect7 = { (Sint16)(uiPosition.x + 300), (Sint16)(uiPosition.y + 211), 295, 33 };
	vecSelConnDlg.push_back(std::make_unique<UiArtText>(_("Select Connection").data(), rect7, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

	SDL_Rect rect8 = { (Sint16)(uiPosition.x + 16), (Sint16)(uiPosition.y + 427), 250, 35 };
	vecSelConnDlg.push_back(std::make_unique<UiArtTextButton>(_("Change Gateway"), nullptr, rect8, UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize30 | UiFlags::ColorUiGold | UiFlags::ElementHidden));

	vecSelConnDlg.push_back(std::make_unique<UiList>(vecConnItems, vecConnItems.size(), uiPosition.x + 305, (uiPosition.y + 256), 285, 26, UiFlags::AlignCenter | UiFlags::FontSize12 | UiFlags::VerticalCenter | UiFlags::ColorUiGoldDark));

	SDL_Rect rect9 = { (Sint16)(uiPosition.x + 299), (Sint16)(uiPosition.y + 427), 140, 35 };
	vecSelConnDlg.push_back(std::make_unique<UiArtTextButton>(_("OK"), &UiFocusNavigationSelect, rect9, UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize30 | UiFlags::ColorUiGold));

	SDL_Rect rect10 = { (Sint16)(uiPosition.x + 454), (Sint16)(uiPosition.y + 427), 144, 35 };
	vecSelConnDlg.push_back(std::make_unique<UiArtTextButton>(_("Cancel"), &UiFocusNavigationEsc, rect10, UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize30 | UiFlags::ColorUiGold));

	UiInitList(SelconnFocus, SelconnSelect, SelconnEsc, vecSelConnDlg, true);
}

void SelconnFree()
{
	ArtBackground = std::nullopt;

	vecConnItems.clear();

	vecSelConnDlg.clear();
}

void SelconnEsc()
{
	gbIsClosedRealm = false;
	selconn_ReturnValue = false;
	selconn_EndMenu = true;
}

void SelconnFocus(int value)
{
	int players = MAX_PLRS;
	std::snprintf(selconn_Gateway, sizeof(selconn_Gateway), "%s", _("no gateway needed").data());
	switch (vecConnItems[value]->m_value) {
	case SELCONN_REALM:
		CopyUtf8(selconn_Description, _("Server-authoritative Closed Realm with online account & character vault."), sizeof(selconn_Description));
		std::snprintf(
		    selconn_Gateway,
		    sizeof(selconn_Gateway),
		    "%.120s:%u",
		    sgOptions.Network.szRealmHost[0] != '\0' ? sgOptions.Network.szRealmHost : kDefaultClosedRealmHost,
		    static_cast<unsigned>(*sgOptions.Network.realmPort != 0 ? *sgOptions.Network.realmPort : 6112));
		players = MAX_PLRS;
		break;
	case SELCONN_TCP:
		CopyUtf8(selconn_Description, _("All computers must be connected to a TCP-compatible network."), sizeof(selconn_Description));
		players = MAX_PLRS;
		break;
	case SELCONN_ZT:
		CopyUtf8(selconn_Description, _("All computers must be connected to the internet."), sizeof(selconn_Description));
		players = MAX_PLRS;
		break;
	case SELCONN_LOOPBACK:
		CopyUtf8(selconn_Description, _("Play by yourself with no network exposure."), sizeof(selconn_Description));
		players = 1;
		break;
	}

	CopyUtf8(selconn_MaxPlayers, fmt::format(fmt::runtime(_("Players Supported: {:d}")), players), sizeof(selconn_MaxPlayers));
	CopyUtf8(selconn_Description, WordWrapString(selconn_Description, DESCRIPTION_WIDTH), sizeof(selconn_Description));
}

void SelconnSelect(int value)
{
	provider = vecConnItems[value]->m_value;

	SelconnFree();
	if (provider == SELCONN_REALM) {
		while (true) {
			if (DrainPendingInputEvents()) {
				GetRealmClient().Disconnect();
				gbIsClosedRealm = false;
				SelconnLoad();
				return;
			}
			if (!RunClosedRealmAccountDialog()) {
				DrainPendingInputEvents();
				ClearRealmTransitionFadeOut();
				GetRealmClient().Disconnect();
				gbIsClosedRealm = false;
				SelconnLoad();
				return;
			}
			gbIsClosedRealm = true;
			if (SNetInitializeProvider(provider, selconn_GameData)) {
				DrainPendingInputEvents();
				selconn_EndMenu = true;
				SelconnLoad();
				return;
			}
			const bool sawQuit = DrainPendingInputEvents();
			ClearRealmTransitionFadeOut();
			GetRealmClient().Disconnect();
			if (sawQuit
			    || ResolveRealmCharSelectCancelTarget(RealmCharSelectOrigin::RealmLogin) != RealmNavTarget::RealmLogin) {
				gbIsClosedRealm = false;
				SelconnLoad();
				return;
			}
		}
	} else {
		gbIsClosedRealm = false;
	}
	selconn_EndMenu = SNetInitializeProvider(provider, selconn_GameData);
	SelconnLoad();
}

} // namespace

bool UiSelectProvider(GameData *gameData)
{
	selconn_GameData = gameData;
	if (gbIsClosedRealm) {
		provider = SELCONN_REALM;
		while (true) {
			if (DrainPendingInputEvents()) {
				ClearRealmTransitionFadeOut();
				GetRealmClient().Disconnect();
				gbIsClosedRealm = false;
				return false;
			}
			ClearRealmTransitionFadeOut();
			if (!RunClosedRealmAccountDialog()) {
				DrainPendingInputEvents();
				ClearRealmTransitionFadeOut();
				GetRealmClient().Disconnect();
				if (ResolveRealmLoginCancelTarget(/*enteredFromMainMenu=*/true) == RealmNavTarget::MainMenu) {
					gbIsClosedRealm = false;
					return false;
				}
				gbIsClosedRealm = false;
				return false;
			}

			gbIsClosedRealm = true;
			if (SNetInitializeProvider(provider, selconn_GameData)) {
				DrainPendingInputEvents();
				return true;
			}

			// UI-5: ESC / Cancel on Closed Realm Character Select steps back exactly one
			// submenu to Realm Login instead of dropping straight to Main Menu.
			const bool sawQuit = DrainPendingInputEvents();
			ClearRealmTransitionFadeOut();
			GetRealmClient().Disconnect();
			if (sawQuit
			    || ResolveRealmCharSelectCancelTarget(RealmCharSelectOrigin::RealmLogin) != RealmNavTarget::RealmLogin) {
				gbIsClosedRealm = false;
				return false;
			}
		}
	}

	SelconnLoad();

	selconn_ReturnValue = true;
	selconn_EndMenu = false;
	while (!selconn_EndMenu) {
		UiClearScreen();
		UiPollAndRender();
	}
	SelconnFree();

	return selconn_ReturnValue;
}

} // namespace devilution
