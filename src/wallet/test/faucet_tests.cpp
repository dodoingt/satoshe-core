#include "chainparams.h"
#include "dstencode.h"
#include "key.h"
#include "wallet/faucet.h"
#include "world/explore/explore.h"

#include "test/test_bitcoin.h"

#include <boost/test/unit_test.hpp>
#include <algorithm>
#include <limits>
#include <vector>

struct FaucetTestingSetup : public BasicTestingSetup
{
    FaucetTestingSetup() : BasicTestingSetup(CBaseChainParams::REGTEST) {}
};

BOOST_FIXTURE_TEST_SUITE(faucet_tests, FaucetTestingSetup)

BOOST_AUTO_TEST_CASE(accrual_uses_integer_amounts_and_caps)
{
    BOOST_CHECK_EQUAL(Faucet::CalculateAccrued(COIN, 12 * COIN, 0), 0);
    BOOST_CHECK_EQUAL(Faucet::CalculateAccrued(COIN, 12 * COIN, -1), 0);
    BOOST_CHECK_EQUAL(Faucet::CalculateAccrued(COIN, 12 * COIN, 1800), COIN / 2);
    BOOST_CHECK_EQUAL(Faucet::CalculateAccrued(COIN, 12 * COIN, 12 * 3600), 12 * COIN);
    BOOST_CHECK_EQUAL(Faucet::CalculateAccrued(COIN, 12 * COIN, 24 * 3600), 12 * COIN);
}

BOOST_AUTO_TEST_CASE(signed_claim_binds_network_address_nonce_and_time)
{
    CKey key;
    key.MakeNewKey(true);
    CKey otherKey;
    otherKey.MakeNewKey(true);
    const std::string address = EncodeDestination(key.GetPubKey().GetID());
    const std::string otherAddress = EncodeDestination(otherKey.GetPubKey().GetID());
    const std::string nonce(64, 'a');
    const std::string network = Params().NetworkIDString();
    const int64_t requestTime = 1700000000;
    const uint256 hash = Faucet::ClaimHash(network, address, nonce, requestTime);
    std::vector<unsigned char> signature;
    BOOST_REQUIRE(key.SignCompact(hash, signature));

    BOOST_CHECK(Faucet::VerifyClaim(network, address, nonce, requestTime, signature));
    BOOST_CHECK(!Faucet::VerifyClaim(network, address, nonce, requestTime + 1, signature));
    BOOST_CHECK(!Faucet::VerifyClaim("test", address, nonce, requestTime, signature));
    BOOST_CHECK(!Faucet::VerifyClaim(network, otherAddress, nonce, requestTime, signature));
    BOOST_CHECK(!Faucet::VerifyClaim(network, address, std::string(64, 'b'), requestTime, signature));
    BOOST_CHECK(!Faucet::VerifyClaim(network, address, std::string(64, 'A'), requestTime, signature));
    signature[10] ^= 1;
    BOOST_CHECK(!Faucet::VerifyClaim(network, address, nonce, requestTime, signature));
}

BOOST_AUTO_TEST_CASE(request_time_and_daily_limits_are_bounded)
{
    BOOST_CHECK(Faucet::IsRequestTimeValid(1000, 1000));
    BOOST_CHECK(Faucet::IsRequestTimeValid(700, 1000));
    BOOST_CHECK(Faucet::IsRequestTimeValid(1300, 1000));
    BOOST_CHECK(!Faucet::IsRequestTimeValid(699, 1000));
    BOOST_CHECK(!Faucet::IsRequestTimeValid(1301, 1000));

    BOOST_CHECK(Faucet::CanPayAmount(COIN / 4, COIN / 4, 0, 12 * COIN, 0, 1000 * COIN));
    BOOST_CHECK(!Faucet::CanPayAmount(COIN / 4 - 1, COIN / 4, 0, 12 * COIN, 0, 1000 * COIN));
    BOOST_CHECK(!Faucet::CanPayAmount(COIN, COIN / 4, 12 * COIN, 12 * COIN, 0, 1000 * COIN));
    BOOST_CHECK(!Faucet::CanPayAmount(COIN, COIN / 4, 0, 12 * COIN, 1000 * COIN, 1000 * COIN));
}

BOOST_AUTO_TEST_CASE(treasure_join_requires_both_wallet_and_session_signatures)
{
    CKey walletKey;
    walletKey.MakeNewKey(true);
    CKey sessionKey;
    sessionKey.MakeNewKey(true);
    const std::string id = "test-treasure";
    const std::string network = Params().NetworkIDString();
    const std::string sessionId = Explore::SessionId(sessionKey.GetPubKey()).GetHex();
    const std::string address = EncodeDestination(walletKey.GetPubKey().GetID());
    const std::string nonce(64, 'b');
    const int64_t requestTime = 1700000000;
    const uint256 hash = Faucet::TreasureJoinHash(id, network, sessionId,
                                                  address, nonce, requestTime);
    std::vector<unsigned char> walletSignature, sessionSignature;
    BOOST_REQUIRE(walletKey.SignCompact(hash, walletSignature));
    BOOST_REQUIRE(sessionKey.SignCompact(hash, sessionSignature));

    BOOST_CHECK(Faucet::VerifyTreasureJoin(id, network, sessionId, address, nonce,
        requestTime, walletSignature, sessionKey.GetPubKey(), sessionSignature));
    BOOST_CHECK(!Faucet::VerifyTreasureJoin(id, network, sessionId, address, nonce,
        requestTime, walletSignature, walletKey.GetPubKey(), sessionSignature));
    walletSignature[0] ^= 1;
    BOOST_CHECK(!Faucet::VerifyTreasureJoin(id, network, sessionId, address, nonce,
        requestTime, walletSignature, sessionKey.GetPubKey(), sessionSignature));
}

BOOST_AUTO_TEST_CASE(treasure_distance_sensor_and_radius_boundaries)
{
    BOOST_CHECK_EQUAL(Faucet::ManhattanDistance(-2000000, 2000000, 2000000, -2000000),
                      8000000);
    BOOST_CHECK(Faucet::GetSensorBand(1001) == Faucet::SENSOR_NO_SIGNAL);
    BOOST_CHECK(Faucet::GetSensorBand(1000) == Faucet::SENSOR_VERY_WEAK);
    BOOST_CHECK(Faucet::GetSensorBand(501) == Faucet::SENSOR_VERY_WEAK);
    BOOST_CHECK(Faucet::GetSensorBand(500) == Faucet::SENSOR_WEAK);
    BOOST_CHECK(Faucet::GetSensorBand(200) == Faucet::SENSOR_MEDIUM);
    BOOST_CHECK(Faucet::GetSensorBand(100) == Faucet::SENSOR_STRONG);
    BOOST_CHECK(Faucet::GetSensorBand(50) == Faucet::SENSOR_VERY_STRONG);
    BOOST_CHECK(Faucet::GetSensorBand(10) == Faucet::SENSOR_MAXIMUM);
    BOOST_CHECK(Faucet::GetSensorBand(-1) == Faucet::SENSOR_NO_SIGNAL);

    BOOST_CHECK_EQUAL(Faucet::TreasureRadius(100, 100), 100U);
    BOOST_CHECK_EQUAL(Faucet::TreasureRadius(100, 459), 100U);
    BOOST_CHECK_EQUAL(Faucet::TreasureRadius(100, 460), 1000U);
    BOOST_CHECK_EQUAL(Faucet::TreasureRadius(100, 1540), 10000U);
    BOOST_CHECK_EQUAL(Faucet::TreasureRadius(100, 4420),
                      std::numeric_limits<uint32_t>::max());
    BOOST_CHECK_EQUAL(Faucet::TreasureRadius(200, 100), 100U);
}

BOOST_AUTO_TEST_CASE(treasure_round_deadline_and_winner_tiebreak_are_deterministic)
{
    BOOST_CHECK(!Faucet::IsTreasureRoundClosed(1000, 1059));
    BOOST_CHECK(Faucet::IsTreasureRoundClosed(1000, 1060));
    BOOST_CHECK(!Faucet::IsTreasureRoundClosed(1000, 999));
    BOOST_CHECK(!Faucet::IsTreasureRoundClosed(0, 1000));

    Faucet::TreasureCandidate farther;
    farther.sessionId = "player-c";
    farther.requestHash = "00";
    farther.distance = 8;
    farther.firstReached = 100;
    Faucet::TreasureCandidate later;
    later.sessionId = "player-b";
    later.requestHash = "00";
    later.distance = 5;
    later.firstReached = 102;
    Faucet::TreasureCandidate earlier;
    earlier.sessionId = "player-a";
    earlier.requestHash = "ff";
    earlier.distance = 5;
    earlier.firstReached = 101;
    Faucet::TreasureCandidate requestHashTieBreak;
    requestHashTieBreak.sessionId = "player-d";
    requestHashTieBreak.requestHash = "01";
    requestHashTieBreak.distance = 5;
    requestHashTieBreak.firstReached = 101;

    std::vector<Faucet::TreasureCandidate> candidates;
    candidates.push_back(farther);
    candidates.push_back(later);
    candidates.push_back(earlier);
    candidates.push_back(requestHashTieBreak);
    BOOST_CHECK_EQUAL(Faucet::SelectTreasureWinner(candidates), "player-d");
    std::reverse(candidates.begin(), candidates.end());
    BOOST_CHECK_EQUAL(Faucet::SelectTreasureWinner(candidates), "player-d");
}

BOOST_AUTO_TEST_SUITE_END()
