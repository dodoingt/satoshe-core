#include "chainparams.h"
#include "dstencode.h"
#include "key.h"
#include "wallet/faucet.h"

#include "test/test_bitcoin.h"

#include <boost/test/unit_test.hpp>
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

BOOST_AUTO_TEST_SUITE_END()
