#include "game/dungeon/dungeonmanager.h"

#include "chainparams.h"
#include "chainparamsbase.h"
#include "random.h"
#include "util.h"
#include "utiltime.h"
#include "version.h"

#include <algorithm>

namespace Dungeon {
namespace {

static const unsigned int MAX_REMEMBERED_INPUTS = 4096;
static const unsigned int HISTORY_TICKS = 10;
static const uint64_t MAX_GAME_TICK = 1000000000000ULL;

static uint256 GetNetworkId()
{
    return Params().GenesisBlock().GetHash();
}

}

Manager::Manager() :
    initialized(false),
    chainTipHeight(0),
    stageAnchorHeight(0),
    player2PeerId(-1),
    hostPeerId(-1),
    localPlayerId(1),
    role(ROOM_NONE),
    lastStateBroadcastTick(0)
{
    nextSequence[0] = 0;
    nextSequence[1] = 0;
}

bool Manager::Initialize(const boost::filesystem::path& dataDirectory, const uint256& networkIdIn)
{
    LOCK(cs);
    if (initialized)
        return true;

    networkId = networkIdIn;
    sessionId = GetRandHash();
    chainTipHash = networkId;
    savePath = dataDirectory / "dungeon.dat";

    Progress progress;
    std::string error;
    if (!LoadProgress(savePath, networkId, progress, error)) {
        SetError(error + "; starting Dungeon at stage 1");
        progress = Progress();
        progress.networkId = networkId;
        progress.anchorBlockHeight = 0;
        progress.anchorBlockHash = networkId;
    }
    if (progress.anchorBlockHash.IsNull())
        progress.anchorBlockHash = networkId;

    Map map;
    if (!GenerateMap(networkId, progress.anchorBlockHash, progress.stage, map) ||
        (!progress.mapHash.IsNull() && map.mapHash != progress.mapHash)) {
        SetError("Dungeon save map hash mismatch; starting at stage 1");
        progress = Progress();
        progress.networkId = networkId;
        progress.anchorBlockHeight = 0;
        progress.anchorBlockHash = networkId;
        GenerateMap(networkId, progress.anchorBlockHash, progress.stage, map);
    }

    state.Reset(map, progress.sharedScore);
    stageAnchorHeight = progress.anchorBlockHeight;
    LogPrintf("Dungeon map generated: stage=%u seed=%s map=%s\n",
              map.stage, map.seed.ToString(), map.mapHash.ToString());
    initialized = true;
    return true;
}

bool Manager::IsInitialized() const
{
    LOCK(cs);
    return initialized;
}

bool Manager::CreateRoom()
{
    LOCK(cs);
    if (!initialized)
        return false;
    if (!StartStage(state.Stage(), chainTipHash, chainTipHeight))
        return false;
    roomId = GetRandHash();
    role = ROOM_HOST;
    localPlayerId = 1;
    player2PeerId = -1;
    hostPeerId = -1;
    player2SessionId.SetNull();
    state.SetPlayerConnected(1, true);
    state.SetPlayerConnected(2, false);
    history.clear();
    appliedInputs.clear();
    pendingInputs.clear();
    lastStateBroadcastTick = state.Tick();
    connectionState = "Hosting";
    return true;
}

bool Manager::CreateJoinRequest(RoomRequest& request)
{
    LOCK(cs);
    if (!initialized)
        return false;
    role = ROOM_CLIENT_WAITING;
    localPlayerId = 2;
    hostPeerId = -1;
    roomId.SetNull();
    request.protocolVersion = PROTOCOL_VERSION;
    request.networkId = networkId;
    request.sessionId = sessionId;
    request.roomId.SetNull();
    connectionState = "Searching for room";
    return true;
}

bool Manager::MakeLocalInput(uint8_t type, Input& input)
{
    LOCK(cs);
    if (!initialized || !IsValidInputType(type) ||
        (role != ROOM_HOST && role != ROOM_CLIENT))
        return false;

    input = Input();
    input.networkId = networkId;
    input.roomId = roomId;
    input.stage = state.Stage();
    input.mapHash = state.GetMap().mapHash;
    input.anchorBlockHash = state.GetMap().anchorBlockHash;
    input.playerId = localPlayerId;
    input.type = type;
    input.sequence = ++nextSequence[localPlayerId - 1];
    input.targetTick = state.Tick() + (role == ROOM_CLIENT ? 2 : 1);
    input.messageHash = ComputeInputHash(input);
    if (!CheckRateLimit(input.playerId))
        return false;
    if (!seenMessageHashes.insert(input.messageHash).second)
        return false;
    recentMessageHashes.push_back(input.messageHash);
    while (recentMessageHashes.size() > MAX_REMEMBERED_INPUTS) {
        seenMessageHashes.erase(recentMessageHashes.front());
        recentMessageHashes.pop_front();
    }
    pendingInputs[input.targetTick].push_back(input);
    return true;
}

void Manager::LeaveRoom()
{
    LOCK(cs);
    if (role == ROOM_HOST) {
        role = ROOM_NONE;
        state.SetPlayerConnected(2, false);
        player2PeerId = -1;
        player2SessionId.SetNull();
        roomId.SetNull();
        connectionState = "Room closed";
    } else {
        role = ROOM_NONE;
        hostPeerId = -1;
        roomId.SetNull();
        connectionState = "Not in a room";
    }
}

bool Manager::Regenerate()
{
    LOCK(cs);
    if (!initialized || (role != ROOM_HOST && role != ROOM_NONE))
        return false;
    return StartStage(state.Stage(), chainTipHash, chainTipHeight);
}

void Manager::UpdateChainTip(const uint256& anchorHash, uint32_t height)
{
    LOCK(cs);
    chainTipHash = anchorHash;
    chainTipHeight = height;
}

bool Manager::HandleRoomRequest(const RoomRequest& request, int peerId, Snapshot& snapshot)
{
    LOCK(cs);
    if (!initialized || role != ROOM_HOST || request.protocolVersion != PROTOCOL_VERSION ||
        request.networkId != networkId || request.sessionId.IsNull() ||
        request.sessionId == sessionId ||
        (!request.roomId.IsNull() && request.roomId != roomId))
        return false;
    if (player2PeerId >= 0 && player2PeerId != peerId &&
        state.GetPlayer(2).connected && request.sessionId != player2SessionId)
        return false;

    player2PeerId = peerId;
    player2SessionId = request.sessionId;
    state.SetPlayerConnected(2, true);
    connectionState = "Player 2 connected";
    snapshot = GetSnapshot(2);
    return true;
}

bool Manager::HandleInput(const Input& input, int peerId, Input& acceptedInput)
{
    LOCK(cs);
    if (!initialized || input.protocolVersion != PROTOCOL_VERSION ||
        input.networkId != networkId || input.roomId != roomId ||
        input.stage != state.Stage() || input.mapHash != state.GetMap().mapHash ||
        input.anchorBlockHash != state.GetMap().anchorBlockHash ||
        input.playerId < 1 || input.playerId > 2 ||
        !IsValidInputType(input.type) || input.messageHash != ComputeInputHash(input))
        return false;

    if (role == ROOM_HOST) {
        if (input.playerId != 2 || peerId != player2PeerId)
            return false;
    } else if (role == ROOM_CLIENT) {
        if (input.playerId != 1 || peerId != hostPeerId)
            return false;
    } else {
        return false;
    }

    if (!CheckRateLimit(input.playerId) ||
        seenMessageHashes.find(input.messageHash) != seenMessageHashes.end())
        return false;
    uint64_t currentTick = state.Tick();
    if (!IsInputTickWithinWindow(currentTick, input.targetTick))
        return false;
    if (input.targetTick < currentTick && history.find(input.targetTick) == history.end())
        return false;

    seenMessageHashes.insert(input.messageHash);
    recentMessageHashes.push_back(input.messageHash);
    while (recentMessageHashes.size() > MAX_REMEMBERED_INPUTS) {
        seenMessageHashes.erase(recentMessageHashes.front());
        recentMessageHashes.pop_front();
    }
    if (input.targetTick <= currentTick) {
        appliedInputs[input.targetTick].push_back(input);
        if (!RestoreQueuedState(input.targetTick))
            return false;
    } else {
        pendingInputs[input.targetTick].push_back(input);
    }

    if (input.type == INPUT_LEAVE && input.playerId == 2 && role == ROOM_HOST) {
        state.SetPlayerConnected(2, false);
        player2PeerId = -1;
        connectionState = "Player 2 left";
    } else if (input.type == INPUT_LEAVE && input.playerId == 1 && role == ROOM_CLIENT) {
        role = ROOM_HOST_DISCONNECTED;
        connectionState = "Host disconnected";
    }
    acceptedInput = input;
    return true;
}

bool Manager::HandleSnapshot(const Snapshot& snapshot, int peerId)
{
    LOCK(cs);
    if (!initialized || (role != ROOM_CLIENT_WAITING && role != ROOM_CLIENT) ||
        snapshot.protocolVersion != PROTOCOL_VERSION || snapshot.networkId != networkId ||
        snapshot.roomId.IsNull() || snapshot.assignedPlayerId != 2 ||
        snapshot.stage == 0 || snapshot.stage > 1000000 ||
        snapshot.gameTick > MAX_GAME_TICK ||
        (snapshot.connectedMask & ~3) != 0 ||
        (snapshot.enemyAliveMask & ~((1U << ENEMY_COUNT) - 1)) != 0)
        return false;
    if (role == ROOM_CLIENT && peerId != hostPeerId)
        return false;

    Map map;
    if (!GenerateMap(networkId, snapshot.anchorBlockHash, snapshot.stage, map) ||
        map.mapHash != snapshot.mapHash)
        return false;

    State restored;
    restored.Reset(map, snapshot.sharedScore);
    if (!restored.Restore(snapshot.gameTick, snapshot.playerPositions,
                          snapshot.playerHitPoints, snapshot.invulnerability,
                          snapshot.connectedMask, snapshot.enemyPositions,
                          snapshot.enemyAliveMask, snapshot.collectedCoins,
                          snapshot.sharedScore) ||
        restored.StateHash() != snapshot.stateHash)
        return false;

    uint256 beforeHash = state.StateHash();
    uint32_t previousStage = state.Stage();
    uint32_t previousScore = state.Score();
    uint256 previousMapHash = state.GetMap().mapHash;
    bool correctingDesync = role == ROOM_CLIENT && beforeHash != snapshot.stateHash;
    if (correctingDesync) {
        LogPrintf("Dungeon DESYNC correction: before=%s host=%s stage=%u tick=%llu\n",
                  beforeHash.ToString(), snapshot.stateHash.ToString(), snapshot.stage,
                  (unsigned long long)snapshot.gameTick);
        connectionState = "DESYNC corrected";
    } else {
        connectionState = "Connected";
    }

    state = restored;
    roomId = snapshot.roomId;
    chainTipHash = snapshot.anchorBlockHash;
    chainTipHeight = snapshot.anchorBlockHeight;
    stageAnchorHeight = snapshot.anchorBlockHeight;
    hostPeerId = peerId;
    localPlayerId = 2;
    role = ROOM_CLIENT;
    history.clear();
    pendingInputs.clear();
    appliedInputs.clear();
    lastStateBroadcastTick = state.Tick();
    if (previousStage != state.Stage() || previousScore != state.Score() ||
        previousMapHash != state.GetMap().mapHash)
        SaveCurrentProgress();
    if (correctingDesync)
        LogPrintf("Dungeon DESYNC corrected: after=%s host=%s\n",
                  state.StateHash().ToString(), snapshot.stateHash.ToString());
    return true;
}

bool Manager::AdvanceTick()
{
    LOCK(cs);
    if (!initialized || (role != ROOM_HOST && role != ROOM_CLIENT))
        return false;
    uint64_t nextTick = state.Tick() + 1;
    uint32_t previousScore = state.Score();
    history[nextTick] = state;
    appliedInputs[nextTick] = pendingInputs[nextTick];
    pendingInputs.erase(nextTick);
    state.AdvanceTick(appliedInputs[nextTick]);

    if (state.IsComplete() && role == ROOM_HOST) {
        StartStage(state.Stage() + 1, chainTipHash, chainTipHeight);
        return true;
    }
    while (history.size() > HISTORY_TICKS + 1)
        history.erase(history.begin());
    while (!appliedInputs.empty() &&
           appliedInputs.begin()->first + HISTORY_TICKS < state.Tick())
        appliedInputs.erase(appliedInputs.begin());

    bool broadcast = role == ROOM_HOST && state.Tick() >= lastStateBroadcastTick + 4;
    if (broadcast)
        lastStateBroadcastTick = state.Tick();
    if (state.Score() != previousScore)
        SaveCurrentProgress();
    return broadcast;
}

Snapshot Manager::GetSnapshot(uint8_t assignedPlayerId) const
{
    LOCK(cs);
    Snapshot snapshot;
    snapshot.networkId = networkId;
    snapshot.roomId = roomId;
    snapshot.stage = state.Stage();
    snapshot.gameTick = state.Tick();
    snapshot.anchorBlockHeight = stageAnchorHeight;
    snapshot.anchorBlockHash = state.GetMap().anchorBlockHash;
    snapshot.mapHash = state.GetMap().mapHash;
    snapshot.assignedPlayerId = assignedPlayerId;
    snapshot.connectedMask = 0;
    snapshot.enemyAliveMask = 0;
    for (unsigned int i = 0; i < 2; ++i) {
        const PlayerState& player = state.GetPlayer(i + 1);
        snapshot.playerPositions[i] = player.position;
        snapshot.playerHitPoints[i] = player.hitPoints;
        snapshot.invulnerability[i] = player.invulnerabilityTicks;
        if (player.connected)
            snapshot.connectedMask |= (1U << i);
    }
    for (unsigned int i = 0; i < ENEMY_COUNT; ++i) {
        const EnemyState& enemy = state.GetEnemy(i);
        snapshot.enemyPositions[i] = enemy.position;
        if (enemy.alive)
            snapshot.enemyAliveMask |= (1U << i);
    }
    snapshot.collectedCoins = state.CollectedCoins();
    snapshot.sharedScore = state.Score();
    snapshot.stateHash = state.StateHash();
    return snapshot;
}

Status Manager::GetStatus() const
{
    LOCK(cs);
    Status status;
    status.role = role;
    status.playerId = localPlayerId;
    status.stage = state.Stage();
    status.gameTick = state.Tick();
    status.score = state.Score();
    status.seed = state.GetMap().seed;
    status.mapHash = state.GetMap().mapHash;
    status.stateHash = state.StateHash();
    status.connectionState = connectionState;
    return status;
}

const State Manager::GetState() const
{
    LOCK(cs);
    return state;
}

void Manager::ForgetPeer(int peerId)
{
    LOCK(cs);
    if (player2PeerId == peerId) {
        player2PeerId = -1;
        player2SessionId.SetNull();
        state.SetPlayerConnected(2, false);
        connectionState = "Player 2 disconnected";
    }
    if (hostPeerId == peerId) {
        hostPeerId = -1;
        role = ROOM_HOST_DISCONNECTED;
        connectionState = "Host disconnected";
    }
}

bool Manager::LastError(std::string& error) const
{
    LOCK(cs);
    error = lastError;
    return !lastError.empty();
}

int Manager::GetPlayer2PeerId() const
{
    LOCK(cs);
    return player2PeerId;
}

int Manager::GetHostPeerId() const
{
    LOCK(cs);
    return hostPeerId;
}

uint256 Manager::GetRoomId() const
{
    LOCK(cs);
    return roomId;
}

bool Manager::StartStage(uint32_t stage, const uint256& anchorHash, uint32_t anchorHeight)
{
    Map map;
    if (!GenerateMap(networkId, anchorHash, stage, map)) {
        SetError("Unable to generate Dungeon map");
        return false;
    }
    uint32_t previousScore = state.Score();
    state.Reset(map, previousScore);
    LogPrintf("Dungeon map generated: stage=%u seed=%s map=%s\n",
              map.stage, map.seed.ToString(), map.mapHash.ToString());
    state.SetPlayerConnected(1, true);
    if (player2PeerId >= 0)
        state.SetPlayerConnected(2, true);
    chainTipHash = anchorHash;
    chainTipHeight = anchorHeight;
    stageAnchorHeight = anchorHeight;
    history.clear();
    pendingInputs.clear();
    appliedInputs.clear();
    lastStateBroadcastTick = 0;
    return SaveCurrentProgress();
}

bool Manager::CheckRateLimit(uint8_t playerId)
{
    int64_t now = GetTimeMicros();
    std::deque<int64_t>& timestamps = inputTimes[playerId];
    while (!timestamps.empty() && now - timestamps.front() >= 1000000)
        timestamps.pop_front();
    if (timestamps.size() >= MAX_INPUTS_PER_SECOND)
        return false;
    timestamps.push_back(now);
    return true;
}

bool Manager::RestoreQueuedState(uint64_t inputTick)
{
    std::map<uint64_t, State>::iterator base = history.find(inputTick);
    if (base == history.end())
        return false;
    uint64_t lastTick = state.Tick();
    state = base->second;
    for (uint64_t tick = inputTick; tick <= lastTick; ++tick) {
        history[tick] = state;
        state.AdvanceTick(appliedInputs[tick]);
    }
    return true;
}

bool Manager::SaveCurrentProgress()
{
    Progress progress;
    progress.networkId = networkId;
    progress.stage = state.Stage();
    progress.anchorBlockHeight = stageAnchorHeight;
    progress.anchorBlockHash = state.GetMap().anchorBlockHash;
    progress.mapHash = state.GetMap().mapHash;
    progress.sharedScore = state.Score();
    std::string error;
    if (!SaveProgress(savePath, progress, error)) {
        SetError(error);
        return false;
    }
    return true;
}

void Manager::SetError(const std::string& error)
{
    lastError = error;
    LogPrintf("Dungeon: %s\n", error);
}

Manager& GetManager()
{
    static Manager manager;
    return manager;
}

bool IsRequested()
{
    return GetBoolArg("-dungeon", false);
}

bool IsEnabled()
{
    if (!IsRequested())
        return false;
    std::string network = Params().NetworkIDString();
    return network == "regtest" || network == "test";
}

bool Initialize()
{
    if (!IsRequested())
        return false;
    if (!IsEnabled()) {
        LogPrintf("Warning: -dungeon=1 is only available on testnet and regtest; Dungeon is disabled on this network\n");
        return false;
    }
    return GetManager().Initialize(GetDataDir(true), GetNetworkId());
}

}
