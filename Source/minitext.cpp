/**
 * @file minitext.cpp
 *
 * Implementation of scrolling dialog text.
 */
#include <cstdint>
#include <string>
#include <vector>

#include "diablo.h"
#include "DiabloUI/ui_flags.hpp"
#include "control.h"
#include "engine.h"
#include "engine/clx_sprite.hpp"
#include "engine/dx.h"
#include "engine/load_cel.hpp"
#include "engine/render/clx_render.hpp"
#include "engine/render/reliquary_mist.h"
#include "engine/render/text_render.hpp"
#include "levels/reliquary_wfc.h"
#include "playerdat.hpp"
#include "textdat.h"
#include "utils/language.h"
#include "utils/stdcompat/optional.hpp"
#include "utils/stdcompat/string_view.hpp"

namespace devilution {

bool qtextflag;

_sfx_id ResolveReliquaryJournalSfx(HeroClass heroClass)
{
	switch (heroClass) {
	case HeroClass::Warrior:
		return PS_WARR7;
	case HeroClass::Rogue:
	case HeroClass::Bard:
	case HeroClass::Barbarian:
		return PS_ROGUE7;
	case HeroClass::Sorcerer:
		return PS_RELQ_JOURNAL_MAGE;
	case HeroClass::Monk:
		return SFX_NONE;
	}
	return PS_WARR7;
}

_speech_id ResolveReliquaryJournalSpeechId(HeroClass heroClass)
{
	switch (heroClass) {
	case HeroClass::Rogue:
	case HeroClass::Bard:
	case HeroClass::Barbarian:
		return TEXT_RELIQUARY_ASTRAL_JOURNAL_ROGUE;
	case HeroClass::Warrior:
	case HeroClass::Sorcerer:
	case HeroClass::Monk:
		return TEXT_RELIQUARY_ASTRAL_JOURNAL;
	}
	return TEXT_RELIQUARY_ASTRAL_JOURNAL;
}

uint32_t GetReliquaryJournalTargetDurationMs(HeroClass heroClass)
{
	switch (heroClass) {
	case HeroClass::Warrior:
		return 31000U;
	case HeroClass::Rogue:
	case HeroClass::Bard:
	case HeroClass::Barbarian:
		return 33000U;
	case HeroClass::Sorcerer:
		return 38000U;
	case HeroClass::Monk:
		return 33000U;
	}
	return 33000U;
}

namespace {

/** Vertical speed of the scrolling text in ms/px */
int qtextSpd;
/** Start time of scrolling */
Uint32 ScrollStart;
/** Graphics for the window border */
OptionalOwnedClxSpriteList pTextBoxCels;

/** Pixels for a line of text and the empty space under it. */
const int LineHeight = 38;

std::vector<std::string> TextLines;

void LoadText(string_view text)
{
	TextLines.clear();

	if (HeadlessMode) {
		constexpr size_t kHeadlessWrapCols = 36;
		std::string current;
		size_t pos = 0;
		while (pos < text.size()) {
			if (text[pos] == '\n') {
				TextLines.push_back(current);
				current.clear();
				++pos;
				continue;
			}
			size_t wordEnd = pos;
			while (wordEnd < text.size() && text[wordEnd] != ' ' && text[wordEnd] != '\n')
				++wordEnd;
			const std::string word(text.substr(pos, wordEnd - pos));
			if (!current.empty() && current.size() + 1 + word.size() > kHeadlessWrapCols) {
				TextLines.push_back(current);
				current = word;
			} else {
				if (!current.empty())
					current.push_back(' ');
				current += word;
			}
			pos = wordEnd;
			if (pos < text.size() && text[pos] == ' ')
				++pos;
		}
		if (!current.empty() || TextLines.empty())
			TextLines.push_back(current);
		return;
	}

	const std::string paragraphs = WordWrapString(text, 543, GameFont30);

	size_t previous = 0;
	while (true) {
		size_t next = paragraphs.find('\n', previous);
		TextLines.emplace_back(paragraphs.substr(previous, next - previous));
		if (next == std::string::npos)
			break;
		previous = next + 1;
	}
}

/**
 * @brief Calculate the speed the current text should scroll to match the given audio
 * @param nSFX The index of the sound in the sgSFX table
 * @param fallbackDurationMs Optional exact target duration in ms when audio is unavailable
 * @return ms/px
 */
uint32_t CalculateTextSpeed(int nSFX, uint32_t fallbackDurationMs = 0U)
{
	const int numLines = TextLines.size();

#ifndef NOSOUND
	Uint32 sfxFrames = GetSFXLength(nSFX);
#else
	// Sound is disabled -- use explicit target duration or estimate from line count.
	Uint32 sfxFrames = fallbackDurationMs != 0U ? fallbackDurationMs : (static_cast<Uint32>(numLines) * 3000U);
#endif
	if (sfxFrames == 0) {
		// Missing .wav (e.g. Monk without monk07.wav) or silent-text fallback.
		sfxFrames = fallbackDurationMs != 0U ? fallbackDurationMs : (static_cast<Uint32>(numLines) * 3000U);
	}

	uint32_t textHeight = LineHeight * numLines;
	textHeight += LineHeight * 5; // adjust so when speaker is done two line are left
	assert(textHeight != 0);

	return std::max<uint32_t>(1U, sfxFrames / textHeight);
}

int CalculateTextPosition()
{
	uint32_t currTime = SDL_GetTicks();

	int y = (currTime - ScrollStart) / qtextSpd - 260;

	int textHeight = LineHeight * TextLines.size();
	if (y >= textHeight)
		qtextflag = false;

	return y;
}

/**
 * @brief Draw the current text in the quest dialog window
 */
void DrawQTextContent(const Surface &out)
{
	int y = CalculateTextPosition();

	const int sx = GetUIRectangle().position.x + 48;
	const int sy = 0 - (y % LineHeight);

	const unsigned int skipLines = y / LineHeight;

	for (int i = 0; i < 8; i++) {
		const unsigned int lineNumber = skipLines + i;
		if (lineNumber >= TextLines.size()) {
			continue;
		}

		const std::string &line = TextLines[lineNumber];
		if (line.empty()) {
			continue;
		}

		DrawString(out, line, { { sx, sy + i * LineHeight }, { 543, LineHeight } }, UiFlags::FontSize30 | UiFlags::ColorGold);
	}
}

} // namespace

void FreeQuestText()
{
	pTextBoxCels = std::nullopt;
}

void InitQuestText()
{
	pTextBoxCels = LoadCel("data\\textbox", 591);
}

void InitQTextMsg(_speech_id m)
{
	_sfx_id sfxnr = Speeches[m].sfxnr;
	uint32_t fallbackDurationMs = 0U;
	const _sfx_id *classSounds = herosounds[static_cast<size_t>(MyPlayer->_pClass)];
	if (m == TEXT_RELIQUARY_ASTRAL_JOURNAL || m == TEXT_RELIQUARY_ASTRAL_JOURNAL_ROGUE) {
		m = ResolveReliquaryJournalSpeechId(MyPlayer->_pClass);
		sfxnr = ResolveReliquaryJournalSfx(MyPlayer->_pClass);
		fallbackDurationMs = GetReliquaryJournalTargetDurationMs(MyPlayer->_pClass);
	} else {
		switch (sfxnr) {
		case PS_WARR1:
			sfxnr = classSounds[static_cast<size_t>(HeroSpeech::ChamberOfBoneLore)];
			break;
		case PS_WARR10:
			sfxnr = classSounds[static_cast<size_t>(HeroSpeech::ValorLore)];
			break;
		case PS_WARR11:
			sfxnr = classSounds[static_cast<size_t>(HeroSpeech::HallsOfTheBlindLore)];
			break;
		case PS_WARR12:
			sfxnr = classSounds[static_cast<size_t>(HeroSpeech::WarlordOfBloodLore)];
			break;
		case PS_WARR54:
			sfxnr = classSounds[static_cast<size_t>(HeroSpeech::InSpirituSanctum)];
			break;
		case PS_WARR55:
			sfxnr = classSounds[static_cast<size_t>(HeroSpeech::PraedictumOtium)];
			break;
		case PS_WARR56:
			sfxnr = classSounds[static_cast<size_t>(HeroSpeech::EfficioObitusUtInimicus)];
			break;
		default:
			break;
		}
	}
	if (Speeches[m].scrlltxt) {
		QuestLogIsOpen = false;
		LoadText(_(Speeches[m].txtstr));
		qtextflag = true;
		qtextSpd = CalculateTextSpeed(sfxnr, fallbackDurationMs);
		ScrollStart = SDL_GetTicks();
	}
	if (sfxnr != SFX_NONE)
		PlaySFX(sfxnr);
}

void DrawQTextBack(const Surface &out)
{
	const Point uiPosition = GetUIRectangle().position;
	ClxDraw(out, uiPosition + Displacement { 24, 327 }, (*pTextBoxCels)[0]);
	DrawHalfTransparentRectTo(out, uiPosition.x + 27, uiPosition.y + 28, 585, 297);
	ReliquaryMistMarkTransRect(out, uiPosition.x + 27, uiPosition.y + 28, 585, 297);
}

void DrawQText(const Surface &out)
{
	DrawQTextBack(out);
	DrawQTextContent(out.subregionY(GetUIRectangle().position.y + 49, 260));
}

} // namespace devilution
