#include "game/dungeon/dungeondb.h"

#include "hash.h"
#include "streams.h"
#include "clientversion.h"

#include <boost/filesystem.hpp>
#include <cstring>
#include <fstream>
#include <ios>
#include <vector>

namespace Dungeon {
namespace {

static const char FILE_MAGIC[8] = {'S', 'A', 'D', 'N', 'G', 'N', '0', '1'};
static const uint32_t FORMAT_VERSION = 1;
static const size_t FILE_SIZE = 152;

}

bool LoadProgress(const boost::filesystem::path& path, const uint256& networkId,
                  Progress& progress, std::string& error)
{
    progress = Progress();
    progress.networkId = networkId;
    error.clear();
    if (!boost::filesystem::exists(path))
        return true;

    boost::system::error_code fileSizeError;
    uintmax_t size = boost::filesystem::file_size(path, fileSizeError);
    if (fileSizeError || size != FILE_SIZE) {
        error = "Dungeon save has an invalid size";
        return false;
    }

    std::vector<char> bytes(FILE_SIZE);
    std::ifstream file(path.string().c_str(), std::ios::in | std::ios::binary);
    if (!file || !file.read(&bytes[0], bytes.size())) {
        error = "Unable to read Dungeon save";
        return false;
    }

    uint256 checksum = Hash(bytes.begin(), bytes.begin() + bytes.size() - 32);
    CDataStream stream(bytes, SER_DISK, CLIENT_VERSION);
    char magic[sizeof(FILE_MAGIC)];
    uint32_t version = 0;
    Progress loaded;
    uint256 storedChecksum;
    try {
        stream.read(magic, sizeof(magic));
        stream >> version >> loaded.networkId >> loaded.stage >> loaded.anchorBlockHeight
               >> loaded.anchorBlockHash >> loaded.mapHash >> loaded.sharedScore
               >> storedChecksum;
    } catch (const std::exception&) {
        error = "Dungeon save is corrupt";
        return false;
    }

    if (std::memcmp(magic, FILE_MAGIC, sizeof(magic)) != 0 ||
        version != FORMAT_VERSION || loaded.networkId != networkId ||
        loaded.stage == 0 || loaded.stage > 1000000 ||
        storedChecksum != checksum || !stream.empty()) {
        error = "Dungeon save header or checksum is invalid";
        return false;
    }
    progress = loaded;
    return true;
}

bool SaveProgress(const boost::filesystem::path& path, const Progress& progress,
                  std::string& error)
{
    error.clear();
    CDataStream stream(SER_DISK, CLIENT_VERSION);
    stream.write(FILE_MAGIC, sizeof(FILE_MAGIC));
    stream << FORMAT_VERSION << progress.networkId << progress.stage
           << progress.anchorBlockHeight
           << progress.anchorBlockHash << progress.mapHash << progress.sharedScore;
    uint256 checksum = Hash(stream.begin(), stream.end());
    stream << checksum;

    boost::filesystem::path temporary = path;
    temporary += ".tmp";
    {
        std::ofstream file(temporary.string().c_str(), std::ios::out | std::ios::binary | std::ios::trunc);
        if (!file || !file.write(&stream[0], stream.size())) {
            error = "Unable to write Dungeon save";
            boost::filesystem::remove(temporary);
            return false;
        }
    }

    boost::system::error_code removeError;
    boost::filesystem::remove(path, removeError);
    if (removeError) {
        error = "Unable to replace Dungeon save";
        boost::filesystem::remove(temporary);
        return false;
    }
    boost::system::error_code renameError;
    boost::filesystem::rename(temporary, path, renameError);
    if (renameError) {
        error = "Unable to finalize Dungeon save";
        boost::filesystem::remove(temporary);
        return false;
    }
    return true;
}

}
