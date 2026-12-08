#include "world/garden/garden.h"

#include "chainparams.h"
#include "clientversion.h"
#include "hash.h"
#include "random.h"
#include "streams.h"
#include "util.h"
#include "utiltime.h"

#include <boost/filesystem.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>

namespace Garden {

static const char FILE_MAGIC[8] = {'S', 'A', 'T', 'G', 'A', 'R', 'D', 'N'};
static const size_t CELL_COUNT = WIDTH * HEIGHT;
static const size_t CELL_SERIALIZED_SIZE = 1 + 4 + 32 + 32 + 8 + 32;
static const size_t FILE_SIZE = 8 + 1 + 2 + 2 + 32 + CELL_COUNT * CELL_SERIALIZED_SIZE + 32;
static const size_t MAX_SEEN_OPERATIONS = 50000;

Operation::Operation() :
    protocolVersion(PROTOCOL_VERSION),
    x(0),
    y(0),
    item(EMPTY),
    anchorBlockHeight(0),
    senderSequence(0)
{
}

Cell::Cell() :
    item(EMPTY),
    anchorBlockHeight(0),
    senderSequence(0)
{
}

Snapshot::Snapshot() :
    protocolVersion(PROTOCOL_VERSION),
    baseBlockHeight(0)
{
}

StateRequest::StateRequest() :
    protocolVersion(PROTOCOL_VERSION)
{
}

uint256 ComputeOperationHash(const Operation& operation)
{
    CHashWriter writer(SER_GETHASH, PROTOCOL_VERSION);
    writer << operation.protocolVersion;
    writer << operation.networkId;
    writer << operation.x;
    writer << operation.y;
    writer << operation.item;
    writer << operation.anchorBlockHash;
    writer << operation.anchorBlockHeight;
    writer << operation.senderId;
    writer << operation.senderSequence;
    return writer.GetHash();
}

uint256 ComputeSnapshotHash(const Snapshot& snapshot)
{
    CHashWriter writer(SER_GETHASH, PROTOCOL_VERSION);
    writer << snapshot.protocolVersion;
    writer << snapshot.networkId;
    writer << snapshot.cells;
    return writer.GetHash();
}

bool IsValidItem(uint8_t item)
{
    return item <= STONE;
}

bool IsEmptyCell(const Cell& cell)
{
    return cell.item == EMPTY &&
           cell.anchorBlockHeight == 0 &&
           cell.anchorBlockHash.IsNull() &&
           cell.senderId.IsNull() &&
           cell.senderSequence == 0 &&
           cell.operationHash.IsNull();
}

bool IsValidCellRecord(const Cell& cell, uint32_t x, uint32_t y, const uint256& networkId)
{
    if (IsEmptyCell(cell))
        return true;
    if (!IsValidItem(cell.item) || cell.senderId.IsNull() || cell.senderSequence == 0 ||
        cell.operationHash.IsNull() || cell.anchorBlockHash.IsNull())
        return false;

    Operation operation;
    operation.networkId = networkId;
    operation.x = (uint8_t)x;
    operation.y = (uint8_t)y;
    operation.item = cell.item;
    operation.anchorBlockHash = cell.anchorBlockHash;
    operation.anchorBlockHeight = cell.anchorBlockHeight;
    operation.senderId = cell.senderId;
    operation.senderSequence = cell.senderSequence;
    operation.operationHash = cell.operationHash;
    return ComputeOperationHash(operation) == cell.operationHash;
}

bool WinsConflict(const Cell& candidate, const Cell& current)
{
    if (candidate.anchorBlockHeight != current.anchorBlockHeight)
        return candidate.anchorBlockHeight > current.anchorBlockHeight;
    if (candidate.senderSequence != current.senderSequence)
        return candidate.senderSequence > current.senderSequence;
    return std::lexicographical_compare(candidate.operationHash.begin(), candidate.operationHash.end(),
                                        current.operationHash.begin(), current.operationHash.end());
}

std::string ItemName(uint8_t item)
{
    switch (item) {
    case EMPTY: return "EMPTY";
    case SEED: return "SEED";
    case WATER: return "WATER";
    case STONE: return "STONE";
    default: return "INVALID";
    }
}

std::string GrowthName(const std::vector<Cell>& cells, uint32_t x, uint32_t y, uint32_t currentHeight)
{
    if (cells.size() != CELL_COUNT || x >= WIDTH || y >= HEIGHT)
        return "EMPTY";

    const Cell& cell = cells[y * WIDTH + x];
    if (cell.item != SEED)
        return ItemName(cell.item);

    bool hasWater = false;
    bool hasStone = false;
    const int dx[4] = {0, 0, -1, 1};
    const int dy[4] = {-1, 1, 0, 0};
    for (unsigned int i = 0; i < 4; ++i) {
        int nx = (int)x + dx[i];
        int ny = (int)y + dy[i];
        if (nx < 0 || ny < 0 || nx >= (int)WIDTH || ny >= (int)HEIGHT)
            continue;
        uint8_t neighbor = cells[ny * WIDTH + nx].item;
        hasWater = hasWater || neighbor == WATER;
        hasStone = hasStone || neighbor == STONE;
    }

    if (hasStone || currentHeight < cell.anchorBlockHeight)
        return "SEED";

    uint32_t age = currentHeight - cell.anchorBlockHeight;
    uint32_t sproutHeight = hasWater ? 2 : 3;
    uint32_t flowerHeight = hasWater ? 3 : 6;
    uint32_t treeHeight = hasWater ? 6 : 12;
    if (age >= treeHeight)
        return "TREE";
    if (age >= flowerHeight)
        return "FLOWER";
    if (age >= sproutHeight)
        return "SPROUT";
    return "SEED";
}

State::State() : cells(CELL_COUNT)
{
}

void State::Reset(const uint256& networkIdIn)
{
    cells.assign(CELL_COUNT, Cell());
    networkId = networkIdIn;
    seenOperations.clear();
    operationOrder.clear();
}

bool State::Load(const boost::filesystem::path& path, const uint256& networkIdIn, std::string& error)
{
    Reset(networkIdIn);
    error.clear();

    if (!boost::filesystem::exists(path))
        return true;

    boost::system::error_code fileSizeError;
    uintmax_t fileSize = boost::filesystem::file_size(path, fileSizeError);
    if (fileSizeError || fileSize != FILE_SIZE) {
        error = "Garden file has an invalid size";
        return false;
    }

    std::vector<char> bytes(FILE_SIZE);
    std::ifstream file(path.string().c_str(), std::ios::in | std::ios::binary);
    if (!file || !file.read(&bytes[0], bytes.size())) {
        error = "Unable to read Garden file";
        return false;
    }

    uint256 expectedChecksum = Hash(bytes.begin(), bytes.begin() + bytes.size() - 32);
    CDataStream stream(bytes.begin(), bytes.end(), SER_DISK, CLIENT_VERSION);
    char magic[sizeof(FILE_MAGIC)];
    uint8_t version = 0;
    uint16_t width = 0;
    uint16_t height = 0;
    uint256 storedNetworkId;
    std::vector<Cell> loaded(CELL_COUNT);
    uint256 storedChecksum;
    try {
        stream.read(magic, sizeof(magic));
        stream >> version >> width >> height >> storedNetworkId;
        for (size_t i = 0; i < loaded.size(); ++i)
            stream >> loaded[i];
        stream >> storedChecksum;
    } catch (const std::exception&) {
        error = "Garden file is corrupt";
        return false;
    }

    if (std::memcmp(magic, FILE_MAGIC, sizeof(magic)) != 0 ||
        version != FORMAT_VERSION || width != WIDTH || height != HEIGHT ||
        storedNetworkId != networkIdIn || storedChecksum != expectedChecksum || !stream.empty()) {
        error = "Garden file header or checksum is invalid";
        return false;
    }

    for (uint32_t y = 0; y < HEIGHT; ++y) {
        for (uint32_t x = 0; x < WIDTH; ++x) {
            const Cell& cell = loaded[y * WIDTH + x];
            if (!IsValidCellRecord(cell, x, y, networkIdIn)) {
                error = "Garden file contains an invalid cell";
                return false;
            }
        }
    }

    cells.swap(loaded);
    for (size_t i = 0; i < cells.size(); ++i) {
        if (!IsEmptyCell(cells[i]))
            RememberOperation(cells[i].operationHash);
    }
    return true;
}

bool State::Save(const boost::filesystem::path& path, std::string& error) const
{
    error.clear();
    CDataStream stream(SER_DISK, CLIENT_VERSION);
    stream.write(FILE_MAGIC, sizeof(FILE_MAGIC));
    stream << (uint8_t)FORMAT_VERSION << (uint16_t)WIDTH << (uint16_t)HEIGHT << networkId;
    for (size_t i = 0; i < cells.size(); ++i)
        stream << cells[i];
    uint256 checksum = Hash(stream.begin(), stream.end());
    stream << checksum;

    if (stream.size() != FILE_SIZE) {
        error = "Garden file serialization size mismatch";
        return false;
    }

    boost::filesystem::path temporaryPath = path;
    temporaryPath += ".tmp";
    std::ofstream file(temporaryPath.string().c_str(), std::ios::out | std::ios::binary | std::ios::trunc);
    if (!file) {
        error = "Unable to create Garden file";
        return false;
    }
    file.write(&stream[0], stream.size());
    file.flush();
    bool writeOk = file.good();
    file.close();
    if (!writeOk) {
        error = "Unable to write Garden file";
        std::remove(temporaryPath.string().c_str());
        return false;
    }
    if (!RenameOver(temporaryPath, path)) {
        error = "Unable to replace Garden file";
        std::remove(temporaryPath.string().c_str());
        return false;
    }
    return true;
}

void State::RememberOperation(const uint256& operationHash)
{
    if (operationHash.IsNull() || !seenOperations.insert(operationHash).second)
        return;
    operationOrder.push_back(operationHash);
    while (operationOrder.size() > MAX_SEEN_OPERATIONS) {
        seenOperations.erase(operationOrder.front());
        operationOrder.pop_front();
    }
}

bool State::ValidateOperation(const Operation& operation, uint32_t currentHeight) const
{
    if (operation.protocolVersion != PROTOCOL_VERSION ||
        operation.networkId != networkId ||
        operation.x >= WIDTH || operation.y >= HEIGHT ||
        !IsValidItem(operation.item) ||
        operation.senderId.IsNull() || operation.senderSequence == 0 ||
        operation.anchorBlockHash.IsNull() ||
        operation.anchorBlockHeight > currentHeight ||
        currentHeight - operation.anchorBlockHeight > MAX_ANCHOR_AGE)
        return false;
    return ComputeOperationHash(operation) == operation.operationHash;
}

bool State::MergeCell(uint32_t x, uint32_t y, const Cell& candidate)
{
    Cell& current = cells[y * WIDTH + x];
    if (!WinsConflict(candidate, current) &&
        !(candidate.anchorBlockHeight == current.anchorBlockHeight &&
          candidate.senderSequence == current.senderSequence &&
          candidate.operationHash == current.operationHash))
        return false;
    if (candidate.operationHash == current.operationHash)
        return false;
    current = candidate;
    return true;
}

ApplyResult State::Apply(const Operation& operation, uint32_t currentHeight, bool* changed)
{
    if (changed)
        *changed = false;
    if (!ValidateOperation(operation, currentHeight))
        return APPLY_INVALID;
    if (seenOperations.count(operation.operationHash))
        return APPLY_DUPLICATE;

    RememberOperation(operation.operationHash);
    Cell candidate;
    candidate.item = operation.item;
    candidate.anchorBlockHeight = operation.anchorBlockHeight;
    candidate.anchorBlockHash = operation.anchorBlockHash;
    candidate.senderId = operation.senderId;
    candidate.senderSequence = operation.senderSequence;
    candidate.operationHash = operation.operationHash;
    bool stateChanged = MergeCell(operation.x, operation.y, candidate);
    if (changed)
        *changed = stateChanged;
    return APPLY_ACCEPTED;
}

bool State::Merge(const Snapshot& snapshot, uint32_t currentHeight, bool& changed)
{
    changed = false;
    if (snapshot.protocolVersion != PROTOCOL_VERSION ||
        snapshot.networkId != networkId ||
        snapshot.cells.size() != CELL_COUNT ||
        ComputeSnapshotHash(snapshot) != snapshot.stateHash)
        return false;

    for (uint32_t y = 0; y < HEIGHT; ++y) {
        for (uint32_t x = 0; x < WIDTH; ++x) {
            const Cell& cell = snapshot.cells[y * WIDTH + x];
            if (!IsValidCellRecord(cell, x, y, networkId) ||
                (!IsEmptyCell(cell) &&
                 (cell.anchorBlockHeight > snapshot.baseBlockHeight ||
                  cell.anchorBlockHeight > currentHeight)))
                return false;
        }
    }

    for (uint32_t y = 0; y < HEIGHT; ++y) {
        for (uint32_t x = 0; x < WIDTH; ++x) {
            const Cell& candidate = snapshot.cells[y * WIDTH + x];
            if (IsEmptyCell(candidate))
                continue;
            RememberOperation(candidate.operationHash);
            if (MergeCell(x, y, candidate))
                changed = true;
        }
    }
    return true;
}

Snapshot State::GetSnapshot(uint32_t baseHeight) const
{
    Snapshot snapshot;
    snapshot.networkId = networkId;
    snapshot.baseBlockHeight = baseHeight;
    snapshot.cells = cells;
    snapshot.stateHash = ComputeSnapshotHash(snapshot);
    return snapshot;
}

Cell State::GetCell(uint32_t x, uint32_t y) const
{
    if (x >= WIDTH || y >= HEIGHT)
        return Cell();
    return cells[y * WIDTH + x];
}

std::string State::GrowthAt(uint32_t x, uint32_t y, uint32_t currentHeight) const
{
    return GrowthName(cells, x, y, currentHeight);
}

Manager::Manager() :
    localSequence(0),
    initialized(false)
{
}

bool Manager::Initialize(const boost::filesystem::path& path, const uint256& networkIdIn, std::string& error)
{
    LOCK(cs);
    if (initialized) {
        error = lastError;
        return networkId == networkIdIn && dataPath == path;
    }

    dataPath = path;
    networkId = networkIdIn;
    localSenderId = GetRandHash();
    localSequence = 0;
    peerMessages.clear();
    bool loaded = state.Load(dataPath, networkId, error);
    initialized = true;
    lastError = error;
    return loaded;
}

bool Manager::IsInitialized() const
{
    LOCK(cs);
    return initialized;
}

bool Manager::CreateLocalOperation(uint32_t x, uint32_t y, uint8_t item,
                                   uint32_t anchorHeight, const uint256& anchorHash,
                                   Operation& operation)
{
    LOCK(cs);
    if (!initialized || x >= WIDTH || y >= HEIGHT || !IsValidItem(item) ||
        anchorHash.IsNull() || localSequence == std::numeric_limits<uint64_t>::max())
        return false;

    operation.protocolVersion = PROTOCOL_VERSION;
    operation.networkId = networkId;
    operation.x = (uint8_t)x;
    operation.y = (uint8_t)y;
    operation.item = item;
    operation.anchorBlockHash = anchorHash;
    operation.anchorBlockHeight = anchorHeight;
    operation.senderId = localSenderId;
    operation.senderSequence = ++localSequence;
    operation.operationHash = ComputeOperationHash(operation);

    bool changed = false;
    ApplyResult result = state.Apply(operation, anchorHeight, &changed);
    if (result != APPLY_ACCEPTED)
        return false;
    if (!changed)
        return true;

    std::string error;
    if (!state.Save(dataPath, error))
        RecordError(error);
    else
        lastError.clear();
    return true;
}

ApplyResult Manager::ApplyRemoteOperation(const Operation& operation, uint32_t currentHeight)
{
    LOCK(cs);
    if (!initialized)
        return APPLY_INVALID;

    bool changed = false;
    ApplyResult result = state.Apply(operation, currentHeight, &changed);
    if (result != APPLY_ACCEPTED)
        return result;
    if (!changed)
        return result;

    std::string error;
    if (!state.Save(dataPath, error))
        RecordError(error);
    else
        lastError.clear();
    return result;
}

bool Manager::MergeSnapshot(const Snapshot& snapshot, uint32_t currentHeight, bool& changed)
{
    LOCK(cs);
    changed = false;
    if (!initialized || !state.Merge(snapshot, currentHeight, changed))
        return false;
    if (!changed)
        return true;

    std::string error;
    if (!state.Save(dataPath, error))
        RecordError(error);
    else
        lastError.clear();
    return true;
}

Snapshot Manager::GetSnapshot(uint32_t baseHeight) const
{
    LOCK(cs);
    return state.GetSnapshot(baseHeight);
}

Cell Manager::GetCell(uint32_t x, uint32_t y) const
{
    LOCK(cs);
    return state.GetCell(x, y);
}

std::string Manager::GrowthAt(uint32_t x, uint32_t y, uint32_t currentHeight) const
{
    LOCK(cs);
    return state.GrowthAt(x, y, currentHeight);
}

bool Manager::AllowPeerMessage(int peerId)
{
    LOCK(cs);
    int64_t now = GetTimeMicros();
    std::deque<int64_t>& timestamps = peerMessages[peerId];
    if (!timestamps.empty() && now < timestamps.back())
        timestamps.clear();
    while (!timestamps.empty() && now >= timestamps.front() &&
           now - timestamps.front() >= 1000000)
        timestamps.pop_front();
    if (timestamps.size() >= MAX_MESSAGES_PER_SECOND)
        return false;
    timestamps.push_back(now);
    return true;
}

bool Manager::RecordPeerSnapshot(int peerId, const uint256& stateHash)
{
    LOCK(cs);
    bool disagreement = false;
    for (std::map<int, uint256>::const_iterator it = peerSnapshots.begin();
         it != peerSnapshots.end(); ++it) {
        if (it->first != peerId && it->second != stateHash) {
            disagreement = true;
            break;
        }
    }
    peerSnapshots[peerId] = stateHash;
    return disagreement;
}

void Manager::ForgetPeer(int peerId)
{
    LOCK(cs);
    peerMessages.erase(peerId);
    peerSnapshots.erase(peerId);
}

bool Manager::LastError(std::string& error) const
{
    LOCK(cs);
    error = lastError;
    return !error.empty();
}

void Manager::RecordError(const std::string& error)
{
    lastError = error;
    LogPrintf("Garden persistence error: %s\n", error);
}

Manager& GetManager()
{
    static Manager manager;
    return manager;
}

bool IsRequested()
{
    return GetBoolArg("-garden", false);
}

bool IsEnabled()
{
    if (!IsRequested())
        return false;
    std::string network = Params().NetworkIDString();
    if (network == "test" || network == "regtest")
        return true;

    static CCriticalSection warningCs;
    static bool warningIssued = false;
    {
        LOCK(warningCs);
        if (!warningIssued) {
            LogPrintf("Warning: -garden=1 is only available on testnet and regtest; Garden is disabled on this network\n");
            warningIssued = true;
        }
    }
    return false;
}

bool Initialize()
{
    if (!IsEnabled())
        return false;
    std::string error;
    bool loaded = GetManager().Initialize(GetDataDir() / "garden.dat",
                                          Params().GenesisBlock().GetHash(), error);
    if (!loaded && !error.empty())
        LogPrintf("Garden data could not be loaded; starting with an empty garden: %s\n", error);
    return GetManager().IsInitialized();
}

}
