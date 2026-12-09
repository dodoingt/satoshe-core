// Copyright (c) 2026 The Satoshe developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef SATOSHE_WALLET_FAUCET_H
#define SATOSHE_WALLET_FAUCET_H

#include "amount.h"
#include "uint256.h"

#include <stdint.h>
#include <string>
#include <vector>

class CWallet;
class CRPCTable;

namespace Faucet
{
    bool IsNetworkSupported();
    bool IsGuiEnabled();
    bool IsServerEnabled();
    CAmount CalculateAccrued(CAmount ratePerHour, CAmount maximum, int64_t elapsed);
    bool IsRequestTimeValid(int64_t requestTime, int64_t now);
    bool CanPayAmount(CAmount amount, CAmount minimum, CAmount addressSpent,
                      CAmount addressLimit, CAmount dailySpent, CAmount dailyLimit);
    uint256 ClaimHash(const std::string& network, const std::string& address,
                      const std::string& nonce, int64_t requestTime);
    bool VerifyClaim(const std::string& network, const std::string& address,
                     const std::string& nonce, int64_t requestTime,
                     const std::vector<unsigned char>& signature);
    void RegisterRPCCommands(CRPCTable& table);
}

#endif
