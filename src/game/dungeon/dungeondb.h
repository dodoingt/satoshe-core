#ifndef SATOSHE_GAME_DUNGEON_DUNGEONDB_H
#define SATOSHE_GAME_DUNGEON_DUNGEONDB_H

#include "uint256.h"

#include <boost/filesystem/path.hpp>
#include <stdint.h>
#include <string>

namespace Dungeon {

struct Progress
{
    uint256 networkId;
    uint32_t stage;
    uint32_t anchorBlockHeight;
    uint256 anchorBlockHash;
    uint256 mapHash;
    uint32_t sharedScore;

    Progress() : stage(1), anchorBlockHeight(0), sharedScore(0) {}
};

bool LoadProgress(const boost::filesystem::path& path, const uint256& networkId,
                  Progress& progress, std::string& error);
bool SaveProgress(const boost::filesystem::path& path, const Progress& progress,
                  std::string& error);

}

#endif
