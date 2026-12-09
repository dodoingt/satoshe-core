#include "game/dungeon/dungeondb.h"

#include "random.h"
#include "test/test_bitcoin.h"

#include <boost/filesystem.hpp>
#include <boost/test/unit_test.hpp>

#include <fstream>

BOOST_FIXTURE_TEST_SUITE(dungeondb_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(progress_roundtrip_and_corruption)
{
    boost::filesystem::path path = boost::filesystem::temp_directory_path() /
        boost::filesystem::unique_path("satoshe-dungeon-%%%%-%%%%.dat");
    Dungeon::Progress progress;
    progress.networkId = GetRandHash();
    progress.stage = 12;
    progress.anchorBlockHeight = 99;
    progress.anchorBlockHash = GetRandHash();
    progress.mapHash = GetRandHash();
    progress.sharedScore = 7;
    std::string error;
    BOOST_REQUIRE(Dungeon::SaveProgress(path, progress, error));

    Dungeon::Progress loaded;
    BOOST_REQUIRE(Dungeon::LoadProgress(path, progress.networkId, loaded, error));
    BOOST_CHECK(loaded.stage == progress.stage);
    BOOST_CHECK(loaded.anchorBlockHeight == progress.anchorBlockHeight);
    BOOST_CHECK(loaded.anchorBlockHash == progress.anchorBlockHash);
    BOOST_CHECK(loaded.mapHash == progress.mapHash);
    BOOST_CHECK(loaded.sharedScore == progress.sharedScore);

    std::fstream file(path.string().c_str(), std::ios::in | std::ios::out | std::ios::binary);
    BOOST_REQUIRE(file.good());
    file.seekg(64);
    char byte = 0;
    file.read(&byte, 1);
    file.seekp(64);
    byte ^= 1;
    file.write(&byte, 1);
    file.close();
    BOOST_CHECK(!Dungeon::LoadProgress(path, progress.networkId, loaded, error));
    BOOST_CHECK(!error.empty());
    boost::filesystem::remove(path);
}

BOOST_AUTO_TEST_SUITE_END()
