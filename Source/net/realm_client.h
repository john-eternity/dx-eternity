/**
 * @file realm_client.h
 * @brief Closed Realm (dx-eternity-realm) client networking, authentication, binary attestation,
 *        Server-Vault character/stash persistence, game session registry, and drop oracle hooks.
 */

#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#include "engine/point.hpp"
#include "items.h"
#include "levels/gendung.h"
#include "monster.h"
#include "net/realm_async_item_rpc.hpp"
#include "net/realm_outbound_queue.hpp"
#include "net/realm_protocol.hpp"
#include "net/realm_session_inbox.hpp"
#include "objects.h"
#include "pack.h"
#include "player.h"

namespace devilution {

extern bool gbIsClosedRealm;

class RealmClient {
public:
	RealmClient();
	~RealmClient();

	RealmClient(const RealmClient &) = delete;
	RealmClient &operator=(const RealmClient &) = delete;

	static constexpr std::size_t kMaxRealmHostInputLength = 128;
	static bool ParseRealmHostPort(const std::string &input, uint16_t defaultPort, std::string &outHost, uint16_t &outPort);
	void SetServerEndpoint(std::string host, uint16_t port = realm::DefaultRealmPort);
	const std::string &GetHost() const { return serverHost_; }
	uint16_t GetPort() const { return serverPort_; }

	bool IsConnected() const { return connected_.load(std::memory_order_acquire); }
	bool IsAuthenticated() const { return authenticated_.load(std::memory_order_acquire); }
	uint64_t GetAccountId() const { return accountId_; }
	const std::string &GetUsername() const { return username_; }

	bool InitializeGuard();
	bool IsGuardInitialized() const { return guardInitialized_.load(std::memory_order_acquire); }
	void SetInGameGuardVerificationArmed(bool armed);
	void SealLocalPlayerGuardStats();
	void VerifyLocalPlayerGuardCanaries();

	void Disconnect();
	void RequestCancelConnect() noexcept;
	void ClearCancelConnect() noexcept;
	bool IsConnectCancelRequested() const noexcept;

	bool RegisterAccount(const std::string &username, const std::string &password, std::string &outError);
	bool LoginAccount(const std::string &username, const std::string &password, std::string &outError);

	// Server-Vault Character & Stash Management
	bool ListHeroes(std::vector<realm::HeroSummaryInfo> &outHeroes, std::string &outError);
	bool CreateHero(const std::string &heroName, uint8_t heroClass, realm::HeroSummaryInfo &outSummary, PlayerPack &outPack, std::string &outError);
	std::string GetLastHeroCreateError() const;
	bool DeleteHero(uint64_t charId, std::string &outError);
	bool LoadHero(uint64_t charId, PlayerPack &outPack, std::string &outError);
	bool SaveHero(uint64_t charId, const PlayerPack &pack, std::string &outError);
	bool SaveHeroAsync(uint64_t charId, const PlayerPack &pack);
	bool IsAsyncHeroSaveInFlight() const;
	void WaitForPendingAsyncHeroSave();

	bool LoadStashFromRealm();
	bool SaveStashToRealm();

	void SetSlotCharId(uint32_t saveNum, uint64_t charId);
	uint64_t GetSlotCharId(uint32_t saveNum) const;
	void ClearSlotCharIds();
	void CacheSlotHeroPack(uint32_t saveNum, const PlayerPack &pack);
	bool GetFallbackHeroPack(uint32_t saveNum, uint64_t charId, PlayerPack &outPack);
	bool GetSlotHeroSummary(uint32_t saveNum, realm::HeroSummaryInfo &outSummary) const;
	void SetActiveCharId(uint64_t charId) { activeCharId_ = charId; }
	uint64_t GetActiveCharId() const { return activeCharId_; }
	uint64_t GetActiveGameId() const { return activeGameId_; }
	uint32_t GetActiveGameSeed() const { return activeGameSeed_; }
	uint8_t GetActivePlayerSlot() const { return activePlayerSlot_; }
	uint8_t GetActiveGameDifficulty() const { return activeGameDifficulty_; }
	uint8_t GetActiveGameTickRate() const { return activeGameTickRate_; }
	uint8_t GetActiveGameSpeed() const { return activeGameSpeed_; }
	uint8_t GetActiveGameMaxPlayers() const { return activeGameMaxPlayers_; }
	bool GetActiveGameIsHellfire() const { return activeGameIsHellfire_; }
	void WriteLocalCharacterBackup(const PlayerPack &pack);

	// Game Session & Oracle Operations
	bool ListGames(
	    std::vector<realm::GameLobbyInfo> &outGames,
	    std::string &outError,
	    const realm::GameListFilterRequestPayload *filter = nullptr);
	bool CreateGame(
	    const std::string &gameName,
	    const std::string &gamePassword,
	    uint8_t difficulty,
	    uint8_t tickRate,
	    realm::GameCreateOrJoinResponsePayload &outResp,
	    std::string &outError,
	    uint8_t maxPlayers = static_cast<uint8_t>(realm::MaxPlayersPerGame),
	    uint8_t gameSpeed = realm::GameSpeedFast,
	    uint8_t levelDiffEnabled = 0,
	    uint8_t levelDiffRange = 0);
	bool JoinGame(const std::string &gameName, const std::string &gamePassword, realm::GameCreateOrJoinResponsePayload &outResp, std::string &outError);

	bool NotifyFloorTransition(uint8_t targetFloor, Point pos);
	bool EnsureServerFloorSynced(uint8_t expectedFloor, std::string *outError = nullptr);
	uint8_t GetCurrentServerFloor() const;
	bool IsServerFloorSynced() const;
	void ResetMonsterCombatTracking(bool resetFloorEnteredTime = false);
	void ResetMonsterCombatSlot(size_t monsterId);
	void RecordMonsterDamage(const Monster &monster, int rawFixedPointDamage, bool recordMaxHit = true);
#ifdef BUILD_TESTING
	struct TestMonsterCombatSnapshot {
		uint64_t firstDamageTimeMs = 0;
		int32_t maxSingleHitDealt = 0;
		int32_t localDamageDealt = 0;
		bool localPlayerDamaged = false;
	};
	TestMonsterCombatSnapshot TestGetMonsterCombatSnapshot(size_t monsterId) const;
#endif
	bool ShouldGrantCoopAssistXp(const Monster &monster, const Player *killer) const;
	static realm::MonsterDropRequestPayload BuildMonsterDropRequest(
	    const Monster &monster,
	    uint64_t gameId,
	    uint8_t level,
	    int32_t localDamageDealt,
	    int32_t maxSingleHitDealt,
	    uint32_t combatMs);
	bool HandleMonsterKill(const Monster &monster, bool sendmsg, const Player *killer = nullptr);
	bool RequestChestDrop(uint8_t level, uint8_t tileX, uint8_t tileY, uint8_t chestQuality, uint16_t objectIndex, realm::DungeonContainerType containerType = realm::DungeonContainerType::ChestStandard);
	bool HandleChestOpen(const Object &chest, bool sendLootMsg, realm::DungeonContainerType containerType = realm::DungeonContainerType::ChestStandard);
	bool NotifyItemPickup(const Item &item);
	bool NotifyItemDrop(const Item &item, Point pos);
	bool RequestItemPickupAsync(int itemIndex, bool autoPlace);
	bool RequestHeroItemDropAsync(Player &player, Point itemTile, bool syncPutCmd);
	bool IsAsyncItemRpcInFlight() const;
	bool IsAsyncItemDropMatching(const Item &item) const;
	void MarkDeferredHeroSave(bool forceSave);
	bool ConsumeDeferredHeroSave(bool &outForceSave);
	bool ShouldFlushTrailingAsyncHeroSave(uint32_t nowMs, bool holdItemBlocked) const;
	void MarkTrailingAsyncHeroSavePending();
	void ClearTrailingAsyncHeroSavePending();
	void WaitForPendingAsyncItemRpc(bool flushDeferredSave = true);
	bool RequestShopBuy(
	    const Item &vendorItem,
	    Item &outPurchasedItem,
	    uint64_t &outItemUid,
	    uint32_t &outGoldCost,
	    int32_t &outRemainingGold,
	    uint16_t &outStatus,
	    std::string &outError);
	bool RequestItemRepair(
	    const Item &damagedItem,
	    bool isEquippedSlot,
	    Item &outRepairedItem,
	    uint32_t &outGoldCost,
	    int32_t &outRemainingGold,
	    uint16_t &outStatus,
	    std::string &outError);
	bool RequestShopSell(
	    const Item &soldItem,
	    uint32_t &outGoldEarned,
	    int32_t &outRemainingGold,
	    uint64_t &outRetiredUid,
	    uint16_t &outStatus,
	    std::string &outError);

	bool SendRawRpc(
	    realm::RealmOpcode reqOpcode,
	    const void *reqPayload,
	    uint32_t reqLen,
	    realm::RealmOpcode expectedRespOpcode,
	    void *outResp,
	    uint32_t outRespLen);

	// Task A14: NAT-Free 2-4 Player Server-Relayed Co-Op Transport
	struct RelayIncomingPacket {
		uint64_t gameId = 0;
		uint8_t senderSlot = 0;
		uint8_t packetFlags = 0;
		std::vector<uint8_t> payload;
	};

	bool SendRelayPacket(uint8_t targetMask, uint8_t packetFlags, const uint8_t *data, uint16_t len);
	bool PollAsyncPackets();
	bool PopRelayPacket(RelayIncomingPacket &outPacket);
	bool ConsumePeersUpdate(realm::GameRelayPeersNotifyPayload &outPeers);
	bool GetLatestPeersState(realm::GameRelayPeersNotifyPayload &outPeers) const;
	void ClearActiveGameRelayState();

	// Task A12: Server-Authoritative 2-Player Escrow Trade
	struct TradeAsyncEvent {
		realm::RealmOpcode opcode = realm::RealmOpcode::OP_PING;
		realm::TradeRequestResponsePayload requestResp {};
		realm::TradeUpdateNotifyPayload updateNotify {};
		realm::TradeFinalizeResponsePayload finalizeResp {};
		realm::TradeCancelResponsePayload cancelResp {};
	};

	uint64_t GetPeerCharIdBySlot(uint8_t slot) const;
	int GetPeerSlotByCharId(uint64_t charId) const;
	uint64_t GetPeerCharIdByName(const std::string &name, std::string *outExactName = nullptr) const;
	std::string GetPeerNameByCharId(uint64_t charId) const;
	uint64_t LookupOwnedItemUid(const Item &item) const;

	bool RequestTrade(
	    uint64_t targetCharId,
	    realm::TradeRequestResponsePayload &outResp,
	    std::string &outError);
	bool SetTradeOffer(
	    uint64_t tradeId,
	    uint32_t offeredGold,
	    const std::vector<Item> &items,
	    const std::vector<uint64_t> &itemUids,
	    bool pollOnly,
	    realm::TradeUpdateNotifyPayload &outNotify,
	    std::string &outError);
	bool ConfirmTrade(
	    uint64_t tradeId,
	    uint64_t expectedOfferHash,
	    realm::TradeFinalizeResponsePayload &outResp,
	    std::string &outError);
	bool CancelTrade(
	    uint64_t tradeId,
	    realm::TradeCancelResponsePayload &outResp,
	    std::string &outError);
	bool PopTradeEvent(TradeAsyncEvent &outEvent);
	bool ConsumePendingTradeIncoming(realm::TradeIncomingNotifyPayload &outNotify);
	bool ConsumePendingTradeCancel(realm::TradeCancelNotifyPayload &outNotify);

	// Lobby Live Chat & Channel Roster (0x0401..0x0407)
	bool JoinChatChannel(
	    uint64_t charId,
	    uint8_t channelId,
	    realm::ChatChannelFeedResponsePayload &outFeed,
	    std::string &outError);
	bool SendChatMessage(
	    uint8_t channelId,
	    std::string_view text,
	    realm::ChatSendResponsePayload &outResp,
	    std::string &outError);
	bool SubmitFeedback(
	    std::string_view category,
	    std::string_view message,
	    std::string &outError,
	    uint16_t *outStatusCode = nullptr,
	    uint8_t channelId = realm::CHAT_CHANNEL_PRIVATE_INBOX_ONLY);
	bool PollChatMessages(
	    uint8_t channelId,
	    uint64_t afterMessageId,
	    realm::ChatChannelFeedResponsePayload &outFeed,
	    std::string &outError);
	bool ConsumeChatRosterUpdate(realm::ChatChannelRosterNotifyPayload &outRoster);
	bool GetLatestChatRoster(realm::ChatChannelRosterNotifyPayload &outRoster) const;
	bool GetRealmStats(realm::RealmStatsResponsePayload &outStats, std::string *errorOut = nullptr);
	bool GetChatRosterPings(uint8_t channelId, realm::ChatRosterPingsResponsePayload &outResp, std::string *errorOut = nullptr);
	bool GetServerTime(realm::ServerTimeResponsePayload &outResp, std::string *errorOut = nullptr);
	bool GetServerInfo(realm::ServerInfoResponsePayload &outResp, std::string *errorOut = nullptr);
	std::string GetCachedServerVersion() const;
	void ClearCachedServerVersion();

	// Task A41: Anonymous Server Polls (0x040C..0x040F)
	bool GetActivePoll(realm::PollActiveResponsePayload &outPoll, std::string *errorOut = nullptr);
	bool VoteActivePoll(uint32_t pollId, uint8_t optionIndex, realm::PollActiveResponsePayload &outPoll, std::string *errorOut = nullptr);

	// Task A42: Live Friends List & Online / In-Game Status (0x0410..0x0413)
	bool GetFriendsList(realm::FriendListResponsePayload &outList, std::string *errorOut = nullptr);
	bool FriendAction(realm::FriendActionKind action, std::string_view targetName, realm::FriendActionResponsePayload &outResp, std::string *errorOut = nullptr);

	// Task A45: Shared Chat Watermark & In-Game Cross-Game Whispers / Announcements (0xFF Private Inbox)
	uint64_t GetSharedChatWatermark() const;
	void AdvanceSharedChatWatermark(uint64_t messageId);
	std::string GetLastWhisperSender() const;
	void SetLastWhisperSender(std::string_view sender);
	bool PollInGamePrivateInboxNow();
	void TickInGamePrivateInbox();
	bool HandleInGameRealmChatCommand(std::string_view rawInput);
	static bool IsForwardableInGameRealmSlashCommand(std::string_view rawInput);
	std::vector<realm::ChatMessageEntry> DrainInGameSessionInbox();
	void ClearInGameSessionInbox();

	bool SendKeepalivePing();
	void TickKeepalive();
	void PumpAsyncRealmReplies(bool allowDeferredSaveFlush = true);
	std::optional<uint32_t> GetPingMs() const;

	// Batch 2 (Server P2.1): Immediate In-Game Disconnect Enforcement & One-Shot Post-Disconnect Lobby Exit Save
	void MarkInGameDisconnected(const std::string &reason, bool allowOneShotExitSave = true);
	bool HasInGameDisconnectPending() const;
	void ConsumeInGameDisconnect(std::string &outReason, bool &outAllowOneShotExitSave);
	void StagePostDisconnectExitSave(uint64_t charId, const PlayerPack &pack);
	void StagePostDisconnectStashSave();
	bool TryOneShotLobbyExitSave(uint32_t saveNum, std::string &outError);
	bool CanResumeSession() const;
	bool TryResumeLobbySession(std::string &outError);
	std::string GetLastDisconnectError() const;
	void SetPendingLobbyNotice(const std::string &notice);
	bool ConsumePendingLobbyNotice(std::string &outNotice);

private:
	enum class AsyncReplyKind : uint8_t {
		None = 0,
		Ping,
		MonsterDrop,
		ChestDrop,
		HeroSave,
		PrivateInboxPoll,
		ItemPickup,
		ItemDrop,
	};

	struct SyncConnectResult {
		bool done = false;
		bool ok = false;
		bool wipeResumeToken = false;
		std::string error;
	};

	struct SyncRpcResult {
		bool done = false;
		bool ok = false;
		bool wipeResumeToken = false;
		realm::RealmPacketHeader hdr {};
		std::vector<uint8_t> payload;
		std::string error;
	};

	struct SyncBarrier {
		bool done = false;
	};

	struct AsyncRpcMeta {
		AsyncReplyKind kind = AsyncReplyKind::None;
		uint64_t gameId = 0;
		uint8_t level = 0;
		Point fallbackPos { 0, 0 };
		int monsterLevel = 0;
		int monsterExp = 0;
		char monsterWhoHit = 0;
		bool monsterIsPlayerMinion = false;
		uint64_t charId = 0;
		PlayerPack savePack {};
		bool hasSavePack = false;
		bool useLegacyPing = false;
		uint32_t itemTxId = 0;
		uint32_t itemSeed = 0;
		uint16_t itemIdx = 0;
		uint16_t itemCreateInfo = 0;
		uint64_t itemUid = 0;
		int16_t groundSlot = -1;
		bool autoPlace = false;
		bool syncPutCmd = false;
		Item dropItemSnapshot {};
		bool hasDropItemSnapshot = false;
		std::chrono::steady_clock::time_point sentAt {};
	};

	struct OutboundCmd {
		enum class Kind : uint8_t {
			ConnectAndAttest,
			SendRpc,
			SendFireAndForget,
			CloseSocket,
		};

		Kind kind = Kind::SendRpc;
		std::string host;
		uint16_t port = realm::DefaultRealmPort;
		realm::RealmOpcode opcode = realm::RealmOpcode::OP_PING;
		realm::RealmOpcode expectedRespOpcode = realm::RealmOpcode::OP_PONG;
		std::vector<uint8_t> payload;
		bool isSync = false;
		AsyncRpcMeta asyncMeta {};
		std::shared_ptr<SyncConnectResult> connectResult;
		std::shared_ptr<SyncRpcResult> syncResult;
		std::shared_ptr<SyncBarrier> closeBarrier;
	};

	struct WorkerPendingRpc {
		realm::RealmOpcode reqOpcode = realm::RealmOpcode::OP_PING;
		realm::RealmOpcode expectedRespOpcode = realm::RealmOpcode::OP_PONG;
		bool isSync = false;
		AsyncRpcMeta asyncMeta {};
		std::shared_ptr<SyncRpcResult> syncResult;
		std::chrono::steady_clock::time_point sentAt {};
		std::chrono::steady_clock::time_point deadline {};
	};

	struct CompletedAsyncReply {
		AsyncRpcMeta meta {};
		bool ok = false;
		bool connectionLost = false;
		realm::RealmPacketHeader hdr {};
		std::vector<uint8_t> payload;
		std::string error;
		std::chrono::steady_clock::time_point recvAt {};
	};

	void EnsureNetworkThreadStarted();
	void StopNetworkThread() noexcept;
	void WakeWorker() noexcept;
	void DrainWakeSocket() noexcept;
	bool InitWakeSockets() noexcept;
	void CloseWakeSockets() noexcept;

	// Worker-thread-only methods (ONLY called on workerThread_; NEVER acquire mutex_)
	void NetworkThreadMain();
	void WorkerResetCryptoState() noexcept;
	void WorkerCloseAndResetSocket(const std::string &reason, bool signalDisconnect, bool wipeResumeToken);
	bool WorkerConnectAndAttest(const std::string &host, uint16_t port, std::string &outError, bool &outWipeResume);
	bool WorkerEncodeAndQueueFrame(
	    realm::RealmOpcode opcode,
	    const void *plaintextPayload,
	    uint32_t plaintextLen,
	    std::string &outError);
	bool WorkerFlushTxNonBlocking(std::string &outError);
	bool WorkerFlushTxBlockingDeadline(std::chrono::steady_clock::time_point deadline, std::string &outError);
	bool WorkerRecvHandshakeFrame(
	    std::chrono::steady_clock::time_point deadline,
	    realm::RealmPacketHeader &outHdr,
	    std::vector<uint8_t> &outPayload,
	    std::string &outError,
	    bool &outWipeResume);
	bool WorkerDrainRxNonBlocking(std::string &outError, bool &outWipeResume);
	bool WorkerProcessRxFrames(std::string &outError, bool &outWipeResume);
	bool WorkerDispatchInboundFrame(
	    const realm::RealmPacketHeader &hdr,
	    const std::vector<uint8_t> &payload,
	    std::string &outError,
	    bool &outWipeResume);
	bool WorkerHandleAsyncNotification(
	    realm::RealmOpcode rxOpcode,
	    const std::vector<uint8_t> &payload,
	    std::string &outError,
	    bool &outWipeResume);
	void WorkerResolveRpcFailure(
	    WorkerPendingRpc &rpc,
	    const realm::RealmPacketHeader &hdr,
	    const std::vector<uint8_t> &payload,
	    const std::string &error,
	    bool connectionLost,
	    bool wipeResumeToken);

	// Main-thread helpers
	void SyncWorkerDisconnectStateLocked();
	void WipeResumeToken() noexcept;
	void CloseAndResetConnection() noexcept;
	bool OpenAndAttestSocket(std::string &outError);
	bool EnsureAuthenticatedSession(std::string &outError);
	bool EnqueueAsyncRpc(
	    realm::RealmOpcode opcode,
	    const void *reqPayload,
	    uint32_t reqLen,
	    const AsyncRpcMeta &meta,
	    std::string &outError);
	bool SendAndReceive(
	    realm::RealmOpcode opcode,
	    const void *reqPayload,
	    uint32_t reqLen,
	    realm::RealmPacketHeader &outHdr,
	    std::vector<uint8_t> &outPayload,
	    std::string &outError);
	void ApplyPrivateInboxFeed(const realm::ChatChannelFeedResponsePayload &feed);
	void NotifyInGameSaveRejected(uint16_t statusCode);

	void RecordGroundItemUid(const realm::PkItemStruct &packed, uint64_t itemUid, uint8_t level, Point tile);
	uint64_t LookupGroundItemUid(uint32_t iSeed, uint16_t idx, uint16_t iCreateInfo, uint8_t level, Point tile) const;
	void ConsumeGroundItemUid(uint32_t iSeed, uint16_t idx, uint16_t iCreateInfo, uint64_t itemUid, uint8_t level, Point tile);
	void RecordOwnedItemUid(const realm::PkItemStruct &packed, uint64_t itemUid);
	uint64_t LookupOwnedItemUidRaw(uint32_t iSeed, uint16_t idx, uint16_t iCreateInfo) const;

	// Main-thread API lock (NEVER acquired by workerThread_)
	mutable std::recursive_mutex mutex_;
	std::string serverHost_ = "127.0.0.1";
	uint16_t serverPort_ = realm::DefaultRealmPort;

	// Cross-thread network queue lock (acquired briefly by both threads; lock order: mutex_ -> netMutex_)
	mutable std::mutex netMutex_;
	std::condition_variable netCv_;
	std::thread workerThread_;
	bool workerRunning_ = false;
	bool workerStopRequested_ = false;
	uintptr_t wakeRecvSock_ = ~uintptr_t(0);
	uintptr_t wakeSendSock_ = ~uintptr_t(0);
	TwoTierOutboundQueue<OutboundCmd> outboundQueue_;
	std::deque<CompletedAsyncReply> completedAsyncQueue_;

	// Worker-thread-ONLY socket, framing buffers & Protocol v2 crypto state
	uintptr_t sock_ = ~uintptr_t(0);
	uint8_t serverNonce_[32] {};
	uint8_t clientNonce_[32] {};
	uint8_t clientRxKey_[32] {};
	uint8_t clientTxKey_[32] {};
	bool aeadActive_ = false;
	uint32_t clientSeq_ = 0;
	uint32_t lastServerSeq_ = 0;
	std::vector<uint8_t> workerTxBuf_;
	size_t workerTxOffset_ = 0;
	std::vector<uint8_t> workerRxBuf_;
	std::deque<WorkerPendingRpc> workerInFlightRpcs_;

	// Cross-thread atomic status flags
	std::atomic<bool> connected_ { false };
	std::atomic<bool> authenticated_ { false };
	std::atomic<bool> connectCancelRequested_ { false };
	std::atomic<bool> hasResumeTokenAtomic_ { false };
	std::atomic<uint64_t> activeGameIdAtomic_ { 0 };
	std::atomic<bool> inGameDisconnectPendingAtomic_ { false };
	std::atomic<bool> asyncHeroSaveInFlight_ { false };
	std::atomic<bool> asyncItemRpcWorkerInFlight_ { false };
	std::atomic<bool> asyncItemRpcLockedAtomic_ { false };
	std::atomic<bool> pingInFlight_ { false };
	std::atomic<bool> inboxPollInFlight_ { false };
	AsyncItemRpcStateMachine asyncItemTx_ {};
	AsyncHeroSaveCoalescer asyncHeroSaveCoalescer_ {};
	std::atomic<uint32_t> lastPacketSentTick_ { 0 };
	std::atomic<bool> guardInitialized_ { false };
	std::atomic<bool> inGameGuardArmed_ { false };
	uint64_t lastGuardVerifyTickMs_ = 0;
	bool guardCanaryViolationLogged_ = false;
	uint64_t lastSaveRejectWarnMs_ = 0;

	// Worker -> main disconnect handoff (protected by netMutex_)
	bool workerDisconnectSignaled_ = false;
	bool workerDisconnectAllowOneShot_ = false;
	bool workerDisconnectWipeResume_ = false;
	std::string workerDisconnectReason_;

	bool hasResumeToken_ = false;
	uint64_t accountId_ = 0;
	uint8_t sessionToken_[32] {};
	std::string username_;

	std::array<uint64_t, 64> slotCharIds_ {};
	std::array<bool, 64> slotHasCachedPack_ {};
	std::array<PlayerPack, 64> slotHeroPacks_ {};
	std::array<realm::HeroSummaryInfo, 64> slotHeroSummaries_ {};
	uint64_t activeCharId_ = 0;
	uint64_t activeGameId_ = 0;
	uint32_t activeGameSeed_ = 0;
	uint8_t activePlayerSlot_ = 0;
	uint8_t activeGameDifficulty_ = 0;
	uint8_t activeGameTickRate_ = realm::DefaultClosedRealmTickRate;
	uint8_t activeGameSpeed_ = realm::GameSpeedFast;
	uint8_t activeGameMaxPlayers_ = static_cast<uint8_t>(realm::MaxPlayersPerGame);
	bool activeGameIsHellfire_ = false;
	std::string cachedServerVersion_;
	uint8_t currentServerFloor_ = 0;
	bool serverFloorSynced_ = false;
	struct MonsterCombatTrack {
		uint64_t firstDamageTimeMs = 0;
		int32_t maxSingleHitDealt = 0;
		bool localPlayerDamaged = false;
	};
	std::array<MonsterCombatTrack, MaxMonsters> monsterCombatTrack_ {};
	uint64_t floorEnteredTimeMs_ = 0;
	std::array<uint32_t, 3> pingSamplesMs_ {};
	uint8_t pingSampleCount_ = 0;
	uint8_t pingSampleWriteIdx_ = 0;
	uint32_t lastPingMs_ = 0;
	uint32_t smoothedPingMs_ = 0;
	bool hasPingSample_ = false;
	std::chrono::steady_clock::time_point lastPingPollTime_ {};
	bool hasPingPollTime_ = false;
	bool useLegacyPingPayload_ = false;

	// Async server push queues (protected by netMutex_)
	std::deque<RelayIncomingPacket> relayIncomingQueue_;
	std::deque<realm::GameRelayPeersNotifyPayload> relayPeersQueue_;
	std::deque<TradeAsyncEvent> tradeEventQueue_;
	std::deque<realm::TradeIncomingNotifyPayload> pendingTradeIncomingQueue_;
	std::deque<realm::TradeCancelNotifyPayload> pendingTradeCancelQueue_;
	realm::GameRelayPeersNotifyPayload latestPeersState_ {};
	bool hasLatestPeersState_ = false;
	realm::ChatChannelRosterNotifyPayload latestChatRoster_ {};
	bool hasChatRosterUpdate_ = false;
	bool hasLatestChatRoster_ = false;
	uint64_t sharedChatWatermark_ = 0;
	std::string lastWhisperSender_;
	InGameSessionInboxBuffer inGameSessionInbox_;
	std::chrono::steady_clock::time_point lastInGameInboxPollTime_ {};
	bool hasInGameInboxPollTime_ = false;
	bool authInFlight_ = false;
	uint8_t resumeFailures_ = 0;
	bool inGameDisconnectPending_ = false;
	bool allowOneShotExitSave_ = false;
	std::string inGameDisconnectReason_;
	std::string lastDisconnectError_;
	std::string lastHeroCreateError_;
	bool hasStagedExitSave_ = false;
	bool hasStagedStashExitSave_ = false;
	uint64_t stagedExitSaveCharId_ = 0;
	PlayerPack stagedExitSavePack_ {};
	bool oneShotExitSaveAttempted_ = false;
	std::string pendingLobbyNotice_;

	struct GroundItemKey {
		uint32_t iSeed;
		uint16_t idx;
		uint16_t iCreateInfo;
		bool operator==(const GroundItemKey &o) const noexcept
		{
			return iSeed == o.iSeed && idx == o.idx && iCreateInfo == o.iCreateInfo;
		}
	};
	struct GroundItemKeyHash {
		size_t operator()(const GroundItemKey &k) const noexcept
		{
			return (static_cast<size_t>(k.iSeed) << 16U) ^ (static_cast<size_t>(k.idx) << 8U) ^ static_cast<size_t>(k.iCreateInfo);
		}
	};
	struct FloorItemUidEntry {
		uint8_t level = 0;
		uint8_t tileX = 0;
		uint8_t tileY = 0;
		uint64_t itemUid = 0;
	};
	std::unordered_map<GroundItemKey, std::deque<FloorItemUidEntry>, GroundItemKeyHash> floorItemUids_;
	std::unordered_map<GroundItemKey, uint64_t, GroundItemKeyHash> ownedItemUids_;
};

RealmClient &GetRealmClient();

void RealmClientLog(const char *severity, const char *category, const char *fmt, ...);
void RealmTraceLog(const char *fmt, ...);
const char *GetLastRealmTraceStep() noexcept;
void InstallDxEternityCrashHandler();

#ifdef REALM_CHAOS_TEST
void RunRealmChaosExploitTest(int exploitId);
#endif

void ConvertClientPackToRealmPack(const PlayerPack &src, realm::RealmPlayerPack &dst);
void ConvertRealmPackToClientPack(const realm::RealmPlayerPack &src, PlayerPack &dst);

uint32_t GetClosedRealmTotalGold(const Player &player);
bool DeductClosedRealmGold(Player &player, int goldCost);

void ResetClosedRealmExitSaveFlag();
void FlushClosedRealmExitSave(const char *reason);
bool IsClosedRealmItemRpcLocked();
bool CanAutoGetClosedRealmItem(Player &player, const Item &item);
bool DoesClosedRealmPickupNeedHand(const Item &item);
void ApplyVerifiedClosedRealmItemPickup(Player &player, const Item &item, int groundSlotToCleanup, bool autoPlace, bool playerDead);
void CleanupClosedRealmGroundItem(int itemIndex);
void pfile_save_hero_async();

} // namespace devilution
