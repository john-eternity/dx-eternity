#pragma once

#include <SDL.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace devilution {

namespace LobbyPalette {
// Surfaces & Wells
inline constexpr SDL_Color BgApp { 0x0B, 0x0B, 0x0E, 0xFF };
inline constexpr SDL_Color BgChrome { 0x14, 0x14, 0x19, 0xFF };
inline constexpr SDL_Color BgSurface { 0x1C, 0x1C, 0x24, 0xFF };
inline constexpr SDL_Color BgSurfaceHover { 0x25, 0x25, 0x30, 0xFF };
inline constexpr SDL_Color BgSurfaceActive { 0x2E, 0x2B, 0x26, 0xFF };
inline constexpr SDL_Color BgWell { 0x00, 0x00, 0x00, 0xFF };
inline constexpr SDL_Color BgBackdrop { 0x00, 0x00, 0x00, 158 }; // rgba(0,0,0,0.62)

// Borders & 2-Tone Bevels
inline constexpr SDL_Color BorderIron { 0x3E, 0x3D, 0x45, 0xFF };
inline constexpr SDL_Color BorderBevelHi { 0x5C, 0x57, 0x4F, 0xFF };
inline constexpr SDL_Color BorderBevelLo { 0x23, 0x22, 0x29, 0xFF };
inline constexpr SDL_Color BorderGold { 0xC8, 0xA0, 0x55, 0xFF };
inline constexpr SDL_Color BorderGoldHi { 0xE2, 0xC0, 0x78, 0xFF };
inline constexpr SDL_Color BorderCrimson { 0x8C, 0x24, 0x1E, 0xFF };
inline constexpr SDL_Color BorderCrimsonLo { 0x3D, 0x10, 0x0D, 0xFF };

// Button Accent Palettes
inline constexpr SDL_Color BtnGoldBg { 0x2B, 0x24, 0x18, 0xFF };
inline constexpr SDL_Color BtnGoldHover { 0x3A, 0x30, 0x1F, 0xFF };
inline constexpr SDL_Color BtnGoldShadow { 0x5C, 0x47, 0x22, 0xFF };
inline constexpr SDL_Color BtnDangerBg { 0x36, 0x14, 0x12, 0xFF };
inline constexpr SDL_Color BtnDangerHi { 0xB8, 0x3A, 0x33, 0xFF };
inline constexpr SDL_Color BtnDangerLo { 0x4D, 0x14, 0x10, 0xFF };
inline constexpr SDL_Color BtnDangerText { 0xF2, 0xCF, 0xCB, 0xFF };
inline constexpr SDL_Color BtnQuitText { 0xE8, 0xC5, 0xC3, 0xFF };
inline constexpr SDL_Color TormentSelectedBg { 0x2E, 0x14, 0x12, 0xFF };
inline constexpr SDL_Color TormentSelectedText { 0xF2, 0xB5, 0xB1, 0xFF };

// Text Colors
inline constexpr SDL_Color TextPrimary { 0xE6, 0xE1, 0xD6, 0xFF };
inline constexpr SDL_Color TextMuted { 0x9C, 0x96, 0x8B, 0xFF };
inline constexpr SDL_Color TextDim { 0x68, 0x63, 0x5B, 0xFF };
inline constexpr SDL_Color TextGold { 0xE2, 0xC0, 0x78, 0xFF };
inline constexpr SDL_Color TextWhite { 0xFF, 0xFF, 0xFF, 0xFF };

// Chat Message Semantic Colors
inline constexpr SDL_Color ChatSystem { 0xC8, 0xA0, 0x55, 0xFF };
inline constexpr SDL_Color ChatWelcome { 0xFF, 0xD7, 0x40, 0xFF };      // Yellow welcome banner (#FFD740)
inline constexpr SDL_Color ChatAnnouncement { 0xFF, 0x7A, 0x1A, 0xFF }; // Vibrant Orange system announcements (#FF7A1A)
inline constexpr SDL_Color ChatWhisper { 0xB5, 0x7B, 0xFF, 0xFF };      // Purple whispers
inline constexpr SDL_Color ChatPlayer { 0xE6, 0xE1, 0xD6, 0xFF };
inline constexpr SDL_Color ChatSelf { 0xFF, 0xFF, 0xFF, 0xFF };
inline constexpr SDL_Color ChatError { 0xD9, 0x45, 0x3D, 0xFF };
inline constexpr SDL_Color ChatEmote { 0xB0, 0xA6, 0x95, 0xFF };

// Difficulty & Ping Semantic Colors
inline constexpr SDL_Color DiffNormal { 0xE6, 0xE1, 0xD6, 0xFF };
inline constexpr SDL_Color DiffNightmare { 0x6F, 0xA8, 0xDC, 0xFF };
inline constexpr SDL_Color DiffHell { 0xE0, 0x91, 0x45, 0xFF };
inline constexpr SDL_Color DiffTorment { 0xD9, 0x45, 0x3D, 0xFF };

inline constexpr SDL_Color PingGood { 0x4C, 0xD9, 0x64, 0xFF }; // #4CD964 (< 80 ms)
inline constexpr SDL_Color PingMed { 0xFF, 0xD7, 0x40, 0xFF };  // #FFD740 (80..150 ms)
inline constexpr SDL_Color PingBad { 0xFF, 0x52, 0x52, 0xFF };  // #FF5252 (> 150 ms)
inline constexpr SDL_Color PingOff { 0x2A, 0x29, 0x30, 0xFF };

// Class Colors (Chat Sender Names & Class Square Badges)
inline constexpr SDL_Color ClsWarrior { 0xC6, 0x9B, 0x6D, 0xFF }; // #C69B6D
inline constexpr SDL_Color ClsMage { 0x3F, 0xC7, 0xEB, 0xFF };    // #3FC7EB
inline constexpr SDL_Color ClsRogue { 0xFF, 0xF4, 0x68, 0xFF };   // #FFF468
inline constexpr SDL_Color ClsMonk { 0x00, 0xFF, 0x98, 0xFF };    // #00FF98
inline constexpr SDL_Color ClsBard { 0xD4, 0xA3, 0xFF, 0xFF };    // #D4A3FF
inline constexpr SDL_Color ClsSlayer { 0xC4, 0x1E, 0x3A, 0xFF };  // #C41E3A
} // namespace LobbyPalette

enum class LobbyMessageType : uint8_t {
	System,
	Welcome,
	Announcement,
	Player,
	Whisper,
	Emote,
	Error,
};

enum class LobbyDrawerType : uint8_t {
	None,
	Channels,
	Create,
	Join,
	Feedback,
	Friends,
};

enum class LobbyFocusField : uint8_t {
	None,
	ChatInput,
	ChannelsCustomInput,
	CreateNameInput,
	CreatePassInput,
	CreateLevelDiffInput,
	JoinFilterInput,
	JoinPassInput,
	FeedbackInput,
	FriendsAddInput,
};

enum class LobbyKbFocus : uint8_t {
	None,
	// Main workspace (activeDrawer == None)
	ChatInput,
	BtnSend,
	BtnFriends,
	RailChannels,
	RailCreate,
	RailJoin,
	RailPoll,
	RailFeedback,
	RailSettings,
	RailQuit,
	RosterList,
	// Channels drawer
	ChCustomInput,
	ChJoinBtn,
	ChPresetList,
	// Create Game drawer
	CgNameInput,
	CgRandomBtn,
	CgPassInput,
	CgDiff0,
	CgDiff1,
	CgDiff2,
	CgDiff3,
	CgMaxPlr0,
	CgMaxPlr1,
	CgMaxPlr2,
	CgSpeed0,
	CgSpeed1,
	CgLevelDiffToggle,
	CgLevelDiffInput,
	CgCancelBtn,
	CgSubmitBtn,
	// Join Game drawer
	JoinFilterInput,
	JoinRefreshBtn,
	JoinGameList,
	JoinPassInput,
	JoinSubmitBtn,
	// Feedback drawer
	FbCat0,
	FbCat1,
	FbCat2,
	FbCat3,
	FbTextInput,
	FbCancelBtn,
	FbSubmitBtn,
	// Friends drawer
	FriendsAddInput,
	FriendsAddBtn,
	FriendsList,
	// Common drawer close button
	DrawerCloseBtn,
};

enum class LobbyExitReason : uint8_t {
	CharacterSelect,
	EnteredGame,
	QuitApp,
	Disconnected,
};

struct LobbyPlayer {
	std::string name;
	int level = 1;
	std::string cls;
	int ping = 24;
	bool isSelf = false;
	uint8_t roleBadge = 0;       // 0=Player, 1=MOD, 2=GM, 3=ADMIN
	uint8_t diabloKillLevel = 0; // >=3 Torment Crown
};

struct LobbyMessage {
	LobbyMessageType type = LobbyMessageType::System;
	std::string ts;
	std::string sender;
	std::string text;
	std::string senderClass;
	uint8_t flags = 0;
	uint8_t senderKillLevel = 0;
	uint8_t senderRole = 0; // Server-stamped AccountStaffRole (0=Player, 1=MOD, 2=GM, 3=ADMIN)
	uint64_t messageId = 0;
};

struct LobbyChannel {
	bool unread = false;
	std::vector<LobbyPlayer> players;
	std::vector<LobbyMessage> messages;
	uint8_t channelId = 0;
	uint64_t lastMessageId = 0;
	uint16_t totalOccupants = 0;
};

struct LobbyPresetChannel {
	std::string id;
	std::string desc;
};

struct LobbyGame {
	std::string id;
	std::string name;
	std::string difficulty;
	int players = 1;
	int maxPlayers = 4;
	int ping = 24;
	bool locked = false;
	std::string password;
	uint8_t gameSpeed = 1; // 0=Normal (20Hz), 1=Fast 1.25x (25Hz)
	uint8_t minLevel = 0;  // 0 when unrestricted
	uint8_t maxLevel = 0;  // 0 when unrestricted
	uint8_t levelDiffEnabled = 0;
	uint8_t levelDiffRange = 0;
};

struct LobbyActivePoll {
	bool active = false;
	uint32_t pollId = 0;
	uint8_t optionCount = 0;
	bool hasVoted = false;
	uint8_t votedOption = 0xFF;
	uint32_t totalVotes = 0;
	std::array<uint32_t, 4> optionVotes {};
	std::string question;
	std::array<std::string, 4> options {};

	bool operator==(const LobbyActivePoll &o) const noexcept
	{
		return active == o.active
		    && pollId == o.pollId
		    && optionCount == o.optionCount
		    && hasVoted == o.hasVoted
		    && votedOption == o.votedOption
		    && totalVotes == o.totalVotes
		    && optionVotes == o.optionVotes
		    && question == o.question
		    && options == o.options;
	}
	bool operator!=(const LobbyActivePoll &o) const noexcept { return !(*this == o); }
};

struct LobbyFriendEntry {
	std::string displayName;
	std::string currentGameName;
	uint8_t status = 0;    // 0=Offline, 1=In Lobby, 2=In Game
	uint8_t heroClass = 0xFF;
	uint8_t heroLevel = 0;
	uint8_t flags = 0;     // bit0=PrivateGame, bit1=TormentCrown

	bool operator==(const LobbyFriendEntry &o) const noexcept
	{
		return displayName == o.displayName
		    && currentGameName == o.currentGameName
		    && status == o.status
		    && heroClass == o.heroClass
		    && heroLevel == o.heroLevel
		    && flags == o.flags;
	}
	bool operator!=(const LobbyFriendEntry &o) const noexcept { return !(*this == o); }
};

struct LobbyCallbacks {
	// Return true to exit lobby and enter game (live Closed Realm). If unbound, offline mock mode is used.
	std::function<bool(const LobbyGame &, std::string &outError)> OnCreateGame;
	std::function<bool(const LobbyGame &, const std::string &password, std::string &outError)> OnJoinGame;
	std::function<void(std::vector<LobbyGame> &outGames, const std::string &searchQuery)> OnRefreshGames;
	std::function<void(const std::string &channel, const std::string &message)> OnSendChat;
	std::function<void(const std::string &category, const std::string &message)> OnSendFeedback;
	std::function<void()> OnQuitLobby;
};

struct LobbyLayout {
	int viewportW = 1280;
	int viewportH = 720;

	// Responsive spacing & typography sizes (+25% scaled)
	int padOuter = 12;
	int gapPanel = 10;
	int railWidth = 216;
	int tabHeight = 40;
	int bottomBarH = 48;
	int drawerWidth = 540;
	int railPad = 10;
	int railGap = 10;
	int railBtnH = 48;

	int fsMinFloor = 18;
	int fsTitle = 24;
	int fsDrawerTitle = 22;
	int fsHeader = 19;
	int fsUi = 18;
	int fsChat = 22;
	int fsSmall = 18;
	int fsTiny = 18;

	// Region 0: Root
	SDL_Rect rootRect {};

	// Region 1: Left Rail
	SDL_Rect leftRailRect {};
	SDL_Rect logoSlotRect {};
	SDL_Rect btnRailChannels {};
	SDL_Rect btnRailCreate {};
	SDL_Rect btnRailJoin {};
	SDL_Rect railPollRect {};
	SDL_Rect charPlateRect {};
	SDL_Rect btnRailFeedback {};
	SDL_Rect btnRailSettings {};
	SDL_Rect btnRailQuit {};

	// Region 2: Main Workspace
	SDL_Rect mainAreaRect {};
	SDL_Rect tabBarRect {};
	SDL_Rect serverTimeRect {};
	SDL_Rect workspaceRect {};

	// 2x2 Workspace Grid
	SDL_Rect chatLogRect {};
	SDL_Rect rosterPanelRect {};
	SDL_Rect rosterHeaderRect {};
	SDL_Rect rosterListRect {};
	SDL_Rect chatInputRect {};
	SDL_Rect bottomActionsRect {};
	SDL_Rect btnSendRect {};
	SDL_Rect btnWhisperRect {};

	// Region 3: Slide-In Drawer bounds (x is animated at render time)
	SDL_Rect drawerOpenRect {};
};

struct LobbyState {
	LobbyPlayer selfPlayer;
	std::vector<LobbyPresetChannel> presetChannels;
	std::vector<std::string> openTabs;
	std::string activeChannel;
	std::map<std::string, LobbyChannel> channels;
	std::vector<LobbyGame> games;

	LobbyDrawerType activeDrawer = LobbyDrawerType::None;
	LobbyDrawerType renderedDrawer = LobbyDrawerType::None;
	float drawerSlideProgress = 0.0f; // 0.0 = hidden behind rail, 1.0 = fully open

	bool shouldExit = false;
	bool openSettingsRequested = false;
	LobbyExitReason exitReason = LobbyExitReason::CharacterSelect;
	bool isClosedRealmLive = false;

	std::string selectedPlayer;
	std::string selectedGameId;
	std::string createDifficulty = "Normal";
	int createMaxPlayers = 4;
	uint8_t createGameSpeed = 1; // 0=Normal (20Hz), 1=Fast 1.25x (25Hz)
	bool createLevelDiffEnabled = false;
	std::string createLevelDiffText = "10";

	// Text Input Buffers
	LobbyFocusField focus = LobbyFocusField::ChatInput;
	std::string activeWhisperTarget;
	std::string chatInputText;
	std::string customChannelInputText;
	std::string createNameText;
	std::string createPassText;
	std::string joinFilterText;
	std::string joinPassText;
	std::string feedbackCategory = "Bug";
	std::string feedbackText;

	// Form Errors
	std::string channelError;
	std::string createError;
	std::string joinError;
	std::string feedbackError;

	// Scroll offsets (in pixels)
	int chatScrollOffset = 0;
	bool chatPinnedToBottom = true;
	int rosterScrollOffset = 0;
	int joinTableScrollOffset = 0;
	int presetListScrollOffset = 0;

	// Live Realm Stats & Ping (OP_REALM_STATS / OP_PING)
	bool hasRealmStats = false;
	uint32_t realmPlayersOnline = 0;
	uint32_t realmPlayersInGame = 0;
	uint32_t realmActiveGames = 0;
	bool hasPingMs = false;
	uint32_t pingMs = 0;
	std::unordered_map<std::string, uint16_t> rosterPingsByLowerName;

	// Task A41: Anonymous Server Poll (OP_POLL_GET_ACTIVE / OP_POLL_VOTE)
	LobbyActivePoll activePoll;
	bool pollFetchedInitial = false;
	std::string pollError;

	// Task A42: Live Friends List Drawer (OP_FRIEND_LIST / OP_FRIEND_ACTION)
	std::vector<LobbyFriendEntry> friends;
	std::string friendsAddInputText;
	std::string friendsStatusMsg;
	bool friendsStatusIsError = false;
	int friendsScrollOffset = 0;

	// Task A48: Live Server Time 24h Clock (OP_SERVER_TIME_REQ / OP_SERVER_TIME_RESP)
	bool hasServerTimeSync = false;
	int64_t serverTimeBaseUnixSec = 0;
	int16_t serverTimeUtcOffsetMin = 0;
	std::chrono::steady_clock::time_point serverTimeSyncSteady {};
	bool serverTimeFetchedInitial = false;
	int64_t lastRenderedServerTimeSec = -1;

	// Task A53: Connected Server Version (OP_SERVER_INFO_REQ / OP_SERVER_INFO_RESP, queried once per session)
	std::string connectedServerVersion;
	bool serverInfoFetchedInitial = false;

	// Caret, Selection, Double-click & Double-ESC tracking
	uint32_t caretResetTick = 0;
	bool inputAllSelected = false;
	size_t inputCaret = 0;
	size_t inputSelAnchor = 0;
	bool draggingInputSel = false;
	LobbyFocusField dragFocusField = LobbyFocusField::None;
	int dragStartX = 0;
	int dragStartY = 0;
	size_t dragAnchorIndex = 0;
	bool dragSelectAllOnNoDrag = false;
	// Chat log click-drag text selection + Ctrl+C copy state
	bool chatSelActive = false;
	bool chatSelDragging = false;
	std::string chatSelChannel;
	size_t chatSelAnchorMsg = 0;
	size_t chatSelAnchorChar = 0;
	size_t chatSelFocusMsg = 0;
	size_t chatSelFocusChar = 0;
	int chatSelDragStartX = 0;
	int chatSelDragStartY = 0;
	bool chatSelDragged = false;
	std::string pendingSenderClick;
	uint32_t lastEscTick = 0;
	uint32_t lastRosterClickTick = 0;
	std::string lastRosterClickName;

	// A61 Keyboard & Gamepad menu navigation (TAB / Shift+TAB / D-Pad / Left Stick)
	LobbyKbFocus kbFocus = LobbyKbFocus::None;
	int kbPresetIdx = 0;
	int kbFriendIdx = 0;
	int kbRosterIdx = 0;
	int kbPollIdx = 0;
	LobbyKbFocus preDrawerKbFocus = LobbyKbFocus::None;
	bool gamepadNavActive = false;
	bool gamepadTextEdit = false;
};

struct LobbyPortraitCandidate {
	std::string mpqPath;
	std::string slashPath;
};

enum class LobbyGamepadAction : uint8_t {
	None,
	NavUp,
	NavDown,
	NavLeft,
	NavRight,
	ConfirmA,     // A (South): activate button / join game / enter text-edit on text box
	CancelB,      // B (East): exit text-edit / close drawer & restore focus / back out of Lobby
	ActionX,      // X (West): refresh game list (or open Join + refresh from Main Lobby)
	ActionY,      // Y (North): open Create Game (or Random name inside Create drawer)
	ShoulderLB,   // LB: cycle channel tabs / cycle difficulty / cycle category / page-up list
	ShoulderRB,   // RB: cycle channel tabs / cycle difficulty / cycle category / page-down list
	StartConfirm, // Start: confirm active modal or join selected game
	BackShortcut, // Back/Select: focus ChatInput on Main Lobby or close active modal
};

struct LobbyGamepadStickRepeater {
	static constexpr float kMinNavThreshold = 0.45f;
	static constexpr uint32_t kInitialRepeatDelayMs = 360u;
	static constexpr uint32_t kRepeatIntervalMs = 110u;

	float rawX = 0.0f; // [-1..1], +right
	float rawY = 0.0f; // [-1..1], +down
	LobbyGamepadAction heldDir = LobbyGamepadAction::None;
	uint32_t nextRepeatTickMs = 0u;

	void Reset() noexcept;
	LobbyGamepadAction UpdateAxis(float normX, float normY, float deadzone, uint32_t nowMs) noexcept;
	LobbyGamepadAction PollRepeat(uint32_t nowMs) noexcept;
};

struct LobbyListViewportMetrics {
	int joinRowHeight = 44;
	int joinViewHeight = 200;
	int joinContentHeight = 0;
	int presetRowStride = 62;
	int presetViewHeight = 200;
	int presetContentHeight = 0;
	int friendsRowStride = 64;
	int friendsViewHeight = 200;
	int friendsContentHeight = 0;
	int rosterRowStride = 40;
	int rosterViewHeight = 200;
	int rosterContentHeight = 0;
};

struct LobbyGamepadDispatchResult {
	bool handled = false;
	bool startTextInput = false;
	bool stopTextInput = false;
};

// Returns ordered high-color PNG override candidates for a hero class in the Lobby.
// HeroClass::Monk maps to ui_art\monk.png (matching Hero Select), never Sorcerer.
std::vector<LobbyPortraitCandidate> GetLobbyHeroPortraitPngCandidates(std::string_view heroCls);

// Resolves the highest-priority available Lobby hero portrait asset path with safe fallback.
std::string ResolveLobbyHeroPortraitAssetPath(
    std::string_view heroCls,
    const std::function<bool(std::string_view)> &assetExists);

bool IsLobbyTextInputKbFocus(LobbyKbFocus focus) noexcept;
LobbyFocusField TextFieldForLobbyKbFocus(LobbyKbFocus focus) noexcept;
int EnsureLobbyListRowVisible(int rowIndex, int rowStride, int viewHeight, int contentHeight, int currentScrollOffset) noexcept;
LobbyGamepadDispatchResult HandleLobbyGamepadAction(
    LobbyGamepadAction action,
    LobbyState &state,
    const LobbyCallbacks &callbacks,
    const LobbyListViewportMetrics &metrics = {});

LobbyLayout ComputeLobbyLayout(int viewportW, int viewportH);
void ResetLobbyClearedChatState();
LobbyExitReason RunEternityLobby(
    const LobbyCallbacks &callbacks = {},
    const LobbyPlayer *initialSelf = nullptr,
    bool isClosedRealmLive = false,
    bool isReturningFromGame = false);

// Renders a clean pure-black transition screen with large centered textured Exocet.ttf status text
// and fixed-anchor animated dots while workFn runs on a background thread.
// Optional onCancel is invoked immediately when the user presses Esc (pumping SDL events non-blockingly).
// Optional dynamicStatusFn can dynamically update the status text across phases (e.g. Opening Portal -> Entering the Realm).
bool RunRealmTransitionOverlay(
    const std::string &baseStatusText,
    const std::function<void()> &workFn,
    const std::function<void()> &onCancel = nullptr,
    const std::string &subtitleText = {},
    bool fadeOutOnSuccess = true,
    const std::function<std::string()> &dynamicStatusFn = nullptr);

// Non-blocking transition status text fade-out carried across screen handoffs (0 sleeps, 0 input delay).
void ArmRealmTransitionFadeOut(const std::string &baseStatusText, unsigned dotCount, uint32_t durationMs = 400u);
void ClearRealmTransitionFadeOut() noexcept;
void RenderRealmTransitionFadeOutOverlay(SDL_Renderer *r);

// Task A29: In-game Closed Realm Send Feedback modal dialog.
bool ShowInGameFeedbackDialog();

// UI-10: Format Lobby whisper prefill ("/w <name> ", "/w \"<name>\" ", or "/w ").
std::string FormatLobbyWhisperPrefill(std::string_view name);

// Returns true when the leading slash command token is recognized by the Closed Realm Lobby allowlist.
bool IsRecognizedClosedRealmLobbySlashCommand(std::string_view rawInput);

} // namespace devilution
