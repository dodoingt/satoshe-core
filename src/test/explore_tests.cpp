#include "chainparams.h"
#include "key.h"
#include "random.h"
#include "test/test_bitcoin.h"
#include "world/explore/explore.h"

#include <boost/test/unit_test.hpp>
#include <stdexcept>

struct ExploreTestingSetup : public TestingSetup
{
    ExploreTestingSetup() : TestingSetup(CBaseChainParams::REGTEST) {}
};

BOOST_FIXTURE_TEST_SUITE(explore_tests, ExploreTestingSetup)

static Explore::Presence MakePresence(CKey& key, const uint256& networkId,
                                      int32_t x, int32_t y, uint64_t sequence,
                                      int64_t now, const std::string& displayName)
{
    Explore::Presence presence;
    presence.networkId = networkId;
    presence.sessionPublicKey = key.GetPubKey();
    presence.displayName = displayName;
    presence.x = x;
    presence.y = y;
    presence.appearanceColor = Explore::AppearanceColor(
        Explore::SessionId(presence.sessionPublicKey));
    presence.sequence = sequence;
    presence.anchorBlockHash = GetRandHash();
    presence.timestampBucket = now / 10;
    if (!key.SignCompact(Explore::PresenceSigningHash(presence), presence.signature))
        throw std::runtime_error("Unable to sign Explore test presence");
    presence.messageHash = Explore::PresenceMessageHash(presence);
    return presence;
}

BOOST_AUTO_TEST_CASE(terrain_and_negative_chunk_coordinates_are_deterministic)
{
    uint256 networkA;
    networkA.SetHex(std::string(64, '0'));
    uint256 networkB;
    networkB.SetHex(std::string(64, '1'));
    BOOST_CHECK_EQUAL(Explore::ChunkCoordinate(-1), -1);
    BOOST_CHECK_EQUAL(Explore::ChunkCoordinate(-32), -1);
    BOOST_CHECK_EQUAL(Explore::ChunkCoordinate(-33), -2);
    BOOST_CHECK_EQUAL(Explore::ChunkCoordinate(32), 1);
    BOOST_CHECK(Explore::IsValidPosition(Explore::WORLD_MIN, Explore::WORLD_MAX));
    BOOST_CHECK(!Explore::IsValidPosition(Explore::WORLD_MIN - 1, 0));
    BOOST_CHECK(!Explore::IsValidPosition(0, Explore::WORLD_MAX + 1));

    bool different = false;
    for (int32_t y = 17; y < 49; ++y) {
        for (int32_t x = 17; x < 49; ++x) {
            const Explore::TerrainType a = Explore::TerrainAt(networkA, x, y);
            BOOST_CHECK(a == Explore::TerrainAt(networkA, x, y));
            if (a != Explore::TerrainAt(networkB, x, y))
                different = true;
        }
    }
    BOOST_CHECK(different);
    for (int32_t y = -16; y <= 16; ++y) {
        for (int32_t x = -16; x <= 16; ++x)
            BOOST_CHECK(Explore::IsWalkable(Explore::TerrainAt(networkA, x, y)));
    }

    bool foundBlockedStep = false;
    for (int32_t y = 17; y < 49 && !foundBlockedStep; ++y) {
        for (int32_t x = 17; x < 49 && !foundBlockedStep; ++x) {
            if (Explore::IsWalkable(Explore::TerrainAt(networkA, x, y)) &&
                !Explore::IsWalkable(Explore::TerrainAt(networkA, x + 1, y))) {
                BOOST_CHECK(!Explore::CanMove(networkA, x, y, 1, 0));
                foundBlockedStep = true;
            }
        }
    }
    BOOST_CHECK(foundBlockedStep);
    BOOST_CHECK(Explore::CanMove(networkA, 0, 0, 1, 0));
    BOOST_CHECK(!Explore::CanMove(networkA, Explore::WORLD_MAX, 0, 1, 0));
    BOOST_CHECK(!Explore::CanMove(networkA, 0, 0, 1, 1));
}

BOOST_AUTO_TEST_CASE(display_names_validate_utf8_length_and_markup)
{
    const std::string japaneseName = "\xe3\x81\x9f\xe3\x82\x8d\xe3\x81\x86";
    BOOST_CHECK(Explore::ValidateDisplayName(japaneseName));
    BOOST_CHECK(Explore::ValidateDisplayName(std::string(16, 'a')));
    const std::string sixteenJapaneseCharacters =
        "\xe3\x81\x82\xe3\x81\x82\xe3\x81\x82\xe3\x81\x82"
        "\xe3\x81\x82\xe3\x81\x82\xe3\x81\x82\xe3\x81\x82"
        "\xe3\x81\x82\xe3\x81\x82\xe3\x81\x82\xe3\x81\x82"
        "\xe3\x81\x82\xe3\x81\x82\xe3\x81\x82\xe3\x81\x82";
    BOOST_CHECK_EQUAL(sixteenJapaneseCharacters.size(), 48U);
    BOOST_CHECK(Explore::ValidateDisplayName(sixteenJapaneseCharacters));
    BOOST_CHECK(!Explore::ValidateDisplayName(sixteenJapaneseCharacters + "\xe3\x81\x82"));
    BOOST_CHECK(!Explore::ValidateDisplayName(std::string("\xc0\xaf", 2)));
    BOOST_CHECK(!Explore::ValidateDisplayName(" \xe3\x80\x80"));
    BOOST_CHECK(!Explore::ValidateDisplayName("line\nbreak"));
    BOOST_CHECK(!Explore::ValidateDisplayName("<b>name</b>"));
    BOOST_CHECK(!Explore::ValidateDisplayName("https://example.test"));
    BOOST_CHECK(!Explore::ValidateDisplayName("name & other"));
}

BOOST_AUTO_TEST_CASE(presence_signature_sequence_rate_and_expiry)
{
    const uint256 networkId = GetRandHash();
    const int64_t now = 100000;
    Explore::Manager manager;
    std::string error;
    BOOST_REQUIRE(manager.Initialize(networkId, error));

    for (unsigned int i = 0; i < Explore::MAX_UPDATES_PER_SECOND; ++i) {
        Explore::Presence localPresence;
        BOOST_CHECK(manager.CreateLocalPresence(GetRandHash(), now, localPresence));
    }
    Explore::Presence excessLocalPresence;
    BOOST_CHECK(!manager.CreateLocalPresence(GetRandHash(), now, excessLocalPresence));

    CKey key;
    key.MakeNewKey(true);
    Explore::Presence first = MakePresence(key, networkId, 0, 0, 1, now,
        "\xe3\x81\x9f\xe3\x82\x8d\xe3\x81\x86");
    BOOST_CHECK(Explore::ValidatePresence(first, networkId, now));
    BOOST_CHECK(manager.ApplyRemotePresence(first, now));
    BOOST_CHECK(!manager.ApplyRemotePresence(first, now));

    Explore::Presence jump = MakePresence(key, networkId, 2, 0, 2, now,
        "\xe3\x81\x9f\xe3\x82\x8d\xe3\x81\x86");
    BOOST_CHECK(!manager.ApplyRemotePresence(jump, now));
    Explore::Presence moved = MakePresence(key, networkId, 1, 0, 2, now,
        "\xe3\x81\x9f\xe3\x82\x8d\xe3\x81\x86");
    BOOST_CHECK(manager.ApplyRemotePresence(moved, now));
    BOOST_CHECK(!manager.ApplyRemotePresence(first, now));

    Explore::Presence invalidSignature = moved;
    invalidSignature.signature[0] ^= 1;
    invalidSignature.messageHash = Explore::PresenceMessageHash(invalidSignature);
    BOOST_CHECK(!Explore::ValidatePresence(invalidSignature, networkId, now));

    Explore::Settings settings = manager.GetSettings();
    settings.blocked.insert(Explore::SessionId(key.GetPubKey()));
    BOOST_REQUIRE(manager.SetSettings(settings, error));
    BOOST_CHECK(manager.Nearby(now).empty());

    settings.blocked.clear();
    BOOST_REQUIRE(manager.SetSettings(settings, error));
    BOOST_REQUIRE_EQUAL(manager.Nearby(now + 15).size(), 1U);
    BOOST_CHECK(!manager.Nearby(now + 15)[0].online);
    BOOST_CHECK(manager.Nearby(now + 30).empty());

    CKey rateKey;
    rateKey.MakeNewKey(true);
    for (uint64_t sequence = 1; sequence <= Explore::MAX_UPDATES_PER_SECOND + 1; ++sequence) {
        Explore::Presence update = MakePresence(rateKey, networkId, 0, 0, sequence, now,
            "Explorer-test");
        const bool accepted = manager.ApplyRemotePresence(update, now);
        BOOST_CHECK_EQUAL(accepted, sequence <= Explore::MAX_UPDATES_PER_SECOND);
    }
}

BOOST_AUTO_TEST_CASE(hidden_name_is_omitted_from_signed_presence)
{
    Explore::Manager manager;
    std::string error;
    BOOST_REQUIRE(manager.Initialize(Params().GenesisBlock().GetHash(), error));
    Explore::Settings settings = manager.GetSettings();
    settings.publishName = false;
    BOOST_REQUIRE(manager.SetSettings(settings, error));

    Explore::Presence presence;
    BOOST_REQUIRE(manager.CreateLocalPresence(GetRandHash(), 100000, presence));
    BOOST_CHECK(presence.displayName.empty());
}

BOOST_AUTO_TEST_SUITE_END()
