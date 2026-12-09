#include "game/dungeon/dungeonmap.h"
#include "game/dungeon/dungeonstate.h"

#include "random.h"
#include "test/test_bitcoin.h"

#include <boost/test/unit_test.hpp>

BOOST_FIXTURE_TEST_SUITE(dungeonmap_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(deterministic_generation_and_hash)
{
    uint256 networkId = GetRandHash();
    uint256 anchorHash = GetRandHash();
    Dungeon::Map first;
    Dungeon::Map second;
    BOOST_REQUIRE(Dungeon::GenerateMap(networkId, anchorHash, 1, first));
    BOOST_REQUIRE(Dungeon::GenerateMap(networkId, anchorHash, 1, second));
    BOOST_CHECK(first.mapHash == second.mapHash);
    BOOST_CHECK(first.tiles == second.tiles);
    BOOST_CHECK(Dungeon::ValidateMap(first));

    Dungeon::Map different;
    BOOST_REQUIRE(Dungeon::GenerateMap(networkId, GetRandHash(), 1, different));
    BOOST_CHECK(first.mapHash != different.mapHash);
}

BOOST_AUTO_TEST_CASE(map_entities_are_reachable_and_valid)
{
    Dungeon::Map map;
    BOOST_REQUIRE(Dungeon::GenerateMap(GetRandHash(), GetRandHash(), 3, map));
    BOOST_CHECK(map.tiles.size() == Dungeon::MAP_WIDTH * Dungeon::MAP_HEIGHT);
    BOOST_CHECK(map.IsFloor(map.playerStart[0].x, map.playerStart[0].y));
    BOOST_CHECK(map.IsFloor(map.playerStart[1].x, map.playerStart[1].y));
    BOOST_CHECK(map.IsFloor(map.goal.x, map.goal.y));
    for (unsigned int i = 0; i < Dungeon::COIN_COUNT; ++i)
        BOOST_CHECK(map.IsFloor(map.coins[i].x, map.coins[i].y));
    for (unsigned int i = 0; i < Dungeon::ENEMY_COUNT; ++i)
        BOOST_CHECK(Dungeon::ShortestPathDistance(map, map.playerStart[0],
                                                   map.enemies[i]) >= 8);
    BOOST_CHECK(Dungeon::ShortestPathDistance(map, map.playerStart[0], map.goal) >= 0);
}

BOOST_AUTO_TEST_CASE(enemy_path_tie_break_order)
{
    Dungeon::Map map;
    map.tiles.assign(Dungeon::MAP_WIDTH * Dungeon::MAP_HEIGHT, Dungeon::TILE_WALL);
    for (uint32_t y = 1; y < Dungeon::MAP_HEIGHT - 1; ++y)
        for (uint32_t x = 1; x < Dungeon::MAP_WIDTH - 1; ++x)
            map.tiles[y * Dungeon::MAP_WIDTH + x] = Dungeon::TILE_FLOOR;
    Dungeon::Position from(6, 6);
    Dungeon::Position target(5, 5);
    BOOST_CHECK(Dungeon::NextStepToward(map, from, target) == Dungeon::Position(6, 5));
    BOOST_CHECK(Dungeon::IsInputTickWithinWindow(20, 25));
    BOOST_CHECK(!Dungeon::IsInputTickWithinWindow(20, 26));
    BOOST_CHECK(Dungeon::IsInputTickWithinWindow(20, 11));
    BOOST_CHECK(!Dungeon::IsInputTickWithinWindow(20, 10));
}

BOOST_AUTO_TEST_SUITE_END()
