#ifndef SATOSHE_WORLD_EXPLORE_EXPLORE_H
#define SATOSHE_WORLD_EXPLORE_EXPLORE_H

#include "key.h"
#include "serialize.h"
#include "sync.h"
#include "uint256.h"

#include <stdint.h>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace Explore {

static const uint32_t PROTOCOL_VERSION = 1;
static const int32_t WORLD_MIN = -2000000;
static const int32_t WORLD_MAX = 2000000;
static const int32_t CHUNK_SIZE = 32;
static const int32_t DISPLAY_RADIUS = 100;
static const unsigned int MAX_PRESENCE_SIZE = 1024;
static const unsigned int MAX_UPDATES_PER_SECOND = 5;
static const size_t MAX_TRACKED_PEERS = 4096;
static const uint32_t MAX_ANCHOR_AGE = 2016;

enum TerrainType {
    GRASS = 0,
    TREE = 1,
    WATER = 2,
    ROCK = 3,
    SAND = 4,
    FLOWER = 5
};

struct Position
{
    int32_t x;
    int32_t y;
    Position() : x(0), y(0) {}
    Position(int32_t xIn, int32_t yIn) : x(xIn), y(yIn) {}

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action, int nType, int nVersion)
    {
        READWRITE(x);
        READWRITE(y);
    }
};

struct Presence
{
    uint32_t protocolVersion;
    uint256 networkId;
    CPubKey sessionPublicKey;
    std::string displayName;
    int32_t x;
    int32_t y;
    uint8_t appearanceColor;
    uint64_t sequence;
    uint256 anchorBlockHash;
    int64_t timestampBucket;
    std::vector<unsigned char> signature;
    uint256 messageHash;

    Presence() : protocolVersion(PROTOCOL_VERSION), x(0), y(0),
        appearanceColor(0), sequence(0), timestampBucket(0) {}

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action, int nType, int nVersion)
    {
        READWRITE(protocolVersion);
        READWRITE(networkId);
        READWRITE(sessionPublicKey);
        READWRITE(displayName);
        READWRITE(x);
        READWRITE(y);
        READWRITE(appearanceColor);
        READWRITE(sequence);
        READWRITE(anchorBlockHash);
        READWRITE(timestampBucket);
        READWRITE(signature);
        READWRITE(messageHash);
    }
};

struct NearbyPlayer
{
    Presence presence;
    int64_t lastSeen;
    bool online;
};

struct Settings
{
    std::string displayName;
    bool publishName;
    bool showPlayers;
    bool soundEnabled;
    bool reduceMotion;
    std::vector<Position> bookmarks;
    std::set<uint256> blocked;
    std::set<uint256> muted;

    Settings() : publishName(true), showPlayers(true), soundEnabled(false),
        reduceMotion(false) {}
};

int32_t ChunkCoordinate(int32_t coordinate);
bool IsValidPosition(int32_t x, int32_t y);
TerrainType TerrainAt(const uint256& networkId, int32_t x, int32_t y);
bool IsWalkable(TerrainType terrain);
bool CanMove(const uint256& networkId, int32_t x, int32_t y, int32_t dx, int32_t dy);
const char* TerrainName(TerrainType terrain);
bool ValidateDisplayName(const std::string& name);
uint256 PresenceSigningHash(const Presence& presence);
uint256 PresenceMessageHash(const Presence& presence);
bool ValidatePresence(const Presence& presence, const uint256& networkId, int64_t now);
uint256 SessionId(const CPubKey& key);
uint8_t AppearanceColor(const uint256& sessionId);
bool VerifySessionSignature(const CPubKey& key, const uint256& hash,
                            const std::vector<unsigned char>& signature);

class Manager
{
public:
    Manager();
    bool Initialize(const uint256& networkId, std::string& error);
    bool IsInitialized() const;
    Position LocalPosition() const;
    bool MoveLocal(int32_t dx, int32_t dy, Position& result);
    bool MoveTowardSpawn(Position& result);
    Settings GetSettings() const;
    bool SetSettings(const Settings& settings, std::string& error);
    bool AddBookmark(const Position& position, std::string& error);
    bool RemoveBookmark(size_t index, std::string& error);
    std::vector<NearbyPlayer> Nearby(int64_t now);
    size_t OnlineCount(int64_t now);
    bool PresenceFor(const uint256& sessionId, int64_t now, Presence& result,
                     int64_t* lastSeen = 0);
    bool CreateLocalPresence(const uint256& anchorBlockHash, int64_t now, Presence& result);
    bool SignLocalHash(const uint256& hash, std::vector<unsigned char>& signature);
    CPubKey LocalPublicKey() const;
    bool ApplyRemotePresence(const Presence& presence, int64_t now);
    uint256 LocalSessionId() const;
    void ForgetPeer(const uint256& sessionId);
    bool LastError(std::string& error) const;

private:
    mutable CCriticalSection cs;
    bool initialized;
    uint256 networkId;
    Position position;
    Settings settings;
    CKey sessionKey;
    CPubKey sessionPublicKey;
    uint64_t localSequence;
    int64_t lastLocalMoveMicros;
    std::map<uint256, NearbyPlayer> peers;
    std::map<uint256, std::deque<int64_t> > updateTimes;
    std::map<uint256, Position> sequenceBasePositions;
    std::set<uint256> sessionsWithSequenceBase;
    std::deque<int64_t> localUpdateTimes;
    std::string lastError;
    std::string settingsPath;

    bool SaveSettings(std::string& error) const;
    void SetError(const std::string& error);
};

Manager& GetManager();
bool IsRequested();
bool IsEnabled();
bool Initialize();
void BroadcastLocalPresence();
uint256 NetworkIdentifier();

}

#endif
