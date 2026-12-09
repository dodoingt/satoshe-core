#include "game/dungeon/dungeonstate.h"

#include "random.h"
#include "test/test_bitcoin.h"

#include <boost/test/unit_test.hpp>

static Dungeon::Input MakeInput(const Dungeon::Map& map, uint8_t playerId,
                                uint8_t type, uint64_t sequence, uint64_t tick)
{
    Dungeon::Input input;
    input.networkId = map.networkId;
    input.roomId = GetRandHash();
    input.stage = map.stage;
    input.mapHash = map.mapHash;
    input.anchorBlockHash = map.anchorBlockHash;
    input.playerId = playerId;
    input.type = type;
    input.sequence = sequence;
    input.targetTick = tick;
    input.messageHash = Dungeon::ComputeInputHash(input);
    return input;
}

static Dungeon::Map MakeOpenMap()
{
    Dungeon::Map map;
    map.networkId = GetRandHash();
    map.anchorBlockHash = GetRandHash();
    map.seed = Dungeon::DeriveSeed(map.networkId, map.anchorBlockHash, 1, 0);
    map.tiles.assign(Dungeon::MAP_WIDTH * Dungeon::MAP_HEIGHT, Dungeon::TILE_WALL);
    for (uint32_t y = 1; y < Dungeon::MAP_HEIGHT - 1; ++y)
        for (uint32_t x = 1; x < Dungeon::MAP_WIDTH - 1; ++x)
            map.tiles[y * Dungeon::MAP_WIDTH + x] = Dungeon::TILE_FLOOR;
    map.playerStart[0] = Dungeon::Position(5, 5);
    map.playerStart[1] = Dungeon::Position(7, 5);
    map.goal = Dungeon::Position(30, 30);
    for (unsigned int i = 0; i < Dungeon::COIN_COUNT; ++i)
        map.coins[i] = Dungeon::Position((uint8_t)(2 + i), 2);
    map.enemies[0] = Dungeon::Position(6, 6);
    map.enemies[1] = Dungeon::Position(20, 20);
    map.enemies[2] = Dungeon::Position(25, 25);
    map.mapHash = Dungeon::ComputeMapHash(map);
    return map;
}

BOOST_FIXTURE_TEST_SUITE(dungeonstate_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(input_order_and_duplicate_are_deterministic)
{
    Dungeon::Map map = MakeOpenMap();
    Dungeon::State first;
    Dungeon::State second;
    first.Reset(map);
    second.Reset(map);

    Dungeon::Input up = MakeInput(map, 1, Dungeon::INPUT_MOVE_UP, 1, 1);
    Dungeon::Input right = MakeInput(map, 1, Dungeon::INPUT_MOVE_RIGHT, 2, 1);
    std::vector<Dungeon::Input> forward;
    forward.push_back(up);
    forward.push_back(right);
    std::vector<Dungeon::Input> reverse;
    reverse.push_back(right);
    reverse.push_back(up);
    first.AdvanceTick(forward);
    second.AdvanceTick(reverse);
    BOOST_CHECK(first.StateHash() == second.StateHash());
    BOOST_CHECK(!first.ApplyInput(up));
}

BOOST_AUTO_TEST_CASE(coin_collection_is_shared_and_idempotent)
{
    Dungeon::Map map = MakeOpenMap();
    map.coins[0] = map.playerStart[0];
    map.mapHash = Dungeon::ComputeMapHash(map);
    Dungeon::State state;
    state.Reset(map);
    state.AdvanceTick(std::vector<Dungeon::Input>());
    BOOST_CHECK(state.Score() == 1);
    BOOST_CHECK((state.CollectedCoins() & 1) != 0);
    state.AdvanceTick(std::vector<Dungeon::Input>());
    BOOST_CHECK(state.Score() == 1);
}

BOOST_AUTO_TEST_CASE(invulnerability_lasts_two_ticks_after_damage)
{
    Dungeon::Map map = MakeOpenMap();
    map.enemies[0] = Dungeon::Position(6, 5);
    map.mapHash = Dungeon::ComputeMapHash(map);
    Dungeon::State state;
    state.Reset(map);
    Dungeon::Input moveIntoEnemy =
        MakeInput(map, 1, Dungeon::INPUT_MOVE_RIGHT, 1, 1);
    state.AdvanceTick(std::vector<Dungeon::Input>(1, moveIntoEnemy));
    BOOST_CHECK(state.GetPlayer(1).hitPoints == 2);
    BOOST_CHECK(state.GetPlayer(1).invulnerabilityTicks == 2);
    state.AdvanceTick(std::vector<Dungeon::Input>());
    BOOST_CHECK(state.GetPlayer(1).hitPoints == 2);
    BOOST_CHECK(state.GetPlayer(1).invulnerabilityTicks == 1);
    state.AdvanceTick(std::vector<Dungeon::Input>());
    BOOST_CHECK(state.GetPlayer(1).hitPoints == 2);
    BOOST_CHECK(state.GetPlayer(1).invulnerabilityTicks == 0);
    state.AdvanceTick(std::vector<Dungeon::Input>());
    BOOST_CHECK(state.GetPlayer(1).hitPoints == 1);
}

BOOST_AUTO_TEST_CASE(snapshot_restore_rejects_nonfloor_positions)
{
    Dungeon::Map map = MakeOpenMap();
    Dungeon::State state;
    state.Reset(map);
    Dungeon::Position players[2] = {map.playerStart[0], map.playerStart[1]};
    players[1] = Dungeon::Position(0, 0);
    uint8_t hitPoints[2] = {3, 3};
    uint8_t invulnerability[2] = {0, 0};
    Dungeon::Position enemies[Dungeon::ENEMY_COUNT];
    for (unsigned int i = 0; i < Dungeon::ENEMY_COUNT; ++i)
        enemies[i] = map.enemies[i];
    BOOST_CHECK(!state.Restore(0, players, hitPoints, invulnerability, 1,
                               enemies, (1U << Dungeon::ENEMY_COUNT) - 1, 0, 0));
}

BOOST_AUTO_TEST_CASE(wall_movement_is_blocked)
{
    Dungeon::Map map;
    BOOST_REQUIRE(Dungeon::GenerateMap(GetRandHash(), GetRandHash(), 1, map));
    Dungeon::State state;
    state.Reset(map);
    Dungeon::Position start = state.GetPlayer(1).position;
    Dungeon::Input wallMove = MakeInput(map, 1, Dungeon::INPUT_MOVE_UP, 1, 1);
    std::vector<Dungeon::Input> inputs(1, wallMove);
    state.AdvanceTick(inputs);
    BOOST_CHECK(state.GetPlayer(1).position == start);
}

BOOST_AUTO_TEST_CASE(players_cannot_share_a_cell)
{
    Dungeon::Map map;
    BOOST_REQUIRE(Dungeon::GenerateMap(GetRandHash(), GetRandHash(), 1, map));
    Dungeon::State state;
    state.Reset(map);
    state.SetPlayerConnected(2, true);
    Dungeon::Position start = state.GetPlayer(1).position;
    Dungeon::Input moveIntoPlayer =
        MakeInput(map, 1, Dungeon::INPUT_MOVE_RIGHT, 1, 1);
    std::vector<Dungeon::Input> inputs(1, moveIntoPlayer);
    state.AdvanceTick(inputs);
    BOOST_CHECK(state.GetPlayer(1).position == start);
}

BOOST_AUTO_TEST_CASE(player_two_can_move_in_local_test_state)
{
    Dungeon::Map map = MakeOpenMap();
    Dungeon::State state;
    state.Reset(map);
    state.SetPlayerConnected(2, true);
    Dungeon::Input move =
        MakeInput(map, 2, Dungeon::INPUT_MOVE_UP, 1, 1);
    std::vector<Dungeon::Input> inputs(1, move);
    state.AdvanceTick(inputs);
    BOOST_CHECK(state.GetPlayer(2).position == Dungeon::Position(7, 4));
}

BOOST_AUTO_TEST_CASE(enemy_uses_distance_then_up_left_down_right_priority)
{
    Dungeon::Map map = MakeOpenMap();
    Dungeon::State state;
    state.Reset(map);
    state.SetPlayerConnected(2, true);
    state.AdvanceTick(std::vector<Dungeon::Input>());
    BOOST_CHECK(state.GetEnemy(0).position == Dungeon::Position(6, 5));
}

BOOST_AUTO_TEST_SUITE_END()
