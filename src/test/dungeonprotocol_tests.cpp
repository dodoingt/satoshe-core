#include "game/dungeon/dungeonprotocol.h"

#include "streams.h"
#include "test/test_bitcoin.h"

#include <boost/test/unit_test.hpp>

BOOST_FIXTURE_TEST_SUITE(dungeonprotocol_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(fixed_wire_sizes)
{
    Dungeon::RoomRequest request;
    Dungeon::Input input;
    Dungeon::Snapshot snapshot;
    CDataStream requestStream(SER_NETWORK, PROTOCOL_VERSION);
    CDataStream inputStream(SER_NETWORK, PROTOCOL_VERSION);
    CDataStream snapshotStream(SER_NETWORK, PROTOCOL_VERSION);
    requestStream << request;
    inputStream << input;
    snapshotStream << snapshot;
    BOOST_CHECK(requestStream.size() == Dungeon::ROOM_REQUEST_MESSAGE_SIZE);
    BOOST_CHECK(inputStream.size() == Dungeon::INPUT_MESSAGE_SIZE);
    BOOST_CHECK(snapshotStream.size() == Dungeon::STATE_MESSAGE_SIZE);
}

BOOST_AUTO_TEST_SUITE_END()
