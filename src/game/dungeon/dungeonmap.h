#ifndef SATOSHE_GAME_DUNGEON_DUNGEONMAP_H
#define SATOSHE_GAME_DUNGEON_DUNGEONMAP_H

#include "serialize.h"
#include "uint256.h"

#include <stdint.h>
#include <vector>

namespace Dungeon {

static const uint32_t PROTOCOL_VERSION = 3;
static const uint32_t MAP_WIDTH = 32;
static const uint32_t MAP_HEIGHT = 32;
static const uint32_t COIN_COUNT = 8;
static const uint32_t ENEMY_COUNT = 3;
static const uint32_t MAP_GENERATION_ATTEMPTS = 16;

enum TileType {
    TILE_WALL = 0,
    TILE_FLOOR = 1
};

struct Position
{
    uint8_t x;
    uint8_t y;

    Position() : x(0), y(0) {}
    Position(uint8_t xIn, uint8_t yIn) : x(xIn), y(yIn) {}

    bool operator==(const Position& other) const
    {
        return x == other.x && y == other.y;
    }

    bool operator!=(const Position& other) const
    {
        return !(*this == other);
    }

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action, int nType, int nVersion)
    {
        READWRITE(x);
        READWRITE(y);
    }
};

struct Map
{
    uint32_t stage;
    uint256 networkId;
    uint256 anchorBlockHash;
    uint256 seed;
    uint256 mapHash;
    std::vector<uint8_t> tiles;
    Position playerStart[2];
    Position goal;
    Position coins[COIN_COUNT];
    Position enemies[ENEMY_COUNT];

    Map();
    bool IsFloor(uint32_t x, uint32_t y) const;
};

uint256 DeriveSeed(const uint256& networkId, const uint256& anchorBlockHash,
                   uint32_t stage, uint32_t retry);
uint256 ComputeMapHash(const Map& map);
int ShortestPathDistance(const Map& map, const Position& start, const Position& end);
Position NextStepToward(const Map& map, const Position& from, const Position& target);
bool ValidateMap(const Map& map);
bool GenerateMap(const uint256& networkId, const uint256& anchorBlockHash,
                 uint32_t stage, Map& result);

}

#endif
