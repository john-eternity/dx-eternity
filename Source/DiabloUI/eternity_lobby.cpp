#include "DiabloUI/eternity_lobby.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <climits>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <limits>
#include <mutex>
#include <random>
#include <sstream>
#include <thread>
#include <unordered_map>

#include "DiabloUI/diabloui.h"
#include "DiabloUI/lobby_text_utils.hpp"
#include "DiabloUI/settingsmenu.h"
#include "controls/controller.h"
#include "controls/controller_motion.h"
#include "controls/game_controls.h"
#include "controls/plrctrls.h"
#include "diablo.h"
#include "effects.h"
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
#include "net/realm_session_inbox.hpp"
#include "options.h"
#include "plrmsg.h"
#include "utils/class_color_spans.hpp"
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

void PlayLobbySfx(_sfx_id sfx)
{
	if (!sound_is_window_focused() || !diablo_is_focused())
		return;
	effects_play_sound(sfx);
}

int ClampInt(int v, int lo, int hi)
{
	return std::max(lo, std::min(v, hi));
}

int ClampRound(float v, int lo, int hi)
{
	return ClampInt(static_cast<int>(std::lround(v)), lo, hi);
}

// Global minimum readable font size floor matching the left-rail stats labels
// ("Players Online:" / "Active games:"): 18px at 640x480/800x600/1280x720, 21px at 1920x1080.
int ComputeLobbyMinFontFloor(int viewportW)
{
	const float vw = static_cast<float>(std::max(640, viewportW));
	const int baseTiny = ClampRound(vw * 0.0085f, 12, 14);
	return ClampRound(static_cast<float>(baseTiny) * 1.50f, 17, 23);
}

struct ButtonPcxPixels {
	bool attempted = false;
	bool valid = false;
	int w = 0;
	int h = 0;
	std::vector<uint8_t> rgba;
};

// Loads ui_art\button.pcx ONCE with its native palette and caches a clean interior stone slab
// shared by both the reddish Diablo transition title fill and the charcoal Lobby button texture.
const ButtonPcxPixels &GetSharedButtonPcxPixels()
{
	static ButtonPcxPixels cache;
	if (cache.attempted)
		return cache;
	cache.attempted = true;

	SDL_Color pal[256] {};
	auto pcx = LoadPcx("ui_art\\button", std::nullopt, pal, /*logError=*/false);
	if (!pcx)
		return cache;

	const ClxSprite sprite = (*pcx)[0];
	const int fullW = static_cast<int>(sprite.width());
	const int fullH = static_cast<int>(sprite.height());
	if (fullW <= 0 || fullH <= 0)
		return cache;

	OwnedSurface indexedSurf(fullW, fullH);
	std::memset(indexedSurf.begin(), 0, static_cast<size_t>(indexedSurf.pitch()) * static_cast<size_t>(fullH));
	ClxDraw(indexedSurf, { 0, fullH - 1 }, sprite);

	// If ui_art\button.pcx is a 3-state vertical strip (e.g. 189x108), sample the top frame interior
	// to avoid dark bevel/seam lines when tiling across transition glyphs or Lobby buttons.
	const int frameH = (fullH >= 60 && (fullH % 3) == 0 && fullW >= fullH) ? (fullH / 3) : fullH;
	int x0 = (fullW > 24) ? 5 : 0;
	int x1 = (fullW > 24) ? (fullW - 5) : fullW;
	int y0 = (frameH > 16) ? 4 : 0;
	int y1 = (frameH > 16) ? (frameH - 4) : frameH;
	if ((x1 - x0) < 8 || (y1 - y0) < 8) {
		x0 = 0;
		x1 = fullW;
		y0 = 0;
		y1 = fullH;
	}

	const int cw = x1 - x0;
	const int ch = y1 - y0;
	cache.rgba.resize(static_cast<size_t>(cw) * static_cast<size_t>(ch) * 4u);
	for (int y = 0; y < ch; ++y) {
		for (int x = 0; x < cw; ++x) {
			const uint8_t idx = indexedSurf[{ x0 + x, y0 + y }];
			const SDL_Color &c = pal[idx];
			const size_t outIdx = (static_cast<size_t>(y) * static_cast<size_t>(cw) + static_cast<size_t>(x)) * 4u;
			cache.rgba[outIdx + 0] = c.r;
			cache.rgba[outIdx + 1] = c.g;
			cache.rgba[outIdx + 2] = c.b;
			cache.rgba[outIdx + 3] = 255;
		}
	}
	cache.w = cw;
	cache.h = ch;
	cache.valid = (cw > 0 && ch > 0);
	return cache;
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
	if (lo == "bard")
		return LobbyPalette::ClsBard;
	if (lo == "slayer" || lo == "barbarian" || lo == "vanguard" || lo == "vg")
		return LobbyPalette::ClsSlayer;
	return LobbyPalette::TextPrimary;
}

SDL_Color LobbyClassColorFromKind(ClassColorKind kind, SDL_Color fallback)
{
	switch (kind) {
	case ClassColorKind::Warrior:
		return LobbyPalette::ClsWarrior;
	case ClassColorKind::Rogue:
		return LobbyPalette::ClsRogue;
	case ClassColorKind::Mage:
		return LobbyPalette::ClsMage;
	case ClassColorKind::Monk:
		return LobbyPalette::ClsMonk;
	case ClassColorKind::Bard:
		return LobbyPalette::ClsBard;
	case ClassColorKind::Slayer:
		return LobbyPalette::ClsSlayer;
	case ClassColorKind::Default:
	default:
		return fallback;
	}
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

int RosterPingSignalTier(uint16_t pingMs)
{
	if (pingMs == 0xFFFFu)
		return 0; // Unknown
	if (pingMs < 60u)
		return 5;
	if (pingMs < 100u)
		return 4;
	if (pingMs < 160u)
		return 3;
	if (pingMs < 250u)
		return 2;
	return 1;
}

void DrawRosterSignalBars(SDL_Renderer *r, int rightX, int bottomY, uint16_t pingMs)
{
	const int tier = RosterPingSignalTier(pingMs);
	SDL_Color litColor { 0x3A, 0x3A, 0x44, 0xFF };
	switch (tier) {
	case 5:
		litColor = SDL_Color { 0x4C, 0xD9, 0x64, 0xFF }; // #4CD964 Bright Green (< 60 ms)
		break;
	case 4:
		litColor = SDL_Color { 0x5C, 0xD6, 0x5C, 0xFF }; // #5CD65C Green (60..99 ms)
		break;
	case 3:
		litColor = SDL_Color { 0xFF, 0xD7, 0x40, 0xFF }; // #FFD740 Yellow (100..159 ms)
		break;
	case 2:
		litColor = SDL_Color { 0xFF, 0x8C, 0x1A, 0xFF }; // #FF8C1A Orange (160..249 ms)
		break;
	case 1:
		litColor = SDL_Color { 0xFF, 0x4D, 0x4D, 0xFF }; // #FF4D4D Red (>= 250 ms)
		break;
	default:
		break;
	}

	constexpr SDL_Color kUnknownBarFill { 0x3A, 0x3A, 0x44, 0xFF };
	constexpr SDL_Color kUnlitBarFill { 0x2A, 0x2A, 0x34, 0xFF };
	constexpr SDL_Color kBarOutline { 0x18, 0x18, 0x1F, 0xFF };

	constexpr int kBarCount = 5;
	constexpr int kBarW = 3;
	constexpr int kGap = 2;
	constexpr int kTotalW = kBarW * kBarCount + kGap * (kBarCount - 1); // 23px
	const int startX = rightX - kTotalW;
	const int heights[kBarCount] = { 4, 7, 10, 13, 16 };

	for (int i = 0; i < kBarCount; ++i) {
		SDL_Rect bar { startX + i * (kBarW + kGap), bottomY - heights[i], kBarW, heights[i] };
		if (tier == 0) {
			FillRect(r, bar, kUnknownBarFill);
			DrawRectBorder(r, bar, kBarOutline, 1);
		} else if (i < tier) {
			FillRect(r, bar, litColor);
		} else {
			FillRect(r, bar, kUnlitBarFill);
			DrawRectBorder(r, bar, kBarOutline, 1);
		}
	}
}

void DrawPingMeter(SDL_Renderer *r, int rightX, int bottomY, int pingMs)
{
	const uint16_t wirePing = (pingMs > 0) ? static_cast<uint16_t>(std::min(pingMs, 9999)) : 0xFFFFu;
	DrawRosterSignalBars(r, rightX, bottomY, wirePing);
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

	static float ComputeExocetLowercaseTScale(const stbtt_fontinfo &info)
	{
		int tx0 = 0;
		int ty0 = 0;
		int tx1 = 0;
		int ty1 = 0;
		if (stbtt_GetCodepointBox(&info, static_cast<int>('T'), &tx0, &ty0, &tx1, &ty1) == 0 || ty1 <= ty0)
			return 1.0f;
		const float capTHeight = static_cast<float>(ty1 - ty0);

		float refSum = 0.0f;
		int refCount = 0;
		for (int cp : { static_cast<int>('n'), static_cast<int>('s'), static_cast<int>('c') }) {
			int rx0 = 0;
			int ry0 = 0;
			int rx1 = 0;
			int ry1 = 0;
			if (stbtt_GetCodepointBox(&info, cp, &rx0, &ry0, &rx1, &ry1) != 0 && ry1 > ry0) {
				refSum += static_cast<float>(ry1 - ry0);
				++refCount;
			}
		}
		if (refCount == 0 || refSum <= 0.0f)
			return 1.0f;
		const float refHeight = refSum / static_cast<float>(refCount);
		return std::clamp(refHeight / capTHeight, 0.65f, 1.0f);
	}

	void SetNormalizeExocetLowercaseT(bool enable)
	{
		normalizeExocetLowercaseT_ = enable;
		lowercaseTScale_ = (enable && loaded_) ? ComputeExocetLowercaseTScale(fontInfo_) : 1.0f;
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
					if (normalizeExocetLowercaseT_)
						lowercaseTScale_ = ComputeExocetLowercaseTScale(fontInfo_);
					return true;
				}
				fontBytes_.clear();
			}
		}
		for (const std::string &diskPath : diskCandidates) {
			if (LoadFile(diskPath, fontBytes_)) {
				if (stbtt_InitFont(&fontInfo_, fontBytes_.data(), stbtt_GetFontOffsetForIndex(fontBytes_.data(), 0)) != 0) {
					loaded_ = true;
					if (normalizeExocetLowercaseT_)
						lowercaseTScale_ = ComputeExocetLowercaseTScale(fontInfo_);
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

	void DetachTextures() noexcept
	{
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
			if (normalizeExocetLowercaseT_
			    && static_cast<int>('t') >= kFirstChar && static_cast<int>('t') < kFirstChar + kCharCount) {
				const int tIdx = static_cast<int>('t') - kFirstChar;
				if (tIdx > 0) {
					stbtt_PackFontRange(&pc, ttfData, 0, static_cast<float>(clampedSize), kFirstChar, tIdx, pf.glyphs.data());
				}
				stbtt_PackFontRange(&pc, ttfData, 0, static_cast<float>(clampedSize) * lowercaseTScale_, static_cast<int>('T'), 1, pf.glyphs.data() + tIdx);
				const int afterCount = kCharCount - tIdx - 1;
				if (afterCount > 0) {
					stbtt_PackFontRange(&pc, ttfData, 0, static_cast<float>(clampedSize), static_cast<int>('t') + 1, afterCount, pf.glyphs.data() + tIdx + 1);
				}
			} else {
				stbtt_PackFontRange(&pc, ttfData, 0, static_cast<float>(clampedSize), kFirstChar, kCharCount, pf.glyphs.data());
			}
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

	// Rasterizes crisp anti-aliased glyph coverage alpha directly via stb_truetype (no outline fattening)
	// for textured + exterior-only bordered Diablo transition titles.
	bool RasterizeTextAlpha(
	    int pixelSize,
	    const std::string &text,
	    bool bold,
	    int pad,
	    std::vector<uint8_t> &outAlpha,
	    int &outW,
	    int &outH,
	    int &outAscent,
	    int &outDescent,
	    int &outOffsetX,
	    int &outOffsetY) const
	{
		outAlpha.clear();
		outW = 0;
		outH = 0;
		outAscent = 0;
		outDescent = 0;
		outOffsetX = 0;
		outOffsetY = 0;
		if (!loaded_ || text.empty())
			return false;

		const int clampedSize = ClampInt(pixelSize, 10, 72);
		const bool useTrueBold = bold && boldLoaded_;
		const stbtt_fontinfo &info = useTrueBold ? boldInfo_ : fontInfo_;
		const float scale = stbtt_ScaleForPixelHeight(&info, static_cast<float>(clampedSize));
		if (scale <= 0.0f)
			return false;

		int rawAscent = 0;
		int rawDescent = 0;
		int rawLineGap = 0;
		stbtt_GetFontVMetrics(&info, &rawAscent, &rawDescent, &rawLineGap);
		outAscent = static_cast<int>(std::ceil(static_cast<float>(rawAscent) * scale));
		outDescent = static_cast<int>(std::floor(static_cast<float>(rawDescent) * scale));

		int minX = INT_MAX;
		int minY = INT_MAX;
		int maxX = INT_MIN;
		int maxY = INT_MIN;

		struct GlyphPlacement {
			int cp = 0;
			int ix0 = 0;
			int iy0 = 0;
			int ix1 = 0;
			int iy1 = 0;
			int penIntX = 0;
			float shiftX = 0.0f;
			float glyphScale = 0.0f;
		};
		std::vector<GlyphPlacement> glyphs;
		glyphs.reserve(text.size());

		const float tScale = normalizeExocetLowercaseT_ ? lowercaseTScale_ : 1.0f;
		float penX = 0.0f;
		int prevCp = 0;
		bool prevWasRemappedLowerT = false;
		for (unsigned char rawCh : text) {
			const int rawCp = (rawCh >= kFirstChar && rawCh < kFirstChar + kCharCount) ? static_cast<int>(rawCh) : static_cast<int>('?');
			const bool isRemappedLowerT = normalizeExocetLowercaseT_ && (rawCp == static_cast<int>('t'));
			const int glyphCp = isRemappedLowerT ? static_cast<int>('T') : rawCp;
			const float glyphScale = isRemappedLowerT ? (scale * tScale) : scale;
			if (prevCp != 0) {
				const float kernScale = (prevWasRemappedLowerT || isRemappedLowerT) ? (scale * tScale) : scale;
				penX += static_cast<float>(stbtt_GetCodepointKernAdvance(&info, prevCp, glyphCp)) * kernScale;
			}
			const int penIntX = static_cast<int>(std::floor(penX));
			const float shiftX = penX - static_cast<float>(penIntX);
			int ix0 = 0;
			int iy0 = 0;
			int ix1 = 0;
			int iy1 = 0;
			stbtt_GetCodepointBitmapBoxSubpixel(&info, glyphCp, glyphScale, glyphScale, shiftX, 0.0f, &ix0, &iy0, &ix1, &iy1);
			if (ix1 > ix0 && iy1 > iy0) {
				minX = std::min(minX, penIntX + ix0);
				minY = std::min(minY, iy0);
				maxX = std::max(maxX, penIntX + ix1);
				maxY = std::max(maxY, iy1);
				glyphs.push_back(GlyphPlacement { glyphCp, ix0, iy0, ix1, iy1, penIntX, shiftX, glyphScale });
			}
			int adv = 0;
			int lsb = 0;
			stbtt_GetCodepointHMetrics(&info, glyphCp, &adv, &lsb);
			penX += static_cast<float>(adv) * glyphScale;
			prevCp = glyphCp;
			prevWasRemappedLowerT = isRemappedLowerT;
		}

		if (glyphs.empty() || maxX <= minX || maxY <= minY)
			return false;

		const int safePad = std::max(0, pad);
		outW = (maxX - minX) + safePad * 2;
		outH = (maxY - minY) + safePad * 2;
		outOffsetX = minX - safePad;
		outOffsetY = minY - safePad;
		outAlpha.assign(static_cast<size_t>(outW) * static_cast<size_t>(outH), 0);

		std::vector<unsigned char> tmpGlyph;
		for (const GlyphPlacement &gp : glyphs) {
			const int gw = gp.ix1 - gp.ix0;
			const int gh = gp.iy1 - gp.iy0;
			if (gw <= 0 || gh <= 0)
				continue;
			tmpGlyph.assign(static_cast<size_t>(gw) * static_cast<size_t>(gh), 0);
			stbtt_MakeCodepointBitmapSubpixel(&info, tmpGlyph.data(), gw, gh, gw, gp.glyphScale, gp.glyphScale, gp.shiftX, 0.0f, gp.cp);
			const int dstBaseX = (gp.penIntX + gp.ix0) - minX + safePad;
			const int dstBaseY = gp.iy0 - minY + safePad;
			for (int gy = 0; gy < gh; ++gy) {
				const int dy = dstBaseY + gy;
				if (dy < 0 || dy >= outH)
					continue;
				for (int gx = 0; gx < gw; ++gx) {
					const int dx = dstBaseX + gx;
					if (dx < 0 || dx >= outW)
						continue;
					const uint8_t rawA = tmpGlyph[static_cast<size_t>(gy) * static_cast<size_t>(gw) + static_cast<size_t>(gx)];
					if (rawA == 0)
						continue;
					const float aNorm = static_cast<float>(rawA) / 255.0f;
					const uint8_t liftedA = static_cast<uint8_t>(ClampRound(std::pow(aNorm, 0.85f) * 255.0f, 0, 255));
					uint8_t &dst = outAlpha[static_cast<size_t>(dy) * static_cast<size_t>(outW) + static_cast<size_t>(dx)];
					if (liftedA > dst)
						dst = liftedA;
				}
			}
		}
		return true;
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

	int GetAscent(int pixelSize, bool bold = false)
	{
		const PackedFont *pf = GetFont(pixelSize, bold);
		return (pf != nullptr) ? pf->ascent : static_cast<int>(std::ceil(static_cast<float>(pixelSize) * 0.80f));
	}

	int GetDescent(int pixelSize, bool bold = false)
	{
		const PackedFont *pf = GetFont(pixelSize, bold);
		return (pf != nullptr) ? pf->descent : -static_cast<int>(std::ceil(static_cast<float>(pixelSize) * 0.20f));
	}

	float GetDigitVisualHeight(int pixelSize, bool bold = false)
	{
		const PackedFont *pf = GetFont(pixelSize, bold);
		if (pf == nullptr)
			return static_cast<float>(pixelSize) * 0.72f;
		float maxH = 0.0f;
		for (unsigned char ch = '0'; ch <= '9'; ++ch) {
			if (ch < kFirstChar || ch >= kFirstChar + kCharCount)
				continue;
			const stbtt_packedchar &g = pf->glyphs[ch - kFirstChar];
			const float h = g.yoff2 - g.yoff;
			if (h > maxH)
				maxH = h;
		}
		if (maxH <= 0.5f)
			return static_cast<float>(pf->ascent);
		return maxH;
	}

	int DrawTextAtBaseline(int pixelSize, int x, int baselineY, const std::string &text, SDL_Color color, bool bold = false, bool dropShadow = false)
	{
		const int topY = baselineY - GetAscent(pixelSize, bold);
		return DrawText(pixelSize, x, topY, text, color, bold, dropShadow);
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
	bool normalizeExocetLowercaseT_ = false;
	float lowercaseTScale_ = 1.0f;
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

	void Init(SDL_Renderer *sdlRenderer, bool allowPaletteMutation = true)
	{
		Clear();
		renderer_ = sdlRenderer;

		// Highest priority: TrueType Diablo Exocet font (assets/fonts/excocet.ttf / Exocet.ttf) from dx-eternity.mpq or disk
		const std::vector<std::string> mpqCandidates = {
			"assets\\fonts\\excocet.ttf",
			"assets/fonts/excocet.ttf",
			"assets\\fonts\\Excocet.ttf",
			"assets/fonts/Excocet.ttf",
			"assets\\fonts\\exocet.ttf",
			"assets/fonts/exocet.ttf",
			"assets\\fonts\\Exocet.ttf",
			"assets/fonts/Exocet.ttf",
			"fonts\\excocet.ttf",
			"fonts/excocet.ttf",
			"fonts\\exocet.ttf",
			"fonts/exocet.ttf",
			"fonts\\Exocet.ttf",
			"fonts/Exocet.ttf",
		};
		std::vector<std::string> diskCandidates = {
			"assets/fonts/excocet.ttf",
			"assets/fonts/Excocet.ttf",
			"assets/fonts/exocet.ttf",
			"assets/fonts/Exocet.ttf",
			"misc/assets/fonts/excocet.ttf",
			"misc/assets/fonts/Excocet.ttf",
			"misc/assets/fonts/exocet.ttf",
			"misc/assets/fonts/Exocet.ttf",
		};
		if (!paths::BasePath().empty()) {
			diskCandidates.push_back(paths::BasePath() + "assets/fonts/excocet.ttf");
			diskCandidates.push_back(paths::BasePath() + "assets/fonts/Excocet.ttf");
			diskCandidates.push_back(paths::BasePath() + "assets/fonts/exocet.ttf");
			diskCandidates.push_back(paths::BasePath() + "assets/fonts/Exocet.ttf");
			diskCandidates.push_back(paths::BasePath() + "fonts/excocet.ttf");
			diskCandidates.push_back(paths::BasePath() + "fonts/Exocet.ttf");
		}
		if (!paths::AssetsPath().empty()) {
			diskCandidates.push_back(paths::AssetsPath() + "assets/fonts/excocet.ttf");
			diskCandidates.push_back(paths::AssetsPath() + "assets/fonts/Excocet.ttf");
			diskCandidates.push_back(paths::AssetsPath() + "assets/fonts/exocet.ttf");
			diskCandidates.push_back(paths::AssetsPath() + "assets/fonts/Exocet.ttf");
			diskCandidates.push_back(paths::AssetsPath() + "fonts/excocet.ttf");
			diskCandidates.push_back(paths::AssetsPath() + "fonts/Exocet.ttf");
		}
		exocetTtf_.SetNormalizeExocetLowercaseT(true);
		exocetTtf_.InitFromCustomPaths(sdlRenderer, mpqCandidates, diskCandidates);

		// Ensure orig_palette has a valid bright UI palette for PCX fallback luminance extraction
		// when running inside DiabloUI/Lobby (NEVER mutate the live 8-bit gameplay palette in-game).
		if (allowPaletteMutation) {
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
		for (auto &kv : transitionCache_) {
			if (kv.second.texture != nullptr) {
				SDL_DestroyTexture(kv.second.texture);
				kv.second.texture = nullptr;
			}
		}
		transitionCache_.clear();
		refCapH_ = 0;
		refTopY_ = 0;
		renderer_ = nullptr;
	}

	void DetachTextures() noexcept
	{
		exocetTtf_.DetachTextures();
		cache_.clear();
		transitionCache_.clear();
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
			const int maxW = std::max(12, rect.w - 10);
			const int maxPx = ClampInt(std::min(ClampRound(static_cast<float>(targetHeight) * 1.22f, 16, 48), std::max(16, rect.h - 4)), 16, 48);
			int px = maxPx;
			while (px > 16 && exocetTtf_.MeasureText(px, text, false) > maxW) {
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
			const int maxPx = ClampInt(std::min(ClampRound(static_cast<float>(targetHeight) * 1.20f, 16, 48), std::max(16, rect.h - 4)), 16, 48);
			int px = maxPx;
			while (px > 16 && exocetTtf_.MeasureText(px, text, false) > safeMaxW) {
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

	bool DrawVertCenteredRight(
	    LobbyFontCache &fallback,
	    int rightX,
	    const SDL_Rect &rect,
	    int maxWidth,
	    int targetHeight,
	    const std::string &text,
	    SDL_Color tint,
	    bool dropShadow = true)
	{
		if (exocetTtf_.IsLoaded()) {
			const int safeMaxW = std::max(12, maxWidth);
			const int maxPx = ClampInt(std::min(ClampRound(static_cast<float>(targetHeight) * 1.20f, 16, 48), std::max(16, rect.h - 4)), 16, 48);
			int px = maxPx;
			while (px > 16 && exocetTtf_.MeasureText(px, text, false) > safeMaxW) {
				--px;
			}
			const int tw = exocetTtf_.MeasureText(px, text, false);
			const int drawX = std::max(rect.x, rightX - tw);
			exocetTtf_.DrawTextVertCentered(px, drawX, rect, text, tint, false, dropShadow);
			return true;
		}

		EnsureRefMetrics();
		const DiabloTextTex *tex = GetOrRender(text);
		if (tex == nullptr || tex->texture == nullptr || tex->w <= 0 || tex->h <= 0) {
			const int tw = fallback.MeasureText(targetHeight, text, true);
			fallback.DrawTextVertCentered(targetHeight, std::max(rect.x, rightX - tw), rect, text, tint, true, dropShadow);
			return false;
		}

		const int refH = (refCapH_ > 0) ? refCapH_ : tex->h;
		const int maxH = std::max(10, std::min(targetHeight, rect.h - 4));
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
			std::max(rect.x, rightX - drawW),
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

	void DrawLabeledTabularClock(
	    LobbyFontCache &fallback,
	    const SDL_Rect &rect,
	    int targetHeight,
	    const std::string &label,
	    const std::string &hhmmss,
	    SDL_Color labelTint,
	    SDL_Color clockTint,
	    bool dropShadow = true,
	    const std::string &versionPrefix = {},
	    SDL_Color versionTint = LobbyPalette::TextMuted)
	{
		LobbyFontCache &clockFont = exocetTtf_.IsLoaded() ? exocetTtf_ : fallback;
		const bool clockBold = !exocetTtf_.IsLoaded();
		LobbyFontCache &versionFont = fallback;
		constexpr bool versionBold = false;
		const int rightPad = 4;
		const int leftPad = 2;
		const int safeMaxW = std::max(40, rect.w - rightPad - leftPad);
		const bool hasVersion = !versionPrefix.empty();
		const std::string sepText = "  |  ";
		const int maxVerPx = std::max(10, rect.h - 4);

		int px = exocetTtf_.IsLoaded()
		    ? ClampInt(std::min(ClampRound(static_cast<float>(targetHeight) * 1.20f, 14, 48), std::max(14, rect.h - 4)), 11, 48)
		    : ClampInt(std::min(targetHeight, std::max(12, rect.h - 4)), 10, 48);

		auto matchVersionPixelSize = [&](int clockPx) -> int {
			if (!hasVersion)
				return clockPx;
			const float targetDigitH = clockFont.GetDigitVisualHeight(clockPx, clockBold);
			const float probeDigitH = std::max(1.0f, versionFont.GetDigitVisualHeight(clockPx, versionBold));
			int bestPx = ClampInt(ClampRound(static_cast<float>(clockPx) * (targetDigitH / probeDigitH), 10, maxVerPx), 10, maxVerPx);
			float bestErr = std::fabs(versionFont.GetDigitVisualHeight(bestPx, versionBold) - targetDigitH);
			for (int delta = -2; delta <= 2; ++delta) {
				const int cand = ClampInt(bestPx + delta, 10, maxVerPx);
				const float err = std::fabs(versionFont.GetDigitVisualHeight(cand, versionBold) - targetDigitH);
				if (err < bestErr) {
					bestErr = err;
					bestPx = cand;
				}
			}
			return bestPx;
		};

		auto computeFixedLayout = [&](int sizePx, int &outVerPx, int &outVerW, int &outSepW, int &outLabelW, int &outGapW, int &outDigitW, int &outColonW, int &outClockW) {
			outVerPx = matchVersionPixelSize(sizePx);
			outVerW = hasVersion ? versionFont.MeasureText(outVerPx, versionPrefix, versionBold) : 0;
			outSepW = hasVersion ? versionFont.MeasureText(outVerPx, sepText, versionBold) : 0;
			outLabelW = clockFont.MeasureText(sizePx, label, clockBold);
			outGapW = std::max(6, clockFont.MeasureText(sizePx, " ", clockBold) + 2);
			outDigitW = 1;
			for (char d = '0'; d <= '9'; ++d) {
				const std::string s(1, d);
				outDigitW = std::max(outDigitW, clockFont.MeasureText(sizePx, s, clockBold));
			}
			outColonW = std::max(3, clockFont.MeasureText(sizePx, ":", clockBold));
			outClockW = 6 * outDigitW + 2 * outColonW;
		};

		int verPx = px;
		int verW = 0;
		int sepW = 0;
		int labelW = 0;
		int gapW = 0;
		int digitW = 0;
		int colonW = 0;
		int clockW = 0;
		computeFixedLayout(px, verPx, verW, sepW, labelW, gapW, digitW, colonW, clockW);
		while (px > 15 && (verW + sepW + labelW + gapW + clockW) > safeMaxW) {
			--px;
			computeFixedLayout(px, verPx, verW, sepW, labelW, gapW, digitW, colonW, clockW);
		}

		// Shared exact pixel baseline anchored on the vertically centered clock digits
		const int clockAscent = clockFont.GetAscent(px, clockBold);
		const int clockDescent = clockFont.GetDescent(px, clockBold);
		const int clockTopY = rect.y + (rect.h - (clockAscent - clockDescent)) / 2;
		const int sharedBaselineY = clockTopY + clockAscent;

		// Decoupled static lobby.ttf version + Exocet label anchor + fixed-width right-aligned tabular HH:MM:SS box
		const int rightX = rect.x + rect.w - rightPad;
		const int prefixTotalW = verW + sepW + labelW + gapW;
		const int clockStartX = std::max(rect.x + leftPad + prefixTotalW, rightX - clockW);
		const int labelX = std::max(rect.x + leftPad + verW + sepW, clockStartX - gapW - labelW);

		if (hasVersion) {
			const int sepX = std::max(rect.x + leftPad + verW, labelX - sepW);
			const int verX = std::max(rect.x + leftPad, sepX - verW);
			versionFont.DrawTextAtBaseline(verPx, verX, sharedBaselineY, versionPrefix, versionTint, versionBold, dropShadow);
			versionFont.DrawTextAtBaseline(verPx, sepX, sharedBaselineY, sepText, LobbyPalette::TextDim, versionBold, dropShadow);
		}
		clockFont.DrawTextAtBaseline(px, labelX, sharedBaselineY, label, labelTint, clockBold, dropShadow);

		int slotX = clockStartX;
		for (size_t i = 0; i < hhmmss.size(); ++i) {
			const char ch = hhmmss[i];
			const std::string glyph(1, ch);
			const int slotW = (ch == ':') ? colonW : digitW;
			const int glyphW = clockFont.MeasureText(px, glyph, clockBold);
			const int glyphX = slotX + (slotW - glyphW) / 2;
			clockFont.DrawTextAtBaseline(px, glyphX, sharedBaselineY, glyph, clockTint, clockBold, dropShadow);
			slotX += slotW;
		}
	}

	void DrawTransitionStatus(
	    LobbyFontCache &fallback,
	    int vpW,
	    int vpH,
	    const std::string &baseText,
	    unsigned dotCount,
	    uint8_t alpha = 255,
	    const std::string &subtitleText = {})
	{
		if (alpha == 0)
			return;
		const int safeW = std::max(320, vpW);
		const int safeH = std::max(240, vpH);
		const int maxTextW = std::max(160, safeW - 64);
		const unsigned clampedDots = static_cast<unsigned>(ClampInt(static_cast<int>(dotCount), 1, 3));
		const std::string fullRef = baseText + "...";
		std::string label = baseText;
		label.append(clampedDots, '.');

		const bool useExocet = exocetTtf_.IsLoaded();
		LobbyFontCache &titleFont = useExocet ? exocetTtf_ : fallback;
		const bool titleBold = !useExocet;

		int px = ClampInt(ClampRound(static_cast<float>(safeH) * 0.048f, 32, 52), 28, 56);
		const int minTitlePx = useExocet ? 24 : 22;
		while (px > minTitlePx && titleFont.MeasureText(px, fullRef, titleBold) > maxTextW) {
			--px;
		}
		const int fullW = titleFont.MeasureText(px, fullRef, titleBold);
		const int textX = std::max(16, (safeW - fullW) / 2);

		const TransitionTitleTex *cached = GetOrBuildTransitionTexture(titleFont, px, titleBold, useExocet, label);
		if (cached != nullptr && cached->texture != nullptr && cached->w > 0 && cached->h > 0) {
			const int th = std::max(1, cached->ascent - cached->descent);
			const int baselineY = (safeH - th) / 2 + cached->ascent;
			SDL_Rect dst {
				textX + cached->offsetX,
				baselineY + cached->offsetY,
				cached->w,
				cached->h
			};
			// Subtle dark drop shadow behind textured + gold-bordered glyphs over #000000
			const uint8_t shadowAlpha = static_cast<uint8_t>((195u * static_cast<unsigned>(alpha)) / 255u);
			SDL_Rect shadowDst { dst.x + 2, dst.y + 3, dst.w, dst.h };
			SDL_SetTextureColorMod(cached->texture, 18, 4, 4);
			SDL_SetTextureAlphaMod(cached->texture, shadowAlpha);
			SDL_RenderCopy(renderer_, cached->texture, nullptr, &shadowDst);

			SDL_SetTextureColorMod(cached->texture, 255, 255, 255);
			SDL_SetTextureAlphaMod(cached->texture, alpha);
			SDL_RenderCopy(renderer_, cached->texture, nullptr, &dst);
		} else {
			// Fallback if rasterization failed: classic Diablo crimson (~15% darker) + shadow
			const uint8_t outerAlpha = static_cast<uint8_t>((200u * static_cast<unsigned>(alpha)) / 255u);
			const SDL_Color shadowOuter { 38, 6, 6, outerAlpha };
			const SDL_Color shadowInner { 76, 12, 12, alpha };
			const SDL_Color diabloRed { 182, 32, 29, alpha };
			const SDL_Rect centerRect { 0, 0, safeW, safeH };
			const SDL_Rect shadowOuterRect { 3, 3, safeW, safeH };
			const SDL_Rect shadowInnerRect { 2, 2, safeW, safeH };
			titleFont.DrawTextVertCentered(px, textX + 3, shadowOuterRect, label, shadowOuter, titleBold, /*dropShadow=*/false);
			titleFont.DrawTextVertCentered(px, textX + 2, shadowInnerRect, label, shadowInner, titleBold, /*dropShadow=*/false);
			titleFont.DrawTextVertCentered(px, textX, centerRect, label, diabloRed, titleBold, /*dropShadow=*/false);
		}

		if (!subtitleText.empty()) {
			// Enforce global minimum readable font floor (18px @ 480p..720p, 21px @ 1080p)
			const int minFloor = ComputeLobbyMinFontFloor(safeW);
			const int subPx = std::max(minFloor, ClampInt(ClampRound(static_cast<float>(px) * 0.42f, minFloor, 22), minFloor, 24));
			const int subOffsetY = px + 30;
			const SDL_Rect subRect { 0, subOffsetY, safeW, safeH };
			const SDL_Rect subShadowRect { 1, subOffsetY + 1, safeW, safeH };
			const SDL_Color subShadow { 16, 4, 4, static_cast<uint8_t>((190u * static_cast<unsigned>(alpha)) / 255u) };
			const SDL_Color subColor { 168, 156, 140, static_cast<uint8_t>((210u * static_cast<unsigned>(alpha)) / 255u) };
			const int subW = fallback.MeasureText(subPx, subtitleText, false);
			const int subX = std::max(16, (safeW - subW) / 2);
			fallback.DrawTextVertCentered(subPx, subX + 1, subShadowRect, subtitleText, subShadow, /*bold=*/false, /*dropShadow=*/false);
			fallback.DrawTextVertCentered(subPx, subX, subRect, subtitleText, subColor, /*bold=*/false, /*dropShadow=*/false);
		}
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

	struct TransitionTitleTex {
		SDL_Texture *texture = nullptr;
		int w = 0;
		int h = 0;
		int ascent = 0;
		int descent = 0;
		int offsetX = 0;
		int offsetY = 0;
	};

	const TransitionTitleTex *GetOrBuildTransitionTexture(
	    const LobbyFontCache &srcFont,
	    int px,
	    bool bold,
	    bool useExocet,
	    const std::string &label)
	{
		if (renderer_ == nullptr || label.empty())
			return nullptr;
		const std::string key = label + "|" + std::to_string(px) + "|" + (bold ? "B" : "R") + "|" + (useExocet ? "E" : "F");
		auto it = transitionCache_.find(key);
		if (it != transitionCache_.end())
			return &it->second;

		if (transitionCache_.size() >= 48) {
			for (auto &kv : transitionCache_) {
				if (kv.second.texture != nullptr)
					SDL_DestroyTexture(kv.second.texture);
			}
			transitionCache_.clear();
		}

		std::vector<uint8_t> glyphAlpha;
		int w = 0;
		int h = 0;
		int ascent = 0;
		int descent = 0;
		int offX = 0;
		int offY = 0;
		if (!srcFont.RasterizeTextAlpha(px, label, bold, /*pad=*/3, glyphAlpha, w, h, ascent, descent, offX, offY) || w <= 0 || h <= 0) {
			return nullptr;
		}

		// Crisp 1-2px exterior-only morphological border kernel (radius 2 circular disk).
		// Composited strictly BEHIND glyph interior (interior OVER exterior) so glyph strokes never thicken.
		std::vector<float> borderAlpha(static_cast<size_t>(w) * static_cast<size_t>(h), 0.0f);
		for (int y = 0; y < h; ++y) {
			for (int x = 0; x < w; ++x) {
				float maxA = 0.0f;
				for (int dy = -2; dy <= 2; ++dy) {
					const int ny = y + dy;
					if (ny < 0 || ny >= h)
						continue;
					for (int dx = -2; dx <= 2; ++dx) {
						const int d2 = dx * dx + dy * dy;
						if (d2 == 0 || d2 > 4)
							continue;
						const int nx = x + dx;
						if (nx < 0 || nx >= w)
							continue;
						const uint8_t na = glyphAlpha[static_cast<size_t>(ny) * static_cast<size_t>(w) + static_cast<size_t>(nx)];
						if (na == 0)
							continue;
						const float weight = (d2 <= 2) ? 1.0f : 0.70f;
						const float cand = (static_cast<float>(na) / 255.0f) * weight;
						if (cand > maxA)
							maxA = cand;
					}
				}
				borderAlpha[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] = maxA;
			}
		}

		const ButtonPcxPixels &btnPcx = GetSharedButtonPcxPixels();
		std::vector<uint8_t> rgba(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 0);

		for (int y = 0; y < h; ++y) {
			const float vFrac = (h > 1) ? (static_cast<float>(y) / static_cast<float>(h - 1)) : 0.5f;
			// Dark volcanic obsidian / smoked-graphite vertical gradient for exterior outline (#4A4E58 -> #18191E)
			const float bdR = 74.0f + (24.0f - 74.0f) * vFrac;
			const float bdG = 78.0f + (25.0f - 78.0f) * vFrac;
			const float bdB = 88.0f + (30.0f - 88.0f) * vFrac;

			for (int x = 0; x < w; ++x) {
				const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
				const float fgA = static_cast<float>(glyphAlpha[idx]) / 255.0f;
				const float bdA = borderAlpha[idx];
				if (fgA <= 1e-4f && bdA <= 1e-4f)
					continue;

				float fgR = 214.0f;
				float fgG = 38.0f;
				float fgB = 34.0f;
				if (btnPcx.valid && btnPcx.w > 0 && btnPcx.h > 0) {
					const int tx = x % btnPcx.w;
					const int ty = y % btnPcx.h;
					const size_t pIdx = (static_cast<size_t>(ty) * static_cast<size_t>(btnPcx.w) + static_cast<size_t>(tx)) * 4u;
					const float sr = static_cast<float>(btnPcx.rgba[pIdx + 0]);
					const float sg = static_cast<float>(btnPcx.rgba[pIdx + 1]);
					const float sb = static_cast<float>(btnPcx.rgba[pIdx + 2]);
					// Brightness/contrast lift preserving reddish ui_art\button.pcx texture over #000000
					fgR = std::clamp(sr * 1.48f + 30.0f, 0.0f, 255.0f);
					fgG = std::clamp(sg * 1.12f + 6.0f, 0.0f, 255.0f);
					fgB = std::clamp(sb * 1.08f + 4.0f, 0.0f, 255.0f);
				}
				// Darken interior crimson stone by ~15% so letters read deeper/richer over #000000
				// while preserving the crisp exterior-only obsidian/smoked-graphite outline untouched.
				constexpr float kTransitionInteriorDarken = 0.85f;
				fgR *= kTransitionInteriorDarken;
				fgG *= kTransitionInteriorDarken;
				fgB *= kTransitionInteriorDarken;

				const float outA = fgA + bdA * (1.0f - fgA);
				if (outA <= 1e-4f)
					continue;
				const float invA = 1.0f / outA;
				const float outR = (fgR * fgA + bdR * bdA * (1.0f - fgA)) * invA;
				const float outG = (fgG * fgA + bdG * bdA * (1.0f - fgA)) * invA;
				const float outB = (fgB * fgA + bdB * bdA * (1.0f - fgA)) * invA;

				const size_t outIdx = idx * 4u;
				rgba[outIdx + 0] = static_cast<uint8_t>(ClampRound(outR, 0, 255));
				rgba[outIdx + 1] = static_cast<uint8_t>(ClampRound(outG, 0, 255));
				rgba[outIdx + 2] = static_cast<uint8_t>(ClampRound(outB, 0, 255));
				rgba[outIdx + 3] = static_cast<uint8_t>(ClampRound(outA * 255.0f, 0, 255));
			}
		}

		TransitionTitleTex result;
		result.texture = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
		if (result.texture == nullptr)
			return nullptr;
		SDL_UpdateTexture(result.texture, nullptr, rgba.data(), w * 4);
		SDL_SetTextureBlendMode(result.texture, SDL_BLENDMODE_BLEND);
#if SDL_VERSION_ATLEAST(2, 0, 12)
		SDL_SetTextureScaleMode(result.texture, SDL_ScaleModeLinear);
#endif
		result.w = w;
		result.h = h;
		result.ascent = ascent;
		result.descent = descent;
		result.offsetX = offX;
		result.offsetY = offY;

		auto [insertedIt, _] = transitionCache_.emplace(key, result);
		return &insertedIt->second;
	}

	SDL_Renderer *renderer_ = nullptr;
	std::unordered_map<std::string, DiabloTextTex> cache_;
	std::unordered_map<std::string, TransitionTitleTex> transitionCache_;
};

using LobbyTexture = ManagedTextureHandle<SDL_Texture *, SDL_DestroyTexture>;

struct LobbyVisualAsset {
	AnimatedGifAsset gif;
	LobbyTexture staticTex;

	void Destroy()
	{
		gif.Clear();
		staticTex.Destroy();
	}

	void DetachTextures() noexcept
	{
		gif.DetachTextures();
		staticTex.Detach();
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

	int VisibleMinY() const
	{
		if (gif.IsLoaded() && gif.GetCurrentTexture() != nullptr)
			return gif.VisibleMinY();
		return 0;
	}

	int VisibleMaxY() const
	{
		if (gif.IsLoaded() && gif.GetCurrentTexture() != nullptr)
			return gif.VisibleMaxY();
		return std::max(0, staticTex.h - 1);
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
	LobbyTexture stoneBtnTex;
	std::string loadedPortraitClass;

	void Destroy()
	{
		logo.Destroy();
		chatBg.Destroy();
		heroPortrait.Destroy();
		stoneBtnTex.Destroy();
	}

	void DetachTextures() noexcept
	{
		logo.DetachTextures();
		chatBg.DetachTextures();
		heroPortrait.Detach();
		stoneBtnTex.Detach();
	}

	~LobbyAssets()
	{
		Destroy();
	}

	// Builds one cached dark-grey/charcoal carved-stone SDL_Texture from the shared ui_art\button.pcx slab,
	// recoloring its luminance grain onto a low-contrast slate ramp (~#1E1E22..#36363C) so labels stay crisp.
	static LobbyTexture BuildStoneButtonTexture(SDL_Renderer *r)
	{
		LobbyTexture out;
		if (r == nullptr)
			return out;
		const ButtonPcxPixels &pcx = GetSharedButtonPcxPixels();
		if (!pcx.valid || pcx.w <= 0 || pcx.h <= 0)
			return out;

		const size_t pxCount = static_cast<size_t>(pcx.w) * static_cast<size_t>(pcx.h);
		std::vector<float> luma(pxCount, 0.0f);
		float minL = 255.0f;
		float maxL = 0.0f;
		for (size_t i = 0; i < pxCount; ++i) {
			const float sr = static_cast<float>(pcx.rgba[i * 4u + 0]);
			const float sg = static_cast<float>(pcx.rgba[i * 4u + 1]);
			const float sb = static_cast<float>(pcx.rgba[i * 4u + 2]);
			const float lum = 0.299f * sr + 0.587f * sg + 0.114f * sb;
			luma[i] = lum;
			if (lum < minL)
				minL = lum;
			if (lum > maxL)
				maxL = lum;
		}
		const float range = std::max(1.0f, maxL - minL);

		std::vector<uint8_t> slateRgba(pxCount * 4u, 255);
		for (size_t i = 0; i < pxCount; ++i) {
			const float t = std::clamp((luma[i] - minL) / range, 0.0f, 1.0f);
			// Dark charcoal/slate ramp #1E1E22 (30,30,34) -> #36363C (54,54,60)
			slateRgba[i * 4u + 0] = static_cast<uint8_t>(ClampRound(30.0f + t * 24.0f, 30, 54));
			slateRgba[i * 4u + 1] = static_cast<uint8_t>(ClampRound(30.0f + t * 24.0f, 30, 54));
			slateRgba[i * 4u + 2] = static_cast<uint8_t>(ClampRound(34.0f + t * 26.0f, 34, 60));
			slateRgba[i * 4u + 3] = 255;
		}

		out.tex = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, pcx.w, pcx.h);
		if (out.tex != nullptr) {
			SDL_UpdateTexture(out.tex, nullptr, slateRgba.data(), pcx.w * 4);
			SDL_SetTextureBlendMode(out.tex, SDL_BLENDMODE_BLEND);
#if SDL_VERSION_ATLEAST(2, 0, 12)
			SDL_SetTextureScaleMode(out.tex, SDL_ScaleModeLinear);
#endif
			out.w = pcx.w;
			out.h = pcx.h;
		}
		return out;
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
			if (surf == nullptr || surf->w <= 0 || surf->h <= 0) {
				if (surf != nullptr)
					SDL_FreeSurface(surf);
				return false;
			}
			out.tex = SDL_CreateTextureFromSurface(r, surf);
			const int surfW = surf->w;
			const int surfH = surf->h;
			SDL_FreeSurface(surf);
			if (out.tex != nullptr) {
				out.w = surfW;
				out.h = surfH;
				SDL_SetTextureBlendMode(out.tex, SDL_BLENDMODE_BLEND);
#if SDL_VERSION_ATLEAST(2, 0, 12)
				SDL_SetTextureScaleMode(out.tex, SDL_ScaleModeLinear);
#endif
				return true;
			}
			out.w = 0;
			out.h = 0;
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
		SDL_FreeSurface(rgbaSurf);
		if (out.tex != nullptr) {
			out.w = w;
			out.h = h;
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

		// 1. Prefer high-color PNG overrides from dx-eternity.mpq (matches diabloui.cpp:LoadHeros,
		//    including ui_art\monk.png for HeroClass::Monk and ui_art\slayer.png for Slayer/Barbarian).
		for (const LobbyPortraitCandidate &cand : GetLobbyHeroPortraitPngCandidates(heroCls)) {
			out = LoadPngFromMpqOrDisk(r, cand.mpqPath.c_str(), cand.slashPath.c_str());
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
		stoneBtnTex.Destroy();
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
		stoneBtnTex = BuildStoneButtonTexture(r);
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
		stoneBtnTex.Destroy();
		stoneBtnTex = BuildStoneButtonTexture(r);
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

struct PollOptionHit {
	uint8_t optionIndex = 0;
	SDL_Rect rect {};
};

struct FriendRowHit {
	std::string displayName;
	std::string currentGameName;
	SDL_Rect rowRect {};
	SDL_Rect whisperBtnRect {};
	SDL_Rect joinBtnRect {};
	SDL_Rect removeBtnRect {};
};

struct ChatVisualSeg {
	size_t msgIndex = 0;
	size_t charStart = 0;
	size_t charLen = 0;
	std::string text;
	int x = 0;
	int y = 0;
	int w = 0;
	int h = 0;
	int fontSize = 18;
	bool bold = false;
};

struct ChatSelectableMsg {
	size_t msgIndex = 0;
	std::string fullText;
};

struct LobbyHitRegions {
	std::vector<TabHit> tabs;
	SDL_Rect addTabRect {};

	std::vector<PollOptionHit> pollOptionBtns;

	std::vector<SenderHit> chatSenders;
	std::vector<ChatMsgHit> chatMessages;
	std::vector<ChatVisualSeg> chatVisSegs;
	std::vector<ChatSelectableMsg> chatSelectableMsgs;
	int chatContentHeight = 0;
	int chatViewHeight = 0;

	std::vector<RosterRowHit> rosterRows;
	int rosterContentHeight = 0;
	int rosterViewHeight = 0;
	int rosterRowStride = 40;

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
	int presetRowStride = 62;

	// Create drawer
	SDL_Rect cgNameInputRect {};
	SDL_Rect cgRandomBtnRect {};
	SDL_Rect cgPassInputRect {};
	std::array<SDL_Rect, 4> cgDiffBtns {};
	std::array<SDL_Rect, 3> cgPlayerBtns {};
	std::array<SDL_Rect, 2> cgSpeedBtns {};
	SDL_Rect cgLevelDiffToggleRect {};
	SDL_Rect cgLevelDiffInputRect {};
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
	int joinRowHeight = 44;
	SDL_Rect joinPassInputRect {};
	SDL_Rect joinSubmitBtnRect {};

	// Feedback drawer
	std::array<SDL_Rect, 4> fbCatBtns {};
	SDL_Rect fbInputRect {};
	SDL_Rect fbInputInnerRect {};
	int fbLineHeight = 20;
	SDL_Rect fbCancelBtnRect {};
	SDL_Rect fbSubmitBtnRect {};

	// Friends drawer
	SDL_Rect friendsAddInputRect {};
	SDL_Rect friendsAddBtnRect {};
	SDL_Rect friendsListBoxRect {};
	std::vector<FriendRowHit> friendsRows;
	int friendsContentHeight = 0;
	int friendsViewHeight = 0;
	int friendsRowStride = 64;

	void Reset()
	{
		tabs.clear();
		addTabRect = {};
		pollOptionBtns.clear();
		chatSenders.clear();
		chatMessages.clear();
		chatVisSegs.clear();
		chatSelectableMsgs.clear();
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
		cgSpeedBtns = {};
		cgLevelDiffToggleRect = {};
		cgLevelDiffInputRect = {};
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
		fbInputInnerRect = {};
		fbLineHeight = 20;
		fbCancelBtnRect = {};
		fbSubmitBtnRect = {};
		friendsAddInputRect = {};
		friendsAddBtnRect = {};
		friendsListBoxRect = {};
		friendsRows.clear();
	}
};

// ============================================================================
// CREATE GAME PERSISTENCE (A63) & LOBBY TRANSITION HELPERS
// ============================================================================

using LobbyTransitionRunner = std::function<void(const std::string &, const std::function<void()> &)>;

int CreateGameDifficultyToIndex(const std::string &diff)
{
	if (diff == "Nightmare")
		return 1;
	if (diff == "Hell")
		return 2;
	if (diff == "Torment")
		return 3;
	return 0; // Normal
}

std::string CreateGameDifficultyFromIndex(int idx)
{
	switch (ClampInt(idx, 0, 3)) {
	case 1:
		return "Nightmare";
	case 2:
		return "Hell";
	case 3:
		return "Torment";
	case 0:
	default:
		return "Normal";
	}
}

void PersistCreateGameSettings(const LobbyState &state)
{
	sgOptions.Network.lastCreateGameDifficulty = ClampInt(CreateGameDifficultyToIndex(state.createDifficulty), 0, 3);
	sgOptions.Network.lastCreateGameMaxPlayers = ClampInt(state.createMaxPlayers, 2, 4);
	sgOptions.Network.lastCreateGameSpeed = ClampInt(static_cast<int>(state.createGameSpeed), 0, 1);
	SaveOptions();
}

std::vector<const LobbyGame *> GetFilteredJoinGames(const LobbyState &state)
{
	const std::string q = ToLowerAscii(TrimAscii(state.joinFilterText));
	std::vector<const LobbyGame *> filtered;
	filtered.reserve(state.games.size());
	for (const LobbyGame &g : state.games) {
		if (q.empty() || ToLowerAscii(g.name).find(q) != std::string::npos || ToLowerAscii(g.difficulty).find(q) != std::string::npos) {
			filtered.push_back(&g);
		}
	}
	return filtered;
}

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
	// A63 + A54: Restore last non-secret Create Game settings (strictly clamped to valid bounds; never passwords)
	s.createDifficulty = CreateGameDifficultyFromIndex(ClampInt(sgOptions.Network.lastCreateGameDifficulty, 0, 3));
	s.createMaxPlayers = ClampInt(sgOptions.Network.lastCreateGameMaxPlayers, 2, 4);
	s.createGameSpeed = static_cast<uint8_t>(ClampInt(sgOptions.Network.lastCreateGameSpeed, 0, 1));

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
			    { LobbyMessageType::System, "16:02", "", "Joining channel: #General (eternal.monster Closed Realm)", "", realm::CHAT_FLAG_SYSTEM, 0, 0, 0 },
			    { LobbyMessageType::System, "16:02", "", "Type /help for available chat commands.", "", realm::CHAT_FLAG_SYSTEM, 0, 0, 0 },
			    { LobbyMessageType::Player, "16:03", "Valkor", "LF1M Mage or Monk for Torment Sanctum clears.", "Warrior", realm::CHAT_FLAG_TORMENT_CROWN, 3, 0, 0 },
			    { LobbyMessageType::Player, "16:04", "Sera_Ash", "On my way, repairing gear in Tristram first.", "Mage", 0, 0, 0, 0 },
			    { LobbyMessageType::Player, "16:04", "Mordecai", "Count me in, bringing healing aura.", "Monk", 0, 0, 0, 0 },
			    { LobbyMessageType::Player, "16:05", "Grimjaw", "Slayer ready to tank the front line.", "Slayer", 0, 0, 0, 0 },
			    { LobbyMessageType::Player, "16:05", "Harrow", "Hosted \"Torment Vaults 04\" - password is ash.", "Rogue", 0, 0, 0, 0 },
			    { LobbyMessageType::Whisper, "16:06", "Sera_Ash", "From [Sera_Ash]: Ready when you are!", "Mage", realm::CHAT_FLAG_WHISPER, 0, 0, 0 },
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

void ClearChatSelection(LobbyState &state)
{
	state.chatSelActive = false;
	state.chatSelDragging = false;
	state.chatSelChannel.clear();
	state.chatSelAnchorMsg = 0;
	state.chatSelAnchorChar = 0;
	state.chatSelFocusMsg = 0;
	state.chatSelFocusChar = 0;
	state.chatSelDragged = false;
	state.pendingSenderClick.clear();
}

void AppendMessage(
    LobbyState &state,
    const std::string &channelName,
    LobbyMessageType type,
    const std::string &text,
    const std::string &sender = "",
    const std::string &senderClass = "",
    uint8_t flags = 0,
    uint8_t senderKillLevel = 0,
    uint64_t messageId = 0,
    uint8_t senderRole = 0)
{
	auto it = state.channels.find(channelName);
	if (it == state.channels.end())
		return;
	it->second.messages.push_back(LobbyMessage {
	    type, NowTimestamp(), sender, text, senderClass, flags, senderKillLevel, senderRole, messageId });
	if (it->second.messages.size() > 300) {
		it->second.messages.erase(it->second.messages.begin());
		if (state.chatSelActive && state.chatSelChannel == channelName) {
			ClearChatSelection(state);
		}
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
	m.senderRole = entry.senderRole;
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
	const uint64_t prevSharedWatermark = GetRealmClient().GetSharedChatWatermark();

	auto trackIncomingWhisper = [](const realm::ChatMessageEntry &wire) {
		if ((wire.flags & realm::CHAT_FLAG_WHISPER) == 0)
			return;
		if (std::strncmp(wire.text, "From ", 5) != 0)
			return;
		if (wire.senderName[0] != '\0') {
			GetRealmClient().SetLastWhisperSender(wire.senderName);
			return;
		}
		std::string_view tv(wire.text);
		const size_t colonPos = tv.find(':', 5);
		if (colonPos != std::string_view::npos && colonPos > 5) {
			GetRealmClient().SetLastWhisperSender(tv.substr(5, colonPos - 5));
		}
	};

	const size_t msgCount = std::min<size_t>(feed.messageCount, realm::MaxChatHistoryBatch);
	if (replaceHistory) {
		ch.messages.clear();
		if (state.chatSelActive && state.chatSelChannel == channelName) {
			ClearChatSelection(state);
		}
		ch.lastMessageId = hasClearedWatermark ? clearedWatermark : 0ULL;
		for (size_t i = 0; i < msgCount; ++i) {
			const realm::ChatMessageEntry &wire = feed.messages[i];
			if (wire.messageId > ch.lastMessageId)
				ch.lastMessageId = wire.messageId;
			if (hasClearedWatermark && (wire.messageId == 0 || wire.messageId <= clearedWatermark))
				continue;
			// Do not replay private whispers or announcements already seen in-game via shared watermark
			if ((wire.flags & (realm::CHAT_FLAG_WHISPER | realm::CHAT_FLAG_ANNOUNCEMENT)) != 0
			    && wire.messageId != 0 && wire.messageId <= prevSharedWatermark)
				continue;
			trackIncomingWhisper(wire);
			ch.messages.push_back(ConvertWireChatMessage(wire));
		}
		if (feed.latestMessageId > ch.lastMessageId)
			ch.lastMessageId = feed.latestMessageId;
		if (prevSharedWatermark > ch.lastMessageId)
			ch.lastMessageId = prevSharedWatermark;
		GetRealmClient().AdvanceSharedChatWatermark(ch.lastMessageId);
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
		trackIncomingWhisper(wire);
		ch.messages.push_back(ConvertWireChatMessage(wire));
		changed = true;
	}
	if (feed.latestMessageId > ch.lastMessageId)
		ch.lastMessageId = feed.latestMessageId;
	GetRealmClient().AdvanceSharedChatWatermark(ch.lastMessageId);

	bool trimmed = false;
	while (ch.messages.size() > 300) {
		ch.messages.erase(ch.messages.begin());
		trimmed = true;
	}
	if (trimmed && state.chatSelActive && state.chatSelChannel == channelName) {
		ClearChatSelection(state);
	}
	if (changed && channelName != state.activeChannel) {
		ch.unread = true;
	}
	return changed;
}

bool MergeInGameSessionInbox(LobbyState &state, const std::string &channelName)
{
	const std::vector<realm::ChatMessageEntry> buffered = GetRealmClient().DrainInGameSessionInbox();
	if (buffered.empty())
		return false;

	auto it = state.channels.find(channelName);
	if (it == state.channels.end())
		return false;
	LobbyChannel &ch = it->second;

	const int chIdx = ChannelIdFromName(channelName);
	const bool hasClearedWatermark = (chIdx >= 0 && chIdx < 4) && gChannelClearedInSession[static_cast<size_t>(chIdx)];
	const uint64_t clearedWatermark = hasClearedWatermark ? gClearedBeforeMessageId[static_cast<size_t>(chIdx)] : 0ULL;

	std::vector<uint64_t> existingIds;
	existingIds.reserve(ch.messages.size());
	for (const LobbyMessage &m : ch.messages) {
		if (m.messageId != 0)
			existingIds.push_back(m.messageId);
	}

	const std::vector<realm::ChatMessageEntry> toMerge = FilterSessionInboxForLobbyMerge(
	    buffered, existingIds, hasClearedWatermark, clearedWatermark);
	if (toMerge.empty())
		return false;

	for (const realm::ChatMessageEntry &wire : toMerge) {
		if ((wire.flags & realm::CHAT_FLAG_WHISPER) != 0 && std::strncmp(wire.text, "From ", 5) == 0) {
			if (wire.senderName[0] != '\0') {
				GetRealmClient().SetLastWhisperSender(wire.senderName);
			} else {
				std::string_view tv(wire.text);
				const size_t colonPos = tv.find(':', 5);
				if (colonPos != std::string_view::npos && colonPos > 5) {
					GetRealmClient().SetLastWhisperSender(tv.substr(5, colonPos - 5));
				}
			}
		}

		if (wire.messageId > ch.lastMessageId)
			ch.lastMessageId = wire.messageId;
		if (wire.messageId != 0)
			GetRealmClient().AdvanceSharedChatWatermark(wire.messageId);

		LobbyMessage converted = ConvertWireChatMessage(wire);
		if (converted.messageId == 0 || ch.messages.empty()
		    || ch.messages.back().messageId == 0 || converted.messageId >= ch.messages.back().messageId) {
			ch.messages.push_back(std::move(converted));
		} else {
			auto insertPos = std::find_if(ch.messages.begin(), ch.messages.end(), [&](const LobbyMessage &existing) {
				return existing.messageId != 0 && existing.messageId > converted.messageId;
			});
			ch.messages.insert(insertPos, std::move(converted));
		}
	}

	bool trimmed = false;
	while (ch.messages.size() > 300) {
		ch.messages.erase(ch.messages.begin());
		trimmed = true;
	}
	if (trimmed && state.chatSelActive && state.chatSelChannel == channelName) {
		ClearChatSelection(state);
	}
	return true;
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

uint16_t ResolvePlayerRosterPingMs(const LobbyState &state, const LobbyPlayer &p)
{
	const std::string lower = ToLowerAscii(p.name);
	const auto it = state.rosterPingsByLowerName.find(lower);
	if (it != state.rosterPingsByLowerName.end() && it->second != 0xFFFFu)
		return it->second;
	if (p.isSelf && state.hasPingMs)
		return static_cast<uint16_t>(std::min<uint32_t>(state.pingMs, 9999u));
	if (!state.isClosedRealmLive && p.ping > 0)
		return static_cast<uint16_t>(std::min(p.ping, 9999));
	return 0xFFFFu;
}

bool ApplyLiveRosterPings(LobbyState &state, uint8_t targetChId, const realm::ChatRosterPingsResponsePayload &resp)
{
	const auto chIt = state.channels.find(state.activeChannel);
	if (chIt != state.channels.end() && chIt->second.channelId != targetChId)
		return false;

	std::unordered_map<std::string, uint16_t> nextPings;
	const size_t count = std::min<size_t>(resp.entryCount, 32u);
	nextPings.reserve(count);
	for (size_t i = 0; i < count; ++i) {
		const realm::ChatRosterPingEntry &e = resp.entries[i];
		if (e.heroName[0] == '\0')
			continue;
		char nameBuf[33] {};
		std::memcpy(nameBuf, e.heroName, 32);
		nameBuf[32] = '\0';
		nextPings[ToLowerAscii(nameBuf)] = e.pingMs;
	}

	bool tierChanged = false;
	if (chIt != state.channels.end()) {
		for (const LobbyPlayer &p : chIt->second.players) {
			const uint16_t oldPing = ResolvePlayerRosterPingMs(state, p);
			const std::string lower = ToLowerAscii(p.name);
			uint16_t newPing = 0xFFFFu;
			const auto nit = nextPings.find(lower);
			if (nit != nextPings.end() && nit->second != 0xFFFFu) {
				newPing = nit->second;
			} else if (p.isSelf && state.hasPingMs) {
				newPing = static_cast<uint16_t>(std::min<uint32_t>(state.pingMs, 9999u));
			}
			if (RosterPingSignalTier(oldPing) != RosterPingSignalTier(newPing)) {
				tierChanged = true;
				break;
			}
		}
	}

	state.rosterPingsByLowerName = std::move(nextPings);
	return tierChanged;
}

bool PollLiveRosterPings(LobbyState &state)
{
	if (!state.isClosedRealmLive)
		return false;

	const auto chIt = state.channels.find(state.activeChannel);
	const uint8_t chId = (chIt != state.channels.end())
	    ? chIt->second.channelId
	    : static_cast<uint8_t>(realm::RealmChatChannel::General);

	realm::ChatRosterPingsResponsePayload resp {};
	if (!GetRealmClient().GetChatRosterPings(chId, resp))
		return false;

	return ApplyLiveRosterPings(state, chId, resp);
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
	PollLiveRosterPings(state);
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

bool ApplyLiveRealmStats(LobbyState &state, const realm::RealmStatsResponsePayload &stats)
{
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

bool PollLiveRealmStats(LobbyState &state)
{
	if (!state.isClosedRealmLive)
		return false;

	realm::RealmStatsResponsePayload stats {};
	if (!GetRealmClient().GetRealmStats(stats))
		return false;

	return ApplyLiveRealmStats(state, stats);
}

LobbyActivePoll ConvertWirePollPayload(const realm::PollActiveResponsePayload &wire)
{
	LobbyActivePoll out {};
	if (wire.hasActivePoll == 0 || wire.optionCount < 2) {
		return out;
	}
	out.active = true;
	out.pollId = wire.pollId;
	out.optionCount = std::min<uint8_t>(wire.optionCount, 4);
	out.hasVoted = (wire.hasVoted != 0);
	out.votedOption = wire.votedOption;
	out.totalVotes = wire.totalVotes;
	for (size_t i = 0; i < 4; ++i) {
		out.optionVotes[i] = wire.optionVotes[i];
	}
	char qBuf[161] {};
	std::memcpy(qBuf, wire.question, 160);
	qBuf[160] = '\0';
	out.question = TrimAscii(qBuf);
	for (size_t i = 0; i < out.optionCount; ++i) {
		char oBuf[65] {};
		std::memcpy(oBuf, wire.options[i], 64);
		oBuf[64] = '\0';
		out.options[i] = TrimAscii(oBuf);
	}
	return out;
}

bool ApplyLiveActivePoll(LobbyState &state, const realm::PollActiveResponsePayload &wire)
{
	LobbyActivePoll next = ConvertWirePollPayload(wire);
	const bool changed = (next != state.activePoll);
	state.activePoll = std::move(next);
	if (state.activePoll.active)
		state.pollError.clear();
	return changed;
}

void ApplyLiveServerTime(LobbyState &state, const realm::ServerTimeResponsePayload &wire)
{
	state.hasServerTimeSync = true;
	state.serverTimeBaseUnixSec = wire.serverUnixUtcSeconds;
	state.serverTimeUtcOffsetMin = wire.utcOffsetMinutes;
	state.serverTimeSyncSteady = std::chrono::steady_clock::now();
}

int64_t ComputeDisplayServerSecOfDay(const LobbyState &state)
{
	if (state.hasServerTimeSync) {
		const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
		    std::chrono::steady_clock::now() - state.serverTimeSyncSteady);
		const int64_t totalSec = state.serverTimeBaseUnixSec
		    + std::max<int64_t>(0, elapsed.count())
		    + static_cast<int64_t>(state.serverTimeUtcOffsetMin) * 60;
		int64_t secOfDay = totalSec % 86400;
		if (secOfDay < 0)
			secOfDay += 86400;
		return secOfDay;
	}
	const std::time_t now = std::time(nullptr);
	std::tm tmLocal {};
#if defined(_WIN32)
	localtime_s(&tmLocal, &now);
#else
	localtime_r(&now, &tmLocal);
#endif
	return static_cast<int64_t>(tmLocal.tm_hour) * 3600
	    + static_cast<int64_t>(tmLocal.tm_min) * 60
	    + static_cast<int64_t>(tmLocal.tm_sec);
}

std::string FormatServerTimeHHMMSS(int64_t secOfDay)
{
	int64_t s = secOfDay % 86400;
	if (s < 0)
		s += 86400;
	const int hh = static_cast<int>(s / 3600);
	const int mm = static_cast<int>((s % 3600) / 60);
	const int ss = static_cast<int>(s % 60);
	char buf[16] {};
	std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d", hh, mm, ss);
	return std::string(buf);
}

bool VoteOnActivePoll(LobbyState &state, uint8_t optionIndex)
{
	if (!state.isClosedRealmLive || !state.activePoll.active)
		return false;
	if (optionIndex >= state.activePoll.optionCount)
		return false;
	if (state.activePoll.hasVoted && state.activePoll.votedOption == optionIndex)
		return false;

	realm::PollActiveResponsePayload wire {};
	std::string err;
	const bool ok = GetRealmClient().VoteActivePoll(state.activePoll.pollId, optionIndex, wire, &err);
	if (ok || wire.hasActivePoll != 0) {
		state.activePoll = ConvertWirePollPayload(wire);
		state.pollError.clear();
		return true;
	}
	if (static_cast<realm::RealmStatus>(wire.statusCode) == realm::RealmStatus::ERR_POLL_ALREADY_VOTED) {
		state.pollError.clear();
		return false;
	}
	state.pollError = err.empty() ? "Could not submit vote." : err;
	return true;
}

bool ApplyLiveFriendsList(LobbyState &state, const realm::FriendListResponsePayload &wire)
{
	std::vector<LobbyFriendEntry> next;
	const size_t count = std::min<size_t>(wire.friendCount, 32u);
	next.reserve(count);
	for (size_t i = 0; i < count; ++i) {
		const realm::FriendStatusEntry &e = wire.entries[i];
		if (e.displayName[0] == '\0')
			continue;
		LobbyFriendEntry f {};
		char nameBuf[33] {};
		std::memcpy(nameBuf, e.displayName, 32);
		nameBuf[32] = '\0';
		f.displayName = nameBuf;

		char gameBuf[33] {};
		std::memcpy(gameBuf, e.currentGameName, 32);
		gameBuf[32] = '\0';
		f.currentGameName = gameBuf;

		f.status = e.status;
		f.heroClass = e.heroClass;
		f.heroLevel = e.heroLevel;
		f.flags = e.flags;
		next.push_back(std::move(f));
	}

	const bool changed = (next != state.friends);
	state.friends = std::move(next);
	return changed;
}

bool PollLiveFriendsList(LobbyState &state)
{
	if (!state.isClosedRealmLive)
		return false;

	realm::FriendListResponsePayload wire {};
	if (!GetRealmClient().GetFriendsList(wire))
		return false;

	return ApplyLiveFriendsList(state, wire);
}

void SubmitAddFriend(LobbyState &state)
{
	const std::string target = TrimAscii(state.friendsAddInputText);
	if (target.empty()) {
		state.friendsStatusMsg = "Enter a hero or account name.";
		state.friendsStatusIsError = true;
		return;
	}
	if (!state.isClosedRealmLive) {
		state.friendsStatusMsg = "Friends list requires Closed Realm.";
		state.friendsStatusIsError = true;
		return;
	}

	realm::FriendActionResponsePayload resp {};
	std::string err;
	const bool ok = GetRealmClient().FriendAction(realm::FRIEND_ACTION_ADD, target, resp, &err);
	if (ok) {
		state.friendsAddInputText.clear();
		state.inputCaret = 0;
		state.inputSelAnchor = 0;
		state.inputAllSelected = false;
		state.friendsStatusMsg = (resp.message[0] != '\0') ? std::string(resp.message) : ("Added " + target + ".");
		state.friendsStatusIsError = false;
		PollLiveFriendsList(state);
	} else {
		state.friendsStatusMsg = !err.empty() ? err : "Could not add friend.";
		state.friendsStatusIsError = true;
	}
}

void RemoveFriend(LobbyState &state, const std::string &targetName)
{
	if (targetName.empty() || !state.isClosedRealmLive)
		return;

	realm::FriendActionResponsePayload resp {};
	std::string err;
	const bool ok = GetRealmClient().FriendAction(realm::FRIEND_ACTION_REMOVE, targetName, resp, &err);
	if (ok) {
		state.friendsStatusMsg = (resp.message[0] != '\0') ? std::string(resp.message) : ("Removed " + targetName + ".");
		state.friendsStatusIsError = false;
		PollLiveFriendsList(state);
	} else {
		state.friendsStatusMsg = !err.empty() ? err : "Could not remove friend.";
		state.friendsStatusIsError = true;
	}
}

void SwitchChannel(LobbyState &state, const std::string &channelName)
{
	ClearChatSelection(state);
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

bool IsMainLobbyKbFocus(LobbyKbFocus focus) noexcept
{
	switch (focus) {
	case LobbyKbFocus::ChatInput:
	case LobbyKbFocus::BtnSend:
	case LobbyKbFocus::BtnFriends:
	case LobbyKbFocus::RailChannels:
	case LobbyKbFocus::RailCreate:
	case LobbyKbFocus::RailJoin:
	case LobbyKbFocus::RailPoll:
	case LobbyKbFocus::RailFeedback:
	case LobbyKbFocus::RailSettings:
	case LobbyKbFocus::RailQuit:
	case LobbyKbFocus::RosterList:
		return true;
	default:
		return false;
	}
}

LobbyKbFocus DefaultMainFocusForDrawer(LobbyDrawerType drawer) noexcept
{
	switch (drawer) {
	case LobbyDrawerType::Channels:
		return LobbyKbFocus::RailChannels;
	case LobbyDrawerType::Create:
		return LobbyKbFocus::RailCreate;
	case LobbyDrawerType::Join:
		return LobbyKbFocus::RailJoin;
	case LobbyDrawerType::Feedback:
		return LobbyKbFocus::RailFeedback;
	case LobbyDrawerType::Friends:
		return LobbyKbFocus::BtnFriends;
	case LobbyDrawerType::None:
	default:
		return LobbyKbFocus::RailJoin;
	}
}

void SetDrawer(LobbyState &state, LobbyDrawerType drawer, const LobbyCallbacks &callbacks)
{
	const LobbyDrawerType prev = state.activeDrawer;
	const LobbyDrawerType next = (state.activeDrawer == drawer) ? LobbyDrawerType::None : drawer;
	if (prev == LobbyDrawerType::None && next != LobbyDrawerType::None) {
		state.preDrawerKbFocus = IsMainLobbyKbFocus(state.kbFocus)
		    ? state.kbFocus
		    : DefaultMainFocusForDrawer(next);
	}
	state.activeDrawer = next;
	state.draggingInputSel = false;
	state.gamepadTextEdit = false;
	ClearChatSelection(state);
	state.kbPresetIdx = 0;
	state.kbFriendIdx = 0;
	if (next != LobbyDrawerType::None) {
		state.renderedDrawer = next;
	}

	if (next == LobbyDrawerType::Channels) {
		state.channelError.clear();
		if (state.gamepadNavActive) {
			state.focus = LobbyFocusField::None;
			state.kbFocus = !state.presetChannels.empty() ? LobbyKbFocus::ChPresetList : LobbyKbFocus::ChCustomInput;
		} else {
			state.focus = LobbyFocusField::ChannelsCustomInput;
			state.kbFocus = LobbyKbFocus::ChCustomInput;
			state.inputCaret = state.customChannelInputText.size();
			state.inputSelAnchor = state.inputCaret;
			state.inputAllSelected = false;
			state.caretResetTick = SDL_GetTicks();
		}
	} else if (next == LobbyDrawerType::Create) {
		state.createError.clear();
		if (TrimAscii(state.createNameText).empty()) {
			state.createNameText = GenerateRandomLobbyGameName(state.games);
		}
		if (state.gamepadNavActive) {
			state.focus = LobbyFocusField::None;
			state.kbFocus = LobbyKbFocus::CgSubmitBtn;
		} else {
			state.focus = LobbyFocusField::CreateNameInput;
			state.kbFocus = LobbyKbFocus::CgNameInput;
			// Select the default game name immediately so typing replaces it right away
			state.inputSelAnchor = 0;
			state.inputCaret = state.createNameText.size();
			state.inputAllSelected = !state.createNameText.empty();
			state.caretResetTick = SDL_GetTicks();
		}
	} else if (next == LobbyDrawerType::Join) {
		state.joinError.clear();
		RefreshLobbyGames(state, callbacks);
		if (state.gamepadNavActive) {
			state.focus = LobbyFocusField::None;
			const auto filtered = GetFilteredJoinGames(state);
			state.kbFocus = !filtered.empty() ? LobbyKbFocus::JoinGameList : LobbyKbFocus::JoinRefreshBtn;
		} else {
			state.focus = LobbyFocusField::JoinFilterInput;
			state.kbFocus = LobbyKbFocus::JoinFilterInput;
			state.inputCaret = state.joinFilterText.size();
			state.inputSelAnchor = state.inputCaret;
			state.inputAllSelected = false;
			state.caretResetTick = SDL_GetTicks();
		}
	} else if (next == LobbyDrawerType::Feedback) {
		state.feedbackError.clear();
		if (state.gamepadNavActive) {
			state.focus = LobbyFocusField::None;
			if (state.feedbackCategory == "Suggestion")
				state.kbFocus = LobbyKbFocus::FbCat1;
			else if (state.feedbackCategory == "Balance")
				state.kbFocus = LobbyKbFocus::FbCat2;
			else if (state.feedbackCategory == "Other")
				state.kbFocus = LobbyKbFocus::FbCat3;
			else
				state.kbFocus = LobbyKbFocus::FbCat0;
		} else {
			state.focus = LobbyFocusField::FeedbackInput;
			state.kbFocus = LobbyKbFocus::FbTextInput;
			state.inputCaret = state.feedbackText.size();
			state.inputSelAnchor = state.inputCaret;
			state.inputAllSelected = false;
			state.caretResetTick = SDL_GetTicks();
		}
	} else if (next == LobbyDrawerType::Friends) {
		state.friendsStatusMsg.clear();
		state.friendsStatusIsError = false;
		PollLiveFriendsList(state);
		if (state.gamepadNavActive) {
			state.focus = LobbyFocusField::None;
			state.kbFocus = !state.friends.empty() ? LobbyKbFocus::FriendsList : LobbyKbFocus::FriendsAddInput;
		} else {
			state.focus = LobbyFocusField::FriendsAddInput;
			state.kbFocus = LobbyKbFocus::FriendsAddInput;
			state.inputCaret = state.friendsAddInputText.size();
			state.inputSelAnchor = state.inputCaret;
			state.inputAllSelected = false;
			state.caretResetTick = SDL_GetTicks();
		}
	} else {
		if (state.gamepadNavActive) {
			state.focus = LobbyFocusField::None;
			state.kbFocus = IsMainLobbyKbFocus(state.preDrawerKbFocus)
			    ? state.preDrawerKbFocus
			    : DefaultMainFocusForDrawer(prev);
		} else {
			state.focus = LobbyFocusField::ChatInput;
			state.kbFocus = LobbyKbFocus::None;
			state.inputCaret = state.chatInputText.size();
			state.inputSelAnchor = state.inputCaret;
			state.inputAllSelected = false;
			state.caretResetTick = SDL_GetTicks();
		}
	}
}

std::string GetChatInputPrefix(const LobbyState &state)
{
	if (state.activeWhisperTarget.empty())
		return {};
	return "Whispering " + state.activeWhisperTarget + ": ";
}

std::string FormatWhisperTargetToken(const std::string &target)
{
	if (target.find(' ') != std::string::npos)
		return "\"" + target + "\"";
	return target;
}

bool TryActivateWhisperModeFromInput(LobbyState &state)
{
	if (state.focus != LobbyFocusField::ChatInput || !state.activeWhisperTarget.empty())
		return false;

	const std::string &buf = state.chatInputText;
	if (buf.empty() || buf[0] != '/')
		return false;

	size_t pos = 0;
	while (pos < buf.size() && !std::isspace(static_cast<unsigned char>(buf[pos])))
		++pos;
	const std::string cmd = ToLowerAscii(buf.substr(0, pos));
	if (cmd != "/w" && cmd != "/whisper" && cmd != "/msg")
		return false;

	if (pos >= buf.size() || !std::isspace(static_cast<unsigned char>(buf[pos])))
		return false;
	while (pos < buf.size() && std::isspace(static_cast<unsigned char>(buf[pos])))
		++pos;
	if (pos >= buf.size())
		return false;

	std::string target;
	std::string remainder;
	if (buf[pos] == '"') {
		// Quoted target for spaced hero names: /w "Sir John" <space>
		const size_t nameStart = pos + 1;
		const size_t closeQuote = buf.find('"', nameStart);
		if (closeQuote == std::string::npos || closeQuote == nameStart)
			return false;
		const size_t afterQuote = closeQuote + 1;
		if (afterQuote >= buf.size() || !std::isspace(static_cast<unsigned char>(buf[afterQuote])))
			return false;
		target = TrimAscii(buf.substr(nameStart, closeQuote - nameStart));
		if (target.empty())
			return false;
		if (target.size() > 31u)
			target.resize(31u);
		remainder = buf.substr(afterQuote + 1);
	} else {
		const size_t nameStart = pos;
		while (pos < buf.size() && !std::isspace(static_cast<unsigned char>(buf[pos])))
			++pos;
		const size_t nameLen = pos - nameStart;
		if (nameLen == 0 || pos >= buf.size() || !std::isspace(static_cast<unsigned char>(buf[pos])))
			return false;

		const std::string tok1 = buf.substr(nameStart, std::min<size_t>(nameLen, 31u));
		const std::string tok1Lower = ToLowerAscii(tok1);
		const std::string tok1SpacedPrefix = tok1Lower + " ";

		bool hasExactSingleMatch = false;
		bool hasSpacedPrefixMatch = false;
		auto checkCandidateName = [&](const std::string &cand) {
			const std::string lower = ToLowerAscii(cand);
			if (lower == tok1Lower)
				hasExactSingleMatch = true;
			if (lower.size() > tok1SpacedPrefix.size() && lower.compare(0, tok1SpacedPrefix.size(), tok1SpacedPrefix) == 0)
				hasSpacedPrefixMatch = true;
		};
		const auto chIt = state.channels.find(state.activeChannel);
		if (chIt != state.channels.end()) {
			for (const LobbyPlayer &p : chIt->second.players) {
				checkCandidateName(p.name);
			}
		}
		for (const LobbyFriendEntry &f : state.friends) {
			checkCandidateName(f.displayName);
		}

		if (hasSpacedPrefixMatch && !hasExactSingleMatch) {
			// Wait for second word + space so unquoted "/w Sir John " activates with the full spaced hero name
			size_t word2Start = pos + 1;
			while (word2Start < buf.size() && std::isspace(static_cast<unsigned char>(buf[word2Start])))
				++word2Start;
			if (word2Start >= buf.size())
				return false;
			size_t word2End = word2Start;
			while (word2End < buf.size() && !std::isspace(static_cast<unsigned char>(buf[word2End])))
				++word2End;
			if (word2End >= buf.size() || !std::isspace(static_cast<unsigned char>(buf[word2End])))
				return false;
			target = tok1 + " " + buf.substr(word2Start, word2End - word2Start);
			if (target.size() > 31u)
				target.resize(31u);
			remainder = buf.substr(word2End + 1);
		} else {
			target = tok1;
			remainder = buf.substr(pos + 1); // preserve any text pasted after the triggering space
		}
	}

	state.activeWhisperTarget = std::move(target);
	state.chatInputText = std::move(remainder);
	state.inputCaret = state.chatInputText.size();
	state.inputSelAnchor = state.inputCaret;
	state.inputAllSelected = false;
	state.caretResetTick = SDL_GetTicks();
	return true;
}

void PrefillWhisper(LobbyState &state, const std::string &playerName)
{
	state.activeWhisperTarget.clear();
	const std::string trimmedName = TrimAscii(playerName);
	const std::string trimmedSelf = TrimAscii(state.selfPlayer.name);
	if (!trimmedName.empty() && ToLowerAscii(trimmedName) != ToLowerAscii(trimmedSelf)) {
		state.chatInputText = FormatLobbyWhisperPrefill(trimmedName);
	} else {
		state.chatInputText = FormatLobbyWhisperPrefill({});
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
	const std::string body = TrimAscii(state.chatInputText);
	if (body.empty())
		return;

	std::string raw;
	if (!state.activeWhisperTarget.empty()) {
		raw = "/w " + FormatWhisperTargetToken(state.activeWhisperTarget) + " " + body;
		state.activeWhisperTarget.clear();
	} else {
		raw = body;
	}
	state.chatInputText.clear();
	state.inputCaret = 0;
	state.inputSelAnchor = 0;
	state.inputAllSelected = false;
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
				    "Commands: /w <player> <msg> | /r <msg> | /who | /games | /join <ch> | /channel <ch> | /f | /bug <msg> | /report <msg> | /clear | /help");
			} else {
				AppendMessage(state, state.activeChannel, LobbyMessageType::System,
				    "Commands: /w <player> <msg> | /join <channel> | /clear | /help");
			}
			return;
		}
		if (state.isClosedRealmLive && (cmd == "/r" || cmd == "/reply")) {
			const size_t spPos = raw.find(' ');
			const std::string replyBody = (spPos == std::string::npos) ? std::string {} : TrimAscii(raw.substr(spPos + 1));
			if (replyBody.empty()) {
				AppendMessage(state, state.activeChannel, LobbyMessageType::Error, "Usage: /r <message>");
				return;
			}
			const std::string replyTarget = GetRealmClient().GetLastWhisperSender();
			if (replyTarget.empty()) {
				AppendMessage(state, state.activeChannel, LobbyMessageType::System, "No one has whispered you yet.");
				return;
			}
			raw = "/w " + FormatWhisperTargetToken(replyTarget) + " " + replyBody;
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
					GetRealmClient().ClearInGameSessionInbox();
				}
				it->second.lastMessageId = std::max(it->second.lastMessageId, maxSeenId);
				it->second.messages.clear();
				ClearChatSelection(state);
				it->second.messages.push_back(LobbyMessage {
				    LobbyMessageType::System, NowTimestamp(), "",
				    "Cleared chat log for #" + state.activeChannel + ".", "", realm::CHAT_FLAG_SYSTEM, 0, 0, 0 });
				state.chatScrollOffset = 0;
				state.chatPinnedToBottom = true;
			}
			return;
		}

		if (state.isClosedRealmLive) {
			if (!IsRecognizedClosedRealmLobbySlashCommand(cmd)) {
				AppendMessage(state, state.activeChannel, LobbyMessageType::Error, "No such command");
				return;
			}
		} else {
			if (cmd == "/join" || cmd == "/j") {
				const std::string arg = (parts.size() >= 2) ? parts[1] : "";
				const auto [ok, err] = JoinOrCreateChannel(state, arg);
				if (!ok) {
					AppendMessage(state, state.activeChannel, LobbyMessageType::Error, err);
				}
				return;
			}
			if (cmd == "/w" || cmd == "/whisper" || cmd == "/msg" || cmd == "/m") {
				const size_t spPos = raw.find(' ');
				std::string target;
				std::string msg;
				if (spPos != std::string::npos) {
					const std::string rest = TrimAscii(raw.substr(spPos + 1));
					if (!rest.empty() && rest[0] == '"') {
						const size_t endQ = rest.find('"', 1);
						if (endQ != std::string::npos && endQ > 1) {
							target = TrimAscii(rest.substr(1, endQ - 1));
							msg = TrimAscii(rest.substr(endQ + 1));
						}
					} else if (parts.size() >= 3) {
						target = parts[1];
						for (size_t i = 2; i < parts.size(); ++i) {
							if (i > 2)
								msg.push_back(' ');
							msg += parts[i];
						}
					}
				}
				if (target.empty() || msg.empty()) {
					AppendMessage(state, state.activeChannel, LobbyMessageType::Error, "Usage: /w <player> <message>");
					return;
				}
				AppendMessage(state, state.activeChannel, LobbyMessageType::Whisper, "To [" + target + "]: " + msg, target, "", realm::CHAT_FLAG_WHISPER, 0, 0);
				if (callbacks.OnSendChat)
					callbacks.OnSendChat(state.activeChannel, raw);
				return;
			}

			AppendMessage(state, state.activeChannel, LobbyMessageType::Error, "No such command");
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

void SubmitCreateGame(
    LobbyState &state,
    const LobbyCallbacks &callbacks,
    const LobbyTransitionRunner &runTransition = {})
{
	const std::string name = TrimAscii(state.createNameText);
	const std::string password = TrimAscii(state.createPassText);
	if (name.size() < 2) {
		state.createError = "Game name must be at least 2 characters.";
		state.focus = LobbyFocusField::CreateNameInput;
		state.kbFocus = LobbyKbFocus::CgNameInput;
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

	// A55: Validate optional Level Difference filter (1..49 when enabled; 0 when disabled)
	uint8_t levelDiffEnabled = 0;
	uint8_t levelDiffRange = 0;
	if (state.createLevelDiffEnabled) {
		const std::string diffStr = TrimAscii(state.createLevelDiffText);
		int parsedRange = 0;
		bool validRange = !diffStr.empty();
		for (char ch : diffStr) {
			if (ch < '0' || ch > '9') {
				validRange = false;
				break;
			}
			parsedRange = parsedRange * 10 + (ch - '0');
		}
		if (!validRange || parsedRange < 1 || parsedRange > 49) {
			state.createError = "Level difference must be between 1 and 49.";
			state.focus = LobbyFocusField::CreateLevelDiffInput;
			state.kbFocus = LobbyKbFocus::CgLevelDiffInput;
			state.caretResetTick = SDL_GetTicks();
			return;
		}
		levelDiffEnabled = 1;
		levelDiffRange = static_cast<uint8_t>(parsedRange);
		state.createLevelDiffText = std::to_string(parsedRange);
	}

	// A63 + A54: Normalize & clamp non-secret Create Game settings and persist to diablo.ini (NEVER passwords)
	state.createDifficulty = CreateGameDifficultyFromIndex(CreateGameDifficultyToIndex(state.createDifficulty));
	state.createMaxPlayers = ClampInt(state.createMaxPlayers, 2, 4);
	state.createGameSpeed = static_cast<uint8_t>(ClampInt(static_cast<int>(state.createGameSpeed), 0, 1));
	PersistCreateGameSettings(state);

	LobbyGame created;
	created.id = "g_" + std::to_string(SDL_GetTicks());
	created.name = name;
	created.difficulty = state.createDifficulty;
	created.players = 1;
	created.maxPlayers = state.createMaxPlayers;
	created.ping = state.selfPlayer.ping;
	created.locked = !password.empty();
	created.password = password;
	created.gameSpeed = state.createGameSpeed;
	created.levelDiffEnabled = levelDiffEnabled;
	created.levelDiffRange = levelDiffRange;
	if (levelDiffEnabled != 0 && state.selfPlayer.level > 0) {
		created.minLevel = static_cast<uint8_t>(ClampInt(state.selfPlayer.level - static_cast<int>(levelDiffRange), 1, 50));
		created.maxLevel = static_cast<uint8_t>(ClampInt(state.selfPlayer.level + static_cast<int>(levelDiffRange), 1, 50));
	}

	if (callbacks.OnCreateGame) {
		std::string errMsg;
		bool createOk = false;
		if (runTransition) {
			runTransition("Creating Game", [&]() {
				createOk = callbacks.OnCreateGame(created, errMsg);
			});
		} else {
			createOk = callbacks.OnCreateGame(created, errMsg);
		}
		if (createOk) {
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
	notice += (created.gameSpeed == realm::GameSpeedFast) ? ", Fast" : ", Normal";
	if (created.levelDiffEnabled != 0)
		notice += ", Lv " + std::to_string(created.minLevel) + "-" + std::to_string(created.maxLevel);
	if (created.locked)
		notice += ", Locked";
	notice += "].";
	AppendMessage(state, state.activeChannel, LobbyMessageType::System, notice);
	state.chatPinnedToBottom = true;
}

void SubmitJoinGame(
    LobbyState &state,
    const LobbyCallbacks &callbacks,
    const LobbyTransitionRunner &runTransition = {})
{
	auto it = std::find_if(state.games.begin(), state.games.end(), [&](const LobbyGame &g) {
		return g.id == state.selectedGameId;
	});
	if (it == state.games.end()) {
		state.joinError = state.games.empty() ? "No active games to join." : "Select a game first.";
		return;
	}
	const LobbyGame g = *it;
	if (g.players >= g.maxPlayers) {
		state.joinError = "Selected game is full.";
		return;
	}
	const std::string entered = TrimAscii(state.joinPassText);
	if (g.locked && entered.empty()) {
		state.joinError = "Enter password to join \"" + g.name + "\".";
		state.focus = LobbyFocusField::JoinPassInput;
		state.kbFocus = LobbyKbFocus::JoinPassInput;
		state.inputCaret = 0;
		state.inputSelAnchor = 0;
		state.inputAllSelected = false;
		state.caretResetTick = SDL_GetTicks();
		return;
	}

	if (callbacks.OnJoinGame) {
		std::string errMsg;
		bool joinOk = false;
		if (runTransition) {
			runTransition("Joining Game", [&]() {
				joinOk = callbacks.OnJoinGame(g, entered, errMsg);
			});
		} else {
			joinOk = callbacks.OnJoinGame(g, entered, errMsg);
		}
		if (joinOk) {
			state.joinError.clear();
			state.exitReason = LobbyExitReason::EnteredGame;
			state.shouldExit = true;
			return;
		}
		state.joinError = errMsg.empty() ? "Could not join selected game." : errMsg;
		if (g.locked || ToLowerAscii(state.joinError).find("password") != std::string::npos) {
			state.focus = LobbyFocusField::JoinPassInput;
			state.kbFocus = LobbyKbFocus::JoinPassInput;
			state.caretResetTick = SDL_GetTicks();
		}
		return;
	}

	if (g.locked && entered != g.password) {
		state.joinError = "Invalid password. (Demo hint: \"" + g.password + "\")";
		state.focus = LobbyFocusField::JoinPassInput;
		state.kbFocus = LobbyKbFocus::JoinPassInput;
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

void JoinFriendGameDirectly(
    LobbyState &state,
    const LobbyCallbacks &callbacks,
    const std::string &targetGame,
    const LobbyTransitionRunner &runTransition)
{
	state.friendsStatusMsg.clear();
	state.friendsStatusIsError = false;

	const std::string cleanTarget = TrimAscii(targetGame);
	if (cleanTarget.empty()) {
		state.friendsStatusMsg = "Friend is not in a joinable game.";
		state.friendsStatusIsError = true;
		return;
	}

	const std::string targetLower = ToLowerAscii(cleanTarget);
	auto findTargetGame = [&]() -> const LobbyGame * {
		for (const LobbyGame &g : state.games) {
			if (ToLowerAscii(g.name) == targetLower) {
				return &g;
			}
		}
		return nullptr;
	};

	const LobbyGame *found = findTargetGame();
	if (found == nullptr && callbacks.OnRefreshGames) {
		std::vector<LobbyGame> liveGames;
		callbacks.OnRefreshGames(liveGames, "");
		state.games = std::move(liveGames);
		found = findTargetGame();
	}

	if (found == nullptr) {
		state.friendsStatusMsg = "Game \"" + cleanTarget + "\" is no longer available.";
		state.friendsStatusIsError = true;
		AppendMessage(state, state.activeChannel, LobbyMessageType::Error, state.friendsStatusMsg);
		state.chatPinnedToBottom = true;
		return;
	}

	const LobbyGame target = *found;
	if (target.players >= target.maxPlayers) {
		state.friendsStatusMsg = "Game \"" + target.name + "\" is full (" + std::to_string(target.players) + "/" + std::to_string(target.maxPlayers) + ").";
		state.friendsStatusIsError = true;
		AppendMessage(state, state.activeChannel, LobbyMessageType::Error, state.friendsStatusMsg);
		state.chatPinnedToBottom = true;
		return;
	}

	if (target.locked) {
		state.joinFilterText = target.name;
		state.joinPassText.clear();
		SetDrawer(state, LobbyDrawerType::Join, callbacks);
		state.selectedGameId = target.id;
		state.joinError = "Game is password-protected. Enter password to join.";
		state.focus = LobbyFocusField::JoinPassInput;
		state.kbFocus = LobbyKbFocus::JoinPassInput;
		state.inputCaret = 0;
		state.inputSelAnchor = 0;
		state.inputAllSelected = false;
		state.caretResetTick = SDL_GetTicks();
		return;
	}

	if (callbacks.OnJoinGame) {
		std::string errMsg;
		bool joinOk = false;
		if (runTransition) {
			runTransition("Joining Game", [&]() {
				joinOk = callbacks.OnJoinGame(target, "", errMsg);
			});
		} else {
			joinOk = callbacks.OnJoinGame(target, "", errMsg);
		}
		if (joinOk) {
			state.friendsStatusMsg.clear();
			state.friendsStatusIsError = false;
			state.exitReason = LobbyExitReason::EnteredGame;
			state.shouldExit = true;
			return;
		}
		const std::string lowerErr = ToLowerAscii(errMsg);
		if (lowerErr.find("password") != std::string::npos || lowerErr.find("locked") != std::string::npos) {
			state.joinFilterText = target.name;
			state.joinPassText.clear();
			SetDrawer(state, LobbyDrawerType::Join, callbacks);
			state.selectedGameId = target.id;
			state.joinError = errMsg.empty() ? "Game is password-protected. Enter password to join." : errMsg;
			state.focus = LobbyFocusField::JoinPassInput;
			state.kbFocus = LobbyKbFocus::JoinPassInput;
			state.inputCaret = 0;
			state.inputSelAnchor = 0;
			state.inputAllSelected = false;
			state.caretResetTick = SDL_GetTicks();
			return;
		}
		state.friendsStatusMsg = errMsg.empty() ? ("Could not join \"" + target.name + "\".") : errMsg;
		state.friendsStatusIsError = true;
		AppendMessage(state, state.activeChannel, LobbyMessageType::Error, state.friendsStatusMsg);
		state.chatPinnedToBottom = true;
		return;
	}

	SetDrawer(state, LobbyDrawerType::None, callbacks);
	AppendMessage(state, state.activeChannel, LobbyMessageType::System,
	    "Joining game \"" + target.name + "\" (" + target.difficulty + ")...");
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

		uint16_t statusCode = 0;
		std::string err;
		if (!GetRealmClient().SubmitFeedback(cat, msg, err, &statusCode, activeChId)) {
			state.feedbackError = err.empty() ? "Failed to send feedback to realm." : err;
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
	case LobbyFocusField::CreateLevelDiffInput:
		if (outMaxLen != nullptr)
			*outMaxLen = 2;
		return &state.createLevelDiffText;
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
	case LobbyFocusField::FriendsAddInput:
		if (outMaxLen != nullptr)
			*outMaxLen = 31U;
		return &state.friendsAddInputText;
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
    int mx,
    const std::string &prefix = "")
{
	if (value.empty())
		return 0;
	const int padX = 10;
	SDL_Rect inner { rect.x + padX, rect.y + 2, std::max(1, rect.w - padX * 2), std::max(1, rect.h - 4) };
	if (!prefix.empty()) {
		const int prefixW = std::min(std::max(0, inner.w - 24), fonts.MeasureText(fontSize, prefix, false));
		inner.x += prefixW;
		inner.w = std::max(1, inner.w - prefixW);
	}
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
    bool &outMasked,
    std::string *outPrefix = nullptr)
{
	if (outPrefix != nullptr)
		outPrefix->clear();
	switch (field) {
	case LobbyFocusField::ChatInput:
		outRect = layout.chatInputRect;
		outText = &state.chatInputText;
		outFontSize = layout.fsChat;
		outMasked = false;
		if (outPrefix != nullptr)
			*outPrefix = GetChatInputPrefix(state);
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
	case LobbyFocusField::CreateLevelDiffInput:
		outRect = hit.cgLevelDiffInputRect;
		outText = &state.createLevelDiffText;
		outFontSize = layout.fsUi;
		outMasked = false;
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
	case LobbyFocusField::FriendsAddInput:
		outRect = hit.friendsAddInputRect;
		outText = &state.friendsAddInputText;
		outFontSize = layout.fsUi;
		outMasked = false;
		return true;
	default:
		outText = nullptr;
		return false;
	}
}

struct WrappedTextSpan {
	size_t start = 0;
	size_t len = 0;
	std::string str;
};

std::vector<WrappedTextSpan> WrapTextToSpans(
    LobbyFontCache &fonts,
    int fontSize,
    const std::string &src,
    int maxWidth,
    int firstLineOffsetX = 0)
{
	std::vector<WrappedTextSpan> spans;
	if (src.empty()) {
		spans.push_back(WrappedTextSpan { 0, 0, "" });
		return spans;
	}

	size_t pos = 0;
	while (pos < src.size()) {
		const int availW = std::max(32, spans.empty() ? (maxWidth - firstLineOffsetX) : maxWidth);
		if (src[pos] == '\n') {
			spans.push_back(WrappedTextSpan { pos, 0, "" });
			++pos;
			continue;
		}

		size_t end = pos;
		size_t lastBreak = std::string::npos;
		while (end < src.size() && src[end] != '\n') {
			const int w = fonts.MeasureText(fontSize, src.substr(pos, end - pos + 1), false);
			if (w > availW) {
				if (lastBreak != std::string::npos && lastBreak > pos) {
					end = lastBreak;
				} else if (end == pos) {
					end = pos + 1;
				}
				break;
			}
			if (src[end] == ' ' || src[end] == '\t') {
				lastBreak = end + 1;
			}
			++end;
		}

		spans.push_back(WrappedTextSpan { pos, end - pos, src.substr(pos, end - pos) });
		pos = end;
		if (pos < src.size() && src[pos] == '\n') {
			++pos;
		}
	}

	if (spans.empty()) {
		spans.push_back(WrappedTextSpan { 0, 0, "" });
	}
	return spans;
}

std::pair<size_t, size_t> FindWordBounds(const std::string &s, size_t idx)
{
	if (s.empty())
		return { 0, 0 };
	if (idx >= s.size())
		idx = s.size() - 1;

	auto charKind = [](unsigned char c) -> int {
		if (std::isspace(c))
			return 0;
		if (std::isalnum(c) || c == '_')
			return 1;
		return 2;
	};

	const int kind = charKind(static_cast<unsigned char>(s[idx]));
	size_t lo = idx;
	size_t hi = idx + 1;
	while (lo > 0 && charKind(static_cast<unsigned char>(s[lo - 1])) == kind) {
		--lo;
	}
	while (hi < s.size() && charKind(static_cast<unsigned char>(s[hi])) == kind) {
		++hi;
	}
	return { lo, hi };
}

size_t HitTestMultilineInputIndex(
    LobbyFontCache &fonts,
    const SDL_Rect &inner,
    int lineH,
    const std::string &text,
    int fontSize,
    int mx,
    int my)
{
	if (text.empty() || lineH <= 0 || inner.w <= 0)
		return 0;
	const auto spans = WrapTextToSpans(fonts, fontSize, text, inner.w, 0);
	if (spans.empty())
		return 0;
	const int relY = my - inner.y;
	if (relY < 0)
		return 0;
	const size_t row = static_cast<size_t>(relY / lineH);
	if (row >= spans.size())
		return text.size();

	const WrappedTextSpan &sp = spans[row];
	const int relX = mx - inner.x;
	if (relX <= 0)
		return sp.start;

	int prevW = 0;
	for (size_t i = 1; i <= sp.str.size(); ++i) {
		const int curW = fonts.MeasureText(fontSize, sp.str.substr(0, i), false);
		const int mid = (prevW + curW) / 2;
		if (relX < mid)
			return sp.start + (i - 1);
		prevW = curW;
	}
	return sp.start + sp.len;
}

bool GetNormalizedChatSelection(
    const LobbyState &state,
    size_t &outStartMsg,
    size_t &outStartChar,
    size_t &outEndMsg,
    size_t &outEndChar)
{
	if (!state.chatSelActive || state.chatSelChannel != state.activeChannel)
		return false;
	const bool anchorFirst = (state.chatSelAnchorMsg < state.chatSelFocusMsg)
	    || (state.chatSelAnchorMsg == state.chatSelFocusMsg && state.chatSelAnchorChar <= state.chatSelFocusChar);
	if (anchorFirst) {
		outStartMsg = state.chatSelAnchorMsg;
		outStartChar = state.chatSelAnchorChar;
		outEndMsg = state.chatSelFocusMsg;
		outEndChar = state.chatSelFocusChar;
	} else {
		outStartMsg = state.chatSelFocusMsg;
		outStartChar = state.chatSelFocusChar;
		outEndMsg = state.chatSelAnchorMsg;
		outEndChar = state.chatSelAnchorChar;
	}
	return (outStartMsg < outEndMsg) || (outStartMsg == outEndMsg && outStartChar < outEndChar);
}

bool HitTestChatLogPos(
    LobbyFontCache &fonts,
    const LobbyHitRegions &hit,
    int mx,
    int my,
    size_t &outMsgIdx,
    size_t &outCharIdx)
{
	if (hit.chatVisSegs.empty())
		return false;

	int bestDistY = std::numeric_limits<int>::max();
	int bestRowY = hit.chatVisSegs.front().y;
	for (const ChatVisualSeg &seg : hit.chatVisSegs) {
		int dy = 0;
		if (my < seg.y)
			dy = seg.y - my;
		else if (my >= seg.y + seg.h)
			dy = my - (seg.y + seg.h - 1);
		if (dy < bestDistY) {
			bestDistY = dy;
			bestRowY = seg.y;
		}
	}

	const ChatVisualSeg *chosen = nullptr;
	int bestDistX = std::numeric_limits<int>::max();
	for (const ChatVisualSeg &seg : hit.chatVisSegs) {
		if (std::abs(seg.y - bestRowY) > 6)
			continue;
		int dx = 0;
		if (mx < seg.x)
			dx = seg.x - mx;
		else if (mx > seg.x + seg.w)
			dx = mx - (seg.x + seg.w);
		if (dx < bestDistX || (dx == bestDistX && chosen != nullptr && seg.x > chosen->x)) {
			bestDistX = dx;
			chosen = &seg;
		}
	}
	if (chosen == nullptr)
		return false;

	outMsgIdx = chosen->msgIndex;
	const int relX = mx - chosen->x;
	if (relX <= 0 || chosen->text.empty()) {
		outCharIdx = chosen->charStart;
		return true;
	}
	if (relX >= chosen->w) {
		outCharIdx = chosen->charStart + chosen->charLen;
		return true;
	}

	int prevW = 0;
	for (size_t i = 1; i <= chosen->text.size(); ++i) {
		const int curW = fonts.MeasureText(chosen->fontSize, chosen->text.substr(0, i), chosen->bold);
		const int mid = (prevW + curW) / 2;
		if (relX < mid) {
			outCharIdx = chosen->charStart + (i - 1);
			return true;
		}
		prevW = curW;
	}
	outCharIdx = chosen->charStart + chosen->charLen;
	return true;
}

std::string ExtractSelectedChatText(const LobbyState &state, const LobbyHitRegions &hit)
{
	size_t sMsg = 0;
	size_t sChar = 0;
	size_t eMsg = 0;
	size_t eChar = 0;
	if (!GetNormalizedChatSelection(state, sMsg, sChar, eMsg, eChar))
		return {};
	if (hit.chatSelectableMsgs.empty())
		return {};

	std::string out;
	const size_t maxIdx = hit.chatSelectableMsgs.size() - 1;
	const size_t clampedStart = std::min(sMsg, maxIdx);
	const size_t clampedEnd = std::min(eMsg, maxIdx);
	for (size_t mi = clampedStart; mi <= clampedEnd; ++mi) {
		const std::string &ft = hit.chatSelectableMsgs[mi].fullText;
		const size_t lo = (mi == clampedStart) ? std::min(sChar, ft.size()) : 0;
		const size_t hi = (mi == clampedEnd) ? std::min(eChar, ft.size()) : ft.size();
		if (mi > clampedStart) {
			out.push_back('\n');
		}
		if (lo < hi) {
			out.append(ft, lo, hi - lo);
		}
	}
	return out;
}

void AppendAsciiInput(LobbyState &state, const char *utf8Text)
{
	size_t maxLen = 0;
	std::string *buf = GetActiveInputBuffer(state, &maxLen);
	if (buf == nullptr || utf8Text == nullptr)
		return;

	const bool digitsOnly = (state.focus == LobbyFocusField::CreateLevelDiffInput);
	std::string filtered = FilterLobbyAsciiInput(utf8Text, maxLen, digitsOnly);
	if (filtered.empty())
		return;

	ClearChatSelection(state);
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

	if (state.focus == LobbyFocusField::ChatInput) {
		TryActivateWhisperModeFromInput(state);
	}
}

void CopyLobbyClipboardText(const LobbyState &state, const LobbyHitRegions &hit)
{
	const std::string *buf = nullptr;
	if (!IsPasswordFocus(state.focus)) {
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
		case LobbyFocusField::CreateLevelDiffInput:
			buf = &state.createLevelDiffText;
			break;
		case LobbyFocusField::JoinFilterInput:
			buf = &state.joinFilterText;
			break;
		case LobbyFocusField::FeedbackInput:
			buf = &state.feedbackText;
			break;
		case LobbyFocusField::FriendsAddInput:
			buf = &state.friendsAddInputText;
			break;
		default:
			break;
		}
	}

	// 1. Explicit text selection in the active input box takes top priority
	if (buf != nullptr && !buf->empty()) {
		const auto [lo, hi] = GetInputSelectionRange(state, buf->size());
		if (lo < hi) {
			const std::string slice = buf->substr(lo, hi - lo);
			SDL_SetClipboardText(slice.c_str());
			return;
		}
	}

	// 2. Active click-drag/double-click text selection in the Lobby chat log
	if (state.chatSelActive) {
		const std::string chatSel = ExtractSelectedChatText(state, hit);
		if (!chatSel.empty()) {
			SDL_SetClipboardText(chatSel.c_str());
			return;
		}
	}

	// 3. Whole focused non-password input buffer if no partial range is selected
	if (buf != nullptr && !buf->empty()) {
		SDL_SetClipboardText(buf->c_str());
		return;
	}

	// 4. Fallback when input is empty/unfocused: copy selected game name (Join drawer) or selected player name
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

void RenderTiledStoneSurface(
    SDL_Renderer *r,
    const SDL_Rect &rect,
    const LobbyTexture *stoneTex,
    bool hovered,
    bool active = false,
    bool enabled = true)
{
	if (rect.w <= 0 || rect.h <= 0)
		return;
	if (stoneTex == nullptr || stoneTex->tex == nullptr || stoneTex->w <= 0 || stoneTex->h <= 0) {
		SDL_Color fallback = LobbyPalette::BgSurface;
		if (!enabled)
			fallback = LobbyPalette::BgChrome;
		else if (active)
			fallback = LobbyPalette::BgSurfaceActive;
		else if (hovered)
			fallback = LobbyPalette::BgSurfaceHover;
		FillRect(r, rect, fallback);
		return;
	}

	SDL_Rect prevClip {};
	const bool hadClip = SDL_RenderIsClipEnabled(r) == SDL_TRUE;
	if (hadClip)
		SDL_RenderGetClipRect(r, &prevClip);

	SDL_Rect effectiveClip = rect;
	if (hadClip) {
		SDL_Rect intersect {};
		if (SDL_IntersectRect(&prevClip, &rect, &intersect) != SDL_TRUE || intersect.w <= 0 || intersect.h <= 0)
			return;
		effectiveClip = intersect;
	}
	SDL_RenderSetClipRect(r, &effectiveClip);

	if (!enabled) {
		SDL_SetTextureColorMod(stoneTex->tex, 155, 155, 162);
	} else if (active) {
		SDL_SetTextureColorMod(stoneTex->tex, 255, 238, 204);
	} else if (hovered) {
		SDL_SetTextureColorMod(stoneTex->tex, 255, 255, 255);
	} else {
		SDL_SetTextureColorMod(stoneTex->tex, 224, 224, 230);
	}
	SDL_SetTextureAlphaMod(stoneTex->tex, 255);

	for (int ty = rect.y; ty < rect.y + rect.h; ty += stoneTex->h) {
		for (int tx = rect.x; tx < rect.x + rect.w; tx += stoneTex->w) {
			SDL_Rect dst { tx, ty, stoneTex->w, stoneTex->h };
			SDL_RenderCopy(r, stoneTex->tex, nullptr, &dst);
		}
	}

	if (enabled && (hovered || active)) {
		SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
		if (active) {
			FillRect(r, rect, SDL_Color { 112, 86, 38, 56 });
		} else {
			FillRect(r, rect, SDL_Color { 255, 240, 210, 24 });
		}
		SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
	} else if (!enabled) {
		SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
		FillRect(r, rect, SDL_Color { 0, 0, 0, 72 });
		SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
	}

	if (hadClip)
		SDL_RenderSetClipRect(r, &prevClip);
	else
		SDL_RenderSetClipRect(r, nullptr);
}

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
    bool useDiabloFont = false,
    const LobbyTexture *stoneTex = nullptr,
    bool enabled = true)
{
	SDL_Color bg = LobbyPalette::BgSurface;
	SDL_Color fg = LobbyPalette::TextGold;
	SDL_Color bevelHi = LobbyPalette::BorderBevelHi;
	SDL_Color bevelLo = LobbyPalette::BorderBevelLo;

	if (style == FlatBtnStyle::Gold) {
		bg = (enabled && hovered) ? LobbyPalette::BtnGoldHover : LobbyPalette::BtnGoldBg;
		fg = enabled ? LobbyPalette::TextGold : LobbyPalette::TextMuted;
		bevelHi = LobbyPalette::BorderGoldHi;
		bevelLo = LobbyPalette::BtnGoldShadow;
		FillRect(r, rect, bg);
	} else if (style == FlatBtnStyle::Danger) {
		bg = (enabled && hovered) ? LobbyPalette::BorderCrimson : LobbyPalette::BtnDangerBg;
		fg = (enabled && hovered) ? LobbyPalette::TextWhite : LobbyPalette::BtnDangerText;
		bevelHi = LobbyPalette::BtnDangerHi;
		bevelLo = LobbyPalette::BtnDangerLo;
		FillRect(r, rect, bg);
	} else {
		if (!enabled) {
			fg = LobbyPalette::TextDim;
		} else if (active) {
			fg = LobbyPalette::TextPrimary;
		} else if (hovered) {
			fg = LobbyPalette::TextPrimary;
		}
		RenderTiledStoneSurface(r, rect, stoneTex, hovered, active, enabled);
	}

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

void DrawKeyboardFocusRing(SDL_Renderer *r, const SDL_Rect &rect)
{
	if (rect.w <= 4 || rect.h <= 4)
		return;
	DrawRectBorder(r, rect, LobbyPalette::BorderGoldHi, 2);
	SDL_Rect inner { rect.x + 2, rect.y + 2, rect.w - 4, rect.h - 4 };
	if (inner.w > 2 && inner.h > 2) {
		DrawRectBorder(r, inner, LobbyPalette::TextWhite, 1);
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
    SDL_Color textColorOverride = LobbyPalette::TextPrimary,
    const std::string &prefixText = "",
    SDL_Color prefixColor = LobbyPalette::TextPrimary)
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

	SDL_Rect bodyInner = inner;
	if (!prefixText.empty()) {
		const int prefixMaxW = std::max(0, inner.w - 24);
		const int rawPrefixW = fonts.MeasureText(fontSize, prefixText, false);
		const int prefixW = std::min(prefixMaxW, rawPrefixW);
		const std::string drawnPrefix = (rawPrefixW > prefixMaxW && prefixMaxW > 12)
		    ? fonts.Ellipsize(fontSize, prefixText, prefixMaxW, false)
		    : prefixText;
		fonts.DrawTextVertCentered(fontSize, inner.x, inner, drawnPrefix, prefixColor, false);
		bodyInner.x = inner.x + prefixW;
		bodyInner.w = std::max(1, inner.w - prefixW);

		SDL_Rect bodyClip {};
		if (SDL_IntersectRect(&effectiveClip, &bodyInner, &bodyClip) == SDL_TRUE && bodyClip.w > 0 && bodyClip.h > 0) {
			SDL_RenderSetClipRect(r, &bodyClip);
		}
	}

	if (value.empty()) {
		if (prefixText.empty()) {
			fonts.DrawTextVertCentered(fontSize, bodyInner.x, bodyInner, placeholder, LobbyPalette::TextDim, false);
		}
		if (focused) {
			const bool showCaret = (((SDL_GetTicks() - caretResetTick) / 530) % 2) == 0;
			if (showCaret) {
				const int caretH = std::min(bodyInner.h - 6, fontSize + 4);
				const int caretY = bodyInner.y + (bodyInner.h - caretH) / 2;
				FillRect(r, SDL_Rect { bodyInner.x, caretY, 1, caretH }, LobbyPalette::TextGold);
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
		const int drawX = ComputeSingleLineDrawX(fonts, bodyInner, display, fontSize, effCaret);

		if (hasSel) {
			const int selStartPx = fonts.MeasureText(fontSize, display.substr(0, selLo));
			const int selEndPx = fonts.MeasureText(fontSize, display.substr(0, selHi));
			const int selH = std::min(bodyInner.h - 4, fontSize + 6);
			const int selY = bodyInner.y + (bodyInner.h - selH) / 2;
			const int selW = std::max(2, selEndPx - selStartPx + 2);
			FillRect(r, SDL_Rect { drawX + selStartPx - 1, selY, selW, selH }, SDL_Color { 0x7A, 0x5E, 0x24, 0xFF });
		}

		const SDL_Color textColor = (hasSel && selLo == 0 && selHi == display.size())
		    ? LobbyPalette::TextWhite
		    : textColorOverride;
		fonts.DrawTextVertCentered(fontSize, drawX, bodyInner, display, textColor, false);

		if (focused && !hasSel) {
			const bool showCaret = (((SDL_GetTicks() - caretResetTick) / 530) % 2) == 0;
			if (showCaret) {
				const int caretPx = fonts.MeasureText(fontSize, display.substr(0, effCaret));
				const int caretH = std::min(bodyInner.h - 6, fontSize + 4);
				const int caretY = bodyInner.y + (bodyInner.h - caretH) / 2;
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

void RenderLeftRailPollBox(
    SDL_Renderer *r,
    LobbyFontCache &fonts,
    const LobbyLayout &layout,
    const LobbyState &state,
    LobbyHitRegions &hit,
    int mouseX,
    int mouseY,
    bool inputBlocked)
{
	const LobbyActivePoll &poll = state.activePoll;
	if (!poll.active || poll.optionCount < 2 || layout.railPollRect.h < 76 || layout.railPollRect.w < 100)
		return;

	const SDL_Rect &slot = layout.railPollRect;
	const bool compact = (slot.h < 220);
	const int padX = 8;
	const int padY = compact ? 6 : 8;
	const int innerW = std::max(40, slot.w - padX * 2);
	const int optCount = static_cast<int>(poll.optionCount);

	// Enforce global minimum readable font floor across the Poll Box, auto-fitting question lines on tight viewports
	const int minF = layout.fsMinFloor;

	struct PollMetrics {
		int hdrFs = 18;
		int qFs = 19;
		int optFs = 18;
		int footFs = 18;
		int hdrLH = 20;
		int qLH = 22;
		int optLH = 20;
		int footLH = 20;
		int optGap = 5;
		int optH = 28;
		int headerAndQH = 0;
		int footerBlockH = 0;
		int neededCardH = 0;
		std::vector<std::string> qLines;
	};

	auto computeMetrics = [&](float scale, size_t maxQLines) -> PollMetrics {
		PollMetrics m;
		m.hdrFs = std::max(minF, ClampRound(static_cast<float>(minF) * scale, minF, 22));
		m.qFs = std::max(minF, ClampRound(static_cast<float>(std::max(minF, layout.fsUi)) * scale, minF, 23));
		m.optFs = std::max(minF, ClampRound(static_cast<float>(minF) * scale, minF, 21));
		m.footFs = minF;

		m.hdrLH = fonts.GetLineHeight(m.hdrFs);
		m.qLH = fonts.GetLineHeight(m.qFs);
		m.optLH = fonts.GetLineHeight(m.optFs);
		m.footLH = fonts.GetLineHeight(m.footFs);

		m.qLines = fonts.WrapText(m.qFs, poll.question, innerW);
		if (m.qLines.size() > maxQLines) {
			m.qLines.resize(maxQLines);
			m.qLines.back() = fonts.Ellipsize(m.qFs, m.qLines.back() + "...", innerW);
		}
		if (m.qLines.empty()) {
			m.qLines.push_back("Server Poll");
		}

		m.optGap = compact ? 4 : 6;
		m.footerBlockH = poll.hasVoted ? (m.footLH + (compact ? 3 : 6)) : (!state.pollError.empty() ? (m.footLH + 4) : 0);
		m.headerAndQH = padY + m.hdrLH + (compact ? 3 : 5) + static_cast<int>(m.qLines.size()) * m.qLH + (compact ? 5 : 8);

		const int minOptH = std::max(24, m.optLH + (compact ? 4 : 6));
		const int maxOptH = std::max(minOptH + 4, m.optLH + (compact ? 8 : 12));
		const int availForOpts = slot.h - m.headerAndQH - m.footerBlockH - padY;
		const int rawPerOpt = (availForOpts - m.optGap * std::max(0, optCount - 1)) / std::max(1, optCount);
		m.optH = ClampInt(rawPerOpt, minOptH, maxOptH);
		m.neededCardH = m.headerAndQH + optCount * m.optH + std::max(0, optCount - 1) * m.optGap + m.footerBlockH + padY;
		return m;
	};

	PollMetrics pm = computeMetrics(1.0f, compact ? 2u : 3u);
	if (pm.neededCardH > slot.h) {
		const std::array<std::pair<float, size_t>, 4> fallbacks { {
			{ 1.0f, 2u },
			{ 0.92f, 2u },
			{ 0.85f, 2u },
			{ 0.78f, 1u },
		} };
		for (const auto &[sc, maxLines] : fallbacks) {
			PollMetrics cand = computeMetrics(sc, maxLines);
			pm = std::move(cand);
			if (pm.neededCardH <= slot.h)
				break;
		}
	}

	// Final safety clamp on optH if viewport is ultra-cramped so rows never overflow the card bottom
	const int availFinal = std::max(optCount * 16, slot.h - pm.headerAndQH - pm.footerBlockH - padY);
	const int maxFitOptH = std::max(16, (availFinal - pm.optGap * std::max(0, optCount - 1)) / std::max(1, optCount));
	if (pm.optH > maxFitOptH) {
		pm.optH = maxFitOptH;
		pm.neededCardH = pm.headerAndQH + optCount * pm.optH + std::max(0, optCount - 1) * pm.optGap + pm.footerBlockH + padY;
	}

	const int cardH = std::min(slot.h, pm.neededCardH);
	const int cardY = slot.y + std::max(0, (slot.h - cardH) / 2);
	SDL_Rect cardRect { slot.x, cardY, slot.w, cardH };

	FillRect(r, cardRect, LobbyPalette::BgWell);
	DrawRectBorder(r, cardRect, LobbyPalette::BorderIron, 1);
	FillRect(r, SDL_Rect { cardRect.x, cardRect.y, cardRect.w, 2 }, LobbyPalette::BorderGold);

	SDL_Rect clip { cardRect.x + 1, cardRect.y + 1, std::max(0, cardRect.w - 2), std::max(0, cardRect.h - 2) };
	SDL_RenderSetClipRect(r, &clip);

	int curY = cardRect.y + padY;
	const int textX = cardRect.x + padX;
	fonts.DrawText(pm.hdrFs, textX, curY, "SERVER POLL", LobbyPalette::TextGold, true);
	curY += pm.hdrLH + (compact ? 3 : 5);

	for (const std::string &line : pm.qLines) {
		fonts.DrawText(pm.qFs, textX, curY, line, LobbyPalette::TextPrimary, false);
		curY += pm.qLH;
	}
	curY += compact ? 5 : 8;

	for (int i = 0; i < optCount; ++i) {
		SDL_Rect optRect { textX, curY, innerW, pm.optH };
		const std::string &optText = poll.options[static_cast<size_t>(i)];
		const bool hovered = !inputBlocked && PointInRect(mouseX, mouseY, optRect) && PointInRect(mouseX, mouseY, clip);

		if (!poll.hasVoted) {
			FillRect(r, optRect, hovered ? LobbyPalette::BgSurfaceHover : LobbyPalette::BgSurface);
			DrawRectBorder(r, optRect, hovered ? LobbyPalette::BorderGold : LobbyPalette::BorderIron, 1);
			const std::string clipped = fonts.Ellipsize(pm.optFs, optText, std::max(16, optRect.w - 14));
			fonts.DrawTextVertCentered(pm.optFs, optRect.x + 7, optRect, clipped,
			    hovered ? LobbyPalette::TextPrimary : LobbyPalette::TextGold, hovered);
		} else {
			const uint32_t votes = poll.optionVotes[static_cast<size_t>(i)];
			const int pct = (poll.totalVotes > 0U)
			    ? ClampInt(static_cast<int>(std::lround(100.0 * static_cast<double>(votes) / static_cast<double>(poll.totalVotes))), 0, 100)
			    : 0;
			const bool isChosen = (poll.votedOption == static_cast<uint8_t>(i));
			const bool hoverOther = hovered && !isChosen;

			FillRect(r, optRect, hoverOther ? LobbyPalette::BgSurfaceHover : LobbyPalette::BgChrome);
			const int barW = static_cast<int>(std::lround(static_cast<double>(std::max(0, optRect.w - 2)) * (static_cast<double>(pct) / 100.0)));
			if (barW > 0) {
				SDL_Rect barRect { optRect.x + 1, optRect.y + 1, barW, std::max(1, optRect.h - 2) };
				FillRect(r, barRect,
				    isChosen ? SDL_Color { 0x5E, 0x48, 0x20, 0xFF }
				             : (hoverOther ? SDL_Color { 0x38, 0x3A, 0x4C, 0xFF } : SDL_Color { 0x29, 0x2A, 0x36, 0xFF }));
			}
			DrawRectBorder(r, optRect,
			    isChosen ? LobbyPalette::BorderGold : (hoverOther ? LobbyPalette::BorderGoldHi : LobbyPalette::BorderIron), 1);

			const std::string statText = std::to_string(pct) + "% (" + std::to_string(votes) + ")";
			const int statW = fonts.MeasureText(pm.optFs, statText, isChosen);
			const int statX = std::max(optRect.x + 6, optRect.x + optRect.w - 6 - statW);
			const std::string prefix = isChosen ? "* " : "";
			const int lblMaxW = std::max(16, statX - (optRect.x + 6) - 5);
			const std::string lbl = fonts.Ellipsize(pm.optFs, prefix + optText, lblMaxW, isChosen);
			fonts.DrawTextVertCentered(pm.optFs, optRect.x + 6, optRect, lbl,
			    isChosen ? LobbyPalette::TextGold : (hoverOther ? LobbyPalette::TextWhite : LobbyPalette::TextPrimary), isChosen);
			fonts.DrawTextVertCentered(pm.optFs, statX, optRect, statText,
			    isChosen ? LobbyPalette::TextGold : (hoverOther ? LobbyPalette::TextPrimary : LobbyPalette::TextMuted), isChosen);
		}
		if (state.activeDrawer == LobbyDrawerType::None && state.kbFocus == LobbyKbFocus::RailPoll && state.kbPollIdx == i) {
			DrawKeyboardFocusRing(r, optRect);
		}
		hit.pollOptionBtns.push_back(PollOptionHit { static_cast<uint8_t>(i), optRect });
		curY += pm.optH + pm.optGap;
	}

	if (poll.hasVoted) {
		std::string foot = "Total votes: " + std::to_string(poll.totalVotes) + " | Click to change";
		if (fonts.MeasureText(pm.footFs, foot, false) > innerW) {
			const std::string shortFoot = "Total: " + std::to_string(poll.totalVotes) + " | Click to change";
			if (fonts.MeasureText(pm.footFs, shortFoot, false) <= innerW) {
				foot = shortFoot;
			} else {
				foot = "Total votes: " + std::to_string(poll.totalVotes);
			}
		}
		fonts.DrawText(pm.footFs, textX, curY + (compact ? 0 : 1), fonts.Ellipsize(pm.footFs, foot, innerW), LobbyPalette::TextMuted, false);
	} else if (!state.pollError.empty()) {
		fonts.DrawText(pm.footFs, textX, curY + 1, fonts.Ellipsize(pm.footFs, state.pollError, innerW), LobbyPalette::ChatError, false);
	}

	SDL_RenderSetClipRect(r, nullptr);
}

void RenderLeftRail(
    SDL_Renderer *r,
    LobbyFontCache &fonts,
    DiabloFontCache &diabloFonts,
    const LobbyAssets &assets,
    const LobbyLayout &layout,
    const LobbyState &state,
    LobbyHitRegions &hit,
    int mouseX,
    int mouseY,
    bool inputBlocked)
{
	FillRect(r, layout.leftRailRect, LobbyPalette::BgChrome);
	DrawBevelOut(r, layout.leftRailRect);

	// 1. Top-Left Logo Sprite (assets/infinity-small.gif priority, fallback assets/infinity-small.png; 599x337)
	// Vertically centers the visible pixel band [VisibleMinY..VisibleMaxY] equidistant between the top
	// inner border of leftRailRect (logoSlotRect.y) and the top edge of CHANNELS (logoSlotRect.y + h).
	SDL_Texture *logoTex = assets.logo.GetTexture();
	const int logoW = assets.logo.Width();
	const int logoH = assets.logo.Height();
	if (logoTex != nullptr && logoW > 0 && logoH > 0) {
		const int visMinY = std::clamp(assets.logo.VisibleMinY(), 0, logoH - 1);
		const int visMaxY = std::clamp(assets.logo.VisibleMaxY(), visMinY, logoH - 1);
		const int visH = std::max(1, visMaxY - visMinY + 1);
		const int padY = ClampInt(layout.logoSlotRect.h / 16, 2, 4);
		const int maxW = std::max(16, static_cast<int>(std::lround(static_cast<float>(layout.logoSlotRect.w) * 0.90f)));
		const int maxH = std::max(16, layout.logoSlotRect.h - padY * 2);
		const float scale = std::min(
		    static_cast<float>(maxW) / static_cast<float>(logoW),
		    static_cast<float>(maxH) / static_cast<float>(visH));
		const int drawW = std::max(1, static_cast<int>(std::lround(static_cast<float>(logoW) * scale)));
		const int drawH = std::max(1, static_cast<int>(std::lround(static_cast<float>(logoH) * scale)));
		const int drawY = ComputeVisibleCenteredDrawY(
		    layout.logoSlotRect.y,
		    layout.logoSlotRect.h,
		    logoH,
		    visMinY,
		    visMaxY,
		    drawH,
		    padY);
		SDL_Rect dst {
			layout.logoSlotRect.x + (layout.logoSlotRect.w - drawW) / 2,
			drawY,
			drawW,
			drawH
		};
		const bool hadClip = SDL_RenderIsClipEnabled(r) == SDL_TRUE;
		SDL_Rect prevClip {};
		if (hadClip)
			SDL_RenderGetClipRect(r, &prevClip);
		SDL_Rect logoClip = layout.logoSlotRect;
		if (hadClip)
			SDL_IntersectRect(&prevClip, &layout.logoSlotRect, &logoClip);
		SDL_RenderSetClipRect(r, &logoClip);
		SDL_RenderCopy(r, logoTex, nullptr, &dst);
		SDL_RenderSetClipRect(r, hadClip ? &prevClip : nullptr);
	} else {
		FillRect(r, layout.logoSlotRect, LobbyPalette::BgWell);
		DrawRectBorder(r, layout.logoSlotRect, LobbyPalette::BorderGold, 1);
		SDL_Rect titleRow { layout.logoSlotRect.x, layout.logoSlotRect.y + 8, layout.logoSlotRect.w, layout.logoSlotRect.h / 2 };
		diabloFonts.DrawCentered(fonts, titleRow, layout.fsTitle, "ETERNITY", LobbyPalette::TextGold);
		SDL_Rect subRow { layout.logoSlotRect.x, layout.logoSlotRect.y + layout.logoSlotRect.h / 2 + 4, layout.logoSlotRect.w, layout.logoSlotRect.h / 3 };
		fonts.DrawTextCentered(layout.fsTiny, subRow, "ETERNAL.MONSTER", LobbyPalette::TextMuted, false);
	}

	// 2. Top Primary Navigation Buttons (Diablo Exocet font + carved-stone texture)
	const bool hoverChannels = !inputBlocked && PointInRect(mouseX, mouseY, layout.btnRailChannels);
	const bool hoverCreate = !inputBlocked && PointInRect(mouseX, mouseY, layout.btnRailCreate);
	const bool hoverJoin = !inputBlocked && PointInRect(mouseX, mouseY, layout.btnRailJoin);
	const bool hoverFeedback = !inputBlocked && PointInRect(mouseX, mouseY, layout.btnRailFeedback);
	const bool hoverSettings = !inputBlocked && PointInRect(mouseX, mouseY, layout.btnRailSettings);
	const bool hoverQuit = !inputBlocked && PointInRect(mouseX, mouseY, layout.btnRailQuit);

	const int diabloRailFs = std::max(layout.fsHeader + 2, 21);
	RenderFlatButton(r, fonts, &diabloFonts, layout.btnRailChannels, "Channels", diabloRailFs, FlatBtnStyle::Standard,
	    hoverChannels, state.activeDrawer == LobbyDrawerType::Channels, true, &assets.stoneBtnTex);
	RenderFlatButton(r, fonts, &diabloFonts, layout.btnRailCreate, "Create", diabloRailFs, FlatBtnStyle::Standard,
	    hoverCreate, state.activeDrawer == LobbyDrawerType::Create, true, &assets.stoneBtnTex);
	RenderFlatButton(r, fonts, &diabloFonts, layout.btnRailJoin, "Join", diabloRailFs, FlatBtnStyle::Standard,
	    hoverJoin, state.activeDrawer == LobbyDrawerType::Join, true, &assets.stoneBtnTex);

	if (state.activeDrawer == LobbyDrawerType::None) {
		if (state.kbFocus == LobbyKbFocus::RailChannels)
			DrawKeyboardFocusRing(r, layout.btnRailChannels);
		else if (state.kbFocus == LobbyKbFocus::RailCreate)
			DrawKeyboardFocusRing(r, layout.btnRailCreate);
		else if (state.kbFocus == LobbyKbFocus::RailJoin)
			DrawKeyboardFocusRing(r, layout.btnRailJoin);
	}

	// 2b. Anonymous Server Poll Card (shown in open left-rail space when active)
	RenderLeftRailPollBox(r, fonts, layout, state, hit, mouseX, mouseY, inputBlocked);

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
	// Player/Realm status box typography anchored cleanly at or above the global minimum floor
	const int plateNameFs = std::max(layout.fsMinFloor + 2, ClampRound(static_cast<float>(layout.viewportW) * 0.0135f, 20, 28));
	const int plateClassFs = std::max(layout.fsMinFloor, ClampRound(static_cast<float>(layout.viewportW) * 0.0141f, 20, 26));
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

	// Live Realm Stats & Ping (global minimum readable floor: 18px @ 480p..720p, 21px @ 1080p)
	const int statsAreaTop = divY + 5;
	const int statsAreaH = std::max(1, (layout.charPlateRect.y + layout.charPlateRect.h - cpPadY) - statsAreaTop);
	const int statFs = layout.fsMinFloor;
	const int statLH = fonts.GetLineHeight(statFs);
	const int rowStride = std::max(statLH, statsAreaH / 4);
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

	// Send Feedback button (carved-stone texture + bevel + drop shadow)
	const bool fbActive = (state.activeDrawer == LobbyDrawerType::Feedback);
	RenderFlatButton(r, fonts, &diabloFonts, layout.btnRailFeedback, "Send Feedback", layout.fsSmall,
	    FlatBtnStyle::Standard, hoverFeedback, fbActive, true, &assets.stoneBtnTex);
	if (state.activeDrawer == LobbyDrawerType::None && state.kbFocus == LobbyKbFocus::RailFeedback)
		DrawKeyboardFocusRing(r, layout.btnRailFeedback);

	// Game Settings button (carved-stone texture + bevel + drop shadow)
	RenderFlatButton(r, fonts, &diabloFonts, layout.btnRailSettings, "Game Settings", layout.fsSmall,
	    FlatBtnStyle::Standard, hoverSettings, false, true, &assets.stoneBtnTex);
	if (state.activeDrawer == LobbyDrawerType::None && state.kbFocus == LobbyKbFocus::RailSettings)
		DrawKeyboardFocusRing(r, layout.btnRailSettings);

	// Character Select button (Diablo Exocet font with drop shadow, crimson accent, no confirm popup)
	FillRect(r, layout.btnRailQuit, hoverQuit ? LobbyPalette::BorderCrimson : LobbyPalette::BtnDangerBg);
	DrawBevel(r, layout.btnRailQuit, LobbyPalette::BorderCrimson, LobbyPalette::BorderCrimsonLo, 2);
	diabloFonts.DrawCentered(fonts, layout.btnRailQuit, std::max(layout.fsHeader + 1, 18), "Character Select",
	    hoverQuit ? LobbyPalette::TextWhite : LobbyPalette::BtnQuitText, /*dropShadow=*/true);
	if (state.activeDrawer == LobbyDrawerType::None && state.kbFocus == LobbyKbFocus::RailQuit)
		DrawKeyboardFocusRing(r, layout.btnRailQuit);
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

void RenderServerTimeClock(
    SDL_Renderer *r,
    LobbyFontCache &fonts,
    DiabloFontCache &diabloFonts,
    const LobbyLayout &layout,
    const LobbyState &state)
{
	if (layout.serverTimeRect.w < 60 || layout.serverTimeRect.h < 16)
		return;

	const int64_t secOfDay = ComputeDisplayServerSecOfDay(state);
	const std::string timeStr = FormatServerTimeHHMMSS(secOfDay);
	const int targetH = std::max(layout.fsHeader, 16);

	SDL_RenderSetClipRect(r, &layout.serverTimeRect);
	diabloFonts.DrawLabeledTabularClock(fonts, layout.serverTimeRect, targetH, "REALM TIME", timeStr,
	    LobbyPalette::TextGold, LobbyPalette::PingGood, /*dropShadow=*/true);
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

	const int chatTsFs = ClampInt(layout.fsChat - 3, layout.fsMinFloor, 23);
	const int lineH = static_cast<int>(std::ceil(static_cast<float>(fonts.GetLineHeight(layout.fsChat)) * 1.18f));
	const int msgGap = 5;

	struct LaidOutMsg {
		size_t msgIndex = 0;
		const LobbyMessage *msg = nullptr;
		std::string tsText;
		int tsW = 0;
		bool hasCrown = false;
		int crownW = 0;
		std::string roleTag;
		uint8_t senderRole = 0;
		int roleW = 0;
		size_t roleCharStart = 0;
		std::string senderTag;
		int senderW = 0;
		size_t senderCharStart = 0;
		size_t bodyCharStart = 0;
		std::string fullText;
		std::vector<WrappedTextSpan> spans;
		int totalH = 0;
	};

	std::vector<LaidOutMsg> laid;
	laid.reserve(ch.messages.size());
	hit.chatSelectableMsgs.reserve(ch.messages.size());
	int totalContentH = 0;

	for (size_t mi = 0; mi < ch.messages.size(); ++mi) {
		const LobbyMessage &m = ch.messages[mi];
		LaidOutMsg item;
		item.msgIndex = mi;
		item.msg = &m;
		item.tsText = "[" + m.ts + "]";
		item.tsW = fonts.MeasureText(chatTsFs, item.tsText) + 8;
		int prefixW = item.tsW;
		item.fullText = item.tsText + " ";

		if (m.type == LobbyMessageType::Player) {
			item.hasCrown = ((m.flags & realm::CHAT_FLAG_TORMENT_CROWN) != 0) || (m.senderKillLevel >= 3);
			if (item.hasCrown) {
				item.crownW = kTormentCrownW + 4;
				prefixW += item.crownW;
			}
			// A64: Server-stamped authoritative staff role badge ONLY (never parsed from message text)
			const char *roleLabel = RoleBadgeLabel(m.senderRole);
			if (roleLabel[0] != '\0') {
				item.roleTag = roleLabel;
				item.senderRole = m.senderRole;
				item.roleW = fonts.MeasureText(layout.fsChat, item.roleTag, true) + 6;
				prefixW += item.roleW;
				item.roleCharStart = item.fullText.size();
				item.fullText += item.roleTag + " ";
			}
			item.senderTag = "<" + m.sender + ">";
			item.senderW = fonts.MeasureText(layout.fsChat, item.senderTag, true) + 8;
			prefixW += item.senderW;
			item.senderCharStart = item.fullText.size();
			item.fullText += item.senderTag + " ";
		}

		item.bodyCharStart = item.fullText.size();
		item.fullText += m.text;
		item.spans = WrapTextToSpans(fonts, layout.fsChat, m.text, innerW, prefixW);
		item.totalH = static_cast<int>(item.spans.size()) * lineH + msgGap;
		totalContentH += item.totalH;
		hit.chatSelectableMsgs.push_back(ChatSelectableMsg { mi, item.fullText });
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

	size_t selStartMsg = 0;
	size_t selStartChar = 0;
	size_t selEndMsg = 0;
	size_t selEndChar = 0;
	const bool hasChatSel = GetNormalizedChatSelection(state, selStartMsg, selStartChar, selEndMsg, selEndChar);

	auto emitAndHighlightSeg = [&](size_t mi, size_t charStart, const std::string &segText,
	                               int sx, int sy, int sw, int sh, int fs, bool bold) {
		const size_t charLen = segText.size();
		hit.chatVisSegs.push_back(ChatVisualSeg { mi, charStart, charLen, segText, sx, sy, sw, sh, fs, bold });
		if (!hasChatSel || mi < selStartMsg || mi > selEndMsg || charLen == 0)
			return;
		const size_t msgLo = (mi == selStartMsg) ? selStartChar : 0;
		const size_t msgHi = (mi == selEndMsg) ? selEndChar : std::string::npos;
		const size_t oLo = std::max(charStart, msgLo);
		const size_t oHi = std::min(charStart + charLen, msgHi);
		if (oLo >= oHi)
			return;
		const int pxLo = fonts.MeasureText(fs, segText.substr(0, oLo - charStart), bold);
		const int pxHi = fonts.MeasureText(fs, segText.substr(0, oHi - charStart), bold);
		SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
		FillRect(r, SDL_Rect { sx + pxLo, sy, std::max(2, pxHi - pxLo), sh }, SDL_Color { 0x8A, 0x6A, 0x28, 175 });
		SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
	};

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
		const int tsGlyphW = fonts.MeasureText(chatTsFs, item.tsText, false);
		emitAndHighlightSeg(item.msgIndex, 0, item.tsText, x, drawY, tsGlyphW, lineH, chatTsFs, false);
		fonts.DrawText(chatTsFs, x, drawY + tsOffsetY, item.tsText, LobbyPalette::TextMuted, false, hasBgTex);
		x += item.tsW;

		if (m.type == LobbyMessageType::Player) {
			if (item.hasCrown) {
				DrawTormentCrown(r, x, drawY + std::max(0, (chatLH - kTormentCrownH) / 2));
				x += item.crownW;
			}
			if (!item.roleTag.empty()) {
				const int roleGlyphW = fonts.MeasureText(layout.fsChat, item.roleTag, true);
				emitAndHighlightSeg(item.msgIndex, item.roleCharStart, item.roleTag, x, drawY, roleGlyphW, lineH, layout.fsChat, true);
				fonts.DrawText(layout.fsChat, x, drawY, item.roleTag, RoleBadgeColor(item.senderRole), true, hasBgTex);
				x += item.roleW;
			}
			const bool isSelf = (ToLowerAscii(m.sender) == ToLowerAscii(state.selfPlayer.name));
			const int senderGlyphW = fonts.MeasureText(layout.fsChat, item.senderTag, true);
			SDL_Rect senderRect { x, drawY, item.senderW - 5, lineH };
			const bool senderHover = !inputBlocked && !isSelf && !state.chatSelDragging && PointInRect(mouseX, mouseY, senderRect) && PointInRect(mouseX, mouseY, clipRect);
			const std::string resolvedCls = LookupSenderClass(state, m.sender, m.senderClass);
			SDL_Color senderCol = ClassBadgeColor(resolvedCls);
			emitAndHighlightSeg(item.msgIndex, item.senderCharStart, item.senderTag, x, drawY, senderGlyphW, lineH, layout.fsChat, true);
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

		const bool colorizeClasses = (m.type == LobbyMessageType::System
		    || m.type == LobbyMessageType::Welcome
		    || m.type == LobbyMessageType::Announcement);
		for (size_t li = 0; li < item.spans.size(); ++li) {
			const WrappedTextSpan &sp = item.spans[li];
			const int lx = (li == 0) ? x : innerX;
			const int ly = drawY + static_cast<int>(li) * lineH;
			const int lineW = fonts.MeasureText(layout.fsChat, sp.str, false);
			emitAndHighlightSeg(item.msgIndex, item.bodyCharStart + sp.start, sp.str, lx, ly, lineW, lineH, layout.fsChat, false);
			if (colorizeClasses && HasClassColorSpan(sp.str)) {
				int curX = lx;
				const auto spans = SplitClassColorSpans(sp.str);
				for (const ClassColorSpan &span : spans) {
					const std::string spanStr(span.text);
					const SDL_Color spanColor = LobbyClassColorFromKind(span.kind, msgColor);
					fonts.DrawText(layout.fsChat, curX, ly, spanStr, spanColor, false, hasBgTex);
					curX += fonts.MeasureText(layout.fsChat, spanStr, false);
				}
			} else {
				fonts.DrawText(layout.fsChat, lx, ly, sp.str, msgColor, false, hasBgTex);
			}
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
	const bool rosterFocused = (state.activeDrawer == LobbyDrawerType::None && state.kbFocus == LobbyKbFocus::RosterList);
	FillRect(r, layout.rosterPanelRect, LobbyPalette::BgWell);
	DrawRectBorder(r, layout.rosterPanelRect, rosterFocused ? LobbyPalette::BorderGoldHi : LobbyPalette::BorderIron, 2);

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

	const int rosterNameFs = std::max(layout.fsMinFloor + 2, ClampRound(static_cast<float>(layout.viewportW) * 0.0143f, 20, 25));
	const int rosterLvlFs = std::max(layout.fsMinFloor, ClampRound(static_cast<float>(layout.viewportW) * 0.0127f, 18, 22));
	const int rosterBadgeFs = std::max(layout.fsMinFloor, ClampRound(static_cast<float>(layout.viewportW) * 0.0115f, 18, 21));

	// Scrollable Roster List (reclaims full panel height below header; redundant Target footer removed)
	if (chIt != state.channels.end()) {
		const auto &players = chIt->second.players;
		const int rowH = std::max(38, fonts.GetLineHeight(rosterNameFs) + 10);
		const int rowGap = 2;
		const int totalH = static_cast<int>(players.size()) * (rowH + rowGap) + 8;
		const int viewH = layout.rosterListRect.h;
		hit.rosterContentHeight = totalH;
		hit.rosterViewHeight = viewH;
		hit.rosterRowStride = rowH + rowGap;

		const int maxScroll = std::max(0, totalH - viewH);
		state.rosterScrollOffset = ClampInt(state.rosterScrollOffset, 0, maxScroll);
		const bool needsScroll = totalH > viewH;
		const int listW = layout.rosterListRect.w - (needsScroll ? kScrollbarWidth : 0);
		const int lvlColW = std::max(30, fonts.MeasureText(rosterLvlFs, "99", false) + 4);

		SDL_Rect listClip { layout.rosterListRect.x, layout.rosterListRect.y, listW, layout.rosterListRect.h };
		SDL_RenderSetClipRect(r, &listClip);

		int curY = layout.rosterListRect.y + 4 - state.rosterScrollOffset;
		for (size_t pi = 0; pi < players.size(); ++pi) {
			const LobbyPlayer &p = players[pi];
			SDL_Rect rowRect { layout.rosterListRect.x + 4, curY, std::max(20, listW - 8), rowH };
			const bool visible = (rowRect.y + rowRect.h >= listClip.y) && (rowRect.y <= listClip.y + listClip.h);
			if (visible) {
				const bool isSelected = (state.selectedPlayer == p.name);
				const bool kbRowSel = rosterFocused && (state.kbRosterIdx == static_cast<int>(pi));
				const bool hovered = !inputBlocked && PointInRect(mouseX, mouseY, rowRect) && PointInRect(mouseX, mouseY, listClip);

				if (isSelected || kbRowSel) {
					FillRect(r, rowRect, LobbyPalette::BgSurfaceActive);
					DrawRectBorder(r, rowRect, LobbyPalette::BorderGold, kbRowSel ? 2 : 1);
				} else if (hovered) {
					FillRect(r, rowRect, LobbyPalette::BgChrome);
					DrawRectBorder(r, rowRect, LobbyPalette::BorderBevelLo, 1);
				}
				if (kbRowSel)
					DrawKeyboardFocusRing(r, rowRect);

				const SDL_Color clsColor = ClassBadgeColor(p.cls);

				// Right-aligned hero level
				const int lvlRightX = rowRect.x + 7 + lvlColW;
				fonts.DrawTextRightVertCentered(rosterLvlFs, lvlRightX, rowRect, std::to_string(p.level), LobbyPalette::TextMuted, false);

				// Classic Battle.net 5-bar Ping Signal Meter on far right of every roster row
				int rightLimitX = rowRect.x + rowRect.w - 7;
				{
					const uint16_t playerPingMs = ResolvePlayerRosterPingMs(state, p);
					const int pingBottomY = rowRect.y + (rowRect.h + 16) / 2;
					DrawRosterSignalBars(r, rightLimitX, pingBottomY, playerPingMs);
					rightLimitX -= 30; // 23px bars + 7px breathing room so names clip cleanly
				}

				int nameX = lvlRightX + 8;

				// Torment Crown badge (diabloKillLevel >= 3)
				if (p.diabloKillLevel >= 3 && nameX + kTormentCrownW + 4 < rightLimitX) {
					DrawTormentCrown(r, nameX, rowRect.y + (rowRect.h - kTormentCrownH) / 2);
					nameX += kTormentCrownW + 4;
				}

				// A64: Server-stamped authoritative staff role badge ([MOD] / [GM] / [ADMIN])
				const char *roleTag = RoleBadgeLabel(p.roleBadge);
				if (roleTag[0] != '\0') {
					const int tagW = fonts.MeasureText(rosterBadgeFs, roleTag, true);
					if (nameX + tagW + 6 < rightLimitX) {
						fonts.DrawTextVertCentered(rosterBadgeFs, nameX, rowRect, roleTag, RoleBadgeColor(p.roleBadge), true);
						nameX += tagW + 5;
					}
				}

				// Player Name in class color (ellipsized cleanly)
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
}

void RenderBottomBar(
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
	const std::string placeholder = "Message #" + state.activeChannel + " - or /w <player> <msg>, /clear, /help";
	const std::string whisperPrefix = GetChatInputPrefix(state);
	const SDL_Color chatInputColor = (!whisperPrefix.empty() || IsWhisperChatInput(state.chatInputText))
	    ? LobbyPalette::ChatWhisper
	    : LobbyPalette::TextPrimary;
	RenderTextInputBox(
	    r, fonts, layout.chatInputRect, state.chatInputText, placeholder,
	    layout.fsChat, state.focus == LobbyFocusField::ChatInput, false, state.caretResetTick,
	    state.inputAllSelected, state.inputCaret, state.inputSelAnchor, chatInputColor,
	    whisperPrefix, LobbyPalette::ChatWhisper);
	if (state.activeDrawer == LobbyDrawerType::None && state.kbFocus == LobbyKbFocus::ChatInput)
		DrawKeyboardFocusRing(r, layout.chatInputRect);

	const bool hoverSend = !inputBlocked && PointInRect(mouseX, mouseY, layout.btnSendRect);
	const bool hoverFriends = PointInRect(mouseX, mouseY, layout.btnWhisperRect);
	const bool friendsActive = (state.activeDrawer == LobbyDrawerType::Friends);

	const int diabloActionFs = std::max(layout.fsHeader + 1, 18);
	RenderFlatButton(r, fonts, &diabloFonts, layout.btnSendRect, "Send", diabloActionFs, FlatBtnStyle::Standard, hoverSend, false, true, &assets.stoneBtnTex);
	RenderFlatButton(r, fonts, &diabloFonts, layout.btnWhisperRect, "Friends", diabloActionFs, FlatBtnStyle::Standard, hoverFriends, friendsActive, true, &assets.stoneBtnTex);
	if (state.activeDrawer == LobbyDrawerType::None) {
		if (state.kbFocus == LobbyKbFocus::BtnSend)
			DrawKeyboardFocusRing(r, layout.btnSendRect);
		else if (state.kbFocus == LobbyKbFocus::BtnFriends)
			DrawKeyboardFocusRing(r, layout.btnWhisperRect);
	}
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
	if (state.kbFocus == LobbyKbFocus::ChCustomInput)
		DrawKeyboardFocusRing(r, hit.chCustomInputRect);
	RenderFlatButton(r, fonts, &diabloFonts, hit.chJoinBtnRect, "Join", layout.fsHeader, FlatBtnStyle::Gold,
	    !inputBlocked && PointInRect(mouseX, mouseY, hit.chJoinBtnRect), false, true);
	if (state.kbFocus == LobbyKbFocus::ChJoinBtn)
		DrawKeyboardFocusRing(r, hit.chJoinBtnRect);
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
	DrawRectBorder(r, hit.chListBoxRect,
	    state.kbFocus == LobbyKbFocus::ChPresetList ? LobbyPalette::BorderGoldHi : LobbyPalette::BorderIron, 2);

	// A61: Remove channel description text and render larger, clean single-line channel names
	const int chanNameFs = ClampRound(static_cast<float>(layout.fsTitle) * 1.05f, 22, 30);
	const int itemH = std::max(54, fonts.GetLineHeight(chanNameFs) + 20);
	const int itemGap = 8;
	const int totalH = static_cast<int>(state.presetChannels.size()) * (itemH + itemGap) + 12;
	const int viewH = std::max(20, boxH - 4);
	hit.presetContentHeight = totalH;
	hit.presetViewHeight = viewH;
	hit.presetRowStride = itemH + itemGap;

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
	for (size_t pi = 0; pi < state.presetChannels.size(); ++pi) {
		const LobbyPresetChannel &pc = state.presetChannels[pi];
		SDL_Rect itemRect { hit.chListBoxRect.x + 8, itemY, std::max(40, innerW - 12), itemH };
		const bool hovered = !inputBlocked && PointInRect(mouseX, mouseY, itemRect) && PointInRect(mouseX, mouseY, listClip);
		const bool kbSelected = (state.kbFocus == LobbyKbFocus::ChPresetList) && (state.kbPresetIdx == static_cast<int>(pi));

		FillRect(r, itemRect, (hovered || kbSelected) ? LobbyPalette::BgSurface : LobbyPalette::BgChrome);
		DrawRectBorder(r, itemRect, (hovered || kbSelected) ? LobbyPalette::BorderGold : LobbyPalette::BorderIron, kbSelected ? 2 : 1);
		if (kbSelected)
			DrawKeyboardFocusRing(r, itemRect);

		const auto chIt = state.channels.find(pc.id);
		const size_t onlineCount = (chIt != state.channels.end())
		    ? std::max<size_t>(chIt->second.totalOccupants, chIt->second.players.size())
		    : 0;
		const bool isOpen = std::find(state.openTabs.begin(), state.openTabs.end(), pc.id) != state.openTabs.end();

		const std::string onlineStr = (onlineCount > 0 || !state.isClosedRealmLive)
		    ? (std::to_string(onlineCount) + " online")
		    : "Click to join";
		const int onlineW = fonts.MeasureText(layout.fsSmall, onlineStr);
		int rightCursor = itemRect.x + itemRect.w - 12;
		fonts.DrawTextRightVertCentered(layout.fsSmall, rightCursor, itemRect, onlineStr, LobbyPalette::TextMuted, false);
		rightCursor -= onlineW + 10;

		if (isOpen) {
			const int badgeW = fonts.MeasureText(layout.fsTiny, "OPEN") + 14;
			const int badgeH = fonts.GetLineHeight(layout.fsTiny) + 6;
			SDL_Rect openBadge { rightCursor - badgeW, itemRect.y + (itemRect.h - badgeH) / 2, badgeW, badgeH };
			DrawRectBorder(r, openBadge, LobbyPalette::PingGood, 1);
			fonts.DrawTextCentered(layout.fsTiny, openBadge, "OPEN", LobbyPalette::PingGood, false);
			rightCursor -= badgeW + 10;
		}

		const int leftMaxW = std::max(40, rightCursor - (itemRect.x + 14));
		fonts.DrawTextVertCentered(chanNameFs, itemRect.x + 14, itemRect,
		    fonts.Ellipsize(chanNameFs, "#" + pc.id, leftMaxW, true),
		    (hovered || kbSelected) ? LobbyPalette::TextGold : LobbyPalette::TextPrimary, true, /*dropShadow=*/true);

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
    const LobbyAssets &assets,
    const LobbyLayout &layout,
    const LobbyState &state,
    LobbyHitRegions &hit,
    const SDL_Rect &bodyRect,
    const SDL_Rect &footerRect,
    int mouseX,
    int mouseY,
    bool inputBlocked)
{
	const bool compactBody = (bodyRect.h < 450);
	const bool ultraCompact = (bodyRect.h < 390);
	const int padX = 16;
	const int padY = compactBody ? 6 : ClampRound(static_cast<float>(layout.viewportH) * 0.011f, 8, 14);
	const int gapY = compactBody ? 5 : ClampRound(static_cast<float>(layout.viewportH) * 0.011f, 7, 12);
	const int labelGap = compactBody ? 2 : 4;
	const int inputH = compactBody ? 32 : ClampRound(static_cast<float>(layout.viewportH) * 0.042f, 34, 42);
	const int selH = compactBody ? 30 : ClampRound(static_cast<float>(layout.viewportH) * 0.040f, 34, 40);
	const int lblLH = fonts.GetLineHeight(layout.fsSmall);
	const int x = bodyRect.x + padX;
	const int w = std::max(60, bodyRect.w - padX * 2);
	int curY = bodyRect.y + padY;

	// Game Name + Random Game Name Generator Button
	fonts.DrawText(layout.fsSmall, x, curY, "GAME NAME *", LobbyPalette::TextMuted, true);
	curY += lblLH + labelGap;
	const int randomBtnW = std::max(96, fonts.MeasureText(layout.fsSmall, "RANDOM", true) + 22);
	hit.cgNameInputRect = SDL_Rect { x, curY, std::max(60, w - randomBtnW - 8), inputH };
	hit.cgRandomBtnRect = SDL_Rect { x + w - randomBtnW, curY, randomBtnW, inputH };
	RenderTextInputBox(r, fonts, hit.cgNameInputRect, state.createNameText,
	    "e.g. Infernal Torment 42", layout.fsUi, state.focus == LobbyFocusField::CreateNameInput, false, state.caretResetTick,
	    state.inputAllSelected, state.inputCaret, state.inputSelAnchor);
	if (state.kbFocus == LobbyKbFocus::CgNameInput)
		DrawKeyboardFocusRing(r, hit.cgNameInputRect);
	RenderFlatButton(r, fonts, &diabloFonts, hit.cgRandomBtnRect, "Random", layout.fsSmall, FlatBtnStyle::Standard,
	    !inputBlocked && PointInRect(mouseX, mouseY, hit.cgRandomBtnRect), false, true, &assets.stoneBtnTex);
	if (state.kbFocus == LobbyKbFocus::CgRandomBtn)
		DrawKeyboardFocusRing(r, hit.cgRandomBtnRect);
	curY += inputH + gapY;

	// Password
	fonts.DrawText(layout.fsSmall, x, curY, "PASSWORD (OPTIONAL)", LobbyPalette::TextMuted, true);
	curY += lblLH + labelGap;
	hit.cgPassInputRect = SDL_Rect { x, curY, w, inputH };
	RenderTextInputBox(r, fonts, hit.cgPassInputRect, state.createPassText,
	    "Leave blank for public", layout.fsUi, state.focus == LobbyFocusField::CreatePassInput, true, state.caretResetTick,
	    state.inputAllSelected, state.inputCaret, state.inputSelAnchor);
	if (state.kbFocus == LobbyKbFocus::CgPassInput)
		DrawKeyboardFocusRing(r, hit.cgPassInputRect);
	curY += inputH + gapY;

	// Difficulty Selector
	fonts.DrawText(layout.fsSmall, x, curY, "DIFFICULTY", LobbyPalette::TextMuted, true);
	curY += lblLH + labelGap;
	static constexpr std::array<const char *, 4> kDiffs = { "Normal", "Nightmare", "Hell", "Torment" };
	static constexpr std::array<LobbyKbFocus, 4> kDiffKb = { LobbyKbFocus::CgDiff0, LobbyKbFocus::CgDiff1, LobbyKbFocus::CgDiff2, LobbyKbFocus::CgDiff3 };
	const int diffGap = 6;
	const int diffBtnW = (w - diffGap * 3) / 4;
	for (size_t i = 0; i < 4; ++i) {
		const int bx = x + static_cast<int>(i) * (diffBtnW + diffGap);
		const int bw = (i == 3) ? (x + w - bx) : diffBtnW;
		hit.cgDiffBtns[i] = SDL_Rect { bx, curY, bw, selH };
		const bool selected = (state.createDifficulty == kDiffs[i]);
		const bool hovered = !inputBlocked && PointInRect(mouseX, mouseY, hit.cgDiffBtns[i]);

		SDL_Color fg = hovered ? LobbyPalette::TextPrimary : LobbyPalette::TextMuted;
		SDL_Color border = LobbyPalette::BorderIron;
		int borderThick = 1;

		if (selected) {
			borderThick = 2;
			if (std::string(kDiffs[i]) == "Torment") {
				FillRect(r, hit.cgDiffBtns[i], LobbyPalette::TormentSelectedBg);
				fg = LobbyPalette::TormentSelectedText;
				border = LobbyPalette::BorderCrimson;
			} else {
				RenderTiledStoneSurface(r, hit.cgDiffBtns[i], &assets.stoneBtnTex, hovered, true);
				fg = LobbyPalette::TextGold;
				border = LobbyPalette::BorderGold;
			}
		} else {
			RenderTiledStoneSurface(r, hit.cgDiffBtns[i], &assets.stoneBtnTex, hovered, false);
		}

		DrawRectBorder(r, hit.cgDiffBtns[i], border, borderThick);
		diabloFonts.DrawCentered(fonts, hit.cgDiffBtns[i], layout.fsSmall, kDiffs[i], fg, /*dropShadow=*/true);
		if (state.kbFocus == kDiffKb[i])
			DrawKeyboardFocusRing(r, hit.cgDiffBtns[i]);
	}
	curY += selH + gapY;

	// Max Players & Game Speed selectors (side-by-side on ultra-compact 480p so all 6 sections fit cleanly)
	static constexpr std::array<int, 3> kMaxPlayers = { 2, 3, 4 };
	static constexpr std::array<LobbyKbFocus, 3> kPlrKb = { LobbyKbFocus::CgMaxPlr0, LobbyKbFocus::CgMaxPlr1, LobbyKbFocus::CgMaxPlr2 };
	static constexpr std::array<const char *, 2> kSpeedLabels = { "Normal", "Fast (1.25x)" };
	static constexpr std::array<uint8_t, 2> kSpeedVals = { realm::GameSpeedNormal, realm::GameSpeedFast };
	static constexpr std::array<LobbyKbFocus, 2> kSpeedKb = { LobbyKbFocus::CgSpeed0, LobbyKbFocus::CgSpeed1 };

	if (ultraCompact) {
		const int splitGap = 10;
		const int leftW = (w - splitGap) * 52 / 100;
		const int rightX = x + leftW + splitGap;
		const int rightW = w - leftW - splitGap;
		fonts.DrawText(layout.fsSmall, x, curY, "MAX PLAYERS", LobbyPalette::TextMuted, true);
		fonts.DrawText(layout.fsSmall, rightX, curY, "GAME SPEED", LobbyPalette::TextMuted, true);
		curY += lblLH + labelGap;

		const int plrGap = 4;
		const int plrBtnW = (leftW - plrGap * 2) / 3;
		for (size_t i = 0; i < 3; ++i) {
			const int bx = x + static_cast<int>(i) * (plrBtnW + plrGap);
			const int bw = (i == 2) ? (x + leftW - bx) : plrBtnW;
			hit.cgPlayerBtns[i] = SDL_Rect { bx, curY, bw, selH };
			const bool selected = (state.createMaxPlayers == kMaxPlayers[i]);
			const bool hovered = !inputBlocked && PointInRect(mouseX, mouseY, hit.cgPlayerBtns[i]);
			RenderTiledStoneSurface(r, hit.cgPlayerBtns[i], &assets.stoneBtnTex, hovered, selected);
			DrawRectBorder(r, hit.cgPlayerBtns[i], selected ? LobbyPalette::BorderGold : LobbyPalette::BorderIron, selected ? 2 : 1);
			diabloFonts.DrawCentered(fonts, hit.cgPlayerBtns[i], layout.fsSmall, std::to_string(kMaxPlayers[i]) + "P",
			    selected ? LobbyPalette::TextGold : (hovered ? LobbyPalette::TextPrimary : LobbyPalette::TextMuted), /*dropShadow=*/true);
			if (state.kbFocus == kPlrKb[i])
				DrawKeyboardFocusRing(r, hit.cgPlayerBtns[i]);
		}

		const int spdGap = 4;
		const int spdBtnW = (rightW - spdGap) / 2;
		for (size_t i = 0; i < 2; ++i) {
			const int bx = rightX + static_cast<int>(i) * (spdBtnW + spdGap);
			const int bw = (i == 1) ? (rightX + rightW - bx) : spdBtnW;
			hit.cgSpeedBtns[i] = SDL_Rect { bx, curY, bw, selH };
			const bool selected = (state.createGameSpeed == kSpeedVals[i]);
			const bool hovered = !inputBlocked && PointInRect(mouseX, mouseY, hit.cgSpeedBtns[i]);
			RenderTiledStoneSurface(r, hit.cgSpeedBtns[i], &assets.stoneBtnTex, hovered, selected);
			DrawRectBorder(r, hit.cgSpeedBtns[i], selected ? LobbyPalette::BorderGold : LobbyPalette::BorderIron, selected ? 2 : 1);
			diabloFonts.DrawCentered(fonts, hit.cgSpeedBtns[i], layout.fsSmall, (i == 0) ? "Normal" : "Fast",
			    selected ? LobbyPalette::TextGold : (hovered ? LobbyPalette::TextPrimary : LobbyPalette::TextMuted), /*dropShadow=*/true);
			if (state.kbFocus == kSpeedKb[i])
				DrawKeyboardFocusRing(r, hit.cgSpeedBtns[i]);
		}
		curY += selH + gapY;
	} else {
		fonts.DrawText(layout.fsSmall, x, curY, "MAX PLAYERS", LobbyPalette::TextMuted, true);
		curY += lblLH + labelGap;
		const int plrGap = 6;
		const int plrBtnW = (w - plrGap * 2) / 3;
		for (size_t i = 0; i < 3; ++i) {
			const int bx = x + static_cast<int>(i) * (plrBtnW + plrGap);
			const int bw = (i == 2) ? (x + w - bx) : plrBtnW;
			hit.cgPlayerBtns[i] = SDL_Rect { bx, curY, bw, selH };
			const bool selected = (state.createMaxPlayers == kMaxPlayers[i]);
			const bool hovered = !inputBlocked && PointInRect(mouseX, mouseY, hit.cgPlayerBtns[i]);

			RenderTiledStoneSurface(r, hit.cgPlayerBtns[i], &assets.stoneBtnTex, hovered, selected);
			DrawRectBorder(r, hit.cgPlayerBtns[i], selected ? LobbyPalette::BorderGold : LobbyPalette::BorderIron, selected ? 2 : 1);
			diabloFonts.DrawCentered(fonts, hit.cgPlayerBtns[i], layout.fsSmall, std::to_string(kMaxPlayers[i]) + " Players",
			    selected ? LobbyPalette::TextGold : (hovered ? LobbyPalette::TextPrimary : LobbyPalette::TextMuted), /*dropShadow=*/true);
			if (state.kbFocus == kPlrKb[i])
				DrawKeyboardFocusRing(r, hit.cgPlayerBtns[i]);
		}
		curY += selH + gapY;

		fonts.DrawText(layout.fsSmall, x, curY, "GAME SPEED", LobbyPalette::TextMuted, true);
		curY += lblLH + labelGap;
		const int spdGap = 6;
		const int spdBtnW = (w - spdGap) / 2;
		for (size_t i = 0; i < 2; ++i) {
			const int bx = x + static_cast<int>(i) * (spdBtnW + spdGap);
			const int bw = (i == 1) ? (x + w - bx) : spdBtnW;
			hit.cgSpeedBtns[i] = SDL_Rect { bx, curY, bw, selH };
			const bool selected = (state.createGameSpeed == kSpeedVals[i]);
			const bool hovered = !inputBlocked && PointInRect(mouseX, mouseY, hit.cgSpeedBtns[i]);

			RenderTiledStoneSurface(r, hit.cgSpeedBtns[i], &assets.stoneBtnTex, hovered, selected);
			DrawRectBorder(r, hit.cgSpeedBtns[i], selected ? LobbyPalette::BorderGold : LobbyPalette::BorderIron, selected ? 2 : 1);
			diabloFonts.DrawCentered(fonts, hit.cgSpeedBtns[i], layout.fsSmall, kSpeedLabels[i],
			    selected ? LobbyPalette::TextGold : (hovered ? LobbyPalette::TextPrimary : LobbyPalette::TextMuted), /*dropShadow=*/true);
			if (state.kbFocus == kSpeedKb[i])
				DrawKeyboardFocusRing(r, hit.cgSpeedBtns[i]);
		}
		curY += selH + gapY;
	}

	// A55: Level Difference toggle + numeric range input (clamped 1..49 when enabled)
	fonts.DrawText(layout.fsSmall, x, curY, "LEVEL DIFFERENCE (OPTIONAL)", LobbyPalette::TextMuted, true);
	curY += lblLH + labelGap;
	const int toggleW = std::max(112, fonts.MeasureText(layout.fsSmall, "ENABLED", true) + 28);
	const int rangeBoxW = std::max(72, fonts.MeasureText(layout.fsUi, "1-49", false) + 28);
	hit.cgLevelDiffToggleRect = SDL_Rect { x, curY, toggleW, selH };
	hit.cgLevelDiffInputRect = SDL_Rect { x + toggleW + 8, curY, rangeBoxW, selH };

	const bool lvlHover = !inputBlocked && PointInRect(mouseX, mouseY, hit.cgLevelDiffToggleRect);
	RenderTiledStoneSurface(r, hit.cgLevelDiffToggleRect, &assets.stoneBtnTex, lvlHover, state.createLevelDiffEnabled);
	DrawRectBorder(r, hit.cgLevelDiffToggleRect,
	    state.createLevelDiffEnabled ? LobbyPalette::BorderGold : LobbyPalette::BorderIron,
	    state.createLevelDiffEnabled ? 2 : 1);
	diabloFonts.DrawCentered(fonts, hit.cgLevelDiffToggleRect, layout.fsSmall,
	    state.createLevelDiffEnabled ? "Enabled" : "Off",
	    state.createLevelDiffEnabled ? LobbyPalette::TextGold : (lvlHover ? LobbyPalette::TextPrimary : LobbyPalette::TextMuted),
	    /*dropShadow=*/true);
	if (state.kbFocus == LobbyKbFocus::CgLevelDiffToggle)
		DrawKeyboardFocusRing(r, hit.cgLevelDiffToggleRect);

	if (state.createLevelDiffEnabled) {
		RenderTextInputBox(r, fonts, hit.cgLevelDiffInputRect, state.createLevelDiffText,
		    "1-49", layout.fsUi, state.focus == LobbyFocusField::CreateLevelDiffInput, false, state.caretResetTick,
		    state.inputAllSelected, state.inputCaret, state.inputSelAnchor);
		if (state.kbFocus == LobbyKbFocus::CgLevelDiffInput)
			DrawKeyboardFocusRing(r, hit.cgLevelDiffInputRect);
	} else {
		FillRect(r, hit.cgLevelDiffInputRect, LobbyPalette::BgApp);
		DrawRectBorder(r, hit.cgLevelDiffInputRect, LobbyPalette::BorderIron, 1);
		fonts.DrawTextCentered(layout.fsSmall, hit.cgLevelDiffInputRect, "--", LobbyPalette::TextDim, false);
	}

	const int hintX = hit.cgLevelDiffInputRect.x + hit.cgLevelDiffInputRect.w + 10;
	const int hintMaxW = std::max(0, (x + w) - hintX);
	if (hintMaxW > 40) {
		std::string diffHint = "Any hero level";
		SDL_Color diffHintCol = LobbyPalette::TextDim;
		if (state.createLevelDiffEnabled) {
			int parsed = 0;
			bool ok = !state.createLevelDiffText.empty();
			for (char ch : state.createLevelDiffText) {
				if (ch < '0' || ch > '9') {
					ok = false;
					break;
				}
				parsed = parsed * 10 + (ch - '0');
			}
			if (ok && parsed >= 1 && parsed <= 49) {
				const int selfLv = ClampInt(state.selfPlayer.level > 0 ? state.selfPlayer.level : 1, 1, 50);
				const int loLv = ClampInt(selfLv - parsed, 1, 50);
				const int hiLv = ClampInt(selfLv + parsed, 1, 50);
				diffHint = "+/-" + std::to_string(parsed) + " (Lv " + std::to_string(loLv) + "-" + std::to_string(hiLv) + ")";
				diffHintCol = LobbyPalette::TextGold;
			} else {
				diffHint = "Enter 1-49";
				diffHintCol = LobbyPalette::ChatError;
			}
		}
		fonts.DrawTextVertCentered(layout.fsSmall, hintX, hit.cgLevelDiffInputRect,
		    fonts.Ellipsize(layout.fsSmall, diffHint, hintMaxW), diffHintCol, false);
	}
	curY += selH + gapY;

	if (!state.createError.empty()) {
		fonts.DrawText(layout.fsSmall, x, curY, fonts.Ellipsize(layout.fsSmall, state.createError, w), LobbyPalette::ChatError, false);
	} else if (state.createDifficulty == "Torment" && state.isClosedRealmLive
	    && (state.selfPlayer.level < 33 || state.selfPlayer.diabloKillLevel < 3)) {
		fonts.DrawText(layout.fsSmall, x, curY,
		    fonts.Ellipsize(layout.fsSmall, "Torment requires Lv 33+ and Hell Diablo defeated.", w),
		    LobbyPalette::PingMed, false);
	}

	// Footer: Cancel + Create Game (Diablo font)
	FillRect(r, footerRect, LobbyPalette::BgApp);
	FillRect(r, SDL_Rect { footerRect.x, footerRect.y, footerRect.w, 2 }, LobbyPalette::BorderIron);

	const int btnH = 40;
	const int btnY = footerRect.y + (footerRect.h - btnH) / 2;
	const int submitW = std::min(182, std::max(150, (footerRect.w - 44) * 60 / 100));
	const int cancelW = std::min(116, std::max(96, (footerRect.w - 44) * 36 / 100));
	hit.cgSubmitBtnRect = SDL_Rect { footerRect.x + footerRect.w - 16 - submitW, btnY, submitW, btnH };
	hit.cgCancelBtnRect = SDL_Rect { hit.cgSubmitBtnRect.x - 10 - cancelW, btnY, cancelW, btnH };

	RenderFlatButton(r, fonts, &diabloFonts, hit.cgCancelBtnRect, "Cancel", layout.fsHeader, FlatBtnStyle::Standard,
	    !inputBlocked && PointInRect(mouseX, mouseY, hit.cgCancelBtnRect), false, true, &assets.stoneBtnTex);
	if (state.kbFocus == LobbyKbFocus::CgCancelBtn)
		DrawKeyboardFocusRing(r, hit.cgCancelBtnRect);
	RenderFlatButton(r, fonts, &diabloFonts, hit.cgSubmitBtnRect, "Create Game", layout.fsHeader, FlatBtnStyle::Gold,
	    !inputBlocked && PointInRect(mouseX, mouseY, hit.cgSubmitBtnRect), false, true);
	if (state.kbFocus == LobbyKbFocus::CgSubmitBtn)
		DrawKeyboardFocusRing(r, hit.cgSubmitBtnRect);
}

void RenderDrawerJoin(
    SDL_Renderer *r,
    LobbyFontCache &fonts,
    DiabloFontCache &diabloFonts,
    const LobbyAssets &assets,
    const LobbyLayout &layout,
    LobbyState &state,
    LobbyHitRegions &hit,
    const SDL_Rect &bodyRect,
    int mouseX,
    int mouseY,
    bool inputBlocked)
{
	const int padX = 16;
	const int padY = ClampRound(static_cast<float>(layout.viewportH) * 0.014f, 10, 18);
	const int gapY = ClampRound(static_cast<float>(layout.viewportH) * 0.013f, 8, 16);
	const int inputH = ClampRound(static_cast<float>(layout.viewportH) * 0.044f, 36, 46);
	const int x = bodyRect.x + padX;
	const int w = std::max(60, bodyRect.w - padX * 2);

	// Top: Filter input + Refresh button
	int topY = bodyRect.y + padY;
	const int refreshW = std::max(98, fonts.MeasureText(layout.fsSmall, "REFRESH", true) + 22);
	hit.joinFilterInputRect = SDL_Rect { x, topY, std::max(60, w - refreshW - 8), inputH };
	hit.joinRefreshBtnRect = SDL_Rect { x + w - refreshW, topY, refreshW, inputH };
	RenderTextInputBox(r, fonts, hit.joinFilterInputRect, state.joinFilterText,
	    "Filter by game name or difficulty...", layout.fsUi, state.focus == LobbyFocusField::JoinFilterInput, false, state.caretResetTick,
	    state.inputAllSelected, state.inputCaret, state.inputSelAnchor);
	if (state.kbFocus == LobbyKbFocus::JoinFilterInput)
		DrawKeyboardFocusRing(r, hit.joinFilterInputRect);
	RenderFlatButton(r, fonts, &diabloFonts, hit.joinRefreshBtnRect, "Refresh", layout.fsSmall, FlatBtnStyle::Standard,
	    !inputBlocked && PointInRect(mouseX, mouseY, hit.joinRefreshBtnRect), false, true, &assets.stoneBtnTex);
	if (state.kbFocus == LobbyKbFocus::JoinRefreshBtn)
		DrawKeyboardFocusRing(r, hit.joinRefreshBtnRect);
	topY += inputH + gapY;

	// Bottom: Password + Join Selected + Error
	const int errH = fonts.GetLineHeight(layout.fsSmall) + 4;
	const int passLabelH = fonts.GetLineHeight(layout.fsSmall) + 6;
	const int bottomBlockH = passLabelH + inputH + 4 + errH;
	const int bottomY = bodyRect.y + bodyRect.h - padY - bottomBlockH;

	fonts.DrawText(layout.fsSmall, x, bottomY, "GAME PASSWORD (IF LOCKED)", LobbyPalette::TextMuted, true);
	const int passRowY = bottomY + passLabelH;
	const int joinBtnW = std::min(176, std::max(146, w * 42 / 100));
	hit.joinPassInputRect = SDL_Rect { x, passRowY, std::max(40, w - joinBtnW - 8), inputH };
	hit.joinSubmitBtnRect = SDL_Rect { x + w - joinBtnW, passRowY, joinBtnW, inputH };

	RenderTextInputBox(r, fonts, hit.joinPassInputRect, state.joinPassText,
	    "Optional password...", layout.fsUi, state.focus == LobbyFocusField::JoinPassInput, true, state.caretResetTick,
	    state.inputAllSelected, state.inputCaret, state.inputSelAnchor);
	if (state.kbFocus == LobbyKbFocus::JoinPassInput)
		DrawKeyboardFocusRing(r, hit.joinPassInputRect);
	RenderFlatButton(r, fonts, &diabloFonts, hit.joinSubmitBtnRect, "Join Selected", layout.fsHeader, FlatBtnStyle::Gold,
	    !inputBlocked && PointInRect(mouseX, mouseY, hit.joinSubmitBtnRect), false, true);
	if (state.kbFocus == LobbyKbFocus::JoinSubmitBtn)
		DrawKeyboardFocusRing(r, hit.joinSubmitBtnRect);

	if (!state.joinError.empty()) {
		fonts.DrawText(layout.fsSmall, x, passRowY + inputH + 4,
		    fonts.Ellipsize(layout.fsSmall, state.joinError, w), LobbyPalette::ChatError, false);
	}

	// Middle: Scrollable Game Table
	const int tableH = std::max(100, bottomY - gapY - topY);
	hit.joinTableBoxRect = SDL_Rect { x, topY, w, tableH };
	FillRect(r, hit.joinTableBoxRect, LobbyPalette::BgWell);
	DrawRectBorder(r, hit.joinTableBoxRect,
	    state.kbFocus == LobbyKbFocus::JoinGameList ? LobbyPalette::BorderGoldHi : LobbyPalette::BorderIron, 2);

	const int theadH = fonts.GetLineHeight(layout.fsTiny) + 14;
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

	const int rowH = std::max(40, fonts.GetLineHeight(layout.fsSmall) + 16);
	const int bodyY = theadRect.y + theadRect.h;
	const int bodyH = std::max(20, (topY + tableH - 2) - bodyY);
	const int totalH = static_cast<int>(filtered.size()) * rowH;
	hit.joinContentHeight = totalH;
	hit.joinViewHeight = bodyH;
	hit.joinRowHeight = rowH;

	const int maxScroll = std::max(0, totalH - bodyH);
	state.joinTableScrollOffset = ClampInt(state.joinTableScrollOffset, 0, maxScroll);
	const bool needsScroll = totalH > bodyH;
	const int innerW = (w - 4) - (needsScroll ? kScrollbarWidth : 0);

	const bool narrowJoinTable = (innerW < 430);
	const char *hdrDiff = narrowJoinTable ? "DIFF" : "DIFFICULTY";
	const char *hdrPlr = narrowJoinTable ? "PLR" : "PLAYERS";
	const int colNameX = theadRect.x + 8;
	const int colPingW = std::max(52, fonts.MeasureText(layout.fsTiny, "PING", true) + 10);
	const int colPlrW = std::max(52, fonts.MeasureText(layout.fsTiny, hdrPlr, true) + 12);
	const int colDiffW = std::max(narrowJoinTable ? 88 : 108,
	    std::max(fonts.MeasureText(layout.fsTiny, hdrDiff, true), fonts.MeasureText(layout.fsSmall, "Nightmare", true)) + 12);
	const int colPingRight = theadRect.x + innerW - 8;
	const int colPlrX = colPingRight - colPingW - colPlrW;
	const int colDiffX = colPlrX - colDiffW;
	const int colNameW = std::max(60, colDiffX - colNameX - 8);

	fonts.DrawTextVertCentered(layout.fsTiny, colNameX, theadRect, "GAME NAME", LobbyPalette::TextMuted, true);
	fonts.DrawTextVertCentered(layout.fsTiny, colDiffX, theadRect, hdrDiff, LobbyPalette::TextMuted, true);
	fonts.DrawTextVertCentered(layout.fsTiny, colPlrX, theadRect, hdrPlr, LobbyPalette::TextMuted, true);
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
					if (state.kbFocus == LobbyKbFocus::JoinGameList)
						DrawKeyboardFocusRing(r, rowRect);
				} else if (hovered) {
					FillRect(r, rowRect, LobbyPalette::BgChrome);
				}
				SetColor(r, LobbyPalette::BgChrome);
				SDL_RenderDrawLine(r, rowRect.x, rowRect.y + rowRect.h - 1, rowRect.x + rowRect.w - 1, rowRect.y + rowRect.h - 1);

				int nameDrawX = colNameX;
				int availNameW = colNameW;
				const int badgeH = std::min(rowRect.h - 6, fonts.GetLineHeight(layout.fsTiny) + 4);
				if (g->locked) {
					const int lockW = fonts.MeasureText(layout.fsTiny, "LOCK") + 10;
					SDL_Rect lockRect { nameDrawX, rowRect.y + (rowRect.h - badgeH) / 2, lockW, badgeH };
					DrawRectBorder(r, lockRect, LobbyPalette::BorderGold, 1);
					fonts.DrawTextCentered(layout.fsTiny, lockRect, "LOCK", LobbyPalette::BorderGold, false);
					nameDrawX += lockW + 6;
					availNameW = std::max(20, availNameW - lockW - 6);
				}
				if (g->gameSpeed == realm::GameSpeedFast) {
					const int fastW = fonts.MeasureText(layout.fsTiny, "FAST") + 10;
					SDL_Rect fastRect { nameDrawX, rowRect.y + (rowRect.h - badgeH) / 2, fastW, badgeH };
					DrawRectBorder(r, fastRect, LobbyPalette::PingGood, 1);
					fonts.DrawTextCentered(layout.fsTiny, fastRect, "FAST", LobbyPalette::PingGood, false);
					nameDrawX += fastW + 6;
					availNameW = std::max(20, availNameW - fastW - 6);
				}
				// A55: Display active server-stamped level range badge (e.g. "Lv 15-25") when restricted
				if (g->minLevel > 0 || g->maxLevel > 0) {
					std::string lvlBadge;
					if (g->minLevel > 0 && g->maxLevel > 0) {
						lvlBadge = "Lv " + std::to_string(g->minLevel) + "-" + std::to_string(g->maxLevel);
					} else if (g->minLevel > 0) {
						lvlBadge = "Lv " + std::to_string(g->minLevel) + "+";
					} else {
						lvlBadge = "Lv 1-" + std::to_string(g->maxLevel);
					}
					const int lvlW = fonts.MeasureText(layout.fsTiny, lvlBadge) + 10;
					if (availNameW > lvlW + 44) {
						SDL_Rect lvlRect { nameDrawX, rowRect.y + (rowRect.h - badgeH) / 2, lvlW, badgeH };
						DrawRectBorder(r, lvlRect, LobbyPalette::PingMed, 1);
						fonts.DrawTextCentered(layout.fsTiny, lvlRect, lvlBadge, LobbyPalette::PingMed, false);
						nameDrawX += lvlW + 6;
						availNameW = std::max(20, availNameW - lvlW - 6);
					}
				}
				fonts.DrawTextVertCentered(layout.fsSmall, nameDrawX, rowRect,
				    fonts.Ellipsize(layout.fsSmall, g->name, availNameW), LobbyPalette::TextPrimary, false);

				fonts.DrawTextVertCentered(layout.fsSmall, colDiffX, rowRect,
				    fonts.Ellipsize(layout.fsSmall, g->difficulty, colDiffW - 6, g->difficulty == "Torment"),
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
    const LobbyAssets &assets,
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
	const int padY = ClampRound(static_cast<float>(layout.viewportH) * 0.014f, 10, 18);
	const int gapY = ClampRound(static_cast<float>(layout.viewportH) * 0.015f, 10, 18);
	const int selH = ClampRound(static_cast<float>(layout.viewportH) * 0.042f, 36, 44);
	const int x = bodyRect.x + padX;
	const int w = std::max(60, bodyRect.w - padX * 2);
	int curY = bodyRect.y + padY;

	fonts.DrawText(layout.fsSmall, x, curY, "CATEGORY", LobbyPalette::TextMuted, true);
	curY += fonts.GetLineHeight(layout.fsSmall) + 6;

	static constexpr std::array<const char *, 4> kCats = { "Bug", "Suggestion", "Balance", "Other" };
	static constexpr std::array<LobbyKbFocus, 4> kCatKb = { LobbyKbFocus::FbCat0, LobbyKbFocus::FbCat1, LobbyKbFocus::FbCat2, LobbyKbFocus::FbCat3 };
	const int catGap = 6;
	const int catBtnW = (w - catGap * 3) / 4;
	for (size_t i = 0; i < 4; ++i) {
		const int bx = x + static_cast<int>(i) * (catBtnW + catGap);
		const int bw = (i == 3) ? (x + w - bx) : catBtnW;
		hit.fbCatBtns[i] = SDL_Rect { bx, curY, bw, selH };
		const bool selected = (state.feedbackCategory == kCats[i]);
		const bool hovered = !inputBlocked && PointInRect(mouseX, mouseY, hit.fbCatBtns[i]);

		RenderTiledStoneSurface(r, hit.fbCatBtns[i], &assets.stoneBtnTex, hovered, selected);
		DrawRectBorder(r, hit.fbCatBtns[i], selected ? LobbyPalette::BorderGold : LobbyPalette::BorderIron, selected ? 2 : 1);
		diabloFonts.DrawCentered(fonts, hit.fbCatBtns[i], layout.fsSmall, kCats[i],
		    selected ? LobbyPalette::TextGold : (hovered ? LobbyPalette::TextPrimary : LobbyPalette::TextMuted), /*dropShadow=*/true);
		if (state.kbFocus == kCatKb[i])
			DrawKeyboardFocusRing(r, hit.fbCatBtns[i]);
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
	if (state.kbFocus == LobbyKbFocus::FbTextInput)
		DrawKeyboardFocusRing(r, hit.fbInputRect);

	SDL_Rect inner { hit.fbInputRect.x + 12, hit.fbInputRect.y + 10, std::max(20, hit.fbInputRect.w - 24), std::max(20, hit.fbInputRect.h - 20) };
	const int lineH = static_cast<int>(std::ceil(static_cast<float>(fonts.GetLineHeight(layout.fsUi)) * 1.2f));
	hit.fbInputInnerRect = inner;
	hit.fbLineHeight = lineH;
	SDL_Rect effectiveInner {};
	const bool hasInnerClip = (SDL_IntersectRect(&layout.workspaceRect, &inner, &effectiveInner) == SDL_TRUE && effectiveInner.w > 0 && effectiveInner.h > 0);
	if (hasInnerClip) {
		SDL_RenderSetClipRect(r, &effectiveInner);
		if (state.feedbackText.empty()) {
			const auto phLines = fonts.WrapText(layout.fsUi, "Describe a bug, UI issue, or suggestion for eternal.monster...", inner.w);
			for (size_t i = 0; i < phLines.size(); ++i) {
				fonts.DrawText(layout.fsUi, inner.x, inner.y + static_cast<int>(i) * lineH, phLines[i], LobbyPalette::TextDim, false);
			}
			if (focused && (((SDL_GetTicks() - state.caretResetTick) / 530) % 2) == 0) {
				FillRect(r, SDL_Rect { inner.x, inner.y, 1, layout.fsUi + 2 }, LobbyPalette::TextGold);
			}
		} else {
			const auto spans = WrapTextToSpans(fonts, layout.fsUi, state.feedbackText, inner.w, 0);
			const auto [selLo, selHi] = focused
			    ? GetInputSelectionRange(state, state.feedbackText.size())
			    : std::pair<size_t, size_t> { 0, 0 };
			const bool hasSel = focused && (selLo < selHi);
			for (size_t i = 0; i < spans.size(); ++i) {
				const WrappedTextSpan &sp = spans[i];
				const int ly = inner.y + static_cast<int>(i) * lineH;
				if (hasSel) {
					const size_t oLo = std::max(sp.start, selLo);
					const size_t oHi = std::min(sp.start + sp.len, selHi);
					if (oLo < oHi) {
						const int pxLo = fonts.MeasureText(layout.fsUi, sp.str.substr(0, oLo - sp.start), false);
						const int pxHi = fonts.MeasureText(layout.fsUi, sp.str.substr(0, oHi - sp.start), false);
						FillRect(r, SDL_Rect { inner.x + pxLo - 1, ly - 1, std::max(2, pxHi - pxLo + 2), lineH },
						    SDL_Color { 0x7A, 0x5E, 0x24, 0xFF });
					}
				}
				fonts.DrawText(layout.fsUi, inner.x, ly, sp.str, LobbyPalette::TextPrimary, false);
			}
			if (focused && !hasSel && (((SDL_GetTicks() - state.caretResetTick) / 530) % 2) == 0) {
				const size_t caretIdx = std::min(state.inputCaret, state.feedbackText.size());
				size_t caretRow = spans.size() - 1;
				for (size_t i = 0; i < spans.size(); ++i) {
					if (caretIdx >= spans[i].start && caretIdx <= spans[i].start + spans[i].len) {
						caretRow = i;
						break;
					}
				}
				const WrappedTextSpan &csp = spans[caretRow];
				const size_t inSpan = std::min(caretIdx - csp.start, csp.str.size());
				const int caretX = inner.x + fonts.MeasureText(layout.fsUi, csp.str.substr(0, inSpan), false);
				const int caretY = inner.y + static_cast<int>(caretRow) * lineH;
				FillRect(r, SDL_Rect { caretX, caretY, 1, layout.fsUi + 2 }, LobbyPalette::TextGold);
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
	const int submitW = std::min(194, std::max(156, (footerRect.w - 44) * 60 / 100));
	const int cancelW = std::min(116, std::max(96, (footerRect.w - 44) * 36 / 100));
	hit.fbSubmitBtnRect = SDL_Rect { footerRect.x + footerRect.w - 16 - submitW, btnY, submitW, btnH };
	hit.fbCancelBtnRect = SDL_Rect { hit.fbSubmitBtnRect.x - 10 - cancelW, btnY, cancelW, btnH };

	RenderFlatButton(r, fonts, &diabloFonts, hit.fbCancelBtnRect, "Cancel", layout.fsHeader, FlatBtnStyle::Standard,
	    !inputBlocked && PointInRect(mouseX, mouseY, hit.fbCancelBtnRect), false, true, &assets.stoneBtnTex);
	if (state.kbFocus == LobbyKbFocus::FbCancelBtn)
		DrawKeyboardFocusRing(r, hit.fbCancelBtnRect);
	RenderFlatButton(r, fonts, &diabloFonts, hit.fbSubmitBtnRect, "Send Feedback", layout.fsHeader, FlatBtnStyle::Gold,
	    !inputBlocked && PointInRect(mouseX, mouseY, hit.fbSubmitBtnRect), false, true);
	if (state.kbFocus == LobbyKbFocus::FbSubmitBtn)
		DrawKeyboardFocusRing(r, hit.fbSubmitBtnRect);
}

void RenderDrawerFriends(
    SDL_Renderer *r,
    LobbyFontCache &fonts,
    DiabloFontCache &diabloFonts,
    const LobbyAssets &assets,
    const LobbyLayout &layout,
    LobbyState &state,
    LobbyHitRegions &hit,
    const SDL_Rect &bodyRect,
    int mouseX,
    int mouseY,
    bool inputBlocked)
{
	const int padX = 16;
	const int padY = ClampRound(static_cast<float>(layout.viewportH) * 0.014f, 10, 18);
	const int gapY = ClampRound(static_cast<float>(layout.viewportH) * 0.012f, 8, 14);
	const int inputH = ClampRound(static_cast<float>(layout.viewportH) * 0.044f, 38, 46);
	const int x = bodyRect.x + padX;
	const int w = std::max(80, bodyRect.w - padX * 2);
	int curY = bodyRect.y + padY;

	// Add Friend group
	fonts.DrawText(layout.fsSmall, x, curY, "ADD FRIEND (HERO OR ACCOUNT)", LobbyPalette::TextMuted, true);
	curY += fonts.GetLineHeight(layout.fsSmall) + 6;

	const int addBtnW = 92;
	hit.friendsAddInputRect = SDL_Rect { x, curY, std::max(40, w - addBtnW - 8), inputH };
	hit.friendsAddBtnRect = SDL_Rect { x + w - addBtnW, curY, addBtnW, inputH };

	RenderTextInputBox(r, fonts, hit.friendsAddInputRect, state.friendsAddInputText,
	    "Hero name or account username",
	    layout.fsUi, state.focus == LobbyFocusField::FriendsAddInput, false, state.caretResetTick,
	    state.inputAllSelected, state.inputCaret, state.inputSelAnchor);
	if (state.kbFocus == LobbyKbFocus::FriendsAddInput)
		DrawKeyboardFocusRing(r, hit.friendsAddInputRect);
	RenderFlatButton(r, fonts, &diabloFonts, hit.friendsAddBtnRect, "Add", layout.fsHeader, FlatBtnStyle::Gold,
	    !inputBlocked && PointInRect(mouseX, mouseY, hit.friendsAddBtnRect), false, true);
	if (state.kbFocus == LobbyKbFocus::FriendsAddBtn)
		DrawKeyboardFocusRing(r, hit.friendsAddBtnRect);
	curY += inputH + 6;

	if (!state.friendsStatusMsg.empty()) {
		const SDL_Color msgCol = state.friendsStatusIsError ? LobbyPalette::ChatError : LobbyPalette::PingGood;
		fonts.DrawText(layout.fsSmall, x, curY, fonts.Ellipsize(layout.fsSmall, state.friendsStatusMsg, w), msgCol, false);
	}
	curY += fonts.GetLineHeight(layout.fsSmall) + gapY;

	// Friends List header with online count
	size_t onlineCount = 0;
	for (const LobbyFriendEntry &f : state.friends) {
		if (f.status != realm::FRIEND_STATUS_OFFLINE)
			++onlineCount;
	}
	const std::string listHdr = "FRIENDS (" + std::to_string(onlineCount) + " online / " + std::to_string(state.friends.size()) + " total)";
	fonts.DrawText(layout.fsSmall, x, curY, listHdr, LobbyPalette::TextMuted, true);
	curY += fonts.GetLineHeight(layout.fsSmall) + 6;

	const int boxH = std::max(80, (bodyRect.y + bodyRect.h - padY) - curY);
	hit.friendsListBoxRect = SDL_Rect { x, curY, w, boxH };
	FillRect(r, hit.friendsListBoxRect, LobbyPalette::BgWell);
	DrawRectBorder(r, hit.friendsListBoxRect,
	    state.kbFocus == LobbyKbFocus::FriendsList ? LobbyPalette::BorderGoldHi : LobbyPalette::BorderIron,
	    state.kbFocus == LobbyKbFocus::FriendsList ? 2 : 1);

	const int innerPad = 6;
	const int viewH = std::max(20, boxH - innerPad * 2);
	const int nameLH = fonts.GetLineHeight(layout.fsUi);
	const int subLH = fonts.GetLineHeight(layout.fsTiny);
	const int rowH = std::max(60, nameLH + subLH + 16);
	const int rowGap = 4;
	const int totalH = state.friends.empty()
	    ? 0
	    : (static_cast<int>(state.friends.size()) * (rowH + rowGap) - rowGap);
	hit.friendsContentHeight = totalH;
	hit.friendsViewHeight = viewH;
	hit.friendsRowStride = rowH + rowGap;

	const int maxScroll = std::max(0, totalH - viewH);
	state.friendsScrollOffset = ClampInt(state.friendsScrollOffset, 0, maxScroll);
	const bool needsScroll = (totalH > viewH);
	const int listW = w - innerPad * 2 - (needsScroll ? (kScrollbarWidth + 4) : 0);

	SDL_Rect clip { hit.friendsListBoxRect.x + 1, hit.friendsListBoxRect.y + 1, std::max(0, w - 2 - (needsScroll ? kScrollbarWidth : 0)), std::max(0, boxH - 2) };
	SDL_RenderSetClipRect(r, &clip);

	if (state.friends.empty()) {
		const std::string emptyMsg = state.isClosedRealmLive
		    ? "No friends yet. Add a hero or account name above."
		    : "Connect to Closed Realm to view your Friends list.";
		fonts.DrawTextCentered(layout.fsSmall, clip, fonts.Ellipsize(layout.fsSmall, emptyMsg, std::max(40, clip.w - 20)), LobbyPalette::TextMuted, false);
	} else {
		int rowY = hit.friendsListBoxRect.y + innerPad - state.friendsScrollOffset;
		const int rowX = hit.friendsListBoxRect.x + innerPad;
		const int btnH = std::max(30, subLH + 8);
		const int rmW = std::max(30, fonts.MeasureText(layout.fsSmall, "x", true) + 14);
		const int joinW = std::max(64, fonts.MeasureText(layout.fsTiny, "Join", true) + 18);
		const int wBtnW = std::max(34, fonts.MeasureText(layout.fsTiny, "W", true) + 16);

		for (size_t fi = 0; fi < state.friends.size(); ++fi) {
			const LobbyFriendEntry &f = state.friends[fi];
			SDL_Rect rowRect { rowX, rowY, std::max(60, listW), rowH };
			if (rowRect.y + rowRect.h >= clip.y && rowRect.y <= clip.y + clip.h) {
				const bool rowHover = !inputBlocked && PointInRect(mouseX, mouseY, rowRect) && PointInRect(mouseX, mouseY, clip);
				const bool kbRowSel = (state.kbFocus == LobbyKbFocus::FriendsList) && (state.kbFriendIdx == static_cast<int>(fi));
				FillRect(r, rowRect, (rowHover || kbRowSel) ? LobbyPalette::BgSurfaceHover : LobbyPalette::BgChrome);
				DrawRectBorder(r, rowRect, kbRowSel ? LobbyPalette::BorderGoldHi : (rowHover ? LobbyPalette::BorderBevelHi : LobbyPalette::BorderIron), kbRowSel ? 2 : 1);

				// Status gem dot on left
				SDL_Color dotCol { 0x6E, 0x72, 0x7D, 0xFF }; // Slate Gray = Offline
				if (f.status == realm::FRIEND_STATUS_IN_LOBBY) {
					dotCol = LobbyPalette::PingGood; // Green = In Lobby
				} else if (f.status == realm::FRIEND_STATUS_IN_GAME) {
					dotCol = LobbyPalette::PingMed; // Amber/Gold = In Game
				}
				const int dotSize = 9;
				SDL_Rect dotRect { rowRect.x + 10, rowRect.y + (rowRect.h - dotSize) / 2, dotSize, dotSize };
				FillRect(r, dotRect, dotCol);

				// Right-side action buttons (right-to-left: [x], optional [Join], optional [W])
				const int btnY = rowRect.y + (rowRect.h - btnH) / 2;
				int rightX = rowRect.x + rowRect.w - 8;

				SDL_Rect rmRect { rightX - rmW, btnY, rmW, btnH };
				rightX = rmRect.x - 6;

				const bool isOnline = (f.status != realm::FRIEND_STATUS_OFFLINE);
				const bool isPrivate = ((f.flags & realm::FRIEND_FLAG_PRIVATE_GAME) != 0);
				const bool canJoin = (f.status == realm::FRIEND_STATUS_IN_GAME && !isPrivate && !f.currentGameName.empty());

				SDL_Rect joinRect {};
				if (canJoin) {
					joinRect = SDL_Rect { rightX - joinW, btnY, joinW, btnH };
					rightX = joinRect.x - 6;
				}

				SDL_Rect whisperRect {};
				if (isOnline) {
					whisperRect = SDL_Rect { rightX - wBtnW, btnY, wBtnW, btnH };
					rightX = whisperRect.x - 6;
				}

				// Draw Remove [x]
				const bool rmHover = !inputBlocked && PointInRect(mouseX, mouseY, rmRect) && PointInRect(mouseX, mouseY, clip);
				if (rmHover) {
					FillRect(r, rmRect, LobbyPalette::BtnDangerBg);
				} else {
					RenderTiledStoneSurface(r, rmRect, &assets.stoneBtnTex, false, false);
				}
				DrawRectBorder(r, rmRect, rmHover ? LobbyPalette::BorderCrimson : LobbyPalette::BorderIron, 1);
				fonts.DrawTextCentered(layout.fsSmall, rmRect, "x", rmHover ? LobbyPalette::ChatError : LobbyPalette::TextMuted, true);

				// Draw Join [Join]
				if (canJoin) {
					const bool joinHover = !inputBlocked && PointInRect(mouseX, mouseY, joinRect) && PointInRect(mouseX, mouseY, clip);
					FillRect(r, joinRect, joinHover ? LobbyPalette::BtnGoldHover : LobbyPalette::BtnGoldBg);
					DrawRectBorder(r, joinRect, joinHover ? LobbyPalette::BorderGoldHi : LobbyPalette::BorderGold, 1);
					fonts.DrawTextCentered(layout.fsTiny, joinRect, "Join", joinHover ? LobbyPalette::TextWhite : LobbyPalette::TextGold, true);
				}

				// Draw Whisper [W]
				if (isOnline) {
					const bool wHover = !inputBlocked && PointInRect(mouseX, mouseY, whisperRect) && PointInRect(mouseX, mouseY, clip);
					RenderTiledStoneSurface(r, whisperRect, &assets.stoneBtnTex, wHover, false);
					DrawRectBorder(r, whisperRect, wHover ? LobbyPalette::ChatWhisper : LobbyPalette::BorderIron, 1);
					fonts.DrawTextCentered(layout.fsTiny, whisperRect, "W", wHover ? LobbyPalette::ChatWhisper : LobbyPalette::TextPrimary, true);
				}

				// Left text block (Line 1: optional Torment Crown + Name + Lv X; Line 2: status / game)
				const int textLeftX = dotRect.x + dotRect.w + 10;
				const int textMaxW = std::max(30, rightX - textLeftX - 4);
				const int textBlockH = nameLH + subLH + 2;
				const int line1Y = rowRect.y + std::max(3, (rowRect.h - textBlockH) / 2);
				const int line2Y = line1Y + nameLH + 2;

				int nameX = textLeftX;
				int nameAvailW = textMaxW;
				if ((f.flags & realm::FRIEND_FLAG_TORMENT_CROWN) != 0) {
					DrawTormentCrown(r, nameX, line1Y + std::max(0, (nameLH - kTormentCrownH) / 2));
					nameX += kTormentCrownW + 4;
					nameAvailW = std::max(20, nameAvailW - kTormentCrownW - 4);
				}

				SDL_Color nameCol = LobbyPalette::TextMuted;
				std::string lvMeta;
				if (isOnline) {
					if (f.heroClass <= 5) {
						const std::string clsName = HeroClassNameFromWire(f.heroClass);
						nameCol = ClassBadgeColor(clsName);
						if (f.heroLevel > 0)
							lvMeta = "  Lv " + std::to_string(f.heroLevel) + " " + clsName;
					} else {
						nameCol = LobbyPalette::TextPrimary;
						if (f.heroLevel > 0)
							lvMeta = "  Lv " + std::to_string(f.heroLevel);
					}
				}

				const int metaW = lvMeta.empty() ? 0 : fonts.MeasureText(layout.fsTiny, lvMeta, false);
				const int nameClipW = (metaW > 0 && nameAvailW > metaW + 48) ? (nameAvailW - metaW) : nameAvailW;
				const std::string clippedName = fonts.Ellipsize(layout.fsUi, f.displayName, nameClipW, isOnline);
				fonts.DrawText(layout.fsUi, nameX, line1Y, clippedName, nameCol, isOnline);
				if (!lvMeta.empty() && nameAvailW > metaW + 48) {
					const int drawnNameW = fonts.MeasureText(layout.fsUi, clippedName, isOnline);
					const int metaY = line1Y + std::max(0, (nameLH - subLH) / 2);
					fonts.DrawText(layout.fsTiny, nameX + drawnNameW, metaY, lvMeta, LobbyPalette::TextMuted, false);
				}

				std::string subLine;
				SDL_Color subCol = LobbyPalette::TextDim;
				if (f.status == realm::FRIEND_STATUS_IN_LOBBY) {
					subLine = "In Lobby";
					subCol = LobbyPalette::PingGood;
				} else if (f.status == realm::FRIEND_STATUS_IN_GAME) {
					if (isPrivate) {
						subLine = "In Private Game";
						subCol = LobbyPalette::TextMuted;
					} else if (!f.currentGameName.empty()) {
						subLine = "In Game: " + f.currentGameName;
						subCol = LobbyPalette::PingMed;
					} else {
						subLine = "In Game";
						subCol = LobbyPalette::PingMed;
					}
				} else {
					subLine = "Offline";
					subCol = LobbyPalette::TextDim;
				}
				fonts.DrawText(layout.fsTiny, textLeftX, line2Y, fonts.Ellipsize(layout.fsTiny, subLine, textMaxW), subCol, false);

				hit.friendsRows.push_back(FriendRowHit { f.displayName, f.currentGameName, rowRect, whisperRect, joinRect, rmRect });
			}
			rowY += rowH + rowGap;
		}
	}

	SDL_RenderSetClipRect(r, nullptr);

	if (needsScroll) {
		SDL_Rect track { hit.friendsListBoxRect.x + w - kScrollbarWidth - 2, hit.friendsListBoxRect.y + 2, kScrollbarWidth, boxH - 4 };
		DrawScrollbar(r, track, state.friendsScrollOffset, totalH, viewH);
	}
}

void RenderDrawerOverlay(
    SDL_Renderer *r,
    LobbyFontCache &fonts,
    DiabloFontCache &diabloFonts,
    const LobbyAssets &assets,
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
	const int headerPadY = ClampRound(static_cast<float>(layout.viewportH) * 0.013f, 8, 16);
	const int headerH = std::max(46, fonts.GetLineHeight(layout.fsDrawerTitle) + headerPadY * 2);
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
	else if (state.renderedDrawer == LobbyDrawerType::Friends)
		title = "Friends";

	hit.drawerCloseRect = SDL_Rect { headerRect.x + headerRect.w - 14 - 32, headerRect.y + (headerRect.h - 32) / 2, 32, 32 };
	const int titleMaxW = std::max(60, hit.drawerCloseRect.x - (headerRect.x + 16) - 10);
	diabloFonts.DrawVertCenteredLeft(fonts, headerRect.x + 16, headerRect, titleMaxW, layout.fsDrawerTitle + 4, title, LobbyPalette::TextGold);

	const bool closeHover = !inputBlocked && PointInRect(mouseX, mouseY, hit.drawerCloseRect);
	RenderTiledStoneSurface(r, hit.drawerCloseRect, &assets.stoneBtnTex, closeHover, false);
	DrawRectBorder(r, hit.drawerCloseRect, closeHover ? LobbyPalette::BorderGold : LobbyPalette::BorderIron, 1);
	fonts.DrawTextCentered(layout.fsHeader, hit.drawerCloseRect, "x",
	    closeHover ? LobbyPalette::TextPrimary : LobbyPalette::TextGold, true);
	if (state.kbFocus == LobbyKbFocus::DrawerCloseBtn)
		DrawKeyboardFocusRing(r, hit.drawerCloseRect);

	const bool hasFooter = (state.renderedDrawer == LobbyDrawerType::Create || state.renderedDrawer == LobbyDrawerType::Feedback);
	const int footerH = hasFooter ? 56 : 0;
	SDL_Rect footerRect { drawerRect.x + 2, drawerRect.y + drawerRect.h - 2 - footerH, drawerRect.w - 4, footerH };
	SDL_Rect bodyRect { drawerRect.x + 2, headerRect.y + headerRect.h, drawerRect.w - 4, std::max(20, footerRect.y - (headerRect.y + headerRect.h)) };

	if (state.renderedDrawer == LobbyDrawerType::Channels) {
		RenderDrawerChannels(r, fonts, diabloFonts, layout, state, hit, bodyRect, mouseX, mouseY, inputBlocked);
	} else if (state.renderedDrawer == LobbyDrawerType::Create) {
		RenderDrawerCreate(r, fonts, diabloFonts, assets, layout, state, hit, bodyRect, footerRect, mouseX, mouseY, inputBlocked);
	} else if (state.renderedDrawer == LobbyDrawerType::Join) {
		RenderDrawerJoin(r, fonts, diabloFonts, assets, layout, state, hit, bodyRect, mouseX, mouseY, inputBlocked);
	} else if (state.renderedDrawer == LobbyDrawerType::Feedback) {
		RenderDrawerFeedback(r, fonts, diabloFonts, assets, layout, state, hit, bodyRect, footerRect, mouseX, mouseY, inputBlocked);
	} else if (state.renderedDrawer == LobbyDrawerType::Friends) {
		RenderDrawerFriends(r, fonts, diabloFonts, assets, layout, state, hit, bodyRect, mouseX, mouseY, inputBlocked);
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
    uint8_t fadeOverlayAlpha = 0,
    const std::string &fadeTransitionText = {},
    unsigned fadeTransitionDots = 3u,
    uint8_t fadeTransitionAlpha = 0,
    bool present = true)
{
	hit.Reset();
	SDL_RenderSetClipRect(r, nullptr);
	SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
	SetColor(r, LobbyPalette::BgApp);
	SDL_RenderClear(r);

	const bool workspaceInputBlocked = (state.activeDrawer != LobbyDrawerType::None);

	// Draw Main Workspace first: Chat Panel, Roster Panel, Bottom Bar, Tab Bar & Server Time Clock
	RenderChatPanel(r, fonts, assets, layout, state, hit, mouseX, mouseY, workspaceInputBlocked);
	RenderRosterPanel(r, fonts, diabloFonts, layout, state, hit, mouseX, mouseY, workspaceInputBlocked);
	RenderBottomBar(r, fonts, diabloFonts, assets, layout, state, mouseX, mouseY, workspaceInputBlocked);
	RenderTabBar(r, fonts, layout, state, hit, mouseX, mouseY, false);
	RenderServerTimeClock(r, fonts, diabloFonts, layout, state);

	// Draw Slide-In Drawer over workspace (clipped to workspaceRect)
	RenderDrawerOverlay(r, fonts, diabloFonts, assets, layout, state, hit, mouseX, mouseY, false);

	// Draw Left Rail ON TOP of drawer so the drawer slides seamlessly from behind it
	RenderLeftRail(r, fonts, diabloFonts, assets, layout, state, hit, mouseX, mouseY, false);

	// Classic Diablo menu fade-in overlay from black (returns to 0-GPU idle once alpha reaches 0)
	if (fadeOverlayAlpha > 0) {
		SDL_RenderSetClipRect(r, nullptr);
		SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
		SDL_SetRenderDrawColor(r, 0, 0, 0, fadeOverlayAlpha);
		SDL_RenderFillRect(r, &layout.rootRect);
	}

	// Non-blocking transition status text fade-out carried seamlessly onto entering Lobby frame
	if (fadeTransitionAlpha > 0 && !fadeTransitionText.empty()) {
		SDL_RenderSetClipRect(r, nullptr);
		diabloFonts.DrawTransitionStatus(fonts, layout.viewportW, layout.viewportH, fadeTransitionText, fadeTransitionDots, fadeTransitionAlpha);
	}

	if (present) {
		SDL_RenderPresent(r);
	}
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
    bool selectAllOnInitialFocus = false,
    const std::string &prefix = "")
{
	ClearChatSelection(state);
	const bool wasFocused = (state.focus == targetField);
	const bool shiftHeld = (SDL_GetModState() & KMOD_SHIFT) != 0;
	state.focus = targetField;
	const size_t prevCaret = wasFocused ? state.inputCaret : text.size();
	const size_t idx = HitTestSingleLineInputIndex(fonts, rect, text, fontSize, masked, prevCaret, mx, prefix);

	if (clicks >= 3 && !text.empty()) {
		state.inputSelAnchor = 0;
		state.inputCaret = text.size();
		state.inputAllSelected = true;
		state.draggingInputSel = false;
		state.dragSelectAllOnNoDrag = false;
	} else if (clicks == 2 && !text.empty()) {
		if (masked) {
			state.inputSelAnchor = 0;
			state.inputCaret = text.size();
			state.inputAllSelected = true;
		} else {
			const auto [wLo, wHi] = FindWordBounds(text, idx);
			state.inputSelAnchor = wLo;
			state.inputCaret = wHi;
			state.inputAllSelected = (wLo == 0 && wHi == text.size());
		}
		state.draggingInputSel = false;
		state.dragSelectAllOnNoDrag = false;
	} else if (shiftHeld && wasFocused) {
		state.inputSelAnchor = std::min(state.inputSelAnchor, text.size());
		state.inputCaret = idx;
		const size_t lo = std::min(state.inputSelAnchor, state.inputCaret);
		const size_t hi = std::max(state.inputSelAnchor, state.inputCaret);
		state.inputAllSelected = (!text.empty() && lo == 0 && hi == text.size());
		state.draggingInputSel = true;
		state.dragFocusField = targetField;
		state.dragStartX = mx;
		state.dragAnchorIndex = state.inputSelAnchor;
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

int ComputeLobbyHoverTargetId(
    int mx,
    int my,
    const LobbyLayout &layout,
    const LobbyState &state,
    const LobbyHitRegions &hit)
{
	// 1. Left Rail buttons & active poll options (always accessible on top of drawers)
	if (PointInRect(mx, my, layout.btnRailChannels))
		return 101;
	if (PointInRect(mx, my, layout.btnRailCreate))
		return 102;
	if (PointInRect(mx, my, layout.btnRailJoin))
		return 103;
	for (const PollOptionHit &pbtn : hit.pollOptionBtns) {
		if (PointInRect(mx, my, pbtn.rect)) {
			if (state.activePoll.hasVoted && state.activePoll.votedOption == pbtn.optionIndex)
				return 0;
			return 120 + static_cast<int>(pbtn.optionIndex);
		}
	}
	if (PointInRect(mx, my, layout.btnRailFeedback))
		return 104;
	if (PointInRect(mx, my, layout.btnRailSettings))
		return 105;
	if (PointInRect(mx, my, layout.btnRailQuit))
		return 106;
	if (PointInRect(mx, my, layout.btnWhisperRect)
	    && (state.activeDrawer == LobbyDrawerType::None || !PointInRect(mx, my, hit.drawerRect))) {
		return 107;
	}

	// 2. Active Drawer controls
	if (state.activeDrawer != LobbyDrawerType::None) {
		if (PointInRect(mx, my, hit.drawerRect)) {
			if (PointInRect(mx, my, hit.drawerCloseRect))
				return 200;
			if (state.activeDrawer == LobbyDrawerType::Channels) {
				if (PointInRect(mx, my, hit.chJoinBtnRect))
					return 210;
				for (size_t i = 0; i < hit.presetItems.size(); ++i) {
					if (PointInRect(mx, my, hit.presetItems[i].rect))
						return 220 + static_cast<int>(i);
				}
			} else if (state.activeDrawer == LobbyDrawerType::Create) {
				if (PointInRect(mx, my, hit.cgRandomBtnRect))
					return 240;
				for (size_t i = 0; i < 4; ++i) {
					if (PointInRect(mx, my, hit.cgDiffBtns[i]))
						return 241 + static_cast<int>(i);
				}
				for (size_t i = 0; i < 3; ++i) {
					if (PointInRect(mx, my, hit.cgPlayerBtns[i]))
						return 245 + static_cast<int>(i);
				}
				for (size_t i = 0; i < 2; ++i) {
					if (PointInRect(mx, my, hit.cgSpeedBtns[i]))
						return 250 + static_cast<int>(i);
				}
				if (PointInRect(mx, my, hit.cgLevelDiffToggleRect))
					return 252;
				if (PointInRect(mx, my, hit.cgCancelBtnRect))
					return 248;
				if (PointInRect(mx, my, hit.cgSubmitBtnRect))
					return 249;
			} else if (state.activeDrawer == LobbyDrawerType::Join) {
				if (PointInRect(mx, my, hit.joinRefreshBtnRect))
					return 260;
				if (PointInRect(mx, my, hit.joinSubmitBtnRect))
					return 261;
				for (size_t i = 0; i < hit.gameRows.size(); ++i) {
					if (PointInRect(mx, my, hit.gameRows[i].rect))
						return 270 + static_cast<int>(i);
				}
			} else if (state.activeDrawer == LobbyDrawerType::Feedback) {
				for (size_t i = 0; i < 4; ++i) {
					if (PointInRect(mx, my, hit.fbCatBtns[i]))
						return 320 + static_cast<int>(i);
				}
				if (PointInRect(mx, my, hit.fbCancelBtnRect))
					return 325;
				if (PointInRect(mx, my, hit.fbSubmitBtnRect))
					return 326;
			} else if (state.activeDrawer == LobbyDrawerType::Friends) {
				if (PointInRect(mx, my, hit.friendsAddBtnRect))
					return 340;
				for (size_t i = 0; i < hit.friendsRows.size(); ++i) {
					const FriendRowHit &fr = hit.friendsRows[i];
					if (fr.whisperBtnRect.w > 0 && PointInRect(mx, my, fr.whisperBtnRect))
						return 350 + static_cast<int>(i) * 3;
					if (fr.joinBtnRect.w > 0 && PointInRect(mx, my, fr.joinBtnRect))
						return 350 + static_cast<int>(i) * 3 + 1;
					if (fr.removeBtnRect.w > 0 && PointInRect(mx, my, fr.removeBtnRect))
						return 350 + static_cast<int>(i) * 3 + 2;
				}
			}
			return 0;
		}
		if (PointInRect(mx, my, layout.workspaceRect))
			return 0;
	}

	// 3. Channel Tab Bar
	if (PointInRect(mx, my, hit.addTabRect))
		return 400;
	for (size_t i = 0; i < hit.tabs.size(); ++i) {
		const TabHit &t = hit.tabs[i];
		if (t.hasClose && PointInRect(mx, my, t.closeRect))
			return 410 + static_cast<int>(i) * 2 + 1;
		if (PointInRect(mx, my, t.tabRect))
			return 410 + static_cast<int>(i) * 2;
	}

	// 4. Bottom Bar Send button
	if (PointInRect(mx, my, layout.btnSendRect))
		return 500;

	return 0;
}

void HandleMouseClick(
    int mx,
    int my,
    uint8_t clicks,
    LobbyFontCache &fonts,
    const LobbyLayout &layout,
    LobbyState &state,
    const LobbyHitRegions &hit,
    const LobbyCallbacks &callbacks,
    const LobbyTransitionRunner &runTransition)
{
	state.lastEscTick = 0;
	state.draggingInputSel = false;
	state.dragSelectAllOnNoDrag = false;
	state.chatSelDragging = false;
	state.pendingSenderClick.clear();
	const LobbyFocusField prevFocus = state.focus;
	state.inputAllSelected = false;
	state.kbFocus = LobbyKbFocus::None;
	state.gamepadNavActive = false;
	state.gamepadTextEdit = false;
	if (state.activeDrawer != LobbyDrawerType::None || !PointInRect(mx, my, layout.chatLogRect)) {
		ClearChatSelection(state);
	}

	// 1. Left Rail buttons (always accessible on top of drawers)
	if (PointInRect(mx, my, layout.btnRailChannels)) {
		PlayLobbySfx(IS_TITLSLCT);
		SetDrawer(state, LobbyDrawerType::Channels, callbacks);
		return;
	}
	if (PointInRect(mx, my, layout.btnRailCreate)) {
		PlayLobbySfx(IS_TITLSLCT);
		SetDrawer(state, LobbyDrawerType::Create, callbacks);
		return;
	}
	if (PointInRect(mx, my, layout.btnRailJoin)) {
		PlayLobbySfx(IS_TITLSLCT);
		SetDrawer(state, LobbyDrawerType::Join, callbacks);
		return;
	}
	for (const PollOptionHit &pbtn : hit.pollOptionBtns) {
		if (PointInRect(mx, my, pbtn.rect)) {
			const bool isSameChosen = state.activePoll.hasVoted && state.activePoll.votedOption == pbtn.optionIndex;
			if (!isSameChosen) {
				PlayLobbySfx(IS_TITLSLCT);
				VoteOnActivePoll(state, pbtn.optionIndex);
			}
			return;
		}
	}
	if (PointInRect(mx, my, layout.btnRailFeedback)) {
		PlayLobbySfx(IS_TITLSLCT);
		SetDrawer(state, LobbyDrawerType::Feedback, callbacks);
		return;
	}
	if (PointInRect(mx, my, layout.btnRailSettings)) {
		PlayLobbySfx(IS_TITLSLCT);
		state.openSettingsRequested = true;
		return;
	}
	if (PointInRect(mx, my, layout.btnRailQuit)) {
		PlayLobbySfx(IS_TITLSLCT);
		// Immediate return to Character Select (no confirmation popup)
		state.exitReason = LobbyExitReason::CharacterSelect;
		state.shouldExit = true;
		if (callbacks.OnQuitLobby)
			callbacks.OnQuitLobby();
		return;
	}
	// Bottom-right Friends toggle button (accessible even when a drawer is open, unless covered by drawer)
	if (PointInRect(mx, my, layout.btnWhisperRect)
	    && (state.activeDrawer == LobbyDrawerType::None || !PointInRect(mx, my, hit.drawerRect))) {
		PlayLobbySfx(IS_TITLSLCT);
		SetDrawer(state, LobbyDrawerType::Friends, callbacks);
		return;
	}

	// 2. Active Drawer intercepts all clicks inside workspace
	if (state.activeDrawer != LobbyDrawerType::None) {
		if (PointInRect(mx, my, hit.drawerRect)) {
			if (PointInRect(mx, my, hit.drawerCloseRect)) {
				PlayLobbySfx(IS_TITLSLCT);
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
					PlayLobbySfx(IS_TITLSLCT);
					SubmitCustomChannel(state, callbacks);
					return;
				}
				for (const PresetChannelHit &p : hit.presetItems) {
					if (PointInRect(mx, my, p.rect)) {
						PlayLobbySfx(IS_TITLSLCT);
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
					PlayLobbySfx(IS_TITLSLCT);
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
						PlayLobbySfx(IS_TITLSLCT);
						state.createDifficulty = kDiffs[i];
						PersistCreateGameSettings(state);
						return;
					}
				}
				static constexpr std::array<int, 3> kMaxPlayers = { 2, 3, 4 };
				for (size_t i = 0; i < 3; ++i) {
					if (PointInRect(mx, my, hit.cgPlayerBtns[i])) {
						PlayLobbySfx(IS_TITLSLCT);
						state.createMaxPlayers = kMaxPlayers[i];
						PersistCreateGameSettings(state);
						return;
					}
				}
				static constexpr std::array<uint8_t, 2> kSpeedVals = { realm::GameSpeedNormal, realm::GameSpeedFast };
				for (size_t i = 0; i < 2; ++i) {
					if (PointInRect(mx, my, hit.cgSpeedBtns[i])) {
						PlayLobbySfx(IS_TITLSLCT);
						state.createGameSpeed = kSpeedVals[i];
						PersistCreateGameSettings(state);
						return;
					}
				}
				if (PointInRect(mx, my, hit.cgLevelDiffToggleRect)) {
					PlayLobbySfx(IS_TITLSLCT);
					state.createLevelDiffEnabled = !state.createLevelDiffEnabled;
					state.createError.clear();
					if (state.createLevelDiffEnabled) {
						if (state.createLevelDiffText.empty())
							state.createLevelDiffText = "10";
						state.focus = LobbyFocusField::CreateLevelDiffInput;
						state.inputSelAnchor = 0;
						state.inputCaret = state.createLevelDiffText.size();
						state.inputAllSelected = !state.createLevelDiffText.empty();
						state.caretResetTick = SDL_GetTicks();
					} else if (state.focus == LobbyFocusField::CreateLevelDiffInput) {
						state.focus = LobbyFocusField::None;
					}
					return;
				}
				if (PointInRect(mx, my, hit.cgLevelDiffInputRect)) {
					if (!state.createLevelDiffEnabled) {
						state.createLevelDiffEnabled = true;
						if (state.createLevelDiffText.empty())
							state.createLevelDiffText = "10";
					}
					state.createError.clear();
					state.focus = prevFocus;
					BeginSingleLineInputMouseDown(fonts, state, LobbyFocusField::CreateLevelDiffInput,
					    hit.cgLevelDiffInputRect, state.createLevelDiffText, layout.fsUi, false, mx, clicks,
					    /*selectAllOnInitialFocus=*/true);
					return;
				}
				if (PointInRect(mx, my, hit.cgCancelBtnRect)) {
					PlayLobbySfx(IS_TITLSLCT);
					SetDrawer(state, LobbyDrawerType::None, callbacks);
					return;
				}
				if (PointInRect(mx, my, hit.cgSubmitBtnRect)) {
					PlayLobbySfx(IS_TITLSLCT);
					SubmitCreateGame(state, callbacks, runTransition);
					return;
				}
				return;
			}

			if (state.activeDrawer == LobbyDrawerType::Join) {
				if (PointInRect(mx, my, hit.joinFilterInputRect)) {
					BeginSingleLineInputMouseDown(fonts, state, LobbyFocusField::JoinFilterInput,
					    hit.joinFilterInputRect, state.joinFilterText, layout.fsUi, false, mx, clicks);
					state.kbFocus = LobbyKbFocus::JoinFilterInput;
					return;
				}
				if (PointInRect(mx, my, hit.joinRefreshBtnRect)) {
					PlayLobbySfx(IS_TITLSLCT);
					RefreshLobbyGames(state, callbacks);
					return;
				}
				if (PointInRect(mx, my, hit.joinPassInputRect)) {
					BeginSingleLineInputMouseDown(fonts, state, LobbyFocusField::JoinPassInput,
					    hit.joinPassInputRect, state.joinPassText, layout.fsUi, true, mx, clicks);
					state.kbFocus = LobbyKbFocus::JoinPassInput;
					return;
				}
				if (PointInRect(mx, my, hit.joinSubmitBtnRect)) {
					PlayLobbySfx(IS_TITLSLCT);
					SubmitJoinGame(state, callbacks, runTransition);
					return;
				}
				for (const GameRowHit &gr : hit.gameRows) {
					if (PointInRect(mx, my, gr.rect)) {
						PlayLobbySfx(IS_TITLSLCT);
						state.selectedGameId = gr.gameId;
						state.joinError.clear();
						state.focus = LobbyFocusField::None;
						state.kbFocus = LobbyKbFocus::JoinGameList;
						if (clicks >= 2) {
							SubmitJoinGame(state, callbacks, runTransition);
						}
						return;
					}
				}
				return;
			}

			if (state.activeDrawer == LobbyDrawerType::Feedback) {
				static constexpr std::array<const char *, 4> kCats = { "Bug", "Suggestion", "Balance", "Other" };
				for (size_t i = 0; i < 4; ++i) {
					if (PointInRect(mx, my, hit.fbCatBtns[i])) {
						PlayLobbySfx(IS_TITLSLCT);
						state.feedbackCategory = kCats[i];
						return;
					}
				}
				if (PointInRect(mx, my, hit.fbInputRect)) {
					const bool wasFocused = (prevFocus == LobbyFocusField::FeedbackInput);
					const bool shiftHeld = (SDL_GetModState() & KMOD_SHIFT) != 0;
					state.focus = LobbyFocusField::FeedbackInput;
					const size_t idx = HitTestMultilineInputIndex(fonts, hit.fbInputInnerRect, hit.fbLineHeight,
					    state.feedbackText, layout.fsUi, mx, my);
					if (clicks >= 3 && !state.feedbackText.empty()) {
						state.inputSelAnchor = 0;
						state.inputCaret = state.feedbackText.size();
						state.inputAllSelected = true;
						state.draggingInputSel = false;
					} else if (clicks == 2 && !state.feedbackText.empty()) {
						const auto [wLo, wHi] = FindWordBounds(state.feedbackText, idx);
						state.inputSelAnchor = wLo;
						state.inputCaret = wHi;
						state.inputAllSelected = (wLo == 0 && wHi == state.feedbackText.size());
						state.draggingInputSel = false;
					} else if (shiftHeld && wasFocused) {
						state.inputSelAnchor = std::min(state.inputSelAnchor, state.feedbackText.size());
						state.inputCaret = idx;
						const size_t lo = std::min(state.inputSelAnchor, state.inputCaret);
						const size_t hi = std::max(state.inputSelAnchor, state.inputCaret);
						state.inputAllSelected = (!state.feedbackText.empty() && lo == 0 && hi == state.feedbackText.size());
						state.draggingInputSel = true;
						state.dragFocusField = LobbyFocusField::FeedbackInput;
						state.dragStartX = mx;
						state.dragStartY = my;
						state.dragAnchorIndex = state.inputSelAnchor;
					} else {
						state.inputCaret = idx;
						state.inputSelAnchor = idx;
						state.inputAllSelected = false;
						state.draggingInputSel = true;
						state.dragFocusField = LobbyFocusField::FeedbackInput;
						state.dragStartX = mx;
						state.dragStartY = my;
						state.dragAnchorIndex = idx;
					}
					state.caretResetTick = SDL_GetTicks();
					return;
				}
				if (PointInRect(mx, my, hit.fbCancelBtnRect)) {
					PlayLobbySfx(IS_TITLSLCT);
					SetDrawer(state, LobbyDrawerType::None, callbacks);
					return;
				}
				if (PointInRect(mx, my, hit.fbSubmitBtnRect)) {
					PlayLobbySfx(IS_TITLSLCT);
					SubmitFeedback(state, callbacks);
					return;
				}
				return;
			}

			if (state.activeDrawer == LobbyDrawerType::Friends) {
				if (PointInRect(mx, my, hit.friendsAddInputRect)) {
					BeginSingleLineInputMouseDown(fonts, state, LobbyFocusField::FriendsAddInput,
					    hit.friendsAddInputRect, state.friendsAddInputText, layout.fsUi, false, mx, clicks);
					return;
				}
				if (PointInRect(mx, my, hit.friendsAddBtnRect)) {
					PlayLobbySfx(IS_TITLSLCT);
					SubmitAddFriend(state);
					return;
				}
				for (const FriendRowHit &fr : hit.friendsRows) {
					if (fr.whisperBtnRect.w > 0 && PointInRect(mx, my, fr.whisperBtnRect)) {
						PlayLobbySfx(IS_TITLSLCT);
						SetDrawer(state, LobbyDrawerType::None, callbacks);
						PrefillWhisper(state, fr.displayName);
						return;
					}
					if (fr.joinBtnRect.w > 0 && PointInRect(mx, my, fr.joinBtnRect)) {
						PlayLobbySfx(IS_TITLSLCT);
						JoinFriendGameDirectly(state, callbacks, fr.currentGameName, runTransition);
						return;
					}
					if (fr.removeBtnRect.w > 0 && PointInRect(mx, my, fr.removeBtnRect)) {
						PlayLobbySfx(IS_TITLSLCT);
						RemoveFriend(state, fr.displayName);
						return;
					}
				}
				return;
			}
			return;
		}

		// Click on backdrop outside drawer dismisses it
		if (PointInRect(mx, my, layout.workspaceRect)) {
			PlayLobbySfx(IS_TITLSLCT);
			SetDrawer(state, LobbyDrawerType::None, callbacks);
			return;
		}
	}

	// 3. Channel Tab Bar
	if (PointInRect(mx, my, hit.addTabRect)) {
		PlayLobbySfx(IS_TITLSLCT);
		SetDrawer(state, LobbyDrawerType::Channels, callbacks);
		return;
	}
	for (const TabHit &t : hit.tabs) {
		if (t.hasClose && PointInRect(mx, my, t.closeRect)) {
			PlayLobbySfx(IS_TITLSLCT);
			CloseChannelTab(state, t.channel);
			return;
		}
		if (PointInRect(mx, my, t.tabRect)) {
			PlayLobbySfx(IS_TITLSLCT);
			SwitchChannel(state, t.channel);
			return;
		}
	}

	// 4. Chat Panel text selection + clickable sender tags (whisper on click without drag)
	if (PointInRect(mx, my, layout.chatLogRect)) {
		std::string clickedSender;
		for (const SenderHit &sh : hit.chatSenders) {
			if (PointInRect(mx, my, sh.rect)) {
				clickedSender = sh.sender;
				break;
			}
		}

		// Collapse any active text-input selection so Ctrl+C unambiguously copies selected chat text
		state.inputAllSelected = false;
		state.inputSelAnchor = state.inputCaret;

		size_t msgIdx = 0;
		size_t charIdx = 0;
		if (HitTestChatLogPos(fonts, hit, mx, my, msgIdx, charIdx)) {
			const bool shiftHeld = (SDL_GetModState() & KMOD_SHIFT) != 0;
			if (clicks >= 3 && msgIdx < hit.chatSelectableMsgs.size()) {
				const size_t fullLen = hit.chatSelectableMsgs[msgIdx].fullText.size();
				state.chatSelActive = (fullLen > 0);
				state.chatSelDragging = false;
				state.chatSelDragged = false;
				state.chatSelChannel = state.activeChannel;
				state.chatSelAnchorMsg = msgIdx;
				state.chatSelAnchorChar = 0;
				state.chatSelFocusMsg = msgIdx;
				state.chatSelFocusChar = fullLen;
				state.pendingSenderClick.clear();
			} else if (clicks == 2 && clickedSender.empty() && msgIdx < hit.chatSelectableMsgs.size()) {
				const auto [wLo, wHi] = FindWordBounds(hit.chatSelectableMsgs[msgIdx].fullText, charIdx);
				state.chatSelActive = (wLo < wHi);
				state.chatSelDragging = false;
				state.chatSelDragged = false;
				state.chatSelChannel = state.activeChannel;
				state.chatSelAnchorMsg = msgIdx;
				state.chatSelAnchorChar = wLo;
				state.chatSelFocusMsg = msgIdx;
				state.chatSelFocusChar = wHi;
				state.pendingSenderClick.clear();
			} else if (shiftHeld && state.chatSelActive && state.chatSelChannel == state.activeChannel) {
				state.chatSelFocusMsg = msgIdx;
				state.chatSelFocusChar = charIdx;
				state.chatSelDragging = true;
				state.chatSelDragged = true;
				state.pendingSenderClick.clear();
			} else {
				state.chatSelActive = false;
				state.chatSelDragging = true;
				state.chatSelDragged = false;
				state.chatSelChannel = state.activeChannel;
				state.chatSelAnchorMsg = msgIdx;
				state.chatSelAnchorChar = charIdx;
				state.chatSelFocusMsg = msgIdx;
				state.chatSelFocusChar = charIdx;
				state.chatSelDragStartX = mx;
				state.chatSelDragStartY = my;
				state.pendingSenderClick = clickedSender;
			}
		} else if (!clickedSender.empty()) {
			PlayLobbySfx(IS_TITLSLCT);
			PrefillWhisper(state, clickedSender);
			ClearChatSelection(state);
		} else {
			ClearChatSelection(state);
		}
		return;
	}

	// 5. Roster Panel selection + double-click whisper prefill
	if (PointInRect(mx, my, layout.rosterListRect)) {
		for (const RosterRowHit &rr : hit.rosterRows) {
			if (PointInRect(mx, my, rr.rect)) {
				PlayLobbySfx(IS_TITLSLCT);
				const uint32_t now = SDL_GetTicks();
				const bool isDoubleClick = (rr.playerName == state.lastRosterClickName)
				    && (clicks >= 2 || (now - state.lastRosterClickTick) <= 400);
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
		    layout.chatInputRect, state.chatInputText, layout.fsChat, false, mx, clicks, false, GetChatInputPrefix(state));
		return;
	}
	if (PointInRect(mx, my, layout.btnSendRect)) {
		PlayLobbySfx(IS_TITLSLCT);
		SubmitChatInput(state, callbacks);
		return;
	}
	if (PointInRect(mx, my, layout.btnWhisperRect)) {
		PlayLobbySfx(IS_TITLSLCT);
		SetDrawer(state, LobbyDrawerType::Friends, callbacks);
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
	if (state.activeDrawer == LobbyDrawerType::Friends && PointInRect(mx, my, hit.friendsListBoxRect)) {
		const int maxS = std::max(0, hit.friendsContentHeight - hit.friendsViewHeight);
		state.friendsScrollOffset = ClampInt(state.friendsScrollOffset + delta, 0, maxS);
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

void ApplyLobbyKbFocus(LobbyState &state, LobbyKbFocus target)
{
	state.kbFocus = target;
	state.draggingInputSel = false;
	state.inputAllSelected = false;
	state.gamepadTextEdit = false;

	auto focusText = [&](LobbyFocusField field, const std::string &buf, bool selectAll = false) {
		state.focus = field;
		if (selectAll && !buf.empty()) {
			state.inputSelAnchor = 0;
			state.inputCaret = buf.size();
			state.inputAllSelected = true;
		} else {
			state.inputCaret = buf.size();
			state.inputSelAnchor = state.inputCaret;
			state.inputAllSelected = false;
		}
		state.caretResetTick = SDL_GetTicks();
		SDL_StartTextInput();
	};

	switch (target) {
	case LobbyKbFocus::ChatInput:
		focusText(LobbyFocusField::ChatInput, state.chatInputText);
		break;
	case LobbyKbFocus::ChCustomInput:
		focusText(LobbyFocusField::ChannelsCustomInput, state.customChannelInputText);
		break;
	case LobbyKbFocus::CgNameInput:
		focusText(LobbyFocusField::CreateNameInput, state.createNameText, /*selectAll=*/true);
		break;
	case LobbyKbFocus::CgPassInput:
		focusText(LobbyFocusField::CreatePassInput, state.createPassText);
		break;
	case LobbyKbFocus::CgLevelDiffInput:
		focusText(LobbyFocusField::CreateLevelDiffInput, state.createLevelDiffText, /*selectAll=*/true);
		break;
	case LobbyKbFocus::JoinFilterInput:
		focusText(LobbyFocusField::JoinFilterInput, state.joinFilterText);
		break;
	case LobbyKbFocus::JoinPassInput:
		focusText(LobbyFocusField::JoinPassInput, state.joinPassText);
		break;
	case LobbyKbFocus::FbTextInput:
		focusText(LobbyFocusField::FeedbackInput, state.feedbackText);
		break;
	case LobbyKbFocus::FriendsAddInput:
		focusText(LobbyFocusField::FriendsAddInput, state.friendsAddInputText);
		break;
	default:
		state.focus = LobbyFocusField::None;
		break;
	}
}

std::vector<LobbyKbFocus> GetLobbyTabOrder(const LobbyState &state)
{
	switch (state.activeDrawer) {
	case LobbyDrawerType::Channels:
		return {
			LobbyKbFocus::ChCustomInput,
			LobbyKbFocus::ChJoinBtn,
			LobbyKbFocus::ChPresetList,
			LobbyKbFocus::DrawerCloseBtn,
		};
	case LobbyDrawerType::Create: {
		std::vector<LobbyKbFocus> order = {
			LobbyKbFocus::CgNameInput,
			LobbyKbFocus::CgRandomBtn,
			LobbyKbFocus::CgPassInput,
			LobbyKbFocus::CgDiff0,
			LobbyKbFocus::CgDiff1,
			LobbyKbFocus::CgDiff2,
			LobbyKbFocus::CgDiff3,
			LobbyKbFocus::CgMaxPlr0,
			LobbyKbFocus::CgMaxPlr1,
			LobbyKbFocus::CgMaxPlr2,
			LobbyKbFocus::CgSpeed0,
			LobbyKbFocus::CgSpeed1,
			LobbyKbFocus::CgLevelDiffToggle,
		};
		if (state.createLevelDiffEnabled) {
			order.push_back(LobbyKbFocus::CgLevelDiffInput);
		}
		order.push_back(LobbyKbFocus::CgCancelBtn);
		order.push_back(LobbyKbFocus::CgSubmitBtn);
		order.push_back(LobbyKbFocus::DrawerCloseBtn);
		return order;
	}
	case LobbyDrawerType::Join:
		return {
			LobbyKbFocus::JoinFilterInput,
			LobbyKbFocus::JoinRefreshBtn,
			LobbyKbFocus::JoinGameList,
			LobbyKbFocus::JoinPassInput,
			LobbyKbFocus::JoinSubmitBtn,
			LobbyKbFocus::DrawerCloseBtn,
		};
	case LobbyDrawerType::Feedback:
		return {
			LobbyKbFocus::FbCat0,
			LobbyKbFocus::FbCat1,
			LobbyKbFocus::FbCat2,
			LobbyKbFocus::FbCat3,
			LobbyKbFocus::FbTextInput,
			LobbyKbFocus::FbCancelBtn,
			LobbyKbFocus::FbSubmitBtn,
			LobbyKbFocus::DrawerCloseBtn,
		};
	case LobbyDrawerType::Friends:
		return {
			LobbyKbFocus::FriendsAddInput,
			LobbyKbFocus::FriendsAddBtn,
			LobbyKbFocus::FriendsList,
			LobbyKbFocus::DrawerCloseBtn,
		};
	case LobbyDrawerType::None:
	default: {
		std::vector<LobbyKbFocus> order = {
			LobbyKbFocus::ChatInput,
			LobbyKbFocus::BtnSend,
			LobbyKbFocus::BtnFriends,
		};
		const auto chIt = state.channels.find(state.activeChannel);
		if (chIt != state.channels.end() && !chIt->second.players.empty()) {
			order.push_back(LobbyKbFocus::RosterList);
		}
		order.push_back(LobbyKbFocus::RailChannels);
		order.push_back(LobbyKbFocus::RailCreate);
		order.push_back(LobbyKbFocus::RailJoin);
		if (state.activePoll.active && state.activePoll.optionCount >= 2) {
			order.push_back(LobbyKbFocus::RailPoll);
		}
		order.push_back(LobbyKbFocus::RailFeedback);
		order.push_back(LobbyKbFocus::RailSettings);
		order.push_back(LobbyKbFocus::RailQuit);
		return order;
	}
	}
}

LobbyKbFocus InferCurrentKbFocus(const LobbyState &state)
{
	if (state.kbFocus != LobbyKbFocus::None)
		return state.kbFocus;
	switch (state.focus) {
	case LobbyFocusField::ChatInput:
		return LobbyKbFocus::ChatInput;
	case LobbyFocusField::ChannelsCustomInput:
		return LobbyKbFocus::ChCustomInput;
	case LobbyFocusField::CreateNameInput:
		return LobbyKbFocus::CgNameInput;
	case LobbyFocusField::CreatePassInput:
		return LobbyKbFocus::CgPassInput;
	case LobbyFocusField::CreateLevelDiffInput:
		return LobbyKbFocus::CgLevelDiffInput;
	case LobbyFocusField::JoinFilterInput:
		return LobbyKbFocus::JoinFilterInput;
	case LobbyFocusField::JoinPassInput:
		return LobbyKbFocus::JoinPassInput;
	case LobbyFocusField::FeedbackInput:
		return LobbyKbFocus::FbTextInput;
	case LobbyFocusField::FriendsAddInput:
		return LobbyKbFocus::FriendsAddInput;
	case LobbyFocusField::None:
	default:
		return LobbyKbFocus::None;
	}
}

void CycleLobbyKbFocus(LobbyState &state, bool reverse)
{
	const std::vector<LobbyKbFocus> order = GetLobbyTabOrder(state);
	if (order.empty())
		return;

	const LobbyKbFocus cur = InferCurrentKbFocus(state);
	auto it = std::find(order.begin(), order.end(), cur);
	size_t nextIdx = 0;
	if (it == order.end()) {
		nextIdx = reverse ? (order.size() - 1) : 0;
	} else {
		const size_t curIdx = static_cast<size_t>(it - order.begin());
		nextIdx = reverse ? ((curIdx + order.size() - 1) % order.size()) : ((curIdx + 1) % order.size());
	}

	ApplyLobbyKbFocus(state, order[nextIdx]);
	if (order[nextIdx] == LobbyKbFocus::ChPresetList && !state.presetChannels.empty()) {
		state.kbPresetIdx = ClampInt(state.kbPresetIdx, 0, static_cast<int>(state.presetChannels.size()) - 1);
	} else if (order[nextIdx] == LobbyKbFocus::FriendsList && !state.friends.empty()) {
		state.kbFriendIdx = ClampInt(state.kbFriendIdx, 0, static_cast<int>(state.friends.size()) - 1);
	} else if (order[nextIdx] == LobbyKbFocus::RosterList) {
		const auto chIt = state.channels.find(state.activeChannel);
		if (chIt != state.channels.end() && !chIt->second.players.empty()) {
			state.kbRosterIdx = ClampInt(state.kbRosterIdx, 0, static_cast<int>(chIt->second.players.size()) - 1);
			state.selectedPlayer = chIt->second.players[static_cast<size_t>(state.kbRosterIdx)].name;
		}
	} else if (order[nextIdx] == LobbyKbFocus::RailPoll && state.activePoll.optionCount > 0) {
		state.kbPollIdx = ClampInt(state.kbPollIdx, 0, static_cast<int>(state.activePoll.optionCount) - 1);
	}
	PlayLobbySfx(IS_TITLEMOV);
}

void ActivateFocusedLobbyControl(
    LobbyState &state,
    const LobbyCallbacks &callbacks,
    const LobbyTransitionRunner &runTransition)
{
	static constexpr std::array<const char *, 4> kDiffs = { "Normal", "Nightmare", "Hell", "Torment" };
	static constexpr std::array<int, 3> kMaxPlayers = { 2, 3, 4 };
	static constexpr std::array<const char *, 4> kCats = { "Bug", "Suggestion", "Balance", "Other" };

	switch (state.kbFocus) {
	case LobbyKbFocus::BtnSend:
		PlayLobbySfx(IS_TITLSLCT);
		SubmitChatInput(state, callbacks);
		break;
	case LobbyKbFocus::BtnFriends:
		PlayLobbySfx(IS_TITLSLCT);
		SetDrawer(state, LobbyDrawerType::Friends, callbacks);
		break;
	case LobbyKbFocus::RailChannels:
		PlayLobbySfx(IS_TITLSLCT);
		SetDrawer(state, LobbyDrawerType::Channels, callbacks);
		break;
	case LobbyKbFocus::RailCreate:
		PlayLobbySfx(IS_TITLSLCT);
		SetDrawer(state, LobbyDrawerType::Create, callbacks);
		break;
	case LobbyKbFocus::RailJoin:
		PlayLobbySfx(IS_TITLSLCT);
		SetDrawer(state, LobbyDrawerType::Join, callbacks);
		break;
	case LobbyKbFocus::RailPoll:
		if (state.activePoll.active && state.activePoll.optionCount >= 2) {
			const int idx = ClampInt(state.kbPollIdx, 0, static_cast<int>(state.activePoll.optionCount) - 1);
			const bool isSameChosen = state.activePoll.hasVoted && state.activePoll.votedOption == static_cast<uint8_t>(idx);
			if (!isSameChosen) {
				PlayLobbySfx(IS_TITLSLCT);
				VoteOnActivePoll(state, static_cast<uint8_t>(idx));
			}
		}
		break;
	case LobbyKbFocus::RailFeedback:
		PlayLobbySfx(IS_TITLSLCT);
		SetDrawer(state, LobbyDrawerType::Feedback, callbacks);
		break;
	case LobbyKbFocus::RailSettings:
		PlayLobbySfx(IS_TITLSLCT);
		state.openSettingsRequested = true;
		break;
	case LobbyKbFocus::RailQuit:
		PlayLobbySfx(IS_TITLSLCT);
		state.exitReason = LobbyExitReason::CharacterSelect;
		state.shouldExit = true;
		if (callbacks.OnQuitLobby)
			callbacks.OnQuitLobby();
		break;
	case LobbyKbFocus::RosterList: {
		const auto chIt = state.channels.find(state.activeChannel);
		if (chIt != state.channels.end() && !chIt->second.players.empty()) {
			const int idx = ClampInt(state.kbRosterIdx, 0, static_cast<int>(chIt->second.players.size()) - 1);
			const LobbyPlayer &p = chIt->second.players[static_cast<size_t>(idx)];
			state.selectedPlayer = p.name;
			if (!p.isSelf && !p.name.empty()) {
				PlayLobbySfx(IS_TITLSLCT);
				PrefillWhisper(state, p.name);
				state.kbFocus = LobbyKbFocus::ChatInput;
			}
		}
		break;
	}
	case LobbyKbFocus::ChJoinBtn:
		PlayLobbySfx(IS_TITLSLCT);
		SubmitCustomChannel(state, callbacks);
		break;
	case LobbyKbFocus::ChPresetList:
		if (!state.presetChannels.empty()) {
			const int idx = ClampInt(state.kbPresetIdx, 0, static_cast<int>(state.presetChannels.size()) - 1);
			PlayLobbySfx(IS_TITLSLCT);
			JoinOrCreateChannel(state, state.presetChannels[static_cast<size_t>(idx)].id);
			SetDrawer(state, LobbyDrawerType::None, callbacks);
		}
		break;
	case LobbyKbFocus::CgRandomBtn:
		PlayLobbySfx(IS_TITLSLCT);
		state.createNameText = GenerateRandomLobbyGameName(state.games);
		state.createError.clear();
		break;
	case LobbyKbFocus::CgDiff0:
	case LobbyKbFocus::CgDiff1:
	case LobbyKbFocus::CgDiff2:
	case LobbyKbFocus::CgDiff3: {
		const size_t idx = static_cast<size_t>(static_cast<uint8_t>(state.kbFocus) - static_cast<uint8_t>(LobbyKbFocus::CgDiff0));
		PlayLobbySfx(IS_TITLSLCT);
		state.createDifficulty = kDiffs[idx];
		PersistCreateGameSettings(state);
		break;
	}
	case LobbyKbFocus::CgMaxPlr0:
	case LobbyKbFocus::CgMaxPlr1:
	case LobbyKbFocus::CgMaxPlr2: {
		const size_t idx = static_cast<size_t>(static_cast<uint8_t>(state.kbFocus) - static_cast<uint8_t>(LobbyKbFocus::CgMaxPlr0));
		PlayLobbySfx(IS_TITLSLCT);
		state.createMaxPlayers = kMaxPlayers[idx];
		PersistCreateGameSettings(state);
		break;
	}
	case LobbyKbFocus::CgSpeed0:
	case LobbyKbFocus::CgSpeed1: {
		PlayLobbySfx(IS_TITLSLCT);
		state.createGameSpeed = (state.kbFocus == LobbyKbFocus::CgSpeed1) ? realm::GameSpeedFast : realm::GameSpeedNormal;
		PersistCreateGameSettings(state);
		break;
	}
	case LobbyKbFocus::CgLevelDiffToggle: {
		PlayLobbySfx(IS_TITLSLCT);
		state.createLevelDiffEnabled = !state.createLevelDiffEnabled;
		state.createError.clear();
		if (state.createLevelDiffEnabled && state.createLevelDiffText.empty()) {
			state.createLevelDiffText = "10";
		}
		break;
	}
	case LobbyKbFocus::CgCancelBtn:
	case LobbyKbFocus::FbCancelBtn:
	case LobbyKbFocus::DrawerCloseBtn:
		PlayLobbySfx(IS_TITLSLCT);
		SetDrawer(state, LobbyDrawerType::None, callbacks);
		break;
	case LobbyKbFocus::CgSubmitBtn:
		PlayLobbySfx(IS_TITLSLCT);
		SubmitCreateGame(state, callbacks, runTransition);
		break;
	case LobbyKbFocus::JoinRefreshBtn:
		PlayLobbySfx(IS_TITLSLCT);
		RefreshLobbyGames(state, callbacks);
		break;
	case LobbyKbFocus::JoinGameList:
	case LobbyKbFocus::JoinSubmitBtn:
		PlayLobbySfx(IS_TITLSLCT);
		SubmitJoinGame(state, callbacks, runTransition);
		break;
	case LobbyKbFocus::FbCat0:
	case LobbyKbFocus::FbCat1:
	case LobbyKbFocus::FbCat2:
	case LobbyKbFocus::FbCat3: {
		const size_t idx = static_cast<size_t>(static_cast<uint8_t>(state.kbFocus) - static_cast<uint8_t>(LobbyKbFocus::FbCat0));
		PlayLobbySfx(IS_TITLSLCT);
		state.feedbackCategory = kCats[idx];
		break;
	}
	case LobbyKbFocus::FbSubmitBtn:
		PlayLobbySfx(IS_TITLSLCT);
		SubmitFeedback(state, callbacks);
		break;
	case LobbyKbFocus::FriendsAddBtn:
		PlayLobbySfx(IS_TITLSLCT);
		SubmitAddFriend(state);
		break;
	case LobbyKbFocus::FriendsList:
		if (!state.friends.empty()) {
			const int idx = ClampInt(state.kbFriendIdx, 0, static_cast<int>(state.friends.size()) - 1);
			const LobbyFriendEntry &f = state.friends[static_cast<size_t>(idx)];
			const bool isPrivate = ((f.flags & realm::FRIEND_FLAG_PRIVATE_GAME) != 0);
			if (f.status == realm::FRIEND_STATUS_IN_GAME && !isPrivate && !f.currentGameName.empty()) {
				PlayLobbySfx(IS_TITLSLCT);
				JoinFriendGameDirectly(state, callbacks, f.currentGameName, runTransition);
			} else if (f.status != realm::FRIEND_STATUS_OFFLINE) {
				PlayLobbySfx(IS_TITLSLCT);
				SetDrawer(state, LobbyDrawerType::None, callbacks);
				PrefillWhisper(state, f.displayName);
				state.kbFocus = LobbyKbFocus::ChatInput;
			}
		}
		break;
	default:
		break;
	}
}

LobbyListViewportMetrics BuildLobbyListViewportMetrics(const LobbyHitRegions &hit) noexcept
{
	LobbyListViewportMetrics m;
	if (hit.joinRowHeight > 0)
		m.joinRowHeight = hit.joinRowHeight;
	if (hit.joinViewHeight > 0)
		m.joinViewHeight = hit.joinViewHeight;
	m.joinContentHeight = hit.joinContentHeight;
	if (hit.presetRowStride > 0)
		m.presetRowStride = hit.presetRowStride;
	if (hit.presetViewHeight > 0)
		m.presetViewHeight = hit.presetViewHeight;
	m.presetContentHeight = hit.presetContentHeight;
	if (hit.friendsRowStride > 0)
		m.friendsRowStride = hit.friendsRowStride;
	if (hit.friendsViewHeight > 0)
		m.friendsViewHeight = hit.friendsViewHeight;
	m.friendsContentHeight = hit.friendsContentHeight;
	if (hit.rosterRowStride > 0)
		m.rosterRowStride = hit.rosterRowStride;
	if (hit.rosterViewHeight > 0)
		m.rosterViewHeight = hit.rosterViewHeight;
	m.rosterContentHeight = hit.rosterContentHeight;
	return m;
}

bool IsLeftRailKbFocus(LobbyKbFocus focus) noexcept
{
	switch (focus) {
	case LobbyKbFocus::RailChannels:
	case LobbyKbFocus::RailCreate:
	case LobbyKbFocus::RailJoin:
	case LobbyKbFocus::RailPoll:
	case LobbyKbFocus::RailFeedback:
	case LobbyKbFocus::RailSettings:
	case LobbyKbFocus::RailQuit:
		return true;
	default:
		return false;
	}
}

LobbyGamepadDispatchResult HandleLobbyGamepadActionInternal(
    LobbyGamepadAction action,
    LobbyState &state,
    const LobbyCallbacks &callbacks,
    const LobbyListViewportMetrics &metrics,
    const LobbyTransitionRunner &runTransition)
{
	LobbyGamepadDispatchResult res;
	if (action == LobbyGamepadAction::None)
		return res;

	state.gamepadNavActive = true;
	state.lastEscTick = 0;
	state.draggingInputSel = false;

	auto enterTextEdit = [&](LobbyKbFocus kbTarget) {
		const LobbyFocusField field = TextFieldForLobbyKbFocus(kbTarget);
		if (field == LobbyFocusField::None)
			return;
		state.kbFocus = kbTarget;
		state.focus = field;
		state.gamepadTextEdit = true;
		state.inputAllSelected = false;
		if (std::string *buf = GetActiveInputBuffer(state, nullptr)) {
			state.inputCaret = buf->size();
			state.inputSelAnchor = state.inputCaret;
		} else {
			state.inputCaret = 0;
			state.inputSelAnchor = 0;
		}
		state.caretResetTick = SDL_GetTicks();
		res.startTextInput = true;
	};

	auto exitTextEdit = [&]() {
		if (state.gamepadTextEdit || state.focus != LobbyFocusField::None) {
			state.gamepadTextEdit = false;
			state.focus = LobbyFocusField::None;
			state.inputAllSelected = false;
			res.stopTextInput = true;
		}
	};

	auto syncListScrollForFocus = [&](LobbyKbFocus f, bool enteringFromBelow) {
		if (f == LobbyKbFocus::JoinGameList) {
			const auto filtered = GetFilteredJoinGames(state);
			if (!filtered.empty()) {
				const int n = static_cast<int>(filtered.size());
				int idx = -1;
				for (int i = 0; i < n; ++i) {
					if (filtered[static_cast<size_t>(i)]->id == state.selectedGameId) {
						idx = i;
						break;
					}
				}
				if (idx < 0) {
					idx = enteringFromBelow ? (n - 1) : 0;
					state.selectedGameId = filtered[static_cast<size_t>(idx)]->id;
				}
				const int contentH = (metrics.joinContentHeight > 0)
				    ? metrics.joinContentHeight
				    : (n * std::max(1, metrics.joinRowHeight));
				state.joinTableScrollOffset = EnsureLobbyListRowVisible(
				    idx, metrics.joinRowHeight, metrics.joinViewHeight, contentH, state.joinTableScrollOffset);
			}
		} else if (f == LobbyKbFocus::ChPresetList && !state.presetChannels.empty()) {
			const int n = static_cast<int>(state.presetChannels.size());
			state.kbPresetIdx = enteringFromBelow ? (n - 1) : ClampInt(state.kbPresetIdx, 0, n - 1);
			const int contentH = (metrics.presetContentHeight > 0)
			    ? metrics.presetContentHeight
			    : (n * std::max(1, metrics.presetRowStride));
			state.presetListScrollOffset = EnsureLobbyListRowVisible(
			    state.kbPresetIdx, metrics.presetRowStride, metrics.presetViewHeight, contentH, state.presetListScrollOffset);
		} else if (f == LobbyKbFocus::FriendsList && !state.friends.empty()) {
			const int n = static_cast<int>(state.friends.size());
			state.kbFriendIdx = enteringFromBelow ? (n - 1) : ClampInt(state.kbFriendIdx, 0, n - 1);
			const int contentH = (metrics.friendsContentHeight > 0)
			    ? metrics.friendsContentHeight
			    : (n * std::max(1, metrics.friendsRowStride));
			state.friendsScrollOffset = EnsureLobbyListRowVisible(
			    state.kbFriendIdx, metrics.friendsRowStride, metrics.friendsViewHeight, contentH, state.friendsScrollOffset);
		} else if (f == LobbyKbFocus::RosterList) {
			const auto chIt = state.channels.find(state.activeChannel);
			if (chIt != state.channels.end() && !chIt->second.players.empty()) {
				const int n = static_cast<int>(chIt->second.players.size());
				state.kbRosterIdx = enteringFromBelow ? (n - 1) : ClampInt(state.kbRosterIdx, 0, n - 1);
				state.selectedPlayer = chIt->second.players[static_cast<size_t>(state.kbRosterIdx)].name;
				const int contentH = (metrics.rosterContentHeight > 0)
				    ? metrics.rosterContentHeight
				    : (n * std::max(1, metrics.rosterRowStride));
				state.rosterScrollOffset = EnsureLobbyListRowVisible(
				    state.kbRosterIdx, metrics.rosterRowStride, metrics.rosterViewHeight, contentH, state.rosterScrollOffset);
			}
		} else if (f == LobbyKbFocus::RailPoll && state.activePoll.active && state.activePoll.optionCount > 0) {
			const int n = static_cast<int>(state.activePoll.optionCount);
			state.kbPollIdx = enteringFromBelow ? (n - 1) : ClampInt(state.kbPollIdx, 0, n - 1);
		}
	};

	// 1. Text-edit mode handling: B exits cleanly without closing modal or trapping focus;
	//    Left/Right moves caret; Up/Down exits text-edit and moves focus; Start exits & confirms.
	if (state.gamepadTextEdit) {
		if (action == LobbyGamepadAction::CancelB || action == LobbyGamepadAction::BackShortcut) {
			exitTextEdit();
			PlayLobbySfx(IS_TITLEMOV);
			res.handled = true;
			return res;
		}
		if (action == LobbyGamepadAction::ConfirmA) {
			// Re-affirm text input (allows re-opening Steam Deck OSK without trapping focus)
			res.startTextInput = true;
			res.handled = true;
			return res;
		}
		if (action == LobbyGamepadAction::NavLeft || action == LobbyGamepadAction::NavRight) {
			if (std::string *buf = GetActiveInputBuffer(state, nullptr)) {
				const size_t len = buf->size();
				const size_t cur = std::min(state.inputCaret, len);
				const size_t next = (action == LobbyGamepadAction::NavLeft)
				    ? ((cur > 0) ? (cur - 1) : 0)
				    : ((cur < len) ? (cur + 1) : len);
				SetInputCaret(state, next, false);
			}
			res.handled = true;
			return res;
		}
		// Any other navigation/shortcut exits text-edit mode cleanly so focus is never trapped.
		exitTextEdit();
	}

	// Ensure kbFocus belongs to the active screen/drawer order
	const std::vector<LobbyKbFocus> order = GetLobbyTabOrder(state);
	if (!order.empty() && std::find(order.begin(), order.end(), state.kbFocus) == order.end()) {
		if (state.activeDrawer == LobbyDrawerType::None) {
			state.kbFocus = LobbyKbFocus::RailJoin;
		} else if (state.activeDrawer == LobbyDrawerType::Join && !GetFilteredJoinGames(state).empty()) {
			state.kbFocus = LobbyKbFocus::JoinGameList;
		} else {
			state.kbFocus = order.front();
		}
		state.focus = LobbyFocusField::None;
	}

	switch (action) {
	case LobbyGamepadAction::CancelB: {
		if (state.activeDrawer != LobbyDrawerType::None) {
			PlayLobbySfx(IS_TITLSLCT);
			SetDrawer(state, LobbyDrawerType::None, callbacks);
			res.stopTextInput = true;
		} else if (state.chatSelActive) {
			ClearChatSelection(state);
		} else if (!state.activeWhisperTarget.empty()) {
			state.activeWhisperTarget.clear();
		} else {
			PlayLobbySfx(IS_TITLSLCT);
			state.exitReason = LobbyExitReason::CharacterSelect;
			state.shouldExit = true;
			if (callbacks.OnQuitLobby)
				callbacks.OnQuitLobby();
		}
		res.handled = true;
		return res;
	}

	case LobbyGamepadAction::BackShortcut: {
		if (state.activeDrawer != LobbyDrawerType::None) {
			PlayLobbySfx(IS_TITLSLCT);
			SetDrawer(state, LobbyDrawerType::None, callbacks);
			res.stopTextInput = true;
		} else {
			state.kbFocus = LobbyKbFocus::ChatInput;
			state.focus = LobbyFocusField::None;
			PlayLobbySfx(IS_TITLEMOV);
		}
		res.handled = true;
		return res;
	}

	case LobbyGamepadAction::ActionX: {
		PlayLobbySfx(IS_TITLSLCT);
		if (state.activeDrawer == LobbyDrawerType::Join) {
			RefreshLobbyGames(state, callbacks);
			syncListScrollForFocus(LobbyKbFocus::JoinGameList, false);
		} else if (state.activeDrawer == LobbyDrawerType::None) {
			SetDrawer(state, LobbyDrawerType::Join, callbacks);
			syncListScrollForFocus(LobbyKbFocus::JoinGameList, false);
		} else if (state.activeDrawer == LobbyDrawerType::Create) {
			state.createNameText = GenerateRandomLobbyGameName(state.games);
			state.createError.clear();
		} else if (state.activeDrawer == LobbyDrawerType::Friends) {
			PollLiveFriendsList(state);
		}
		res.handled = true;
		return res;
	}

	case LobbyGamepadAction::ActionY: {
		PlayLobbySfx(IS_TITLSLCT);
		if (state.activeDrawer == LobbyDrawerType::None || state.activeDrawer == LobbyDrawerType::Join) {
			SetDrawer(state, LobbyDrawerType::Create, callbacks);
		} else if (state.activeDrawer == LobbyDrawerType::Create) {
			state.createNameText = GenerateRandomLobbyGameName(state.games);
			state.createError.clear();
		} else if (state.activeDrawer == LobbyDrawerType::Friends) {
			enterTextEdit(LobbyKbFocus::FriendsAddInput);
		}
		res.handled = true;
		return res;
	}

	case LobbyGamepadAction::ShoulderLB:
	case LobbyGamepadAction::ShoulderRB: {
		const int step = (action == LobbyGamepadAction::ShoulderRB) ? 1 : -1;
		if (state.activeDrawer == LobbyDrawerType::None) {
			if (state.openTabs.size() > 1) {
				auto it = std::find(state.openTabs.begin(), state.openTabs.end(), state.activeChannel);
				const int n = static_cast<int>(state.openTabs.size());
				const int cur = (it != state.openTabs.end()) ? static_cast<int>(it - state.openTabs.begin()) : 0;
				const int next = (cur + step + n) % n;
				SwitchChannel(state, state.openTabs[static_cast<size_t>(next)]);
				PlayLobbySfx(IS_TITLEMOV);
			}
		} else if (state.activeDrawer == LobbyDrawerType::Create) {
			static constexpr std::array<const char *, 4> kDiffs = { "Normal", "Nightmare", "Hell", "Torment" };
			int cur = 0;
			for (int i = 0; i < 4; ++i) {
				if (state.createDifficulty == kDiffs[static_cast<size_t>(i)]) {
					cur = i;
					break;
				}
			}
			const int next = (cur + step + 4) % 4;
			state.createDifficulty = kDiffs[static_cast<size_t>(next)];
			PersistCreateGameSettings(state);
			PlayLobbySfx(IS_TITLSLCT);
		} else if (state.activeDrawer == LobbyDrawerType::Feedback) {
			static constexpr std::array<const char *, 4> kCats = { "Bug", "Suggestion", "Balance", "Other" };
			int cur = 0;
			for (int i = 0; i < 4; ++i) {
				if (state.feedbackCategory == kCats[static_cast<size_t>(i)]) {
					cur = i;
					break;
				}
			}
			const int next = (cur + step + 4) % 4;
			state.feedbackCategory = kCats[static_cast<size_t>(next)];
			PlayLobbySfx(IS_TITLSLCT);
		} else if (state.activeDrawer == LobbyDrawerType::Join) {
			const auto filtered = GetFilteredJoinGames(state);
			if (!filtered.empty()) {
				const int n = static_cast<int>(filtered.size());
				int cur = 0;
				for (int i = 0; i < n; ++i) {
					if (filtered[static_cast<size_t>(i)]->id == state.selectedGameId) {
						cur = i;
						break;
					}
				}
				const int next = ClampInt(cur + step * 5, 0, n - 1);
				state.selectedGameId = filtered[static_cast<size_t>(next)]->id;
				state.kbFocus = LobbyKbFocus::JoinGameList;
				state.joinError.clear();
				const int contentH = (metrics.joinContentHeight > 0)
				    ? metrics.joinContentHeight
				    : (n * std::max(1, metrics.joinRowHeight));
				state.joinTableScrollOffset = EnsureLobbyListRowVisible(
				    next, metrics.joinRowHeight, metrics.joinViewHeight, contentH, state.joinTableScrollOffset);
				PlayLobbySfx(IS_TITLEMOV);
			}
		} else if (state.activeDrawer == LobbyDrawerType::Channels && !state.presetChannels.empty()) {
			const int n = static_cast<int>(state.presetChannels.size());
			state.kbPresetIdx = (state.kbPresetIdx + step + n) % n;
			state.kbFocus = LobbyKbFocus::ChPresetList;
			const int contentH = (metrics.presetContentHeight > 0)
			    ? metrics.presetContentHeight
			    : (n * std::max(1, metrics.presetRowStride));
			state.presetListScrollOffset = EnsureLobbyListRowVisible(
			    state.kbPresetIdx, metrics.presetRowStride, metrics.presetViewHeight, contentH, state.presetListScrollOffset);
			PlayLobbySfx(IS_TITLEMOV);
		} else if (state.activeDrawer == LobbyDrawerType::Friends && !state.friends.empty()) {
			const int n = static_cast<int>(state.friends.size());
			state.kbFriendIdx = (state.kbFriendIdx + step + n) % n;
			state.kbFocus = LobbyKbFocus::FriendsList;
			const int contentH = (metrics.friendsContentHeight > 0)
			    ? metrics.friendsContentHeight
			    : (n * std::max(1, metrics.friendsRowStride));
			state.friendsScrollOffset = EnsureLobbyListRowVisible(
			    state.kbFriendIdx, metrics.friendsRowStride, metrics.friendsViewHeight, contentH, state.friendsScrollOffset);
			PlayLobbySfx(IS_TITLEMOV);
		}
		res.handled = true;
		return res;
	}

	case LobbyGamepadAction::StartConfirm: {
		PlayLobbySfx(IS_TITLSLCT);
		if (state.activeDrawer == LobbyDrawerType::Join) {
			const auto filtered = GetFilteredJoinGames(state);
			if (!filtered.empty()) {
				const bool valid = std::any_of(filtered.begin(), filtered.end(), [&](const LobbyGame *g) {
					return g->id == state.selectedGameId;
				});
				if (!valid)
					state.selectedGameId = filtered.front()->id;
			}
			SubmitJoinGame(state, callbacks, runTransition);
			if (state.focus != LobbyFocusField::None && IsLobbyTextInputKbFocus(state.kbFocus)) {
				state.gamepadTextEdit = true;
				res.startTextInput = true;
			}
		} else if (state.activeDrawer == LobbyDrawerType::Create) {
			SubmitCreateGame(state, callbacks, runTransition);
			if (state.focus != LobbyFocusField::None && IsLobbyTextInputKbFocus(state.kbFocus)) {
				state.gamepadTextEdit = true;
				res.startTextInput = true;
			}
		} else if (state.activeDrawer == LobbyDrawerType::Feedback) {
			SubmitFeedback(state, callbacks);
			if (state.focus != LobbyFocusField::None && IsLobbyTextInputKbFocus(state.kbFocus)) {
				state.gamepadTextEdit = true;
				res.startTextInput = true;
			}
		} else if (state.activeDrawer == LobbyDrawerType::Channels) {
			if (!TrimAscii(state.customChannelInputText).empty()) {
				SubmitCustomChannel(state, callbacks);
			} else if (!state.presetChannels.empty()) {
				const int idx = ClampInt(state.kbPresetIdx, 0, static_cast<int>(state.presetChannels.size()) - 1);
				JoinOrCreateChannel(state, state.presetChannels[static_cast<size_t>(idx)].id);
				SetDrawer(state, LobbyDrawerType::None, callbacks);
			}
		} else if (state.activeDrawer == LobbyDrawerType::Friends) {
			if (!TrimAscii(state.friendsAddInputText).empty()) {
				SubmitAddFriend(state);
			} else {
				const LobbyKbFocus prevFocus = state.kbFocus;
				state.kbFocus = LobbyKbFocus::FriendsList;
				ActivateFocusedLobbyControl(state, callbacks, runTransition);
				if (state.activeDrawer == LobbyDrawerType::Friends)
					state.kbFocus = prevFocus;
			}
		} else {
			if (!TrimAscii(state.chatInputText).empty()) {
				SubmitChatInput(state, callbacks);
			} else if (state.kbFocus != LobbyKbFocus::None && !IsLobbyTextInputKbFocus(state.kbFocus)) {
				ActivateFocusedLobbyControl(state, callbacks, runTransition);
			} else {
				SetDrawer(state, LobbyDrawerType::Join, callbacks);
			}
		}
		res.handled = true;
		return res;
	}

	case LobbyGamepadAction::ConfirmA: {
		if (IsLobbyTextInputKbFocus(state.kbFocus)) {
			PlayLobbySfx(IS_TITLSLCT);
			enterTextEdit(state.kbFocus);
			res.handled = true;
			return res;
		}
		ActivateFocusedLobbyControl(state, callbacks, runTransition);
		// If activation moved focus into a text box (e.g., locked game password prompt or whisper prefill),
		// enter text-edit mode cleanly and signal OSK start.
		if (state.focus != LobbyFocusField::None && IsLobbyTextInputKbFocus(state.kbFocus)) {
			state.gamepadTextEdit = true;
			res.startTextInput = true;
		}
		res.handled = true;
		return res;
	}

	case LobbyGamepadAction::NavUp:
	case LobbyGamepadAction::NavDown: {
		const bool up = (action == LobbyGamepadAction::NavUp);
		// Step inside active list controls first; exit smoothly to adjacent control at top/bottom bounds.
		if (state.activeDrawer == LobbyDrawerType::Join && state.kbFocus == LobbyKbFocus::JoinGameList) {
			const auto filtered = GetFilteredJoinGames(state);
			const int n = static_cast<int>(filtered.size());
			if (n > 0) {
				int curIdx = -1;
				for (int i = 0; i < n; ++i) {
					if (filtered[static_cast<size_t>(i)]->id == state.selectedGameId) {
						curIdx = i;
						break;
					}
				}
				if (curIdx < 0)
					curIdx = up ? (n - 1) : 0;
				const int nextIdx = up ? (curIdx - 1) : (curIdx + 1);
				if (nextIdx >= 0 && nextIdx < n) {
					state.selectedGameId = filtered[static_cast<size_t>(nextIdx)]->id;
					state.joinError.clear();
					const int contentH = (metrics.joinContentHeight > 0)
					    ? metrics.joinContentHeight
					    : (n * std::max(1, metrics.joinRowHeight));
					state.joinTableScrollOffset = EnsureLobbyListRowVisible(
					    nextIdx, metrics.joinRowHeight, metrics.joinViewHeight, contentH, state.joinTableScrollOffset);
					PlayLobbySfx(IS_TITLEMOV);
					res.handled = true;
					return res;
				}
			}
		} else if (state.activeDrawer == LobbyDrawerType::Channels && state.kbFocus == LobbyKbFocus::ChPresetList && !state.presetChannels.empty()) {
			const int n = static_cast<int>(state.presetChannels.size());
			const int curIdx = ClampInt(state.kbPresetIdx, 0, n - 1);
			const int nextIdx = up ? (curIdx - 1) : (curIdx + 1);
			if (nextIdx >= 0 && nextIdx < n) {
				state.kbPresetIdx = nextIdx;
				const int contentH = (metrics.presetContentHeight > 0)
				    ? metrics.presetContentHeight
				    : (n * std::max(1, metrics.presetRowStride));
				state.presetListScrollOffset = EnsureLobbyListRowVisible(
				    nextIdx, metrics.presetRowStride, metrics.presetViewHeight, contentH, state.presetListScrollOffset);
				PlayLobbySfx(IS_TITLEMOV);
				res.handled = true;
				return res;
			}
		} else if (state.activeDrawer == LobbyDrawerType::Friends && state.kbFocus == LobbyKbFocus::FriendsList && !state.friends.empty()) {
			const int n = static_cast<int>(state.friends.size());
			const int curIdx = ClampInt(state.kbFriendIdx, 0, n - 1);
			const int nextIdx = up ? (curIdx - 1) : (curIdx + 1);
			if (nextIdx >= 0 && nextIdx < n) {
				state.kbFriendIdx = nextIdx;
				const int contentH = (metrics.friendsContentHeight > 0)
				    ? metrics.friendsContentHeight
				    : (n * std::max(1, metrics.friendsRowStride));
				state.friendsScrollOffset = EnsureLobbyListRowVisible(
				    nextIdx, metrics.friendsRowStride, metrics.friendsViewHeight, contentH, state.friendsScrollOffset);
				PlayLobbySfx(IS_TITLEMOV);
				res.handled = true;
				return res;
			}
		} else if (state.activeDrawer == LobbyDrawerType::None && state.kbFocus == LobbyKbFocus::RosterList) {
			const auto chIt = state.channels.find(state.activeChannel);
			if (chIt != state.channels.end() && !chIt->second.players.empty()) {
				const int n = static_cast<int>(chIt->second.players.size());
				const int curIdx = ClampInt(state.kbRosterIdx, 0, n - 1);
				const int nextIdx = up ? (curIdx - 1) : (curIdx + 1);
				if (nextIdx >= 0 && nextIdx < n) {
					state.kbRosterIdx = nextIdx;
					state.selectedPlayer = chIt->second.players[static_cast<size_t>(nextIdx)].name;
					const int contentH = (metrics.rosterContentHeight > 0)
					    ? metrics.rosterContentHeight
					    : (n * std::max(1, metrics.rosterRowStride));
					state.rosterScrollOffset = EnsureLobbyListRowVisible(
					    nextIdx, metrics.rosterRowStride, metrics.rosterViewHeight, contentH, state.rosterScrollOffset);
					PlayLobbySfx(IS_TITLEMOV);
					res.handled = true;
					return res;
				}
			}
		} else if (state.activeDrawer == LobbyDrawerType::None && state.kbFocus == LobbyKbFocus::RailPoll
		    && state.activePoll.active && state.activePoll.optionCount >= 2) {
			const int n = static_cast<int>(state.activePoll.optionCount);
			const int curIdx = ClampInt(state.kbPollIdx, 0, n - 1);
			const int nextIdx = up ? (curIdx - 1) : (curIdx + 1);
			if (nextIdx >= 0 && nextIdx < n) {
				state.kbPollIdx = nextIdx;
				PlayLobbySfx(IS_TITLEMOV);
				res.handled = true;
				return res;
			}
		}

		if (!order.empty()) {
			auto it = std::find(order.begin(), order.end(), state.kbFocus);
			size_t nextPos = 0;
			if (it == order.end()) {
				nextPos = up ? (order.size() - 1) : 0;
			} else {
				const size_t curPos = static_cast<size_t>(it - order.begin());
				nextPos = up ? ((curPos + order.size() - 1) % order.size()) : ((curPos + 1) % order.size());
			}
			state.kbFocus = order[nextPos];
			state.focus = LobbyFocusField::None;
			syncListScrollForFocus(state.kbFocus, up);
			PlayLobbySfx(IS_TITLEMOV);
		}
		res.handled = true;
		return res;
	}

	case LobbyGamepadAction::NavLeft:
	case LobbyGamepadAction::NavRight: {
		const bool left = (action == LobbyGamepadAction::NavLeft);
		if (state.activeDrawer == LobbyDrawerType::None) {
			const auto chIt = state.channels.find(state.activeChannel);
			const bool hasRoster = (chIt != state.channels.end() && !chIt->second.players.empty());
			if (IsLeftRailKbFocus(state.kbFocus)) {
				state.kbFocus = left
				    ? (hasRoster ? LobbyKbFocus::RosterList : LobbyKbFocus::BtnFriends)
				    : LobbyKbFocus::ChatInput;
			} else if (state.kbFocus == LobbyKbFocus::ChatInput) {
				state.kbFocus = left ? LobbyKbFocus::RailJoin : LobbyKbFocus::BtnSend;
			} else if (state.kbFocus == LobbyKbFocus::BtnSend) {
				state.kbFocus = left ? LobbyKbFocus::ChatInput : LobbyKbFocus::BtnFriends;
			} else if (state.kbFocus == LobbyKbFocus::BtnFriends) {
				state.kbFocus = left ? LobbyKbFocus::BtnSend : (hasRoster ? LobbyKbFocus::RosterList : LobbyKbFocus::RailJoin);
			} else if (state.kbFocus == LobbyKbFocus::RosterList) {
				state.kbFocus = left ? LobbyKbFocus::ChatInput : LobbyKbFocus::RailJoin;
			}
			state.focus = LobbyFocusField::None;
			syncListScrollForFocus(state.kbFocus, false);
			PlayLobbySfx(IS_TITLEMOV);
		} else if (!order.empty()) {
			auto it = std::find(order.begin(), order.end(), state.kbFocus);
			size_t nextPos = 0;
			if (it == order.end()) {
				nextPos = left ? (order.size() - 1) : 0;
			} else {
				const size_t curPos = static_cast<size_t>(it - order.begin());
				nextPos = left ? ((curPos + order.size() - 1) % order.size()) : ((curPos + 1) % order.size());
			}
			state.kbFocus = order[nextPos];
			state.focus = LobbyFocusField::None;
			syncListScrollForFocus(state.kbFocus, false);
			PlayLobbySfx(IS_TITLEMOV);
		}
		res.handled = true;
		return res;
	}

	case LobbyGamepadAction::None:
	default:
		break;
	}

	return res;
}

void HandleKeyDown(
    const SDL_KeyboardEvent &key,
    LobbyState &state,
    const LobbyHitRegions &hit,
    const LobbyCallbacks &callbacks,
    const LobbyTransitionRunner &runTransition)
{
	const SDL_Keycode sym = key.keysym.sym;
	const bool ctrlHeld = (key.keysym.mod & KMOD_CTRL) != 0;
	const bool shiftHeld = (key.keysym.mod & KMOD_SHIFT) != 0;

	if (sym == SDLK_ESCAPE) {
		if (key.repeat != 0)
			return;
		state.inputAllSelected = false;
		state.gamepadTextEdit = false;
		if (state.activeDrawer != LobbyDrawerType::None) {
			state.lastEscTick = 0;
			SetDrawer(state, LobbyDrawerType::None, callbacks);
		} else if (state.chatSelActive) {
			state.lastEscTick = 0;
			ClearChatSelection(state);
		} else if (!state.activeWhisperTarget.empty()) {
			state.lastEscTick = 0;
			state.activeWhisperTarget.clear();
			state.focus = LobbyFocusField::ChatInput;
			state.kbFocus = LobbyKbFocus::None;
			state.caretResetTick = SDL_GetTicks();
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
				state.kbFocus = LobbyKbFocus::None;
			}
		}
		return;
	}

	// Any non-ESC keypress resets the double-ESC window
	state.lastEscTick = 0;

	// A61: Full TAB / Shift+TAB keyboard focus cycling across Lobby & open Drawers
	if (sym == SDLK_TAB) {
		state.gamepadNavActive = false;
		state.gamepadTextEdit = false;
		CycleLobbyKbFocus(state, shiftHeld);
		return;
	}

	// A61: Up/Down arrow navigation in Join Game list, Preset Channels list, Friends list, Roster, and Poll
	if (sym == SDLK_UP || sym == SDLK_DOWN) {
		const LobbyListViewportMetrics metrics = BuildLobbyListViewportMetrics(hit);
		if (state.activeDrawer == LobbyDrawerType::Join) {
			const auto filtered = GetFilteredJoinGames(state);
			if (!filtered.empty()) {
				int curIdx = -1;
				for (size_t i = 0; i < filtered.size(); ++i) {
					if (filtered[i]->id == state.selectedGameId) {
						curIdx = static_cast<int>(i);
						break;
					}
				}
				const int n = static_cast<int>(filtered.size());
				int nextIdx = 0;
				if (curIdx < 0) {
					nextIdx = (sym == SDLK_UP) ? (n - 1) : 0;
				} else {
					nextIdx = (sym == SDLK_UP) ? ((curIdx + n - 1) % n) : ((curIdx + 1) % n);
				}
				state.selectedGameId = filtered[static_cast<size_t>(nextIdx)]->id;
				state.joinError.clear();
				state.joinTableScrollOffset = EnsureLobbyListRowVisible(
				    nextIdx, metrics.joinRowHeight, metrics.joinViewHeight,
				    metrics.joinContentHeight > 0 ? metrics.joinContentHeight : n * metrics.joinRowHeight,
				    state.joinTableScrollOffset);
				PlayLobbySfx(IS_TITLEMOV);
			}
			return;
		}
		if (state.activeDrawer == LobbyDrawerType::Channels && state.kbFocus == LobbyKbFocus::ChPresetList && !state.presetChannels.empty()) {
			const int n = static_cast<int>(state.presetChannels.size());
			state.kbPresetIdx = (sym == SDLK_UP) ? ((state.kbPresetIdx + n - 1) % n) : ((state.kbPresetIdx + 1) % n);
			state.presetListScrollOffset = EnsureLobbyListRowVisible(
			    state.kbPresetIdx, metrics.presetRowStride, metrics.presetViewHeight,
			    metrics.presetContentHeight > 0 ? metrics.presetContentHeight : n * metrics.presetRowStride,
			    state.presetListScrollOffset);
			PlayLobbySfx(IS_TITLEMOV);
			return;
		}
		if (state.activeDrawer == LobbyDrawerType::Friends && state.kbFocus == LobbyKbFocus::FriendsList && !state.friends.empty()) {
			const int n = static_cast<int>(state.friends.size());
			state.kbFriendIdx = (sym == SDLK_UP) ? ((state.kbFriendIdx + n - 1) % n) : ((state.kbFriendIdx + 1) % n);
			state.friendsScrollOffset = EnsureLobbyListRowVisible(
			    state.kbFriendIdx, metrics.friendsRowStride, metrics.friendsViewHeight,
			    metrics.friendsContentHeight > 0 ? metrics.friendsContentHeight : n * metrics.friendsRowStride,
			    state.friendsScrollOffset);
			PlayLobbySfx(IS_TITLEMOV);
			return;
		}
		if (state.activeDrawer == LobbyDrawerType::None && state.kbFocus == LobbyKbFocus::RosterList) {
			const auto chIt = state.channels.find(state.activeChannel);
			if (chIt != state.channels.end() && !chIt->second.players.empty()) {
				const int n = static_cast<int>(chIt->second.players.size());
				state.kbRosterIdx = (sym == SDLK_UP) ? ((state.kbRosterIdx + n - 1) % n) : ((state.kbRosterIdx + 1) % n);
				state.selectedPlayer = chIt->second.players[static_cast<size_t>(state.kbRosterIdx)].name;
				state.rosterScrollOffset = EnsureLobbyListRowVisible(
				    state.kbRosterIdx, metrics.rosterRowStride, metrics.rosterViewHeight,
				    metrics.rosterContentHeight > 0 ? metrics.rosterContentHeight : n * metrics.rosterRowStride,
				    state.rosterScrollOffset);
				PlayLobbySfx(IS_TITLEMOV);
			}
			return;
		}
		if (state.activeDrawer == LobbyDrawerType::None && state.kbFocus == LobbyKbFocus::RailPoll
		    && state.activePoll.active && state.activePoll.optionCount >= 2) {
			const int n = static_cast<int>(state.activePoll.optionCount);
			state.kbPollIdx = (sym == SDLK_UP) ? ((state.kbPollIdx + n - 1) % n) : ((state.kbPollIdx + 1) % n);
			PlayLobbySfx(IS_TITLEMOV);
			return;
		}
	}

	// A61: Space activates focused non-text controls ONLY when no text input is active
	if (sym == SDLK_SPACE && state.focus == LobbyFocusField::None && state.kbFocus != LobbyKbFocus::None) {
		ActivateFocusedLobbyControl(state, callbacks, runTransition);
		return;
	}

	if (ctrlHeld && sym == SDLK_a) {
		ClearChatSelection(state);
		SelectAllActiveInput(state);
		return;
	}

	if ((ctrlHeld && sym == SDLK_c) || (ctrlHeld && sym == SDLK_INSERT)) {
		CopyLobbyClipboardText(state, hit);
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
		if (sym == SDLK_BACKSPACE && state.focus == LobbyFocusField::ChatInput
		    && !state.activeWhisperTarget.empty() && state.chatInputText.empty()) {
			state.activeWhisperTarget.clear();
			state.inputCaret = 0;
			state.inputSelAnchor = 0;
			state.inputAllSelected = false;
			state.caretResetTick = SDL_GetTicks();
			return;
		}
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

		// A61: When a non-text button/control has keyboard focus, Enter activates it
		if (state.focus == LobbyFocusField::None && state.kbFocus != LobbyKbFocus::None) {
			ActivateFocusedLobbyControl(state, callbacks, runTransition);
			return;
		}

		// A61: In Join Game drawer, pressing Enter immediately joins the highlighted game
		// (focusing password input if locked & empty, or showing a clear notice if list is empty)
		if (state.activeDrawer == LobbyDrawerType::Join) {
			const auto filtered = GetFilteredJoinGames(state);
			if (filtered.empty()) {
				state.joinError = "No active games to join.";
				return;
			}
			const bool selValid = std::any_of(filtered.begin(), filtered.end(), [&](const LobbyGame *g) {
				return g->id == state.selectedGameId;
			});
			if (!selValid) {
				state.selectedGameId = filtered.front()->id;
			}
			PlayLobbySfx(IS_TITLSLCT);
			SubmitJoinGame(state, callbacks, runTransition);
			return;
		}

		switch (state.focus) {
		case LobbyFocusField::ChatInput:
			SubmitChatInput(state, callbacks);
			break;
		case LobbyFocusField::ChannelsCustomInput:
			PlayLobbySfx(IS_TITLSLCT);
			SubmitCustomChannel(state, callbacks);
			break;
		case LobbyFocusField::CreateNameInput:
		case LobbyFocusField::CreatePassInput:
		case LobbyFocusField::CreateLevelDiffInput:
			PlayLobbySfx(IS_TITLSLCT);
			SubmitCreateGame(state, callbacks, runTransition);
			break;
		case LobbyFocusField::FeedbackInput:
			PlayLobbySfx(IS_TITLSLCT);
			SubmitFeedback(state, callbacks);
			break;
		case LobbyFocusField::FriendsAddInput:
			PlayLobbySfx(IS_TITLSLCT);
			SubmitAddFriend(state);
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
	float prevScaleX = 1.0f;
	float prevScaleY = 1.0f;
	SDL_Rect prevViewport { 0, 0, 0, 0 };
	SDL_bool prevIntScale = SDL_FALSE;
	int prevCursor = SDL_DISABLE;
	bool active = false;

	void CaptureFromRenderer(SDL_Renderer *sdlRenderer)
	{
		r = sdlRenderer;
		prevLogW = 0;
		prevLogH = 0;
		prevScaleX = 1.0f;
		prevScaleY = 1.0f;
		prevViewport = SDL_Rect { 0, 0, 0, 0 };
		prevIntScale = SDL_FALSE;
		if (r != nullptr) {
			SDL_RenderGetLogicalSize(r, &prevLogW, &prevLogH);
			SDL_RenderGetScale(r, &prevScaleX, &prevScaleY);
			SDL_RenderGetViewport(r, &prevViewport);
			prevIntScale = SDL_RenderGetIntegerScale(r);
		}
	}

	explicit RendererStateGuard(SDL_Renderer *sdlRenderer)
	{
		prevCursor = SDL_ShowCursor(SDL_QUERY);
		CaptureFromRenderer(sdlRenderer);
		Resume();
	}

	void ApplyLobbyViewport()
	{
		if (r != nullptr && r == renderer) {
			SDL_SetRenderTarget(r, nullptr);
			SDL_RenderSetIntegerScale(r, SDL_FALSE);
			SDL_RenderSetLogicalSize(r, 0, 0);
			SDL_RenderSetViewport(r, nullptr);
			SDL_RenderSetClipRect(r, nullptr);
			SDL_RenderSetScale(r, 1.0f, 1.0f);
		}
	}

	void Suspend()
	{
		if (!active)
			return;
		active = false;
		SDL_StopTextInput();
		if (r != nullptr && r == renderer) {
			SDL_RenderSetClipRect(r, nullptr);
			SDL_RenderSetViewport(r, nullptr);
			if (prevLogW > 0 && prevLogH > 0) {
				SDL_RenderSetLogicalSize(r, prevLogW, prevLogH);
				SDL_RenderSetIntegerScale(r, prevIntScale);
			} else {
				SDL_RenderSetLogicalSize(r, 0, 0);
				SDL_RenderSetIntegerScale(r, prevIntScale);
				if (prevScaleX > 0.0f && prevScaleY > 0.0f) {
					SDL_RenderSetScale(r, prevScaleX, prevScaleY);
				}
				if (prevViewport.w > 0 && prevViewport.h > 0) {
					SDL_RenderSetViewport(r, &prevViewport);
				}
			}
		}
		SDL_ShowCursor(prevCursor);
	}

	void Resume()
	{
		if (active)
			return;
		active = true;
		ApplyLobbyViewport();
		SDL_ShowCursor(SDL_ENABLE);
		SDL_StartTextInput();
	}

	~RendererStateGuard()
	{
		Suspend();
	}
};

// Lightweight viewport/logical-size-only RAII guard for per-frame transition fade-out overlays (A3C-04).
// Never calls SDL_StartTextInput, SDL_StopTextInput, or SDL_ShowCursor.
struct TransitionViewportGuard {
	SDL_Renderer *r = nullptr;
	int prevLogW = 0;
	int prevLogH = 0;
	float prevScaleX = 1.0f;
	float prevScaleY = 1.0f;
	SDL_Rect prevViewport { 0, 0, 0, 0 };
	SDL_bool prevIntScale = SDL_FALSE;
	SDL_bool prevClipEnabled = SDL_FALSE;
	SDL_Rect prevClip { 0, 0, 0, 0 };

	explicit TransitionViewportGuard(SDL_Renderer *sdlRenderer)
	    : r(sdlRenderer)
	{
		if (r != nullptr && r == renderer) {
			SDL_RenderGetLogicalSize(r, &prevLogW, &prevLogH);
			SDL_RenderGetScale(r, &prevScaleX, &prevScaleY);
			SDL_RenderGetViewport(r, &prevViewport);
			prevIntScale = SDL_RenderGetIntegerScale(r);
			prevClipEnabled = SDL_RenderIsClipEnabled(r);
			if (prevClipEnabled == SDL_TRUE) {
				SDL_RenderGetClipRect(r, &prevClip);
			}
			SDL_SetRenderTarget(r, nullptr);
			SDL_RenderSetIntegerScale(r, SDL_FALSE);
			SDL_RenderSetLogicalSize(r, 0, 0);
			SDL_RenderSetViewport(r, nullptr);
			SDL_RenderSetClipRect(r, nullptr);
			SDL_RenderSetScale(r, 1.0f, 1.0f);
		}
	}

	~TransitionViewportGuard()
	{
		if (r != nullptr && r == renderer) {
			SDL_RenderSetClipRect(r, nullptr);
			SDL_RenderSetViewport(r, nullptr);
			if (prevLogW > 0 && prevLogH > 0) {
				SDL_RenderSetLogicalSize(r, prevLogW, prevLogH);
				SDL_RenderSetIntegerScale(r, prevIntScale);
			} else {
				SDL_RenderSetLogicalSize(r, 0, 0);
				SDL_RenderSetIntegerScale(r, prevIntScale);
				if (prevScaleX > 0.0f && prevScaleY > 0.0f) {
					SDL_RenderSetScale(r, prevScaleX, prevScaleY);
				}
				if (prevViewport.w > 0 && prevViewport.h > 0) {
					SDL_RenderSetViewport(r, &prevViewport);
				}
			}
			if (prevClipEnabled == SDL_TRUE) {
				SDL_RenderSetClipRect(r, &prevClip);
			}
		}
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

	L.tabHeight = ClampRound(vh * 0.046f, 38, 50);
	L.bottomBarH = ClampRound(vh * 0.050f, 44, 56);
	L.railPad = ClampRound(vh * 0.010f, 8, 12);
	L.railGap = ClampRound(vh * 0.010f, 7, 12);
	L.railBtnH = ClampRound(vh * 0.056f, 42, 56);

	// Global minimum readable font floor matched to the left-rail stats labels
	// ("Players Online" / "Active Games": 18px at 640x480..1280x720, 21px at 1920x1080).
	L.fsMinFloor = ComputeLobbyMinFontFloor(L.viewportW);
	L.fsTiny = L.fsMinFloor;
	L.fsSmall = L.fsMinFloor;
	L.fsUi = std::max(L.fsMinFloor, ClampRound(vw * 0.0106f, 18, 22));
	L.fsHeader = std::max(L.fsUi, ClampRound(vw * 0.01125f, 19, 23));
	L.fsDrawerTitle = std::max(L.fsHeader + 2, ClampRound(vw * 0.0132f, 21, 26));
	L.fsTitle = std::max(L.fsDrawerTitle + 2, ClampRound(vw * 0.01625f, 23, 30));
	L.fsChat = std::max(L.fsUi + 2, ClampRound(vw * 0.01125f * 1.35f, 22, 27));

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
	const int utilBtnH = ClampRound(vh * 0.042f, 34, 42);
	const int charPlateH = ClampRound(vh * 0.245f, 174, 228);
	// Burning infinity logo (599x337): ~90% of left-rail button width, matching native aspect ratio
	const int logoTargetW = std::max(64, static_cast<int>(std::lround(static_cast<float>(railInnerW) * 0.90f)));
	const int logoAspectH = static_cast<int>(std::lround(static_cast<float>(logoTargetW) * (337.0f / 599.0f)));
	const int logoH = ClampInt(logoAspectH, 60, std::min(168, static_cast<int>(vh * 0.22f)));

	// Top stack: Logo -> Channels -> Create -> Join
	int railY = L.leftRailRect.y + L.railPad + logoH + L.railGap;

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
		effUtilBtnH = std::max(26, static_cast<int>(std::floor(static_cast<float>(utilBtnH) * shrink)));
		effCharPlateH = std::max(118, static_cast<int>(std::floor(static_cast<float>(charPlateH) * shrink)));
		effGap = std::max(4, static_cast<int>(std::floor(static_cast<float>(L.railGap) * shrink)));
	}

	L.btnRailChannels = SDL_Rect { railInnerX, railY, railInnerW, effRailBtnH };
	// Span the full top-left header space from the top inner rail border down to CHANNELS so
	// RenderLeftRail centers the burning infinity emblem with balanced top/bottom breathing room.
	L.logoSlotRect = SDL_Rect {
		railInnerX,
		L.leftRailRect.y + 2,
		railInnerW,
		std::max(40, L.btnRailChannels.y - (L.leftRailRect.y + 2))
	};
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

	// Open middle slot on left rail between Join button and Character/Realm Stats plate for Anonymous Server Poll
	const int pollTopY = topStackBottom + effGap;
	const int pollAvailH = std::max(0, L.charPlateRect.y - effGap - pollTopY);
	L.railPollRect = SDL_Rect { railInnerX, pollTopY, railInnerW, pollAvailH };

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
	const int serverInfoW = std::min(std::max(rosterW, mainW - 220), std::max(rosterW, ClampRound(vw * 0.28f, 330, 460)));
	L.tabBarRect = SDL_Rect { mainX, L.padOuter, std::max(180, mainW - serverInfoW - L.gapPanel), L.tabHeight };
	L.serverTimeRect = SDL_Rect { mainX + mainW - serverInfoW, L.padOuter, serverInfoW, std::max(20, L.tabHeight - 2) };

	const int rosterHeaderH = L.fsHeader + ClampRound(vh * 0.011f, 9, 13) * 2 + 4;
	L.rosterHeaderRect = SDL_Rect { L.rosterPanelRect.x + 2, L.rosterPanelRect.y + 2, rosterW - 4, rosterHeaderH };
	// Reclaim full bottom height previously occupied by the redundant "Target:" footer strip
	L.rosterListRect = SDL_Rect {
		L.rosterPanelRect.x + 2,
		L.rosterHeaderRect.y + L.rosterHeaderRect.h,
		rosterW - 4,
		std::max(20, (L.rosterPanelRect.y + L.rosterPanelRect.h - 2) - (L.rosterHeaderRect.y + L.rosterHeaderRect.h))
	};

	const int bottomY = L.workspaceRect.y + topRowH + L.gapPanel;
	L.chatInputRect = SDL_Rect { L.workspaceRect.x, bottomY, chatW, L.bottomBarH };
	L.bottomActionsRect = SDL_Rect { L.rosterPanelRect.x, bottomY, rosterW, L.bottomBarH };

	const int halfBtnW = (rosterW - L.gapPanel) / 2;
	L.btnSendRect = SDL_Rect { L.bottomActionsRect.x, bottomY, halfBtnW, L.bottomBarH };
	L.btnWhisperRect = SDL_Rect { L.bottomActionsRect.x + halfBtnW + L.gapPanel, bottomY, rosterW - halfBtnW - L.gapPanel, L.bottomBarH };

	// Region 3: Slide-In Drawer bounds (widened slightly so raised 18px/21px floor fits without clipping)
	L.drawerWidth = std::min(L.workspaceRect.w, ClampRound(vw * 0.48f, 480, 720));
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
    bool isClosedRealmLive,
    bool isReturningFromGame)
{
	if (ghMainWnd == nullptr)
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

	struct SoftwareLobbySurfaceGuard {
		SDL_Surface *surface = nullptr;
		SDL_Renderer *swRenderer = nullptr;

		bool Recreate(int w, int h)
		{
			Reset();
			const int safeW = std::max(640, w);
			const int safeH = std::max(480, h);
			surface = SDL_CreateRGBSurfaceWithFormat(0, safeW, safeH, 32, SDL_PIXELFORMAT_ARGB8888);
			if (surface == nullptr)
				return false;
			swRenderer = SDL_CreateSoftwareRenderer(surface);
			if (swRenderer == nullptr) {
				SDL_FreeSurface(surface);
				surface = nullptr;
				return false;
			}
			return true;
		}

		void Reset()
		{
			if (swRenderer != nullptr) {
				SDL_DestroyRenderer(swRenderer);
				swRenderer = nullptr;
			}
			if (surface != nullptr) {
				SDL_FreeSurface(surface);
				surface = nullptr;
			}
		}

		~SoftwareLobbySurfaceGuard()
		{
			Reset();
		}
	};

	EnsureLobbyUiCursor();
	ui_sound_init();
	RendererStateGuard guard(renderer);
	LobbyMusicGuard lobbyMusic;

	// Declare swGuard BEFORE font caches and assets so textures are always destroyed before swRenderer.
	SoftwareLobbySurfaceGuard swGuard;
	LobbyFontCache fonts;
	DiabloFontCache diabloFonts;
	LobbyAssets assets;

	int vpW = 1280;
	int vpH = 720;
	SDL_Renderer *activeRenderer = nullptr;
	uint64_t lastRendererGen = GetRendererGeneration();
	LobbyLayout layout {};
	LobbyState state = CreateDefaultLobbyState(initialSelf, isClosedRealmLive);

	auto queryLiveViewportSize = [&](int &outW, int &outH) {
		int w = 0;
		int h = 0;
		if (renderer != nullptr) {
			SDL_GetRendererOutputSize(renderer, &w, &h);
		} else if (ghMainWnd != nullptr) {
			SDL_Surface *winSurf = SDL_GetWindowSurface(ghMainWnd);
			if (winSurf != nullptr && winSurf->w > 0 && winSurf->h > 0) {
				w = winSurf->w;
				h = winSurf->h;
			} else {
				SDL_GetWindowSize(ghMainWnd, &w, &h);
			}
		}
		if (w > 0 && h > 0) {
			outW = w;
			outH = h;
		}
	};

	auto destroyLobbyRenderResources = [&]() {
		assets.Destroy();
		diabloFonts.Clear();
		fonts.Clear();
		swGuard.Reset();
		activeRenderer = nullptr;
	};

	auto detachLobbyRenderResources = [&]() {
		assets.DetachTextures();
		diabloFonts.DetachTextures();
		fonts.DetachTextures();
		swGuard.Reset();
		activeRenderer = nullptr;
	};

	auto acquireLobbyRenderResources = [&](bool loadAssets) -> bool {
		destroyLobbyRenderResources();
		if (ghMainWnd == nullptr)
			return false;
		queryLiveViewportSize(vpW, vpH);
		if (renderer != nullptr) {
			guard.ApplyLobbyViewport();
			activeRenderer = renderer;
		} else {
			if (!swGuard.Recreate(vpW, vpH))
				return false;
			activeRenderer = swGuard.swRenderer;
		}
		fonts.Init(activeRenderer);
		diabloFonts.Init(activeRenderer);
		if (loadAssets) {
			assets.Load(activeRenderer, state.selfPlayer.cls);
		}
		layout = ComputeLobbyLayout(vpW, vpH);
		lastRendererGen = GetRendererGeneration();
		return true;
	};

	auto presentLobbyFrame = [&]() {
		if (activeRenderer == nullptr)
			return;
		if (renderer != nullptr && activeRenderer == renderer) {
			SDL_RenderPresent(activeRenderer);
		} else if (ghMainWnd != nullptr && swGuard.surface != nullptr) {
			SDL_Surface *winSurf = SDL_GetWindowSurface(ghMainWnd);
			if (winSurf != nullptr) {
				if (winSurf->w == swGuard.surface->w && winSurf->h == swGuard.surface->h) {
					SDL_BlitSurface(swGuard.surface, nullptr, winSurf, nullptr);
				} else {
					SDL_Rect dst { 0, 0, winSurf->w, winSurf->h };
					SDL_BlitScaled(swGuard.surface, nullptr, winSurf, &dst);
				}
				SDL_UpdateWindowSurface(ghMainWnd);
			}
		}
	};

	if (!acquireLobbyRenderResources(/*loadAssets=*/false)) {
		return LobbyExitReason::CharacterSelect;
	}

	ClearRealmTransitionFadeOut();

	const uint32_t loadingStartTick = SDL_GetTicks();
	unsigned loadingFinalDotCount = 1u;
	auto renderTransitionFrame = [&](const std::string &baseStatus, uint32_t startTick, uint32_t nowTick) -> unsigned {
		const unsigned dotCount = ((nowTick - startTick) / 350U) % 3U + 1U;
		if (activeRenderer == nullptr)
			return dotCount;
		SDL_SetRenderTarget(activeRenderer, nullptr);
		SDL_RenderSetClipRect(activeRenderer, nullptr);
		SDL_SetRenderDrawColor(activeRenderer, 0, 0, 0, 255);
		SDL_RenderClear(activeRenderer);
		diabloFonts.DrawTransitionStatus(fonts, vpW, vpH, baseStatus, dotCount);
		presentLobbyFrame();
		return dotCount;
	};
	const std::string lobbyEnterStatus = isReturningFromGame ? "Loading Lobby" : "Arriving in Eternity";
	auto renderLoadingLobbyOverlay = [&](uint32_t nowTick) {
		loadingFinalDotCount = renderTransitionFrame(lobbyEnterStatus, loadingStartTick, nowTick);
	};

	struct LobbyAsyncPoller {
		struct PendingUpdates {
			bool hasChatFeed = false;
			std::string chatChannelName;
			realm::ChatChannelFeedResponsePayload chatFeed {};

			bool hasRoster = false;
			realm::ChatChannelRosterNotifyPayload roster {};

			bool hasRealmStats = false;
			realm::RealmStatsResponsePayload realmStats {};

			bool hasRosterPings = false;
			uint8_t rosterPingsChId = 0;
			realm::ChatRosterPingsResponsePayload rosterPings {};

			bool hasActivePoll = false;
			realm::PollActiveResponsePayload activePoll {};

			bool hasFriends = false;
			realm::FriendListResponsePayload friends {};

			bool hasServerTime = false;
			realm::ServerTimeResponsePayload serverTime {};

			bool hasPingUpdate = false;
			bool pingHasValue = false;
			uint32_t pingMs = 0;

			bool disconnected = false;
			std::string disconnectReason;
			bool resumeAttempted = false;
			std::string resumeErr;
			bool sessionResumed = false;
		};

		std::mutex mtx;
		std::condition_variable cv;
		bool running = false;
		bool stopRequested = false;
		bool paused = false;
		bool inRpc = false;

		uint8_t activeChId = 0;
		std::string activeChName = "General";
		uint64_t activeLastMsgId = 0;
		bool friendsDrawerOpen = false;
		bool immediateChatRequested = false;
		bool immediateFriendsRequested = false;

		PendingUpdates pending {};
		std::thread worker;

		void Start(uint8_t chId, const std::string &chName, uint64_t lastMsgId)
		{
			std::lock_guard<std::mutex> lock(mtx);
			if (running)
				return;
			activeChId = chId;
			activeChName = chName;
			activeLastMsgId = lastMsgId;
			stopRequested = false;
			paused = false;
			running = true;
			worker = std::thread([this]() { ThreadMain(); });
		}

		void SyncContext(uint8_t chId, const std::string &chName, uint64_t lastMsgId, bool friendsOpen)
		{
			std::lock_guard<std::mutex> lock(mtx);
			const bool friendsJustOpened = (!friendsDrawerOpen && friendsOpen);
			activeChId = chId;
			activeChName = chName;
			activeLastMsgId = lastMsgId;
			friendsDrawerOpen = friendsOpen;
			if (friendsJustOpened) {
				immediateFriendsRequested = true;
				cv.notify_one();
			}
		}

		void Pause()
		{
			std::unique_lock<std::mutex> lock(mtx);
			if (!running)
				return;
			paused = true;
			cv.notify_one();
			cv.wait(lock, [&]() { return !inRpc || !running; });
		}

		void Resume()
		{
			std::lock_guard<std::mutex> lock(mtx);
			if (!running)
				return;
			paused = false;
			cv.notify_one();
		}

		void Stop()
		{
			{
				std::lock_guard<std::mutex> lock(mtx);
				if (!running)
					return;
				stopRequested = true;
				paused = false;
				cv.notify_one();
			}
			if (worker.joinable())
				worker.join();
			std::lock_guard<std::mutex> lock(mtx);
			running = false;
		}

		bool TakePending(PendingUpdates &out)
		{
			std::lock_guard<std::mutex> lock(mtx);
			if (!pending.hasChatFeed && !pending.hasRoster && !pending.hasRealmStats && !pending.hasRosterPings
			    && !pending.hasActivePoll && !pending.hasFriends && !pending.hasServerTime && !pending.hasPingUpdate
			    && !pending.disconnected && !pending.sessionResumed) {
				return false;
			}
			out = std::move(pending);
			pending = PendingUpdates {};
			return true;
		}

		~LobbyAsyncPoller()
		{
			Stop();
		}

	private:
		void ThreadMain()
		{
			using clock = std::chrono::steady_clock;
			const auto startNow = clock::now();
			auto nextChat = startNow + std::chrono::milliseconds(900);
			auto nextKeepalive = startNow + std::chrono::milliseconds(1000);
			auto nextStats = startNow + std::chrono::milliseconds(4500);
			auto nextPings = startNow + std::chrono::milliseconds(6000);
			auto nextPoll = startNow + std::chrono::milliseconds(250);
			auto nextServerTime = startNow + std::chrono::milliseconds(100);
			auto nextFriends = startNow + std::chrono::milliseconds(6000);
			bool fetchedPollInitial = false;
			bool fetchedTimeInitial = false;

			for (;;) {
				uint8_t chId = 0;
				std::string chName;
				uint64_t lastMsgId = 0;
				bool friendsOpen = false;
				enum class TaskKind : uint8_t { None, Chat, Keepalive, Stats, Pings, ActivePoll, Friends, ServerTime };
				TaskKind task = TaskKind::None;

				{
					std::unique_lock<std::mutex> lock(mtx);
					for (;;) {
						if (stopRequested) {
							cv.notify_all();
							return;
						}
						if (paused) {
							cv.wait(lock, [&]() { return stopRequested || !paused; });
							continue;
						}
						const auto now = clock::now();
						if (immediateChatRequested || now >= nextChat) {
							task = TaskKind::Chat;
							immediateChatRequested = false;
						} else if (!fetchedTimeInitial || now >= nextServerTime) {
							task = TaskKind::ServerTime;
						} else if (!fetchedPollInitial || now >= nextPoll) {
							task = TaskKind::ActivePoll;
						} else if (now >= nextKeepalive) {
							task = TaskKind::Keepalive;
						} else if (friendsDrawerOpen && (immediateFriendsRequested || now >= nextFriends)) {
							task = TaskKind::Friends;
							immediateFriendsRequested = false;
						} else if (now >= nextStats) {
							task = TaskKind::Stats;
						} else if (now >= nextPings) {
							task = TaskKind::Pings;
						}
						if (task != TaskKind::None) {
							chId = activeChId;
							chName = activeChName;
							lastMsgId = activeLastMsgId;
							friendsOpen = friendsDrawerOpen;
							inRpc = true;
							break;
						}
						auto wakeAt = std::min({ nextChat, nextKeepalive, nextStats, nextPings, nextPoll, nextServerTime });
						if (friendsDrawerOpen)
							wakeAt = std::min(wakeAt, nextFriends);
						cv.wait_until(lock, wakeAt);
					}
				}

				const auto finishNow = clock::now();
				switch (task) {
				case TaskKind::Chat: {
					GetRealmClient().PollAsyncPackets();
					realm::ChatChannelFeedResponsePayload feed {};
					std::string err;
					const bool feedOk = GetRealmClient().PollChatMessages(chId, lastMsgId, feed, err);
					realm::ChatChannelRosterNotifyPayload roster {};
					bool rosterOk = false;
					while (GetRealmClient().ConsumeChatRosterUpdate(roster)) {
						rosterOk = true;
					}
					std::lock_guard<std::mutex> lock(mtx);
					if (feedOk) {
						pending.hasChatFeed = true;
						pending.chatChannelName = chName;
						pending.chatFeed = feed;
					}
					if (rosterOk) {
						pending.hasRoster = true;
						pending.roster = roster;
					}
					nextChat = clock::now() + std::chrono::milliseconds(1000);
					break;
				}
				case TaskKind::Keepalive: {
					GetRealmClient().TickKeepalive();
					bool disc = false;
					std::string finalReason;
					bool resumeAttempted = false;
					bool sessionResumedNow = false;
					std::string resumeErr;
					if (!GetRealmClient().IsConnected() || !GetRealmClient().IsAuthenticated()) {
						const std::string disconnectReason = GetRealmClient().GetLastDisconnectError();
						bool resumed = false;
						if (GetRealmClient().CanResumeSession()) {
							resumeAttempted = true;
							resumed = GetRealmClient().TryResumeLobbySession(resumeErr);
						}
						if (resumed) {
							sessionResumedNow = true;
						} else {
							disc = true;
							finalReason = !disconnectReason.empty() ? disconnectReason : GetRealmClient().GetLastDisconnectError();
						}
					}
					const std::optional<uint32_t> pingOpt = GetRealmClient().GetPingMs();
					realm::ChatChannelRosterNotifyPayload roster {};
					bool rosterOk = false;
					while (GetRealmClient().ConsumeChatRosterUpdate(roster)) {
						rosterOk = true;
					}
					std::lock_guard<std::mutex> lock(mtx);
					pending.hasPingUpdate = true;
					pending.pingHasValue = pingOpt.has_value();
					pending.pingMs = pingOpt.has_value() ? *pingOpt : 0U;
					if (rosterOk) {
						pending.hasRoster = true;
						pending.roster = roster;
					}
					if (sessionResumedNow) {
						pending.sessionResumed = true;
					}
					if (disc) {
						pending.disconnected = true;
						pending.disconnectReason = std::move(finalReason);
						pending.resumeAttempted = resumeAttempted;
						pending.resumeErr = std::move(resumeErr);
					}
					nextKeepalive = clock::now() + std::chrono::milliseconds(1000);
					break;
				}
				case TaskKind::Stats: {
					realm::RealmStatsResponsePayload stats {};
					const bool ok = GetRealmClient().GetRealmStats(stats);
					std::lock_guard<std::mutex> lock(mtx);
					if (ok) {
						pending.hasRealmStats = true;
						pending.realmStats = stats;
					}
					nextStats = clock::now() + std::chrono::milliseconds(5000);
					break;
				}
				case TaskKind::Pings: {
					realm::ChatRosterPingsResponsePayload pings {};
					const bool ok = GetRealmClient().GetChatRosterPings(chId, pings);
					std::lock_guard<std::mutex> lock(mtx);
					if (ok) {
						pending.hasRosterPings = true;
						pending.rosterPingsChId = chId;
						pending.rosterPings = pings;
					}
					nextPings = clock::now() + std::chrono::milliseconds(8000);
					break;
				}
				case TaskKind::ActivePoll: {
					fetchedPollInitial = true;
					realm::PollActiveResponsePayload wire {};
					const bool ok = GetRealmClient().GetActivePoll(wire);
					std::lock_guard<std::mutex> lock(mtx);
					if (ok) {
						pending.hasActivePoll = true;
						pending.activePoll = wire;
					}
					nextPoll = clock::now() + std::chrono::milliseconds(30000);
					break;
				}
				case TaskKind::Friends: {
					if (friendsOpen) {
						realm::FriendListResponsePayload wire {};
						const bool ok = GetRealmClient().GetFriendsList(wire);
						std::lock_guard<std::mutex> lock(mtx);
						if (ok) {
							pending.hasFriends = true;
							pending.friends = wire;
						}
					}
					nextFriends = clock::now() + std::chrono::milliseconds(6000);
					break;
				}
				case TaskKind::ServerTime: {
					fetchedTimeInitial = true;
					realm::ServerTimeResponsePayload wire {};
					const bool ok = GetRealmClient().GetServerTime(wire);
					std::lock_guard<std::mutex> lock(mtx);
					if (ok) {
						pending.hasServerTime = true;
						pending.serverTime = wire;
					}
					nextServerTime = clock::now() + std::chrono::milliseconds(300000);
					break;
				}
				case TaskKind::None:
				default:
					(void)finishNow;
					break;
				}

				{
					std::lock_guard<std::mutex> lock(mtx);
					inRpc = false;
					cv.notify_all();
				}
			}
		}
	};

	LobbyAsyncPoller asyncPoller;

	LobbyTransitionRunner runInLobbyTransition = [&](const std::string &baseStatus, const std::function<void()> &workFn) {
		if (!workFn)
			return;
		asyncPoller.Pause();
		const uint32_t transStart = SDL_GetTicks();
		unsigned lastDots = renderTransitionFrame(baseStatus, transStart, transStart);
		std::atomic<bool> workDone { false };
		bool sawQuit = false;
		std::thread workThread([&]() {
			workFn();
			workDone.store(true, std::memory_order_release);
		});
		while (!workDone.load(std::memory_order_acquire)) {
			SDL_Event tev;
			while (SDL_PollEvent(&tev) != 0) {
				if (tev.type == SDL_QUIT) {
					sawQuit = true;
				} else if (tev.type == SDL_WINDOWEVENT
				    && (tev.window.event == SDL_WINDOWEVENT_RESIZED || tev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)) {
					int nextW = vpW;
					int nextH = vpH;
					queryLiveViewportSize(nextW, nextH);
					if (renderer != nullptr) {
						guard.ApplyLobbyViewport();
						vpW = nextW;
						vpH = nextH;
						layout = ComputeLobbyLayout(vpW, vpH);
					} else if (nextW != vpW || nextH != vpH) {
						acquireLobbyRenderResources(/*loadAssets=*/true);
					}
				}
			}
			lastDots = renderTransitionFrame(baseStatus, transStart, SDL_GetTicks());
			SDL_Delay(16);
		}
		workThread.join();
		asyncPoller.Resume();
		if (!sawQuit && state.shouldExit) {
			ArmRealmTransitionFadeOut(baseStatus, lastDots, 380u);
		}
		if (sawQuit) {
			SDL_Event quitEv {};
			quitEv.type = SDL_QUIT;
			SDL_PushEvent(&quitEv);
		}
	};

	renderLoadingLobbyOverlay(loadingStartTick);

	assets.Load(activeRenderer, state.selfPlayer.cls);
	renderLoadingLobbyOverlay(SDL_GetTicks());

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

	bool quitRequestedDuringWarmup = false;
	{
		std::atomic<bool> warmupDone { false };
		std::thread warmupThread([&]() {
			if (callbacks.OnRefreshGames) {
				RefreshLobbyGames(state, callbacks);
			}
			if (isClosedRealmLive) {
				GetRealmClient().TickKeepalive();
				syncLivePingToState();
				// A53: Fetch live connected server version once per session (cached in RealmClient across Lobby re-entries)
				if (!state.serverInfoFetchedInitial) {
					state.serverInfoFetchedInitial = true;
					std::string ver = GetRealmClient().GetCachedServerVersion();
					if (ver.empty()) {
						realm::ServerInfoResponsePayload infoResp {};
						if (GetRealmClient().GetServerInfo(infoResp)) {
							ver = GetRealmClient().GetCachedServerVersion();
						}
					}
					state.connectedServerVersion = std::move(ver);
				}
				SyncJoinLiveChannel(state, static_cast<uint8_t>(realm::RealmChatChannel::General));
				PollLiveActiveChannel(state);
				MergeInGameSessionInbox(state, state.activeChannel);
				PollLiveRealmStats(state);
				std::string pendingNotice;
				if (GetRealmClient().ConsumePendingLobbyNotice(pendingNotice) && !pendingNotice.empty()) {
					AppendMessage(state, state.activeChannel, LobbyMessageType::System, pendingNotice);
				}
			}
			warmupDone.store(true, std::memory_order_release);
		});

		while (!warmupDone.load(std::memory_order_acquire)) {
			SDL_Event ev;
			while (SDL_PollEvent(&ev) != 0) {
				if (ev.type == SDL_QUIT) {
					quitRequestedDuringWarmup = true;
					GetRealmClient().RequestCancelConnect();
				}
			}
			renderLoadingLobbyOverlay(SDL_GetTicks());
			SDL_Delay(33);
		}
		warmupThread.join();
	}
	if (quitRequestedDuringWarmup) {
		return LobbyExitReason::QuitApp;
	}
	LobbyHitRegions hit;

	int mouseX = -1;
	int mouseY = -1;
	SDL_GetMouseState(&mouseX, &mouseY);
	MapWindowToRendererCoords(mouseX, mouseY, vpW, vpH);

	// Classic Diablo menu fade-in from black (420ms) + smooth non-blocking transition text fade-out (255 -> 0),
	// starting AFTER assets, fonts, network join & Frame 0 warmup — returns to 0-GPU idle once alpha reaches 0.
	constexpr uint32_t kLobbyFadeInMs = 420u;
	uint32_t lobbyFadeInStartMs = 0u;
	bool fadeInActive = true;
	uint8_t fadeOverlayAlpha = 255;
	const std::string fadeTransitionStatus = lobbyEnterStatus;
	uint8_t fadeTransitionAlpha = 255;

	if (DrainPendingInputEvents()) {
		return LobbyExitReason::QuitApp;
	}

	// Initial frame so hit regions are populated and GPU/swapchain warms up while fully black (alpha = 255)
	state.lastRenderedServerTimeSec = ComputeDisplayServerSecOfDay(state);
	RenderLobbyFrame(
	    activeRenderer, fonts, diabloFonts, assets, layout, state, hit, mouseX, mouseY,
	    fadeOverlayAlpha, fadeTransitionStatus, loadingFinalDotCount, fadeTransitionAlpha,
	    /*present=*/false);
	presentLobbyFrame();
	int lastHoverTargetId = ComputeLobbyHoverTargetId(mouseX, mouseY, layout, state, hit);

	uint32_t lastTick = SDL_GetTicks();
	assets.ResetPlayback(lastTick);
	bool pollerStarted = false;
	bool needsRedraw = true;
	bool windowMinimized = (ghMainWnd != nullptr && (SDL_GetWindowFlags(ghMainWnd) & SDL_WINDOW_MINIMIZED) != 0);
	bool lastCaretVisible = (((lastTick - state.caretResetTick) / 530) % 2) == 0;

	auto stopAsyncPollerFast = [&](bool quitting) {
		GetRealmClient().RequestCancelConnect();
		asyncPoller.Stop();
		if (!quitting) {
			GetRealmClient().ClearCancelConnect();
		}
	};

	auto reloadRendererResources = [&](bool rendererRecreated) -> bool {
		// When the global SDL_Renderer was already destroyed externally (A3C-09),
		// SDL2 already freed all textures owned by it — detach handles instead of
		// calling SDL_DestroyTexture on stale pointers.
		const bool deadGlobalRenderer = rendererRecreated
		    && (swGuard.swRenderer == nullptr || activeRenderer != swGuard.swRenderer);
		if (deadGlobalRenderer) {
			detachLobbyRenderResources();
		} else {
			destroyLobbyRenderResources();
		}
		if (rendererRecreated) {
			guard.active = false;
			guard.CaptureFromRenderer(renderer);
		} else {
			guard.Suspend();
			guard.CaptureFromRenderer(renderer);
		}
		EnsureLobbyUiCursor();
		guard.Resume();
		if (!acquireLobbyRenderResources(/*loadAssets=*/true)) {
			return false;
		}
		assets.ResetPlayback(SDL_GetTicks());
		needsRedraw = true;
		return true;
	};

	LobbyGamepadStickRepeater leftStickRepeater;
	LobbyGamepadStickRepeater dpadRepeater;
	float rightStickYNorm = 0.0f;
	uint32_t nextRightStickScrollMs = 0u;

	auto getTextInputRectForFocus = [&](LobbyFocusField f, SDL_Rect &outRect) -> bool {
		switch (f) {
		case LobbyFocusField::ChatInput:
			outRect = layout.chatInputRect;
			return true;
		case LobbyFocusField::ChannelsCustomInput:
			outRect = hit.chCustomInputRect;
			return true;
		case LobbyFocusField::CreateNameInput:
			outRect = hit.cgNameInputRect;
			return true;
		case LobbyFocusField::CreatePassInput:
			outRect = hit.cgPassInputRect;
			return true;
		case LobbyFocusField::CreateLevelDiffInput:
			outRect = hit.cgLevelDiffInputRect;
			return true;
		case LobbyFocusField::JoinFilterInput:
			outRect = hit.joinFilterInputRect;
			return true;
		case LobbyFocusField::JoinPassInput:
			outRect = hit.joinPassInputRect;
			return true;
		case LobbyFocusField::FeedbackInput:
			outRect = hit.fbInputRect;
			return true;
		case LobbyFocusField::FriendsAddInput:
			outRect = hit.friendsAddInputRect;
			return true;
		case LobbyFocusField::None:
		default:
			return false;
		}
	};

	auto dispatchGamepadAction = [&](LobbyGamepadAction action) {
		if (action == LobbyGamepadAction::None)
			return;
		const LobbyListViewportMetrics metrics = BuildLobbyListViewportMetrics(hit);
		const LobbyGamepadDispatchResult res = HandleLobbyGamepadActionInternal(
		    action, state, callbacks, metrics, runInLobbyTransition);
		if (res.startTextInput) {
			SDL_Rect inputRect {};
			if (getTextInputRectForFocus(state.focus, inputRect) && inputRect.w > 0 && inputRect.h > 0) {
				SDL_SetTextInputRect(&inputRect);
			}
			SDL_StartTextInput();
		} else if (res.stopTextInput) {
			SDL_StopTextInput();
		}
		if (res.handled) {
			needsRedraw = true;
		}
	};

	auto mapControllerButtonToAction = [](ControllerButton btn) -> LobbyGamepadAction {
		switch (TranslateTo(GamepadType, btn)) {
		case ControllerButton_BUTTON_DPAD_UP:
			return LobbyGamepadAction::NavUp;
		case ControllerButton_BUTTON_DPAD_DOWN:
			return LobbyGamepadAction::NavDown;
		case ControllerButton_BUTTON_DPAD_LEFT:
			return LobbyGamepadAction::NavLeft;
		case ControllerButton_BUTTON_DPAD_RIGHT:
			return LobbyGamepadAction::NavRight;
		case ControllerButton_BUTTON_A:
			return LobbyGamepadAction::ConfirmA;
		case ControllerButton_BUTTON_B:
			return LobbyGamepadAction::CancelB;
		case ControllerButton_BUTTON_X:
			return LobbyGamepadAction::ActionX;
		case ControllerButton_BUTTON_Y:
			return LobbyGamepadAction::ActionY;
		case ControllerButton_BUTTON_LEFTSHOULDER:
			return LobbyGamepadAction::ShoulderLB;
		case ControllerButton_BUTTON_RIGHTSHOULDER:
			return LobbyGamepadAction::ShoulderRB;
		case ControllerButton_BUTTON_START:
			return LobbyGamepadAction::StartConfirm;
		case ControllerButton_BUTTON_BACK:
			return LobbyGamepadAction::BackShortcut;
		default:
			return LobbyGamepadAction::None;
		}
	};

	auto mapSdlButtonToControllerButton = [](Uint8 sdlBtn) -> ControllerButton {
		switch (sdlBtn) {
		case SDL_CONTROLLER_BUTTON_A:
			return ControllerButton_BUTTON_A;
		case SDL_CONTROLLER_BUTTON_B:
			return ControllerButton_BUTTON_B;
		case SDL_CONTROLLER_BUTTON_X:
			return ControllerButton_BUTTON_X;
		case SDL_CONTROLLER_BUTTON_Y:
			return ControllerButton_BUTTON_Y;
		case SDL_CONTROLLER_BUTTON_BACK:
			return ControllerButton_BUTTON_BACK;
		case SDL_CONTROLLER_BUTTON_START:
			return ControllerButton_BUTTON_START;
		case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:
			return ControllerButton_BUTTON_LEFTSHOULDER;
		case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:
			return ControllerButton_BUTTON_RIGHTSHOULDER;
		case SDL_CONTROLLER_BUTTON_DPAD_UP:
			return ControllerButton_BUTTON_DPAD_UP;
		case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
			return ControllerButton_BUTTON_DPAD_DOWN;
		case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
			return ControllerButton_BUTTON_DPAD_LEFT;
		case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
			return ControllerButton_BUTTON_DPAD_RIGHT;
		default:
			return ControllerButton_NONE;
		}
	};

	while (!state.shouldExit) {
		const float targetSlidePre = (state.activeDrawer != LobbyDrawerType::None) ? 1.0f : 0.0f;
		const bool animatingDrawer = std::fabs(state.drawerSlideProgress - targetSlidePre) > 0.001f;
		const bool gamepadHeld = (leftStickRepeater.heldDir != LobbyGamepadAction::None)
		    || (dpadRepeater.heldDir != LobbyGamepadAction::None)
		    || (std::fabs(rightStickYNorm) >= 0.45f);

		SDL_Event ev;
		bool hadEvent = false;
		if (!needsRedraw && !animatingDrawer && !fadeInActive) {
			uint32_t waitMs = windowMinimized ? 100u : 40u;
			if (gamepadHeld) {
				waitMs = std::min<uint32_t>(waitMs, 20u);
			}
			if (music_is_lobby_fading()) {
				waitMs = std::min<uint32_t>(waitMs, 33u);
			}
			if (!windowMinimized && assets.HasAnimatedAssets()) {
				const uint32_t nowPre = SDL_GetTicks();
				const uint32_t nextWakeMs = assets.TimeUntilNextFrameMs(nowPre);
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
				stopAsyncPollerFast(/*quitting=*/true);
				lobbyMusic.exitReason = LobbyExitReason::QuitApp;
				music_save_lobby_position();
				music_stop();
				diablo_quit(0);
				return LobbyExitReason::QuitApp;

			case SDL_RENDER_TARGETS_RESET:
			case SDL_RENDER_DEVICE_RESET:
				if (!reloadRendererResources(/*rendererRecreated=*/false)) {
					stopAsyncPollerFast(/*quitting=*/false);
					DrainPendingInputEvents();
					return LobbyExitReason::CharacterSelect;
				}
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
				case SDL_WINDOWEVENT_RESIZED: {
					int nextW = vpW;
					int nextH = vpH;
					queryLiveViewportSize(nextW, nextH);
					if (renderer != nullptr) {
						guard.ApplyLobbyViewport();
						vpW = nextW;
						vpH = nextH;
						layout = ComputeLobbyLayout(vpW, vpH);
					} else if (nextW != vpW || nextH != vpH) {
						if (!acquireLobbyRenderResources(/*loadAssets=*/true)) {
							stopAsyncPollerFast(/*quitting=*/false);
							DrainPendingInputEvents();
							return LobbyExitReason::CharacterSelect;
						}
					}
					needsRedraw = true;
					break;
				}
				default:
					break;
				}
				break;

			case SDL_MOUSEMOTION: {
				int nx = ev.motion.x;
				int ny = ev.motion.y;
				MapWindowToRendererCoords(nx, ny, vpW, vpH);
				if ((ev.motion.state & SDL_BUTTON_LMASK) == 0) {
					state.draggingInputSel = false;
					state.dragSelectAllOnNoDrag = false;
					if (state.chatSelDragging) {
						state.chatSelDragging = false;
						state.pendingSenderClick.clear();
					}
				}
				if (nx != mouseX || ny != mouseY) {
					mouseX = nx;
					mouseY = ny;
					if (state.draggingInputSel && state.focus == state.dragFocusField) {
						if (state.dragFocusField == LobbyFocusField::FeedbackInput) {
							const size_t curIdx = HitTestMultilineInputIndex(fonts, hit.fbInputInnerRect, hit.fbLineHeight,
							    state.feedbackText, layout.fsUi, mouseX, mouseY);
							state.inputSelAnchor = std::min(state.dragAnchorIndex, state.feedbackText.size());
							state.inputCaret = curIdx;
							const size_t lo = std::min(state.inputSelAnchor, state.inputCaret);
							const size_t hi = std::max(state.inputSelAnchor, state.inputCaret);
							state.inputAllSelected = (!state.feedbackText.empty() && lo == 0 && hi == state.feedbackText.size());
							state.caretResetTick = SDL_GetTicks();
						} else {
							SDL_Rect fieldRect {};
							const std::string *fieldText = nullptr;
							int fieldFs = layout.fsUi;
							bool fieldMasked = false;
							std::string fieldPrefix;
							if (GetSingleLineInputGeometry(state.dragFocusField, layout, hit, state, fieldRect, fieldText, fieldFs, fieldMasked, &fieldPrefix)
							    && fieldText != nullptr) {
								if (!state.dragSelectAllOnNoDrag || std::abs(mouseX - state.dragStartX) >= 4) {
									state.dragSelectAllOnNoDrag = false;
									const size_t curIdx = HitTestSingleLineInputIndex(fonts, fieldRect, *fieldText, fieldFs, fieldMasked, state.inputCaret, mouseX, fieldPrefix);
									state.inputSelAnchor = std::min(state.dragAnchorIndex, fieldText->size());
									state.inputCaret = curIdx;
									const size_t lo = std::min(state.inputSelAnchor, state.inputCaret);
									const size_t hi = std::max(state.inputSelAnchor, state.inputCaret);
									state.inputAllSelected = (!fieldText->empty() && lo == 0 && hi == fieldText->size());
									state.caretResetTick = SDL_GetTicks();
								}
							}
						}
					} else if (state.chatSelDragging) {
						if (state.chatSelDragged
						    || std::abs(mouseX - state.chatSelDragStartX) >= 4
						    || std::abs(mouseY - state.chatSelDragStartY) >= 4) {
							state.chatSelDragged = true;
							state.pendingSenderClick.clear();
							size_t curMsg = 0;
							size_t curChar = 0;
							if (HitTestChatLogPos(fonts, hit, mouseX, mouseY, curMsg, curChar)) {
								state.chatSelFocusMsg = curMsg;
								state.chatSelFocusChar = curChar;
								state.chatSelChannel = state.activeChannel;
								state.chatSelActive = (state.chatSelAnchorMsg != curMsg || state.chatSelAnchorChar != curChar);
							}
						}
					}
					const int curHoverId = ComputeLobbyHoverTargetId(mouseX, mouseY, layout, state, hit);
					if (curHoverId != lastHoverTargetId) {
						if (curHoverId != 0 && !fadeInActive && !state.draggingInputSel && !state.chatSelDragging) {
							PlayLobbySfx(IS_TITLEMOV);
						}
						lastHoverTargetId = curHoverId;
					}
					needsRedraw = true;
				}
				break;
			}

			case SDL_MOUSEBUTTONUP:
				if (ev.button.button == SDL_BUTTON_LEFT) {
					state.draggingInputSel = false;
					state.dragSelectAllOnNoDrag = false;
					if (state.chatSelDragging) {
						const bool didDrag = state.chatSelDragged;
						const std::string pendingSender = state.pendingSenderClick;
						state.chatSelDragging = false;
						state.pendingSenderClick.clear();
						if (!didDrag) {
							if (!pendingSender.empty()) {
								PlayLobbySfx(IS_TITLSLCT);
								PrefillWhisper(state, pendingSender);
								ClearChatSelection(state);
							} else {
								ClearChatSelection(state);
							}
							needsRedraw = true;
						}
					}
				}
				break;

			case SDL_MOUSEBUTTONDOWN:
				if (ev.button.button == SDL_BUTTON_LEFT) {
					mouseX = ev.button.x;
					mouseY = ev.button.y;
					MapWindowToRendererCoords(mouseX, mouseY, vpW, vpH);
					HandleMouseClick(mouseX, mouseY, ev.button.clicks, fonts, layout, state, hit, callbacks, runInLobbyTransition);
					if (state.focus != LobbyFocusField::None) {
						SDL_Rect inputRect {};
						if (getTextInputRectForFocus(state.focus, inputRect) && inputRect.w > 0 && inputRect.h > 0) {
							SDL_SetTextInputRect(&inputRect);
						}
						SDL_StartTextInput();
					}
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
							if (state.chatSelActive) {
								const std::string chatSel = ExtractSelectedChatText(state, hit);
								if (!chatSel.empty()) {
									SDL_SetClipboardText(chatSel.c_str());
									copied = true;
								}
							}
							if (!copied) {
								for (const ChatMsgHit &cm : hit.chatMessages) {
									if (PointInRect(mouseX, mouseY, cm.rect) && !cm.text.empty()) {
										SDL_SetClipboardText(cm.text.c_str());
										copied = true;
										break;
									}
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
				HandleKeyDown(ev.key, state, hit, callbacks, runInLobbyTransition);
				needsRedraw = true;
				break;

			case SDL_CONTROLLERDEVICEADDED:
			case SDL_CONTROLLERDEVICEREMOVED:
			case SDL_JOYDEVICEADDED:
			case SDL_JOYDEVICEREMOVED:
				HandleControllerAddedOrRemovedEvent(ev);
				if (ev.type == SDL_CONTROLLERDEVICEREMOVED || ev.type == SDL_JOYDEVICEREMOVED) {
					leftStickRepeater.Reset();
					dpadRepeater.Reset();
					rightStickYNorm = 0.0f;
				}
				break;

			case SDL_CONTROLLERBUTTONDOWN:
			case SDL_CONTROLLERBUTTONUP:
			case SDL_JOYBUTTONDOWN:
			case SDL_JOYBUTTONUP:
			case SDL_JOYHATMOTION: {
				UnlockControllerState(ev);
				bool dispatchedFromCtrl = false;
				for (const ControllerButtonEvent ctrlEv : ToControllerButtonEvents(ev)) {
					if (ctrlEv.button == ControllerButton_NONE || ctrlEv.button == ControllerButton_IGNORE)
						continue;
					DetectInputMethod(ev, ctrlEv);
					const LobbyGamepadAction act = mapControllerButtonToAction(ctrlEv.button);
					if (act == LobbyGamepadAction::None)
						continue;
					dispatchedFromCtrl = true;
					if (act == LobbyGamepadAction::NavUp || act == LobbyGamepadAction::NavDown
					    || act == LobbyGamepadAction::NavLeft || act == LobbyGamepadAction::NavRight) {
						if (!ctrlEv.up) {
							dpadRepeater.heldDir = act;
							dpadRepeater.nextRepeatTickMs = frameStart + LobbyGamepadStickRepeater::kInitialRepeatDelayMs;
							dispatchGamepadAction(act);
						} else if (dpadRepeater.heldDir == act) {
							dpadRepeater.Reset();
						}
					} else if (!ctrlEv.up) {
						dispatchGamepadAction(act);
					}
				}
				if (!dispatchedFromCtrl && (ev.type == SDL_CONTROLLERBUTTONDOWN || ev.type == SDL_CONTROLLERBUTTONUP)) {
					const ControllerButton rawBtn = mapSdlButtonToControllerButton(ev.cbutton.button);
					const LobbyGamepadAction act = mapControllerButtonToAction(rawBtn);
					if (act != LobbyGamepadAction::None) {
						if (act == LobbyGamepadAction::NavUp || act == LobbyGamepadAction::NavDown
						    || act == LobbyGamepadAction::NavLeft || act == LobbyGamepadAction::NavRight) {
							if (ev.type == SDL_CONTROLLERBUTTONDOWN) {
								dpadRepeater.heldDir = act;
								dpadRepeater.nextRepeatTickMs = frameStart + LobbyGamepadStickRepeater::kInitialRepeatDelayMs;
								dispatchGamepadAction(act);
							} else if (dpadRepeater.heldDir == act) {
								dpadRepeater.Reset();
							}
						} else if (ev.type == SDL_CONTROLLERBUTTONDOWN) {
							dispatchGamepadAction(act);
						}
					}
				}
				break;
			}

			case SDL_CONTROLLERAXISMOTION: {
				UnlockControllerState(ev);
				ProcessControllerMotion(ev);
				const float normVal = std::clamp(static_cast<float>(ev.caxis.value) / 32767.0f, -1.0f, 1.0f);
				if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) {
					const LobbyGamepadAction edge = leftStickRepeater.UpdateAxis(
					    normVal, leftStickRepeater.rawY, sgOptions.Controller.fDeadzone, frameStart);
					dispatchGamepadAction(edge);
				} else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
					const LobbyGamepadAction edge = leftStickRepeater.UpdateAxis(
					    leftStickRepeater.rawX, normVal, sgOptions.Controller.fDeadzone, frameStart);
					dispatchGamepadAction(edge);
				} else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_RIGHTY) {
					rightStickYNorm = normVal;
				}
				break;
			}

			case SDL_JOYAXISMOTION: {
				UnlockControllerState(ev);
				ProcessControllerMotion(ev);
				// ProcessControllerMotion updates leftStickX (+right) and leftStickY (+up, so invert for +down).
				const LobbyGamepadAction edge = leftStickRepeater.UpdateAxis(
				    leftStickX, -leftStickY, sgOptions.Controller.fDeadzone, frameStart);
				dispatchGamepadAction(edge);
				rightStickYNorm = -rightStickY;
				break;
			}

			default:
				break;
			}
			hadEvent = (SDL_PollEvent(&ev) != 0);
		}

		// Poll stick & D-pad repeat cooldowns cleanly between SDL events
		if (!state.shouldExit) {
			dispatchGamepadAction(leftStickRepeater.PollRepeat(frameStart));
			dispatchGamepadAction(dpadRepeater.PollRepeat(frameStart));
			if (std::fabs(rightStickYNorm) >= 0.45f && frameStart >= nextRightStickScrollMs) {
				nextRightStickScrollMs = frameStart + 60u;
				const int scrollStep = (rightStickYNorm > 0.0f) ? 36 : -36;
				if (state.activeDrawer == LobbyDrawerType::None) {
					const int maxS = std::max(0, hit.chatContentHeight - hit.chatViewHeight);
					state.chatScrollOffset = ClampInt(state.chatScrollOffset + scrollStep, 0, maxS);
					state.chatPinnedToBottom = (state.chatScrollOffset >= maxS);
					needsRedraw = true;
				} else if (state.activeDrawer == LobbyDrawerType::Join) {
					const int maxS = std::max(0, hit.joinContentHeight - hit.joinViewHeight);
					state.joinTableScrollOffset = ClampInt(state.joinTableScrollOffset + scrollStep, 0, maxS);
					needsRedraw = true;
				} else if (state.activeDrawer == LobbyDrawerType::Friends) {
					const int maxS = std::max(0, hit.friendsContentHeight - hit.friendsViewHeight);
					state.friendsScrollOffset = ClampInt(state.friendsScrollOffset + scrollStep, 0, maxS);
					needsRedraw = true;
				}
			}
		}

		// A54 High-Ping Polling Audit Fix: Start non-blocking background LobbyAsyncPoller once fade-in completes
		// so periodic chat/stats/roster-pings/poll/friends/time/keepalive RPCs NEVER stall the SDL UI thread on 150-250ms links.
		if (isClosedRealmLive && !fadeInActive && !state.shouldExit) {
			const auto activeChIt = state.channels.find(state.activeChannel);
			const uint8_t curChId = (activeChIt != state.channels.end())
			    ? activeChIt->second.channelId
			    : static_cast<uint8_t>(realm::RealmChatChannel::General);
			const uint64_t curLastMsgId = (activeChIt != state.channels.end()) ? activeChIt->second.lastMessageId : 0U;
			if (!pollerStarted) {
				asyncPoller.Start(curChId, state.activeChannel, curLastMsgId);
				pollerStarted = true;
			}
			asyncPoller.SyncContext(curChId, state.activeChannel, curLastMsgId, state.activeDrawer == LobbyDrawerType::Friends);

			LobbyAsyncPoller::PendingUpdates updates {};
			if (asyncPoller.TakePending(updates)) {
				if (updates.hasChatFeed) {
					if (AppendLiveFeedMessages(state, updates.chatChannelName, updates.chatFeed, false)) {
						needsRedraw = true;
					}
				}
				if (updates.hasRoster) {
					if (ApplyRosterPayloadToState(state, updates.roster)) {
						needsRedraw = true;
					}
				}
				if (updates.hasRealmStats) {
					if (ApplyLiveRealmStats(state, updates.realmStats)) {
						needsRedraw = true;
					}
				}
				if (updates.hasRosterPings) {
					if (ApplyLiveRosterPings(state, updates.rosterPingsChId, updates.rosterPings)) {
						needsRedraw = true;
					}
				}
				if (updates.hasActivePoll) {
					state.pollFetchedInitial = true;
					if (ApplyLiveActivePoll(state, updates.activePoll)) {
						needsRedraw = true;
					}
				}
				if (updates.hasFriends) {
					if (ApplyLiveFriendsList(state, updates.friends)) {
						needsRedraw = true;
					}
				}
				if (updates.hasServerTime) {
					state.serverTimeFetchedInitial = true;
					ApplyLiveServerTime(state, updates.serverTime);
					state.lastRenderedServerTimeSec = -1;
					needsRedraw = true;
				}
				if (updates.hasPingUpdate) {
					if (state.hasPingMs != updates.pingHasValue || state.pingMs != updates.pingMs) {
						state.hasPingMs = updates.pingHasValue;
						state.pingMs = updates.pingMs;
						needsRedraw = true;
					}
				}
				if (updates.sessionResumed && !updates.disconnected) {
					asyncPoller.Pause();
					SyncJoinLiveChannel(state, curChId);
					PollLiveActiveChannel(state);
					const auto refreshedIt = state.channels.find(state.activeChannel);
					const uint8_t refreshedChId = (refreshedIt != state.channels.end())
					    ? refreshedIt->second.channelId
					    : curChId;
					const uint64_t refreshedLastId = (refreshedIt != state.channels.end())
					    ? refreshedIt->second.lastMessageId
					    : curLastMsgId;
					asyncPoller.SyncContext(refreshedChId, state.activeChannel, refreshedLastId, state.activeDrawer == LobbyDrawerType::Friends);
					asyncPoller.Resume();
					needsRedraw = true;
				}
				if (updates.disconnected) {
					RealmTraceLog("[LOBBY_DISCONNECT] reason=%s resumeAttempted=%d resumeErr=%s connected=%d auth=%d",
					    updates.disconnectReason.empty() ? "unknown" : updates.disconnectReason.c_str(),
					    updates.resumeAttempted ? 1 : 0,
					    updates.resumeErr.empty() ? "none" : updates.resumeErr.c_str(),
					    GetRealmClient().IsConnected() ? 1 : 0,
					    GetRealmClient().IsAuthenticated() ? 1 : 0);
					state.exitReason = LobbyExitReason::Disconnected;
					state.shouldExit = true;
				}
			}
		}

		// Handle Game Settings button cleanly: destroy all renderer-owned Lobby textures/fonts/GIFs
		// BEFORE UiSettingsMenu() so ResizeWindow()/ReinitializeRenderer() can never cause SDL2
		// double-frees or Win32 pointer-reuse false negatives, then unconditionally rebuild against
		// the live hardware or software renderer and drain queued inputs.
		if (state.openSettingsRequested) {
			state.openSettingsRequested = false;
			asyncPoller.Pause();
			music_save_lobby_position();
			destroyLobbyRenderResources();
			guard.Suspend();
			UiSettingsMenu();
			if (ghMainWnd == nullptr) {
				stopAsyncPollerFast(/*quitting=*/false);
				DrainPendingInputEvents();
				return LobbyExitReason::CharacterSelect;
			}
			guard.CaptureFromRenderer(renderer);
			EnsureLobbyUiCursor();
			guard.Resume();
			if (!acquireLobbyRenderResources(/*loadAssets=*/true)) {
				stopAsyncPollerFast(/*quitting=*/false);
				DrainPendingInputEvents();
				return LobbyExitReason::CharacterSelect;
			}
			lobbyMusic.SyncAfterSettings();
			if (DrainPendingInputEvents()) {
				stopAsyncPollerFast(/*quitting=*/true);
				lobbyMusic.exitReason = LobbyExitReason::QuitApp;
				music_save_lobby_position();
				music_stop();
				diablo_quit(0);
				return LobbyExitReason::QuitApp;
			}
			SDL_GetMouseState(&mouseX, &mouseY);
			MapWindowToRendererCoords(mouseX, mouseY, vpW, vpH);
			lastTick = SDL_GetTicks();
			assets.ResetPlayback(lastTick);
			windowMinimized = (ghMainWnd != nullptr && (SDL_GetWindowFlags(ghMainWnd) & SDL_WINDOW_MINIMIZED) != 0);
			asyncPoller.Resume();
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

		// Detect any external renderer generation / hardware<->software transition and rebuild cleanly
		const bool rendererMismatch = (GetRendererGeneration() != lastRendererGen)
		    || (renderer != nullptr && activeRenderer != renderer)
		    || (renderer == nullptr && activeRenderer != swGuard.swRenderer);
		if (rendererMismatch) {
			if (!reloadRendererResources(/*rendererRecreated=*/true)) {
				stopAsyncPollerFast(/*quitting=*/false);
				DrainPendingInputEvents();
				return LobbyExitReason::CharacterSelect;
			}
			DrainPendingInputEvents();
		}

		// Keep viewport dimensions synced if window size changed externally
		int curW = vpW;
		int curH = vpH;
		queryLiveViewportSize(curW, curH);
		if (curW > 0 && curH > 0 && (curW != vpW || curH != vpH)) {
			if (renderer != nullptr) {
				guard.ApplyLobbyViewport();
				vpW = curW;
				vpH = curH;
				layout = ComputeLobbyLayout(vpW, vpH);
				needsRedraw = true;
			} else {
				if (!acquireLobbyRenderResources(/*loadAssets=*/true)) {
					stopAsyncPollerFast(/*quitting=*/false);
					DrainPendingInputEvents();
					return LobbyExitReason::CharacterSelect;
				}
				needsRedraw = true;
			}
		}

		// Classic Diablo menu fade-in ramp (420ms from pure black -> 0) + smooth quadratic ease-out text dissolve
		// (strictly non-blocking, never stalls input, returns to 0-GPU idle once alpha reaches 0)
		if (fadeInActive) {
			if (lobbyFadeInStartMs == 0u) {
				lobbyFadeInStartMs = frameStart;
				fadeOverlayAlpha = 255;
				fadeTransitionAlpha = 255;
			} else {
				const uint32_t fadeElapsed = frameStart - lobbyFadeInStartMs;
				if (fadeElapsed >= kLobbyFadeInMs) {
					fadeOverlayAlpha = 0;
					fadeTransitionAlpha = 0;
					fadeInActive = false;
				} else {
					const float t = static_cast<float>(fadeElapsed) / static_cast<float>(kLobbyFadeInMs);
					const float rem = 1.0f - t;
					fadeOverlayAlpha = static_cast<uint8_t>(255u - (fadeElapsed * 255u) / kLobbyFadeInMs);
					fadeTransitionAlpha = static_cast<uint8_t>(ClampRound(255.0f * rem * rem, 0, 255));
				}
			}
			needsRedraw = true;
		}

		// Task A48: Dirty-driven redraw ONLY when the displayed Server Time second changes
		if (!windowMinimized) {
			const int64_t curServerSec = ComputeDisplayServerSecOfDay(state);
			if (curServerSec != state.lastRenderedServerTimeSec) {
				state.lastRenderedServerTimeSec = curServerSec;
				needsRedraw = true;
			}
		}

		if (needsRedraw && !windowMinimized && vpW > 0 && vpH > 0 && activeRenderer != nullptr) {
			state.lastRenderedServerTimeSec = ComputeDisplayServerSecOfDay(state);
			RenderLobbyFrame(
			    activeRenderer, fonts, diabloFonts, assets, layout, state, hit, mouseX, mouseY,
			    fadeOverlayAlpha, fadeTransitionStatus, loadingFinalDotCount, fadeTransitionAlpha,
			    /*present=*/false);
			presentLobbyFrame();
			lastHoverTargetId = ComputeLobbyHoverTargetId(mouseX, mouseY, layout, state, hit);
			needsRedraw = false;
			if (animatingDrawer || fadeInActive) {
				const uint32_t frameMs = SDL_GetTicks() - frameStart;
				if (frameMs < 16)
					SDL_Delay(16 - frameMs);
			}
		}
	}

	stopAsyncPollerFast(/*quitting=*/state.exitReason == LobbyExitReason::QuitApp);
	DrainPendingInputEvents();
	lobbyMusic.exitReason = state.exitReason;
	return state.exitReason;
}

namespace {

struct PendingTransitionFadeOutState {
	bool active = false;
	std::string baseText;
	unsigned dotCount = 3u;
	uint32_t startTick = 0u;
	uint32_t durationMs = 400u;
	SDL_Renderer *cachedRenderer = nullptr;
	uint64_t cachedRendererGen = 0u;
	LobbyFontCache fallbackFonts;
	DiabloFontCache diabloFonts;

	void ReleaseFonts() noexcept
	{
		diabloFonts.Clear();
		fallbackFonts.Clear();
		cachedRenderer = nullptr;
		cachedRendererGen = 0u;
	}
};

PendingTransitionFadeOutState gPendingTransitionFade;

} // namespace

void ArmRealmTransitionFadeOut(const std::string &baseStatusText, unsigned dotCount, uint32_t durationMs)
{
	if (baseStatusText.empty() || durationMs == 0u) {
		ClearRealmTransitionFadeOut();
		return;
	}
	gPendingTransitionFade.active = true;
	gPendingTransitionFade.baseText = baseStatusText;
	gPendingTransitionFade.dotCount = static_cast<unsigned>(ClampInt(static_cast<int>(dotCount), 1, 3));
	gPendingTransitionFade.startTick = SDL_GetTicks();
	gPendingTransitionFade.durationMs = ClampInt(static_cast<int>(durationMs), 250, 600);
}

void ClearRealmTransitionFadeOut() noexcept
{
	gPendingTransitionFade.active = false;
	gPendingTransitionFade.baseText.clear();
	gPendingTransitionFade.ReleaseFonts();
}

void RenderRealmTransitionFadeOutOverlay(SDL_Renderer *r)
{
	if (!gPendingTransitionFade.active)
		return;
	if (r == nullptr) {
		ClearRealmTransitionFadeOut();
		return;
	}

	const uint32_t elapsed = SDL_GetTicks() - gPendingTransitionFade.startTick;
	if (elapsed >= gPendingTransitionFade.durationMs) {
		ClearRealmTransitionFadeOut();
		return;
	}

	const uint64_t liveRendererGen = GetRendererGeneration();
	if (gPendingTransitionFade.cachedRenderer != r || gPendingTransitionFade.cachedRendererGen != liveRendererGen) {
		gPendingTransitionFade.ReleaseFonts();
		gPendingTransitionFade.fallbackFonts.Init(r);
		gPendingTransitionFade.diabloFonts.Init(r, /*allowPaletteMutation=*/false);
		gPendingTransitionFade.cachedRenderer = r;
		gPendingTransitionFade.cachedRendererGen = liveRendererGen;
	}

	const float t = static_cast<float>(elapsed) / static_cast<float>(gPendingTransitionFade.durationMs);
	const float rem = 1.0f - t;
	const uint8_t alpha = static_cast<uint8_t>(ClampRound(255.0f * rem * rem, 0, 255));
	if (alpha == 0) {
		ClearRealmTransitionFadeOut();
		return;
	}

	int vpW = 1280;
	int vpH = 720;
	SDL_GetRendererOutputSize(r, &vpW, &vpH);

	TransitionViewportGuard guard(r);
	SDL_SetRenderTarget(r, nullptr);
	SDL_RenderSetClipRect(r, nullptr);
	gPendingTransitionFade.diabloFonts.DrawTransitionStatus(
	    gPendingTransitionFade.fallbackFonts,
	    vpW,
	    vpH,
	    gPendingTransitionFade.baseText,
	    gPendingTransitionFade.dotCount,
	    alpha);
}

bool RunRealmTransitionOverlay(
    const std::string &baseStatusText,
    const std::function<void()> &workFn,
    const std::function<void()> &onCancel,
    const std::string &subtitleText,
    bool fadeOutOnSuccess,
    const std::function<std::string()> &dynamicStatusFn)
{
	ClearRealmTransitionFadeOut();
	if (!workFn)
		return true;

	if (renderer == nullptr) {
		workFn();
		return true;
	}

	RendererStateGuard guard(renderer);

	LobbyFontCache fonts;
	fonts.Init(renderer);

	DiabloFontCache diabloFonts;
	diabloFonts.Init(renderer);

	int vpW = 1280;
	int vpH = 720;
	SDL_GetRendererOutputSize(renderer, &vpW, &vpH);

	const uint32_t startTick = SDL_GetTicks();
	unsigned lastDotCount = 1u;
	bool cancelTriggered = false;
	std::string lastShownStatus = baseStatusText;
	auto drawFrame = [&](uint32_t nowTick) {
		const unsigned dotCount = ((nowTick - startTick) / 350U) % 3U + 1U;
		lastDotCount = dotCount;
		if (!cancelTriggered && dynamicStatusFn) {
			std::string dyn = dynamicStatusFn();
			if (!dyn.empty()) {
				lastShownStatus = std::move(dyn);
			}
		}
		const std::string shownStatus = cancelTriggered ? std::string("Closing Portal") : lastShownStatus;
		const std::string &shownSub = cancelTriggered ? std::string() : subtitleText;
		SDL_SetRenderTarget(renderer, nullptr);
		SDL_RenderSetClipRect(renderer, nullptr);
		SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
		SDL_RenderClear(renderer);
		diabloFonts.DrawTransitionStatus(fonts, vpW, vpH, shownStatus, dotCount, 255, shownSub);
		SDL_RenderPresent(renderer);
	};

	drawFrame(startTick);

	std::atomic<bool> workDone { false };
	bool quitRequested = false;
	std::thread worker([&]() {
		workFn();
		workDone.store(true, std::memory_order_release);
	});

	while (!workDone.load(std::memory_order_acquire)) {
		SDL_Event ev;
		while (SDL_PollEvent(&ev) != 0) {
			if (ev.type == SDL_QUIT) {
				quitRequested = true;
				if (onCancel && !cancelTriggered) {
					cancelTriggered = true;
					onCancel();
				}
			} else if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE && ev.key.repeat == 0) {
				if (onCancel && !cancelTriggered) {
					cancelTriggered = true;
					onCancel();
				}
			} else if (ev.type == SDL_CONTROLLERDEVICEADDED || ev.type == SDL_CONTROLLERDEVICEREMOVED
			    || ev.type == SDL_JOYDEVICEADDED || ev.type == SDL_JOYDEVICEREMOVED) {
				HandleControllerAddedOrRemovedEvent(ev);
			} else if (ev.type == SDL_CONTROLLERBUTTONDOWN) {
				if (ev.cbutton.button == SDL_CONTROLLER_BUTTON_B || ev.cbutton.button == SDL_CONTROLLER_BUTTON_BACK) {
					if (onCancel && !cancelTriggered) {
						cancelTriggered = true;
						onCancel();
					}
				}
			} else if (ev.type == SDL_WINDOWEVENT
			    && (ev.window.event == SDL_WINDOWEVENT_RESIZED || ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)) {
				SDL_GetRendererOutputSize(renderer, &vpW, &vpH);
			}
		}
		drawFrame(SDL_GetTicks());
		SDL_Delay(16);
	}

	worker.join();

	if (quitRequested) {
		SDL_Event quitEv {};
		quitEv.type = SDL_QUIT;
		SDL_PushEvent(&quitEv);
		return false;
	}
	if (!cancelTriggered && fadeOutOnSuccess) {
		ArmRealmTransitionFadeOut(lastShownStatus, lastDotCount, 400u);
	}
	return !cancelTriggered;
}

bool ShowInGameFeedbackDialog()
{
	if (!gbIsClosedRealm || (renderer == nullptr && ghMainWnd == nullptr))
		return false;

	ClearRealmTransitionFadeOut();

	// Guard hardware renderer state (and cursor/text input). NEVER call EnsureLobbyUiCursor()
	// or UiLoadDefaultPalette() here — mutating orig_palette/logical_palette/system_palette
	// during live gameplay corrupts the 8-bit Tristram/dungeon palette on close.
	RendererStateGuard guard(renderer);

	struct SoftwareModalSurfaceGuard {
		SDL_Surface *surface = nullptr;
		SDL_Renderer *swRenderer = nullptr;

		bool Recreate(int w, int h)
		{
			Reset();
			const int safeW = std::max(320, w);
			const int safeH = std::max(240, h);
			surface = SDL_CreateRGBSurfaceWithFormat(0, safeW, safeH, 32, SDL_PIXELFORMAT_ARGB8888);
			if (surface == nullptr)
				return false;
			swRenderer = SDL_CreateSoftwareRenderer(surface);
			if (swRenderer == nullptr) {
				SDL_FreeSurface(surface);
				surface = nullptr;
				return false;
			}
			return true;
		}

		void Reset()
		{
			if (swRenderer != nullptr) {
				SDL_DestroyRenderer(swRenderer);
				swRenderer = nullptr;
			}
			if (surface != nullptr) {
				SDL_FreeSurface(surface);
				surface = nullptr;
			}
		}

		~SoftwareModalSurfaceGuard()
		{
			Reset();
		}
	} swGuard;

	int vpW = 1280;
	int vpH = 720;
	SDL_Renderer *activeRenderer = renderer;
	if (activeRenderer != nullptr) {
		SDL_GetRendererOutputSize(activeRenderer, &vpW, &vpH);
	} else {
		SDL_Surface *winSurf = SDL_GetWindowSurface(ghMainWnd);
		if (winSurf != nullptr && winSurf->w > 0 && winSurf->h > 0) {
			vpW = winSurf->w;
			vpH = winSurf->h;
		} else {
			SDL_GetWindowSize(ghMainWnd, &vpW, &vpH);
		}
		if (!swGuard.Recreate(vpW, vpH))
			return false;
		activeRenderer = swGuard.swRenderer;
	}

	// Declared AFTER swGuard so SDL textures are destroyed before swRenderer on exit.
	LobbyFontCache fonts;
	fonts.Init(activeRenderer);

	DiabloFontCache diabloFonts;
	diabloFonts.Init(activeRenderer, /*allowPaletteMutation=*/false);

	LobbyTexture stoneBtnTex = LobbyAssets::BuildStoneButtonTexture(activeRenderer);

	auto presentModal = [&]() {
		if (renderer != nullptr) {
			SDL_RenderPresent(activeRenderer);
		} else if (ghMainWnd != nullptr && swGuard.surface != nullptr) {
			SDL_Surface *winSurf = SDL_GetWindowSurface(ghMainWnd);
			if (winSurf != nullptr) {
				SDL_BlitScaled(swGuard.surface, nullptr, winSurf, nullptr);
				SDL_UpdateWindowSurface(ghMainWnd);
			}
		}
	};

	static constexpr std::array<const char *, 4> kCats = { "Bug", "Balance", "Suggestion", "Other" };
	static constexpr size_t kMaxFeedbackChars = 140U;

	enum class ModalFocus : uint8_t {
		Cat0 = 0,
		Cat1 = 1,
		Cat2 = 2,
		Cat3 = 3,
		TextInput = 4,
		CancelBtn = 5,
		SubmitBtn = 6,
		Count = 7,
	};

	struct WrappedSpan {
		size_t start = 0;
		size_t len = 0;
		std::string str;
	};

	auto wrapSpans = [&](int fontSize, const std::string &src, int maxWidth) -> std::vector<WrappedSpan> {
		std::vector<WrappedSpan> out;
		if (src.empty() || maxWidth <= 8) {
			out.push_back(WrappedSpan { 0, 0, "" });
			return out;
		}
		size_t pos = 0;
		while (pos < src.size()) {
			size_t end = pos;
			size_t lastSpace = std::string::npos;
			while (end < src.size()) {
				const size_t nextEnd = end + 1;
				const std::string cand = src.substr(pos, nextEnd - pos);
				if (fonts.MeasureText(fontSize, cand) > maxWidth && end > pos)
					break;
				if (src[end] == ' ')
					lastSpace = end;
				end = nextEnd;
			}
			if (end < src.size() && lastSpace != std::string::npos && lastSpace > pos) {
				end = lastSpace + 1;
			}
			if (end == pos)
				end = pos + 1;
			out.push_back(WrappedSpan { pos, end - pos, src.substr(pos, end - pos) });
			pos = end;
		}
		if (out.empty())
			out.push_back(WrappedSpan { 0, 0, "" });
		return out;
	};

	size_t catIdx = 0;
	std::string text;
	size_t caret = 0;
	size_t selAnchor = 0;
	std::string errorMsg;
	ModalFocus focus = ModalFocus::TextInput;
	uint32_t caretResetTick = SDL_GetTicks();
	bool sendingNow = false;
	bool done = false;
	bool submitted = false;
	bool quitRequested = false;

	int mouseX = 0;
	int mouseY = 0;
	SDL_GetMouseState(&mouseX, &mouseY);
	MapWindowToRendererCoords(mouseX, mouseY, vpW, vpH);

	auto hasSelection = [&]() -> bool {
		return caret != selAnchor;
	};
	auto deleteSelection = [&]() {
		const size_t lo = std::min(caret, selAnchor);
		const size_t hi = std::max(caret, selAnchor);
		if (hi > lo && hi <= text.size()) {
			text.erase(lo, hi - lo);
		}
		caret = lo;
		selAnchor = lo;
	};
	auto insertSanitized = [&](const char *raw) {
		if (raw == nullptr || raw[0] == '\0')
			return;
		if (hasSelection())
			deleteSelection();
		if (text.size() >= kMaxFeedbackChars)
			return;
		const size_t avail = kMaxFeedbackChars - text.size();
		const std::string clean = FilterFeedbackAsciiInput(raw, avail);
		if (clean.empty())
			return;
		caret = std::min(caret, text.size());
		text.insert(caret, clean);
		caret += clean.size();
		selAnchor = caret;
		errorMsg.clear();
		caretResetTick = SDL_GetTicks();
	};

	// Layout rects populated on every render for exact hit-testing
	SDL_Rect modalRect {};
	std::array<SDL_Rect, 4> catBtns {};
	SDL_Rect inputRect {};
	SDL_Rect inputInnerRect {};
	SDL_Rect cancelBtnRect {};
	SDL_Rect submitBtnRect {};
	int cachedFsUi = 16;
	int cachedLineH = 22;

	auto renderModal = [&]() {
		SDL_SetRenderTarget(activeRenderer, nullptr);
		SDL_RenderSetClipRect(activeRenderer, nullptr);
		SDL_SetRenderDrawBlendMode(activeRenderer, SDL_BLENDMODE_BLEND);
		SDL_SetRenderDrawColor(activeRenderer, 6, 5, 7, 255);
		SDL_RenderClear(activeRenderer);

		const int fsFloor = ComputeLobbyMinFontFloor(vpW);
		const int fsSmall = fsFloor;
		const int fsUi = std::max(fsFloor, ClampRound(static_cast<float>(vpH) * 0.022f, 18, 22));
		const int fsHeader = std::max(fsUi, ClampRound(static_cast<float>(vpH) * 0.024f, 19, 23));
		const int fsTitle = std::max(fsHeader + 2, ClampRound(static_cast<float>(vpH) * 0.030f, 22, 28));
		cachedFsUi = fsUi;
		cachedLineH = static_cast<int>(std::ceil(static_cast<float>(fonts.GetLineHeight(fsUi)) * 1.25f));

		const int maxW = std::max(320, vpW - 24);
		const int maxH = std::max(320, vpH - 24);
		const int modalW = std::min(maxW, ClampRound(static_cast<float>(vpW) * 0.54f, 500, 680));
		const int modalH = std::min(maxH, ClampRound(static_cast<float>(vpH) * 0.62f, 380, 480));
		modalRect = SDL_Rect { (vpW - modalW) / 2, (vpH - modalH) / 2, modalW, modalH };

		FillRect(activeRenderer, modalRect, LobbyPalette::BgChrome);
		DrawRectBorder(activeRenderer, modalRect, LobbyPalette::BorderGold, 2);

		const int padX = 20;
		const int contentX = modalRect.x + padX;
		const int contentW = modalRect.w - padX * 2;
		const int headerH = ClampRound(static_cast<float>(modalH) * 0.14f, 44, 56);
		const int footerH = ClampRound(static_cast<float>(modalH) * 0.16f, 52, 62);

		SDL_Rect headerRect { modalRect.x + 2, modalRect.y + 2, modalRect.w - 4, headerH };
		FillRect(activeRenderer, headerRect, LobbyPalette::BgApp);
		FillRect(activeRenderer, SDL_Rect { headerRect.x, headerRect.y + headerRect.h - 2, headerRect.w, 2 }, LobbyPalette::BorderIron);
		diabloFonts.DrawCentered(fonts, headerRect, fsTitle, "Send Feedback", LobbyPalette::TextGold, /*dropShadow=*/true);

		int curY = modalRect.y + headerH + 14;
		fonts.DrawText(fsSmall, contentX, curY, "CATEGORY", LobbyPalette::TextMuted, true);
		curY += fonts.GetLineHeight(fsSmall) + 6;

		const int catH = ClampRound(static_cast<float>(modalH) * 0.10f, 34, 42);
		const int catGap = 8;
		const int catBtnW = (contentW - catGap * 3) / 4;
		for (size_t i = 0; i < 4; ++i) {
			const int bx = contentX + static_cast<int>(i) * (catBtnW + catGap);
			const int bw = (i == 3) ? (contentX + contentW - bx) : catBtnW;
			catBtns[i] = SDL_Rect { bx, curY, bw, catH };
			const bool selected = (catIdx == i);
			const bool hovered = !sendingNow && PointInRect(mouseX, mouseY, catBtns[i]);
			RenderTiledStoneSurface(activeRenderer, catBtns[i], &stoneBtnTex, hovered, selected);
			DrawRectBorder(activeRenderer, catBtns[i], selected ? LobbyPalette::BorderGold : LobbyPalette::BorderIron, selected ? 2 : 1);
			diabloFonts.DrawCentered(fonts, catBtns[i], fsSmall, kCats[i],
			    selected ? LobbyPalette::TextGold : (hovered ? LobbyPalette::TextPrimary : LobbyPalette::TextMuted), /*dropShadow=*/true);
			if (focus == static_cast<ModalFocus>(i))
				DrawKeyboardFocusRing(activeRenderer, catBtns[i]);
		}
		curY += catH + 14;

		fonts.DrawText(fsSmall, contentX, curY, "FEEDBACK MESSAGE *", LobbyPalette::TextMuted, true);
		const std::string countStr = std::to_string(text.size()) + "/" + std::to_string(kMaxFeedbackChars);
		const int countW = fonts.MeasureText(fsSmall, countStr);
		fonts.DrawText(fsSmall, contentX + contentW - countW, curY, countStr, LobbyPalette::TextDim, false);
		curY += fonts.GetLineHeight(fsSmall) + 6;

		const int footerY = modalRect.y + modalRect.h - footerH - 2;
		const int errH = fonts.GetLineHeight(fsSmall) + 8;
		const int inputH = std::max(84, (footerY - errH - 8) - curY);
		inputRect = SDL_Rect { contentX, curY, contentW, inputH };
		const bool inputFocused = (focus == ModalFocus::TextInput);
		FillRect(activeRenderer, inputRect, LobbyPalette::BgWell);
		if (inputFocused)
			DrawRectBorder(activeRenderer, inputRect, LobbyPalette::BorderGold, 2);
		else
			DrawBevelIn(activeRenderer, inputRect);

		inputInnerRect = SDL_Rect { inputRect.x + 12, inputRect.y + 10, std::max(20, inputRect.w - 24), std::max(20, inputRect.h - 20) };
		SDL_RenderSetClipRect(activeRenderer, &inputInnerRect);

		const bool caretBlinkOn = (((SDL_GetTicks() - caretResetTick) / 530U) % 2U) == 0U;
		if (text.empty()) {
			const auto phLines = fonts.WrapText(fsUi, "Describe a bug, balance note, or suggestion for the Eternal Realm...", inputInnerRect.w);
			for (size_t i = 0; i < phLines.size(); ++i) {
				fonts.DrawText(fsUi, inputInnerRect.x, inputInnerRect.y + static_cast<int>(i) * cachedLineH, phLines[i], LobbyPalette::TextDim, false);
			}
			if (inputFocused && !sendingNow && caretBlinkOn) {
				FillRect(activeRenderer, SDL_Rect { inputInnerRect.x, inputInnerRect.y, 2, fsUi + 2 }, LobbyPalette::TextGold);
			}
		} else {
			const auto lines = wrapSpans(fsUi, text, inputInnerRect.w);
			const size_t selLo = std::min(caret, selAnchor);
			const size_t selHi = std::max(caret, selAnchor);
			bool caretDrawn = false;
			for (size_t i = 0; i < lines.size(); ++i) {
				const auto &ln = lines[i];
				const int ly = inputInnerRect.y + static_cast<int>(i) * cachedLineH;
				const size_t lnEnd = ln.start + ln.len;

				if (inputFocused && selHi > selLo && selHi > ln.start && selLo < lnEnd) {
					const size_t hiLo = std::max(selLo, ln.start) - ln.start;
					const size_t hiHi = std::min(selHi, lnEnd) - ln.start;
					const int sx = inputInnerRect.x + fonts.MeasureText(fsUi, ln.str.substr(0, hiLo));
					const int sw = std::max(4, fonts.MeasureText(fsUi, ln.str.substr(hiLo, hiHi - hiLo)));
					FillRect(activeRenderer, SDL_Rect { sx - 1, ly - 1, sw + 2, cachedLineH }, SDL_Color { 0x4A, 0x3D, 0x22, 0xFF });
				}

				fonts.DrawText(fsUi, inputInnerRect.x, ly, ln.str, LobbyPalette::TextPrimary, false);

				if (inputFocused && !sendingNow && caretBlinkOn && !caretDrawn) {
					const bool isLast = (i + 1 == lines.size());
					if ((caret >= ln.start && caret < lnEnd) || (isLast && caret == lnEnd)) {
						const size_t rel = std::min(caret - ln.start, ln.str.size());
						const int cx = inputInnerRect.x + fonts.MeasureText(fsUi, ln.str.substr(0, rel));
						FillRect(activeRenderer, SDL_Rect { cx, ly, 2, fsUi + 2 }, LobbyPalette::TextGold);
						caretDrawn = true;
					}
				}
			}
		}
		SDL_RenderSetClipRect(activeRenderer, nullptr);

		if (sendingNow) {
			fonts.DrawText(fsSmall, contentX, inputRect.y + inputRect.h + 6,
			    "Sending feedback to Eternal Realm...", LobbyPalette::TextGold, false);
		} else if (!errorMsg.empty()) {
			fonts.DrawText(fsSmall, contentX, inputRect.y + inputRect.h + 6,
			    fonts.Ellipsize(fsSmall, errorMsg, contentW), LobbyPalette::ChatError, false);
		} else {
			fonts.DrawText(fsSmall, contentX, inputRect.y + inputRect.h + 6,
			    "Tab: Navigate   |   Enter: Send   |   Esc: Cancel", LobbyPalette::TextDim, false);
		}

		SDL_Rect footerRect { modalRect.x + 2, footerY, modalRect.w - 4, footerH };
		FillRect(activeRenderer, footerRect, LobbyPalette::BgApp);
		FillRect(activeRenderer, SDL_Rect { footerRect.x, footerRect.y, footerRect.w, 2 }, LobbyPalette::BorderIron);

		const int btnH = ClampRound(static_cast<float>(footerH) * 0.68f, 36, 44);
		const int btnY = footerRect.y + (footerRect.h - btnH) / 2;
		const int submitW = std::min(220, contentW / 2);
		const int cancelW = std::min(130, contentW / 3);
		submitBtnRect = SDL_Rect { footerRect.x + footerRect.w - padX - submitW, btnY, submitW, btnH };
		cancelBtnRect = SDL_Rect { submitBtnRect.x - 10 - cancelW, btnY, cancelW, btnH };

		RenderFlatButton(activeRenderer, fonts, &diabloFonts, cancelBtnRect, "Cancel", fsHeader, FlatBtnStyle::Standard,
		    !sendingNow && PointInRect(mouseX, mouseY, cancelBtnRect), false, !sendingNow, &stoneBtnTex);
		if (focus == ModalFocus::CancelBtn)
			DrawKeyboardFocusRing(activeRenderer, cancelBtnRect);

		RenderFlatButton(activeRenderer, fonts, &diabloFonts, submitBtnRect, sendingNow ? "Sending..." : "Send Feedback", fsHeader, FlatBtnStyle::Gold,
		    !sendingNow && PointInRect(mouseX, mouseY, submitBtnRect), false, !sendingNow);
		if (focus == ModalFocus::SubmitBtn)
			DrawKeyboardFocusRing(activeRenderer, submitBtnRect);

		presentModal();
	};

	auto attemptSubmit = [&]() {
		if (sendingNow)
			return;
		const std::string trimmed = TrimAscii(text);
		if (trimmed.empty()) {
			errorMsg = "Please enter a feedback message before submitting.";
			focus = ModalFocus::TextInput;
			caretResetTick = SDL_GetTicks();
			return;
		}
		if (!GetRealmClient().IsConnected() || !GetRealmClient().IsAuthenticated()) {
			errorMsg = "Not connected to the Eternal Realm server.";
			focus = ModalFocus::TextInput;
			caretResetTick = SDL_GetTicks();
			return;
		}
		sendingNow = true;
		errorMsg.clear();
		renderModal();

		uint16_t statusCode = 0;
		std::string err;
		const bool ok = GetRealmClient().SubmitFeedback(kCats[catIdx], trimmed, err, &statusCode);
		sendingNow = false;
		if (!ok) {
			errorMsg = err.empty() ? "Failed to send feedback to realm." : err;
			focus = ModalFocus::TextInput;
			caretResetTick = SDL_GetTicks();
			return;
		}

		GetRealmClient().PollInGamePrivateInboxNow();
		EventPlrMsg(std::string("Feedback submitted [") + kCats[catIdx] + "]. Thank you for helping improve Eternity!", UiFlags::ColorGold);
		submitted = true;
		done = true;
	};

	auto placeCaretFromClick = [&](int clickX, int clickY) {
		if (text.empty()) {
			caret = 0;
			selAnchor = 0;
			return;
		}
		const auto lines = wrapSpans(cachedFsUi, text, inputInnerRect.w);
		int rowIdx = (clickY - inputInnerRect.y) / std::max(1, cachedLineH);
		rowIdx = std::clamp(rowIdx, 0, static_cast<int>(lines.size()) - 1);
		const auto &ln = lines[static_cast<size_t>(rowIdx)];
		const int relX = std::max(0, clickX - inputInnerRect.x);
		size_t bestCol = ln.str.size();
		int prevW = 0;
		for (size_t c = 1; c <= ln.str.size(); ++c) {
			const int w = fonts.MeasureText(cachedFsUi, ln.str.substr(0, c));
			if (relX < (prevW + w) / 2) {
				bestCol = c - 1;
				break;
			}
			prevW = w;
		}
		caret = std::min(text.size(), ln.start + bestCol);
		selAnchor = caret;
		caretResetTick = SDL_GetTicks();
	};

	renderModal();

	LobbyGamepadStickRepeater modalStickRepeater;
	bool modalGamepadTextEdit = false;

	auto handleModalGamepadAction = [&](LobbyGamepadAction act) {
		if (act == LobbyGamepadAction::None)
			return;
		if (modalGamepadTextEdit) {
			if (act == LobbyGamepadAction::CancelB || act == LobbyGamepadAction::BackShortcut) {
				modalGamepadTextEdit = false;
				SDL_StopTextInput();
				return;
			}
			if (act == LobbyGamepadAction::ConfirmA) {
				SDL_SetTextInputRect(&inputRect);
				SDL_StartTextInput();
				return;
			}
			if (act == LobbyGamepadAction::NavLeft) {
				if (caret > 0) {
					--caret;
					selAnchor = caret;
					caretResetTick = SDL_GetTicks();
				}
				return;
			}
			if (act == LobbyGamepadAction::NavRight) {
				if (caret < text.size()) {
					++caret;
					selAnchor = caret;
					caretResetTick = SDL_GetTicks();
				}
				return;
			}
			modalGamepadTextEdit = false;
			SDL_StopTextInput();
		}

		switch (act) {
		case LobbyGamepadAction::CancelB:
		case LobbyGamepadAction::BackShortcut:
			done = true;
			break;
		case LobbyGamepadAction::StartConfirm:
			attemptSubmit();
			break;
		case LobbyGamepadAction::ShoulderLB:
			catIdx = (catIdx + 3U) % 4U;
			break;
		case LobbyGamepadAction::ShoulderRB:
			catIdx = (catIdx + 1U) % 4U;
			break;
		case LobbyGamepadAction::NavUp: {
			const int count = static_cast<int>(ModalFocus::Count);
			focus = static_cast<ModalFocus>((static_cast<int>(focus) + count - 1) % count);
			caretResetTick = SDL_GetTicks();
			break;
		}
		case LobbyGamepadAction::NavDown: {
			const int count = static_cast<int>(ModalFocus::Count);
			focus = static_cast<ModalFocus>((static_cast<int>(focus) + 1) % count);
			caretResetTick = SDL_GetTicks();
			break;
		}
		case LobbyGamepadAction::NavLeft:
			if (focus == ModalFocus::CancelBtn || focus == ModalFocus::SubmitBtn) {
				focus = (focus == ModalFocus::CancelBtn) ? ModalFocus::SubmitBtn : ModalFocus::CancelBtn;
			} else {
				catIdx = (catIdx + 3U) % 4U;
				focus = static_cast<ModalFocus>(catIdx);
			}
			caretResetTick = SDL_GetTicks();
			break;
		case LobbyGamepadAction::NavRight:
			if (focus == ModalFocus::CancelBtn || focus == ModalFocus::SubmitBtn) {
				focus = (focus == ModalFocus::CancelBtn) ? ModalFocus::SubmitBtn : ModalFocus::CancelBtn;
			} else {
				catIdx = (catIdx + 1U) % 4U;
				focus = static_cast<ModalFocus>(catIdx);
			}
			caretResetTick = SDL_GetTicks();
			break;
		case LobbyGamepadAction::ConfirmA:
			if (focus >= ModalFocus::Cat0 && focus <= ModalFocus::Cat3) {
				catIdx = static_cast<size_t>(focus);
			} else if (focus == ModalFocus::TextInput) {
				modalGamepadTextEdit = true;
				caret = text.size();
				selAnchor = caret;
				caretResetTick = SDL_GetTicks();
				SDL_SetTextInputRect(&inputRect);
				SDL_StartTextInput();
			} else if (focus == ModalFocus::CancelBtn) {
				done = true;
			} else if (focus == ModalFocus::SubmitBtn) {
				attemptSubmit();
			}
			break;
		default:
			break;
		}
	};

	while (!done) {
		const uint32_t modalNow = SDL_GetTicks();
		SDL_Event ev {};
		while (SDL_PollEvent(&ev) != 0) {
			if (ev.type == SDL_QUIT) {
				quitRequested = true;
				done = true;
				break;
			}
			if (ev.type == SDL_CONTROLLERDEVICEADDED || ev.type == SDL_CONTROLLERDEVICEREMOVED
			    || ev.type == SDL_JOYDEVICEADDED || ev.type == SDL_JOYDEVICEREMOVED) {
				HandleControllerAddedOrRemovedEvent(ev);
				if (ev.type == SDL_CONTROLLERDEVICEREMOVED || ev.type == SDL_JOYDEVICEREMOVED) {
					modalStickRepeater.Reset();
				}
				continue;
			}
			if (ev.type == SDL_RENDER_DEVICE_RESET || ev.type == SDL_RENDER_TARGETS_RESET) {
				stoneBtnTex.Destroy();
				fonts.Clear();
				diabloFonts.Clear();
				if (renderer != nullptr) {
					activeRenderer = renderer;
					SDL_GetRendererOutputSize(activeRenderer, &vpW, &vpH);
				}
				if (activeRenderer != nullptr) {
					fonts.Init(activeRenderer);
					diabloFonts.Init(activeRenderer, /*allowPaletteMutation=*/false);
					stoneBtnTex = LobbyAssets::BuildStoneButtonTexture(activeRenderer);
				} else {
					done = true;
					break;
				}
				continue;
			}
			if (ev.type == SDL_WINDOWEVENT
			    && (ev.window.event == SDL_WINDOWEVENT_RESIZED || ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)) {
				if (renderer != nullptr) {
					SDL_GetRendererOutputSize(activeRenderer, &vpW, &vpH);
				} else if (ghMainWnd != nullptr) {
					int newW = vpW;
					int newH = vpH;
					SDL_Surface *winSurf = SDL_GetWindowSurface(ghMainWnd);
					if (winSurf != nullptr && winSurf->w > 0 && winSurf->h > 0) {
						newW = winSurf->w;
						newH = winSurf->h;
					} else {
						SDL_GetWindowSize(ghMainWnd, &newW, &newH);
					}
					if (newW > 0 && newH > 0 && (newW != vpW || newH != vpH)) {
						stoneBtnTex.Destroy();
						fonts.Clear();
						diabloFonts.Clear();
						if (swGuard.Recreate(newW, newH)) {
							vpW = newW;
							vpH = newH;
							activeRenderer = swGuard.swRenderer;
							fonts.Init(activeRenderer);
							diabloFonts.Init(activeRenderer, /*allowPaletteMutation=*/false);
							stoneBtnTex = LobbyAssets::BuildStoneButtonTexture(activeRenderer);
						} else {
							done = true;
							break;
						}
					}
				}
				continue;
			}
			if (ev.type == SDL_MOUSEMOTION) {
				mouseX = ev.motion.x;
				mouseY = ev.motion.y;
				MapWindowToRendererCoords(mouseX, mouseY, vpW, vpH);
				continue;
			}
			if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) {
				modalGamepadTextEdit = false;
				mouseX = ev.button.x;
				mouseY = ev.button.y;
				MapWindowToRendererCoords(mouseX, mouseY, vpW, vpH);
				if (!PointInRect(mouseX, mouseY, modalRect)) {
					done = true;
					break;
				}
				bool handled = false;
				for (size_t i = 0; i < 4; ++i) {
					if (PointInRect(mouseX, mouseY, catBtns[i])) {
						catIdx = i;
						focus = ModalFocus::TextInput;
						errorMsg.clear();
						caretResetTick = SDL_GetTicks();
						SDL_StartTextInput();
						handled = true;
						break;
					}
				}
				if (handled)
					continue;
				if (PointInRect(mouseX, mouseY, inputRect)) {
					focus = ModalFocus::TextInput;
					SDL_StartTextInput();
					if (ev.button.clicks >= 2 && !text.empty()) {
						selAnchor = 0;
						caret = text.size();
					} else {
						placeCaretFromClick(mouseX, mouseY);
					}
					caretResetTick = SDL_GetTicks();
				} else if (PointInRect(mouseX, mouseY, cancelBtnRect)) {
					done = true;
					break;
				} else if (PointInRect(mouseX, mouseY, submitBtnRect)) {
					attemptSubmit();
				}
				continue;
			}
			if (ev.type == SDL_TEXTINPUT && focus == ModalFocus::TextInput) {
				insertSanitized(ev.text.text);
				continue;
			}
			if (ev.type == SDL_CONTROLLERBUTTONDOWN) {
				LobbyGamepadAction act = LobbyGamepadAction::None;
				switch (ev.cbutton.button) {
				case SDL_CONTROLLER_BUTTON_B:
					act = LobbyGamepadAction::CancelB;
					break;
				case SDL_CONTROLLER_BUTTON_BACK:
					act = LobbyGamepadAction::BackShortcut;
					break;
				case SDL_CONTROLLER_BUTTON_A:
					act = LobbyGamepadAction::ConfirmA;
					break;
				case SDL_CONTROLLER_BUTTON_START:
					act = LobbyGamepadAction::StartConfirm;
					break;
				case SDL_CONTROLLER_BUTTON_DPAD_UP:
					act = LobbyGamepadAction::NavUp;
					break;
				case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
					act = LobbyGamepadAction::NavDown;
					break;
				case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
					act = LobbyGamepadAction::NavLeft;
					break;
				case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
					act = LobbyGamepadAction::NavRight;
					break;
				case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:
					act = LobbyGamepadAction::ShoulderLB;
					break;
				case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:
					act = LobbyGamepadAction::ShoulderRB;
					break;
				default:
					break;
				}
				handleModalGamepadAction(act);
				if (done)
					break;
				continue;
			}
			if (ev.type == SDL_CONTROLLERAXISMOTION) {
				const float normVal = std::clamp(static_cast<float>(ev.caxis.value) / 32767.0f, -1.0f, 1.0f);
				LobbyGamepadAction edge = LobbyGamepadAction::None;
				if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) {
					edge = modalStickRepeater.UpdateAxis(normVal, modalStickRepeater.rawY, sgOptions.Controller.fDeadzone, modalNow);
				} else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
					edge = modalStickRepeater.UpdateAxis(modalStickRepeater.rawX, normVal, sgOptions.Controller.fDeadzone, modalNow);
				}
				handleModalGamepadAction(edge);
				if (done)
					break;
				continue;
			}
			if (ev.type == SDL_KEYDOWN) {
				const SDL_Keycode sym = ev.key.keysym.sym;
				const SDL_Keymod mod = static_cast<SDL_Keymod>(ev.key.keysym.mod);
				const bool ctrl = (mod & (KMOD_CTRL | KMOD_GUI)) != 0;
				const bool shift = (mod & KMOD_SHIFT) != 0;

				if (sym == SDLK_ESCAPE) {
					done = true;
					break;
				}
				if (sym == SDLK_TAB) {
					modalGamepadTextEdit = false;
					const int count = static_cast<int>(ModalFocus::Count);
					int next = static_cast<int>(focus) + (shift ? (count - 1) : 1);
					focus = static_cast<ModalFocus>(next % count);
					if (focus == ModalFocus::TextInput)
						SDL_StartTextInput();
					caretResetTick = SDL_GetTicks();
					continue;
				}
				if (sym == SDLK_RETURN || sym == SDLK_KP_ENTER) {
					if (focus == ModalFocus::CancelBtn) {
						done = true;
						break;
					}
					if (focus >= ModalFocus::Cat0 && focus <= ModalFocus::Cat3) {
						catIdx = static_cast<size_t>(focus);
						focus = ModalFocus::TextInput;
						SDL_StartTextInput();
						caretResetTick = SDL_GetTicks();
					} else {
						attemptSubmit();
					}
					continue;
				}
				if (focus != ModalFocus::TextInput) {
					if (sym == SDLK_SPACE) {
						if (focus == ModalFocus::CancelBtn) {
							done = true;
							break;
						}
						if (focus == ModalFocus::SubmitBtn) {
							attemptSubmit();
						} else if (focus >= ModalFocus::Cat0 && focus <= ModalFocus::Cat3) {
							catIdx = static_cast<size_t>(focus);
							focus = ModalFocus::TextInput;
							SDL_StartTextInput();
						}
					} else if (sym == SDLK_LEFT && focus >= ModalFocus::Cat0 && focus <= ModalFocus::Cat3) {
						const size_t idx = (static_cast<size_t>(focus) + 3U) % 4U;
						catIdx = idx;
						focus = static_cast<ModalFocus>(idx);
					} else if (sym == SDLK_RIGHT && focus >= ModalFocus::Cat0 && focus <= ModalFocus::Cat3) {
						const size_t idx = (static_cast<size_t>(focus) + 1U) % 4U;
						catIdx = idx;
						focus = static_cast<ModalFocus>(idx);
					}
					continue;
				}

				if (ctrl && sym == SDLK_a) {
					selAnchor = 0;
					caret = text.size();
					caretResetTick = SDL_GetTicks();
				} else if (ctrl && sym == SDLK_c) {
					if (hasSelection()) {
						const size_t lo = std::min(caret, selAnchor);
						const size_t hi = std::max(caret, selAnchor);
						SDL_SetClipboardText(text.substr(lo, hi - lo).c_str());
					}
				} else if (ctrl && sym == SDLK_x) {
					if (hasSelection()) {
						const size_t lo = std::min(caret, selAnchor);
						const size_t hi = std::max(caret, selAnchor);
						SDL_SetClipboardText(text.substr(lo, hi - lo).c_str());
						deleteSelection();
						caretResetTick = SDL_GetTicks();
					}
				} else if (ctrl && sym == SDLK_v) {
					char *clip = SDL_GetClipboardText();
					if (clip != nullptr) {
						insertSanitized(clip);
						SDL_free(clip);
					}
				} else if (sym == SDLK_BACKSPACE) {
					if (hasSelection()) {
						deleteSelection();
					} else if (caret > 0 && caret <= text.size()) {
						text.erase(caret - 1, 1);
						--caret;
						selAnchor = caret;
					}
					errorMsg.clear();
					caretResetTick = SDL_GetTicks();
				} else if (sym == SDLK_DELETE) {
					if (hasSelection()) {
						deleteSelection();
					} else if (caret < text.size()) {
						text.erase(caret, 1);
						selAnchor = caret;
					}
					errorMsg.clear();
					caretResetTick = SDL_GetTicks();
				} else if (sym == SDLK_LEFT) {
					if (!shift && hasSelection()) {
						caret = std::min(caret, selAnchor);
						selAnchor = caret;
					} else if (caret > 0) {
						--caret;
						if (!shift)
							selAnchor = caret;
					}
					caretResetTick = SDL_GetTicks();
				} else if (sym == SDLK_RIGHT) {
					if (!shift && hasSelection()) {
						caret = std::max(caret, selAnchor);
						selAnchor = caret;
					} else if (caret < text.size()) {
						++caret;
						if (!shift)
							selAnchor = caret;
					}
					caretResetTick = SDL_GetTicks();
				} else if (sym == SDLK_HOME) {
					caret = 0;
					if (!shift)
						selAnchor = caret;
					caretResetTick = SDL_GetTicks();
				} else if (sym == SDLK_END) {
					caret = text.size();
					if (!shift)
						selAnchor = caret;
					caretResetTick = SDL_GetTicks();
				}
			}
		}

		if (!done) {
			handleModalGamepadAction(modalStickRepeater.PollRepeat(modalNow));
		}
		if (done)
			break;
		renderModal();
		SDL_Delay(16);
	}

	SDL_Event drain {};
	while (SDL_PollEvent(&drain) != 0) {
		if (drain.type == SDL_QUIT)
			quitRequested = true;
	}
	if (quitRequested) {
		SDL_Event quitEv {};
		quitEv.type = SDL_QUIT;
		SDL_PushEvent(&quitEv);
	}
	return submitted;
}

std::vector<LobbyPortraitCandidate> GetLobbyHeroPortraitPngCandidates(std::string_view heroCls)
{
	std::vector<LobbyPortraitCandidate> out;
	const size_t classIdx = HeroClassIndexFromName(std::string(heroCls));
	if (classIdx == 3) {
		// HeroClass::Monk -> ui_art\monk.png (matches Hero Select in diabloui.cpp:LoadHeros)
		out.push_back(LobbyPortraitCandidate { "ui_art\\monk.png", "ui_art/monk.png" });
	} else if (classIdx == 5) {
		out.push_back(LobbyPortraitCandidate { "ui_art\\slayer.png", "ui_art/slayer.png" });
		out.push_back(LobbyPortraitCandidate { "ui_art\\vanguard.png", "ui_art/vanguard.png" });
	}
	char bsPath[32];
	char slPath[32];
	std::snprintf(bsPath, sizeof(bsPath), "ui_art\\hero%u.png", static_cast<unsigned>(classIdx));
	std::snprintf(slPath, sizeof(slPath), "ui_art/hero%u.png", static_cast<unsigned>(classIdx));
	out.push_back(LobbyPortraitCandidate { bsPath, slPath });
	return out;
}

std::string ResolveLobbyHeroPortraitAssetPath(
    std::string_view heroCls,
    const std::function<bool(std::string_view)> &assetExists)
{
	if (!assetExists)
		return {};

	const size_t classIdx = HeroClassIndexFromName(std::string(heroCls));
	for (const LobbyPortraitCandidate &cand : GetLobbyHeroPortraitPngCandidates(heroCls)) {
		if (assetExists(cand.mpqPath))
			return cand.mpqPath;
		if (assetExists(cand.slashPath))
			return cand.slashPath;
	}

	if (classIdx == 5) {
		if (assetExists("ui_art\\vanguard"))
			return "ui_art\\vanguard";
		if (assetExists("ui_art\\hero5"))
			return "ui_art\\hero5";
	}
	{
		char pcxPath[24];
		const size_t portraitIdx = (classIdx == 5) ? 1U : classIdx;
		std::snprintf(pcxPath, sizeof(pcxPath), "ui_art\\hero%u", static_cast<unsigned>(portraitIdx));
		if (assetExists(pcxPath))
			return pcxPath;
	}
	if (assetExists("ui_art\\heros"))
		return "ui_art\\heros";
	return {};
}

void LobbyGamepadStickRepeater::Reset() noexcept
{
	rawX = 0.0f;
	rawY = 0.0f;
	heldDir = LobbyGamepadAction::None;
	nextRepeatTickMs = 0u;
}

LobbyGamepadAction LobbyGamepadStickRepeater::UpdateAxis(float normX, float normY, float deadzone, uint32_t nowMs) noexcept
{
	rawX = std::clamp(normX, -1.0f, 1.0f);
	rawY = std::clamp(normY, -1.0f, 1.0f);

	const float threshold = std::clamp(std::max(kMinNavThreshold, deadzone), 0.10f, 0.95f);
	const float absX = std::fabs(rawX);
	const float absY = std::fabs(rawY);

	LobbyGamepadAction nextDir = LobbyGamepadAction::None;
	if (absX >= threshold || absY >= threshold) {
		if (absY >= absX) {
			nextDir = (rawY < 0.0f) ? LobbyGamepadAction::NavUp : LobbyGamepadAction::NavDown;
		} else {
			nextDir = (rawX < 0.0f) ? LobbyGamepadAction::NavLeft : LobbyGamepadAction::NavRight;
		}
	}

	if (nextDir == LobbyGamepadAction::None) {
		heldDir = LobbyGamepadAction::None;
		nextRepeatTickMs = 0u;
		return LobbyGamepadAction::None;
	}
	if (nextDir != heldDir) {
		heldDir = nextDir;
		nextRepeatTickMs = nowMs + kInitialRepeatDelayMs;
		return nextDir;
	}
	return LobbyGamepadAction::None;
}

LobbyGamepadAction LobbyGamepadStickRepeater::PollRepeat(uint32_t nowMs) noexcept
{
	if (heldDir == LobbyGamepadAction::None)
		return LobbyGamepadAction::None;
	// Signed wrap-safe comparison for SDL_GetTicks() uint32_t timestamps
	if (static_cast<int32_t>(nowMs - nextRepeatTickMs) >= 0) {
		nextRepeatTickMs = nowMs + kRepeatIntervalMs;
		return heldDir;
	}
	return LobbyGamepadAction::None;
}

bool IsLobbyTextInputKbFocus(LobbyKbFocus focus) noexcept
{
	return TextFieldForLobbyKbFocus(focus) != LobbyFocusField::None;
}

LobbyFocusField TextFieldForLobbyKbFocus(LobbyKbFocus focus) noexcept
{
	switch (focus) {
	case LobbyKbFocus::ChatInput:
		return LobbyFocusField::ChatInput;
	case LobbyKbFocus::ChCustomInput:
		return LobbyFocusField::ChannelsCustomInput;
	case LobbyKbFocus::CgNameInput:
		return LobbyFocusField::CreateNameInput;
	case LobbyKbFocus::CgPassInput:
		return LobbyFocusField::CreatePassInput;
	case LobbyKbFocus::CgLevelDiffInput:
		return LobbyFocusField::CreateLevelDiffInput;
	case LobbyKbFocus::JoinFilterInput:
		return LobbyFocusField::JoinFilterInput;
	case LobbyKbFocus::JoinPassInput:
		return LobbyFocusField::JoinPassInput;
	case LobbyKbFocus::FbTextInput:
		return LobbyFocusField::FeedbackInput;
	case LobbyKbFocus::FriendsAddInput:
		return LobbyFocusField::FriendsAddInput;
	default:
		return LobbyFocusField::None;
	}
}

int EnsureLobbyListRowVisible(int rowIndex, int rowStride, int viewHeight, int contentHeight, int currentScrollOffset) noexcept
{
	const int safeStride = std::max(1, rowStride);
	const int safeView = std::max(1, viewHeight);
	const int maxScroll = std::max(0, contentHeight - safeView);
	int scroll = ClampInt(currentScrollOffset, 0, maxScroll);
	if (rowIndex < 0)
		return scroll;

	const int rowTop = rowIndex * safeStride;
	const int rowBottom = rowTop + safeStride;
	if (rowTop < scroll) {
		scroll = rowTop;
	} else if (rowBottom > scroll + safeView) {
		scroll = rowBottom - safeView;
	}
	return ClampInt(scroll, 0, maxScroll);
}

LobbyGamepadDispatchResult HandleLobbyGamepadAction(
    LobbyGamepadAction action,
    LobbyState &state,
    const LobbyCallbacks &callbacks,
    const LobbyListViewportMetrics &metrics)
{
	return HandleLobbyGamepadActionInternal(action, state, callbacks, metrics, {});
}

std::string FormatLobbyWhisperPrefill(std::string_view name)
{
	size_t start = 0;
	while (start < name.size() && std::isspace(static_cast<unsigned char>(name[start])))
		++start;
	size_t end = name.size();
	while (end > start && std::isspace(static_cast<unsigned char>(name[end - 1])))
		--end;
	std::string cleaned(name.substr(start, end - start));
	if (cleaned.size() > 31u) {
		cleaned.resize(31u);
		while (!cleaned.empty() && std::isspace(static_cast<unsigned char>(cleaned.back())))
			cleaned.pop_back();
	}
	if (cleaned.empty())
		return "/w ";
	bool hasSpace = false;
	for (char c : cleaned) {
		if (std::isspace(static_cast<unsigned char>(c))) {
			hasSpace = true;
			break;
		}
	}
	if (hasSpace)
		return "/w \"" + cleaned + "\" ";
	return "/w " + cleaned + " ";
}

bool IsRecognizedClosedRealmLobbySlashCommand(std::string_view rawInput)
{
	const std::string trimmed = TrimAscii(std::string(rawInput));
	if (trimmed.empty() || trimmed.front() != '/')
		return false;

	const size_t firstSpace = trimmed.find(' ');
	const std::string cmd = ToLowerAscii(
	    firstSpace == std::string::npos ? trimmed : trimmed.substr(0, firstSpace));

	static constexpr std::array<const char *, 49> kKnownCommands = {
		// Whispers & replies
		"/w", "/whisper", "/msg", "/m", "/r", "/reply",
		// Channels
		"/j", "/join", "/channel", "/ch",
		// Info, roster & stats
		"/who", "/whois", "/users", "/games", "/stats", "/online", "/uptime", "/ping", "/time", "/ver", "/version",
		// Friends, ignores & presence
		"/f", "/friend", "/friends", "/ignore", "/unignore", "/ignorelist", "/ignores", "/dnd", "/away",
		// Feedback, bug reports & polls
		"/bug", "/report", "/feedback", "/poll",
		// Admin & moderation
		"/admin", "/announce", "/broadcast", "/motd", "/kick", "/ban", "/unban", "/mute", "/unmute", "/op", "/deop", "/gm", "/mod",
		// Local utility
		"/help", "/clear"
	};
	for (const char *known : kKnownCommands) {
		if (cmd == known)
			return true;
	}
	return false;
}

} // namespace devilution


