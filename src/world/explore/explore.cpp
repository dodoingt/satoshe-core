#include "world/explore/explore.h"

#include "chainparams.h"
#include "clientversion.h"
#include "hash.h"
#include "streams.h"
#include "util.h"

#include <algorithm>
#include <cctype>
#include <ios>
#include <limits>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include <boost/filesystem.hpp>
#include <queue>

namespace Explore {
namespace {

static const uint32_t SETTINGS_MAGIC = 0x4558504c;
static const uint32_t SETTINGS_VERSION = 1;
static const int64_t TIMESTAMP_BUCKET_SECONDS = 10;
static const int64_t MAX_TIMESTAMP_AGE = 120;
static const int64_t PEER_OFFLINE_SECONDS = 15;
static const int64_t PEER_EXPIRE_SECONDS = 30;

bool IsContinuation(unsigned char ch)
{
    return (ch & 0xc0) == 0x80;
}

bool DecodeUtf8(const std::string& text, std::vector<uint32_t>& codepoints)
{
    codepoints.clear();
    for (size_t i = 0; i < text.size();) {
        const unsigned char first = (unsigned char)text[i];
        uint32_t cp = 0;
        size_t length = 0;
        if (first < 0x80) {
            cp = first;
            length = 1;
        } else if ((first & 0xe0) == 0xc0) {
            cp = first & 0x1f;
            length = 2;
            if (cp < 2)
                return false;
        } else if ((first & 0xf0) == 0xe0) {
            cp = first & 0x0f;
            length = 3;
        } else if ((first & 0xf8) == 0xf0) {
            cp = first & 0x07;
            length = 4;
            if (cp > 4)
                return false;
        } else {
            return false;
        }
        if (i + length > text.size())
            return false;
        for (size_t j = 1; j < length; ++j) {
            const unsigned char next = (unsigned char)text[i + j];
            if (!IsContinuation(next))
                return false;
            cp = (cp << 6) | (next & 0x3f);
        }
        if ((length == 2 && cp < 0x80) ||
            (length == 3 && cp < 0x800) ||
            (length == 4 && cp < 0x10000) ||
            cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
            return false;
        codepoints.push_back(cp);
        i += length;
    }
    return true;
}

bool IsControl(uint32_t cp)
{
    return cp <= 0x1f || (cp >= 0x7f && cp <= 0x9f) ||
           cp == 0x2028 || cp == 0x2029;
}

bool IsWhitespace(uint32_t cp)
{
    return cp == 0x20 || (cp >= 0x09 && cp <= 0x0d) || cp == 0x00a0 ||
           cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200a) ||
           cp == 0x202f || cp == 0x205f || cp == 0x3000;
}

bool IsExcludedMarkup(const std::string& name)
{
    std::string lower = name;
    for (size_t i = 0; i < lower.size(); ++i) {
        if (lower[i] >= 'A' && lower[i] <= 'Z')
            lower[i] = (char)(lower[i] - 'A' + 'a');
    }
    const size_t colon = lower.find(':');
    bool hasScheme = colon != std::string::npos && colon > 0;
    for (size_t i = 0; hasScheme && i < colon; ++i) {
        const char ch = lower[i];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
              ch == '+' || ch == '-' || ch == '.'))
            hasScheme = false;
    }
    return hasScheme ||
           lower.find("www.") != std::string::npos ||
           lower.find('@') != std::string::npos ||
           name.find('<') != std::string::npos ||
           name.find('>') != std::string::npos ||
           name.find('&') != std::string::npos;
}

uint256 SigningHash(const Presence& presence)
{
    CHashWriter writer(SER_GETHASH, PROTOCOL_VERSION);
    writer << std::string("Satoshe Explore Presence v1");
    writer << presence.protocolVersion;
    writer << presence.networkId;
    writer << presence.sessionPublicKey;
    writer << presence.displayName;
    writer << presence.x;
    writer << presence.y;
    writer << presence.appearanceColor;
    writer << presence.sequence;
    writer << presence.anchorBlockHash;
    writer << presence.timestampBucket;
    return writer.GetHash();
}

uint256 MessageHash(const Presence& presence)
{
    CHashWriter writer(SER_GETHASH, PROTOCOL_VERSION);
    writer << SigningHash(presence);
    writer << presence.signature;
    return writer.GetHash();
}

bool IsValidPresence(const Presence& presence, const uint256& networkId, int64_t now)
{
    if (presence.protocolVersion != PROTOCOL_VERSION ||
        presence.networkId != networkId ||
        !presence.sessionPublicKey.IsValid() ||
        !IsValidPosition(presence.x, presence.y) ||
        !IsWalkable(TerrainAt(networkId, presence.x, presence.y)) ||
        presence.sequence == 0 ||
        presence.signature.size() != 65 ||
        presence.displayName.size() > 48 ||
        (presence.displayName.size() != 0 &&
         !ValidateDisplayName(presence.displayName)) ||
        presence.appearanceColor != AppearanceColor(SessionId(presence.sessionPublicKey)) ||
        presence.timestampBucket < 0)
        return false;

    if (presence.timestampBucket > INT64_MAX / TIMESTAMP_BUCKET_SECONDS)
        return false;
    const int64_t timestamp = presence.timestampBucket * TIMESTAMP_BUCKET_SECONDS;
    if (timestamp < now - MAX_TIMESTAMP_AGE || timestamp > now + TIMESTAMP_BUCKET_SECONDS)
        return false;
    CPubKey recovered;
    if (!recovered.RecoverCompact(SigningHash(presence), presence.signature) ||
        recovered != presence.sessionPublicKey)
        return false;
    return MessageHash(presence) == presence.messageHash;
}

bool SaveFile(const boost::filesystem::path& path, const std::vector<unsigned char>& bytes,
              std::string& error)
{
    const boost::filesystem::path temporaryPath = path.string() + ".tmp";
    FILE* file = fopen(temporaryPath.string().c_str(), "wb");
    if (!file) {
        error = "Unable to write Explore settings.";
        return false;
    }
    bool success = bytes.empty() ||
        fwrite(&bytes[0], 1, bytes.size(), file) == bytes.size();
    if (success)
        FileCommit(file);
    if (fclose(file) != 0)
        success = false;
    if (!success || !RenameOver(temporaryPath, path)) {
        error = "Unable to save Explore settings.";
        return false;
    }
    return true;
}

}

int32_t ChunkCoordinate(int32_t coordinate)
{
    int32_t quotient = coordinate / CHUNK_SIZE;
    if (coordinate < 0 && coordinate % CHUNK_SIZE != 0)
        --quotient;
    return quotient;
}

bool IsValidPosition(int32_t x, int32_t y)
{
    return x >= WORLD_MIN && x <= WORLD_MAX &&
           y >= WORLD_MIN && y <= WORLD_MAX;
}

TerrainType TerrainAt(const uint256& networkId, int32_t x, int32_t y)
{
    if (!IsValidPosition(x, y))
        return ROCK;
    if (x >= -16 && x <= 16 && y >= -16 && y <= 16)
        return GRASS;

    CHashWriter writer(SER_GETHASH, PROTOCOL_VERSION);
    writer << std::string("Satoshe Explore terrain v1");
    writer << networkId;
    writer << PROTOCOL_VERSION;
    writer << x;
    writer << y;
    const uint256 hash = writer.GetHash();
    const unsigned int value = hash.begin()[0] % 100;
    if (value < 45)
        return GRASS;
    if (value < 58)
        return TREE;
    if (value < 70)
        return WATER;
    if (value < 80)
        return ROCK;
    if (value < 91)
        return SAND;
    return FLOWER;
}

bool IsWalkable(TerrainType terrain)
{
    return terrain == GRASS || terrain == SAND || terrain == FLOWER;
}

bool CanMove(const uint256& networkId, int32_t x, int32_t y, int32_t dx, int32_t dy)
{
    if ((dx == 0 && dy == 0) || (dx != 0 && dy != 0) ||
        dx < -1 || dx > 1 || dy < -1 || dy > 1 ||
        !IsValidPosition(x, y) ||
        !IsWalkable(TerrainAt(networkId, x, y)))
        return false;
    const int64_t nextX = (int64_t)x + dx;
    const int64_t nextY = (int64_t)y + dy;
    return IsValidPosition((int32_t)nextX, (int32_t)nextY) &&
           IsWalkable(TerrainAt(networkId, (int32_t)nextX, (int32_t)nextY));
}

const char* TerrainName(TerrainType terrain)
{
    switch (terrain) {
    case GRASS: return "GRASS";
    case TREE: return "TREE";
    case WATER: return "WATER";
    case ROCK: return "ROCK";
    case SAND: return "SAND";
    case FLOWER: return "FLOWER";
    }
    return "UNKNOWN";
}

bool ValidateDisplayName(const std::string& name)
{
    if (name.empty() || name.size() > 48 || IsExcludedMarkup(name))
        return false;
    std::vector<uint32_t> codepoints;
    if (!DecodeUtf8(name, codepoints) || codepoints.empty() || codepoints.size() > 16)
        return false;
    bool hasNonWhitespace = false;
    for (size_t i = 0; i < codepoints.size(); ++i) {
        if (IsControl(codepoints[i]))
            return false;
        if (!IsWhitespace(codepoints[i]))
            hasNonWhitespace = true;
    }
    return hasNonWhitespace;
}

uint256 PresenceSigningHash(const Presence& presence)
{
    return SigningHash(presence);
}

uint256 PresenceMessageHash(const Presence& presence)
{
    return MessageHash(presence);
}

bool ValidatePresence(const Presence& presence, const uint256& networkId, int64_t now)
{
    return IsValidPresence(presence, networkId, now);
}

uint256 SessionId(const CPubKey& key)
{
    CHashWriter writer(SER_GETHASH, PROTOCOL_VERSION);
    writer << std::string("Satoshe Explore Session ID v1");
    writer << key;
    return writer.GetHash();
}

uint8_t AppearanceColor(const uint256& sessionId)
{
    return (uint8_t)(sessionId.begin()[0] % 12);
}

bool VerifySessionSignature(const CPubKey& key, const uint256& hash,
                            const std::vector<unsigned char>& signature)
{
    CPubKey recovered;
    return key.IsValid() && signature.size() == 65 &&
           recovered.RecoverCompact(hash, signature) && recovered == key;
}

Manager::Manager() : initialized(false), localSequence(0), lastLocalMoveMicros(0)
{
}

bool Manager::Initialize(const uint256& networkIdIn, std::string& error)
{
    LOCK(cs);
    if (initialized)
        return networkId == networkIdIn;
    networkId = networkIdIn;
    position = Position(0, 0);
    sessionKey.MakeNewKey(true);
    sessionPublicKey = sessionKey.GetPubKey();
    const std::string suffix = SessionId(sessionPublicKey).GetHex().substr(0, 4);
    settings.displayName = "Explorer-" + suffix;
    settingsPath = (GetDataDir(true) / "explore.dat").string();

    const boost::filesystem::path path(settingsPath);
    bool saveDefaults = !boost::filesystem::exists(path);
    if (boost::filesystem::exists(path)) {
        try {
            const uintmax_t size = boost::filesystem::file_size(path);
            if (size == 0 || size > 65536)
                throw std::ios_base::failure("Explore settings size is invalid");
            FILE* file = fopen(path.string().c_str(), "rb");
            if (!file)
                throw std::ios_base::failure("Explore settings could not be opened");
            std::vector<unsigned char> bytes((size_t)size);
            const bool readOk = fread(&bytes[0], 1, bytes.size(), file) == bytes.size();
            fclose(file);
            if (!readOk)
                throw std::ios_base::failure("Explore settings could not be read");
            CDataStream stream(bytes, SER_DISK, CLIENT_VERSION);
            uint32_t magic = 0, version = 0;
            uint256 storedNetwork;
            stream >> magic >> version >> storedNetwork;
            if (magic != SETTINGS_MAGIC || version != SETTINGS_VERSION ||
                storedNetwork != networkId)
                throw std::ios_base::failure("Explore settings header is invalid");
            stream >> position.x >> position.y >> settings.displayName >>
                settings.publishName >> settings.showPlayers >>
                settings.soundEnabled >> settings.reduceMotion >>
                settings.bookmarks >> settings.blocked >> settings.muted;
            if (!stream.empty() || !IsValidPosition(position.x, position.y) ||
                !IsWalkable(TerrainAt(networkId, position.x, position.y)) ||
                !ValidateDisplayName(settings.displayName) ||
                settings.bookmarks.size() > 20)
                throw std::ios_base::failure("Explore settings contents are invalid");
            for (size_t i = 0; i < settings.bookmarks.size(); ++i) {
                if (!IsValidPosition(settings.bookmarks[i].x, settings.bookmarks[i].y))
                    throw std::ios_base::failure("Explore bookmark coordinates are invalid");
            }
        } catch (const std::exception& e) {
            settings = Settings();
            settings.displayName = "Explorer-" + suffix;
            position = Position(0, 0);
            error = strprintf("Explore settings were invalid and defaults were loaded: %s", e.what());
            lastError = error;
            saveDefaults = true;
        }
    }
    initialized = true;
    if (saveDefaults) {
        std::string saveError;
        if (!SaveSettings(saveError)) {
            SetError(saveError);
            if (error.empty())
                error = saveError;
            return false;
        }
    }
    if (!error.empty())
        return false;
    return true;
}

bool Manager::IsInitialized() const
{
    LOCK(cs);
    return initialized;
}

Position Manager::LocalPosition() const
{
    LOCK(cs);
    return position;
}

bool Manager::MoveLocal(int32_t dx, int32_t dy, Position& result)
{
    if ((dx == 0 && dy == 0) || (dx != 0 && dy != 0) ||
        dx < -1 || dx > 1 || dy < -1 || dy > 1)
        return false;
    LOCK(cs);
    if (!initialized)
        return false;
    const int64_t nowMicros = GetTimeMicros();
    if (lastLocalMoveMicros != 0 && nowMicros - lastLocalMoveMicros < 200000)
        return false;
    if (!CanMove(networkId, position.x, position.y, dx, dy))
        return false;
    const int64_t x = (int64_t)position.x + dx;
    const int64_t y = (int64_t)position.y + dy;
    position = Position((int32_t)x, (int32_t)y);
    lastLocalMoveMicros = nowMicros;
    result = position;
    std::string error;
    if (!SaveSettings(error))
        SetError(error);
    return true;
}

bool Manager::MoveTowardSpawn(Position& result)
{
    LOCK(cs);
    if (!initialized)
        return false;
    if (position.x == 0 && position.y == 0)
        return false;
    const int64_t nowMicros = GetTimeMicros();
    if (lastLocalMoveMicros != 0 && nowMicros - lastLocalMoveMicros < 200000)
        return false;

    const int32_t minX = std::max(WORLD_MIN, position.x - 64);
    const int32_t maxX = std::min(WORLD_MAX, position.x + 64);
    const int32_t minY = std::max(WORLD_MIN, position.y - 64);
    const int32_t maxY = std::min(WORLD_MAX, position.y + 64);
    typedef std::pair<int32_t, int32_t> Coordinate;
    std::queue<Position> pending;
    std::map<Coordinate, Position> firstSteps;
    const Coordinate start(position.x, position.y);
    firstSteps[start] = position;
    pending.push(position);
    Position best = position;
    int64_t bestDistance = llabs((int64_t)position.x) + llabs((int64_t)position.y);
    const int32_t offsets[4][2] = {{0, -1}, {-1, 0}, {0, 1}, {1, 0}};
    while (!pending.empty()) {
        const Position current = pending.front();
        pending.pop();
        const Coordinate currentKey(current.x, current.y);
        const Position firstStep = firstSteps[currentKey];
        const int64_t distance = llabs((int64_t)current.x) + llabs((int64_t)current.y);
        if (distance < bestDistance) {
            best = current;
            bestDistance = distance;
            if (bestDistance == 0)
                break;
        }
        for (unsigned int i = 0; i < 4; ++i) {
            const int32_t x = current.x + offsets[i][0];
            const int32_t y = current.y + offsets[i][1];
            const Coordinate key(x, y);
            if (x < minX || x > maxX || y < minY || y > maxY ||
                firstSteps.count(key) != 0 ||
                !IsWalkable(TerrainAt(networkId, x, y)))
                continue;
            firstSteps[key] = currentKey == start ? Position(x, y) : firstStep;
            pending.push(Position(x, y));
        }
    }
    if (bestDistance == llabs((int64_t)position.x) + llabs((int64_t)position.y))
        return false;
    const Coordinate bestKey(best.x, best.y);
    position = firstSteps[bestKey];
    lastLocalMoveMicros = nowMicros;
    result = position;
    std::string error;
    if (!SaveSettings(error))
        SetError(error);
    return true;
}

Settings Manager::GetSettings() const
{
    LOCK(cs);
    return settings;
}

bool Manager::SetSettings(const Settings& newSettings, std::string& error)
{
    if (!ValidateDisplayName(newSettings.displayName) ||
        newSettings.bookmarks.size() > 20)
    {
        error = "Explore name or bookmark list is invalid.";
        return false;
    }
    for (size_t i = 0; i < newSettings.bookmarks.size(); ++i) {
        if (!IsValidPosition(newSettings.bookmarks[i].x, newSettings.bookmarks[i].y)) {
            error = "Explore bookmark coordinate is invalid.";
            return false;
        }
    }
    LOCK(cs);
    settings = newSettings;
    if (!SaveSettings(error)) {
        SetError(error);
        return false;
    }
    return true;
}

bool Manager::AddBookmark(const Position& bookmark, std::string& error)
{
    if (!IsValidPosition(bookmark.x, bookmark.y)) {
        error = "Bookmark coordinates are invalid.";
        return false;
    }
    LOCK(cs);
    if (settings.bookmarks.size() >= 20) {
        error = "At most 20 Explore bookmarks are allowed.";
        return false;
    }
    settings.bookmarks.push_back(bookmark);
    if (!SaveSettings(error)) {
        settings.bookmarks.pop_back();
        SetError(error);
        return false;
    }
    return true;
}

bool Manager::RemoveBookmark(size_t index, std::string& error)
{
    LOCK(cs);
    if (index >= settings.bookmarks.size()) {
        error = "Bookmark index is invalid.";
        return false;
    }
    const Position saved = settings.bookmarks[index];
    settings.bookmarks.erase(settings.bookmarks.begin() + index);
    if (!SaveSettings(error)) {
        settings.bookmarks.insert(settings.bookmarks.begin() + index, saved);
        SetError(error);
        return false;
    }
    return true;
}

std::vector<NearbyPlayer> Manager::Nearby(int64_t now)
{
    LOCK(cs);
    std::vector<NearbyPlayer> result;
    for (std::map<uint256, NearbyPlayer>::iterator it = peers.begin(); it != peers.end();) {
        const int64_t age = now - it->second.lastSeen;
        if (age >= PEER_EXPIRE_SECONDS) {
            updateTimes.erase(it->first);
            sequenceBasePositions.erase(it->first);
            sessionsWithSequenceBase.erase(it->first);
            peers.erase(it++);
            continue;
        }
        it->second.online = age < PEER_OFFLINE_SECONDS;
        const int64_t distance = llabs((int64_t)position.x - it->second.presence.x) +
                                 llabs((int64_t)position.y - it->second.presence.y);
        if (settings.showPlayers && settings.blocked.count(it->first) == 0 &&
            distance <= DISPLAY_RADIUS)
            result.push_back(it->second);
        ++it;
    }
    return result;
}

size_t Manager::OnlineCount(int64_t now)
{
    LOCK(cs);
    size_t count = 0;
    for (std::map<uint256, NearbyPlayer>::const_iterator it = peers.begin();
         it != peers.end(); ++it) {
        if (now - it->second.lastSeen < PEER_OFFLINE_SECONDS)
            ++count;
    }
    return count;
}

bool Manager::PresenceFor(const uint256& sessionId, int64_t now, Presence& result,
                          int64_t* lastSeen)
{
    LOCK(cs);
    std::map<uint256, NearbyPlayer>::iterator it = peers.find(sessionId);
    if (it == peers.end())
        return false;
    if (now - it->second.lastSeen >= PEER_EXPIRE_SECONDS) {
        peers.erase(it);
        updateTimes.erase(sessionId);
        sequenceBasePositions.erase(sessionId);
        sessionsWithSequenceBase.erase(sessionId);
        return false;
    }
    result = it->second.presence;
    if (lastSeen)
        *lastSeen = it->second.lastSeen;
    return true;
}

bool Manager::CreateLocalPresence(const uint256& anchorBlockHash, int64_t now,
                                  Presence& result)
{
    LOCK(cs);
    if (!initialized || localSequence == std::numeric_limits<uint64_t>::max())
        return false;
    while (!localUpdateTimes.empty() && now - localUpdateTimes.front() >= 1)
        localUpdateTimes.pop_front();
    if (localUpdateTimes.size() >= MAX_UPDATES_PER_SECOND)
        return false;
    result.protocolVersion = PROTOCOL_VERSION;
    result.networkId = networkId;
    result.sessionPublicKey = sessionPublicKey;
    result.displayName = settings.publishName ? settings.displayName : "";
    result.x = position.x;
    result.y = position.y;
    result.appearanceColor = AppearanceColor(SessionId(sessionPublicKey));
    result.sequence = ++localSequence;
    result.anchorBlockHash = anchorBlockHash;
    result.timestampBucket = now / TIMESTAMP_BUCKET_SECONDS;
    if (!sessionKey.SignCompact(SigningHash(result), result.signature))
        return false;
    result.messageHash = MessageHash(result);
    localUpdateTimes.push_back(now);
    return true;
}

bool Manager::SignLocalHash(const uint256& hash, std::vector<unsigned char>& signature)
{
    LOCK(cs);
    return initialized && sessionKey.SignCompact(hash, signature);
}

CPubKey Manager::LocalPublicKey() const
{
    LOCK(cs);
    return sessionPublicKey;
}

bool Manager::ApplyRemotePresence(const Presence& presence, int64_t now)
{
    LOCK(cs);
    if (!initialized || !IsValidPresence(presence, networkId, now))
        return false;
    const uint256 sessionId = SessionId(presence.sessionPublicKey);
    if (sessionId == SessionId(sessionPublicKey))
        return false;

    for (std::map<uint256, NearbyPlayer>::iterator it = peers.begin(); it != peers.end();) {
        if (now - it->second.lastSeen >= PEER_EXPIRE_SECONDS) {
            updateTimes.erase(it->first);
            sequenceBasePositions.erase(it->first);
            sessionsWithSequenceBase.erase(it->first);
            peers.erase(it++);
        } else {
            ++it;
        }
    }

    std::map<uint256, NearbyPlayer>::iterator existing = peers.find(sessionId);
    if (existing == peers.end() && peers.size() >= MAX_TRACKED_PEERS)
        return false;

    std::deque<int64_t>& timestamps = updateTimes[sessionId];
    while (!timestamps.empty() && now - timestamps.front() >= 1)
        timestamps.pop_front();
    if (timestamps.size() >= MAX_UPDATES_PER_SECOND)
        return false;
    timestamps.push_back(now);

    if (existing != peers.end()) {
        if (presence.sequence < existing->second.presence.sequence)
            return false;
        const Position basePosition = presence.sequence == existing->second.presence.sequence
            ? sequenceBasePositions[sessionId]
            : Position(existing->second.presence.x, existing->second.presence.y);
        const int64_t distance = llabs((int64_t)presence.x - basePosition.x) +
                                 llabs((int64_t)presence.y - basePosition.y);
        const int64_t maximumDistance = presence.sequence == existing->second.presence.sequence &&
            sessionsWithSequenceBase.count(sessionId) == 0 ? 0 : 1;
        if (distance > maximumDistance)
            return false;
        if (presence.sequence == existing->second.presence.sequence) {
            if (presence.messageHash.GetHex() >=
                existing->second.presence.messageHash.GetHex())
                return false;
            existing->second.presence = presence;
            existing->second.lastSeen = now;
            return true;
        }
        sequenceBasePositions[sessionId] = basePosition;
        sessionsWithSequenceBase.insert(sessionId);
    } else {
        sequenceBasePositions[sessionId] = Position(presence.x, presence.y);
        sessionsWithSequenceBase.erase(sessionId);
    }
    NearbyPlayer player;
    player.presence = presence;
    player.lastSeen = now;
    player.online = true;
    peers[sessionId] = player;
    return true;
}

uint256 Manager::LocalSessionId() const
{
    LOCK(cs);
    if (!sessionPublicKey.IsValid())
        return uint256();
    return SessionId(sessionPublicKey);
}

void Manager::ForgetPeer(const uint256& sessionId)
{
    LOCK(cs);
    peers.erase(sessionId);
    updateTimes.erase(sessionId);
    sequenceBasePositions.erase(sessionId);
    sessionsWithSequenceBase.erase(sessionId);
}

bool Manager::LastError(std::string& error) const
{
    LOCK(cs);
    error = lastError;
    return !error.empty();
}

bool Manager::SaveSettings(std::string& error) const
{
    CDataStream stream(SER_DISK, CLIENT_VERSION);
    stream << SETTINGS_MAGIC << SETTINGS_VERSION << networkId
           << position.x << position.y << settings.displayName
           << settings.publishName << settings.showPlayers
           << settings.soundEnabled << settings.reduceMotion
           << settings.bookmarks << settings.blocked << settings.muted;
    const std::vector<unsigned char> bytes(stream.begin(), stream.end());
    return SaveFile(boost::filesystem::path(settingsPath), bytes, error);
}

void Manager::SetError(const std::string& error)
{
    lastError = error;
    LogPrintf("Explore: %s\n", error);
}

Manager& GetManager()
{
    static Manager manager;
    return manager;
}

bool IsRequested()
{
    return GetBoolArg("-explore", false);
}

bool IsEnabled()
{
    if (!IsRequested())
        return false;
    const std::string network = Params().NetworkIDString();
    if (network != "regtest" && network != "test")
        return false;
    Initialize();
    return GetManager().IsInitialized();
}

bool Initialize()
{
    std::string error;
    if (!GetManager().Initialize(NetworkIdentifier(), error)) {
        if (!error.empty())
            LogPrintf("Explore initialization warning: %s\n", error);
        return false;
    }
    return true;
}

uint256 NetworkIdentifier()
{
    return Params().GenesisBlock().GetHash();
}

}
