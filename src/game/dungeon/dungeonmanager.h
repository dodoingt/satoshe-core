#ifndef SATOSHE_GAME_DUNGEON_DUNGEONMANAGER_H
#define SATOSHE_GAME_DUNGEON_DUNGEONMANAGER_H

#include "game/dungeon/dungeondb.h"
#include "game/dungeon/dungeonprotocol.h"
#include "sync.h"

#include <boost/filesystem/path.hpp>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace Dungeon {

enum RoomRole {
    ROOM_NONE,
    ROOM_HOST,
    ROOM_CLIENT_WAITING,
    ROOM_CLIENT,
    ROOM_HOST_DISCONNECTED
};

struct Status
{
    RoomRole role;
    uint8_t playerId;
    uint32_t stage;
    uint64_t gameTick;
    uint32_t score;
    uint256 seed;
    uint256 mapHash;
    uint256 stateHash;
    std::string connectionState;

    Status() : role(ROOM_NONE), playerId(1), stage(1), gameTick(0), score(0) {}
};

class Manager
{
public:
    Manager();
    bool Initialize(const boost::filesystem::path& dataDirectory, const uint256& networkId);
    bool IsInitialized() const;
    bool CreateRoom();
    bool CreateJoinRequest(RoomRequest& request);
    bool MakeLocalInput(uint8_t type, Input& input);
    void LeaveRoom();
    bool Regenerate();
    void UpdateChainTip(const uint256& anchorHash, uint32_t height);
    bool HandleRoomRequest(const RoomRequest& request, int peerId, Snapshot& snapshot);
    bool HandleInput(const Input& input, int peerId, Input& acceptedInput);
    bool HandleSnapshot(const Snapshot& snapshot, int peerId);
    bool AdvanceTick();
    Snapshot GetSnapshot(uint8_t assignedPlayerId) const;
    Status GetStatus() const;
    const State GetState() const;
    void ForgetPeer(int peerId);
    bool LastError(std::string& error) const;
    int GetPlayer2PeerId() const;
    int GetHostPeerId() const;
    uint256 GetRoomId() const;

private:
    mutable CCriticalSection cs;
    bool initialized;
    uint256 networkId;
    uint256 sessionId;
    uint256 roomId;
    uint256 chainTipHash;
    uint32_t chainTipHeight;
    uint32_t stageAnchorHeight;
    int player2PeerId;
    int hostPeerId;
    uint256 player2SessionId;
    uint8_t localPlayerId;
    RoomRole role;
    boost::filesystem::path savePath;
    State state;
    std::map<uint64_t, State> history;
    std::map<uint64_t, std::vector<Input> > pendingInputs;
    std::map<uint64_t, std::vector<Input> > appliedInputs;
    std::set<uint256> seenMessageHashes;
    std::deque<uint256> recentMessageHashes;
    std::map<uint8_t, std::deque<int64_t> > inputTimes;
    uint64_t nextSequence[2];
    uint64_t lastStateBroadcastTick;
    std::string lastError;
    std::string connectionState;

    bool StartStage(uint32_t stage, const uint256& anchorHash, uint32_t anchorHeight);
    bool CheckRateLimit(uint8_t playerId);
    bool RestoreQueuedState(uint64_t inputTick);
    bool SaveCurrentProgress();
    void SetError(const std::string& error);
};

Manager& GetManager();
bool IsRequested();
bool IsEnabled();
bool Initialize();

bool CreateRoom();
bool RequestRoom();
bool SubmitInput(uint8_t type);
bool LeaveRoom();
bool Regenerate();
bool AdvanceGameTick();

}

#endif
