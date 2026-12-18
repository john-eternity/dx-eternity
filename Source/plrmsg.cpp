/**
 * @file plrmsg.cpp
 *
 * Implementation of functionality for printing the ingame chat messages.
 */
#include "plrmsg.h"

#include <algorithm>
#include <cstdint>

#include <fmt/format.h>

#include "control.h"
#include "engine/render/reliquary_mist.h"
#include "engine/render/text_render.hpp"
#include "inv.h"
#include "qol/chatlog.h"
#include "qol/stash.h"
#include "utils/class_color_spans.hpp"
#include "utils/language.h"
#include "utils/utf8.hpp"

namespace devilution {

namespace {

struct PlayerMessage {
	/** Time message was recived */
	Uint32 time;
	/** The default text color */
	UiFlags style;
	/** The text message to display on screen */
	std::string text;
	/** First portion of text that should be rendered in class color */
	string_view from;
	/** Color for the sender prefix */
	UiFlags fromStyle = UiFlags::ColorWhitegold;
	/** Whether whole-word class names inside system messages should be color-coded */
	bool colorizeClassNames = false;
	/** The line height of the text */
	int lineHeight;
};

UiFlags ClassColorKindToUiFlag(ClassColorKind kind, UiFlags fallback)
{
	switch (kind) {
	case ClassColorKind::Warrior:
		return UiFlags::ColorGold;
	case ClassColorKind::Rogue:
		return UiFlags::ColorYellow;
	case ClassColorKind::Mage:
		return UiFlags::ColorBlue;
	case ClassColorKind::Monk:
		return UiFlags::ColorGreen;
	case ClassColorKind::Bard:
		return UiFlags::ColorPurple;
	case ClassColorKind::Slayer:
		return UiFlags::ColorRed;
	case ClassColorKind::Default:
	default:
		return fallback;
	}
}

std::array<PlayerMessage, 8> Messages;

int CountLinesOfText(string_view text)
{
	return 1 + std::count(text.begin(), text.end(), '\n');
}

PlayerMessage &GetNextMessage()
{
	std::move_backward(Messages.begin(), Messages.end() - 1, Messages.end()); // Push back older messages

	return Messages.front();
}

} // namespace

void plrmsg_delay(bool delay)
{
	static uint32_t plrmsgTicks;

	if (delay) {
		plrmsgTicks = -SDL_GetTicks();
		return;
	}

	plrmsgTicks += SDL_GetTicks();
	for (PlayerMessage &message : Messages)
		message.time += plrmsgTicks;
}

UiFlags GetPlayerClassNameColor(HeroClass heroClass)
{
	switch (heroClass) {
	case HeroClass::Warrior:
		return UiFlags::ColorGold; // #C69B6D bronze/tan
	case HeroClass::Sorcerer:
		return UiFlags::ColorBlue; // #3FC7EB mage blue
	case HeroClass::Rogue:
		return UiFlags::ColorYellow; // #FFF468 rogue yellow
	case HeroClass::Monk:
		return UiFlags::ColorGreen; // #00FF98 monk green
	case HeroClass::Barbarian:
		return UiFlags::ColorRed; // #C41E3A slayer crimson
	case HeroClass::Bard:
		return UiFlags::ColorPurple; // #D4A3FF bard purple
	default:
		return UiFlags::ColorWhitegold;
	}
}

void EventPlrMsg(string_view text, UiFlags style)
{
	PlayerMessage &message = GetNextMessage();

	message.style = style;
	message.fromStyle = UiFlags::ColorWhitegold;
	message.colorizeClassNames = !HasAnyOf(style, UiFlags::ColorPurple);
	message.time = SDL_GetTicks();
	message.text = std::string(text);
	message.from = string_view(message.text.data(), 0);
	message.lineHeight = GetLineHeight(message.text, GameFont12) + 3;
	AddMessageToChatLog(text, nullptr, style);
}

void SendPlrMsg(Player &player, string_view text)
{
	PlayerMessage &message = GetNextMessage();

	std::string from = fmt::format(fmt::runtime(_("{:s} (lvl {:d}): ")), player._pName, player._pLevel);

	message.style = UiFlags::ColorWhite;
	message.fromStyle = GetPlayerClassNameColor(player._pClass);
	message.colorizeClassNames = false;
	message.time = SDL_GetTicks();
	message.text = from + std::string(text);
	message.from = string_view(message.text.data(), from.size());
	message.lineHeight = GetLineHeight(message.text, GameFont12) + 3;
	AddMessageToChatLog(text, &player);
}

void InitPlrMsg()
{
	Messages = {};
}

void DrawPlrMsg(const Surface &out)
{
	if (ChatLogFlag)
		return;

	int x = 10;
	int y = GetMainPanel().position.y - 13;
	int width = gnScreenWidth - 20;

	if (!talkflag && IsLeftPanelOpen()) {
		x += GetLeftPanel().position.x + GetLeftPanel().size.width;
		width -= GetLeftPanel().size.width;
	}
	if (!talkflag && IsRightPanelOpen())
		width -= gnScreenWidth - GetRightPanel().position.x;

	if (width < 300)
		return;

	width = std::min(540, width);

	for (PlayerMessage &message : Messages) {
		if (message.text.empty())
			break;
		if (!talkflag && SDL_GetTicks() - message.time >= 10000)
			break;

		std::string text = WordWrapString(message.text, width);
		int chatlines = CountLinesOfText(text);
		y -= message.lineHeight * chatlines;

		DrawHalfTransparentRectTo(out, x - 3, y, width + 6, message.lineHeight * chatlines);
		ReliquaryMistMarkTransRect(out, x - 3, y, width + 6, message.lineHeight * chatlines);
		if (message.colorizeClassNames && HasClassColorSpan(text)) {
			const auto spans = SplitClassColorSpans(text);
			std::string fmtStr;
			fmtStr.reserve(text.size() + spans.size() * 4);
			std::vector<DrawStringFormatArg> args;
			args.reserve(spans.size());
			for (const ClassColorSpan &span : spans) {
				if (span.kind == ClassColorKind::Default) {
					for (char c : span.text) {
						if (c == '{' || c == '}')
							fmtStr.push_back(c);
						fmtStr.push_back(c);
					}
				} else {
					fmtStr += "{" + std::to_string(args.size()) + "}";
					args.emplace_back(span.text, ClassColorKindToUiFlag(span.kind, message.style));
				}
			}
			DrawStringWithColors(out, fmtStr, args, { { x, y }, { width, 0 } }, message.style, 1, message.lineHeight);
		} else {
			DrawString(out, text, { { x, y }, { width, 0 } }, message.style, 1, message.lineHeight);
		}
		if (!message.from.empty())
			DrawString(out, message.from, { { x, y }, { width, 0 } }, message.fromStyle, 1, message.lineHeight);
	}
}

} // namespace devilution
