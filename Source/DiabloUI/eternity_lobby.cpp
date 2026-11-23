#include "DiabloUI/eternity_lobby.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <random>
#include <sstream>
#include <unordered_map>

#include "DiabloUI/diabloui.h"
#include "DiabloUI/settingsmenu.h"
#include "diablo.h"
#include "engine/assets.hpp"
#include "engine/clx_sprite.hpp"
#include "engine/load_pcx.hpp"
#include "engine/palette.h"
#include "engine/render/animated_gif.hpp"
#include "engine/render/clx_render.hpp"
#include "engine/render/text_render.hpp"
#include "engine/sound.h"
#include "engine/surface.hpp"
#include "hwcursor.hpp"
#include "menu.h"
#include "net/realm_client.h"
#include "options.h"
#include "utils/display.h"
#include "utils/paths.h"
#include "utils/png.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wtype-limits"
#endif
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace devilution {
namespace {

constexpr int kAtlasSize = 1024;
constexpr int kFirstChar = 32;
constexpr int kCharCount = 95; // ASCII 32..126
constexpr float kDrawerAnimSeconds = 0.20f;
constexpr int kScrollbarWidth = 10;

// Persistent Closed Realm session watermarks for /clear across game transitions
std::array<uint64_t, 4> gClearedBeforeMessageId {};
std::array<bool, 4> gChannelClearedInSession {};
uint64_t gClearedSessionAccountId = 0;

int ClampInt(int v, int lo, int hi)
{
	return std::max(lo, std::min(v, hi));
}

int ClampRound(float v, int lo, int hi)
{
	return ClampInt(static_cast<int>(std::lround(v)), lo, hi);
}

bool PointInRect(int x, int y, const SDL_Rect &r)
{
	return x >= r.x && x < (r.x + r.w) && y >= r.y && y < (r.y + r.h);
}

std::string ToLowerAscii(const std::string &s)
{
	std::string out = s;
	for (char &ch : out) {
		ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
	}
	return out;
}

std::string ToUpperAscii(const std::string &s)
{
	std::string out = s;
	for (char &ch : out) {
		ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
	}
	return out;
}

std::string TrimAscii(const std::string &s)
{
	size_t start = 0;
	while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start])) != 0)
		++start;
	size_t end = s.size();
	while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1])) != 0)
		--end;
	return s.substr(start, end - start);
}

std::string NowTimestamp()
{
	std::time_t now = std::time(nullptr);
	std::tm localTm {};
#ifdef _WIN32
	localtime_s(&localTm, &now);
#else
	localtime_r(&now, &localTm);
#endif
	char buf[8];
	std::snprintf(buf, sizeof(buf), "%02d:%02d", localTm.tm_hour, localTm.tm_min);
	return std::string(buf);
}

std::string FormatUnixTimestampHHMM(uint64_t timestampSec)
{
	if (timestampSec == 0)
		return NowTimestamp();
	std::time_t t = static_cast<std::time_t>(timestampSec);
	std::tm localTm {};
#ifdef _WIN32
	if (localtime_s(&localTm, &t) != 0)
		return NowTimestamp();
#else
	if (localtime_r(&t, &localTm) == nullptr)
		return NowTimestamp();
#endif
	char buf[8];
	std::snprintf(buf, sizeof(buf), "%02d:%02d", localTm.tm_hour, localTm.tm_min);
	return std::string(buf);
}

std::string HeroClassNameFromWire(uint8_t heroClass)
{
	switch (heroClass) {
	case 0:
		return "Warrior";
	case 1:
		return "Rogue";
	case 2:
		return "Mage";
	case 3:
		return "Monk";
	case 4:
		return "Bard";
	case 5:
		return "Slayer";
	default:
		return "Warrior";
	}
}

size_t HeroClassIndexFromName(const std::string &cls)
{
	const std::string lo = ToLowerAscii(TrimAscii(cls));
	if (lo == "rogue")
		return 1;
	if (lo == "mage" || lo == "sorcerer" || lo == "sorceror")
		return 2;
	if (lo == "monk")
		return 3;
	if (lo == "bard")
		return 4;
	if (lo == "slayer" || lo == "barbarian" || lo == "vanguard")
		return 5;
	return 0; // Warrior
}

std::string ChannelNameFromId(uint8_t channelId)
{
	switch (static_cast<realm::RealmChatChannel>(channelId)) {
	case realm::RealmChatChannel::Trade:
		return "Trade";
	case realm::RealmChatChannel::LFG:
		return "LFG";
	case realm::RealmChatChannel::Torment:
		return "Torment";
	case realm::RealmChatChannel::General:
	default:
		return "General";
	}
}

int ChannelIdFromName(const std::string &rawName)
{
	std::string clean = TrimAscii(rawName);
	if (!clean.empty() && clean[0] == '#')
		clean.erase(0, 1);
	const std::string lo = ToLowerAscii(TrimAscii(clean));
	if (lo == "general" || lo == "0")
		return static_cast<int>(realm::RealmChatChannel::General);
	if (lo == "trade" || lo == "1")
		return static_cast<int>(realm::RealmChatChannel::Trade);
	if (lo == "lfg" || lo == "2")
		return static_cast<int>(realm::RealmChatChannel::LFG);
	if (lo == "torment" || lo == "3")
		return static_cast<int>(realm::RealmChatChannel::Torment);
	return -1;
}

const char *RoleBadgeLabel(uint8_t roleBadge)
{
	switch (roleBadge) {
	case 1:
		return "[MOD]";
	case 2:
		return "[GM]";
	case 3:
		return "[ADMIN]";
	default:
		return "";
	}
}

SDL_Color RoleBadgeColor(uint8_t roleBadge)
{
	switch (roleBadge) {
	case 1:
		return LobbyPalette::PingGood;
	case 2:
		return LobbyPalette::TextGold;
	case 3:
		return LobbyPalette::ChatError;
	default:
		return LobbyPalette::TextMuted;
	}
}

constexpr std::array<const char *, 16> DefaultLobbyGameAdjectives = {
	"Abyssal", "Baleful", "Crimson", "Dark",
	"Demonic", "Dire", "Eldritch", "Endless",
	"Eternal", "Fell", "Grim", "Hellish",
	"Infernal", "Primeval", "Unending", "Unholy",
};

constexpr std::array<const char *, 16> DefaultLobbyGameNouns = {
	"Agony", "Blight", "Carnage", "Chaos",
	"Despair", "Destruction", "Doom", "Dread",
	"Fury", "Madness", "Malice", "Oblivion",
	"Ruin", "Terror", "Torment", "Wrath",
};

std::string GenerateRandomLobbyGameName(const std::vector<LobbyGame> &existingGames)
{
	static std::mt19937 rng(std::random_device {}() ^ static_cast<uint32_t>(SDL_GetPerformanceCounter()));
	std::uniform_int_distribution<size_t> adjDist(0, DefaultLobbyGameAdjectives.size() - 1);
	std::uniform_int_distribution<size_t> nounDist(0, DefaultLobbyGameNouns.size() - 1);
	std::uniform_int_distribution<int> numDist(1, 99);

	std::string candidate;
	for (int attempt = 0; attempt < 16; ++attempt) {
		candidate = std::string(DefaultLobbyGameAdjectives[adjDist(rng)])
		    + " " + DefaultLobbyGameNouns[nounDist(rng)]
		    + " " + std::to_string(numDist(rng));
		const std::string lowerCand = ToLowerAscii(candidate);
		const bool exists = std::any_of(existingGames.begin(), existingGames.end(), [&](const LobbyGame &g) {
			return ToLowerAscii(g.name) == lowerCand;
		});
		if (!exists)
			break;
	}
	return candidate;
}

SDL_Color ClassBadgeColor(const std::string &cls)
{
	const std::string lo = ToLowerAscii(cls);
	if (lo == "warrior" || lo == "paladin")
		return LobbyPalette::ClsWarrior;
	if (lo == "mage" || lo == "sorcerer")
		return LobbyPalette::ClsMage;
	if (lo == "rogue")
		return LobbyPalette::ClsRogue;
	if (lo == "monk" || lo == "necromancer")
		return LobbyPalette::ClsMonk;
	if (lo == "slayer" || lo == "barbarian" || lo == "vanguard" || lo == "vg")
		return LobbyPalette::ClsSlayer;
	return LobbyPalette::TextPrimary;
}

std::string LookupSenderClass(const LobbyState &state, const std::string &sender, const std::string &explicitClass)
{
	if (!explicitClass.empty())
		return explicitClass;
	if (sender == state.selfPlayer.name)
		return state.selfPlayer.cls;
	const auto activeIt = state.channels.find(state.activeChannel);
	if (activeIt != state.channels.end()) {
		for (const LobbyPlayer &p : activeIt->second.players) {
			if (p.name == sender)
				return p.cls;
		}
	}
	for (const auto &kv : state.channels) {
		for (const LobbyPlayer &p : kv.second.players) {
			if (p.name == sender)
				return p.cls;
		}
	}
	return "";
}

SDL_Color DifficultyColor(const std::string &diff)
{
	if (diff == "Nightmare")
		return LobbyPalette::DiffNightmare;
	if (diff == "Hell")
		return LobbyPalette::DiffHell;
	if (diff == "Torment")
		return LobbyPalette::DiffTorment;
	return LobbyPalette::DiffNormal;
}

bool IsValidChannelName(const std::string &clean)
{
	if (clean.size() < 2 || clean.size() > 20)
		return false;
	for (char ch : clean) {
		const auto uch = static_cast<unsigned char>(ch);
		if (std::isalnum(uch) == 0 && ch != '-' && ch != '_')
			return false;
	}
	return true;
}

// ============================================================================
// SDL2 PRIMITIVE DRAWING HELPERS (ZERO GRADIENTS / ZERO EXTERNAL IMAGES)
// ============================================================================

void SetColor(SDL_Renderer *r, SDL_Color c)
{
	SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
}

void FillRect(SDL_Renderer *r, const SDL_Rect &rect, SDL_Color c)
{
	if (rect.w <= 0 || rect.h <= 0)
		return;
	SetColor(r, c);
	SDL_RenderFillRect(r, &rect);
}

void DrawRectBorder(SDL_Renderer *r, const SDL_Rect &rect, SDL_Color c, int thickness = 1)
{
	if (rect.w <= 0 || rect.h <= 0 || thickness <= 0)
		return;
	SetColor(r, c);
	for (int i = 0; i < thickness; ++i) {
		SDL_Rect b { rect.x + i, rect.y + i, rect.w - i * 2, rect.h - i * 2 };
		if (b.w <= 0 || b.h <= 0)
			break;
		SDL_RenderDrawRect(r, &b);
	}
}

void DrawBevel(SDL_Renderer *r, const SDL_Rect &rect, SDL_Color topLeft, SDL_Color bottomRight, int thickness = 2)
{
	if (rect.w <= 0 || rect.h <= 0)
		return;
	for (int i = 0; i < thickness; ++i) {
		const int x1 = rect.x + i;
		const int y1 = rect.y + i;
		const int x2 = rect.x + rect.w - 1 - i;
		const int y2 = rect.y + rect.h - 1 - i;
		if (x1 >= x2 || y1 >= y2)
			break;
		SetColor(r, topLeft);
		SDL_RenderDrawLine(r, x1, y1, x2, y1);
		SDL_RenderDrawLine(r, x1, y1, x1, y2);
		SetColor(r, bottomRight);
		SDL_RenderDrawLine(r, x2, y1, x2, y2);
		SDL_RenderDrawLine(r, x1, y2, x2, y2);
	}
}

void DrawBevelOut(SDL_Renderer *r, const SDL_Rect &rect)
{
	DrawBevel(r, rect, LobbyPalette::BorderBevelHi, LobbyPalette::BorderBevelLo, 2);
}

void DrawBevelIn(SDL_Renderer *r, const SDL_Rect &rect)
{
	DrawBevel(r, rect, LobbyPalette::BorderBevelLo, LobbyPalette::BorderBevelHi, 2);
}

void DrawPingMeter(SDL_Renderer *r, int rightX, int bottomY, int pingMs)
{
	SDL_Color onColor = LobbyPalette::PingGood;
	int litBars = 3;
	if (pingMs >= 150) {
		onColor = LobbyPalette::PingBad;
		litBars = 1;
	} else if (pingMs >= 80) {
		onColor = LobbyPalette::PingMed;
		litBars = 2;
	}

	constexpr int barW = 3;
	constexpr int gap = 2;
	constexpr int totalW = barW * 3 + gap * 2;
	const int startX = rightX - totalW;
	const int heights[3] = { 4, 8, 12 };
	for (int i = 0; i < 3; ++i) {
		SDL_Rect bar { startX + i * (barW + gap), bottomY - heights[i], barW, heights[i] };
		FillRect(r, bar, (i < litBars) ? onColor : LobbyPalette::PingOff);
	}
}

constexpr int kTormentCrownW = 11;
constexpr int kTormentCrownH = 8;

void DrawTormentCrown(SDL_Renderer *r, int x, int y)
{
	// Crisp 11x8 golden 3-point crown for Torment prestige (diabloKillLevel >= 3)
	FillRect(r, SDL_Rect { x, y + 6, 11, 2 }, LobbyPalette::BorderGold);
	FillRect(r, SDL_Rect { x + 1, y + 4, 9, 2 }, LobbyPalette::BorderGoldHi);
	// Three spire points
	FillRect(r, SDL_Rect { x, y + 2, 2, 4 }, LobbyPalette::BorderGoldHi);
	FillRect(r, SDL_Rect { x + 4, y, 3, 5 }, LobbyPalette::BorderGoldHi);
	FillRect(r, SDL_Rect { x + 9, y + 2, 2, 4 }, LobbyPalette::BorderGoldHi);
	// Crimson center jewel
	FillRect(r, SDL_Rect { x + 5, y + 5, 1, 2 }, LobbyPalette::ChatError);
}

void DrawScrollbar(SDL_Renderer *r, const SDL_Rect &trackRect, int scrollOffset, int contentHeight, int viewHeight)
{
	if (contentHeight <= viewHeight || trackRect.w <= 0 || trackRect.h <= 0)
		return;
	FillRect(r, trackRect, LobbyPalette::BgChrome);
	SetColor(r, LobbyPalette::BorderBevelLo);
	SDL_RenderDrawLine(r, trackRect.x, trackRect.y, trackRect.x, trackRect.y + trackRect.h - 1);

	const float ratio = static_cast<float>(viewHeight) / static_cast<float>(contentHeight);
	const int thumbH = std::max(24, static_cast<int>(std::lround(static_cast<float>(trackRect.h) * ratio)));
	const int maxScroll = std::max(1, contentHeight - viewHeight);
	const float frac = std::clamp(static_cast<float>(scrollOffset) / static_cast<float>(maxScroll), 0.0f, 1.0f);
	const int thumbY = trackRect.y + static_cast<int>(std::lround(frac * static_cast<float>(trackRect.h - thumbH)));

	SDL_Rect thumb { trackRect.x + 1, thumbY, trackRect.w - 2, thumbH };
	FillRect(r, thumb, LobbyPalette::BorderIron);
	DrawRectBorder(r, thumb, LobbyPalette::BorderBevelHi, 1);
}

// ============================================================================
// STB_TRUETYPE OVERSAMPLED SMOOTH GLYPH ATLAS RENDERER (2x2 PACK + LINEAR)
// ============================================================================

struct PackedFont {
	SDL_Texture *texture = nullptr;
	std::array<stbtt_packedchar, kCharCount> glyphs {};
	int pixelSize = 16;
	int ascent = 13;
	int descent = -4;
	int lineHeight = 20;
	bool isTrueBold = false;
};

class LobbyFontCache {
public:
	~LobbyFontCache()
	{
		Clear();
	}

	bool InitFromCustomPaths(
	    SDL_Renderer *sdlRenderer,
	    const std::vector<std::string> &mpqCandidates,
	    const std::vector<std::string> &diskCandidates)
	{
		Clear();
		renderer_ = sdlRenderer;
		for (const std::string &mpqPath : mpqCandidates) {
			if (LoadMpqAsset(mpqPath, fontBytes_)) {
				if (stbtt_InitFont(&fontInfo_, fontBytes_.data(), stbtt_GetFontOffsetForIndex(fontBytes_.data(), 0)) != 0) {
					loaded_ = true;
					return true;
				}
				fontBytes_.clear();
			}
		}
		for (const std::string &diskPath : diskCandidates) {
			if (LoadFile(diskPath, fontBytes_)) {
				if (stbtt_InitFont(&fontInfo_, fontBytes_.data(), stbtt_GetFontOffsetForIndex(fontBytes_.data(), 0)) != 0) {
					loaded_ = true;
					return true;
				}
				fontBytes_.clear();
			}
		}
		return false;
	}

	bool IsLoaded() const
	{
		return loaded_;
	}

	bool Init(SDL_Renderer *sdlRenderer)
	{
		Clear();
		renderer_ = sdlRenderer;

		// 1. Highest priority: custom assets/fonts/lobby.ttf from dx-eternity.mpq
		const std::vector<std::string> regularMpqCandidates = {
			"assets\\fonts\\lobby.ttf",
			"assets/fonts/lobby.ttf",
			"fonts\\lobby.ttf",
			"fonts/lobby.ttf",
		};
		std::vector<std::string> regularDiskCandidates;
		regularDiskCandidates.emplace_back("assets/fonts/lobby.ttf");
		regularDiskCandidates.emplace_back("misc/assets/fonts/lobby.ttf");
		if (!paths::BasePath().empty()) {
			regularDiskCandidates.push_back(paths::BasePath() + "assets/fonts/lobby.ttf");
			regularDiskCandidates.push_back(paths::BasePath() + "fonts/lobby.ttf");
		}
		if (!paths::AssetsPath().empty()) {
			regularDiskCandidates.push_back(paths::AssetsPath() + "fonts/lobby.ttf");
			regularDiskCandidates.push_back(paths::AssetsPath() + "assets/fonts/lobby.ttf");
		}

		bool loadedCustomRegular = false;
		for (const std::string &mpqPath : regularMpqCandidates) {
			if (LoadMpqAsset(mpqPath, fontBytes_)) {
				if (stbtt_InitFont(&fontInfo_, fontBytes_.data(), stbtt_GetFontOffsetForIndex(fontBytes_.data(), 0)) != 0) {
					loaded_ = true;
					loadedCustomRegular = true;
					break;
				}
				fontBytes_.clear();
			}
		}
		if (!loaded_) {
			for (const std::string &path : regularDiskCandidates) {
				if (LoadFile(path, fontBytes_)) {
					if (stbtt_InitFont(&fontInfo_, fontBytes_.data(), stbtt_GetFontOffsetForIndex(fontBytes_.data(), 0)) != 0) {
						loaded_ = true;
						loadedCustomRegular = true;
						break;
					}
					fontBytes_.clear();
				}
			}
		}
		if (!loaded_) {
			std::vector<std::string> sysRegularCandidates;
#ifdef _WIN32
			sysRegularCandidates.emplace_back("C:\\Windows\\Fonts\\segoeui.ttf");
			sysRegularCandidates.emplace_back("C:\\Windows\\Fonts\\tahoma.ttf");
			sysRegularCandidates.emplace_back("C:\\Windows\\Fonts\\arial.ttf");
#else
			sysRegularCandidates.emplace_back("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
			sysRegularCandidates.emplace_back("/usr/share/fonts/TTF/DejaVuSans.ttf");
#endif
			for (const std::string &path : sysRegularCandidates) {
				if (LoadFile(path, fontBytes_)) {
					if (stbtt_InitFont(&fontInfo_, fontBytes_.data(), stbtt_GetFontOffsetForIndex(fontBytes_.data(), 0)) != 0) {
						loaded_ = true;
						break;
					}
					fontBytes_.clear();
				}
			}
		}

		// 2. Bold variant: MPQ first, then disk; only fall back to OS bold if regular also used OS font
		const std::vector<std::string> boldMpqCandidates = {
			"assets\\fonts\\lobby-bold.ttf",
			"assets/fonts/lobby-bold.ttf",
			"fonts\\lobby-bold.ttf",
			"fonts/lobby-bold.ttf",
		};
		std::vector<std::string> boldDiskCandidates;
		boldDiskCandidates.emplace_back("assets/fonts/lobby-bold.ttf");
		boldDiskCandidates.emplace_back("misc/assets/fonts/lobby-bold.ttf");
		if (!paths::BasePath().empty()) {
			boldDiskCandidates.push_back(paths::BasePath() + "assets/fonts/lobby-bold.ttf");
			boldDiskCandidates.push_back(paths::BasePath() + "fonts/lobby-bold.ttf");
		}
		if (!paths::AssetsPath().empty()) {
			boldDiskCandidates.push_back(paths::AssetsPath() + "fonts/lobby-bold.ttf");
			boldDiskCandidates.push_back(paths::AssetsPath() + "assets/fonts/lobby-bold.ttf");
		}

		for (const std::string &mpqPath : boldMpqCandidates) {
			if (LoadMpqAsset(mpqPath, boldBytes_)) {
				if (stbtt_InitFont(&boldInfo_, boldBytes_.data(), stbtt_GetFontOffsetForIndex(boldBytes_.data(), 0)) != 0) {
					boldLoaded_ = true;
					break;
				}
				boldBytes_.clear();
			}
		}
		if (!boldLoaded_) {
			for (const std::string &path : boldDiskCandidates) {
				if (LoadFile(path, boldBytes_)) {
					if (stbtt_InitFont(&boldInfo_, boldBytes_.data(), stbtt_GetFontOffsetForIndex(boldBytes_.data(), 0)) != 0) {
						boldLoaded_ = true;
						break;
					}
					boldBytes_.clear();
				}
			}
		}
		if (!boldLoaded_ && !loadedCustomRegular) {
			std::vector<std::string> sysBoldCandidates;
#ifdef _WIN32
			sysBoldCandidates.emplace_back("C:\\Windows\\Fonts\\segoeuib.ttf");
			sysBoldCandidates.emplace_back("C:\\Windows\\Fonts\\tahomabd.ttf");
			sysBoldCandidates.emplace_back("C:\\Windows\\Fonts\\arialbd.ttf");
#else
			sysBoldCandidates.emplace_back("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf");
			sysBoldCandidates.emplace_back("/usr/share/fonts/TTF/DejaVuSans-Bold.ttf");
#endif
			for (const std::string &path : sysBoldCandidates) {
				if (LoadFile(path, boldBytes_)) {
					if (stbtt_InitFont(&boldInfo_, boldBytes_.data(), stbtt_GetFontOffsetForIndex(boldBytes_.data(), 0)) != 0) {
						boldLoaded_ = true;
						break;
					}
					boldBytes_.clear();
				}
			}
		}

		return loaded_;
	}

	void Clear()
	{
		for (auto &kv : cache_) {
			if (kv.second.texture != nullptr) {
				SDL_DestroyTexture(kv.second.texture);
				kv.second.texture = nullptr;
			}
		}
		cache_.clear();
		fontBytes_.clear();
		boldBytes_.clear();
		loaded_ = false;
		boldLoaded_ = false;
		renderer_ = nullptr;
	}

	void EvictIfOversized()
	{
		if (cache_.size() <= 28)
			return;
		for (auto &kv : cache_) {
			if (kv.second.texture != nullptr)
				SDL_DestroyTexture(kv.second.texture);
		}
		cache_.clear();
	}

	const PackedFont *GetFont(int pixelSize, bool bold = false)
	{
		if (!loaded_ || renderer_ == nullptr)
			return nullptr;
		const int clampedSize = ClampInt(pixelSize, 10, 56);
		const bool useTrueBold = bold && boldLoaded_;
		const int cacheKey = (clampedSize << 1) | (useTrueBold ? 1 : 0);
		auto it = cache_.find(cacheKey);
		if (it != cache_.end())
			return &it->second;

		EvictIfOversized();

		PackedFont pf;
		pf.pixelSize = clampedSize;
		pf.isTrueBold = useTrueBold;

		const unsigned char *ttfData = useTrueBold ? boldBytes_.data() : fontBytes_.data();
		const stbtt_fontinfo &info = useTrueBold ? boldInfo_ : fontInfo_;
		const int atlasDim = (clampedSize <= 18) ? 512 : kAtlasSize;

		std::vector<unsigned char> alphaBitmap(static_cast<size_t>(atlasDim) * static_cast<size_t>(atlasDim), 0);
		stbtt_pack_context pc {};
		if (stbtt_PackBegin(&pc, alphaBitmap.data(), atlasDim, atlasDim, 0, 2, nullptr) != 0) {
			// 2x2 oversampling for smooth Windows ClearType-like anti-aliased outlines
			stbtt_PackSetOversampling(&pc, 2, 2);
			stbtt_PackFontRange(&pc, ttfData, 0, static_cast<float>(clampedSize), kFirstChar, kCharCount, pf.glyphs.data());
			stbtt_PackEnd(&pc);
		}

		int rawAscent = 0;
		int rawDescent = 0;
		int rawLineGap = 0;
		stbtt_GetFontVMetrics(&info, &rawAscent, &rawDescent, &rawLineGap);
		const float scale = stbtt_ScaleForPixelHeight(&info, static_cast<float>(clampedSize));
		pf.ascent = static_cast<int>(std::ceil(static_cast<float>(rawAscent) * scale));
		pf.descent = static_cast<int>(std::floor(static_cast<float>(rawDescent) * scale));
		pf.lineHeight = std::max(clampedSize + 2, static_cast<int>(std::ceil(static_cast<float>(rawAscent - rawDescent + rawLineGap) * scale)));

		std::vector<uint32_t> rgbaPixels(static_cast<size_t>(atlasDim) * static_cast<size_t>(atlasDim));
		for (size_t i = 0; i < rgbaPixels.size(); ++i) {
			// Slight gamma lift on coverage alpha so light text on dark backgrounds reads smoothly like Windows DirectWrite
			const float aNorm = static_cast<float>(alphaBitmap[i]) / 255.0f;
			const uint32_t a = static_cast<uint32_t>(ClampRound(std::pow(aNorm, 0.85f) * 255.0f, 0, 255));
#if SDL_BYTEORDER == SDL_BIG_ENDIAN
			rgbaPixels[i] = 0xFFFFFF00u | a;
#else
			rgbaPixels[i] = (a << 24) | 0x00FFFFFFu;
#endif
		}

		pf.texture = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, atlasDim, atlasDim);
		if (pf.texture == nullptr)
			return nullptr;

		SDL_UpdateTexture(pf.texture, nullptr, rgbaPixels.data(), atlasDim * 4);
		SDL_SetTextureBlendMode(pf.texture, SDL_BLENDMODE_BLEND);
#if SDL_VERSION_ATLEAST(2, 0, 12)
		SDL_SetTextureScaleMode(pf.texture, SDL_ScaleModeLinear);
#endif

		auto [insertedIt, _] = cache_.emplace(cacheKey, pf);
		return &insertedIt->second;
	}

	int MeasureText(int pixelSize, const std::string &text, bool bold = false)
	{
		const PackedFont *pf = GetFont(pixelSize, bold);
		if (pf == nullptr)
			return static_cast<int>(text.size()) * (pixelSize / 2);

		float penX = 0.0f;
		for (unsigned char ch : text) {
			if (ch < kFirstChar || ch >= kFirstChar + kCharCount)
				ch = '?';
			penX += pf->glyphs[ch - kFirstChar].xadvance;
		}
		return static_cast<int>(std::ceil(penX));
	}

	int GetLineHeight(int pixelSize)
	{
		const PackedFont *pf = GetFont(pixelSize, false);
		return (pf != nullptr) ? pf->lineHeight : (pixelSize + 4);
	}

	int DrawText(int pixelSize, int x, int topY, const std::string &text, SDL_Color color, bool bold = false, bool dropShadow = false)
	{
		const PackedFont *pf = GetFont(pixelSize, bold);
		if (pf == nullptr || pf->texture == nullptr || text.empty())
			return 0;

		const bool fauxBold = bold && !pf->isTrueBold;

		auto blitPass = [&](float offX, float offY, SDL_Color col) -> float {
			SDL_SetTextureColorMod(pf->texture, col.r, col.g, col.b);
			SDL_SetTextureAlphaMod(pf->texture, col.a);

			float penX = static_cast<float>(x) + offX;
			float baselineY = static_cast<float>(topY + pf->ascent) + offY;
			for (unsigned char ch : text) {
				if (ch < kFirstChar || ch >= kFirstChar + kCharCount)
					ch = '?';
				const stbtt_packedchar &g = pf->glyphs[ch - kFirstChar];
				const int gw = g.x1 - g.x0;
				const int gh = g.y1 - g.y0;
				if (gw > 0 && gh > 0) {
					SDL_Rect src { g.x0, g.y0, gw, gh };
					SDL_Rect dst {
						static_cast<int>(std::lround(penX + g.xoff)),
						static_cast<int>(std::lround(baselineY + g.yoff)),
						std::max(1, static_cast<int>(std::lround(g.xoff2 - g.xoff))),
						std::max(1, static_cast<int>(std::lround(g.yoff2 - g.yoff)))
					};
					SDL_RenderCopy(renderer_, pf->texture, &src, &dst);
				}
				penX += g.xadvance;
			}
			return penX;
		};

		if (dropShadow) {
			SDL_Color shadowSoft { 0, 0, 0, 140 };
			SDL_Color shadowCore { 0, 0, 0, 225 };
			blitPass(2.0f, 2.0f, shadowSoft);
			blitPass(1.0f, 1.0f, shadowCore);
		}
		const float endX = blitPass(0.0f, 0.0f, color);
		if (fauxBold) {
			blitPass(0.6f, 0.0f, color);
		}
		return static_cast<int>(std::ceil(endX)) - x;
	}

	void DrawTextCentered(int pixelSize, const SDL_Rect &rect, const std::string &text, SDL_Color color, bool bold = false, bool dropShadow = false)
	{
		const PackedFont *pf = GetFont(pixelSize, bold);
		const int tw = MeasureText(pixelSize, text, bold);
		const int th = (pf != nullptr) ? (pf->ascent - pf->descent) : pixelSize;
		const int tx = rect.x + (rect.w - tw) / 2;
		const int ty = rect.y + (rect.h - th) / 2;
		DrawText(pixelSize, tx, ty, text, color, bold, dropShadow);
	}

	void DrawTextVertCentered(int pixelSize, int x, const SDL_Rect &rect, const std::string &text, SDL_Color color, bool bold = false, bool dropShadow = false)
	{
		const PackedFont *pf = GetFont(pixelSize, bold);
		const int th = (pf != nullptr) ? (pf->ascent - pf->descent) : pixelSize;
		const int ty = rect.y + (rect.h - th) / 2;
		DrawText(pixelSize, x, ty, text, color, bold, dropShadow);
	}

	void DrawTextRightVertCentered(int pixelSize, int rightX, const SDL_Rect &rect, const std::string &text, SDL_Color color, bool bold = false)
	{
		const int tw = MeasureText(pixelSize, text, bold);
		DrawTextVertCentered(pixelSize, rightX - tw, rect, text, color, bold);
	}

	std::string Ellipsize(int pixelSize, const std::string &text, int maxWidth, bool bold = false)
	{
		if (maxWidth <= 0)
			return "";
		if (MeasureText(pixelSize, text, bold) <= maxWidth)
			return text;
		const std::string dots = "...";
		const int dotsW = MeasureText(pixelSize, dots, bold);
		if (dotsW >= maxWidth)
			return "";
		std::string out;
		for (char ch : text) {
			std::string candidate = out + ch;
			if (MeasureText(pixelSize, candidate, bold) + dotsW > maxWidth)
				break;
			out = std::move(candidate);
		}
		return out + dots;
	}

	// Wraps text where the first line starts at firstLineOffsetX and continuation lines start at 0
	std::vector<std::string> WrapText(int pixelSize, const std::string &text, int maxWidth, int firstLineOffsetX = 0)
	{
		std::vector<std::string> lines;
		if (text.empty()) {
			lines.emplace_back("");
			return lines;
		}
		const int safeMaxW = std::max(40, maxWidth);
		int currentMaxW = std::max(40, safeMaxW - firstLineOffsetX);

		std::string currentLine;
		size_t pos = 0;
		while (pos < text.size()) {
			// Skip leading spaces on wrapped continuation lines
			if (currentLine.empty() && !lines.empty()) {
				while (pos < text.size() && text[pos] == ' ')
					++pos;
				if (pos >= text.size())
					break;
			}

			// Extract next word (including trailing space if any)
			size_t wordEnd = pos;
			while (wordEnd < text.size() && text[wordEnd] != ' ')
				++wordEnd;
			while (wordEnd < text.size() && text[wordEnd] == ' ')
				++wordEnd;
			std::string token = text.substr(pos, wordEnd - pos);

			std::string candidate = currentLine + token;
			// Measure trimmed right space so trailing space does not force unnecessary wrap
			std::string trimmedCand = candidate;
			while (!trimmedCand.empty() && trimmedCand.back() == ' ')
				trimmedCand.pop_back();

			if (MeasureText(pixelSize, trimmedCand) <= currentMaxW) {
				currentLine = std::move(candidate);
				pos = wordEnd;
			} else if (!currentLine.empty()) {
				while (!currentLine.empty() && currentLine.back() == ' ')
					currentLine.pop_back();
				lines.push_back(std::move(currentLine));
				currentLine.clear();
				currentMaxW = safeMaxW;
			} else {
				// Single word wider than currentMaxW: split by character
				std::string chunk;
				size_t i = pos;
				while (i < wordEnd) {
					std::string nextChunk = chunk + text[i];
					if (!chunk.empty() && MeasureText(pixelSize, nextChunk) > currentMaxW)
						break;
					chunk = std::move(nextChunk);
					++i;
				}
				if (chunk.empty() && pos < text.size()) {
					chunk.push_back(text[pos]);
					i = pos + 1;
				}
				lines.push_back(std::move(chunk));
				pos = i;
				currentMaxW = safeMaxW;
			}
		}

		if (!currentLine.empty()) {
			while (!currentLine.empty() && currentLine.back() == ' ')
				currentLine.pop_back();
			lines.push_back(std::move(currentLine));
		}
		if (lines.empty())
			lines.emplace_back("");
		return lines;
	}

private:
	static bool LoadMpqAsset(const std::string &assetPath, std::vector<unsigned char> &outBytes)
	{
		SDL_RWops *rw = OpenAssetAsSdlRwOps(assetPath.c_str());
		if (rw == nullptr)
			return false;
		const Sint64 size = SDL_RWsize(rw);
		if (size <= 0 || size > 32 * 1024 * 1024) {
			SDL_RWclose(rw);
			return false;
		}
		outBytes.resize(static_cast<size_t>(size));
		const size_t readCount = SDL_RWread(rw, outBytes.data(), 1, static_cast<size_t>(size));
		SDL_RWclose(rw);
		if (readCount != static_cast<size_t>(size)) {
			outBytes.clear();
			return false;
		}
		return true;
	}

	static bool LoadFile(const std::string &path, std::vector<unsigned char> &outBytes)
	{
		std::ifstream file(path, std::ios::binary | std::ios::ate);
		if (!file.is_open())
			return false;
		const std::streamsize size = file.tellg();
		if (size <= 0 || size > 32 * 1024 * 1024)
			return false;
		outBytes.resize(static_cast<size_t>(size));
		file.seekg(0, std::ios::beg);
		return static_cast<bool>(file.read(reinterpret_cast<char *>(outBytes.data()), size));
	}

	SDL_Renderer *renderer_ = nullptr;
	std::vector<unsigned char> fontBytes_;
	std::vector<unsigned char> boldBytes_;
	stbtt_fontinfo fontInfo_ {};
	stbtt_fontinfo boldInfo_ {};
	bool loaded_ = false;
	bool boldLoaded_ = false;
	std::unordered_map<int, PackedFont> cache_;
};

// ============================================================================
// AUTHENTIC DIABLO FONT (EXOCET) TEXTURE CACHE + MPQ PNG ASSET LOADER
// ============================================================================

struct DiabloTextTex {
	SDL_Texture *texture = nullptr;
	int w = 0;
	int h = 0;
	int cropMinY = 0;
};

class DiabloFontCache {
public:
	~DiabloFontCache()
	{
		Clear();
	}

	void Init(SDL_Renderer *sdlRenderer)
	{
		Clear();
		renderer_ = sdlRenderer;

		// Highest priority: TrueType Diablo Exocet font (assets/fonts/excocet.ttf) from dx-eternity.mpq or disk
		const std::vector<std::string> mpqCandidates = {
			"assets\\fonts\\excocet.ttf",
			"assets/fonts/excocet.ttf",
			"assets\\fonts\\exocet.ttf",
			"assets/fonts/exocet.ttf",
			"fonts\\excocet.ttf",
			"fonts/excocet.ttf",
			"fonts\\exocet.ttf",
			"fonts/exocet.ttf",
		};
		std::vector<std::string> diskCandidates = {
			"assets/fonts/excocet.ttf",
			"assets/fonts/exocet.ttf",
			"misc/assets/fonts/excocet.ttf",
			"misc/assets/fonts/exocet.ttf",
		};
		if (!paths::BasePath().empty()) {
			diskCandidates.push_back(paths::BasePath() + "assets/fonts/excocet.ttf");
			diskCandidates.push_back(paths::BasePath() + "assets/fonts/exocet.ttf");
			diskCandidates.push_back(paths::BasePath() + "fonts/excocet.ttf");
		}
		if (!paths::AssetsPath().empty()) {
			diskCandidates.push_back(paths::AssetsPath() + "assets/fonts/excocet.ttf");
			diskCandidates.push_back(paths::AssetsPath() + "assets/fonts/exocet.ttf");
			diskCandidates.push_back(paths::AssetsPath() + "fonts/excocet.ttf");
		}
		exocetTtf_.InitFromCustomPaths(sdlRenderer, mpqCandidates, diskCandidates);

		// Ensure orig_palette has a valid bright UI palette for PCX fallback luminance extraction
		bool paletteBright = false;
		for (int i = 192; i < 256; ++i) {
			if (orig_palette[i].r > 80 || orig_palette[i].g > 80 || orig_palette[i].b > 80) {
				paletteBright = true;
				break;
			}
		}
		if (!paletteBright) {
			UiLoadDefaultPalette();
		}
	}

	void Clear()
	{
		exocetTtf_.Clear();
		for (auto &kv : cache_) {
			if (kv.second.texture != nullptr) {
				SDL_DestroyTexture(kv.second.texture);
				kv.second.texture = nullptr;
			}
		}
		cache_.clear();
		refCapH_ = 0;
		refTopY_ = 0;
		renderer_ = nullptr;
	}

	bool DrawCentered(
	    LobbyFontCache &fallback,
	    const SDL_Rect &rect,
	    int targetHeight,
	    const std::string &text,
	    SDL_Color tint,
	    bool dropShadow = true)
	{
		if (exocetTtf_.IsLoaded()) {
			const int maxW = std::max(12, rect.w - 12);
			const int maxPx = ClampInt(std::min(ClampRound(static_cast<float>(targetHeight) * 1.22f, 14, 48), std::max(14, rect.h - 6)), 12, 48);
			int px = maxPx;
			while (px > 12 && exocetTtf_.MeasureText(px, text, false) > maxW) {
				--px;
			}
			const std::string fitted = exocetTtf_.Ellipsize(px, text, maxW, false);
			exocetTtf_.DrawTextCentered(px, rect, fitted, tint, false, dropShadow);
			return true;
		}

		EnsureRefMetrics();
		const DiabloTextTex *tex = GetOrRender(text);
		if (tex == nullptr || tex->texture == nullptr || tex->w <= 0 || tex->h <= 0) {
			fallback.DrawTextCentered(targetHeight, rect, text, tint, true, dropShadow);
			return false;
		}

		const int refH = (refCapH_ > 0) ? refCapH_ : tex->h;
		const int maxH = std::max(10, std::min(targetHeight, rect.h - 6));
		const int maxW = std::max(12, rect.w - 10);
		float scale = static_cast<float>(maxH) / static_cast<float>(refH);
		int drawW = static_cast<int>(std::lround(static_cast<float>(tex->w) * scale));
		int drawH = static_cast<int>(std::lround(static_cast<float>(tex->h) * scale));
		if (drawW > maxW) {
			scale = static_cast<float>(maxW) / static_cast<float>(tex->w);
			drawW = maxW;
			drawH = std::max(8, static_cast<int>(std::lround(static_cast<float>(tex->h) * scale)));
		}
		if (drawH > rect.h - 2) {
			scale = static_cast<float>(std::max(8, rect.h - 2)) / static_cast<float>(tex->h);
			drawH = std::max(8, rect.h - 2);
			drawW = std::max(8, static_cast<int>(std::lround(static_cast<float>(tex->w) * scale)));
		}

		const int scaledCapH = static_cast<int>(std::lround(static_cast<float>(refH) * scale));
		const int topDelta = static_cast<int>(std::lround(static_cast<float>(tex->cropMinY - refTopY_) * scale));
		const int dstY = ClampInt(rect.y + (rect.h - scaledCapH) / 2 + topDelta, rect.y + 1, rect.y + std::max(1, rect.h - drawH));
		SDL_Rect dst {
			rect.x + (rect.w - drawW) / 2,
			dstY,
			drawW,
			drawH
		};
		if (dropShadow) {
			SDL_Rect shadowDst { dst.x + 2, dst.y + 2, dst.w, dst.h };
			SDL_SetTextureColorMod(tex->texture, 0, 0, 0);
			SDL_SetTextureAlphaMod(tex->texture, 200);
			SDL_RenderCopy(renderer_, tex->texture, nullptr, &shadowDst);
		}
		SDL_SetTextureColorMod(tex->texture, tint.r, tint.g, tint.b);
		SDL_SetTextureAlphaMod(tex->texture, tint.a);
		SDL_RenderCopy(renderer_, tex->texture, nullptr, &dst);
		return true;
	}

	bool DrawVertCenteredLeft(
	    LobbyFontCache &fallback,
	    int x,
	    const SDL_Rect &rect,
	    int maxWidth,
	    int targetHeight,
	    const std::string &text,
	    SDL_Color tint,
	    bool dropShadow = true)
	{
		if (exocetTtf_.IsLoaded()) {
			const int safeMaxW = std::max(12, maxWidth);
			const int maxPx = ClampInt(std::min(ClampRound(static_cast<float>(targetHeight) * 1.20f, 14, 48), std::max(14, rect.h - 6)), 12, 48);
			int px = maxPx;
			while (px > 12 && exocetTtf_.MeasureText(px, text, false) > safeMaxW) {
				--px;
			}
			const std::string fitted = exocetTtf_.Ellipsize(px, text, safeMaxW, false);
			exocetTtf_.DrawTextVertCentered(px, x, rect, fitted, tint, false, dropShadow);
			return true;
		}

		EnsureRefMetrics();
		const DiabloTextTex *tex = GetOrRender(text);
		if (tex == nullptr || tex->texture == nullptr || tex->w <= 0 || tex->h <= 0) {
			fallback.DrawTextVertCentered(targetHeight, x, rect, fallback.Ellipsize(targetHeight, text, maxWidth), tint, true, dropShadow);
			return false;
		}

		const int refH = (refCapH_ > 0) ? refCapH_ : tex->h;
		const int maxH = std::max(10, std::min(targetHeight, rect.h - 6));
		const int safeMaxW = std::max(12, maxWidth);
		float scale = static_cast<float>(maxH) / static_cast<float>(refH);
		int drawW = static_cast<int>(std::lround(static_cast<float>(tex->w) * scale));
		int drawH = static_cast<int>(std::lround(static_cast<float>(tex->h) * scale));
		if (drawW > safeMaxW) {
			scale = static_cast<float>(safeMaxW) / static_cast<float>(tex->w);
			drawW = safeMaxW;
			drawH = std::max(8, static_cast<int>(std::lround(static_cast<float>(tex->h) * scale)));
		}
		if (drawH > rect.h - 2) {
			scale = static_cast<float>(std::max(8, rect.h - 2)) / static_cast<float>(tex->h);
			drawH = std::max(8, rect.h - 2);
			drawW = std::max(8, static_cast<int>(std::lround(static_cast<float>(tex->w) * scale)));
		}

		const int scaledCapH = static_cast<int>(std::lround(static_cast<float>(refH) * scale));
		const int topDelta = static_cast<int>(std::lround(static_cast<float>(tex->cropMinY - refTopY_) * scale));
		const int dstY = ClampInt(rect.y + (rect.h - scaledCapH) / 2 + topDelta, rect.y + 1, rect.y + std::max(1, rect.h - drawH));
		SDL_Rect dst {
			x,
			dstY,
			drawW,
			drawH
		};
		if (dropShadow) {
			SDL_Rect shadowDst { dst.x + 2, dst.y + 2, dst.w, dst.h };
			SDL_SetTextureColorMod(tex->texture, 0, 0, 0);
			SDL_SetTextureAlphaMod(tex->texture, 200);
			SDL_RenderCopy(renderer_, tex->texture, nullptr, &shadowDst);
		}
		SDL_SetTextureColorMod(tex->texture, tint.r, tint.g, tint.b);
		SDL_SetTextureAlphaMod(tex->texture, tint.a);
		SDL_RenderCopy(renderer_, tex->texture, nullptr, &dst);
		return true;
	}

private:
	void EnsureRefMetrics()
	{
		if (refCapH_ > 0 || renderer_ == nullptr)
			return;
		if (const DiabloTextTex *ref = GetOrRender("CHANNELS")) {
			if (ref->h > 0) {
				refCapH_ = ref->h;
				refTopY_ = ref->cropMinY;
			}
		}
	}

	LobbyFontCache exocetTtf_;
	int refCapH_ = 0;
	int refTopY_ = 0;
	const DiabloTextTex *GetOrRender(const std::string &text)
	{
		if (renderer_ == nullptr || text.empty())
			return nullptr;
		auto it = cache_.find(text);
		if (it != cache_.end())
			return &it->second;

		if (cache_.size() >= 96) {
			for (auto &kv : cache_) {
				if (kv.second.texture != nullptr)
					SDL_DestroyTexture(kv.second.texture);
			}
			cache_.clear();
		}

		const int rawW = GetLineWidth(text, GameFont30, 1);
		if (rawW <= 0)
			return nullptr;

		const int surfW = rawW + 16;
		const int surfH = 52;
		SDL_Surface *surfA = SDL_CreateRGBSurfaceWithFormat(0, surfW, surfH, 8, SDL_PIXELFORMAT_INDEX8);
		SDL_Surface *surfB = SDL_CreateRGBSurfaceWithFormat(0, surfW, surfH, 8, SDL_PIXELFORMAT_INDEX8);
		if (surfA == nullptr || surfB == nullptr) {
			if (surfA != nullptr)
				SDL_FreeSurface(surfA);
			if (surfB != nullptr)
				SDL_FreeSurface(surfB);
			return nullptr;
		}

		constexpr uint8_t kSentinelA = 0x00;
		constexpr uint8_t kSentinelB = 0xAB;
		SDL_FillRect(surfA, nullptr, kSentinelA);
		SDL_FillRect(surfB, nullptr, kSentinelB);

		const Rectangle drawRect(Point(6, 6), Size(surfW - 8, surfH - 8));
		DrawString(Surface(surfA), text, drawRect, UiFlags::FontSize30 | UiFlags::ColorUiSilver, 1);
		DrawString(Surface(surfB), text, drawRect, UiFlags::FontSize30 | UiFlags::ColorUiSilver, 1);

		if (SDL_MUSTLOCK(surfA))
			SDL_LockSurface(surfA);
		if (SDL_MUSTLOCK(surfB))
			SDL_LockSurface(surfB);

		const auto *pixA = static_cast<const uint8_t *>(surfA->pixels);
		const auto *pixB = static_cast<const uint8_t *>(surfB->pixels);

		int minX = surfW;
		int minY = surfH;
		int maxX = -1;
		int maxY = -1;
		int maxLuma = 1;

		for (int y = 0; y < surfH; ++y) {
			for (int x = 0; x < surfW; ++x) {
				const uint8_t a = pixA[y * surfA->pitch + x];
				const uint8_t b = pixB[y * surfB->pitch + x];
				if (a == kSentinelA && b == kSentinelB)
					continue;
				minX = std::min(minX, x);
				minY = std::min(minY, y);
				maxX = std::max(maxX, x);
				maxY = std::max(maxY, y);
				const SDL_Color &pc = orig_palette[a];
				const int luma = std::max({ static_cast<int>(pc.r), static_cast<int>(pc.g), static_cast<int>(pc.b) });
				if (luma > maxLuma)
					maxLuma = luma;
			}
		}

		DiabloTextTex result;
		if (maxX >= minX && maxY >= minY) {
			const int cropW = maxX - minX + 1;
			const int cropH = maxY - minY + 1;
			std::vector<uint32_t> rgba(static_cast<size_t>(cropW) * static_cast<size_t>(cropH), 0);

			for (int y = 0; y < cropH; ++y) {
				for (int x = 0; x < cropW; ++x) {
					const int sx = minX + x;
					const int sy = minY + y;
					const uint8_t a = pixA[sy * surfA->pitch + sx];
					const uint8_t b = pixB[sy * surfB->pitch + sx];
					if (a == kSentinelA && b == kSentinelB)
						continue;
					const SDL_Color &pc = orig_palette[a];
					const int rawLuma = std::max({ static_cast<int>(pc.r), static_cast<int>(pc.g), static_cast<int>(pc.b) });
					// Normalize brightest carved highlights to 255 while keeping dark bevel edges crisp
					const uint32_t luma = static_cast<uint32_t>(ClampInt((rawLuma * 255) / maxLuma, 0, 255));
#if SDL_BYTEORDER == SDL_BIG_ENDIAN
					rgba[static_cast<size_t>(y) * static_cast<size_t>(cropW) + static_cast<size_t>(x)] =
					    (luma << 24) | (luma << 16) | (luma << 8) | 0xFFu;
#else
					rgba[static_cast<size_t>(y) * static_cast<size_t>(cropW) + static_cast<size_t>(x)] =
					    0xFF000000u | (luma << 16) | (luma << 8) | luma;
#endif
				}
			}

			result.texture = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, cropW, cropH);
			if (result.texture != nullptr) {
				SDL_UpdateTexture(result.texture, nullptr, rgba.data(), cropW * 4);
				SDL_SetTextureBlendMode(result.texture, SDL_BLENDMODE_BLEND);
#if SDL_VERSION_ATLEAST(2, 0, 12)
				SDL_SetTextureScaleMode(result.texture, SDL_ScaleModeLinear);
#endif
				result.w = cropW;
				result.h = cropH;
				result.cropMinY = minY;
			}
		}

		if (SDL_MUSTLOCK(surfA))
			SDL_UnlockSurface(surfA);
		if (SDL_MUSTLOCK(surfB))
			SDL_UnlockSurface(surfB);
		SDL_FreeSurface(surfA);
		SDL_FreeSurface(surfB);

		auto [insertedIt, _] = cache_.emplace(text, result);
		return &insertedIt->second;
	}

	SDL_Renderer *renderer_ = nullptr;
	std::unordered_map<std::string, DiabloTextTex> cache_;
};

struct LobbyTexture {
	SDL_Texture *tex = nullptr;
	int w = 0;
	int h = 0;

	void Destroy()
	{
		if (tex != nullptr) {
			SDL_DestroyTexture(tex);
			tex = nullptr;
		}
		w = 0;
		h = 0;
	}
};

struct LobbyVisualAsset {
	AnimatedGifAsset gif;
	LobbyTexture staticTex;

	void Destroy()
	{
		gif.Clear();
		staticTex.Destroy();
	}

	bool IsLoaded() const
	{
		return (gif.IsLoaded() && gif.GetCurrentTexture() != nullptr) || staticTex.tex != nullptr;
	}

	bool IsAnimated() const
	{
		return gif.IsAnimated() && gif.GetCurrentTexture() != nullptr;
	}

	int Width() const
	{
		if (gif.IsLoaded() && gif.GetCurrentTexture() != nullptr)
			return gif.Width();
		return staticTex.w;
	}

	int Height() const
	{
		if (gif.IsLoaded() && gif.GetCurrentTexture() != nullptr)
			return gif.Height();
		return staticTex.h;
	}

	SDL_Texture *GetTexture() const
	{
		if (gif.IsLoaded()) {
			if (SDL_Texture *tex = gif.GetCurrentTexture(); tex != nullptr)
				return tex;
		}
		return staticTex.tex;
	}

	bool Update(uint32_t nowTicksMs)
	{
		return gif.Update(nowTicksMs);
	}

	uint32_t TimeUntilNextFrameMs(uint32_t nowTicksMs) const
	{
		return IsAnimated() ? gif.TimeUntilNextFrameMs(nowTicksMs) : UINT32_MAX;
	}
};

struct LobbyAssets {
	LobbyVisualAsset logo;
	LobbyVisualAsset chatBg;
	LobbyTexture heroPortrait;
	std::string loadedPortraitClass;

	~LobbyAssets()
	{
		logo.Destroy();
		chatBg.Destroy();
		heroPortrait.Destroy();
	}

	static LobbyTexture LoadPngFromMpqOrDisk(SDL_Renderer *r, const char *mpqBackslashPath, const char *slashPath)
	{
		LobbyTexture out;
		if (r == nullptr)
			return out;

		auto tryRw = [&](SDL_RWops *rw) -> bool {
			if (rw == nullptr)
				return false;
			const Sint64 sz = SDL_RWsize(rw);
			if (sz <= 0) {
				SDL_RWclose(rw);
				return false;
			}
			SDL_Surface *surf = IMG_LoadPNG_RW(rw);
			SDL_RWclose(rw);
			if (surf == nullptr)
				return false;
			out.tex = SDL_CreateTextureFromSurface(r, surf);
			out.w = surf->w;
			out.h = surf->h;
			SDL_FreeSurface(surf);
			if (out.tex != nullptr) {
				SDL_SetTextureBlendMode(out.tex, SDL_BLENDMODE_BLEND);
#if SDL_VERSION_ATLEAST(2, 0, 12)
				SDL_SetTextureScaleMode(out.tex, SDL_ScaleModeLinear);
#endif
				return true;
			}
			return false;
		};

		// Highest priority: dx-eternity.mpq via DevilutionX asset loader
		if (tryRw(OpenAssetAsSdlRwOps(mpqBackslashPath)))
			return out;
		if (tryRw(OpenAssetAsSdlRwOps(slashPath)))
			return out;

		// Fallback: loose files relative to working dir / exe dir / assets dir
		std::vector<std::string> diskCandidates;
		diskCandidates.emplace_back(slashPath);
		diskCandidates.emplace_back(std::string("misc/") + slashPath);
		if (!paths::BasePath().empty())
			diskCandidates.push_back(paths::BasePath() + slashPath);
		if (!paths::AssetsPath().empty()) {
			diskCandidates.push_back(paths::AssetsPath() + slashPath);
		}
		for (const std::string &p : diskCandidates) {
			if (tryRw(SDL_RWFromFile(p.c_str(), "rb")))
				return out;
		}
		return out;
	}

	static LobbyTexture UploadIndexedSpriteToTexture(SDL_Renderer *r, ClxSprite sprite, const SDL_Color (&pal)[256])
	{
		LobbyTexture out;
		if (r == nullptr)
			return out;
		const int w = static_cast<int>(sprite.width());
		const int h = static_cast<int>(sprite.height());
		if (w <= 0 || h <= 0)
			return out;

		OwnedSurface indexedSurf(w, h);
		std::memset(indexedSurf.begin(), 0, static_cast<size_t>(indexedSurf.pitch()) * static_cast<size_t>(h));
		ClxDraw(indexedSurf, { 0, h - 1 }, sprite);

		SDL_Surface *rgbaSurf = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_RGBA32);
		if (rgbaSurf == nullptr)
			return out;

		if (SDL_MUSTLOCK(rgbaSurf))
			SDL_LockSurface(rgbaSurf);
		for (int y = 0; y < h; ++y) {
			auto *dstRow = static_cast<uint8_t *>(rgbaSurf->pixels) + y * rgbaSurf->pitch;
			for (int x = 0; x < w; ++x) {
				const uint8_t idx = indexedSurf[{ x, y }];
				const SDL_Color &c = pal[idx];
				dstRow[x * 4 + 0] = c.r;
				dstRow[x * 4 + 1] = c.g;
				dstRow[x * 4 + 2] = c.b;
				dstRow[x * 4 + 3] = 255;
			}
		}
		if (SDL_MUSTLOCK(rgbaSurf))
			SDL_UnlockSurface(rgbaSurf);

		out.tex = SDL_CreateTextureFromSurface(r, rgbaSurf);
		out.w = w;
		out.h = h;
		SDL_FreeSurface(rgbaSurf);
		if (out.tex != nullptr) {
			SDL_SetTextureBlendMode(out.tex, SDL_BLENDMODE_BLEND);
#if SDL_VERSION_ATLEAST(2, 0, 12)
			SDL_SetTextureScaleMode(out.tex, SDL_ScaleModeLinear);
#endif
		}
		return out;
	}

	static LobbyTexture LoadHeroPortraitTexture(SDL_Renderer *r, const std::string &heroCls)
	{
		LobbyTexture out;
		if (r == nullptr)
			return out;

		const size_t classIdx = HeroClassIndexFromName(heroCls);

		// 1. Prefer high-color PNG overrides from dx-eternity.mpq (matches diabloui.cpp:LoadHeros)
		if (classIdx == 5) {
			out = LoadPngFromMpqOrDisk(r, "ui_art\\slayer.png", "ui_art/slayer.png");
			if (out.tex != nullptr)
				return out;
			out = LoadPngFromMpqOrDisk(r, "ui_art\\vanguard.png", "ui_art/vanguard.png");
			if (out.tex != nullptr)
				return out;
			out = LoadPngFromMpqOrDisk(r, "ui_art\\hero5.png", "ui_art/hero5.png");
			if (out.tex != nullptr)
				return out;
		}
		{
			char bsPath[32];
			char slPath[32];
			std::snprintf(bsPath, sizeof(bsPath), "ui_art\\hero%u.png", static_cast<unsigned>(classIdx));
			std::snprintf(slPath, sizeof(slPath), "ui_art/hero%u.png", static_cast<unsigned>(classIdx));
			out = LoadPngFromMpqOrDisk(r, bsPath, slPath);
			if (out.tex != nullptr)
				return out;
		}

		// 2. Fallback to per-class PCX overrides (vanguard / hero<N>)
		SDL_Color overridePal[256] {};
		if (classIdx == 5) {
			if (auto pcx = LoadPcx("ui_art\\vanguard", std::nullopt, overridePal, /*logError=*/false)) {
				out = UploadIndexedSpriteToTexture(r, (*pcx)[0], overridePal);
				if (out.tex != nullptr)
					return out;
			}
			if (auto pcx = LoadPcx("ui_art\\hero5", std::nullopt, overridePal, /*logError=*/false)) {
				out = UploadIndexedSpriteToTexture(r, (*pcx)[0], overridePal);
				if (out.tex != nullptr)
					return out;
			}
		}
		{
			char pcxPath[24];
			const size_t portraitIdx = (classIdx == 5) ? 1U : classIdx;
			std::snprintf(pcxPath, sizeof(pcxPath), "ui_art\\hero%u", static_cast<unsigned>(portraitIdx));
			if (auto pcx = LoadPcx(pcxPath, std::nullopt, overridePal, /*logError=*/false)) {
				out = UploadIndexedSpriteToTexture(r, (*pcx)[0], overridePal);
				if (out.tex != nullptr)
					return out;
			}
		}

		// 3. Fallback to classic ui_art\heros.pcx sprite sheet with its own native palette
		constexpr int kPortraitHeight = 76;
		SDL_Color heroPal[256] {};
		if (auto heroSheet = LoadPcxSpriteList("ui_art\\heros", -kPortraitHeight, std::nullopt, heroPal)) {
			const ClxSpriteList list { *heroSheet };
			const uint16_t numSprites = list.numSprites();
			if (numSprites > 0) {
				std::array<uint16_t, 6> order { 0, 1, 2, 2, 1, 1 };
				if (numSprites >= 6) {
					order[3] = 3; // Monk
					order[4] = 4; // Bard
					order[5] = 1; // Barbarian / Slayer fallback
				}
				const uint16_t frameIdx = std::min<uint16_t>(order[std::min<size_t>(classIdx, 5)], numSprites - 1);
				out = UploadIndexedSpriteToTexture(r, list[frameIdx], heroPal);
			}
		}
		return out;
	}

	static void LoadGifOrPng(
	    SDL_Renderer *r,
	    LobbyVisualAsset &dst,
	    const char *gifBackslashPath,
	    const char *gifSlashPath,
	    const char *pngBackslashPath,
	    const char *pngSlashPath)
	{
		dst.Destroy();
		if (r == nullptr)
			return;

		if (dst.gif.LoadFromAsset(gifBackslashPath, gifSlashPath)) {
			if (dst.gif.UploadTextures(r))
				return;
			dst.gif.Clear();
		}
		dst.staticTex = LoadPngFromMpqOrDisk(r, pngBackslashPath, pngSlashPath);
	}

	void Load(SDL_Renderer *r, const std::string &heroCls)
	{
		logo.Destroy();
		chatBg.Destroy();
		heroPortrait.Destroy();
		loadedPortraitClass = heroCls;
		InitPNG();
		LoadGifOrPng(
		    r,
		    logo,
		    "assets\\infinity-small.gif",
		    "assets/infinity-small.gif",
		    "assets\\infinity-small.png",
		    "assets/infinity-small.png");
		LoadGifOrPng(
		    r,
		    chatBg,
		    "assets\\chat-bg.gif",
		    "assets/chat-bg.gif",
		    "assets\\chat-bg.png",
		    "assets/chat-bg.png");
		heroPortrait = LoadHeroPortraitTexture(r, loadedPortraitClass);
	}

	void ReloadTextures(SDL_Renderer *r)
	{
		if (r == nullptr)
			return;
		InitPNG();
		if (logo.gif.IsLoaded()) {
			if (!logo.gif.UploadTextures(r)) {
				LoadGifOrPng(r, logo, "assets\\infinity-small.gif", "assets/infinity-small.gif", "assets\\infinity-small.png", "assets/infinity-small.png");
			}
		} else {
			logo.staticTex.Destroy();
			logo.staticTex = LoadPngFromMpqOrDisk(r, "assets\\infinity-small.png", "assets/infinity-small.png");
		}
		if (chatBg.gif.IsLoaded()) {
			if (!chatBg.gif.UploadTextures(r)) {
				LoadGifOrPng(r, chatBg, "assets\\chat-bg.gif", "assets/chat-bg.gif", "assets\\chat-bg.png", "assets/chat-bg.png");
			}
		} else {
			chatBg.staticTex.Destroy();
			chatBg.staticTex = LoadPngFromMpqOrDisk(r, "assets\\chat-bg.png", "assets/chat-bg.png");
		}
		heroPortrait.Destroy();
		heroPortrait = LoadHeroPortraitTexture(r, loadedPortraitClass);
	}

	void ResetPlayback(uint32_t nowTicksMs)
	{
		logo.gif.ResetPlayback(nowTicksMs);
		chatBg.gif.ResetPlayback(nowTicksMs);
	}

	bool HasAnimatedAssets() const
	{
		return logo.IsAnimated() || chatBg.IsAnimated();
	}

	bool UpdateAnimations(uint32_t nowTicksMs)
	{
		bool changed = false;
		if (logo.Update(nowTicksMs))
			changed = true;
		if (chatBg.Update(nowTicksMs))
			changed = true;
		return changed;
	}

	uint32_t TimeUntilNextFrameMs(uint32_t nowTicksMs) const
	{
		return std::min(logo.TimeUntilNextFrameMs(nowTicksMs), chatBg.TimeUntilNextFrameMs(nowTicksMs));
	}
};

// ============================================================================
// PER-FRAME HIT REGIONS FOR DYNAMIC CONTROLS
// ============================================================================

struct TabHit {
	std::string channel;
	SDL_Rect tabRect {};
	SDL_Rect closeRect {};
	bool hasClose = false;
};

struct SenderHit {
	std::string sender;
	SDL_Rect rect {};
};

struct RosterRowHit {
	std::string playerName;
	SDL_Rect rect {};
};

struct PresetChannelHit {
	std::string channelId;
	SDL_Rect rect {};
};

struct GameRowHit {
	std::string gameId;
	SDL_Rect rect {};
};

struct ChatMsgHit {
	std::string text;
	SDL_Rect rect {};
};

struct LobbyHitRegions {
	std::vector<TabHit> tabs;
	SDL_Rect addTabRect {};

	std::vector<SenderHit> chatSenders;
	std::vector<ChatMsgHit> chatMessages;
	int chatContentHeight = 0;
	int chatViewHeight = 0;

	std::vector<RosterRowHit> rosterRows;
	int rosterContentHeight = 0;
	int rosterViewHeight = 0;

	// Drawer dynamic rects (valid when drawerSlideProgress > 0.05)
	SDL_Rect drawerRect {};
	SDL_Rect drawerCloseRect {};

	// Channels drawer
	SDL_Rect chCustomInputRect {};
	SDL_Rect chJoinBtnRect {};
	SDL_Rect chListBoxRect {};
	std::vector<PresetChannelHit> presetItems;
	int presetContentHeight = 0;
	int presetViewHeight = 0;

	// Create drawer
	SDL_Rect cgNameInputRect {};
	SDL_Rect cgRandomBtnRect {};
	SDL_Rect cgPassInputRect {};
	std::array<SDL_Rect, 4> cgDiffBtns {};
	std::array<SDL_Rect, 3> cgPlayerBtns {};
	SDL_Rect cgCancelBtnRect {};
	SDL_Rect cgSubmitBtnRect {};

	// Join drawer
	SDL_Rect joinFilterInputRect {};
	SDL_Rect joinRefreshBtnRect {};
	SDL_Rect joinTableBoxRect {};
	SDL_Rect joinTableBodyRect {};
	std::vector<GameRowHit> gameRows;
	int joinContentHeight = 0;
	int joinViewHeight = 0;
	SDL_Rect joinPassInputRect {};
	SDL_Rect joinSubmitBtnRect {};

	// Feedback drawer
	std::array<SDL_Rect, 4> fbCatBtns {};
	SDL_Rect fbInputRect {};
	SDL_Rect fbCancelBtnRect {};
	SDL_Rect fbSubmitBtnRect {};

	void Reset()
	{
		tabs.clear();
		addTabRect = {};
		chatSenders.clear();
		chatMessages.clear();
		rosterRows.clear();
		drawerRect = {};
		drawerCloseRect = {};
		chCustomInputRect = {};
		chJoinBtnRect = {};
		chListBoxRect = {};
		presetItems.clear();
		cgNameInputRect = {};
		cgRandomBtnRect = {};
		cgPassInputRect = {};
		cgDiffBtns = {};
		cgPlayerBtns = {};
		cgCancelBtnRect = {};
		cgSubmitBtnRect = {};
		joinFilterInputRect = {};
		joinRefreshBtnRect = {};
		joinTableBoxRect = {};
		joinTableBodyRect = {};
		gameRows.clear();
		joinPassInputRect = {};
		joinSubmitBtnRect = {};
		fbCatBtns = {};
		fbInputRect = {};
		fbCancelBtnRect = {};
		fbSubmitBtnRect = {};
	}
};

// ============================================================================
// DEFAULT LOBBY STATE (GENERAL CHANNEL ONLY FOR NOW)
// ============================================================================

LobbyState CreateDefaultLobbyState(const LobbyPlayer *initialSelf, bool isClosedRealmLive)
{
	LobbyState s;
	s.isClosedRealmLive = isClosedRealmLive;
	if (initialSelf != nullptr && !initialSelf->name.empty()) {
		s.selfPlayer = *initialSelf;
		s.selfPlayer.isSelf = true;
	} else {
		s.selfPlayer = { "Kadi", 42, "Slayer", 24, true, 0, 0 };
	}

	if (isClosedRealmLive) {
		s.presetChannels = {
			{ "General", "Main realm lobby and general chat" },
			{ "Trade", "Item trading, price checks, and bartering" },
			{ "LFG", "Looking for group and party forming" },
			{ "Torment", "Endgame Torment runs and boss clears" },
		};
	} else {
		s.presetChannels = {
			{ "General", "Main realm lobby and party forming" },
		};
	}

	s.openTabs = { "General" };
	s.activeChannel = "General";
	s.createDifficulty = isClosedRealmLive ? "Normal" : "Torment";
	s.createMaxPlayers = 4;

	if (isClosedRealmLive) {
		LobbyChannel genCh;
		genCh.unread = false;
		genCh.channelId = static_cast<uint8_t>(realm::RealmChatChannel::General);
		genCh.lastMessageId = 0;
		genCh.totalOccupants = 0;
		s.channels.emplace("General", std::move(genCh));
	} else {
		s.selectedGameId = "g1";
		s.channels["General"] = LobbyChannel {
			false,
			{
			    s.selfPlayer,
			    { "Valkor", 48, "Warrior", 32, false, 0, 3 },
			    { "Sera_Ash", 45, "Mage", 41, false, 0, 0 },
			    { "Grimjaw", 39, "Slayer", 28, false, 0, 0 },
			    { "Nyxveil", 50, "Rogue", 84, false, 0, 3 },
			    { "Mordecai", 36, "Monk", 118, false, 0, 0 },
			    { "Harrow", 47, "Rogue", 29, false, 0, 0 },
			},
			{
			    { LobbyMessageType::System, "16:02", "", "Joining channel: #General (eternal.monster Closed Realm)", "", realm::CHAT_FLAG_SYSTEM, 0, 0 },
			    { LobbyMessageType::System, "16:02", "", "Type /help for available chat commands.", "", realm::CHAT_FLAG_SYSTEM, 0, 0 },
			    { LobbyMessageType::Player, "16:03", "Valkor", "LF1M Mage or Monk for Torment Sanctum clears.", "Warrior", realm::CHAT_FLAG_TORMENT_CROWN, 3, 0 },
			    { LobbyMessageType::Player, "16:04", "Sera_Ash", "On my way, repairing gear in Tristram first.", "Mage", 0, 0, 0 },
			    { LobbyMessageType::Player, "16:04", "Mordecai", "Count me in, bringing healing aura.", "Monk", 0, 0, 0 },
			    { LobbyMessageType::Player, "16:05", "Grimjaw", "Slayer ready to tank the front line.", "Slayer", 0, 0, 0 },
			    { LobbyMessageType::Player, "16:05", "Harrow", "Hosted \"Torment Vaults 04\" - password is ash.", "Rogue", 0, 0, 0 },
			    { LobbyMessageType::Whisper, "16:06", "Sera_Ash", "From [Sera_Ash]: Ready when you are!", "Mage", realm::CHAT_FLAG_WHISPER, 0, 0 },
			},
			0,
			0,
			7,
		};

		s.games = {
			{ "g1", "Torment Vaults 04", "Torment", 2, 4, 29, true, "ash" },
			{ "g2", "Hell Catacombs Walk", "Hell", 3, 4, 34, false, "" },
			{ "g3", "TradeHall 02", "Normal", 2, 4, 51, false, "" },
			{ "g4", "NM Boss Rush", "Nightmare", 1, 4, 38, false, "" },
			{ "g5", "Abyss Split 4p", "Torment", 3, 4, 118, false, "" },
			{ "g6", "Fresh Chars Lv1-12", "Normal", 2, 4, 64, false, "" },
		};
	}

	s.caretResetTick = SDL_GetTicks();
	return s;
}

// ============================================================================
// STATE MUTATIONS, LIVE REALM CHAT/ROSTER SYNC & COMMAND PARSER
// ============================================================================

void AppendMessage(
    LobbyState &state,
    const std::string &channelName,
    LobbyMessageType type,
    const std::string &text,
    const std::string &sender = "",
    const std::string &senderClass = "",
    uint8_t flags = 0,
    uint8_t senderKillLevel = 0,
    uint64_t messageId = 0)
{
	auto it = state.channels.find(channelName);
	if (it == state.channels.end())
		return;
	it->second.messages.push_back(LobbyMessage {
	    type, NowTimestamp(), sender, text, senderClass, flags, senderKillLevel, messageId });
	if (it->second.messages.size() > 300) {
		it->second.messages.erase(it->second.messages.begin());
	}
	if (channelName != state.activeChannel) {
		it->second.unread = true;
	}
}

LobbyMessage ConvertWireChatMessage(const realm::ChatMessageEntry &entry)
{
	LobbyMessage m;
	m.messageId = entry.messageId;
	m.ts = FormatUnixTimestampHHMM(entry.timestampSec);
	m.flags = entry.flags;
	m.senderKillLevel = entry.senderKillLevel;
	m.sender = entry.senderName;
	m.senderClass = HeroClassNameFromWire(entry.senderClass);
	m.text = entry.text;

	if ((entry.flags & realm::CHAT_FLAG_WELCOME) != 0) {
		m.type = LobbyMessageType::Welcome;
	} else if ((entry.flags & realm::CHAT_FLAG_ANNOUNCEMENT) != 0) {
		m.type = LobbyMessageType::Announcement;
		if (!m.text.empty() && m.text[0] != '[') {
			m.text = "[System] " + m.text;
		}
	} else if ((entry.flags & realm::CHAT_FLAG_WHISPER) != 0) {
		m.type = LobbyMessageType::Whisper;
		if (!m.sender.empty()) {
			const bool alreadyFormatted = (m.text.rfind("From ", 0) == 0)
			    || (m.text.rfind("To ", 0) == 0)
			    || (m.text.rfind("[", 0) == 0)
			    || (m.text.rfind("<", 0) == 0);
			if (!alreadyFormatted) {
				m.text = "[" + m.sender + "]: " + m.text;
			}
		}
	} else if ((entry.flags & realm::CHAT_FLAG_SYSTEM) != 0 || m.sender.empty()) {
		m.type = LobbyMessageType::System;
	} else {
		m.type = LobbyMessageType::Player;
	}
	return m;
}

bool AppendLiveFeedMessages(
    LobbyState &state,
    const std::string &channelName,
    const realm::ChatChannelFeedResponsePayload &feed,
    bool replaceHistory)
{
	auto it = state.channels.find(channelName);
	if (it == state.channels.end())
		return false;

	LobbyChannel &ch = it->second;
	bool changed = false;

	if (feed.channelUsers > 0 && ch.totalOccupants != feed.channelUsers) {
		ch.totalOccupants = feed.channelUsers;
		changed = true;
	}

	const int chIdx = ChannelIdFromName(channelName);
	const bool hasClearedWatermark = (chIdx >= 0 && chIdx < 4) && gChannelClearedInSession[static_cast<size_t>(chIdx)];
	const uint64_t clearedWatermark = hasClearedWatermark ? gClearedBeforeMessageId[static_cast<size_t>(chIdx)] : 0ULL;

	const size_t msgCount = std::min<size_t>(feed.messageCount, realm::MaxChatHistoryBatch);
	if (replaceHistory) {
		ch.messages.clear();
		ch.lastMessageId = hasClearedWatermark ? clearedWatermark : 0ULL;
		for (size_t i = 0; i < msgCount; ++i) {
			const realm::ChatMessageEntry &wire = feed.messages[i];
			if (wire.messageId > ch.lastMessageId)
				ch.lastMessageId = wire.messageId;
			if (hasClearedWatermark && (wire.messageId == 0 || wire.messageId <= clearedWatermark))
				continue;
			ch.messages.push_back(ConvertWireChatMessage(wire));
		}
		if (feed.latestMessageId > ch.lastMessageId)
			ch.lastMessageId = feed.latestMessageId;
		return true;
	}

	const uint64_t prevLastMsgId = ch.lastMessageId;
	for (size_t i = 0; i < msgCount; ++i) {
		const realm::ChatMessageEntry &wire = feed.messages[i];
		if (wire.messageId > ch.lastMessageId)
			ch.lastMessageId = wire.messageId;
		if (hasClearedWatermark && (wire.messageId == 0 || wire.messageId <= clearedWatermark))
			continue;
		if (wire.messageId != 0 && wire.messageId <= prevLastMsgId)
			continue;
		if (wire.messageId != 0) {
			const bool dup = std::any_of(ch.messages.begin(), ch.messages.end(), [&](const LobbyMessage &existing) {
				return existing.messageId == wire.messageId;
			});
			if (dup)
				continue;
		}
		ch.messages.push_back(ConvertWireChatMessage(wire));
		changed = true;
	}
	if (feed.latestMessageId > ch.lastMessageId)
		ch.lastMessageId = feed.latestMessageId;

	while (ch.messages.size() > 300) {
		ch.messages.erase(ch.messages.begin());
	}
	if (changed && channelName != state.activeChannel) {
		ch.unread = true;
	}
	return changed;
}

bool ApplyRosterPayloadToState(LobbyState &state, const realm::ChatChannelRosterNotifyPayload &roster)
{
	std::string chName = ChannelNameFromId(roster.channelId);
	if (roster.channelName[0] != '\0') {
		std::string raw = TrimAscii(roster.channelName);
		if (!raw.empty() && raw[0] == '#')
			raw.erase(0, 1);
		const int parsedId = ChannelIdFromName(raw);
		if (parsedId >= 0)
			chName = ChannelNameFromId(static_cast<uint8_t>(parsedId));
	}

	LobbyChannel &ch = state.channels[chName];
	ch.channelId = roster.channelId;
	ch.players.clear();

	const size_t count = std::min<size_t>(roster.entryCount, realm::MaxChannelRosterEntries);
	const std::string selfLower = ToLowerAscii(state.selfPlayer.name);
	ch.players.reserve(count);
	for (size_t i = 0; i < count; ++i) {
		const realm::ChatChannelRosterEntry &e = roster.entries[i];
		if (e.heroName[0] == '\0')
			continue;
		LobbyPlayer p;
		p.name = e.heroName;
		p.level = std::max(1, static_cast<int>(e.heroLevel));
		p.cls = HeroClassNameFromWire(e.heroClass);
		p.ping = 0; // Live channel roster omits fake per-player ping bars
		p.isSelf = (ToLowerAscii(p.name) == selfLower);
		p.roleBadge = e.roleBadge;
		p.diabloKillLevel = e.diabloKillLevel;
		ch.players.push_back(std::move(p));
	}
	ch.totalOccupants = std::max<uint16_t>(roster.totalOccupants, static_cast<uint16_t>(ch.players.size()));

	if (chName == state.activeChannel && !state.selectedPlayer.empty()) {
		const bool present = std::any_of(ch.players.begin(), ch.players.end(), [&](const LobbyPlayer &p) {
			return p.name == state.selectedPlayer;
		});
		if (!present)
			state.selectedPlayer.clear();
	}
	return true;
}

bool ApplyLiveRosterUpdates(LobbyState &state)
{
	if (!state.isClosedRealmLive)
		return false;
	realm::ChatChannelRosterNotifyPayload roster {};
	bool updated = false;
	while (GetRealmClient().ConsumeChatRosterUpdate(roster)) {
		if (ApplyRosterPayloadToState(state, roster))
			updated = true;
	}
	return updated;
}

bool SyncJoinLiveChannel(LobbyState &state, uint8_t targetChannelId)
{
	if (targetChannelId >= static_cast<uint8_t>(realm::RealmChatChannel::COUNT))
		targetChannelId = static_cast<uint8_t>(realm::RealmChatChannel::General);

	const std::string chName = ChannelNameFromId(targetChannelId);
	LobbyChannel &ch = state.channels[chName];
	ch.channelId = targetChannelId;
	ch.unread = false;

	if (std::find(state.openTabs.begin(), state.openTabs.end(), chName) == state.openTabs.end()) {
		state.openTabs.push_back(chName);
	}
	state.activeChannel = chName;
	state.chatPinnedToBottom = true;
	state.rosterScrollOffset = 0;
	state.selectedPlayer.clear();

	uint64_t heroCharId = GetRealmClient().GetActiveCharId();
	if (heroCharId == 0)
		heroCharId = GetRealmClient().GetSlotCharId(gSaveNumber);

	realm::ChatChannelFeedResponsePayload feed {};
	std::string err;
	if (!GetRealmClient().JoinChatChannel(heroCharId, targetChannelId, feed, err)) {
		AppendMessage(state, chName, LobbyMessageType::Error,
		    err.empty() ? ("Could not join #" + chName + ".") : err);
		return false;
	}

	AppendLiveFeedMessages(state, chName, feed, true);
	GetRealmClient().PollAsyncPackets();
	if (!ApplyLiveRosterUpdates(state)) {
		realm::ChatChannelRosterNotifyPayload cachedRoster {};
		if (GetRealmClient().GetLatestChatRoster(cachedRoster) && cachedRoster.channelId == targetChannelId) {
			ApplyRosterPayloadToState(state, cachedRoster);
		}
	}
	return true;
}

bool PollLiveActiveChannel(LobbyState &state)
{
	if (!state.isClosedRealmLive)
		return false;
	auto it = state.channels.find(state.activeChannel);
	if (it == state.channels.end())
		return false;

	GetRealmClient().PollAsyncPackets();
	bool changed = ApplyLiveRosterUpdates(state);

	realm::ChatChannelFeedResponsePayload feed {};
	std::string err;
	if (GetRealmClient().PollChatMessages(it->second.channelId, it->second.lastMessageId, feed, err)) {
		if (AppendLiveFeedMessages(state, state.activeChannel, feed, false))
			changed = true;
		if (ApplyLiveRosterUpdates(state))
			changed = true;
	}
	return changed;
}

bool PollLiveRealmStats(LobbyState &state)
{
	if (!state.isClosedRealmLive)
		return false;

	realm::RealmStatsResponsePayload stats {};
	if (!GetRealmClient().GetRealmStats(stats))
		return false;

	const bool changed = !state.hasRealmStats
	    || state.realmPlayersOnline != stats.playersOnline
	    || state.realmPlayersInGame != stats.playersInGame
	    || state.realmActiveGames != stats.activeGames;
	state.hasRealmStats = true;
	state.realmPlayersOnline = stats.playersOnline;
	state.realmPlayersInGame = stats.playersInGame;
	state.realmActiveGames = stats.activeGames;
	return changed;
}

void SwitchChannel(LobbyState &state, const std::string &channelName)
{
	if (state.isClosedRealmLive) {
		const int chId = ChannelIdFromName(channelName);
		if (chId >= 0) {
			const std::string canonical = ChannelNameFromId(static_cast<uint8_t>(chId));
			if (state.activeChannel != canonical || state.channels[canonical].messages.empty()) {
				SyncJoinLiveChannel(state, static_cast<uint8_t>(chId));
			} else {
				state.channels[canonical].unread = false;
				state.chatPinnedToBottom = true;
			}
		}
		return;
	}

	auto it = state.channels.find(channelName);
	if (it == state.channels.end())
		return;
	state.activeChannel = channelName;
	it->second.unread = false;
	state.chatPinnedToBottom = true;
	state.rosterScrollOffset = 0;

	if (!state.selectedPlayer.empty()) {
		const bool present = std::any_of(
		    it->second.players.begin(),
		    it->second.players.end(),
		    [&](const LobbyPlayer &p) { return p.name == state.selectedPlayer; });
		if (!present)
			state.selectedPlayer.clear();
	}
}

std::pair<bool, std::string> JoinOrCreateChannel(LobbyState &state, const std::string &rawName)
{
	std::string clean = TrimAscii(rawName);
	if (!clean.empty() && clean[0] == '#')
		clean.erase(0, 1);
	clean = TrimAscii(clean);

	if (state.isClosedRealmLive) {
		const int chId = ChannelIdFromName(clean);
		if (chId < 0) {
			return { false, "Realm channels: General, Trade, LFG, Torment." };
		}
		SyncJoinLiveChannel(state, static_cast<uint8_t>(chId));
		return { true, "" };
	}

	if (!IsValidChannelName(clean)) {
		return { false, "Channel name must be 2-20 alphanumeric, \"-\", or \"_\" characters." };
	}

	std::string key = clean;
	const std::string lowerClean = ToLowerAscii(clean);
	for (const auto &kv : state.channels) {
		if (ToLowerAscii(kv.first) == lowerClean) {
			key = kv.first;
			break;
		}
	}

	if (state.channels.find(key) == state.channels.end()) {
		LobbyChannel ch;
		ch.unread = false;
		ch.players.push_back(state.selfPlayer);
		ch.messages.push_back(LobbyMessage { LobbyMessageType::System, NowTimestamp(), "", "Joining custom channel: #" + key, "", realm::CHAT_FLAG_SYSTEM, 0, 0 });
		state.channels.emplace(key, std::move(ch));
	}

	if (std::find(state.openTabs.begin(), state.openTabs.end(), key) == state.openTabs.end()) {
		state.openTabs.push_back(key);
	}

	SwitchChannel(state, key);
	return { true, "" };
}

void CloseChannelTab(LobbyState &state, const std::string &channelName)
{
	if (channelName == "General")
		return;
	auto it = std::find(state.openTabs.begin(), state.openTabs.end(), channelName);
	if (it == state.openTabs.end())
		return;
	const size_t idx = static_cast<size_t>(it - state.openTabs.begin());
	state.openTabs.erase(it);
	if (state.activeChannel == channelName) {
		const size_t nextIdx = (idx > 0) ? (idx - 1) : 0;
		SwitchChannel(state, nextIdx < state.openTabs.size() ? state.openTabs[nextIdx] : std::string("General"));
	}
}

void RefreshLobbyGames(LobbyState &state, const LobbyCallbacks &callbacks)
{
	if (!callbacks.OnRefreshGames)
		return;
	std::vector<LobbyGame> liveGames;
	callbacks.OnRefreshGames(liveGames, state.joinFilterText);
	state.games = std::move(liveGames);
	if (!state.games.empty()) {
		const bool keepSel = std::any_of(state.games.begin(), state.games.end(), [&](const LobbyGame &g) {
			return g.id == state.selectedGameId;
		});
		if (!keepSel)
			state.selectedGameId = state.games.front().id;
	} else {
		state.selectedGameId.clear();
	}
}

void SetDrawer(LobbyState &state, LobbyDrawerType drawer, const LobbyCallbacks &callbacks)
{
	const LobbyDrawerType next = (state.activeDrawer == drawer) ? LobbyDrawerType::None : drawer;
	state.activeDrawer = next;
	state.draggingInputSel = false;
	if (next != LobbyDrawerType::None) {
		state.renderedDrawer = next;
	}

	if (next == LobbyDrawerType::Channels) {
		state.channelError.clear();
		state.focus = LobbyFocusField::ChannelsCustomInput;
		state.inputCaret = state.customChannelInputText.size();
		state.inputSelAnchor = state.inputCaret;
		state.inputAllSelected = false;
		state.caretResetTick = SDL_GetTicks();
	} else if (next == LobbyDrawerType::Create) {
		state.createError.clear();
		if (TrimAscii(state.createNameText).empty()) {
			state.createNameText = GenerateRandomLobbyGameName(state.games);
		}
		state.focus = LobbyFocusField::CreateNameInput;
		// Select the default game name immediately so typing replaces it right away
		state.inputSelAnchor = 0;
		state.inputCaret = state.createNameText.size();
		state.inputAllSelected = !state.createNameText.empty();
		state.caretResetTick = SDL_GetTicks();
	} else if (next == LobbyDrawerType::Join) {
		state.joinError.clear();
		RefreshLobbyGames(state, callbacks);
		state.focus = LobbyFocusField::JoinFilterInput;
		state.inputCaret = state.joinFilterText.size();
		state.inputSelAnchor = state.inputCaret;
		state.inputAllSelected = false;
		state.caretResetTick = SDL_GetTicks();
	} else if (next == LobbyDrawerType::Feedback) {
		state.feedbackError.clear();
		state.focus = LobbyFocusField::FeedbackInput;
		state.inputCaret = state.feedbackText.size();
		state.inputSelAnchor = state.inputCaret;
		state.inputAllSelected = false;
		state.caretResetTick = SDL_GetTicks();
	} else {
		state.focus = LobbyFocusField::ChatInput;
		state.inputCaret = state.chatInputText.size();
		state.inputSelAnchor = state.inputCaret;
		state.inputAllSelected = false;
		state.caretResetTick = SDL_GetTicks();
	}
}

void PrefillWhisper(LobbyState &state, const std::string &playerName)
{
	if (!playerName.empty() && playerName != state.selfPlayer.name) {
		state.chatInputText = "/w " + playerName + " ";
	} else {
		state.chatInputText = "/w ";
	}
	state.focus = LobbyFocusField::ChatInput;
	state.draggingInputSel = false;
	state.inputCaret = state.chatInputText.size();
	state.inputSelAnchor = state.inputCaret;
	state.inputAllSelected = false;
	state.caretResetTick = SDL_GetTicks();
}

void SubmitChatInput(LobbyState &state, const LobbyCallbacks &callbacks)
{
	const std::string raw = TrimAscii(state.chatInputText);
	if (raw.empty())
		return;
	state.chatInputText.clear();
	state.chatPinnedToBottom = true;

	if (raw[0] == '/') {
		std::istringstream iss(raw);
		std::vector<std::string> parts;
		std::string word;
		while (iss >> word)
			parts.push_back(word);
		if (parts.empty())
			return;
		const std::string cmd = ToLowerAscii(parts[0]);

		if (cmd == "/help") {
			if (state.isClosedRealmLive) {
				AppendMessage(state, state.activeChannel, LobbyMessageType::System,
				    "Commands: /w <player> <msg> | /who | /games | /join <ch> | /channel <ch> | /f | /bug <msg> | /report <msg> | /clear | /help");
			} else {
				AppendMessage(state, state.activeChannel, LobbyMessageType::System,
				    "Commands: /w <player> <msg> | /join <channel> | /me <action> | /clear | /help");
			}
			return;
		}
		if (cmd == "/clear") {
			auto it = state.channels.find(state.activeChannel);
			if (it != state.channels.end()) {
				uint64_t maxSeenId = it->second.lastMessageId;
				for (const LobbyMessage &m : it->second.messages) {
					if (m.messageId > maxSeenId)
						maxSeenId = m.messageId;
				}
				if (state.isClosedRealmLive) {
					const int chIdx = ChannelIdFromName(state.activeChannel);
					if (chIdx >= 0 && chIdx < 4) {
						const size_t idx = static_cast<size_t>(chIdx);
						gClearedBeforeMessageId[idx] = std::max(gClearedBeforeMessageId[idx], maxSeenId);
						gChannelClearedInSession[idx] = true;
						gClearedSessionAccountId = GetRealmClient().GetAccountId();
					}
				}
				it->second.lastMessageId = std::max(it->second.lastMessageId, maxSeenId);
				it->second.messages.clear();
				it->second.messages.push_back(LobbyMessage {
				    LobbyMessageType::System, NowTimestamp(), "",
				    "Cleared chat log for #" + state.activeChannel + ".", "", realm::CHAT_FLAG_SYSTEM, 0, 0 });
				state.chatScrollOffset = 0;
				state.chatPinnedToBottom = true;
			}
			return;
		}

		if (!state.isClosedRealmLive) {
			if (cmd == "/join" || cmd == "/j") {
				const std::string arg = (parts.size() >= 2) ? parts[1] : "";
				const auto [ok, err] = JoinOrCreateChannel(state, arg);
				if (!ok) {
					AppendMessage(state, state.activeChannel, LobbyMessageType::Error, err);
				}
				return;
			}
			if (cmd == "/w" || cmd == "/whisper") {
				if (parts.size() < 3) {
					AppendMessage(state, state.activeChannel, LobbyMessageType::Error, "Usage: /w <player> <message>");
					return;
				}
				const std::string &target = parts[1];
				std::string msg;
				for (size_t i = 2; i < parts.size(); ++i) {
					if (i > 2)
						msg.push_back(' ');
					msg += parts[i];
				}
				AppendMessage(state, state.activeChannel, LobbyMessageType::Whisper, "To [" + target + "]: " + msg, target, "", realm::CHAT_FLAG_WHISPER, 0, 0);
				if (callbacks.OnSendChat)
					callbacks.OnSendChat(state.activeChannel, raw);
				return;
			}
			if (cmd == "/me") {
				if (parts.size() >= 2) {
					std::string action;
					for (size_t i = 1; i < parts.size(); ++i) {
						if (i > 1)
							action.push_back(' ');
						action += parts[i];
					}
					AppendMessage(state, state.activeChannel, LobbyMessageType::Emote, "* " + state.selfPlayer.name + " " + action);
					if (callbacks.OnSendChat)
						callbacks.OnSendChat(state.activeChannel, raw);
				}
				return;
			}

			AppendMessage(state, state.activeChannel, LobbyMessageType::Error, "Unknown command: " + cmd + ". Type /help.");
			return;
		}
	}

	if (state.isClosedRealmLive) {
		const auto chIt = state.channels.find(state.activeChannel);
		const uint8_t activeChId = (chIt != state.channels.end())
		    ? chIt->second.channelId
		    : static_cast<uint8_t>(realm::RealmChatChannel::General);

		std::string wireText = raw;
		if (wireText.size() >= realm::MaxChatMessageLength)
			wireText.resize(realm::MaxChatMessageLength - 1U);

		realm::ChatSendResponsePayload resp {};
		std::string err;
		if (!GetRealmClient().SendChatMessage(activeChId, wireText, resp, err)) {
			if (resp.statusCode == static_cast<uint16_t>(realm::RealmStatus::ERR_CHAT_RATE_LIMITED)) {
				AppendMessage(state, state.activeChannel, LobbyMessageType::Error,
				    "You are sending messages too quickly. Please wait a moment.");
			} else {
				AppendMessage(state, state.activeChannel, LobbyMessageType::Error,
				    err.empty() ? "Failed to send message." : err);
			}
			return;
		}

		if (resp.channelId < static_cast<uint8_t>(realm::RealmChatChannel::COUNT) && resp.channelId != activeChId) {
			const std::string newChName = ChannelNameFromId(resp.channelId);
			LobbyChannel &newCh = state.channels[newChName];
			newCh.channelId = resp.channelId;
			newCh.unread = false;
			if (std::find(state.openTabs.begin(), state.openTabs.end(), newChName) == state.openTabs.end()) {
				state.openTabs.push_back(newChName);
			}
			state.activeChannel = newChName;
			state.rosterScrollOffset = 0;
		}

		// Immediate poll so our own message and instant server slash-command replies appear with zero delay
		PollLiveActiveChannel(state);
		if (callbacks.OnSendChat)
			callbacks.OnSendChat(state.activeChannel, wireText);
		return;
	}

	AppendMessage(state, state.activeChannel, LobbyMessageType::Player, raw, state.selfPlayer.name, state.selfPlayer.cls);
	if (callbacks.OnSendChat)
		callbacks.OnSendChat(state.activeChannel, raw);
}

void SubmitCustomChannel(LobbyState &state, const LobbyCallbacks &callbacks)
{
	const auto [ok, err] = JoinOrCreateChannel(state, state.customChannelInputText);
	if (!ok) {
		state.channelError = err;
		return;
	}
	state.customChannelInputText.clear();
	state.channelError.clear();
	SetDrawer(state, LobbyDrawerType::None, callbacks);
}

void SubmitCreateGame(LobbyState &state, const LobbyCallbacks &callbacks)
{
	const std::string name = TrimAscii(state.createNameText);
	const std::string password = TrimAscii(state.createPassText);
	if (name.size() < 2) {
		state.createError = "Game name must be at least 2 characters.";
		state.focus = LobbyFocusField::CreateNameInput;
		state.caretResetTick = SDL_GetTicks();
		return;
	}
	const std::string lowerName = ToLowerAscii(name);
	for (const auto &g : state.games) {
		if (ToLowerAscii(g.name) == lowerName) {
			state.createError = "A game with that name already exists.";
			return;
		}
	}

	LobbyGame created;
	created.id = "g_" + std::to_string(SDL_GetTicks());
	created.name = name;
	created.difficulty = state.createDifficulty;
	created.players = 1;
	created.maxPlayers = state.createMaxPlayers;
	created.ping = state.selfPlayer.ping;
	created.locked = !password.empty();
	created.password = password;

	if (callbacks.OnCreateGame) {
		std::string errMsg;
		if (callbacks.OnCreateGame(created, errMsg)) {
			state.createError.clear();
			state.exitReason = LobbyExitReason::EnteredGame;
			state.shouldExit = true;
			return;
		}
		state.createError = errMsg.empty() ? "Failed to create game on realm." : errMsg;
		return;
	}

	state.games.insert(state.games.begin(), created);
	state.selectedGameId = created.id;

	state.createNameText.clear();
	state.createPassText.clear();
	state.createError.clear();
	SetDrawer(state, LobbyDrawerType::None, callbacks);

	std::string notice = "Created game \"" + created.name + "\" [" + created.difficulty + ", 1/" + std::to_string(created.maxPlayers);
	if (created.locked)
		notice += ", Locked";
	notice += "].";
	AppendMessage(state, state.activeChannel, LobbyMessageType::System, notice);
	state.chatPinnedToBottom = true;
}

void SubmitJoinGame(LobbyState &state, const LobbyCallbacks &callbacks)
{
	auto it = std::find_if(state.games.begin(), state.games.end(), [&](const LobbyGame &g) {
		return g.id == state.selectedGameId;
	});
	if (it == state.games.end()) {
		state.joinError = "Select a game first.";
		return;
	}
	const LobbyGame &g = *it;
	if (g.players >= g.maxPlayers) {
		state.joinError = "Selected game is full.";
		return;
	}
	const std::string entered = TrimAscii(state.joinPassText);

	if (callbacks.OnJoinGame) {
		std::string errMsg;
		if (callbacks.OnJoinGame(g, entered, errMsg)) {
			state.joinError.clear();
			state.exitReason = LobbyExitReason::EnteredGame;
			state.shouldExit = true;
			return;
		}
		state.joinError = errMsg.empty() ? "Could not join selected game." : errMsg;
		if (g.locked) {
			state.focus = LobbyFocusField::JoinPassInput;
			state.caretResetTick = SDL_GetTicks();
		}
		return;
	}

	if (g.locked && entered != g.password) {
		state.joinError = "Invalid password. (Demo hint: \"" + g.password + "\")";
		state.focus = LobbyFocusField::JoinPassInput;
		state.caretResetTick = SDL_GetTicks();
		return;
	}

	state.joinPassText.clear();
	state.joinError.clear();
	SetDrawer(state, LobbyDrawerType::None, callbacks);

	AppendMessage(state, state.activeChannel, LobbyMessageType::System,
	    "Joining game \"" + g.name + "\" (" + g.difficulty + ")...");
	state.chatPinnedToBottom = true;
}

void SubmitFeedback(LobbyState &state, const LobbyCallbacks &callbacks)
{
	const std::string msg = TrimAscii(state.feedbackText);
	if (msg.size() < 5) {
		state.feedbackError = "Please enter at least 5 characters of feedback.";
		state.focus = LobbyFocusField::FeedbackInput;
		state.caretResetTick = SDL_GetTicks();
		return;
	}
	const std::string cat = state.feedbackCategory;

	if (state.isClosedRealmLive) {
		const auto chIt = state.channels.find(state.activeChannel);
		const uint8_t activeChId = (chIt != state.channels.end())
		    ? chIt->second.channelId
		    : static_cast<uint8_t>(realm::RealmChatChannel::General);

		std::string wireCmd = "/bug [" + cat + "] " + msg;
		if (wireCmd.size() >= realm::MaxChatMessageLength)
			wireCmd.resize(realm::MaxChatMessageLength - 1U);

		realm::ChatSendResponsePayload resp {};
		std::string err;
		if (!GetRealmClient().SendChatMessage(activeChId, wireCmd, resp, err)) {
			if (resp.statusCode == static_cast<uint16_t>(realm::RealmStatus::ERR_CHAT_RATE_LIMITED)) {
				state.feedbackError = "Rate limited — please wait a few seconds and try again.";
			} else {
				state.feedbackError = err.empty() ? "Failed to send feedback to realm." : err;
			}
			return;
		}

		state.feedbackText.clear();
		state.feedbackError.clear();
		SetDrawer(state, LobbyDrawerType::None, callbacks);
		const bool gotServerReply = PollLiveActiveChannel(state);
		if (!gotServerReply) {
			AppendMessage(state, state.activeChannel, LobbyMessageType::System,
			    "Feedback submitted [" + cat + "]. Thank you for helping improve Eternity!");
		}
		state.chatPinnedToBottom = true;
		if (callbacks.OnSendFeedback)
			callbacks.OnSendFeedback(cat, msg);
		return;
	}

	state.feedbackText.clear();
	state.feedbackError.clear();
	SetDrawer(state, LobbyDrawerType::None, callbacks);

	AppendMessage(state, state.activeChannel, LobbyMessageType::System,
	    "Feedback sent [" + cat + "]. Thank you for helping improve Eternity!");
	state.chatPinnedToBottom = true;

	if (callbacks.OnSendFeedback)
		callbacks.OnSendFeedback(cat, msg);
}

std::string *GetActiveInputBuffer(LobbyState &state, size_t *outMaxLen)
{
	switch (state.focus) {
	case LobbyFocusField::ChatInput:
		if (outMaxLen != nullptr)
			*outMaxLen = state.isClosedRealmLive ? (realm::MaxChatMessageLength - 1U) : 240U;
		return &state.chatInputText;
	case LobbyFocusField::ChannelsCustomInput:
		if (outMaxLen != nullptr)
			*outMaxLen = 20;
		return &state.customChannelInputText;
	case LobbyFocusField::CreateNameInput:
		if (outMaxLen != nullptr)
			*outMaxLen = 28;
		return &state.createNameText;
	case LobbyFocusField::CreatePassInput:
		if (outMaxLen != nullptr)
			*outMaxLen = 20;
		return &state.createPassText;
	case LobbyFocusField::JoinFilterInput:
		if (outMaxLen != nullptr)
			*outMaxLen = 31;
		return &state.joinFilterText;
	case LobbyFocusField::JoinPassInput:
		if (outMaxLen != nullptr)
			*outMaxLen = 20;
		return &state.joinPassText;
	case LobbyFocusField::FeedbackInput:
		if (outMaxLen != nullptr)
			*outMaxLen = state.isClosedRealmLive ? 140U : 300U;
		return &state.feedbackText;
	case LobbyFocusField::None:
	default:
		if (outMaxLen != nullptr)
			*outMaxLen = 0;
		return nullptr;
	}
}

bool IsPasswordFocus(LobbyFocusField field)
{
	return field == LobbyFocusField::CreatePassInput || field == LobbyFocusField::JoinPassInput;
}

std::pair<size_t, size_t> GetInputSelectionRange(const LobbyState &state, size_t len)
{
	if (state.inputAllSelected) {
		return { 0, len };
	}
	const size_t a = std::min(state.inputSelAnchor, len);
	const size_t b = std::min(state.inputCaret, len);
	return { std::min(a, b), std::max(a, b) };
}

void SetInputCaret(LobbyState &state, size_t pos, bool extendSelection = false)
{
	const std::string *buf = GetActiveInputBuffer(state, nullptr);
	const size_t len = (buf != nullptr) ? buf->size() : 0;
	const size_t clamped = std::min(pos, len);
	state.inputCaret = clamped;
	if (!extendSelection) {
		state.inputSelAnchor = clamped;
		state.inputAllSelected = false;
	} else {
		state.inputSelAnchor = std::min(state.inputSelAnchor, len);
		const size_t lo = std::min(state.inputSelAnchor, state.inputCaret);
		const size_t hi = std::max(state.inputSelAnchor, state.inputCaret);
		state.inputAllSelected = (len > 0 && lo == 0 && hi == len);
	}
	state.caretResetTick = SDL_GetTicks();
}

void SelectAllActiveInput(LobbyState &state)
{
	const std::string *buf = GetActiveInputBuffer(state, nullptr);
	const size_t len = (buf != nullptr) ? buf->size() : 0;
	state.inputSelAnchor = 0;
	state.inputCaret = len;
	state.inputAllSelected = (len > 0);
	state.caretResetTick = SDL_GetTicks();
}

bool DeleteSelectedInputRange(LobbyState &state, std::string &buf)
{
	const auto [lo, hi] = GetInputSelectionRange(state, buf.size());
	if (lo >= hi)
		return false;
	buf.erase(lo, hi - lo);
	state.inputCaret = lo;
	state.inputSelAnchor = lo;
	state.inputAllSelected = false;
	return true;
}

int ComputeSingleLineDrawX(
    LobbyFontCache &fonts,
    const SDL_Rect &inner,
    const std::string &display,
    int fontSize,
    size_t caretPos)
{
	const int textW = fonts.MeasureText(fontSize, display);
	if (textW + 4 <= inner.w)
		return inner.x;
	const size_t clampedCaret = std::min(caretPos, display.size());
	const int caretPx = fonts.MeasureText(fontSize, display.substr(0, clampedCaret));
	const int minDrawX = inner.x + inner.w - textW - 4;
	int drawX = inner.x;
	if (caretPx + 4 > inner.w) {
		drawX = inner.x + inner.w - caretPx - 4;
	}
	return ClampInt(drawX, minDrawX, inner.x);
}

size_t HitTestSingleLineInputIndex(
    LobbyFontCache &fonts,
    const SDL_Rect &rect,
    const std::string &value,
    int fontSize,
    bool masked,
    size_t caretPos,
    int mx)
{
	if (value.empty())
		return 0;
	const int padX = 10;
	SDL_Rect inner { rect.x + padX, rect.y + 2, std::max(1, rect.w - padX * 2), std::max(1, rect.h - 4) };
	const std::string display = masked ? std::string(value.size(), '*') : value;
	const int drawX = ComputeSingleLineDrawX(fonts, inner, display, fontSize, caretPos);
	const int relX = mx - drawX;
	if (relX <= 0)
		return 0;

	int prevW = 0;
	for (size_t i = 1; i <= display.size(); ++i) {
		const int curW = fonts.MeasureText(fontSize, display.substr(0, i));
		const int mid = (prevW + curW) / 2;
		if (relX < mid)
			return i - 1;
		prevW = curW;
	}
	return display.size();
}

bool GetSingleLineInputGeometry(
    LobbyFocusField field,
    const LobbyLayout &layout,
    const LobbyHitRegions &hit,
    const LobbyState &state,
    SDL_Rect &outRect,
    const std::string *&outText,
    int &outFontSize,
    bool &outMasked)
{
	switch (field) {
	case LobbyFocusField::ChatInput:
		outRect = layout.chatInputRect;
		outText = &state.chatInputText;
		outFontSize = layout.fsChat;
		outMasked = false;
		return true;
	case LobbyFocusField::ChannelsCustomInput:
		outRect = hit.chCustomInputRect;
		outText = &state.customChannelInputText;
		outFontSize = layout.fsUi;
		outMasked = false;
		return true;
	case LobbyFocusField::CreateNameInput:
		outRect = hit.cgNameInputRect;
		outText = &state.createNameText;
		outFontSize = layout.fsUi;
		outMasked = false;
		return true;
	case LobbyFocusField::CreatePassInput:
		outRect = hit.cgPassInputRect;
		outText = &state.createPassText;
		outFontSize = layout.fsUi;
		outMasked = true;
		return true;
	case LobbyFocusField::JoinFilterInput:
		outRect = hit.joinFilterInputRect;
		outText = &state.joinFilterText;
		outFontSize = layout.fsUi;
		outMasked = false;
		return true;
	case LobbyFocusField::JoinPassInput:
		outRect = hit.joinPassInputRect;
		outText = &state.joinPassText;
		outFontSize = layout.fsUi;
		outMasked = true;
		return true;
	default:
		outText = nullptr;
		return false;
	}
}

void AppendAsciiInput(LobbyState &state, const char *utf8Text)
{
	size_t maxLen = 0;
	std::string *buf = GetActiveInputBuffer(state, &maxLen);
	if (buf == nullptr || utf8Text == nullptr)
		return;

	std::string filtered;
	for (const unsigned char *p = reinterpret_cast<const unsigned char *>(utf8Text); *p != 0; ++p) {
		if (*p == '\r' || *p == '\n' || *p == '\t') {
			if (*p == '\r' && *(p + 1) == '\n')
				++p;
			filtered.push_back(' ');
		} else if (*p >= 32 && *p <= 126) {
			filtered.push_back(static_cast<char>(*p));
		}
	}
	if (filtered.empty())
		return;

	DeleteSelectedInputRange(state, *buf);
	size_t pos = std::min(state.inputCaret, buf->size());
	const size_t remaining = (buf->size() < maxLen) ? (maxLen - buf->size()) : 0;
	if (remaining > 0) {
		if (filtered.size() > remaining)
			filtered.resize(remaining);
		buf->insert(pos, filtered);
		pos += filtered.size();
	}
	state.inputCaret = pos;
	state.inputSelAnchor = pos;
	state.inputAllSelected = false;
	state.caretResetTick = SDL_GetTicks();
}

void CopyLobbyClipboardText(const LobbyState &state)
{
	if (!IsPasswordFocus(state.focus)) {
		const std::string *buf = nullptr;
		switch (state.focus) {
		case LobbyFocusField::ChatInput:
			buf = &state.chatInputText;
			break;
		case LobbyFocusField::ChannelsCustomInput:
			buf = &state.customChannelInputText;
			break;
		case LobbyFocusField::CreateNameInput:
			buf = &state.createNameText;
			break;
		case LobbyFocusField::JoinFilterInput:
			buf = &state.joinFilterText;
			break;
		case LobbyFocusField::FeedbackInput:
			buf = &state.feedbackText;
			break;
		default:
			break;
		}
		if (buf != nullptr && !buf->empty()) {
			const auto [lo, hi] = GetInputSelectionRange(state, buf->size());
			if (lo < hi) {
				const std::string slice = buf->substr(lo, hi - lo);
				SDL_SetClipboardText(slice.c_str());
			} else {
				SDL_SetClipboardText(buf->c_str());
			}
			return;
		}
	}

	// Fallback when input is empty/unfocused: copy selected game name (Join drawer) or selected player name
	if (state.activeDrawer == LobbyDrawerType::Join && !state.selectedGameId.empty()) {
		for (const LobbyGame &g : state.games) {
			if (g.id == state.selectedGameId) {
				SDL_SetClipboardText(g.name.c_str());
				return;
			}
		}
	}
	if (!state.selectedPlayer.empty()) {
		SDL_SetClipboardText(state.selectedPlayer.c_str());
	}
}

void CutLobbyClipboardText(LobbyState &state)
{
	if (IsPasswordFocus(state.focus))
		return;
	std::string *buf = GetActiveInputBuffer(state, nullptr);
	if (buf != nullptr && !buf->empty()) {
		const auto [lo, hi] = GetInputSelectionRange(state, buf->size());
		if (lo < hi) {
			const std::string slice = buf->substr(lo, hi - lo);
			SDL_SetClipboardText(slice.c_str());
			buf->erase(lo, hi - lo);
			state.inputCaret = lo;
			state.inputSelAnchor = lo;
			state.inputAllSelected = false;
		} else {
			SDL_SetClipboardText(buf->c_str());
			buf->clear();
			state.inputCaret = 0;
			state.inputSelAnchor = 0;
			state.inputAllSelected = false;
		}
		state.caretResetTick = SDL_GetTicks();
	}
}

void PasteLobbyClipboardText(LobbyState &state)
{
	if (state.focus == LobbyFocusField::None && state.activeDrawer == LobbyDrawerType::None) {
		state.focus = LobbyFocusField::ChatInput;
		state.inputCaret = state.chatInputText.size();
		state.inputSelAnchor = state.inputCaret;
		state.inputAllSelected = false;
	}
	if (SDL_HasClipboardText() == SDL_TRUE) {
		char *clip = SDL_GetClipboardText();
		if (clip != nullptr) {
			AppendAsciiInput(state, clip);
			SDL_free(clip);
		}
	}
}

// ============================================================================
// REUSABLE WIDGET RENDERERS (INPUT BOXES & BUTTONS)
// ============================================================================

enum class FlatBtnStyle : uint8_t {
	Standard,
	Gold,
	Danger,
};

void RenderFlatButton(
    SDL_Renderer *r,
    LobbyFontCache &fonts,
    DiabloFontCache *diabloFonts,
    const SDL_Rect &rect,
    const std::string &label,
    int fontSize,
    FlatBtnStyle style,
    bool hovered,
    bool active = false,
    bool useDiabloFont = false)
{
	SDL_Color bg = LobbyPalette::BgSurface;
	SDL_Color fg = LobbyPalette::TextPrimary;
	SDL_Color bevelHi = LobbyPalette::BorderBevelHi;
	SDL_Color bevelLo = LobbyPalette::BorderBevelLo;

	if (style == FlatBtnStyle::Gold) {
		bg = hovered ? LobbyPalette::BtnGoldHover : LobbyPalette::BtnGoldBg;
		fg = LobbyPalette::TextGold;
		bevelHi = LobbyPalette::BorderGoldHi;
		bevelLo = LobbyPalette::BtnGoldShadow;
	} else if (style == FlatBtnStyle::Danger) {
		bg = hovered ? LobbyPalette::BorderCrimson : LobbyPalette::BtnDangerBg;
		fg = hovered ? LobbyPalette::TextWhite : LobbyPalette::BtnDangerText;
		bevelHi = LobbyPalette::BtnDangerHi;
		bevelLo = LobbyPalette::BtnDangerLo;
	} else {
		if (active) {
			bg = LobbyPalette::BgSurfaceActive;
			fg = LobbyPalette::TextGold;
		} else if (hovered) {
			bg = LobbyPalette::BgSurfaceHover;
			fg = LobbyPalette::TextGold;
		}
	}

	FillRect(r, rect, bg);
	if (active && style == FlatBtnStyle::Standard) {
		DrawRectBorder(r, rect, LobbyPalette::BorderGold, 2);
	} else {
		DrawBevel(r, rect, bevelHi, bevelLo, 2);
	}

	if (useDiabloFont && diabloFonts != nullptr) {
		diabloFonts->DrawCentered(fonts, rect, fontSize, label, fg, /*dropShadow=*/true);
	} else {
		fonts.DrawTextCentered(fontSize, rect, ToUpperAscii(label), fg, true, /*dropShadow=*/true);
	}
}

bool IsWhisperChatInput(const std::string &text)
{
	const std::string lo = ToLowerAscii(text);
	return lo.rfind("/w ", 0) == 0
	    || lo.rfind("/whisper ", 0) == 0
	    || lo.rfind("/msg ", 0) == 0;
}

void RenderTextInputBox(
    SDL_Renderer *r,
    LobbyFontCache &fonts,
    const SDL_Rect &rect,
    const std::string &value,
    const std::string &placeholder,
    int fontSize,
    bool focused,
    bool masked,
    uint32_t caretResetTick,
    bool allSelected = false,
    size_t caretPos = std::string::npos,
    size_t selAnchor = std::string::npos,
    SDL_Color textColorOverride = LobbyPalette::TextPrimary)
{
	FillRect(r, rect, LobbyPalette::BgWell);
	if (focused) {
		DrawRectBorder(r, rect, LobbyPalette::BorderGold, 2);
	} else {
		DrawBevelIn(r, rect);
	}

	const int padX = 10;
	SDL_Rect inner { rect.x + padX, rect.y + 2, std::max(1, rect.w - padX * 2), std::max(1, rect.h - 4) };
	SDL_Rect prevClip {};
	const bool hadClip = SDL_RenderIsClipEnabled(r) == SDL_TRUE;
	if (hadClip)
		SDL_RenderGetClipRect(r, &prevClip);

	SDL_Rect effectiveClip = inner;
	if (hadClip) {
		SDL_Rect intersect {};
		if (SDL_IntersectRect(&prevClip, &inner, &intersect) != SDL_TRUE || intersect.w <= 0 || intersect.h <= 0)
			return;
		effectiveClip = intersect;
	}
	SDL_RenderSetClipRect(r, &effectiveClip);

	if (value.empty()) {
		fonts.DrawTextVertCentered(fontSize, inner.x, inner, placeholder, LobbyPalette::TextDim, false);
		if (focused) {
			const bool showCaret = (((SDL_GetTicks() - caretResetTick) / 530) % 2) == 0;
			if (showCaret) {
				const int caretH = std::min(inner.h - 6, fontSize + 4);
				const int caretY = inner.y + (inner.h - caretH) / 2;
				FillRect(r, SDL_Rect { inner.x, caretY, 1, caretH }, LobbyPalette::TextGold);
			}
		}
	} else {
		const std::string display = masked ? std::string(value.size(), '*') : value;
		const size_t effCaret = (caretPos == std::string::npos) ? display.size() : std::min(caretPos, display.size());
		size_t selLo = effCaret;
		size_t selHi = effCaret;
		if (focused) {
			if (allSelected) {
				selLo = 0;
				selHi = display.size();
			} else if (selAnchor != std::string::npos) {
				const size_t clampedAnchor = std::min(selAnchor, display.size());
				selLo = std::min(clampedAnchor, effCaret);
				selHi = std::max(clampedAnchor, effCaret);
			}
		}
		const bool hasSel = focused && (selLo < selHi);
		const int drawX = ComputeSingleLineDrawX(fonts, inner, display, fontSize, effCaret);

		if (hasSel) {
			const int selStartPx = fonts.MeasureText(fontSize, display.substr(0, selLo));
			const int selEndPx = fonts.MeasureText(fontSize, display.substr(0, selHi));
			const int selH = std::min(inner.h - 4, fontSize + 6);
			const int selY = inner.y + (inner.h - selH) / 2;
			const int selW = std::max(2, selEndPx - selStartPx + 2);
			FillRect(r, SDL_Rect { drawX + selStartPx - 1, selY, selW, selH }, SDL_Color { 0x7A, 0x5E, 0x24, 0xFF });
		}

		const SDL_Color textColor = (hasSel && selLo == 0 && selHi == display.size())
		    ? LobbyPalette::TextWhite
		    : textColorOverride;
		fonts.DrawTextVertCentered(fontSize, drawX, inner, display, textColor, false);

		if (focused && !hasSel) {
			const bool showCaret = (((SDL_GetTicks() - caretResetTick) / 530) % 2) == 0;
			if (showCaret) {
				const int caretPx = fonts.MeasureText(fontSize, display.substr(0, effCaret));
				const int caretH = std::min(inner.h - 6, fontSize + 4);
				const int caretY = inner.y + (inner.h - caretH) / 2;
				FillRect(r, SDL_Rect { drawX + caretPx + 1, caretY, 1, caretH }, LobbyPalette::TextGold);
			}
		}
	}

	if (hadClip)
		SDL_RenderSetClipRect(r, &prevClip);
	else
		SDL_RenderSetClipRect(r, nullptr);
}

// ============================================================================
// DISCRETE REGION RENDERERS
// ============================================================================

void RenderLeftRail(
    SDL_Renderer *r,
    LobbyFontCache &fonts,
    DiabloFontCache &diabloFonts,
    const LobbyAssets &assets,
    const LobbyLayout &layout,
    const LobbyState &state,
    int mouseX,
    int mouseY,
    bool inputBlocked)
{
	FillRect(r, layout.leftRailRect, LobbyPalette::BgChrome);
	DrawBevelOut(r, layout.leftRailRect);

	// 1. Top-Left Logo Sprite (assets/infinity-small.gif priority, fallback assets/infinity-small.png; 599x337)
	SDL_Texture *logoTex = assets.logo.GetTexture();
	const int logoW = assets.logo.Width();
	const int logoH = assets.logo.Height();
	if (logoTex != nullptr && logoW > 0 && logoH > 0) {
		const int maxW = std::max(16, static_cast<int>(std::lround(static_cast<float>(layout.logoSlotRect.w) * 0.90f)));
		const int maxH = std::max(16, layout.logoSlotRect.h);
		const float scale = std::min(
		    static_cast<float>(maxW) / static_cast<float>(logoW),
		    static_cast<float>(maxH) / static_cast<float>(logoH));
		const int drawW = std::max(1, static_cast<int>(std::lround(static_cast<float>(logoW) * scale)));
		const int drawH = std::max(1, static_cast<int>(std::lround(static_cast<float>(logoH) * scale)));
		SDL_Rect dst {
			layout.logoSlotRect.x + (layout.logoSlotRect.w - drawW) / 2,
			layout.logoSlotRect.y + (layout.logoSlotRect.h - drawH) / 2,
			drawW,
			drawH
		};
		SDL_RenderCopy(r, logoTex, nullptr, &dst);
	} else {
		FillRect(r, layout.logoSlotRect, LobbyPalette::BgWell);
		DrawRectBorder(r, layout.logoSlotRect, LobbyPalette::BorderGold, 1);
		SDL_Rect titleRow { layout.logoSlotRect.x, layout.logoSlotRect.y + 8, layout.logoSlotRect.w, layout.logoSlotRect.h / 2 };
		diabloFonts.DrawCentered(fonts, titleRow, layout.fsTitle, "ETERNITY", LobbyPalette::TextGold);
		SDL_Rect subRow { layout.logoSlotRect.x, layout.logoSlotRect.y + layout.logoSlotRect.h / 2 + 4, layout.logoSlotRect.w, layout.logoSlotRect.h / 3 };
		fonts.DrawTextCentered(layout.fsTiny, subRow, "ETERNAL.MONSTER", LobbyPalette::TextMuted, false);
	}

	// 2. Top Primary Navigation Buttons (Diablo Exocet font)
	const bool hoverChannels = !inputBlocked && PointInRect(mouseX, mouseY, layout.btnRailChannels);
	const bool hoverCreate = !inputBlocked && PointInRect(mouseX, mouseY, layout.btnRailCreate);
	const bool hoverJoin = !inputBlocked && PointInRect(mouseX, mouseY, layout.btnRailJoin);
	const bool hoverFeedback = !inputBlocked && PointInRect(mouseX, mouseY, layout.btnRailFeedback);
	const bool hoverSettings = !inputBlocked && PointInRect(mouseX, mouseY, layout.btnRailSettings);
	const bool hoverQuit = !inputBlocked && PointInRect(mouseX, mouseY, layout.btnRailQuit);

	const int diabloRailFs = std::max(layout.fsHeader + 3, 20);
	RenderFlatButton(r, fonts, &diabloFonts, layout.btnRailChannels, "Channels", diabloRailFs, FlatBtnStyle::Standard,
	    hoverChannels, state.activeDrawer == LobbyDrawerType::Channels, true);
	RenderFlatButton(r, fonts, &diabloFonts, layout.btnRailCreate, "Create", diabloRailFs, FlatBtnStyle::Standard,
	    hoverCreate, state.activeDrawer == LobbyDrawerType::Create, true);
	RenderFlatButton(r, fonts, &diabloFonts, layout.btnRailJoin, "Join", diabloRailFs, FlatBtnStyle::Standard,
	    hoverJoin, state.activeDrawer == LobbyDrawerType::Join, true);

	// 3. Bottom Stack: Character & Live Realm Stats Plate -> Send Feedback -> Game Settings -> Character Select
	FillRect(r, layout.charPlateRect, LobbyPalette::BgWell);
	DrawRectBorder(r, layout.charPlateRect, LobbyPalette::BorderIron, 1);

	SDL_Rect cpClip {
		layout.charPlateRect.x + 1,
		layout.charPlateRect.y + 1,
		std::max(0, layout.charPlateRect.w - 2),
		std::max(0, layout.charPlateRect.h - 2)
	};
	SDL_RenderSetClipRect(r, &cpClip);

	const int cpPadX = 9;
	const int cpPadY = 7;
	// Player/Realm status box typography: +20% player name, +50% class/level & realm stats
	const int plateNameFs = ClampRound(static_cast<float>(layout.fsHeader) * 1.20f, 18, 28);
	const int plateClassFs = ClampRound(static_cast<float>(layout.fsSmall) * 1.50f, 20, 26);
	const int nameLH = fonts.GetLineHeight(plateNameFs);
	const int clsLH = fonts.GetLineHeight(plateClassFs);
	const int topRowH = nameLH + clsLH;
	const int contentTopY = layout.charPlateRect.y + cpPadY;

	// Aspect-ratio-preserving frameless hero class portrait on the right side of the hero header
	const bool hasPortrait = (assets.heroPortrait.tex != nullptr && assets.heroPortrait.w > 0 && assets.heroPortrait.h > 0);
	SDL_Rect portraitRect {};
	if (hasPortrait) {
		const int portraitMaxH = std::max(38, topRowH);
		const int portraitMaxW = std::min(82, std::max(46, layout.charPlateRect.w / 3));
		const float pScale = std::min(
		    static_cast<float>(portraitMaxW) / static_cast<float>(assets.heroPortrait.w),
		    static_cast<float>(portraitMaxH) / static_cast<float>(assets.heroPortrait.h));
		const int drawW = std::max(1, static_cast<int>(std::lround(static_cast<float>(assets.heroPortrait.w) * pScale)));
		const int drawH = std::max(1, static_cast<int>(std::lround(static_cast<float>(assets.heroPortrait.h) * pScale)));
		portraitRect = SDL_Rect {
			layout.charPlateRect.x + layout.charPlateRect.w - cpPadX - drawW,
			std::max(layout.charPlateRect.y + 4, contentTopY + (topRowH - drawH) / 2),
			drawW,
			drawH
		};
		SDL_RenderCopy(r, assets.heroPortrait.tex, nullptr, &portraitRect);
	}

	const int metaX = layout.charPlateRect.x + cpPadX;
	const int metaRightEdge = hasPortrait ? (portraitRect.x - 8) : (layout.charPlateRect.x + layout.charPlateRect.w - cpPadX);
	const int metaMaxW = std::max(24, metaRightEdge - metaX);
	int selfNameX = metaX;
	int selfNameMaxW = metaMaxW;
	if (state.selfPlayer.diabloKillLevel >= 3) {
		DrawTormentCrown(r, selfNameX, contentTopY + std::max(0, (nameLH - kTormentCrownH) / 2));
		selfNameX += kTormentCrownW + 4;
		selfNameMaxW = std::max(16, selfNameMaxW - kTormentCrownW - 4);
	}
	const std::string charName = fonts.Ellipsize(plateNameFs, state.selfPlayer.name, selfNameMaxW, true);
	fonts.DrawText(plateNameFs, selfNameX, contentTopY, charName, ClassBadgeColor(state.selfPlayer.cls), true);

	const std::string classMeta = "Lv " + std::to_string(state.selfPlayer.level) + " " + state.selfPlayer.cls;
	const std::string classMetaClip = fonts.Ellipsize(plateClassFs, classMeta, metaMaxW);
	fonts.DrawText(plateClassFs, metaX, contentTopY + nameLH, classMetaClip, LobbyPalette::TextMuted, false);

	// Subtle divider separating Hero Info from Live Realm Stats
	const int headerBottomY = hasPortrait ? std::max(contentTopY + topRowH, portraitRect.y + portraitRect.h) : (contentTopY + topRowH);
	const int divY = headerBottomY + 5;
	const int statsLeftX = layout.charPlateRect.x + cpPadX;
	const int statsRightX = layout.charPlateRect.x + layout.charPlateRect.w - cpPadX;
	SetColor(r, LobbyPalette::BorderIron);
	SDL_RenderDrawLine(r, statsLeftX, divY, statsRightX, divY);

	// Live Realm Stats & Ping (+50% font size, 4 clean rows)
	const int statsAreaTop = divY + 5;
	const int statsAreaH = std::max(1, (layout.charPlateRect.y + layout.charPlateRect.h - cpPadY) - statsAreaTop);
	int statFs = ClampRound(static_cast<float>(layout.fsTiny) * 1.50f, 17, 23);
	int statLH = fonts.GetLineHeight(statFs);
	while (statLH * 4 > statsAreaH && statFs > 13) {
		--statFs;
		statLH = fonts.GetLineHeight(statFs);
	}
	const int rowStride = std::max(statLH + 1, statsAreaH / 4);
	const int totalStatsH = rowStride * 3 + statLH;
	const int statStartY = statsAreaTop + std::max(0, (statsAreaH - totalStatsH) / 2);

	struct RealmStatRow {
		const char *label;
		std::string value;
		SDL_Color color;
	};
	const std::string vOnline = state.hasRealmStats ? std::to_string(state.realmPlayersOnline) : "--";
	const std::string vInGame = state.hasRealmStats ? std::to_string(state.realmPlayersInGame) : "--";
	const std::string vGames = state.hasRealmStats ? std::to_string(state.realmActiveGames) : "--";
	const SDL_Color statValColor = state.hasRealmStats ? LobbyPalette::TextWhite : LobbyPalette::TextMuted;

	std::string vPing = "--";
	SDL_Color pingValColor = LobbyPalette::TextMuted;
	if (state.hasPingMs) {
		vPing = std::to_string(state.pingMs) + " ms";
		if (state.pingMs < 80U)
			pingValColor = LobbyPalette::PingGood;
		else if (state.pingMs <= 150U)
			pingValColor = LobbyPalette::PingMed;
		else
			pingValColor = LobbyPalette::PingBad;
	}

	const RealmStatRow statRows[4] = {
		{ "Players Online:", vOnline, statValColor },
		{ "Players in-game:", vInGame, statValColor },
		{ "Active games:", vGames, statValColor },
		{ "Ping:", vPing, pingValColor },
	};

	for (int i = 0; i < 4; ++i) {
		const int ry = statStartY + i * rowStride;
		const int valW = fonts.MeasureText(statFs, statRows[i].value, true);
		const int valX = std::max(statsLeftX, statsRightX - valW);
		const int labelMaxW = std::max(24, valX - statsLeftX - 4);
		const std::string clippedLabel = fonts.Ellipsize(statFs, statRows[i].label, labelMaxW, false);
		fonts.DrawText(statFs, statsLeftX, ry, clippedLabel, LobbyPalette::TextGold, false);
		fonts.DrawText(statFs, valX, ry, statRows[i].value, statRows[i].color, true);
	}

	SDL_RenderSetClipRect(r, nullptr);

	// Send Feedback button (with drop shadow)
	const bool fbActive = (state.activeDrawer == LobbyDrawerType::Feedback);
	FillRect(r, layout.btnRailFeedback,
	    fbActive ? LobbyPalette::BgSurfaceActive : (hoverFeedback ? LobbyPalette::BgSurfaceHover : LobbyPalette::BgSurface));
	DrawRectBorder(r, layout.btnRailFeedback,
	    fbActive ? LobbyPalette::BorderGold : (hoverFeedback ? LobbyPalette::BorderBevelHi : LobbyPalette::BorderIron), 1);
	diabloFonts.DrawCentered(fonts, layout.btnRailFeedback, layout.fsSmall + 2, "Send Feedback",
	    (fbActive || hoverFeedback) ? LobbyPalette::TextGold : LobbyPalette::TextPrimary, /*dropShadow=*/true);

	// Game Settings button (between Send Feedback and Character Select, with drop shadow)
	FillRect(r, layout.btnRailSettings,
	    hoverSettings ? LobbyPalette::BgSurfaceHover : LobbyPalette::BgSurface);
	DrawRectBorder(r, layout.btnRailSettings,
	    hoverSettings ? LobbyPalette::BorderGold : LobbyPalette::BorderIron, 1);
	diabloFonts.DrawCentered(fonts, layout.btnRailSettings, layout.fsSmall + 2, "Game Settings",
	    hoverSettings ? LobbyPalette::TextGold : LobbyPalette::TextPrimary, /*dropShadow=*/true);

	// Character Select button (Diablo Exocet font with drop shadow, crimson accent, no confirm popup)
	FillRect(r, layout.btnRailQuit, hoverQuit ? LobbyPalette::BorderCrimson : LobbyPalette::BtnDangerBg);
	DrawBevel(r, layout.btnRailQuit, LobbyPalette::BorderCrimson, LobbyPalette::BorderCrimsonLo, 2);
	diabloFonts.DrawCentered(fonts, layout.btnRailQuit, std::max(layout.fsHeader + 1, 18), "Character Select",
	    hoverQuit ? LobbyPalette::TextWhite : LobbyPalette::BtnQuitText, /*dropShadow=*/true);
}

void RenderTabBar(
    SDL_Renderer *r,
    LobbyFontCache &fonts,
    const LobbyLayout &layout,
    const LobbyState &state,
    LobbyHitRegions &hit,
    int mouseX,
    int mouseY,
    bool inputBlocked)
{
	SDL_RenderSetClipRect(r, &layout.tabBarRect);

	const int tabPadX = ClampRound(static_cast<float>(layout.viewportW) * 0.01f, 12, 18);
	int curX = layout.tabBarRect.x + 2;

	for (const std::string &chName : state.openTabs) {
		const bool isActive = (chName == state.activeChannel);
		const auto chIt = state.channels.find(chName);
		const bool hasUnread = (chIt != state.channels.end() && chIt->second.unread && !isActive);
		const bool hasClose = (chName != "General");

		const std::string label = "#" + chName;
		const int labelW = fonts.MeasureText(layout.fsSmall, label, true);
		const int dotSpace = hasUnread ? 14 : 0;
		const int closeSpace = hasClose ? 20 : 0;
		const int tabW = tabPadX * 2 + dotSpace + labelW + closeSpace;
		const int tabH = isActive ? layout.tabHeight : (layout.tabHeight - 3);
		const int tabY = layout.tabBarRect.y + (layout.tabHeight - tabH);

		SDL_Rect tabRect { curX, tabY, tabW, tabH };
		const bool hovered = !inputBlocked && PointInRect(mouseX, mouseY, tabRect);

		SDL_Color bg = LobbyPalette::BgChrome;
		SDL_Color textCol = LobbyPalette::TextMuted;
		if (isActive) {
			bg = LobbyPalette::BgWell;
			textCol = LobbyPalette::TextGold;
		} else if (hovered) {
			bg = LobbyPalette::BgSurface;
			textCol = LobbyPalette::TextPrimary;
		}

		FillRect(r, tabRect, bg);

		if (isActive) {
			FillRect(r, SDL_Rect { tabRect.x, tabRect.y, tabRect.w, 2 }, LobbyPalette::BorderGold);
			FillRect(r, SDL_Rect { tabRect.x, tabRect.y + 2, 2, tabRect.h - 2 }, LobbyPalette::BorderIron);
			FillRect(r, SDL_Rect { tabRect.x + tabRect.w - 2, tabRect.y + 2, 2, tabRect.h - 2 }, LobbyPalette::BorderIron);
			FillRect(r, SDL_Rect { tabRect.x + 2, tabRect.y + tabRect.h - 2, tabRect.w - 4, 2 }, LobbyPalette::BgWell);
		} else {
			DrawRectBorder(r, tabRect, LobbyPalette::BorderIron, 2);
		}

		int innerX = tabRect.x + tabPadX;
		if (hasUnread) {
			SDL_Rect dot { innerX, tabRect.y + (tabRect.h - 7) / 2, 7, 7 };
			FillRect(r, dot, LobbyPalette::BorderGoldHi);
			innerX += 14;
		}

		fonts.DrawTextVertCentered(layout.fsSmall, innerX, tabRect, label, textCol, true);
		innerX += labelW + 8;

		TabHit th;
		th.channel = chName;
		th.tabRect = tabRect;
		th.hasClose = hasClose;
		if (hasClose) {
			th.closeRect = SDL_Rect { innerX - 2, tabRect.y + (tabRect.h - 18) / 2, 18, 18 };
			const bool closeHover = !inputBlocked && PointInRect(mouseX, mouseY, th.closeRect);
			fonts.DrawTextCentered(layout.fsSmall, th.closeRect, "x",
			    closeHover ? LobbyPalette::ChatError : LobbyPalette::TextDim, true);
		}
		hit.tabs.push_back(std::move(th));

		curX += tabW + 4;
	}

	// "+" Tab Button
	const int addH = layout.tabHeight - 3;
	const int addY = layout.tabBarRect.y + 3;
	hit.addTabRect = SDL_Rect { curX, addY, 36, addH };
	const bool addHover = !inputBlocked && PointInRect(mouseX, mouseY, hit.addTabRect);
	FillRect(r, hit.addTabRect, addHover ? LobbyPalette::BgSurface : LobbyPalette::BgChrome);
	DrawRectBorder(r, hit.addTabRect, LobbyPalette::BorderIron, 2);
	if (addHover) {
		FillRect(r, SDL_Rect { hit.addTabRect.x, hit.addTabRect.y, hit.addTabRect.w, 2 }, LobbyPalette::BorderGold);
	}
	fonts.DrawTextCentered(layout.fsHeader, hit.addTabRect, "+",
	    addHover ? LobbyPalette::TextGold : LobbyPalette::TextMuted, true);

	SDL_RenderSetClipRect(r, nullptr);
}

void RenderChatPanel(
    SDL_Renderer *r,
    LobbyFontCache &fonts,
    const LobbyAssets &assets,
    const LobbyLayout &layout,
    LobbyState &state,
    LobbyHitRegions &hit,
    int mouseX,
    int mouseY,
    bool inputBlocked)
{
	FillRect(r, layout.chatLogRect, LobbyPalette::BgWell);

	SDL_Texture *chatBgTex = assets.chatBg.GetTexture();
	const int chatBgW = assets.chatBg.Width();
	const int chatBgH = assets.chatBg.Height();
	const bool hasBgTex = (chatBgTex != nullptr && chatBgW > 0 && chatBgH > 0);
	if (hasBgTex) {
		SDL_Rect bgInner {
			layout.chatLogRect.x + 2,
			layout.chatLogRect.y + 2,
			std::max(1, layout.chatLogRect.w - 4),
			std::max(1, layout.chatLogRect.h - 4)
		};
		// Aspect-preserving cover crop so the artwork fills cleanly without stretching
		const float dstAspect = static_cast<float>(bgInner.w) / static_cast<float>(bgInner.h);
		const float srcAspect = static_cast<float>(chatBgW) / static_cast<float>(chatBgH);
		SDL_Rect src { 0, 0, chatBgW, chatBgH };
		if (dstAspect > srcAspect) {
			src.h = std::max(1, static_cast<int>(std::lround(static_cast<float>(chatBgW) / dstAspect)));
			src.y = (chatBgH - src.h) / 2;
		} else {
			src.w = std::max(1, static_cast<int>(std::lround(static_cast<float>(chatBgH) * dstAspect)));
			src.x = (chatBgW - src.w) / 2;
		}
		SDL_RenderCopy(r, chatBgTex, &src, &bgInner);

		// Subtle dark scrim so chat text remains crisp and readable over the artwork
		SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
		FillRect(r, bgInner, SDL_Color { 8, 8, 12, 118 });
		SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
	}

	DrawRectBorder(r, layout.chatLogRect, LobbyPalette::BorderIron, 2);

	const auto chIt = state.channels.find(state.activeChannel);
	if (chIt == state.channels.end())
		return;
	const LobbyChannel &ch = chIt->second;

	const int padX = ClampRound(static_cast<float>(layout.viewportW) * 0.01f, 12, 16);
	const int padY = ClampRound(static_cast<float>(layout.viewportH) * 0.011f, 10, 14);
	const int innerX = layout.chatLogRect.x + 2 + padX;
	const int innerY = layout.chatLogRect.y + 2 + padY;
	const int innerW = std::max(80, layout.chatLogRect.w - 4 - padX * 2 - kScrollbarWidth - 4);
	const int viewH = std::max(20, layout.chatLogRect.h - 4 - padY * 2);

	const int chatTsFs = ClampRound(static_cast<float>(layout.fsSmall) * 1.35f, 18, 23);
	const int lineH = static_cast<int>(std::ceil(static_cast<float>(fonts.GetLineHeight(layout.fsChat)) * 1.18f));
	const int msgGap = 5;

	struct LaidOutMsg {
		const LobbyMessage *msg = nullptr;
		std::string tsText;
		int tsW = 0;
		bool hasCrown = false;
		int crownW = 0;
		std::string senderTag;
		int senderW = 0;
		std::vector<std::string> lines;
		int totalH = 0;
	};

	std::vector<LaidOutMsg> laid;
	laid.reserve(ch.messages.size());
	int totalContentH = 0;

	for (const LobbyMessage &m : ch.messages) {
		LaidOutMsg item;
		item.msg = &m;
		item.tsText = "[" + m.ts + "]";
		item.tsW = fonts.MeasureText(chatTsFs, item.tsText) + 8;
		int prefixW = item.tsW;

		if (m.type == LobbyMessageType::Player) {
			item.hasCrown = ((m.flags & realm::CHAT_FLAG_TORMENT_CROWN) != 0) || (m.senderKillLevel >= 3);
			if (item.hasCrown) {
				item.crownW = kTormentCrownW + 4;
				prefixW += item.crownW;
			}
			item.senderTag = "<" + m.sender + ">";
			item.senderW = fonts.MeasureText(layout.fsChat, item.senderTag, true) + 8;
			prefixW += item.senderW;
		}

		item.lines = fonts.WrapText(layout.fsChat, m.text, innerW, prefixW);
		item.totalH = static_cast<int>(item.lines.size()) * lineH + msgGap;
		totalContentH += item.totalH;
		laid.push_back(std::move(item));
	}
	if (totalContentH > msgGap)
		totalContentH -= msgGap;

	hit.chatContentHeight = totalContentH;
	hit.chatViewHeight = viewH;

	const int maxScroll = std::max(0, totalContentH - viewH);
	if (state.chatPinnedToBottom) {
		state.chatScrollOffset = maxScroll;
	} else {
		state.chatScrollOffset = ClampInt(state.chatScrollOffset, 0, maxScroll);
	}

	SDL_Rect clipRect { layout.chatLogRect.x + 2, layout.chatLogRect.y + 2, layout.chatLogRect.w - 4 - kScrollbarWidth, layout.chatLogRect.h - 4 };
	SDL_RenderSetClipRect(r, &clipRect);

	int drawY = innerY - state.chatScrollOffset;
	for (const LaidOutMsg &item : laid) {
		if (drawY + item.totalH < clipRect.y) {
			drawY += item.totalH;
			continue;
		}
		if (drawY > clipRect.y + clipRect.h)
			break;

		const LobbyMessage &m = *item.msg;
		SDL_Color msgColor = LobbyPalette::ChatPlayer;
		switch (m.type) {
		case LobbyMessageType::System:
			msgColor = LobbyPalette::ChatSystem;
			break;
		case LobbyMessageType::Welcome:
			msgColor = LobbyPalette::ChatWelcome;
			break;
		case LobbyMessageType::Announcement:
			msgColor = LobbyPalette::ChatAnnouncement;
			break;
		case LobbyMessageType::Whisper:
			msgColor = LobbyPalette::ChatWhisper;
			break;
		case LobbyMessageType::Error:
			msgColor = LobbyPalette::ChatError;
			break;
		case LobbyMessageType::Emote:
			msgColor = LobbyPalette::ChatEmote;
			break;
		case LobbyMessageType::Player:
		default:
			msgColor = LobbyPalette::ChatPlayer;
			break;
		}

		int x = innerX;
		const int chatLH = fonts.GetLineHeight(layout.fsChat);
		const int tsOffsetY = std::max(0, (chatLH - fonts.GetLineHeight(chatTsFs)) / 2);
		fonts.DrawText(chatTsFs, x, drawY + tsOffsetY, item.tsText, LobbyPalette::TextMuted, false, hasBgTex);
		x += item.tsW;

		if (m.type == LobbyMessageType::Player) {
			if (item.hasCrown) {
				DrawTormentCrown(r, x, drawY + std::max(0, (chatLH - kTormentCrownH) / 2));
				x += item.crownW;
			}
			const bool isSelf = (ToLowerAscii(m.sender) == ToLowerAscii(state.selfPlayer.name));
			SDL_Rect senderRect { x, drawY, item.senderW - 5, lineH };
			const bool senderHover = !inputBlocked && !isSelf && PointInRect(mouseX, mouseY, senderRect) && PointInRect(mouseX, mouseY, clipRect);
			const std::string resolvedCls = LookupSenderClass(state, m.sender, m.senderClass);
			SDL_Color senderCol = ClassBadgeColor(resolvedCls);
			fonts.DrawText(layout.fsChat, x, drawY, item.senderTag, senderCol, true, hasBgTex);
			if (senderHover) {
				SetColor(r, senderCol);
				SDL_RenderDrawLine(r, senderRect.x, drawY + chatLH - 1, senderRect.x + senderRect.w, drawY + chatLH - 1);
			}
			if (!isSelf) {
				hit.chatSenders.push_back(SenderHit { m.sender, senderRect });
			}
			x += item.senderW;
		}

		for (size_t li = 0; li < item.lines.size(); ++li) {
			const int lx = (li == 0) ? x : innerX;
			const int ly = drawY + static_cast<int>(li) * lineH;
			fonts.DrawText(layout.fsChat, lx, ly, item.lines[li], msgColor, false, hasBgTex);
		}

		SDL_Rect msgRowRect { innerX, drawY, innerW, std::max(lineH, item.totalH - msgGap) };
		SDL_Rect clippedMsgRect {};
		if (SDL_IntersectRect(&clipRect, &msgRowRect, &clippedMsgRect) == SDL_TRUE && clippedMsgRect.w > 0 && clippedMsgRect.h > 0) {
			hit.chatMessages.push_back(ChatMsgHit { m.text, clippedMsgRect });
		}

		drawY += item.totalH;
	}

	SDL_RenderSetClipRect(r, nullptr);

	SDL_Rect scrollTrack {
		layout.chatLogRect.x + layout.chatLogRect.w - 2 - kScrollbarWidth,
		layout.chatLogRect.y + 2,
		kScrollbarWidth,
		layout.chatLogRect.h - 4
	};
	DrawScrollbar(r, scrollTrack, state.chatScrollOffset, totalContentH, viewH);
}

void RenderRosterPanel(
    SDL_Renderer *r,
    LobbyFontCache &fonts,
    DiabloFontCache &diabloFonts,
    const LobbyLayout &layout,
    LobbyState &state,
    LobbyHitRegions &hit,
    int mouseX,
    int mouseY,
    bool inputBlocked)
{
	FillRect(r, layout.rosterPanelRect, LobbyPalette::BgWell);
	DrawRectBorder(r, layout.rosterPanelRect, LobbyPalette::BorderIron, 2);

	const auto chIt = state.channels.find(state.activeChannel);
	const size_t listedCount = (chIt != state.channels.end()) ? chIt->second.players.size() : 0;
	const size_t playerCount = (chIt != state.channels.end())
	    ? std::max<size_t>(chIt->second.totalOccupants, listedCount)
	    : 0;

	// Header (Diablo Exocet font)
	FillRect(r, layout.rosterHeaderRect, LobbyPalette::BgChrome);
	FillRect(r, SDL_Rect { layout.rosterHeaderRect.x, layout.rosterHeaderRect.y + layout.rosterHeaderRect.h - 2, layout.rosterHeaderRect.w, 2 }, LobbyPalette::BorderIron);
	const std::string headerTitle = "#" + state.activeChannel + " (" + std::to_string(playerCount) + ")";
	diabloFonts.DrawCentered(fonts, layout.rosterHeaderRect, layout.fsHeader + 2, headerTitle, LobbyPalette::TextGold);

	const int rosterNameFs = static_cast<int>(std::lround(static_cast<float>(layout.fsUi) * 1.35f));
	const int rosterLvlFs = static_cast<int>(std::lround(static_cast<float>(layout.fsSmall) * 1.35f));
	const int rosterBadgeFs = static_cast<int>(std::lround(static_cast<float>(layout.fsTiny) * 1.35f));
	const int rosterFooterFs = static_cast<int>(std::lround(static_cast<float>(layout.fsTiny) * 1.50f));

	// Scrollable Roster List
	if (chIt != state.channels.end()) {
		const auto &players = chIt->second.players;
		const int rowH = std::max(38, fonts.GetLineHeight(rosterNameFs) + 10);
		const int rowGap = 2;
		const int totalH = static_cast<int>(players.size()) * (rowH + rowGap) + 8;
		const int viewH = layout.rosterListRect.h;
		hit.rosterContentHeight = totalH;
		hit.rosterViewHeight = viewH;

		const int maxScroll = std::max(0, totalH - viewH);
		state.rosterScrollOffset = ClampInt(state.rosterScrollOffset, 0, maxScroll);
		const bool needsScroll = totalH > viewH;
		const int listW = layout.rosterListRect.w - (needsScroll ? kScrollbarWidth : 0);

		SDL_Rect listClip { layout.rosterListRect.x, layout.rosterListRect.y, listW, layout.rosterListRect.h };
		SDL_RenderSetClipRect(r, &listClip);

		int curY = layout.rosterListRect.y + 4 - state.rosterScrollOffset;
		for (const LobbyPlayer &p : players) {
			SDL_Rect rowRect { layout.rosterListRect.x + 4, curY, std::max(20, listW - 8), rowH };
			const bool visible = (rowRect.y + rowRect.h >= listClip.y) && (rowRect.y <= listClip.y + listClip.h);
			if (visible) {
				const bool isSelected = (state.selectedPlayer == p.name);
				const bool hovered = !inputBlocked && PointInRect(mouseX, mouseY, rowRect) && PointInRect(mouseX, mouseY, listClip);

				if (isSelected) {
					FillRect(r, rowRect, LobbyPalette::BgSurfaceActive);
					DrawRectBorder(r, rowRect, LobbyPalette::BorderGold, 1);
				} else if (hovered) {
					FillRect(r, rowRect, LobbyPalette::BgChrome);
					DrawRectBorder(r, rowRect, LobbyPalette::BorderBevelLo, 1);
				}

				const SDL_Color clsColor = ClassBadgeColor(p.cls);

				// Right-aligned level (+35% font, class squares removed)
				const int lvlRightX = rowRect.x + 7 + 30;
				fonts.DrawTextRightVertCentered(rosterLvlFs, lvlRightX, rowRect, std::to_string(p.level), LobbyPalette::TextMuted, false);

				// Ping Meter on far right (offline preview only; live server roster has ping == 0)
				int rightLimitX = rowRect.x + rowRect.w - 7;
				if (p.ping > 0) {
					const int pingBottomY = rowRect.y + (rowRect.h + 12) / 2;
					DrawPingMeter(r, rightLimitX, pingBottomY, p.ping);
					rightLimitX -= 20;
				}

				int nameX = lvlRightX + 8;

				// Torment Crown badge (diabloKillLevel >= 3)
				if (p.diabloKillLevel >= 3 && nameX + kTormentCrownW + 4 < rightLimitX) {
					DrawTormentCrown(r, nameX, rowRect.y + (rowRect.h - kTormentCrownH) / 2);
					nameX += kTormentCrownW + 4;
				}

				// Role Badge ([MOD] / [GM] / [ADMIN], +35% font)
				const char *roleTag = RoleBadgeLabel(p.roleBadge);
				if (roleTag[0] != '\0') {
					const int tagW = fonts.MeasureText(rosterBadgeFs, roleTag, true);
					if (nameX + tagW + 6 < rightLimitX) {
						fonts.DrawTextVertCentered(rosterBadgeFs, nameX, rowRect, roleTag, RoleBadgeColor(p.roleBadge), true);
						nameX += tagW + 5;
					}
				}

				// Player Name in class color (+35% font, ellipsized cleanly)
				const int nameMaxW = std::max(10, rightLimitX - nameX);
				const std::string displayName = fonts.Ellipsize(rosterNameFs, p.name, nameMaxW, p.isSelf);
				fonts.DrawTextVertCentered(rosterNameFs, nameX, rowRect, displayName, clsColor, p.isSelf);

				hit.rosterRows.push_back(RosterRowHit { p.name, rowRect });
			}
			curY += rowH + rowGap;
		}

		SDL_RenderSetClipRect(r, nullptr);

		if (needsScroll) {
			SDL_Rect track { layout.rosterListRect.x + listW, layout.rosterListRect.y, kScrollbarWidth, layout.rosterListRect.h };
			DrawScrollbar(r, track, state.rosterScrollOffset, totalH, viewH);
		}
	}

	// Footer (+50% Target font, no region tag)
	FillRect(r, layout.rosterFooterRect, LobbyPalette::BgChrome);
	SetColor(r, LobbyPalette::BorderIron);
	SDL_RenderDrawLine(r, layout.rosterFooterRect.x, layout.rosterFooterRect.y,
	    layout.rosterFooterRect.x + layout.rosterFooterRect.w - 1, layout.rosterFooterRect.y);

	const int targetMaxW = std::max(20, layout.rosterFooterRect.w - 16);
	const std::string targetStr = state.selectedPlayer.empty() ? "Target: None" : ("Target: " + state.selectedPlayer);
	fonts.DrawTextVertCentered(rosterFooterFs, layout.rosterFooterRect.x + 8, layout.rosterFooterRect,
	    fonts.Ellipsize(rosterFooterFs, targetStr, targetMaxW), LobbyPalette::TextMuted, false);
}

void RenderBottomBar(
    SDL_Renderer *r,
    LobbyFontCache &fonts,
    DiabloFontCache &diabloFonts,
    const LobbyLayout &layout,
    const LobbyState &state,
    int mouseX,
    int mouseY,
    bool inputBlocked)
{
	const std::string placeholder = "Message #" + state.activeChannel + " - or /w <player> <msg>, /me, /clear, /help";
	const SDL_Color chatInputColor = IsWhisperChatInput(state.chatInputText)
	    ? LobbyPalette::ChatWhisper
	    : LobbyPalette::TextPrimary;
	RenderTextInputBox(
	    r, fonts, layout.chatInputRect, state.chatInputText, placeholder,
	    layout.fsChat, state.focus == LobbyFocusField::ChatInput, false, state.caretResetTick,
	    state.inputAllSelected, state.inputCaret, state.inputSelAnchor, chatInputColor);

	const bool hoverSend = !inputBlocked && PointInRect(mouseX, mouseY, layout.btnSendRect);
	const bool hoverWhisper = !inputBlocked && PointInRect(mouseX, mouseY, layout.btnWhisperRect);

	const int diabloActionFs = std::max(layout.fsHeader + 1, 18);
	RenderFlatButton(r, fonts, &diabloFonts, layout.btnSendRect, "Send", diabloActionFs, FlatBtnStyle::Standard, hoverSend, false, true);
	RenderFlatButton(r, fonts, &diabloFonts, layout.btnWhisperRect, "Whisper", diabloActionFs, FlatBtnStyle::Standard, hoverWhisper, false, true);
}

void RenderDrawerChannels(
    SDL_Renderer *r,
    LobbyFontCache &fonts,
    DiabloFontCache &diabloFonts,
    const LobbyLayout &layout,
    LobbyState &state,
    LobbyHitRegions &hit,
    const SDL_Rect &bodyRect,
    int mouseX,
    int mouseY,
    bool inputBlocked)
{
	const int padX = 16;
	const int padY = ClampRound(static_cast<float>(layout.viewportH) * 0.014f, 12, 18);
	const int gapY = ClampRound(static_cast<float>(layout.viewportH) * 0.014f, 10, 16);
	const int inputH = ClampRound(static_cast<float>(layout.viewportH) * 0.044f, 38, 46);
	const int x = bodyRect.x + padX;
	const int w = std::max(60, bodyRect.w - padX * 2);
	int curY = bodyRect.y + padY;

	// Join Custom Channel group
	fonts.DrawText(layout.fsSmall, x, curY, "JOIN CUSTOM CHANNEL", LobbyPalette::TextMuted, true);
	curY += fonts.GetLineHeight(layout.fsSmall) + 6;

	const int joinBtnW = 96;
	hit.chCustomInputRect = SDL_Rect { x, curY, std::max(40, w - joinBtnW - 8), inputH };
	hit.chJoinBtnRect = SDL_Rect { x + w - joinBtnW, curY, joinBtnW, inputH };

	RenderTextInputBox(r, fonts, hit.chCustomInputRect, state.customChannelInputText,
	    state.isClosedRealmLive ? "General, Trade, LFG, or Torment" : "Channel name (e.g. Guild-Ashen)",
	    layout.fsUi, state.focus == LobbyFocusField::ChannelsCustomInput, false, state.caretResetTick,
	    state.inputAllSelected, state.inputCaret, state.inputSelAnchor);
	RenderFlatButton(r, fonts, &diabloFonts, hit.chJoinBtnRect, "Join", layout.fsHeader, FlatBtnStyle::Gold,
	    !inputBlocked && PointInRect(mouseX, mouseY, hit.chJoinBtnRect), false, true);
	curY += inputH + 6;

	if (!state.channelError.empty()) {
		fonts.DrawText(layout.fsSmall, x, curY, fonts.Ellipsize(layout.fsSmall, state.channelError, w), LobbyPalette::ChatError, false);
	}
	curY += fonts.GetLineHeight(layout.fsSmall) + gapY;

	// Preset Channels label
	fonts.DrawText(layout.fsSmall, x, curY, "REALM CHANNELS", LobbyPalette::TextMuted, true);
	curY += fonts.GetLineHeight(layout.fsSmall) + 6;

	// Preset Channels box
	const int boxH = std::max(80, (bodyRect.y + bodyRect.h - padY) - curY);
	hit.chListBoxRect = SDL_Rect { x, curY, w, boxH };
	FillRect(r, hit.chListBoxRect, LobbyPalette::BgWell);
	DrawRectBorder(r, hit.chListBoxRect, LobbyPalette::BorderIron, 2);

	const int itemH = fonts.GetLineHeight(layout.fsUi) + fonts.GetLineHeight(layout.fsSmall) + 18;
	const int itemGap = 6;
	const int totalH = static_cast<int>(state.presetChannels.size()) * (itemH + itemGap) + 12;
	const int viewH = std::max(20, boxH - 4);
	hit.presetContentHeight = totalH;
	hit.presetViewHeight = viewH;

	const int maxScroll = std::max(0, totalH - viewH);
	state.presetListScrollOffset = ClampInt(state.presetListScrollOffset, 0, maxScroll);
	const bool needsScroll = totalH > viewH;
	const int innerW = hit.chListBoxRect.w - 4 - (needsScroll ? kScrollbarWidth : 0);

	SDL_Rect listClip { hit.chListBoxRect.x + 2, hit.chListBoxRect.y + 2, innerW, viewH };
	SDL_Rect effectiveListClip {};
	const bool hasListClip = (SDL_IntersectRect(&layout.workspaceRect, &listClip, &effectiveListClip) == SDL_TRUE && effectiveListClip.w > 0 && effectiveListClip.h > 0);
	if (hasListClip) {
		SDL_RenderSetClipRect(r, &effectiveListClip);

	int itemY = hit.chListBoxRect.y + 8 - state.presetListScrollOffset;
	for (const LobbyPresetChannel &pc : state.presetChannels) {
		SDL_Rect itemRect { hit.chListBoxRect.x + 8, itemY, std::max(40, innerW - 12), itemH };
		const bool hovered = !inputBlocked && PointInRect(mouseX, mouseY, itemRect) && PointInRect(mouseX, mouseY, listClip);

		FillRect(r, itemRect, hovered ? LobbyPalette::BgSurface : LobbyPalette::BgChrome);
		DrawRectBorder(r, itemRect, hovered ? LobbyPalette::BorderGold : LobbyPalette::BorderIron, 1);

		const auto chIt = state.channels.find(pc.id);
		const size_t onlineCount = (chIt != state.channels.end())
		    ? std::max<size_t>(chIt->second.totalOccupants, chIt->second.players.size())
		    : 0;
		const bool isOpen = std::find(state.openTabs.begin(), state.openTabs.end(), pc.id) != state.openTabs.end();

		const std::string onlineStr = (onlineCount > 0 || !state.isClosedRealmLive)
		    ? (std::to_string(onlineCount) + " online")
		    : "Click to join";
		const int onlineW = fonts.MeasureText(layout.fsTiny, onlineStr);
		int rightCursor = itemRect.x + itemRect.w - 10;
		fonts.DrawTextRightVertCentered(layout.fsTiny, rightCursor, itemRect, onlineStr, LobbyPalette::TextMuted, false);
		rightCursor -= onlineW + 8;

		if (isOpen) {
			const int badgeW = fonts.MeasureText(layout.fsTiny, "OPEN") + 12;
			const int badgeH = fonts.GetLineHeight(layout.fsTiny) + 4;
			SDL_Rect openBadge { rightCursor - badgeW, itemRect.y + (itemRect.h - badgeH) / 2, badgeW, badgeH };
			DrawRectBorder(r, openBadge, LobbyPalette::PingGood, 1);
			fonts.DrawTextCentered(layout.fsTiny, openBadge, "OPEN", LobbyPalette::PingGood, false);
			rightCursor -= badgeW + 8;
		}

		const int leftMaxW = std::max(40, rightCursor - (itemRect.x + 10));
		fonts.DrawText(layout.fsUi, itemRect.x + 10, itemRect.y + 7,
		    fonts.Ellipsize(layout.fsUi, "#" + pc.id, leftMaxW, true), LobbyPalette::TextPrimary, true);
		fonts.DrawText(layout.fsSmall, itemRect.x + 10, itemRect.y + 9 + fonts.GetLineHeight(layout.fsUi),
		    fonts.Ellipsize(layout.fsSmall, pc.desc, leftMaxW), LobbyPalette::TextMuted, false);

		hit.presetItems.push_back(PresetChannelHit { pc.id, itemRect });
		itemY += itemH + itemGap;
	}
	}

	SDL_RenderSetClipRect(r, &layout.workspaceRect);

	if (needsScroll) {
		SDL_Rect track { hit.chListBoxRect.x + 2 + innerW, hit.chListBoxRect.y + 2, kScrollbarWidth, viewH };
		DrawScrollbar(r, track, state.presetListScrollOffset, totalH, viewH);
	}
}

void RenderDrawerCreate(
    SDL_Renderer *r,
    LobbyFontCache &fonts,
    DiabloFontCache &diabloFonts,
    const LobbyLayout &layout,
    const LobbyState &state,
    LobbyHitRegions &hit,
    const SDL_Rect &bodyRect,
    const SDL_Rect &footerRect,
    int mouseX,
    int mouseY,
    bool inputBlocked)
{
	const int padX = 16;
	const int padY = ClampRound(static_cast<float>(layout.viewportH) * 0.014f, 12, 18);
	const int gapY = ClampRound(static_cast<float>(layout.viewportH) * 0.015f, 12, 18);
	const int inputH = ClampRound(static_cast<float>(layout.viewportH) * 0.044f, 38, 46);
	const int selH = ClampRound(static_cast<float>(layout.viewportH) * 0.042f, 36, 44);
	const int x = bodyRect.x + padX;
	const int w = std::max(60, bodyRect.w - padX * 2);
	int curY = bodyRect.y + padY;

	// Game Name + Random Game Name Generator Button
	fonts.DrawText(layout.fsSmall, x, curY, "GAME NAME *", LobbyPalette::TextMuted, true);
	curY += fonts.GetLineHeight(layout.fsSmall) + 6;
	const int randomBtnW = 92;
	hit.cgNameInputRect = SDL_Rect { x, curY, std::max(60, w - randomBtnW - 8), inputH };
	hit.cgRandomBtnRect = SDL_Rect { x + w - randomBtnW, curY, randomBtnW, inputH };
	RenderTextInputBox(r, fonts, hit.cgNameInputRect, state.createNameText,
	    "e.g. Infernal Torment 42", layout.fsUi, state.focus == LobbyFocusField::CreateNameInput, false, state.caretResetTick,
	    state.inputAllSelected, state.inputCaret, state.inputSelAnchor);
	RenderFlatButton(r, fonts, &diabloFonts, hit.cgRandomBtnRect, "Random", layout.fsSmall + 1, FlatBtnStyle::Standard,
	    !inputBlocked && PointInRect(mouseX, mouseY, hit.cgRandomBtnRect), false, true);
	curY += inputH + gapY;

	// Password
	fonts.DrawText(layout.fsSmall, x, curY, "PASSWORD (OPTIONAL)", LobbyPalette::TextMuted, true);
	curY += fonts.GetLineHeight(layout.fsSmall) + 6;
	hit.cgPassInputRect = SDL_Rect { x, curY, w, inputH };
	RenderTextInputBox(r, fonts, hit.cgPassInputRect, state.createPassText,
	    "Leave blank for public", layout.fsUi, state.focus == LobbyFocusField::CreatePassInput, true, state.caretResetTick,
	    state.inputAllSelected, state.inputCaret, state.inputSelAnchor);
	curY += inputH + gapY;

	// Difficulty Selector
	fonts.DrawText(layout.fsSmall, x, curY, "DIFFICULTY", LobbyPalette::TextMuted, true);
	curY += fonts.GetLineHeight(layout.fsSmall) + 6;
	static constexpr std::array<const char *, 4> kDiffs = { "Normal", "Nightmare", "Hell", "Torment" };
	const int diffGap = 6;
	const int diffBtnW = (w - diffGap * 3) / 4;
	for (size_t i = 0; i < 4; ++i) {
		const int bx = x + static_cast<int>(i) * (diffBtnW + diffGap);
		const int bw = (i == 3) ? (x + w - bx) : diffBtnW;
		hit.cgDiffBtns[i] = SDL_Rect { bx, curY, bw, selH };
		const bool selected = (state.createDifficulty == kDiffs[i]);
		const bool hovered = !inputBlocked && PointInRect(mouseX, mouseY, hit.cgDiffBtns[i]);

		SDL_Color bg = hovered ? LobbyPalette::BgSurfaceHover : LobbyPalette::BgSurface;
		SDL_Color fg = hovered ? LobbyPalette::TextPrimary : LobbyPalette::TextMuted;
		SDL_Color border = LobbyPalette::BorderIron;
		int borderThick = 1;

		if (selected) {
			borderThick = 2;
			if (std::string(kDiffs[i]) == "Torment") {
				bg = LobbyPalette::TormentSelectedBg;
				fg = LobbyPalette::TormentSelectedText;
				border = LobbyPalette::BorderCrimson;
			} else {
				bg = LobbyPalette::BgSurfaceActive;
				fg = LobbyPalette::TextGold;
				border = LobbyPalette::BorderGold;
			}
		}

		FillRect(r, hit.cgDiffBtns[i], bg);
		DrawRectBorder(r, hit.cgDiffBtns[i], border, borderThick);
		diabloFonts.DrawCentered(fonts, hit.cgDiffBtns[i], layout.fsSmall + 1, kDiffs[i], fg, /*dropShadow=*/true);
	}
	curY += selH + gapY;

	// Max Players Selector
	fonts.DrawText(layout.fsSmall, x, curY, "MAX PLAYERS", LobbyPalette::TextMuted, true);
	curY += fonts.GetLineHeight(layout.fsSmall) + 6;
	static constexpr std::array<int, 3> kMaxPlayers = { 2, 3, 4 };
	const int plrGap = 6;
	const int plrBtnW = (w - plrGap * 2) / 3;
	for (size_t i = 0; i < 3; ++i) {
		const int bx = x + static_cast<int>(i) * (plrBtnW + plrGap);
		const int bw = (i == 2) ? (x + w - bx) : plrBtnW;
		hit.cgPlayerBtns[i] = SDL_Rect { bx, curY, bw, selH };
		const bool selected = (state.createMaxPlayers == kMaxPlayers[i]);
		const bool hovered = !inputBlocked && PointInRect(mouseX, mouseY, hit.cgPlayerBtns[i]);

		FillRect(r, hit.cgPlayerBtns[i],
		    selected ? LobbyPalette::BgSurfaceActive : (hovered ? LobbyPalette::BgSurfaceHover : LobbyPalette::BgSurface));
		DrawRectBorder(r, hit.cgPlayerBtns[i], selected ? LobbyPalette::BorderGold : LobbyPalette::BorderIron, selected ? 2 : 1);
		diabloFonts.DrawCentered(fonts, hit.cgPlayerBtns[i], layout.fsSmall + 1, std::to_string(kMaxPlayers[i]) + " Players",
		    selected ? LobbyPalette::TextGold : (hovered ? LobbyPalette::TextPrimary : LobbyPalette::TextMuted), /*dropShadow=*/true);
	}
	curY += selH + gapY;

	if (!state.createError.empty()) {
		fonts.DrawText(layout.fsSmall, x, curY, fonts.Ellipsize(layout.fsSmall, state.createError, w), LobbyPalette::ChatError, false);
	}

	// Footer: Cancel + Create Game (Diablo font)
	FillRect(r, footerRect, LobbyPalette::BgApp);
	FillRect(r, SDL_Rect { footerRect.x, footerRect.y, footerRect.w, 2 }, LobbyPalette::BorderIron);

	const int btnH = 40;
	const int btnY = footerRect.y + (footerRect.h - btnH) / 2;
	const int submitW = 166;
	const int cancelW = 108;
	hit.cgSubmitBtnRect = SDL_Rect { footerRect.x + footerRect.w - 16 - submitW, btnY, submitW, btnH };
	hit.cgCancelBtnRect = SDL_Rect { hit.cgSubmitBtnRect.x - 10 - cancelW, btnY, cancelW, btnH };

	RenderFlatButton(r, fonts, &diabloFonts, hit.cgCancelBtnRect, "Cancel", layout.fsHeader, FlatBtnStyle::Standard,
	    !inputBlocked && PointInRect(mouseX, mouseY, hit.cgCancelBtnRect), false, true);
	RenderFlatButton(r, fonts, &diabloFonts, hit.cgSubmitBtnRect, "Create Game", layout.fsHeader, FlatBtnStyle::Gold,
	    !inputBlocked && PointInRect(mouseX, mouseY, hit.cgSubmitBtnRect), false, true);
}

void RenderDrawerJoin(
    SDL_Renderer *r,
    LobbyFontCache &fonts,
    DiabloFontCache &diabloFonts,
    const LobbyLayout &layout,
    LobbyState &state,
    LobbyHitRegions &hit,
    const SDL_Rect &bodyRect,
    int mouseX,
    int mouseY,
    bool inputBlocked)
{
	const int padX = 16;
	const int padY = ClampRound(static_cast<float>(layout.viewportH) * 0.014f, 12, 18);
	const int gapY = ClampRound(static_cast<float>(layout.viewportH) * 0.013f, 10, 16);
	const int inputH = ClampRound(static_cast<float>(layout.viewportH) * 0.044f, 38, 46);
	const int x = bodyRect.x + padX;
	const int w = std::max(60, bodyRect.w - padX * 2);

	// Top: Filter input + Refresh button
	int topY = bodyRect.y + padY;
	const int refreshW = 92;
	hit.joinFilterInputRect = SDL_Rect { x, topY, std::max(60, w - refreshW - 8), inputH };
	hit.joinRefreshBtnRect = SDL_Rect { x + w - refreshW, topY, refreshW, inputH };
	RenderTextInputBox(r, fonts, hit.joinFilterInputRect, state.joinFilterText,
	    "Filter by game name or difficulty...", layout.fsUi, state.focus == LobbyFocusField::JoinFilterInput, false, state.caretResetTick,
	    state.inputAllSelected, state.inputCaret, state.inputSelAnchor);
	RenderFlatButton(r, fonts, &diabloFonts, hit.joinRefreshBtnRect, "Refresh", layout.fsSmall + 1, FlatBtnStyle::Standard,
	    !inputBlocked && PointInRect(mouseX, mouseY, hit.joinRefreshBtnRect), false, true);
	topY += inputH + gapY;

	// Bottom: Password + Join Selected + Error
	const int errH = fonts.GetLineHeight(layout.fsSmall) + 4;
	const int passLabelH = fonts.GetLineHeight(layout.fsSmall) + 6;
	const int bottomBlockH = passLabelH + inputH + 4 + errH;
	const int bottomY = bodyRect.y + bodyRect.h - padY - bottomBlockH;

	fonts.DrawText(layout.fsSmall, x, bottomY, "GAME PASSWORD (IF LOCKED)", LobbyPalette::TextMuted, true);
	const int passRowY = bottomY + passLabelH;
	const int joinBtnW = 162;
	hit.joinPassInputRect = SDL_Rect { x, passRowY, std::max(40, w - joinBtnW - 8), inputH };
	hit.joinSubmitBtnRect = SDL_Rect { x + w - joinBtnW, passRowY, joinBtnW, inputH };

	RenderTextInputBox(r, fonts, hit.joinPassInputRect, state.joinPassText,
	    "Optional password...", layout.fsUi, state.focus == LobbyFocusField::JoinPassInput, true, state.caretResetTick,
	    state.inputAllSelected, state.inputCaret, state.inputSelAnchor);
	RenderFlatButton(r, fonts, &diabloFonts, hit.joinSubmitBtnRect, "Join Selected", layout.fsHeader, FlatBtnStyle::Gold,
	    !inputBlocked && PointInRect(mouseX, mouseY, hit.joinSubmitBtnRect), false, true);

	if (!state.joinError.empty()) {
		fonts.DrawText(layout.fsSmall, x, passRowY + inputH + 4,
		    fonts.Ellipsize(layout.fsSmall, state.joinError, w), LobbyPalette::ChatError, false);
	}

	// Middle: Scrollable Game Table
	const int tableH = std::max(100, bottomY - gapY - topY);
	hit.joinTableBoxRect = SDL_Rect { x, topY, w, tableH };
	FillRect(r, hit.joinTableBoxRect, LobbyPalette::BgWell);
	DrawRectBorder(r, hit.joinTableBoxRect, LobbyPalette::BorderIron, 2);

	const int theadH = fonts.GetLineHeight(layout.fsTiny) + 16;
	SDL_Rect theadRect { x + 2, topY + 2, w - 4, theadH };
	FillRect(r, theadRect, LobbyPalette::BgChrome);
	FillRect(r, SDL_Rect { theadRect.x, theadRect.y + theadRect.h - 2, theadRect.w, 2 }, LobbyPalette::BorderIron);

	const std::string q = ToLowerAscii(TrimAscii(state.joinFilterText));
	std::vector<const LobbyGame *> filtered;
	for (const LobbyGame &g : state.games) {
		if (q.empty() || ToLowerAscii(g.name).find(q) != std::string::npos || ToLowerAscii(g.difficulty).find(q) != std::string::npos) {
			filtered.push_back(&g);
		}
	}

	if (!filtered.empty()) {
		const bool selInFiltered = std::any_of(filtered.begin(), filtered.end(), [&](const LobbyGame *g) {
			return g->id == state.selectedGameId;
		});
		if (!selInFiltered)
			state.selectedGameId = filtered.front()->id;
	}

	const int rowH = std::max(34, fonts.GetLineHeight(layout.fsSmall) + 14);
	const int bodyY = theadRect.y + theadRect.h;
	const int bodyH = std::max(20, (topY + tableH - 2) - bodyY);
	const int totalH = static_cast<int>(filtered.size()) * rowH;
	hit.joinContentHeight = totalH;
	hit.joinViewHeight = bodyH;

	const int maxScroll = std::max(0, totalH - bodyH);
	state.joinTableScrollOffset = ClampInt(state.joinTableScrollOffset, 0, maxScroll);
	const bool needsScroll = totalH > bodyH;
	const int innerW = (w - 4) - (needsScroll ? kScrollbarWidth : 0);

	const int colNameX = theadRect.x + 8;
	const int colPingW = 50;
	const int colPlrW = 72;
	const int colDiffW = 102;
	const int colPingRight = theadRect.x + innerW - 8;
	const int colPlrX = colPingRight - colPingW - colPlrW;
	const int colDiffX = colPlrX - colDiffW;
	const int colNameW = std::max(60, colDiffX - colNameX - 8);

	fonts.DrawTextVertCentered(layout.fsTiny, colNameX, theadRect, "GAME NAME", LobbyPalette::TextMuted, true);
	fonts.DrawTextVertCentered(layout.fsTiny, colDiffX, theadRect, "DIFFICULTY", LobbyPalette::TextMuted, true);
	fonts.DrawTextVertCentered(layout.fsTiny, colPlrX, theadRect, "PLAYERS", LobbyPalette::TextMuted, true);
	fonts.DrawTextRightVertCentered(layout.fsTiny, colPingRight, theadRect, "PING", LobbyPalette::TextMuted, true);

	hit.joinTableBodyRect = SDL_Rect { theadRect.x, bodyY, innerW, bodyH };
	SDL_Rect effectiveTableClip {};
	const bool hasTableClip = (SDL_IntersectRect(&layout.workspaceRect, &hit.joinTableBodyRect, &effectiveTableClip) == SDL_TRUE && effectiveTableClip.w > 0 && effectiveTableClip.h > 0);
	if (hasTableClip) {
		SDL_RenderSetClipRect(r, &effectiveTableClip);

	if (filtered.empty()) {
		SDL_Rect emptyRect { theadRect.x, bodyY + 18, innerW, 32 };
		fonts.DrawTextCentered(layout.fsSmall, emptyRect,
		    state.isClosedRealmLive ? "No active games on realm. Create one!" : "No matching games found.",
		    LobbyPalette::TextDim, false);
	} else {
		int curY = bodyY - state.joinTableScrollOffset;
		for (const LobbyGame *g : filtered) {
			SDL_Rect rowRect { theadRect.x, curY, innerW, rowH };
			const bool visible = (rowRect.y + rowRect.h >= bodyY) && (rowRect.y <= bodyY + bodyH);
			if (visible) {
				const bool selected = (g->id == state.selectedGameId);
				const bool hovered = !inputBlocked && PointInRect(mouseX, mouseY, rowRect) && PointInRect(mouseX, mouseY, hit.joinTableBodyRect);
				if (selected) {
					FillRect(r, rowRect, LobbyPalette::BgSurfaceActive);
				} else if (hovered) {
					FillRect(r, rowRect, LobbyPalette::BgChrome);
				}
				SetColor(r, LobbyPalette::BgChrome);
				SDL_RenderDrawLine(r, rowRect.x, rowRect.y + rowRect.h - 1, rowRect.x + rowRect.w - 1, rowRect.y + rowRect.h - 1);

				int nameDrawX = colNameX;
				int availNameW = colNameW;
				if (g->locked) {
					const int lockW = fonts.MeasureText(layout.fsTiny, "LOCK") + 10;
					const int lockH = fonts.GetLineHeight(layout.fsTiny) + 2;
					SDL_Rect lockRect { nameDrawX, rowRect.y + (rowRect.h - lockH) / 2, lockW, lockH };
					DrawRectBorder(r, lockRect, LobbyPalette::BorderGold, 1);
					fonts.DrawTextCentered(layout.fsTiny, lockRect, "LOCK", LobbyPalette::BorderGold, false);
					nameDrawX += lockW + 6;
					availNameW = std::max(20, availNameW - lockW - 6);
				}
				fonts.DrawTextVertCentered(layout.fsSmall, nameDrawX, rowRect,
				    fonts.Ellipsize(layout.fsSmall, g->name, availNameW), LobbyPalette::TextPrimary, false);

				fonts.DrawTextVertCentered(layout.fsSmall, colDiffX, rowRect, g->difficulty,
				    DifficultyColor(g->difficulty), g->difficulty == "Torment");

				const std::string plrStr = std::to_string(g->players) + "/" + std::to_string(g->maxPlayers);
				fonts.DrawTextVertCentered(layout.fsSmall, colPlrX, rowRect, plrStr, LobbyPalette::TextPrimary, false);

				DrawPingMeter(r, colPingRight, rowRect.y + (rowRect.h + 12) / 2, g->ping);
				hit.gameRows.push_back(GameRowHit { g->id, rowRect });
			}
			curY += rowH;
		}
	}
	}

	SDL_RenderSetClipRect(r, &layout.workspaceRect);

	if (needsScroll) {
		SDL_Rect track { theadRect.x + innerW, bodyY, kScrollbarWidth, bodyH };
		DrawScrollbar(r, track, state.joinTableScrollOffset, totalH, bodyH);
	}
}

void RenderDrawerFeedback(
    SDL_Renderer *r,
    LobbyFontCache &fonts,
    DiabloFontCache &diabloFonts,
    const LobbyLayout &layout,
    const LobbyState &state,
    LobbyHitRegions &hit,
    const SDL_Rect &bodyRect,
    const SDL_Rect &footerRect,
    int mouseX,
    int mouseY,
    bool inputBlocked)
{
	const int padX = 16;
	const int padY = ClampRound(static_cast<float>(layout.viewportH) * 0.014f, 12, 18);
	const int gapY = ClampRound(static_cast<float>(layout.viewportH) * 0.015f, 12, 18);
	const int selH = ClampRound(static_cast<float>(layout.viewportH) * 0.042f, 36, 44);
	const int x = bodyRect.x + padX;
	const int w = std::max(60, bodyRect.w - padX * 2);
	int curY = bodyRect.y + padY;

	fonts.DrawText(layout.fsSmall, x, curY, "CATEGORY", LobbyPalette::TextMuted, true);
	curY += fonts.GetLineHeight(layout.fsSmall) + 6;

	static constexpr std::array<const char *, 4> kCats = { "Bug", "Suggestion", "Balance", "Other" };
	const int catGap = 6;
	const int catBtnW = (w - catGap * 3) / 4;
	for (size_t i = 0; i < 4; ++i) {
		const int bx = x + static_cast<int>(i) * (catBtnW + catGap);
		const int bw = (i == 3) ? (x + w - bx) : catBtnW;
		hit.fbCatBtns[i] = SDL_Rect { bx, curY, bw, selH };
		const bool selected = (state.feedbackCategory == kCats[i]);
		const bool hovered = !inputBlocked && PointInRect(mouseX, mouseY, hit.fbCatBtns[i]);

		FillRect(r, hit.fbCatBtns[i],
		    selected ? LobbyPalette::BgSurfaceActive : (hovered ? LobbyPalette::BgSurfaceHover : LobbyPalette::BgSurface));
		DrawRectBorder(r, hit.fbCatBtns[i], selected ? LobbyPalette::BorderGold : LobbyPalette::BorderIron, selected ? 2 : 1);
		diabloFonts.DrawCentered(fonts, hit.fbCatBtns[i], layout.fsSmall + 1, kCats[i],
		    selected ? LobbyPalette::TextGold : (hovered ? LobbyPalette::TextPrimary : LobbyPalette::TextMuted), /*dropShadow=*/true);
	}
	curY += selH + gapY;

	fonts.DrawText(layout.fsSmall, x, curY, "FEEDBACK MESSAGE *", LobbyPalette::TextMuted, true);
	const size_t maxFbChars = state.isClosedRealmLive ? 140U : 300U;
	const std::string countStr = std::to_string(state.feedbackText.size()) + "/" + std::to_string(maxFbChars);
	const int countW = fonts.MeasureText(layout.fsTiny, countStr);
	fonts.DrawText(layout.fsTiny, x + w - countW, curY + 1, countStr, LobbyPalette::TextDim, false);
	curY += fonts.GetLineHeight(layout.fsSmall) + 6;

	const int errH = fonts.GetLineHeight(layout.fsSmall) + 6;
	const int boxH = std::max(100, (bodyRect.y + bodyRect.h - padY - errH - 6) - curY);
	hit.fbInputRect = SDL_Rect { x, curY, w, boxH };
	const bool focused = (state.focus == LobbyFocusField::FeedbackInput);
	FillRect(r, hit.fbInputRect, LobbyPalette::BgWell);
	if (focused) {
		DrawRectBorder(r, hit.fbInputRect, LobbyPalette::BorderGold, 2);
	} else {
		DrawBevelIn(r, hit.fbInputRect);
	}

	SDL_Rect inner { hit.fbInputRect.x + 12, hit.fbInputRect.y + 10, std::max(20, hit.fbInputRect.w - 24), std::max(20, hit.fbInputRect.h - 20) };
	SDL_Rect effectiveInner {};
	const bool hasInnerClip = (SDL_IntersectRect(&layout.workspaceRect, &inner, &effectiveInner) == SDL_TRUE && effectiveInner.w > 0 && effectiveInner.h > 0);
	if (hasInnerClip) {
		SDL_RenderSetClipRect(r, &effectiveInner);
	const int lineH = static_cast<int>(std::ceil(static_cast<float>(fonts.GetLineHeight(layout.fsUi)) * 1.2f));
	if (state.feedbackText.empty()) {
		const auto phLines = fonts.WrapText(layout.fsUi, "Describe a bug, UI issue, or suggestion for eternal.monster...", inner.w);
		for (size_t i = 0; i < phLines.size(); ++i) {
			fonts.DrawText(layout.fsUi, inner.x, inner.y + static_cast<int>(i) * lineH, phLines[i], LobbyPalette::TextDim, false);
		}
		if (focused && (((SDL_GetTicks() - state.caretResetTick) / 530) % 2) == 0) {
			FillRect(r, SDL_Rect { inner.x, inner.y, 1, layout.fsUi + 2 }, LobbyPalette::TextGold);
		}
	} else {
		const auto lines = fonts.WrapText(layout.fsUi, state.feedbackText, inner.w);
		for (size_t i = 0; i < lines.size(); ++i) {
			const int ly = inner.y + static_cast<int>(i) * lineH;
			if (focused && state.inputAllSelected) {
				const int lw = fonts.MeasureText(layout.fsUi, lines[i]);
				FillRect(r, SDL_Rect { inner.x - 2, ly - 1, lw + 4, lineH }, SDL_Color { 0x4A, 0x3D, 0x22, 0xFF });
			}
			fonts.DrawText(layout.fsUi, inner.x, ly, lines[i], LobbyPalette::TextPrimary, false);
		}
		if (focused && !state.inputAllSelected && (((SDL_GetTicks() - state.caretResetTick) / 530) % 2) == 0) {
			const int lastLineY = inner.y + static_cast<int>(lines.size() - 1) * lineH;
			const int lastLineW = fonts.MeasureText(layout.fsUi, lines.back());
			FillRect(r, SDL_Rect { inner.x + lastLineW + 1, lastLineY, 1, layout.fsUi + 2 }, LobbyPalette::TextGold);
		}
	}
	}
	SDL_RenderSetClipRect(r, &layout.workspaceRect);

	if (!state.feedbackError.empty()) {
		fonts.DrawText(layout.fsSmall, x, hit.fbInputRect.y + hit.fbInputRect.h + 6,
		    fonts.Ellipsize(layout.fsSmall, state.feedbackError, w), LobbyPalette::ChatError, false);
	}

	// Footer: Cancel + Send Feedback (Diablo font)
	FillRect(r, footerRect, LobbyPalette::BgApp);
	FillRect(r, SDL_Rect { footerRect.x, footerRect.y, footerRect.w, 2 }, LobbyPalette::BorderIron);

	const int btnH = 40;
	const int btnY = footerRect.y + (footerRect.h - btnH) / 2;
	const int submitW = 180;
	const int cancelW = 108;
	hit.fbSubmitBtnRect = SDL_Rect { footerRect.x + footerRect.w - 16 - submitW, btnY, submitW, btnH };
	hit.fbCancelBtnRect = SDL_Rect { hit.fbSubmitBtnRect.x - 10 - cancelW, btnY, cancelW, btnH };

	RenderFlatButton(r, fonts, &diabloFonts, hit.fbCancelBtnRect, "Cancel", layout.fsHeader, FlatBtnStyle::Standard,
	    !inputBlocked && PointInRect(mouseX, mouseY, hit.fbCancelBtnRect), false, true);
	RenderFlatButton(r, fonts, &diabloFonts, hit.fbSubmitBtnRect, "Send Feedback", layout.fsHeader, FlatBtnStyle::Gold,
	    !inputBlocked && PointInRect(mouseX, mouseY, hit.fbSubmitBtnRect), false, true);
}

void RenderDrawerOverlay(
    SDL_Renderer *r,
    LobbyFontCache &fonts,
    DiabloFontCache &diabloFonts,
    const LobbyLayout &layout,
    LobbyState &state,
    LobbyHitRegions &hit,
    int mouseX,
    int mouseY,
    bool inputBlocked)
{
	if (state.drawerSlideProgress <= 0.001f || state.renderedDrawer == LobbyDrawerType::None)
		return;

	SDL_RenderSetClipRect(r, &layout.workspaceRect);

	SDL_Color dim = LobbyPalette::BgBackdrop;
	dim.a = static_cast<Uint8>(std::lround(static_cast<float>(LobbyPalette::BgBackdrop.a) * state.drawerSlideProgress));
	SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
	FillRect(r, layout.workspaceRect, dim);
	SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);

	const int drawerW = layout.drawerOpenRect.w;
	const int slideOffset = static_cast<int>(std::lround((1.0f - state.drawerSlideProgress) * static_cast<float>(drawerW + 6)));
	SDL_Rect drawerRect {
		layout.drawerOpenRect.x - slideOffset,
		layout.drawerOpenRect.y,
		drawerW,
		layout.drawerOpenRect.h
	};
	hit.drawerRect = drawerRect;

	FillRect(r, drawerRect, LobbyPalette::BgChrome);
	DrawRectBorder(r, drawerRect, LobbyPalette::BorderIron, 2);
	FillRect(r, SDL_Rect { drawerRect.x + drawerRect.w - 2, drawerRect.y, 2, drawerRect.h }, LobbyPalette::BorderGold);

	// Drawer Header (Diablo Exocet Headline)
	const int headerPadY = ClampRound(static_cast<float>(layout.viewportH) * 0.013f, 10, 16);
	const int headerH = std::max(50, fonts.GetLineHeight(layout.fsDrawerTitle) + headerPadY * 2);
	SDL_Rect headerRect { drawerRect.x + 2, drawerRect.y + 2, drawerRect.w - 4, headerH };
	FillRect(r, headerRect, LobbyPalette::BgApp);
	FillRect(r, SDL_Rect { headerRect.x, headerRect.y + headerRect.h - 2, headerRect.w, 2 }, LobbyPalette::BorderIron);

	std::string title;
	if (state.renderedDrawer == LobbyDrawerType::Channels)
		title = "Realm Channels";
	else if (state.renderedDrawer == LobbyDrawerType::Create)
		title = "Create Game";
	else if (state.renderedDrawer == LobbyDrawerType::Join)
		title = "Join Game";
	else if (state.renderedDrawer == LobbyDrawerType::Feedback)
		title = "Send Feedback";

	hit.drawerCloseRect = SDL_Rect { headerRect.x + headerRect.w - 14 - 32, headerRect.y + (headerRect.h - 32) / 2, 32, 32 };
	const int titleMaxW = std::max(60, hit.drawerCloseRect.x - (headerRect.x + 16) - 10);
	diabloFonts.DrawVertCenteredLeft(fonts, headerRect.x + 16, headerRect, titleMaxW, layout.fsDrawerTitle + 4, title, LobbyPalette::TextGold);

	const bool closeHover = !inputBlocked && PointInRect(mouseX, mouseY, hit.drawerCloseRect);
	FillRect(r, hit.drawerCloseRect, LobbyPalette::BgSurface);
	DrawRectBorder(r, hit.drawerCloseRect, closeHover ? LobbyPalette::BorderGold : LobbyPalette::BorderIron, 1);
	fonts.DrawTextCentered(layout.fsHeader, hit.drawerCloseRect, "x",
	    closeHover ? LobbyPalette::TextGold : LobbyPalette::TextPrimary, true);

	const bool hasFooter = (state.renderedDrawer == LobbyDrawerType::Create || state.renderedDrawer == LobbyDrawerType::Feedback);
	const int footerH = hasFooter ? 62 : 0;
	SDL_Rect footerRect { drawerRect.x + 2, drawerRect.y + drawerRect.h - 2 - footerH, drawerRect.w - 4, footerH };
	SDL_Rect bodyRect { drawerRect.x + 2, headerRect.y + headerRect.h, drawerRect.w - 4, std::max(20, footerRect.y - (headerRect.y + headerRect.h)) };

	if (state.renderedDrawer == LobbyDrawerType::Channels) {
		RenderDrawerChannels(r, fonts, diabloFonts, layout, state, hit, bodyRect, mouseX, mouseY, inputBlocked);
	} else if (state.renderedDrawer == LobbyDrawerType::Create) {
		RenderDrawerCreate(r, fonts, diabloFonts, layout, state, hit, bodyRect, footerRect, mouseX, mouseY, inputBlocked);
	} else if (state.renderedDrawer == LobbyDrawerType::Join) {
		RenderDrawerJoin(r, fonts, diabloFonts, layout, state, hit, bodyRect, mouseX, mouseY, inputBlocked);
	} else if (state.renderedDrawer == LobbyDrawerType::Feedback) {
		RenderDrawerFeedback(r, fonts, diabloFonts, layout, state, hit, bodyRect, footerRect, mouseX, mouseY, inputBlocked);
	}

	SDL_RenderSetClipRect(r, nullptr);
}

void RenderLobbyFrame(
    SDL_Renderer *r,
    LobbyFontCache &fonts,
    DiabloFontCache &diabloFonts,
    const LobbyAssets &assets,
    const LobbyLayout &layout,
    LobbyState &state,
    LobbyHitRegions &hit,
    int mouseX,
    int mouseY,
    uint8_t fadeOverlayAlpha = 0)
{
	hit.Reset();
	SDL_RenderSetClipRect(r, nullptr);
	SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
	SetColor(r, LobbyPalette::BgApp);
	SDL_RenderClear(r);

	const bool workspaceInputBlocked = (state.activeDrawer != LobbyDrawerType::None);

	// Draw Main Workspace first: Chat Panel, Roster Panel, Bottom Bar, then Tab Bar
	RenderChatPanel(r, fonts, assets, layout, state, hit, mouseX, mouseY, workspaceInputBlocked);
	RenderRosterPanel(r, fonts, diabloFonts, layout, state, hit, mouseX, mouseY, workspaceInputBlocked);
	RenderBottomBar(r, fonts, diabloFonts, layout, state, mouseX, mouseY, workspaceInputBlocked);
	RenderTabBar(r, fonts, layout, state, hit, mouseX, mouseY, false);

	// Draw Slide-In Drawer over workspace (clipped to workspaceRect)
	RenderDrawerOverlay(r, fonts, diabloFonts, layout, state, hit, mouseX, mouseY, false);

	// Draw Left Rail ON TOP of drawer so the drawer slides seamlessly from behind it
	RenderLeftRail(r, fonts, diabloFonts, assets, layout, state, mouseX, mouseY, false);

	// Classic Diablo menu fade-in overlay from black (returns to 0-GPU idle once alpha reaches 0)
	if (fadeOverlayAlpha > 0) {
		SDL_RenderSetClipRect(r, nullptr);
		SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
		SDL_SetRenderDrawColor(r, 0, 0, 0, fadeOverlayAlpha);
		SDL_RenderFillRect(r, &layout.rootRect);
	}

	SDL_RenderPresent(r);
}

// ============================================================================
// EVENT HANDLING
// ============================================================================

void MapWindowToRendererCoords(int &x, int &y, int vpW, int vpH)
{
	SDL_Window *wnd = ghMainWnd;
	if (wnd == nullptr)
		return;
	int winW = 0;
	int winH = 0;
	SDL_GetWindowSize(wnd, &winW, &winH);
	if (winW > 0 && winH > 0 && (winW != vpW || winH != vpH)) {
		x = static_cast<int>(std::lround(static_cast<float>(x) * (static_cast<float>(vpW) / static_cast<float>(winW))));
		y = static_cast<int>(std::lround(static_cast<float>(y) * (static_cast<float>(vpH) / static_cast<float>(winH))));
	}
}

void BeginSingleLineInputMouseDown(
    LobbyFontCache &fonts,
    LobbyState &state,
    LobbyFocusField targetField,
    const SDL_Rect &rect,
    const std::string &text,
    int fontSize,
    bool masked,
    int mx,
    uint8_t clicks,
    bool selectAllOnInitialFocus = false)
{
	const bool wasFocused = (state.focus == targetField);
	state.focus = targetField;
	const size_t prevCaret = wasFocused ? state.inputCaret : text.size();
	const size_t idx = HitTestSingleLineInputIndex(fonts, rect, text, fontSize, masked, prevCaret, mx);

	if (clicks >= 2 && !text.empty()) {
		state.inputSelAnchor = 0;
		state.inputCaret = text.size();
		state.inputAllSelected = true;
		state.draggingInputSel = false;
		state.dragSelectAllOnNoDrag = false;
	} else if (selectAllOnInitialFocus && !wasFocused && !text.empty()) {
		state.inputSelAnchor = 0;
		state.inputCaret = text.size();
		state.inputAllSelected = true;
		state.draggingInputSel = true;
		state.dragFocusField = targetField;
		state.dragStartX = mx;
		state.dragAnchorIndex = idx;
		state.dragSelectAllOnNoDrag = true;
	} else {
		state.inputCaret = idx;
		state.inputSelAnchor = idx;
		state.inputAllSelected = false;
		state.draggingInputSel = true;
		state.dragFocusField = targetField;
		state.dragStartX = mx;
		state.dragAnchorIndex = idx;
		state.dragSelectAllOnNoDrag = false;
	}
	state.caretResetTick = SDL_GetTicks();
}

void HandleMouseClick(
    int mx,
    int my,
    uint8_t clicks,
    LobbyFontCache &fonts,
    const LobbyLayout &layout,
    LobbyState &state,
    const LobbyHitRegions &hit,
    const LobbyCallbacks &callbacks)
{
	state.lastEscTick = 0;
	state.draggingInputSel = false;
	state.dragSelectAllOnNoDrag = false;
	const LobbyFocusField prevFocus = state.focus;
	state.inputAllSelected = false;

	// 1. Left Rail buttons (always accessible on top of drawers)
	if (PointInRect(mx, my, layout.btnRailChannels)) {
		SetDrawer(state, LobbyDrawerType::Channels, callbacks);
		return;
	}
	if (PointInRect(mx, my, layout.btnRailCreate)) {
		SetDrawer(state, LobbyDrawerType::Create, callbacks);
		return;
	}
	if (PointInRect(mx, my, layout.btnRailJoin)) {
		SetDrawer(state, LobbyDrawerType::Join, callbacks);
		return;
	}
	if (PointInRect(mx, my, layout.btnRailFeedback)) {
		SetDrawer(state, LobbyDrawerType::Feedback, callbacks);
		return;
	}
	if (PointInRect(mx, my, layout.btnRailSettings)) {
		state.openSettingsRequested = true;
		return;
	}
	if (PointInRect(mx, my, layout.btnRailQuit)) {
		// Immediate return to Character Select (no confirmation popup)
		state.exitReason = LobbyExitReason::CharacterSelect;
		state.shouldExit = true;
		if (callbacks.OnQuitLobby)
			callbacks.OnQuitLobby();
		return;
	}

	// 2. Active Drawer intercepts all clicks inside workspace
	if (state.activeDrawer != LobbyDrawerType::None) {
		if (PointInRect(mx, my, hit.drawerRect)) {
			if (PointInRect(mx, my, hit.drawerCloseRect)) {
				SetDrawer(state, LobbyDrawerType::None, callbacks);
				return;
			}

			if (state.activeDrawer == LobbyDrawerType::Channels) {
				if (PointInRect(mx, my, hit.chCustomInputRect)) {
					BeginSingleLineInputMouseDown(fonts, state, LobbyFocusField::ChannelsCustomInput,
					    hit.chCustomInputRect, state.customChannelInputText, layout.fsUi, false, mx, clicks);
					return;
				}
				if (PointInRect(mx, my, hit.chJoinBtnRect)) {
					SubmitCustomChannel(state, callbacks);
					return;
				}
				for (const PresetChannelHit &p : hit.presetItems) {
					if (PointInRect(mx, my, p.rect)) {
						JoinOrCreateChannel(state, p.channelId);
						SetDrawer(state, LobbyDrawerType::None, callbacks);
						return;
					}
				}
				return;
			}

			if (state.activeDrawer == LobbyDrawerType::Create) {
				if (PointInRect(mx, my, hit.cgNameInputRect)) {
					state.focus = prevFocus;
					BeginSingleLineInputMouseDown(fonts, state, LobbyFocusField::CreateNameInput,
					    hit.cgNameInputRect, state.createNameText, layout.fsUi, false, mx, clicks,
					    /*selectAllOnInitialFocus=*/true);
					return;
				}
				if (PointInRect(mx, my, hit.cgRandomBtnRect)) {
					state.createNameText = GenerateRandomLobbyGameName(state.games);
					state.createError.clear();
					state.focus = LobbyFocusField::CreateNameInput;
					state.inputSelAnchor = 0;
					state.inputCaret = state.createNameText.size();
					state.inputAllSelected = !state.createNameText.empty();
					state.caretResetTick = SDL_GetTicks();
					return;
				}
				if (PointInRect(mx, my, hit.cgPassInputRect)) {
					BeginSingleLineInputMouseDown(fonts, state, LobbyFocusField::CreatePassInput,
					    hit.cgPassInputRect, state.createPassText, layout.fsUi, true, mx, clicks);
					return;
				}
				static constexpr std::array<const char *, 4> kDiffs = { "Normal", "Nightmare", "Hell", "Torment" };
				for (size_t i = 0; i < 4; ++i) {
					if (PointInRect(mx, my, hit.cgDiffBtns[i])) {
						state.createDifficulty = kDiffs[i];
						return;
					}
				}
				static constexpr std::array<int, 3> kMaxPlayers = { 2, 3, 4 };
				for (size_t i = 0; i < 3; ++i) {
					if (PointInRect(mx, my, hit.cgPlayerBtns[i])) {
						state.createMaxPlayers = kMaxPlayers[i];
						return;
					}
				}
				if (PointInRect(mx, my, hit.cgCancelBtnRect)) {
					SetDrawer(state, LobbyDrawerType::None, callbacks);
					return;
				}
				if (PointInRect(mx, my, hit.cgSubmitBtnRect)) {
					SubmitCreateGame(state, callbacks);
					return;
				}
				return;
			}

			if (state.activeDrawer == LobbyDrawerType::Join) {
				if (PointInRect(mx, my, hit.joinFilterInputRect)) {
					BeginSingleLineInputMouseDown(fonts, state, LobbyFocusField::JoinFilterInput,
					    hit.joinFilterInputRect, state.joinFilterText, layout.fsUi, false, mx, clicks);
					return;
				}
				if (PointInRect(mx, my, hit.joinRefreshBtnRect)) {
					RefreshLobbyGames(state, callbacks);
					return;
				}
				if (PointInRect(mx, my, hit.joinPassInputRect)) {
					BeginSingleLineInputMouseDown(fonts, state, LobbyFocusField::JoinPassInput,
					    hit.joinPassInputRect, state.joinPassText, layout.fsUi, true, mx, clicks);
					return;
				}
				if (PointInRect(mx, my, hit.joinSubmitBtnRect)) {
					SubmitJoinGame(state, callbacks);
					return;
				}
				for (const GameRowHit &gr : hit.gameRows) {
					if (PointInRect(mx, my, gr.rect)) {
						state.selectedGameId = gr.gameId;
						state.joinError.clear();
						return;
					}
				}
				return;
			}

			if (state.activeDrawer == LobbyDrawerType::Feedback) {
				static constexpr std::array<const char *, 4> kCats = { "Bug", "Suggestion", "Balance", "Other" };
				for (size_t i = 0; i < 4; ++i) {
					if (PointInRect(mx, my, hit.fbCatBtns[i])) {
						state.feedbackCategory = kCats[i];
						return;
					}
				}
				if (PointInRect(mx, my, hit.fbInputRect)) {
					state.focus = LobbyFocusField::FeedbackInput;
					if (clicks >= 2 && !state.feedbackText.empty()) {
						state.inputSelAnchor = 0;
						state.inputCaret = state.feedbackText.size();
						state.inputAllSelected = true;
					} else {
						state.inputCaret = state.feedbackText.size();
						state.inputSelAnchor = state.inputCaret;
						state.inputAllSelected = false;
					}
					state.caretResetTick = SDL_GetTicks();
					return;
				}
				if (PointInRect(mx, my, hit.fbCancelBtnRect)) {
					SetDrawer(state, LobbyDrawerType::None, callbacks);
					return;
				}
				if (PointInRect(mx, my, hit.fbSubmitBtnRect)) {
					SubmitFeedback(state, callbacks);
					return;
				}
				return;
			}
			return;
		}

		// Click on backdrop outside drawer dismisses it
		if (PointInRect(mx, my, layout.workspaceRect)) {
			SetDrawer(state, LobbyDrawerType::None, callbacks);
			return;
		}
	}

	// 3. Channel Tab Bar
	if (PointInRect(mx, my, hit.addTabRect)) {
		SetDrawer(state, LobbyDrawerType::Channels, callbacks);
		return;
	}
	for (const TabHit &t : hit.tabs) {
		if (t.hasClose && PointInRect(mx, my, t.closeRect)) {
			CloseChannelTab(state, t.channel);
			return;
		}
		if (PointInRect(mx, my, t.tabRect)) {
			SwitchChannel(state, t.channel);
			return;
		}
	}

	// 4. Chat Panel clickable sender tags
	if (PointInRect(mx, my, layout.chatLogRect)) {
		for (const SenderHit &sh : hit.chatSenders) {
			if (PointInRect(mx, my, sh.rect)) {
				PrefillWhisper(state, sh.sender);
				return;
			}
		}
		return;
	}

	// 5. Roster Panel selection + double-click whisper prefill
	if (PointInRect(mx, my, layout.rosterListRect)) {
		for (const RosterRowHit &rr : hit.rosterRows) {
			if (PointInRect(mx, my, rr.rect)) {
				const uint32_t now = SDL_GetTicks();
				const bool isDoubleClick = (rr.playerName == state.lastRosterClickName) && ((now - state.lastRosterClickTick) <= 400);
				state.lastRosterClickName = rr.playerName;
				state.lastRosterClickTick = now;

				if (isDoubleClick) {
					state.selectedPlayer = rr.playerName;
					PrefillWhisper(state, state.selectedPlayer);
				} else {
					state.selectedPlayer = (state.selectedPlayer == rr.playerName) ? "" : rr.playerName;
				}
				return;
			}
		}
		return;
	}

	// 6. Bottom Bar: Chat input, Send, Whisper
	if (PointInRect(mx, my, layout.chatInputRect)) {
		BeginSingleLineInputMouseDown(fonts, state, LobbyFocusField::ChatInput,
		    layout.chatInputRect, state.chatInputText, layout.fsChat, false, mx, clicks);
		return;
	}
	if (PointInRect(mx, my, layout.btnSendRect)) {
		SubmitChatInput(state, callbacks);
		return;
	}
	if (PointInRect(mx, my, layout.btnWhisperRect)) {
		PrefillWhisper(state, state.selectedPlayer);
		return;
	}
}

void HandleMouseWheel(
    int wheelY,
    int mx,
    int my,
    const LobbyLayout &layout,
    LobbyState &state,
    const LobbyHitRegions &hit)
{
	if (wheelY == 0)
		return;
	const int delta = -wheelY * 36;

	if (state.activeDrawer == LobbyDrawerType::Channels && PointInRect(mx, my, hit.chListBoxRect)) {
		const int maxS = std::max(0, hit.presetContentHeight - hit.presetViewHeight);
		state.presetListScrollOffset = ClampInt(state.presetListScrollOffset + delta, 0, maxS);
		return;
	}
	if (state.activeDrawer == LobbyDrawerType::Join && PointInRect(mx, my, hit.joinTableBoxRect)) {
		const int maxS = std::max(0, hit.joinContentHeight - hit.joinViewHeight);
		state.joinTableScrollOffset = ClampInt(state.joinTableScrollOffset + delta, 0, maxS);
		return;
	}
	if (state.activeDrawer != LobbyDrawerType::None)
		return;

	if (PointInRect(mx, my, layout.chatLogRect)) {
		const int maxS = std::max(0, hit.chatContentHeight - hit.chatViewHeight);
		state.chatScrollOffset = ClampInt(state.chatScrollOffset + delta, 0, maxS);
		state.chatPinnedToBottom = (state.chatScrollOffset >= maxS);
		return;
	}
	if (PointInRect(mx, my, layout.rosterListRect)) {
		const int maxS = std::max(0, hit.rosterContentHeight - hit.rosterViewHeight);
		state.rosterScrollOffset = ClampInt(state.rosterScrollOffset + delta, 0, maxS);
		return;
	}
}

void HandleKeyDown(const SDL_KeyboardEvent &key, LobbyState &state, const LobbyCallbacks &callbacks)
{
	const SDL_Keycode sym = key.keysym.sym;
	const bool ctrlHeld = (key.keysym.mod & KMOD_CTRL) != 0;
	const bool shiftHeld = (key.keysym.mod & KMOD_SHIFT) != 0;

	if (sym == SDLK_ESCAPE) {
		if (key.repeat != 0)
			return;
		state.inputAllSelected = false;
		if (state.activeDrawer != LobbyDrawerType::None) {
			state.lastEscTick = 0;
			SetDrawer(state, LobbyDrawerType::None, callbacks);
		} else {
			const uint32_t now = SDL_GetTicks();
			if (state.lastEscTick != 0 && (now - state.lastEscTick) <= 600u) {
				state.lastEscTick = 0;
				state.exitReason = LobbyExitReason::CharacterSelect;
				state.shouldExit = true;
				if (callbacks.OnQuitLobby)
					callbacks.OnQuitLobby();
			} else {
				state.lastEscTick = now;
				state.focus = LobbyFocusField::None;
			}
		}
		return;
	}

	// Any non-ESC keypress resets the double-ESC window
	state.lastEscTick = 0;

	if (sym == SDLK_TAB) {
		state.draggingInputSel = false;
		if (state.activeDrawer == LobbyDrawerType::Create) {
			if (state.focus == LobbyFocusField::CreateNameInput) {
				state.focus = LobbyFocusField::CreatePassInput;
				state.inputCaret = state.createPassText.size();
				state.inputSelAnchor = state.inputCaret;
				state.inputAllSelected = false;
			} else {
				state.focus = LobbyFocusField::CreateNameInput;
				state.inputSelAnchor = 0;
				state.inputCaret = state.createNameText.size();
				state.inputAllSelected = !state.createNameText.empty();
			}
			state.caretResetTick = SDL_GetTicks();
		} else if (state.activeDrawer == LobbyDrawerType::Join) {
			if (state.focus == LobbyFocusField::JoinFilterInput) {
				state.focus = LobbyFocusField::JoinPassInput;
				state.inputCaret = state.joinPassText.size();
			} else {
				state.focus = LobbyFocusField::JoinFilterInput;
				state.inputCaret = state.joinFilterText.size();
			}
			state.inputSelAnchor = state.inputCaret;
			state.inputAllSelected = false;
			state.caretResetTick = SDL_GetTicks();
		}
		return;
	}

	if (ctrlHeld && sym == SDLK_a) {
		SelectAllActiveInput(state);
		return;
	}

	if ((ctrlHeld && sym == SDLK_c) || (ctrlHeld && sym == SDLK_INSERT)) {
		CopyLobbyClipboardText(state);
		return;
	}

	if (ctrlHeld && sym == SDLK_x) {
		CutLobbyClipboardText(state);
		return;
	}

	if ((ctrlHeld && sym == SDLK_v) || (shiftHeld && sym == SDLK_INSERT)) {
		PasteLobbyClipboardText(state);
		return;
	}

	if (sym == SDLK_LEFT || sym == SDLK_RIGHT || sym == SDLK_HOME || sym == SDLK_END) {
		std::string *buf = GetActiveInputBuffer(state, nullptr);
		if (buf != nullptr) {
			const size_t len = buf->size();
			const auto [lo, hi] = GetInputSelectionRange(state, len);
			const size_t cur = std::min(state.inputCaret, len);
			if (sym == SDLK_HOME) {
				SetInputCaret(state, 0, shiftHeld);
			} else if (sym == SDLK_END) {
				SetInputCaret(state, len, shiftHeld);
			} else if (sym == SDLK_LEFT) {
				if (!shiftHeld && lo < hi) {
					SetInputCaret(state, lo, false);
				} else {
					SetInputCaret(state, (cur > 0) ? (cur - 1) : 0, shiftHeld);
				}
			} else if (sym == SDLK_RIGHT) {
				if (!shiftHeld && lo < hi) {
					SetInputCaret(state, hi, false);
				} else {
					SetInputCaret(state, (cur < len) ? (cur + 1) : len, shiftHeld);
				}
			}
		}
		return;
	}

	if (sym == SDLK_BACKSPACE || sym == SDLK_DELETE) {
		std::string *buf = GetActiveInputBuffer(state, nullptr);
		if (buf != nullptr && !buf->empty()) {
			if (DeleteSelectedInputRange(state, *buf)) {
				state.caretResetTick = SDL_GetTicks();
			} else if (sym == SDLK_BACKSPACE) {
				const size_t cur = std::min(state.inputCaret, buf->size());
				if (cur > 0) {
					buf->erase(cur - 1, 1);
					state.inputCaret = cur - 1;
					state.inputSelAnchor = state.inputCaret;
					state.caretResetTick = SDL_GetTicks();
				}
			} else if (sym == SDLK_DELETE) {
				const size_t cur = std::min(state.inputCaret, buf->size());
				if (cur < buf->size()) {
					buf->erase(cur, 1);
					state.inputCaret = cur;
					state.inputSelAnchor = cur;
					state.caretResetTick = SDL_GetTicks();
				}
			}
		}
		return;
	}

	if (sym == SDLK_RETURN || sym == SDLK_KP_ENTER) {
		state.inputAllSelected = false;
		state.draggingInputSel = false;
		switch (state.focus) {
		case LobbyFocusField::ChatInput:
			SubmitChatInput(state, callbacks);
			break;
		case LobbyFocusField::ChannelsCustomInput:
			SubmitCustomChannel(state, callbacks);
			break;
		case LobbyFocusField::CreateNameInput:
		case LobbyFocusField::CreatePassInput:
			SubmitCreateGame(state, callbacks);
			break;
		case LobbyFocusField::JoinFilterInput:
			RefreshLobbyGames(state, callbacks);
			break;
		case LobbyFocusField::JoinPassInput:
			SubmitJoinGame(state, callbacks);
			break;
		case LobbyFocusField::FeedbackInput:
			SubmitFeedback(state, callbacks);
			break;
		default:
			break;
		}
	}
}

struct RendererStateGuard {
	SDL_Renderer *r = nullptr;
	int prevLogW = 0;
	int prevLogH = 0;
	SDL_bool prevIntScale = SDL_FALSE;
	int prevCursor = SDL_DISABLE;
	bool active = false;

	explicit RendererStateGuard(SDL_Renderer *sdlRenderer)
	    : r(sdlRenderer)
	{
		prevCursor = SDL_ShowCursor(SDL_QUERY);
		if (r != nullptr) {
			SDL_RenderGetLogicalSize(r, &prevLogW, &prevLogH);
			prevIntScale = SDL_RenderGetIntegerScale(r);
		}
		Resume();
	}

	void Suspend()
	{
		if (!active)
			return;
		active = false;
		SDL_StopTextInput();
		if (r != nullptr) {
			SDL_RenderSetClipRect(r, nullptr);
			SDL_RenderSetViewport(r, nullptr);
			if (prevLogW > 0 && prevLogH > 0) {
				SDL_RenderSetLogicalSize(r, prevLogW, prevLogH);
			}
			SDL_RenderSetIntegerScale(r, prevIntScale);
		}
		SDL_ShowCursor(prevCursor);
	}

	void Resume()
	{
		if (active)
			return;
		active = true;
		if (r != nullptr) {
			SDL_RenderSetIntegerScale(r, SDL_FALSE);
			SDL_RenderSetLogicalSize(r, 0, 0);
			SDL_RenderSetViewport(r, nullptr);
			SDL_RenderSetClipRect(r, nullptr);
			SDL_RenderSetScale(r, 1.0f, 1.0f);
		}
		SDL_ShowCursor(SDL_ENABLE);
		SDL_StartTextInput();
	}

	~RendererStateGuard()
	{
		Suspend();
	}
};

void EnsureLobbyUiCursor()
{
	// Returning directly from an in-game session leaves the SDL palette faded to black
	// (PaletteFadeOut(8)) and the hardware cursor baked with that all-black palette.
	// Restore the full-brightness UI palette and rebuild the UI gauntlet hardware cursor
	// while the classic DiabloUI renderer scale is active.
	UiLoadDefaultPalette();
	SetFadeLevel(256, /*updateHardwareCursor=*/false);
	if (IsHardwareCursorEnabled() && ArtCursor) {
		SetHardwareCursor(CursorInfo::UserInterfaceCursor());
		SetHardwareCursorVisible(true);
	}
}

} // namespace

// ============================================================================
// RESPONSIVE LAYOUT SOLVER (+25% TYPOGRAPHY, ZERO OVERFLOW 720p..4K)
// ============================================================================

LobbyLayout ComputeLobbyLayout(int viewportW, int viewportH)
{
	LobbyLayout L;
	L.viewportW = std::max(640, viewportW);
	L.viewportH = std::max(480, viewportH);

	const float vw = static_cast<float>(L.viewportW);
	const float vh = static_cast<float>(L.viewportH);

	L.padOuter = ClampRound(vw * 0.009f, 8, 16);
	L.gapPanel = ClampRound(vw * 0.008f, 8, 14);
	L.railWidth = ClampRound(vw * 0.165f, 224, 296);
	if (L.railWidth > L.viewportW / 3)
		L.railWidth = L.viewportW / 3;

	L.tabHeight = ClampRound(vh * 0.042f, 36, 48);
	L.bottomBarH = ClampRound(vh * 0.050f, 44, 56);
	L.railPad = ClampRound(vh * 0.010f, 8, 12);
	L.railGap = ClampRound(vh * 0.010f, 7, 12);
	L.railBtnH = ClampRound(vh * 0.056f, 42, 56);

	// +25% base font sizes, with chat boosted +35%
	L.fsTitle = ClampRound(vw * 0.01625f, 20, 30);
	L.fsDrawerTitle = ClampRound(vw * 0.0132f, 18, 23);
	L.fsHeader = ClampRound(vw * 0.01125f, 15, 20);
	L.fsUi = ClampRound(vw * 0.0106f, 15, 19);
	L.fsChat = ClampRound(vw * 0.01125f * 1.35f, 22, 27);
	L.fsSmall = ClampRound(vw * 0.0094f, 14, 16);
	L.fsTiny = ClampRound(vw * 0.0085f, 12, 14);

	// Region 0: Root
	L.rootRect = SDL_Rect { 0, 0, L.viewportW, L.viewportH };

	// Region 1: Left Navigation Rail
	L.leftRailRect = SDL_Rect {
		L.padOuter,
		L.padOuter,
		L.railWidth,
		L.viewportH - L.padOuter * 2
	};

	const int railInnerX = L.leftRailRect.x + L.railPad;
	const int railInnerW = std::max(80, L.leftRailRect.w - L.railPad * 2);
	const int railBottomY = L.leftRailRect.y + L.leftRailRect.h - L.railPad;

	// Bottom-pinned stack heights: Character & Realm Stats Plate -> Send Feedback -> Game Settings -> Character Select
	const int utilBtnH = ClampRound(vh * 0.040f, 32, 40);
	const int charPlateH = ClampRound(vh * 0.245f, 174, 228);
	// Burning infinity logo (599x337): ~90% of left-rail button width, matching native aspect ratio
	const int logoTargetW = std::max(64, static_cast<int>(std::lround(static_cast<float>(railInnerW) * 0.90f)));
	const int logoAspectH = static_cast<int>(std::lround(static_cast<float>(logoTargetW) * (337.0f / 599.0f)));
	const int logoH = ClampInt(logoAspectH, 84, 168);

	// Top stack: Logo -> Channels -> Create -> Join
	int railY = L.leftRailRect.y + L.railPad;
	L.logoSlotRect = SDL_Rect { railInnerX, railY, railInnerW, logoH };
	railY += logoH + L.railGap;

	// Check available vertical budget so nothing collides on short viewports
	const int neededMinH = (L.railBtnH * 4) + (utilBtnH * 2) + charPlateH + (L.railGap * 6);
	const int availBelowLogo = railBottomY - railY;
	int effRailBtnH = L.railBtnH;
	int effUtilBtnH = utilBtnH;
	int effCharPlateH = charPlateH;
	int effGap = L.railGap;
	if (availBelowLogo < neededMinH) {
		const float shrink = std::max(0.62f, static_cast<float>(availBelowLogo) / static_cast<float>(neededMinH));
		effRailBtnH = std::max(28, static_cast<int>(std::floor(static_cast<float>(L.railBtnH) * shrink)));
		effUtilBtnH = std::max(24, static_cast<int>(std::floor(static_cast<float>(utilBtnH) * shrink)));
		effCharPlateH = std::max(118, static_cast<int>(std::floor(static_cast<float>(charPlateH) * shrink)));
		effGap = std::max(4, static_cast<int>(std::floor(static_cast<float>(L.railGap) * shrink)));
	}

	L.btnRailChannels = SDL_Rect { railInnerX, railY, railInnerW, effRailBtnH };
	railY += effRailBtnH + effGap;
	L.btnRailCreate = SDL_Rect { railInnerX, railY, railInnerW, effRailBtnH };
	railY += effRailBtnH + effGap;
	L.btnRailJoin = SDL_Rect { railInnerX, railY, railInnerW, effRailBtnH };
	const int topStackBottom = railY + effRailBtnH;

	// Bottom pinned stack (bottom-up: Character Select, Game Settings, Send Feedback, Character & Realm Stats Plate)
	int bottomCursor = railBottomY;
	bottomCursor -= effRailBtnH;
	L.btnRailQuit = SDL_Rect { railInnerX, bottomCursor, railInnerW, effRailBtnH };

	bottomCursor -= effGap + effUtilBtnH;
	L.btnRailSettings = SDL_Rect { railInnerX, bottomCursor, railInnerW, effUtilBtnH };

	bottomCursor -= effGap + effUtilBtnH;
	L.btnRailFeedback = SDL_Rect { railInnerX, bottomCursor, railInnerW, effUtilBtnH };

	bottomCursor -= effGap + effCharPlateH;
	if (bottomCursor < topStackBottom + effGap) {
		bottomCursor = topStackBottom + effGap;
	}
	L.charPlateRect = SDL_Rect { railInnerX, bottomCursor, railInnerW, std::max(92, L.btnRailFeedback.y - effGap - bottomCursor) };

	// Region 2: Main Workspace
	const int mainX = L.leftRailRect.x + L.leftRailRect.w + L.gapPanel;
	const int mainW = std::max(320, L.viewportW - L.padOuter - mainX);
	const int mainH = L.viewportH - L.padOuter * 2;
	L.mainAreaRect = SDL_Rect { mainX, L.padOuter, mainW, mainH };

	L.tabBarRect = SDL_Rect { mainX, L.padOuter, mainW, L.tabHeight };
	L.workspaceRect = SDL_Rect {
		mainX,
		L.padOuter + L.tabHeight - 2,
		mainW,
		std::max(160, mainH - L.tabHeight + 2)
	};

	// 2x2 Workspace Grid (72fr / minmax(250px, 28fr))
	const int availW = std::max(200, L.workspaceRect.w - L.gapPanel);
	int rosterW = std::max(250, static_cast<int>(std::lround(static_cast<float>(availW) * 0.28f)));
	if (availW - rosterW < 240)
		rosterW = std::max(160, availW - 240);
	const int chatW = std::max(160, availW - rosterW);
	const int topRowH = std::max(100, L.workspaceRect.h - L.gapPanel - L.bottomBarH);

	L.chatLogRect = SDL_Rect { L.workspaceRect.x, L.workspaceRect.y, chatW, topRowH };
	L.rosterPanelRect = SDL_Rect { L.workspaceRect.x + chatW + L.gapPanel, L.workspaceRect.y, rosterW, topRowH };

	const int rosterHeaderH = L.fsHeader + ClampRound(vh * 0.011f, 9, 13) * 2 + 4;
	const int rosterFooterFs = static_cast<int>(std::lround(static_cast<float>(L.fsTiny) * 1.50f));
	const int rosterFooterH = rosterFooterFs + 18;
	L.rosterHeaderRect = SDL_Rect { L.rosterPanelRect.x + 2, L.rosterPanelRect.y + 2, rosterW - 4, rosterHeaderH };
	L.rosterFooterRect = SDL_Rect { L.rosterPanelRect.x + 2, L.rosterPanelRect.y + L.rosterPanelRect.h - 2 - rosterFooterH, rosterW - 4, rosterFooterH };
	L.rosterListRect = SDL_Rect {
		L.rosterPanelRect.x + 2,
		L.rosterHeaderRect.y + L.rosterHeaderRect.h,
		rosterW - 4,
		std::max(20, L.rosterFooterRect.y - (L.rosterHeaderRect.y + L.rosterHeaderRect.h))
	};

	const int bottomY = L.workspaceRect.y + topRowH + L.gapPanel;
	L.chatInputRect = SDL_Rect { L.workspaceRect.x, bottomY, chatW, L.bottomBarH };
	L.bottomActionsRect = SDL_Rect { L.rosterPanelRect.x, bottomY, rosterW, L.bottomBarH };

	const int halfBtnW = (rosterW - L.gapPanel) / 2;
	L.btnSendRect = SDL_Rect { L.bottomActionsRect.x, bottomY, halfBtnW, L.bottomBarH };
	L.btnWhisperRect = SDL_Rect { L.bottomActionsRect.x + halfBtnW + L.gapPanel, bottomY, rosterW - halfBtnW - L.gapPanel, L.bottomBarH };

	// Region 3: Slide-In Drawer bounds
	L.drawerWidth = std::min(L.workspaceRect.w, ClampRound(vw * 0.45f, 460, 660));
	L.drawerOpenRect = SDL_Rect { L.workspaceRect.x, L.workspaceRect.y, L.drawerWidth, L.workspaceRect.h };

	return L;
}

// ============================================================================
// MAIN ENTRY POINT: SELF-CONTAINED NATIVE WIDESCREEN BATTLE LOBBY LOOP
// ============================================================================

void ResetLobbyClearedChatState()
{
	gClearedBeforeMessageId.fill(0);
	gChannelClearedInSession.fill(false);
	gClearedSessionAccountId = 0;
}

LobbyExitReason RunEternityLobby(
    const LobbyCallbacks &callbacks,
    const LobbyPlayer *initialSelf,
    bool isClosedRealmLive)
{
	if (renderer == nullptr)
		return LobbyExitReason::CharacterSelect;

	if (isClosedRealmLive) {
		const uint64_t curAccountId = GetRealmClient().GetAccountId();
		if (curAccountId != 0 && gClearedSessionAccountId != curAccountId) {
			gClearedBeforeMessageId.fill(0);
			gChannelClearedInSession.fill(false);
			gClearedSessionAccountId = curAccountId;
		}
	}

	struct LobbyMusicGuard {
		_music_id prevTrack = NUM_MUSIC;
		LobbyExitReason exitReason = LobbyExitReason::CharacterSelect;

		LobbyMusicGuard()
		{
			prevTrack = sgnMusicTrack;
			if (gbMusicOn) {
				if (!music_start_lobby(/*resumeWithFadeIn=*/true) && sgnMusicTrack == NUM_MUSIC) {
					music_start(TMUSIC_INTRO);
				}
			}
		}

		void SyncAfterSettings()
		{
			gbMusicOn = (*sgOptions.Audio.musicVolume > VOLUME_MIN);
			if (!gbMusicOn) {
				music_stop();
				return;
			}
			if (sgnMusicTrack != TMUSIC_LOBBY) {
				if (!music_start_lobby(/*resumeWithFadeIn=*/true) && sgnMusicTrack == NUM_MUSIC) {
					music_start(TMUSIC_INTRO);
				}
			} else {
				sound_get_or_set_music_volume(*sgOptions.Audio.musicVolume);
				music_update_lobby_fade();
			}
			if (sound_is_window_focused() && diablo_is_focused()) {
				music_unmute();
			}
		}

		~LobbyMusicGuard()
		{
			// Always preserve Lobby music playback position across ALL exits (entering a game,
			// returning to Character Select, or exiting to Main Menu) so the next Lobby entry
			// smoothly resumes with a 3.0s fade-in.
			music_save_lobby_position();
			if (exitReason == LobbyExitReason::EnteredGame || exitReason == LobbyExitReason::QuitApp) {
				music_stop();
				return;
			}
			if (sgnMusicTrack == TMUSIC_LOBBY) {
				music_stop();
				if (gbMusicOn) {
					const _music_id restoreTrack = (prevTrack < NUM_MUSIC && prevTrack != TMUSIC_LOBBY)
					    ? prevTrack
					    : TMUSIC_INTRO;
					music_start(restoreTrack);
				}
			} else if (gbMusicOn && sgnMusicTrack == NUM_MUSIC) {
				music_start(TMUSIC_INTRO);
			}
		}
	};

	EnsureLobbyUiCursor();
	RendererStateGuard guard(renderer);
	LobbyMusicGuard lobbyMusic;

	LobbyFontCache fonts;
	fonts.Init(renderer);

	DiabloFontCache diabloFonts;
	diabloFonts.Init(renderer);

	int vpW = 1280;
	int vpH = 720;
	SDL_GetRendererOutputSize(renderer, &vpW, &vpH);
	LobbyLayout layout = ComputeLobbyLayout(vpW, vpH);
	LobbyState state = CreateDefaultLobbyState(initialSelf, isClosedRealmLive);

	LobbyAssets assets;
	assets.Load(renderer, state.selfPlayer.cls);
	if (callbacks.OnRefreshGames) {
		RefreshLobbyGames(state, callbacks);
	}
	auto syncLivePingToState = [&]() -> bool {
		const std::optional<uint32_t> pingOpt = GetRealmClient().GetPingMs();
		const bool newHas = pingOpt.has_value();
		const uint32_t newVal = newHas ? *pingOpt : 0U;
		if (state.hasPingMs != newHas || state.pingMs != newVal) {
			state.hasPingMs = newHas;
			state.pingMs = newVal;
			return true;
		}
		return false;
	};

	if (isClosedRealmLive) {
		SyncJoinLiveChannel(state, static_cast<uint8_t>(realm::RealmChatChannel::General));
		PollLiveActiveChannel(state);
		PollLiveRealmStats(state);
		GetRealmClient().TickKeepalive();
		syncLivePingToState();
	}
	LobbyHitRegions hit;

	int mouseX = -1;
	int mouseY = -1;
	SDL_GetMouseState(&mouseX, &mouseY);
	MapWindowToRendererCoords(mouseX, mouseY, vpW, vpH);

	// Classic Diablo menu fade-in from black (~280ms), returning cleanly to 0-GPU idle once complete
	constexpr uint32_t kLobbyFadeInMs = 280u;
	const uint32_t fadeInStartTick = SDL_GetTicks();
	bool fadeInActive = true;
	uint8_t fadeOverlayAlpha = 255;

	// Initial frame so hit regions are populated immediately (faded from black)
	RenderLobbyFrame(renderer, fonts, diabloFonts, assets, layout, state, hit, mouseX, mouseY, fadeOverlayAlpha);

	uint32_t lastTick = SDL_GetTicks();
	assets.ResetPlayback(lastTick);
	uint32_t lastKeepaliveTick = lastTick;
	uint32_t lastChatPollTick = lastTick;
	uint32_t lastRealmStatsPollTick = lastTick;
	bool needsRedraw = true;
	bool windowMinimized = (ghMainWnd != nullptr && (SDL_GetWindowFlags(ghMainWnd) & SDL_WINDOW_MINIMIZED) != 0);
	bool lastCaretVisible = (((lastTick - state.caretResetTick) / 530) % 2) == 0;

	auto reloadRendererResources = [&]() {
		if (renderer == nullptr)
			return;
		guard.r = renderer;
		fonts.Clear();
		fonts.Init(renderer);
		diabloFonts.Clear();
		diabloFonts.Init(renderer);
		assets.ReloadTextures(renderer);
		SDL_GetRendererOutputSize(renderer, &vpW, &vpH);
		layout = ComputeLobbyLayout(vpW, vpH);
		needsRedraw = true;
	};

	while (!state.shouldExit) {
		const float targetSlidePre = (state.activeDrawer != LobbyDrawerType::None) ? 1.0f : 0.0f;
		const bool animatingDrawer = std::fabs(state.drawerSlideProgress - targetSlidePre) > 0.001f;

		SDL_Event ev;
		bool hadEvent = false;
		if (!needsRedraw && !animatingDrawer && !fadeInActive) {
			uint32_t waitMs = windowMinimized ? 100u : 40u;
			if (music_is_lobby_fading()) {
				waitMs = std::min<uint32_t>(waitMs, 33u);
			}
			if (!windowMinimized && assets.HasAnimatedAssets()) {
				const uint32_t nowPre = SDL_GetTicks();
				uint32_t nextWakeMs = assets.TimeUntilNextFrameMs(nowPre);
				if (isClosedRealmLive) {
					const uint32_t elapsedPoll = nowPre - lastChatPollTick;
					const uint32_t nextPollMs = (elapsedPoll >= 750u) ? 1u : (750u - elapsedPoll);
					nextWakeMs = std::min(nextWakeMs, nextPollMs);
				}
				waitMs = std::min<uint32_t>(waitMs, std::max<uint32_t>(1u, nextWakeMs));
			}
			if (SDL_WaitEventTimeout(&ev, static_cast<int>(waitMs)) != 0)
				hadEvent = true;
		} else {
			if (SDL_PollEvent(&ev) != 0)
				hadEvent = true;
		}

		const uint32_t frameStart = SDL_GetTicks();
		const float dt = std::min(0.05f, static_cast<float>(frameStart - lastTick) / 1000.0f);
		lastTick = frameStart;

		// Lightweight 3.0s Lobby music fade-in ramp (zero screen redraws triggered)
		music_update_lobby_fade();

		while (hadEvent) {
			switch (ev.type) {
			case SDL_QUIT:
				lobbyMusic.exitReason = LobbyExitReason::QuitApp;
				music_save_lobby_position();
				music_stop();
				diablo_quit(0);
				return LobbyExitReason::QuitApp;

			case SDL_RENDER_TARGETS_RESET:
			case SDL_RENDER_DEVICE_RESET:
				reloadRendererResources();
				break;

			case SDL_WINDOWEVENT:
				switch (ev.window.event) {
				case SDL_WINDOWEVENT_MINIMIZED:
				case SDL_WINDOWEVENT_HIDDEN:
					windowMinimized = true;
					sound_set_window_focused(false);
					break;
				case SDL_WINDOWEVENT_FOCUS_LOST:
					sound_set_window_focused(false);
					break;
				case SDL_WINDOWEVENT_FOCUS_GAINED:
					windowMinimized = false;
					sound_set_window_focused(true);
					needsRedraw = true;
					break;
				case SDL_WINDOWEVENT_RESTORED:
				case SDL_WINDOWEVENT_SHOWN:
				case SDL_WINDOWEVENT_EXPOSED:
					windowMinimized = false;
					if (ghMainWnd == nullptr || (SDL_GetWindowFlags(ghMainWnd) & SDL_WINDOW_INPUT_FOCUS) != 0) {
						sound_set_window_focused(true);
					}
					needsRedraw = true;
					break;
				case SDL_WINDOWEVENT_SIZE_CHANGED:
				case SDL_WINDOWEVENT_RESIZED:
					SDL_GetRendererOutputSize(renderer, &vpW, &vpH);
					layout = ComputeLobbyLayout(vpW, vpH);
					needsRedraw = true;
					break;
				default:
					break;
				}
				break;

			case SDL_MOUSEMOTION: {
				int nx = ev.motion.x;
				int ny = ev.motion.y;
				MapWindowToRendererCoords(nx, ny, vpW, vpH);
				if (nx != mouseX || ny != mouseY) {
					mouseX = nx;
					mouseY = ny;
					if (state.draggingInputSel && state.focus == state.dragFocusField) {
						SDL_Rect fieldRect {};
						const std::string *fieldText = nullptr;
						int fieldFs = layout.fsUi;
						bool fieldMasked = false;
						if (GetSingleLineInputGeometry(state.dragFocusField, layout, hit, state, fieldRect, fieldText, fieldFs, fieldMasked)
						    && fieldText != nullptr) {
							if (!state.dragSelectAllOnNoDrag || std::abs(mouseX - state.dragStartX) >= 4) {
								state.dragSelectAllOnNoDrag = false;
								const size_t curIdx = HitTestSingleLineInputIndex(fonts, fieldRect, *fieldText, fieldFs, fieldMasked, state.inputCaret, mouseX);
								state.inputSelAnchor = std::min(state.dragAnchorIndex, fieldText->size());
								state.inputCaret = curIdx;
								const size_t lo = std::min(state.inputSelAnchor, state.inputCaret);
								const size_t hi = std::max(state.inputSelAnchor, state.inputCaret);
								state.inputAllSelected = (!fieldText->empty() && lo == 0 && hi == fieldText->size());
								state.caretResetTick = SDL_GetTicks();
							}
						}
					}
					needsRedraw = true;
				}
				break;
			}

			case SDL_MOUSEBUTTONUP:
				if (ev.button.button == SDL_BUTTON_LEFT) {
					state.draggingInputSel = false;
					state.dragSelectAllOnNoDrag = false;
				}
				break;

			case SDL_MOUSEBUTTONDOWN:
				if (ev.button.button == SDL_BUTTON_LEFT) {
					mouseX = ev.button.x;
					mouseY = ev.button.y;
					MapWindowToRendererCoords(mouseX, mouseY, vpW, vpH);
					HandleMouseClick(mouseX, mouseY, ev.button.clicks, fonts, layout, state, hit, callbacks);
					needsRedraw = true;
				} else if (ev.button.button == SDL_BUTTON_RIGHT) {
					mouseX = ev.button.x;
					mouseY = ev.button.y;
					MapWindowToRendererCoords(mouseX, mouseY, vpW, vpH);
					state.lastEscTick = 0;
					state.draggingInputSel = false;
					state.inputAllSelected = false;
					if (state.activeDrawer == LobbyDrawerType::None) {
						bool copied = false;
						if (PointInRect(mouseX, mouseY, layout.chatLogRect)) {
							for (const ChatMsgHit &cm : hit.chatMessages) {
								if (PointInRect(mouseX, mouseY, cm.rect) && !cm.text.empty()) {
									SDL_SetClipboardText(cm.text.c_str());
									copied = true;
									break;
								}
							}
						}
						if (!copied && PointInRect(mouseX, mouseY, layout.rosterListRect)) {
							for (const RosterRowHit &rr : hit.rosterRows) {
								if (PointInRect(mouseX, mouseY, rr.rect) && !rr.playerName.empty()) {
									SDL_SetClipboardText(rr.playerName.c_str());
									break;
								}
							}
						}
					}
					needsRedraw = true;
				}
				break;

			case SDL_MOUSEWHEEL:
				HandleMouseWheel(ev.wheel.y, mouseX, mouseY, layout, state, hit);
				needsRedraw = true;
				break;

			case SDL_TEXTINPUT:
				AppendAsciiInput(state, ev.text.text);
				needsRedraw = true;
				break;

			case SDL_KEYDOWN:
				HandleKeyDown(ev.key, state, callbacks);
				needsRedraw = true;
				break;

			default:
				break;
			}
			hadEvent = (SDL_PollEvent(&ev) != 0);
		}

		// Poll live Lobby Chat & async Channel Roster (0x0405/0x0407) every 750ms; dirty-flag ONLY on changes
		if (isClosedRealmLive && (frameStart - lastChatPollTick) >= 750u) {
			lastChatPollTick = frameStart;
			if (PollLiveActiveChannel(state)) {
				needsRedraw = true;
			}
		}

		// Poll live Realm Stats (0x0408/0x0409) every 4000ms; dirty-flag ONLY on changes
		if (isClosedRealmLive && (frameStart - lastRealmStatsPollTick) >= 4000u) {
			lastRealmStatsPollTick = frameStart;
			if (PollLiveRealmStats(state)) {
				needsRedraw = true;
			}
		}

		// Keep Closed Realm session alive & update live Ping readout (dirty-flag ONLY when integer ping changes)
		if (isClosedRealmLive && (frameStart - lastKeepaliveTick) >= 1000u) {
			lastKeepaliveTick = frameStart;
			GetRealmClient().TickKeepalive();
			if (syncLivePingToState()) {
				needsRedraw = true;
			}
			if (ApplyLiveRosterUpdates(state)) {
				needsRedraw = true;
			}
		}

		// Handle Game Settings button cleanly (restore DevilutionX UI mode, run UiSettingsMenu, then resume Lobby)
		if (state.openSettingsRequested) {
			state.openSettingsRequested = false;
			music_save_lobby_position();
			SDL_Renderer *prevRenderer = renderer;
			guard.Suspend();
			UiSettingsMenu();
			if (renderer == nullptr)
				return LobbyExitReason::CharacterSelect;
			if (renderer != prevRenderer) {
				reloadRendererResources();
			}
			EnsureLobbyUiCursor();
			guard.Resume();
			lobbyMusic.SyncAfterSettings();
			SDL_GetRendererOutputSize(renderer, &vpW, &vpH);
			layout = ComputeLobbyLayout(vpW, vpH);
			SDL_Event drain {};
			while (SDL_PollEvent(&drain) != 0) {
				if (drain.type == SDL_QUIT) {
					lobbyMusic.exitReason = LobbyExitReason::QuitApp;
					music_save_lobby_position();
					music_stop();
					diablo_quit(0);
					return LobbyExitReason::QuitApp;
				}
			}
			SDL_GetMouseState(&mouseX, &mouseY);
			MapWindowToRendererCoords(mouseX, mouseY, vpW, vpH);
			lastTick = SDL_GetTicks();
			assets.ResetPlayback(lastTick);
			needsRedraw = true;
			continue;
		}

		if (state.shouldExit)
			break;

		// Advance animated .gif assets only when visible and animated (idle remains 0 FPS for static .pngs)
		if (!windowMinimized && assets.HasAnimatedAssets()) {
			if (assets.UpdateAnimations(frameStart)) {
				needsRedraw = true;
			}
		}

		// Smooth linear drawer X slide interpolation (200ms)
		const float targetSlide = (state.activeDrawer != LobbyDrawerType::None) ? 1.0f : 0.0f;
		const float step = dt / kDrawerAnimSeconds;
		if (state.drawerSlideProgress < targetSlide) {
			state.drawerSlideProgress = std::min(targetSlide, state.drawerSlideProgress + step);
			needsRedraw = true;
		} else if (state.drawerSlideProgress > targetSlide) {
			state.drawerSlideProgress = std::max(targetSlide, state.drawerSlideProgress - step);
			if (state.drawerSlideProgress <= 0.001f) {
				state.drawerSlideProgress = 0.0f;
				state.renderedDrawer = LobbyDrawerType::None;
			}
			needsRedraw = true;
		}

		// Redraw on caret blink toggle only when an input field is focused (2x/sec instead of 60x/sec)
		if (state.focus != LobbyFocusField::None) {
			const bool caretVisible = (((frameStart - state.caretResetTick) / 530) % 2) == 0;
			if (caretVisible != lastCaretVisible) {
				lastCaretVisible = caretVisible;
				needsRedraw = true;
			}
		}

		// Keep viewport dimensions synced if window size changed externally
		int curW = vpW;
		int curH = vpH;
		SDL_GetRendererOutputSize(renderer, &curW, &curH);
		if (curW > 0 && curH > 0 && (curW != vpW || curH != vpH)) {
			vpW = curW;
			vpH = curH;
			layout = ComputeLobbyLayout(vpW, vpH);
			needsRedraw = true;
		}

		// Classic Diablo menu fade-in ramp (280ms from black -> 0, then stops forcing redraws)
		if (fadeInActive) {
			const uint32_t fadeElapsed = frameStart - fadeInStartTick;
			if (fadeElapsed >= kLobbyFadeInMs) {
				fadeOverlayAlpha = 0;
				fadeInActive = false;
			} else {
				fadeOverlayAlpha = static_cast<uint8_t>(255u - (fadeElapsed * 255u) / kLobbyFadeInMs);
			}
			needsRedraw = true;
		}

		if (needsRedraw && !windowMinimized && vpW > 0 && vpH > 0) {
			RenderLobbyFrame(renderer, fonts, diabloFonts, assets, layout, state, hit, mouseX, mouseY, fadeOverlayAlpha);
			needsRedraw = false;
			if (animatingDrawer || fadeInActive) {
				const uint32_t frameMs = SDL_GetTicks() - frameStart;
				if (frameMs < 16)
					SDL_Delay(16 - frameMs);
			}
		}
	}

	lobbyMusic.exitReason = state.exitReason;
	return state.exitReason;
}

} // namespace devilution

