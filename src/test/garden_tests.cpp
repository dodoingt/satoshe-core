#include "world/garden/garden.h"

#include "random.h"
#include "streams.h"
#include "test/test_bitcoin.h"

#include <boost/filesystem.hpp>
#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <fstream>
#include <limits>

BOOST_FIXTURE_TEST_SUITE(garden_tests, BasicTestingSetup)

static Garden::Operation MakeOperation(const uint256& networkId, uint32_t x, uint32_t y,
                                       uint8_t item, uint32_t height,
                                       const uint256& anchorHash, const uint256& senderId,
                                       uint64_t sequence)
{
    Garden::Operation operation;
    operation.networkId = networkId;
    operation.x = (uint8_t)x;
    operation.y = (uint8_t)y;
    operation.item = item;
    operation.anchorBlockHeight = height;
    operation.anchorBlockHash = anchorHash;
    operation.senderId = senderId;
    operation.senderSequence = sequence;
    operation.operationHash = Garden::ComputeOperationHash(operation);
    return operation;
}

BOOST_AUTO_TEST_CASE(operation_validation_and_deduplication)
{
    uint256 networkId = GetRandHash();
    uint256 anchorHash = GetRandHash();
    uint256 senderId = GetRandHash();
    Garden::State state;
    state.Reset(networkId);

    Garden::Operation valid = MakeOperation(networkId, 63, 63, Garden::SEED, 100, anchorHash, senderId, 1);
    BOOST_CHECK(state.Apply(valid, 100) == Garden::APPLY_ACCEPTED);
    BOOST_CHECK(state.Apply(valid, 100) == Garden::APPLY_DUPLICATE);

    Garden::Operation invalid = MakeOperation(networkId, 64, 0, Garden::SEED, 100, anchorHash, senderId, 2);
    BOOST_CHECK(state.Apply(invalid, 100) == Garden::APPLY_INVALID);
    invalid = MakeOperation(networkId, 0, 0, 4, 100, anchorHash, senderId, 2);
    BOOST_CHECK(state.Apply(invalid, 100) == Garden::APPLY_INVALID);
    invalid = MakeOperation(GetRandHash(), 0, 0, Garden::SEED, 100, anchorHash, senderId, 2);
    BOOST_CHECK(state.Apply(invalid, 100) == Garden::APPLY_INVALID);
    invalid = MakeOperation(networkId, 0, 0, Garden::SEED, 101, anchorHash, senderId, 2);
    BOOST_CHECK(state.Apply(invalid, 100) == Garden::APPLY_INVALID);
    invalid = MakeOperation(networkId, 0, 0, Garden::SEED, 0, anchorHash, senderId, 2);
    BOOST_CHECK(state.Apply(invalid, 200) == Garden::APPLY_INVALID);
    invalid = valid;
    invalid.protocolVersion++;
    invalid.operationHash = Garden::ComputeOperationHash(invalid);
    BOOST_CHECK(state.Apply(invalid, 100) == Garden::APPLY_INVALID);
    invalid = valid;
    invalid.item = Garden::WATER;
    BOOST_CHECK(state.Apply(invalid, 100) == Garden::APPLY_INVALID);
}

BOOST_AUTO_TEST_CASE(fixed_wire_message_sizes)
{
    Garden::Operation operation;
    Garden::StateRequest request;
    Garden::Snapshot snapshot;
    snapshot.cells.resize(Garden::WIDTH * Garden::HEIGHT);

    CDataStream operationStream(SER_NETWORK, PROTOCOL_VERSION);
    operationStream << operation;
    BOOST_CHECK(operationStream.size() == Garden::OPERATION_MESSAGE_SIZE);

    CDataStream requestStream(SER_NETWORK, PROTOCOL_VERSION);
    requestStream << request;
    BOOST_CHECK(requestStream.size() == Garden::STATE_REQUEST_MESSAGE_SIZE);

    CDataStream snapshotStream(SER_NETWORK, PROTOCOL_VERSION);
    snapshotStream << snapshot;
    BOOST_CHECK(snapshotStream.size() == Garden::SNAPSHOT_MESSAGE_SIZE);

    CDataStream malformedSnapshot(SER_NETWORK, PROTOCOL_VERSION);
    malformedSnapshot << Garden::PROTOCOL_VERSION << GetRandHash() << (uint32_t)0;
    WriteCompactSize(malformedSnapshot, std::numeric_limits<uint64_t>::max());
    Garden::Snapshot decoded;
    BOOST_CHECK_THROW(malformedSnapshot >> decoded, std::ios_base::failure);
}

BOOST_AUTO_TEST_CASE(block_height_growth_and_neighbors)
{
    uint256 networkId = GetRandHash();
    uint256 anchorHash = GetRandHash();
    Garden::State state;
    state.Reset(networkId);

    Garden::Operation seed = MakeOperation(networkId, 10, 10, Garden::SEED, 10, anchorHash, GetRandHash(), 1);
    BOOST_CHECK(state.Apply(seed, 10) == Garden::APPLY_ACCEPTED);
    BOOST_CHECK(state.GrowthAt(10, 10, 12) == "SEED");
    BOOST_CHECK(state.GrowthAt(10, 10, 13) == "SPROUT");
    BOOST_CHECK(state.GrowthAt(10, 10, 16) == "FLOWER");
    BOOST_CHECK(state.GrowthAt(10, 10, 22) == "TREE");

    Garden::Operation water = MakeOperation(networkId, 11, 10, Garden::WATER, 10, anchorHash, GetRandHash(), 1);
    BOOST_CHECK(state.Apply(water, 10) == Garden::APPLY_ACCEPTED);
    BOOST_CHECK(state.GrowthAt(10, 10, 11) == "SEED");
    BOOST_CHECK(state.GrowthAt(10, 10, 12) == "SPROUT");
    BOOST_CHECK(state.GrowthAt(10, 10, 13) == "FLOWER");
    BOOST_CHECK(state.GrowthAt(10, 10, 16) == "TREE");

    Garden::Operation stone = MakeOperation(networkId, 10, 9, Garden::STONE, 10, anchorHash, GetRandHash(), 1);
    BOOST_CHECK(state.Apply(stone, 10) == Garden::APPLY_ACCEPTED);
    BOOST_CHECK(state.GrowthAt(10, 10, 30) == "SEED");
}

BOOST_AUTO_TEST_CASE(deterministic_conflict_order)
{
    uint256 networkId = GetRandHash();
    uint256 anchorHash = GetRandHash();
    Garden::State state;
    state.Reset(networkId);

    Garden::Operation older = MakeOperation(networkId, 2, 3, Garden::SEED, 10, anchorHash, GetRandHash(), 50);
    Garden::Operation newer = MakeOperation(networkId, 2, 3, Garden::STONE, 11, anchorHash, GetRandHash(), 1);
    BOOST_CHECK(state.Apply(older, 11) == Garden::APPLY_ACCEPTED);
    BOOST_CHECK(state.Apply(newer, 11) == Garden::APPLY_ACCEPTED);
    BOOST_CHECK(state.GetCell(2, 3).item == Garden::STONE);

    Garden::Operation sequenceWinner = MakeOperation(networkId, 2, 3, Garden::WATER, 11, anchorHash, GetRandHash(), 2);
    BOOST_CHECK(state.Apply(sequenceWinner, 11) == Garden::APPLY_ACCEPTED);
    BOOST_CHECK(state.GetCell(2, 3).item == Garden::WATER);

    Garden::Operation tieA = MakeOperation(networkId, 2, 3, Garden::SEED, 11, anchorHash, GetRandHash(), 2);
    Garden::Operation tieB = MakeOperation(networkId, 2, 3, Garden::STONE, 11, anchorHash, GetRandHash(), 2);
    Garden::State tieState;
    tieState.Reset(networkId);
    BOOST_CHECK(tieState.Apply(tieA, 11) == Garden::APPLY_ACCEPTED);
    BOOST_CHECK(tieState.Apply(tieB, 11) == Garden::APPLY_ACCEPTED);
    const uint256& expectedHash =
        std::lexicographical_compare(tieA.operationHash.begin(), tieA.operationHash.end(),
                                     tieB.operationHash.begin(), tieB.operationHash.end()) ?
        tieA.operationHash : tieB.operationHash;
    BOOST_CHECK(tieState.GetCell(2, 3).operationHash == expectedHash);

    Garden::State reverseState;
    reverseState.Reset(networkId);
    BOOST_CHECK(reverseState.Apply(tieB, 11) == Garden::APPLY_ACCEPTED);
    BOOST_CHECK(reverseState.Apply(tieA, 11) == Garden::APPLY_ACCEPTED);
    BOOST_CHECK(reverseState.GetCell(2, 3).operationHash == expectedHash);
}

BOOST_AUTO_TEST_CASE(snapshot_validation_and_merge)
{
    uint256 networkId = GetRandHash();
    Garden::State source;
    source.Reset(networkId);
    Garden::Operation operation = MakeOperation(networkId, 4, 5, Garden::WATER, 20,
                                                GetRandHash(), GetRandHash(), 7);
    BOOST_CHECK(source.Apply(operation, 20) == Garden::APPLY_ACCEPTED);

    Garden::Snapshot snapshot = source.GetSnapshot(20);
    Garden::State receiver;
    receiver.Reset(networkId);
    bool changed = false;
    BOOST_CHECK(receiver.Merge(snapshot, 20, changed));
    BOOST_CHECK(changed);
    BOOST_CHECK(receiver.GetCell(4, 5).operationHash == operation.operationHash);

    snapshot.cells[4 + 5 * Garden::WIDTH].item = Garden::STONE;
    BOOST_CHECK(!receiver.Merge(snapshot, 20, changed));
    BOOST_CHECK(receiver.GetCell(4, 5).item == Garden::WATER);

    snapshot = source.GetSnapshot(20);
    snapshot.networkId = GetRandHash();
    snapshot.stateHash = Garden::ComputeSnapshotHash(snapshot);
    BOOST_CHECK(!receiver.Merge(snapshot, 20, changed));
}

BOOST_AUTO_TEST_CASE(storage_roundtrip_and_corruption)
{
    boost::filesystem::path path = boost::filesystem::temp_directory_path() /
        boost::filesystem::unique_path("satoshe-garden-%%%%-%%%%.dat");
    uint256 networkId = GetRandHash();
    Garden::State source;
    source.Reset(networkId);
    Garden::Operation operation = MakeOperation(networkId, 12, 13, Garden::SEED, 8,
                                                GetRandHash(), GetRandHash(), 9);
    BOOST_CHECK(source.Apply(operation, 8) == Garden::APPLY_ACCEPTED);

    std::string error;
    BOOST_REQUIRE(source.Save(path, error));
    Garden::State loaded;
    BOOST_REQUIRE(loaded.Load(path, networkId, error));
    BOOST_CHECK(loaded.GetCell(12, 13).operationHash == operation.operationHash);

    std::fstream file(path.string().c_str(), std::ios::in | std::ios::out | std::ios::binary);
    BOOST_REQUIRE(file.good());
    file.seekg(64);
    char byte = 0;
    file.read(&byte, 1);
    file.seekp(64);
    byte ^= 1;
    file.write(&byte, 1);
    file.close();

    Garden::State corrupted;
    BOOST_CHECK(!corrupted.Load(path, networkId, error));
    BOOST_CHECK(corrupted.GetCell(12, 13).item == Garden::EMPTY);
    boost::filesystem::remove(path);
}

BOOST_AUTO_TEST_SUITE_END()
