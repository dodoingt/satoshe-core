// Copyright (c) 2026 The Satoshe developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef SATOSHE_WALLET_FAUCET_H
#define SATOSHE_WALLET_FAUCET_H

#include "amount.h"
#include "key.h"
#include "uint256.h"

#include <stdint.h>
#include <string>
#include <vector>

class CWallet;
class CRPCTable;
class CScheduler;
namespace Explore { struct Presence; }

namespace Faucet
{
    enum SensorBand
    {
        SENSOR_NO_SIGNAL = 0,
        SENSOR_VERY_WEAK,
        SENSOR_WEAK,
        SENSOR_MEDIUM,
        SENSOR_STRONG,
        SENSOR_VERY_STRONG,
        SENSOR_MAXIMUM
    };

    struct TreasureCandidate
    {
        std::string sessionId;
        std::string requestHash;
        int64_t distance;
        int64_t firstReached;
    };

    bool IsNetworkSupported();
    bool IsGuiEnabled();
    bool IsServerEnabled();
    void StartMaintenance(CScheduler& scheduler);
    CAmount CalculateAccrued(CAmount ratePerHour, CAmount maximum, int64_t elapsed);
    bool IsRequestTimeValid(int64_t requestTime, int64_t now);
    bool CanPayAmount(CAmount amount, CAmount minimum, CAmount addressSpent,
                      CAmount addressLimit, CAmount dailySpent, CAmount dailyLimit);
    uint256 ClaimHash(const std::string& network, const std::string& address,
                      const std::string& nonce, int64_t requestTime);
    bool VerifyClaim(const std::string& network, const std::string& address,
                     const std::string& nonce, int64_t requestTime,
                     const std::vector<unsigned char>& signature);
    uint256 TreasureJoinHash(const std::string& treasureId, const std::string& network,
                             const std::string& sessionId, const std::string& address,
                             const std::string& nonce, int64_t requestTime);
    uint256 TreasureSensorHash(const std::string& treasureId, const std::string& sessionId,
                               const std::string& nonce, int64_t requestTime);
    bool VerifyTreasureJoin(const std::string& treasureId, const std::string& network,
                            const std::string& sessionId, const std::string& address,
                            const std::string& nonce, int64_t requestTime,
                            const std::vector<unsigned char>& walletSignature,
                            const CPubKey& sessionKey,
                            const std::vector<unsigned char>& sessionSignature);
    int64_t ManhattanDistance(int32_t x1, int32_t y1, int32_t x2, int32_t y2);
    SensorBand GetSensorBand(int64_t distance);
    uint32_t TreasureRadius(uint32_t anchorHeight, uint32_t currentHeight);
    bool IsTreasureRoundClosed(int64_t roundStartedAt, int64_t now);
    std::string SelectTreasureWinner(const std::vector<TreasureCandidate>& candidates);
    void ObservePresence(const Explore::Presence& presence, int64_t now);
    void RegisterRPCCommands(CRPCTable& table);
}

#endif
