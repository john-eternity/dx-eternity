#pragma once

#include <cstdint>
#include <string>

#include "dvlnet/base.h"
#include "net/realm_protocol.hpp"

namespace devilution {
namespace net {

/**
 * @brief NAT-free 2-4 player Closed Realm co-op transport layered over the
 *        authenticated dx-eternity-realm TCP session (OP_GAME_RELAY_SEND_REQ 0x0328,
 *        OP_GAME_RELAY_PACKET_NOTIFY 0x0329, OP_GAME_RELAY_PEERS_NOTIFY 0x032A).
 */
class realm_relay : public base {
public:
	realm_relay();
	~realm_relay() override = default;

	int create(std::string addrstr) override;
	int join(std::string addrstr) override;

	void poll() override;
	void send(packet &pkt) override;

	bool SNetLeaveGame(int type) override;
	bool SNetDropPlayer(int playerid, uint32_t flags) override;

	void setup_password(std::string pw) override;
	void clear_password() override;
	std::string make_default_gamename() override;

protected:
	bool IsGameHost() override;

private:
	static uint8_t LowestSetSlot(uint8_t mask, uint8_t fallback);
	void ApplyPeersNotify(const realm::GameRelayPeersNotifyPayload &peers);
	void DrainPeersUpdates();

	uint8_t knownActiveSlotMask_ = 0;
	uint8_t hostSlot_ = 0;
	bool isGameHost_ = false;
	bool isJoinedSession_ = false;
	uint32_t txSampleCount_ = 0;
	uint32_t txMessageLogCount_ = 0;
	uint32_t rxSampleCount_ = 0;
	uint32_t rxMessageLogCount_ = 0;
};

} // namespace net
} // namespace devilution
