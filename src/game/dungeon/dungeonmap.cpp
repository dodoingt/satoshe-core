#include "game/dungeon/dungeonmap.h"

#include "hash.h"
#include "streams.h"

#include <algorithm>
#include <queue>

namespace Dungeon {
namespace {

class DungeonRng
{
public:
    explicit DungeonRng(const uint256& seed)
    {
        state = 0;
        for (unsigned int i = 0; i < 8; ++i)
            state |= (uint64_t)seed.begin()[i] << (i * 8);
        if (state == 0)
            state = 0x9e3779b97f4a7c15ULL;
    }

    uint64_t Next()
    {
        state += 0x9e3779b97f4a7c15ULL;
        uint64_t value = state;
        value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
        value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
        return value ^ (value >> 31);
    }

    uint32_t Bounded(uint32_t limit)
    {
        return limit == 0 ? 0 : (uint32_t)(Next() % limit);
    }

private:
    uint64_t state;
};

static const int DX[4] = {0, -1, 0, 1};
static const int DY[4] = {-1, 0, 1, 0};

static std::vector<int> DistancesFrom(const Map& map, const Position& start)
{
    std::vector<int> distances(MAP_WIDTH * MAP_HEIGHT, -1);
    std::queue<Position> pending;
    distances[start.y * MAP_WIDTH + start.x] = 0;
    pending.push(start);
    while (!pending.empty()) {
        Position current = pending.front();
        pending.pop();
        int nextDistance = distances[current.y * MAP_WIDTH + current.x] + 1;
        for (unsigned int direction = 0; direction < 4; ++direction) {
            int x = (int)current.x + DX[direction];
            int y = (int)current.y + DY[direction];
            if (x < 0 || y < 0 || x >= (int)MAP_WIDTH || y >= (int)MAP_HEIGHT ||
                !map.IsFloor(x, y))
                continue;
            int index = y * MAP_WIDTH + x;
            if (distances[index] >= 0)
                continue;
            distances[index] = nextDistance;
            pending.push(Position((uint8_t)x, (uint8_t)y));
        }
    }
    return distances;
}

static bool IsOccupied(const Map& map, const Position& position)
{
    if (position == map.playerStart[0] || position == map.playerStart[1] ||
        position == map.goal)
        return true;
    for (unsigned int i = 0; i < COIN_COUNT; ++i)
        if (position == map.coins[i])
            return true;
    for (unsigned int i = 0; i < ENEMY_COUNT; ++i)
        if (position == map.enemies[i])
            return true;
    return false;
}

static bool GenerateAttempt(const uint256& networkId, const uint256& anchorBlockHash,
                            uint32_t stage, uint32_t retry, Map& map)
{
    map = Map();
    map.stage = stage;
    map.networkId = networkId;
    map.anchorBlockHash = anchorBlockHash;
    map.seed = DeriveSeed(networkId, anchorBlockHash, stage, retry);
    map.tiles.assign(MAP_WIDTH * MAP_HEIGHT, TILE_WALL);
    DungeonRng rng(map.seed);

    std::vector<Position> stack;
    std::vector<bool> visited(MAP_WIDTH * MAP_HEIGHT, false);
    const Position start(1, 1);
    map.tiles[start.y * MAP_WIDTH + start.x] = TILE_FLOOR;
    visited[start.y * MAP_WIDTH + start.x] = true;
    stack.push_back(start);

    while (!stack.empty()) {
        Position current = stack.back();
        Position options[4];
        unsigned int optionCount = 0;
        for (unsigned int direction = 0; direction < 4; ++direction) {
            int x = (int)current.x + DX[direction] * 2;
            int y = (int)current.y + DY[direction] * 2;
            if (x < 1 || y < 1 || x >= (int)MAP_WIDTH - 1 || y >= (int)MAP_HEIGHT - 1)
                continue;
            if (!visited[y * MAP_WIDTH + x])
                options[optionCount++] = Position((uint8_t)x, (uint8_t)y);
        }
        if (optionCount == 0) {
            stack.pop_back();
            continue;
        }

        Position next = options[rng.Bounded(optionCount)];
        uint8_t middleX = (uint8_t)(((unsigned int)current.x + next.x) / 2);
        uint8_t middleY = (uint8_t)(((unsigned int)current.y + next.y) / 2);
        map.tiles[middleY * MAP_WIDTH + middleX] = TILE_FLOOR;
        map.tiles[next.y * MAP_WIDTH + next.x] = TILE_FLOOR;
        visited[next.y * MAP_WIDTH + next.x] = true;
        stack.push_back(next);
    }

    map.playerStart[0] = start;
    map.playerStart[1] = Position(2, 1);
    map.tiles[map.playerStart[1].y * MAP_WIDTH + map.playerStart[1].x] = TILE_FLOOR;

    std::vector<int> distances = DistancesFrom(map, start);
    int farthestDistance = -1;
    for (uint32_t y = 0; y < MAP_HEIGHT; ++y) {
        for (uint32_t x = 0; x < MAP_WIDTH; ++x) {
            int distance = distances[y * MAP_WIDTH + x];
            if (distance > farthestDistance) {
                farthestDistance = distance;
                map.goal = Position((uint8_t)x, (uint8_t)y);
            }
        }
    }
    if (farthestDistance <= 0)
        return false;

    std::vector<Position> candidates;
    for (uint32_t y = 1; y < MAP_HEIGHT - 1; ++y) {
        for (uint32_t x = 1; x < MAP_WIDTH - 1; ++x) {
            Position candidate((uint8_t)x, (uint8_t)y);
            if (map.IsFloor(x, y) && !IsOccupied(map, candidate))
                candidates.push_back(candidate);
        }
    }
    for (size_t i = candidates.size(); i > 1; --i) {
        size_t selected = rng.Bounded((uint32_t)i);
        std::swap(candidates[i - 1], candidates[selected]);
    }

    unsigned int selectedCount = 0;
    for (size_t i = 0; i < candidates.size() && selectedCount < COIN_COUNT; ++i) {
        map.coins[selectedCount++] = candidates[i];
    }
    if (selectedCount != COIN_COUNT)
        return false;

    selectedCount = 0;
    for (size_t i = 0; i < candidates.size() && selectedCount < ENEMY_COUNT; ++i) {
        const Position& candidate = candidates[i];
        int distance = distances[candidate.y * MAP_WIDTH + candidate.x];
        if (distance < 8 || IsOccupied(map, candidate))
            continue;
        map.enemies[selectedCount++] = candidate;
    }
    if (selectedCount != ENEMY_COUNT)
        return false;

    map.mapHash = ComputeMapHash(map);
    return ValidateMap(map);
}

static void BuildFallback(Map& map, const uint256& networkId,
                          const uint256& anchorBlockHash, uint32_t stage)
{
    map = Map();
    map.stage = stage;
    map.networkId = networkId;
    map.anchorBlockHash = anchorBlockHash;
    map.seed = DeriveSeed(networkId, anchorBlockHash, stage, MAP_GENERATION_ATTEMPTS);
    map.tiles.assign(MAP_WIDTH * MAP_HEIGHT, TILE_WALL);
    for (uint32_t y = 1; y < MAP_HEIGHT - 1; ++y)
        for (uint32_t x = 1; x < MAP_WIDTH - 1; ++x)
            map.tiles[y * MAP_WIDTH + x] = TILE_FLOOR;

    map.playerStart[0] = Position(1, 1);
    map.playerStart[1] = Position(2, 1);
    map.goal = Position(30, 30);
    map.coins[0] = Position(4, 4);
    map.coins[1] = Position(8, 8);
    map.coins[2] = Position(12, 12);
    map.coins[3] = Position(16, 16);
    map.coins[4] = Position(20, 20);
    map.coins[5] = Position(24, 24);
    map.coins[6] = Position(28, 28);
    map.coins[7] = Position(29, 29);
    map.enemies[0] = Position(20, 10);
    map.enemies[1] = Position(10, 20);
    map.enemies[2] = Position(25, 25);
    map.mapHash = ComputeMapHash(map);
}

}

Map::Map() : stage(1), tiles(MAP_WIDTH * MAP_HEIGHT, TILE_WALL)
{
}

bool Map::IsFloor(uint32_t x, uint32_t y) const
{
    return x < MAP_WIDTH && y < MAP_HEIGHT &&
        tiles.size() == MAP_WIDTH * MAP_HEIGHT &&
        tiles[y * MAP_WIDTH + x] == TILE_FLOOR;
}

uint256 DeriveSeed(const uint256& networkId, const uint256& anchorBlockHash,
                   uint32_t stage, uint32_t retry)
{
    CDataStream stream(SER_GETHASH, PROTOCOL_VERSION);
    stream << networkId << anchorBlockHash << stage << PROTOCOL_VERSION << retry;
    return Hash(stream.begin(), stream.end());
}

uint256 ComputeMapHash(const Map& map)
{
    CDataStream stream(SER_GETHASH, PROTOCOL_VERSION);
    stream << PROTOCOL_VERSION << map.networkId << map.anchorBlockHash << map.stage
           << map.seed << map.tiles << map.playerStart[0] << map.playerStart[1]
           << map.goal;
    for (unsigned int i = 0; i < COIN_COUNT; ++i)
        stream << map.coins[i];
    for (unsigned int i = 0; i < ENEMY_COUNT; ++i)
        stream << map.enemies[i];
    return Hash(stream.begin(), stream.end());
}

int ShortestPathDistance(const Map& map, const Position& start, const Position& end)
{
    if (!map.IsFloor(start.x, start.y) || !map.IsFloor(end.x, end.y))
        return -1;
    std::vector<int> distances = DistancesFrom(map, start);
    return distances[end.y * MAP_WIDTH + end.x];
}

Position NextStepToward(const Map& map, const Position& from, const Position& target)
{
    if (!map.IsFloor(from.x, from.y) || !map.IsFloor(target.x, target.y))
        return from;
    std::vector<int> distances = DistancesFrom(map, target);
    int currentDistance = distances[from.y * MAP_WIDTH + from.x];
    if (currentDistance <= 0)
        return from;
    for (unsigned int direction = 0; direction < 4; ++direction) {
        int x = (int)from.x + DX[direction];
        int y = (int)from.y + DY[direction];
        if (x < 0 || y < 0 || x >= (int)MAP_WIDTH || y >= (int)MAP_HEIGHT ||
            !map.IsFloor(x, y))
            continue;
        if (distances[y * MAP_WIDTH + x] == currentDistance - 1)
            return Position((uint8_t)x, (uint8_t)y);
    }
    return from;
}

bool ValidateMap(const Map& map)
{
    if (map.tiles.size() != MAP_WIDTH * MAP_HEIGHT ||
        !map.IsFloor(map.playerStart[0].x, map.playerStart[0].y) ||
        !map.IsFloor(map.playerStart[1].x, map.playerStart[1].y) ||
        !map.IsFloor(map.goal.x, map.goal.y) ||
        map.playerStart[0] == map.playerStart[1])
        return false;

    unsigned int startDistance =
        (map.playerStart[0].x > map.playerStart[1].x ?
         map.playerStart[0].x - map.playerStart[1].x :
         map.playerStart[1].x - map.playerStart[0].x) +
        (map.playerStart[0].y > map.playerStart[1].y ?
         map.playerStart[0].y - map.playerStart[1].y :
         map.playerStart[1].y - map.playerStart[0].y);
    if (startDistance != 1)
        return false;

    std::vector<int> distances = DistancesFrom(map, map.playerStart[0]);
    if (distances[map.goal.y * MAP_WIDTH + map.goal.x] < 0 ||
        distances[map.playerStart[1].y * MAP_WIDTH + map.playerStart[1].x] < 0)
        return false;

    std::vector<Position> occupied;
    occupied.push_back(map.playerStart[0]);
    occupied.push_back(map.playerStart[1]);
    occupied.push_back(map.goal);
    for (unsigned int i = 0; i < COIN_COUNT; ++i) {
        const Position& coin = map.coins[i];
        if (!map.IsFloor(coin.x, coin.y) ||
            std::find(occupied.begin(), occupied.end(), coin) != occupied.end())
            return false;
        occupied.push_back(coin);
    }
    for (unsigned int i = 0; i < ENEMY_COUNT; ++i) {
        const Position& enemy = map.enemies[i];
        if (!map.IsFloor(enemy.x, enemy.y) ||
            distances[enemy.y * MAP_WIDTH + enemy.x] < 8 ||
            std::find(occupied.begin(), occupied.end(), enemy) != occupied.end())
            return false;
        occupied.push_back(enemy);
    }

    for (uint32_t y = 1; y < MAP_HEIGHT - 1; ++y)
        for (uint32_t x = 1; x < MAP_WIDTH - 1; ++x)
            if (map.IsFloor(x, y) && distances[y * MAP_WIDTH + x] < 0)
                return false;
    return map.mapHash == ComputeMapHash(map);
}

bool GenerateMap(const uint256& networkId, const uint256& anchorBlockHash,
                 uint32_t stage, Map& result)
{
    if (stage == 0)
        stage = 1;
    for (uint32_t retry = 0; retry < MAP_GENERATION_ATTEMPTS; ++retry) {
        if (GenerateAttempt(networkId, anchorBlockHash, stage, retry, result))
            return true;
    }
    BuildFallback(result, networkId, anchorBlockHash, stage);
    return ValidateMap(result);
}

}
