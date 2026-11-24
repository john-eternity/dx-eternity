/**
 * @file realm_trade.h
 * @brief Task A12: Closed Realm Server-Authoritative 2-Player Escrow Trade Window UI.
 */

#pragma once

#include <cstdint>
#include <string>

#include <SDL.h>

#include "engine/point.hpp"
#include "engine/surface.hpp"
#include "utils/stdcompat/string_view.hpp"

namespace devilution {

extern bool IsRealmTradeOpen;

/**
 * @brief Initiates or accepts a Closed Realm escrow trade with a player by name.
 *        If name is empty and an incoming trade request is pending, accepts the pending request.
 */
bool TryInitiateRealmTradeByName(string_view name, std::string &outFeedback);

/**
 * @brief Initiates or accepts a Closed Realm escrow trade with a player in the given multiplayer slot (0..3).
 */
bool TryInitiateRealmTradeBySlot(uint8_t slot);

/**
 * @brief Polls incoming async trade events (0x0321/0x0323/0x0325/0x0327) and enforces town/connection guards.
 */
void TickRealmTrade();

/**
 * @brief Closes the Trade Window and optionally sends OP_TRADE_CANCEL_REQ to the server.
 */
void CloseRealmTrade(bool sendCancelRpc);

/**
 * @brief Renders the Escrow Trade Window inside GetLeftPanel() (320x352).
 */
void DrawRealmTrade(const Surface &out);

/**
 * @brief Handles left-clicks inside GetLeftPanel() when the Trade Window is open.
 */
bool CheckRealmTradeClick(Point mousePosition);

/**
 * @brief Handles mouse hover highlights and bottom-bar item tooltips inside the Trade Window.
 */
void CheckRealmTradeHLight(Point mousePosition);

/**
 * @brief Toggles a backpack inventory item (INVITEM_INV_FIRST..INVITEM_INV_LAST) in/out of Your Offer.
 */
bool ToggleInventoryItemInRealmTrade(int invItemSlot);

/**
 * @brief Returns true if the given 0-based InvList index is currently staged in Your Offer.
 */
bool IsInventoryItemOfferedInRealmTrade(int invListIdx);

/**
 * @brief Returns true if the Trade Window's manual Gold input field currently has keyboard focus.
 */
bool IsRealmTradeGoldInputActive();

/**
 * @brief Handles key presses (Backspace, Enter, Escape, digits) while the Gold input field is focused.
 */
void HandleRealmTradeKeyPress(SDL_Keycode vkey);

/**
 * @brief Handles SDL_TEXTINPUT numeric digits while the Gold input field is focused.
 */
void HandleRealmTradeTextInput(string_view text);

/**
 * @brief Commits and unfocuses the Gold input field if currently active (e.g. clicking outside the panel).
 */
void CommitRealmTradeGoldInputIfActive();

/**
 * @brief Returns true if an unsolicited incoming Closed Realm trade invite banner is currently pending.
 */
bool HasPendingRealmTradeInvite();

/**
 * @brief Renders the floating top-center Gothic Accept/Decline banner for an incoming trade invite.
 */
void DrawRealmTradeInvitePopup(const Surface &out);

/**
 * @brief Handles mouse clicks on the incoming trade invite Accept/Decline banner (consumes box clicks).
 */
bool CheckRealmTradeInviteClick(Point mousePosition);

/**
 * @brief Handles Y/Enter (Accept) and N/Esc (Decline) shortcuts for an incoming trade invite.
 */
bool HandleRealmTradeInviteKeyPress(SDL_Keycode vkey);

} // namespace devilution
