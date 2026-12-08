#ifndef SATOSHE_WORLD_GARDEN_GARDEN_H
#define SATOSHE_WORLD_GARDEN_GARDEN_H

#include "sync.h"
#include "serialize.h"
#include "uint256.h"

#include <boost/filesystem/path.hpp>

#include <stdint.h>
#include <deque>
#include <ios>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace Garden {

static const uint32_t PROTOCOL_VERSION = 1;
static const uint32_t FORMAT_VERSION = 1;
static const uint32_t WIDTH = 64;
static const uint32_t HEIGHT = 64;
static const uint32_t MAX_ANCHOR_AGE = 144;
static const unsigned int MAX_P2P_MESSAGE_SIZE = 1024 * 1024;
static const unsigned int MAX_MESSAGES_PER_SECOND = 5;
static const unsigned int OPERATION_MESSAGE_SIZE = 147;
static const unsigned int STATE_REQUEST_MESSAGE_SIZE = 36;
static const unsigned int SNAPSHOT_MESSAGE_SIZE = 4 + 32 + 4 + 3 +
    WIDTH * HEIGHT * (1 + 4 + 32 + 32 + 8 + 32) + 32;

enum ItemType {
    EMPTY = 0,
    SEED = 1,
    WATER = 2,
    STONE = 3
};

enum ApplyResult {
    APPLY_INVALID,
    APPLY_DUPLICATE,
    APPLY_ACCEPTED
};

struct Operation
{
    uint32_t protocolVersion;
    uint256 networkId;
    uint8_t x;
    uint8_t y;
    uint8_t item;
    uint256 anchorBlockHash;
    uint32_t anchorBlockHeight;
    uint256 senderId;
    uint64_t senderSequence;
    uint256 operationHash;

    Operation();

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename OperationType>
    inline void SerializationOp(Stream& s, OperationType ser_action, int nType, int nVersion)
    {
        READWRITE(protocolVersion);
        READWRITE(networkId);
        READWRITE(x);
        READWRITE(y);
        READWRITE(item);
        READWRITE(anchorBlockHash);
        READWRITE(anchorBlockHeight);
        READWRITE(senderId);
        READWRITE(senderSequence);
        READWRITE(operationHash);
    }
};

struct Cell
{
    uint8_t item;
    uint32_t anchorBlockHeight;
    uint256 anchorBlockHash;
    uint256 senderId;
    uint64_t senderSequence;
    uint256 operationHash;

    Cell();

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename OperationType>
    inline void SerializationOp(Stream& s, OperationType ser_action, int nType, int nVersion)
    {
        READWRITE(item);
        READWRITE(anchorBlockHeight);
        READWRITE(anchorBlockHash);
        READWRITE(senderId);
        READWRITE(senderSequence);
        READWRITE(operationHash);
    }
};

struct Snapshot
{
    uint32_t protocolVersion;
    uint256 networkId;
    uint32_t baseBlockHeight;
    std::vector<Cell> cells;
    uint256 stateHash;

    Snapshot();

    template <typename Stream>
    inline void SerializeCells(Stream& s, CSerActionUnserialize, int nType, int nVersion)
    {
        uint64_t cellCount = ReadCompactSize(s);
        if (cellCount != WIDTH * HEIGHT)
            throw std::ios_base::failure("Invalid Garden snapshot cell count");
        cells.resize(cellCount);
        for (size_t i = 0; i < cells.size(); ++i)
            ::SerReadWrite(s, cells[i], nType, nVersion, CSerActionUnserialize());
    }

    template <typename Stream>
    inline void SerializeCells(Stream& s, CSerActionSerialize, int nType, int nVersion)
    {
        if (cells.size() != WIDTH * HEIGHT)
            throw std::ios_base::failure("Invalid Garden snapshot cell count");
        WriteCompactSize(s, cells.size());
        for (size_t i = 0; i < cells.size(); ++i)
            ::SerReadWrite(s, cells[i], nType, nVersion, CSerActionSerialize());
    }

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename OperationType>
    inline void SerializationOp(Stream& s, OperationType ser_action, int nType, int nVersion)
    {
        READWRITE(protocolVersion);
        READWRITE(networkId);
        READWRITE(baseBlockHeight);
        SerializeCells(s, ser_action, nType, nVersion);
        READWRITE(stateHash);
    }
};

struct StateRequest
{
    uint32_t protocolVersion;
    uint256 networkId;

    StateRequest();

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename OperationType>
    inline void SerializationOp(Stream& s, OperationType ser_action, int nType, int nVersion)
    {
        READWRITE(protocolVersion);
        READWRITE(networkId);
    }
};

uint256 ComputeOperationHash(const Operation& operation);
uint256 ComputeSnapshotHash(const Snapshot& snapshot);
bool IsValidItem(uint8_t item);
bool IsEmptyCell(const Cell& cell);
bool IsValidCellRecord(const Cell& cell, uint32_t x, uint32_t y, const uint256& networkId);
bool WinsConflict(const Cell& candidate, const Cell& current);
std::string ItemName(uint8_t item);
std::string GrowthName(const std::vector<Cell>& cells, uint32_t x, uint32_t y, uint32_t currentHeight);

class State
{
public:
    State();

    void Reset(const uint256& networkId);
    bool Load(const boost::filesystem::path& path, const uint256& networkId, std::string& error);
    bool Save(const boost::filesystem::path& path, std::string& error) const;
    ApplyResult Apply(const Operation& operation, uint32_t currentHeight, bool* changed = 0);
    bool Merge(const Snapshot& snapshot, uint32_t currentHeight, bool& changed);
    Snapshot GetSnapshot(uint32_t baseHeight) const;
    Cell GetCell(uint32_t x, uint32_t y) const;
    std::string GrowthAt(uint32_t x, uint32_t y, uint32_t currentHeight) const;

private:
    std::vector<Cell> cells;
    uint256 networkId;
    std::set<uint256> seenOperations;
    std::deque<uint256> operationOrder;

    void RememberOperation(const uint256& operationHash);
    bool ValidateOperation(const Operation& operation, uint32_t currentHeight) const;
    bool MergeCell(uint32_t x, uint32_t y, const Cell& candidate);
};

class Manager
{
public:
    Manager();

    bool Initialize(const boost::filesystem::path& path, const uint256& networkId, std::string& error);
    bool IsInitialized() const;
    bool CreateLocalOperation(uint32_t x, uint32_t y, uint8_t item,
                              uint32_t anchorHeight, const uint256& anchorHash,
                              Operation& operation);
    ApplyResult ApplyRemoteOperation(const Operation& operation, uint32_t currentHeight);
    bool MergeSnapshot(const Snapshot& snapshot, uint32_t currentHeight, bool& changed);
    Snapshot GetSnapshot(uint32_t baseHeight) const;
    Cell GetCell(uint32_t x, uint32_t y) const;
    std::string GrowthAt(uint32_t x, uint32_t y, uint32_t currentHeight) const;
    bool AllowPeerMessage(int peerId);
    bool RecordPeerSnapshot(int peerId, const uint256& stateHash);
    void ForgetPeer(int peerId);
    bool LastError(std::string& error) const;
private:
    mutable CCriticalSection cs;
    State state;
    boost::filesystem::path dataPath;
    uint256 networkId;
    uint256 localSenderId;
    uint64_t localSequence;
    bool initialized;
    std::string lastError;
    std::map<int, std::deque<int64_t> > peerMessages;
    std::map<int, uint256> peerSnapshots;

    void RecordError(const std::string& error);
};

Manager& GetManager();
bool IsEnabled();
bool IsRequested();
bool Initialize();
bool SubmitLocal(uint32_t x, uint32_t y, uint8_t item);

}

#endif
