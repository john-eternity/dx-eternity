#include "panels/spell_list.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>

#include <fmt/format.h>

#include "control.h"
#include "controls/plrctrls.h"
#include "engine.h"
#include "engine/backbuffer_state.hpp"
#include "engine/palette.h"
#include "engine/render/text_render.hpp"
#include "inv_iterators.hpp"
#include "options.h"
#include "panels/spell_icons.hpp"
#include "pfile.h"
#include "player.h"
#include "spells.h"
#include "utils/language.h"
#include "utils/str_cat.hpp"
#include "utils/utf8.hpp"

#define SPLROWICONLS 10

namespace devilution {

namespace {

void PrintSBookSpellType(const Surface &out, Point position, string_view text, uint8_t rectColorIndex)
{
	DrawLargeSpellIconBorder(out, position, rectColorIndex);

	// Align the spell type text with bottom of spell icon
	position += Displacement { SPLICONLENGTH / 2 - GetLineWidth(text) / 2, (IsSmallFontTall() ? -19 : -15) };

	// Then draw the text over the top
	DrawString(out, text, position, UiFlags::ColorWhite | UiFlags::Outlined);
}

void PrintSBookHotkey(const Surface &out, Point position, const string_view text)
{
	// Align the hot key text with the top-right corner of the spell icon
	position += Displacement { SPLICONLENGTH - (GetLineWidth(text.data()) + 5), 5 - SPLICONLENGTH };

	// Then draw the text over the top
	DrawString(out, text, position, UiFlags::ColorWhite | UiFlags::Outlined);
}

bool GetSpellListSelection(SpellID &pSpell, SpellType &pSplType)
{
	pSpell = SpellID::Invalid;
	pSplType = SpellType::Invalid;
	Player &myPlayer = *MyPlayer;

	for (auto &spellListItem : GetSpellListItems()) {
		if (spellListItem.isSelected) {
			pSpell = spellListItem.id;
			pSplType = spellListItem.type;
			if (myPlayer._pClass == HeroClass::Monk && spellListItem.id == SpellID::Search)
				pSplType = SpellType::Skill;
			return true;
		}
	}

	return false;
}

std::optional<string_view> GetHotkeyName(SpellID spellId, SpellType spellType, bool useShortName = false)
{
	Player &myPlayer = *MyPlayer;
	for (size_t t = 0; t < NumHotkeys; t++) {
		if (myPlayer._pSplHotKey[t] != spellId || myPlayer._pSplTHotKey[t] != spellType)
			continue;
		auto quickSpellActionKey = StrCat("QuickSpell", t + 1);
		if (ControlMode == ControlTypes::Gamepad)
			return sgOptions.Padmapper.InputNameForAction(quickSpellActionKey, useShortName);
		return sgOptions.Keymapper.KeyNameForAction(quickSpellActionKey);
	}
	return {};
}

struct SpellTimerOverlay {
	int activeTicks = 0;
	int maxActiveTicks = 0;
	int cooldownTicks = 0;
	int maxCooldownTicks = 0;
	bool showTenths = false;
};

constexpr int kSweepIconSize = SPLICONLENGTH; // 56x56

SpellTimerOverlay GetSpellTimerOverlay(const Player &player, SpellID spell, SpellType spellType = SpellType::Skill)
{
	if (player.IsReworkedClassSkill(spell, spellType)) {
		return {
			static_cast<int>(player.classSkillActiveTicks),
			static_cast<int>(player.GetClassSkillDurationTicks()),
			static_cast<int>(player.classSkillCooldownTicks),
			static_cast<int>(ClassSkillCooldownTicks),
			false,
		};
	}
	if (spell == SpellID::Teleport) {
		return {
			0,
			0,
			static_cast<int>(player.teleportCooldownTicks),
			static_cast<int>(kTeleportCooldownTicks),
			true,
		};
	}
	return {};
}

const std::array<std::array<uint16_t, kSweepIconSize>, kSweepIconSize> &GetRadialSweepAngleLut()
{
	static const std::array<std::array<uint16_t, kSweepIconSize>, kSweepIconSize> kRadialSweepAngle = []() {
		std::array<std::array<uint16_t, kSweepIconSize>, kSweepIconSize> table {};
		constexpr double kTwoPi = 6.28318530717958647692;
		for (int ry = 0; ry < kSweepIconSize; ++ry) {
			const double dy = static_cast<double>(ry) - 27.5;
			for (int rx = 0; rx < kSweepIconSize; ++rx) {
				const double dx = static_cast<double>(rx) - 27.5;
				double angle = std::atan2(dx, -dy);
				if (angle < 0.0)
					angle += kTwoPi;
				const double normalized = std::clamp(angle / kTwoPi, 0.0, 1.0);
				table[ry][rx] = static_cast<uint16_t>(normalized * 65535.0 + 0.5);
			}
		}
		return table;
	}();
	return kRadialSweepAngle;
}

void DrawSpellTimerSecondsText(const Surface &out, Point topLeft, int ticksRemaining, UiFlags colorFlags, bool shiftAboveLabel, bool showTenths = false)
{
	std::string label;
	if (showTenths) {
		const int tenthsLeft = std::max(1, (ticksRemaining + 1) / 2);
		label = fmt::format("{}.{}s", tenthsLeft / 10, tenthsLeft % 10);
	} else {
		const int secondsLeft = std::max(1, (ticksRemaining + 19) / 20);
		label = fmt::format("{}s", secondsLeft);
	}
	const int baseOffsetY = IsSmallFontTall() ? 19 : 15;
	const int extraShiftY = shiftAboveLabel ? 12 : 0;
	const Point textPos {
		topLeft.x + (kSweepIconSize - GetLineWidth(label)) / 2,
		topLeft.y + kSweepIconSize - baseOffsetY - extraShiftY
	};
	DrawString(out, label, textPos, colorFlags | UiFlags::Outlined);
}

void DrawSpellCooldownRadialSweep(const Surface &out, Point topLeft, int cooldownTicks, int maxCooldownTicks, bool shiftAboveLabel = false, bool showTenths = false)
{
	if (cooldownTicks <= 0 || maxCooldownTicks <= 0)
		return;

	const auto &angleLut = GetRadialSweepAngleLut();
	const double elapsedRatio = std::clamp(1.0 - (static_cast<double>(cooldownTicks) / static_cast<double>(maxCooldownTicks)), 0.0, 1.0);
	const uint16_t sweepThreshold = static_cast<uint16_t>(elapsedRatio * 65535.0);

	const int surfW = out.w();
	const int surfH = out.h();
	const auto &darkenLut = paletteTransparencyLookup[0];

	// 1. Darken the remaining un-recharged clockwise wedge in-place (~50% shade)
	for (int ry = 0; ry < kSweepIconSize; ++ry) {
		const int sy = topLeft.y + ry;
		if (sy < 0 || sy >= surfH)
			continue;
		uint8_t *row = out.at(0, sy);
		for (int rx = 0; rx < kSweepIconSize; ++rx) {
			if (angleLut[ry][rx] < sweepThreshold)
				continue;
			const int sx = topLeft.x + rx;
			if (sx < 0 || sx >= surfW)
				continue;
			row[sx] = darkenLut[row[sx]];
		}
	}

	// 2. Crisp 1-2px bright white/silver sweeping radial hand with subtle 1px shadow on the darkened side
	constexpr double kTwoPi = 6.28318530717958647692;
	const double theta = elapsedRatio * kTwoPi;
	const double dirX = std::sin(theta);
	const double dirY = -std::cos(theta);
	const double perpX = std::cos(theta);
	const double perpY = std::sin(theta);
	const int shadowOffX = static_cast<int>(std::round(perpX));
	const int shadowOffY = static_cast<int>(std::round(perpY));
	const int glowOffX = -shadowOffX;
	const int glowOffY = -shadowOffY;

	constexpr uint8_t kHandBrightColor = PAL16_GRAY + 0;
	constexpr uint8_t kHandGlowBlend = PAL16_GRAY + 1;

	// Shadow pass first so the bright radial hand is never obscured
	for (int step = 0; step <= 80; ++step) {
		const double r = static_cast<double>(step) * 0.5;
		const int rx = static_cast<int>(std::floor(27.5 + dirX * r)) + shadowOffX;
		const int ry = static_cast<int>(std::floor(27.5 + dirY * r)) + shadowOffY;
		if (rx < 0 || rx >= kSweepIconSize || ry < 0 || ry >= kSweepIconSize)
			continue;
		const int sx = topLeft.x + rx;
		const int sy = topLeft.y + ry;
		if (sx >= 0 && sx < surfW && sy >= 0 && sy < surfH) {
			uint8_t *px = out.at(sx, sy);
			*px = darkenLut[*px];
		}
	}

	// Bright sweeping hand pass (clipped strictly inside the 56x56 icon)
	for (int step = 0; step <= 80; ++step) {
		const double r = static_cast<double>(step) * 0.5;
		const int rx = static_cast<int>(std::floor(27.5 + dirX * r));
		const int ry = static_cast<int>(std::floor(27.5 + dirY * r));
		if (rx < 0 || rx >= kSweepIconSize || ry < 0 || ry >= kSweepIconSize)
			break;
		const int sx = topLeft.x + rx;
		const int sy = topLeft.y + ry;
		if (sx >= 0 && sx < surfW && sy >= 0 && sy < surfH) {
			*out.at(sx, sy) = kHandBrightColor;
		}
		const int grx = rx + glowOffX;
		const int gry = ry + glowOffY;
		if (grx >= 0 && grx < kSweepIconSize && gry >= 0 && gry < kSweepIconSize) {
			const int gsx = topLeft.x + grx;
			const int gsy = topLeft.y + gry;
			if (gsx >= 0 && gsx < surfW && gsy >= 0 && gsy < surfH) {
				uint8_t *px = out.at(gsx, gsy);
				*px = paletteTransparencyLookup[kHandGlowBlend][*px];
			}
		}
	}

	// 3. Subtle remaining seconds readout near bottom edge
	DrawSpellTimerSecondsText(out, topLeft, cooldownTicks, UiFlags::ColorWhitegold, shiftAboveLabel, showTenths);
}

void DrawSpellActiveOverlay(const Surface &out, Point topLeft, int activeTicks, bool shiftAboveLabel = false)
{
	if (activeTicks <= 0)
		return;

	const int surfW = out.w();
	const int surfH = out.h();

	// Gentle deterministic brightness pulse while the buff is active (zero RNG usage)
	const bool pulseBright = ((activeTicks / 6) % 2) == 0;
	const uint8_t interiorTint = pulseBright ? (PAL16_YELLOW + 1) : (PAL16_YELLOW + 2);
	constexpr uint8_t kInnerRimTint = PAL16_YELLOW + 0;
	const auto &interiorLut = paletteTransparencyLookup[interiorTint];
	const auto &rimLut = paletteTransparencyLookup[kInnerRimTint];

	// Illuminate interior pixels so the icon visibly lights up while active
	for (int ry = 2; ry < kSweepIconSize - 2; ++ry) {
		const int sy = topLeft.y + ry;
		if (sy < 0 || sy >= surfH)
			continue;
		uint8_t *row = out.at(0, sy);
		const bool isRimY = (ry < 5 || ry >= kSweepIconSize - 5);
		for (int rx = 2; rx < kSweepIconSize - 2; ++rx) {
			const int sx = topLeft.x + rx;
			if (sx < 0 || sx >= surfW)
				continue;
			const bool isRim = isRimY || rx < 5 || rx >= kSweepIconSize - 5;
			row[sx] = isRim ? rimLut[row[sx]] : interiorLut[row[sx]];
		}
	}

	// Crisp 2px luminous gold highlight border
	constexpr uint8_t kOuterBorderColor = PAL16_YELLOW + 0;
	constexpr uint8_t kInnerBorderColor = PAL16_YELLOW + 2;
	DrawHorizontalLine(out, topLeft, kSweepIconSize, kOuterBorderColor);
	DrawHorizontalLine(out, { topLeft.x, topLeft.y + kSweepIconSize - 1 }, kSweepIconSize, kOuterBorderColor);
	DrawVerticalLine(out, topLeft, kSweepIconSize, kOuterBorderColor);
	DrawVerticalLine(out, { topLeft.x + kSweepIconSize - 1, topLeft.y }, kSweepIconSize, kOuterBorderColor);

	DrawHorizontalLine(out, { topLeft.x + 1, topLeft.y + 1 }, kSweepIconSize - 2, kInnerBorderColor);
	DrawHorizontalLine(out, { topLeft.x + 1, topLeft.y + kSweepIconSize - 2 }, kSweepIconSize - 2, kInnerBorderColor);
	DrawVerticalLine(out, { topLeft.x + 1, topLeft.y + 1 }, kSweepIconSize - 2, kInnerBorderColor);
	DrawVerticalLine(out, { topLeft.x + kSweepIconSize - 2, topLeft.y + 1 }, kSweepIconSize - 2, kInnerBorderColor);

	DrawSpellTimerSecondsText(out, topLeft, activeTicks, UiFlags::ColorGold, shiftAboveLabel);
}

void DrawSpellTimerOverlay(const Surface &out, Point topLeft, const Player &player, SpellID spell, SpellType spellType = SpellType::Skill, bool shiftAboveLabel = false)
{
	const SpellTimerOverlay overlay = GetSpellTimerOverlay(player, spell, spellType);
	if (overlay.activeTicks > 0) {
		DrawSpellActiveOverlay(out, topLeft, overlay.activeTicks, shiftAboveLabel);
	} else if (overlay.cooldownTicks > 0 && overlay.maxCooldownTicks > 0) {
		DrawSpellCooldownRadialSweep(out, topLeft, overlay.cooldownTicks, overlay.maxCooldownTicks, shiftAboveLabel, overlay.showTenths);
	}
}

} // namespace

string_view GetSpellDisplayName(SpellID spellId, SpellType spellType)
{
	if (spellType == SpellType::Skill && spellId == SpellID::Search) {
		return pgettext("spell", "Inner Focus");
	}
	return pgettext("spell", GetSpellData(spellId).sNameText);
}

std::optional<string_view> GetClassSkillDurationCooldownLabel(SpellID spellId)
{
	switch (spellId) {
	case SpellID::ItemRepair:
	case SpellID::TrapDisarm:
	case SpellID::Search:
	case SpellID::Rage:
		return _("10s / 25s CD");
	case SpellID::StaffRecharge:
		return _("8s / 25s CD");
	default:
		return {};
	}
}

std::optional<std::string> GetClassSkillSpellBookSummary(const Player &player, SpellID spellId)
{
	switch (spellId) {
	case SpellID::ItemRepair:
		return fmt::format(
		    fmt::runtime(_("+{:d}% AC, +{:d}% Res (85%), -{:d}% dmg, no FHR")),
		    player.GetBulwarkArmorPct(),
		    player.GetBulwarkAllResBonus(),
		    player.GetBulwarkDamageReductionPct());
	case SpellID::TrapDisarm:
		return fmt::format(
		    fmt::runtime(_("Pierce, {:d}% crit, +{:d} Hit, faster bow")),
		    player.GetDeadeyeCritPct(),
		    player.GetDeadeyeToHitBonus());
	case SpellID::StaffRecharge:
		return fmt::format(
		    fmt::runtime(_("+{:d} Spell Lvls, faster cast, break imm.")),
		    player.GetArcaneSurgeSpellLevelBonus());
	case SpellID::Search:
		return fmt::format(
		    fmt::runtime(_("+{:d}% dodge, {:d}% crit, fastest atk, {:d}%/{:d}% leech")),
		    player.GetInnerFocusDodgePct(),
		    player.GetInnerFocusCritPct(),
		    player.GetInnerFocusLifeLeechPct(),
		    player.GetInnerFocusManaLeechPct());
	case SpellID::Rage:
		return fmt::format(
		    fmt::runtime(_("+{:d}% melee, faster walk/FHR, +{:d}% HP/kill")),
		    player.GetAdrenalineMeleeDamagePct(),
		    player.GetAdrenalineKillHealPct());
	default:
		return {};
	}
}

void AddClassSkillPanelDescription(const Player &player, SpellID spellId)
{
	switch (spellId) {
	case SpellID::ItemRepair:
		AddPanelString(fmt::format(
		    fmt::runtime(_("+{:d}% AC, +{:d}% All Res (85% cap)")),
		    player.GetBulwarkArmorPct(),
		    player.GetBulwarkAllResBonus()));
		AddPanelString(fmt::format(
		    fmt::runtime(_("-{:d}% damage taken, hit-recovery immunity")),
		    player.GetBulwarkDamageReductionPct()));
		break;
	case SpellID::TrapDisarm:
		AddPanelString(fmt::format(
		    fmt::runtime(_("Piercing arrows, {:d}% crit (2x), +{:d} To-Hit")),
		    player.GetDeadeyeCritPct(),
		    player.GetDeadeyeToHitBonus()));
		AddPanelString(_("Faster bow speed; passive trap disarm"));
		break;
	case SpellID::StaffRecharge:
		AddPanelString(fmt::format(
		    fmt::runtime(_("+{:d} All Spell Levels, faster cast")),
		    player.GetArcaneSurgeSpellLevelBonus()));
		AddPanelString(_("Lowers monster immunities to 75% res"));
		break;
	case SpellID::Search:
		AddPanelString(fmt::format(
		    fmt::runtime(_("+{:d}% dodge, fastest atk (unarmed/staff), walk")),
		    player.GetInnerFocusDodgePct()));
		AddPanelString(fmt::format(
		    fmt::runtime(_("{:d}% crit (2x), {:d}% life / {:d}% mana leech")),
		    player.GetInnerFocusCritPct(),
		    player.GetInnerFocusLifeLeechPct(),
		    player.GetInnerFocusManaLeechPct()));
		break;
	case SpellID::Rage:
		AddPanelString(fmt::format(
		    fmt::runtime(_("+{:d}% melee dmg, faster walk & hit recovery")),
		    player.GetAdrenalineMeleeDamagePct()));
		AddPanelString(fmt::format(
		    fmt::runtime(_("+{:d}% Max HP restored on melee kill")),
		    player.GetAdrenalineKillHealPct()));
		break;
	default:
		break;
	}
}

bool HasActiveSpellTimer(const Player &player, SpellID spell)
{
	const SpellTimerOverlay overlay = GetSpellTimerOverlay(player, spell, player._pRSplType);
	return overlay.activeTicks > 0 || overlay.cooldownTicks > 0;
}

void DrawSpell(const Surface &out)
{
	Player &myPlayer = *MyPlayer;
	SpellID spl = myPlayer._pRSpell;
	SpellType st = myPlayer._pRSplType;

	if (!IsValidSpell(spl)) {
		st = SpellType::Invalid;
		spl = SpellID::Null;
	}

	if (st == SpellType::Spell) {
		int tlvl = myPlayer.GetSpellLevel(spl);
		const SpellCheckResult check = CheckSpell(*MyPlayer, spl, st, true);
		if (check != SpellCheckResult::Success && !(spl == SpellID::Teleport && check == SpellCheckResult::Fail_Busy))
			st = SpellType::Invalid;
		if (tlvl <= 0)
			st = SpellType::Invalid;
	}

	if (leveltype == DTYPE_TOWN && st != SpellType::Invalid && !GetSpellData(spl).isAllowedInTown())
		st = SpellType::Invalid;

	SetSpellTrans(st);
	const Point position = GetMainPanel().position + Displacement { 565, 119 };
	DrawLargeSpellIcon(out, position, spl);
	DrawSpellTimerOverlay(out, { position.x, position.y - SPLICONLENGTH + 1 }, myPlayer, spl, myPlayer._pRSplType);

	std::optional<string_view> hotkeyName = GetHotkeyName(spl, myPlayer._pRSplType, true);
	if (hotkeyName)
		PrintSBookHotkey(out, position, *hotkeyName);
}

void DrawActiveSpellStatusIcons(const Surface &out)
{
	if (MyPlayer == nullptr || spselflag)
		return;

	const Player &myPlayer = *MyPlayer;
	const SpellID classSkill = myPlayer.GetReworkedClassSkill();
	if (classSkill == SpellID::Invalid
	    || (myPlayer.classSkillActiveTicks == 0 && myPlayer.classSkillCooldownTicks == 0)
	    || (myPlayer._pRSpell == classSkill && myPlayer._pRSplType == SpellType::Skill))
		return;

	const Rectangle &mainPanel = GetMainPanel();
	const Point topLeft { mainPanel.position.x + mainPanel.size.width - 62, mainPanel.position.y - 64 };
	const Point bottomLeft { topLeft.x, topLeft.y + SPLICONLENGTH - 1 };

	SetSpellTrans(SpellType::Skill);
	DrawLargeSpellIcon(out, bottomLeft, classSkill);
	DrawSpellTimerOverlay(out, topLeft, myPlayer, classSkill, SpellType::Skill);
}

void DrawSpellList(const Surface &out)
{
	InfoString = {};

	Player &myPlayer = *MyPlayer;

	for (auto &spellListItem : GetSpellListItems()) {
		const SpellID spellId = spellListItem.id;
		SpellType transType = spellListItem.type;
		int spellLevel = 0;
		const SpellData &spellDataItem = GetSpellData(spellListItem.id);
		if (leveltype == DTYPE_TOWN && !spellDataItem.isAllowedInTown()) {
			transType = SpellType::Invalid;
		}
		if (spellListItem.type == SpellType::Spell) {
			spellLevel = myPlayer.GetSpellLevel(spellListItem.id);
			if (spellLevel == 0)
				transType = SpellType::Invalid;
		}

		SetSpellTrans(transType);
		DrawLargeSpellIcon(out, spellListItem.location, spellId);
		DrawSpellTimerOverlay(out, { spellListItem.location.x, spellListItem.location.y - SPLICONLENGTH + 1 }, myPlayer, spellId, spellListItem.type, spellListItem.isSelected);

		std::optional<string_view> shortHotkeyName = GetHotkeyName(spellId, spellListItem.type, true);

		if (shortHotkeyName)
			PrintSBookHotkey(out, spellListItem.location, *shortHotkeyName);

		if (!spellListItem.isSelected)
			continue;

		uint8_t spellColor = PAL16_GRAY + 5;

		switch (spellListItem.type) {
		case SpellType::Skill: {
			spellColor = PAL16_YELLOW - 46;
			PrintSBookSpellType(out, spellListItem.location, _("Skill"), spellColor);
			const auto timing = GetClassSkillDurationCooldownLabel(spellId);
			if (timing) {
				InfoString = fmt::format(fmt::runtime(_("{:s} Skill ({:s})")), GetSpellDisplayName(spellId, spellListItem.type), *timing);
				AddClassSkillPanelDescription(myPlayer, spellId);
			} else {
				InfoString = fmt::format(fmt::runtime(_("{:s} Skill")), GetSpellDisplayName(spellId, spellListItem.type));
			}
		} break;
		case SpellType::Spell:
			if (!myPlayer.isOnLevel(0)) {
				spellColor = PAL16_BLUE + 5;
			}
			PrintSBookSpellType(out, spellListItem.location, _("Spell"), spellColor);
			InfoString = fmt::format(fmt::runtime(_("{:s} Spell")), pgettext("spell", spellDataItem.sNameText));
			if (spellId == SpellID::HolyBolt) {
				AddPanelString(_("Damages undead only"));
			}
			if (spellLevel == 0)
				AddPanelString(_("Spell Level 0 - Unusable"));
			else
				AddPanelString(fmt::format(fmt::runtime(_("Spell Level {:d}")), spellLevel));
			break;
		case SpellType::Scroll: {
			if (!myPlayer.isOnLevel(0)) {
				spellColor = PAL16_RED - 59;
			}
			PrintSBookSpellType(out, spellListItem.location, _("Scroll"), spellColor);
			InfoString = fmt::format(fmt::runtime(_("Scroll of {:s}")), pgettext("spell", spellDataItem.sNameText));
			const InventoryAndBeltPlayerItemsRange items { myPlayer };
			const int scrollCount = std::count_if(items.begin(), items.end(), [spellId](const Item &item) {
				return item.isScrollOf(spellId);
			});
			AddPanelString(fmt::format(fmt::runtime(ngettext("{:d} Scroll", "{:d} Scrolls", scrollCount)), scrollCount));
		} break;
		case SpellType::Charges: {
			if (!myPlayer.isOnLevel(0)) {
				spellColor = PAL16_ORANGE + 5;
			}
			PrintSBookSpellType(out, spellListItem.location, _("Staff"), spellColor);
			InfoString = fmt::format(fmt::runtime(_("Staff of {:s}")), pgettext("spell", spellDataItem.sNameText));
			int charges = myPlayer.InvBody[INVLOC_HAND_LEFT]._iCharges;
			AddPanelString(fmt::format(fmt::runtime(ngettext("{:d} Charge", "{:d} Charges", charges)), charges));
		} break;
		case SpellType::Invalid:
			break;
		}
		std::optional<string_view> fullHotkeyName = GetHotkeyName(spellId, spellListItem.type);
		if (fullHotkeyName) {
			AddPanelString(fmt::format(fmt::runtime(_("Spell Hotkey {:s}")), *fullHotkeyName));
		}
	}
}

std::vector<SpellListItem> GetSpellListItems()
{
	std::vector<SpellListItem> spellListItems;

	uint64_t mask;
	const Point mainPanelPosition = GetMainPanel().position;

	int x = mainPanelPosition.x + 12 + SPLICONLENGTH * SPLROWICONLS;
	int y = mainPanelPosition.y - 17;

	for (auto i : enum_values<SpellType>()) {
		Player &myPlayer = *MyPlayer;
		switch (static_cast<SpellType>(i)) {
		case SpellType::Skill:
			mask = myPlayer._pAblSpells;
			break;
		case SpellType::Spell:
			mask = myPlayer._pMemSpells;
			break;
		case SpellType::Scroll:
			mask = myPlayer._pScrlSpells;
			break;
		case SpellType::Charges:
			mask = myPlayer._pISpells;
			break;
		default:
			continue;
		}
		int8_t j = static_cast<int8_t>(SpellID::Firebolt);
		for (uint64_t spl = 1; j < MAX_SPELLS; spl <<= 1, j++) {
			if ((mask & spl) == 0)
				continue;
			int lx = x;
			int ly = y - SPLICONLENGTH;
			bool isSelected = (MousePosition.x >= lx && MousePosition.x < lx + SPLICONLENGTH && MousePosition.y >= ly && MousePosition.y < ly + SPLICONLENGTH);
			spellListItems.emplace_back(SpellListItem { { x, y }, static_cast<SpellType>(i), static_cast<SpellID>(j), isSelected });
			x -= SPLICONLENGTH;
			if (x == mainPanelPosition.x + 12 - SPLICONLENGTH) {
				x = mainPanelPosition.x + 12 + SPLICONLENGTH * SPLROWICONLS;
				y -= SPLICONLENGTH;
			}
		}
		if (mask != 0 && x != mainPanelPosition.x + 12 + SPLICONLENGTH * SPLROWICONLS)
			x -= SPLICONLENGTH;
		if (x == mainPanelPosition.x + 12 - SPLICONLENGTH) {
			x = mainPanelPosition.x + 12 + SPLICONLENGTH * SPLROWICONLS;
			y -= SPLICONLENGTH;
		}
	}

	return spellListItems;
}

void SetSpell()
{
	SpellID pSpell;
	SpellType pSplType;

	spselflag = false;
	if (!GetSpellListSelection(pSpell, pSplType)) {
		return;
	}

	Player &myPlayer = *MyPlayer;
	if (!IsPlayerSpellOwned(myPlayer, pSpell, pSplType)) {
		return;
	}
	myPlayer._pRSpell = pSpell;
	myPlayer._pRSplType = pSplType;
	SaveHeroSpellPrefs(myPlayer);

	RedrawEverything();
}

void SetSpeedSpell(size_t slot)
{
	SpellID pSpell;
	SpellType pSplType;

	if (!GetSpellListSelection(pSpell, pSplType)) {
		return;
	}
	Player &myPlayer = *MyPlayer;
	if (!IsPlayerSpellOwned(myPlayer, pSpell, pSplType)) {
		return;
	}

	if (myPlayer._pSplHotKey[slot] == pSpell && myPlayer._pSplTHotKey[slot] == pSplType) {
		// Unset spell hotkey
		myPlayer._pSplHotKey[slot] = SpellID::Invalid;
		myPlayer._pSplTHotKey[slot] = SpellType::Invalid;
		SaveHeroSpellPrefs(myPlayer);
		return;
	}

	for (size_t i = 0; i < NumHotkeys; ++i) {
		if (myPlayer._pSplHotKey[i] == pSpell && myPlayer._pSplTHotKey[i] == pSplType) {
			myPlayer._pSplHotKey[i] = SpellID::Invalid;
			myPlayer._pSplTHotKey[i] = SpellType::Invalid;
		}
	}
	myPlayer._pSplHotKey[slot] = pSpell;
	myPlayer._pSplTHotKey[slot] = pSplType;
	SaveHeroSpellPrefs(myPlayer);
}

void ToggleSpell(size_t slot)
{
	Player &myPlayer = *MyPlayer;

	const SpellID spellId = myPlayer._pSplHotKey[slot];
	const SpellType spellType = myPlayer._pSplTHotKey[slot];
	if (!IsValidSpell(spellId) || spellType == SpellType::Invalid) {
		return;
	}

	if (IsPlayerSpellOwned(myPlayer, spellId, spellType)) {
		myPlayer._pRSpell = spellId;
		myPlayer._pRSplType = spellType;
		SaveHeroSpellPrefs(myPlayer);
		RedrawEverything();
	}
}

void DoSpeedBook()
{
	spselflag = true;
	const Point mainPanelPosition = GetMainPanel().position;
	int xo = mainPanelPosition.x + 12 + SPLICONLENGTH * 10;
	int yo = mainPanelPosition.y - 17;
	int x = xo + SPLICONLENGTH / 2;
	int y = yo - SPLICONLENGTH / 2;

	Player &myPlayer = *MyPlayer;

	if (IsValidSpell(myPlayer._pRSpell)) {
		for (auto i : enum_values<SpellType>()) {
			uint64_t spells;
			switch (static_cast<SpellType>(i)) {
			case SpellType::Skill:
				spells = myPlayer._pAblSpells;
				break;
			case SpellType::Spell:
				spells = myPlayer._pMemSpells;
				break;
			case SpellType::Scroll:
				spells = myPlayer._pScrlSpells;
				break;
			case SpellType::Charges:
				spells = myPlayer._pISpells;
				break;
			default:
				continue;
			}
			uint64_t spell = 1;
			for (int j = 1; j < MAX_SPELLS; j++) {
				if ((spell & spells) != 0) {
					if (j == static_cast<int8_t>(myPlayer._pRSpell) && static_cast<SpellType>(i) == myPlayer._pRSplType) {
						x = xo + SPLICONLENGTH / 2;
						y = yo - SPLICONLENGTH / 2;
					}
					xo -= SPLICONLENGTH;
					if (xo == mainPanelPosition.x + 12 - SPLICONLENGTH) {
						xo = mainPanelPosition.x + 12 + SPLICONLENGTH * SPLROWICONLS;
						yo -= SPLICONLENGTH;
					}
				}
				spell <<= 1ULL;
			}
			if (spells != 0 && xo != mainPanelPosition.x + 12 + SPLICONLENGTH * SPLROWICONLS)
				xo -= SPLICONLENGTH;
			if (xo == mainPanelPosition.x + 12 - SPLICONLENGTH) {
				xo = mainPanelPosition.x + 12 + SPLICONLENGTH * SPLROWICONLS;
				yo -= SPLICONLENGTH;
			}
		}
	}

	SetCursorPos({ x, y });
}

} // namespace devilution
