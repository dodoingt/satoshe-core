// Copyright (c) 2026 The Satoshe developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "faucet.h"

#include "chainparams.h"
#include "dbwrapper.h"
#include "dstencode.h"
#include "key.h"
#include "main.h"
#include "net.h"
#include "random.h"
#include "rpc/protocol.h"
#include "rpc/server.h"
#include "script/standard.h"
#include "sync.h"
#include "util.h"
#include "utilmoneystr.h"
#include "utilstrencodings.h"
#include "wallet.h"

#include <boost/foreach.hpp>
#include <boost/scoped_ptr.hpp>

#include <algorithm>
#include <map>
#include <string>

extern bool fWalletUnlockStakingOnly;
extern CWallet* pwalletMain;

namespace Faucet
{
namespace
{
static const int FAUCET_DB_VERSION = 1;
static const int64_t REQUEST_TIME_TOLERANCE = 300;
static const int64_t ADDRESS_CLAIM_INTERVAL = 60;
static const int64_t IP_RATE_WINDOW = 60;
static const unsigned int IP_RATE_LIMIT = 10;
static const size_t MAX_CLAIM_BYTES = 4096;

struct StoredClaim
{
    std::string requestHash;
    std::string nonce;
    std::string address;
    int64_t requestTime;
    int64_t claimTime;
    CAmount amount;
    std::string txid;
    int status;

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action, int nType, int nVersion)
    {
        READWRITE(requestHash);
        READWRITE(nonce);
        READWRITE(address);
        READWRITE(requestTime);
        READWRITE(claimTime);
        READWRITE(amount);
        READWRITE(txid);
        READWRITE(status);
    }
};

struct Settings
{
    CAmount ratePerHour;
    CAmount maximum;
    CAmount minimum;
    CAmount addressDailyLimit;
    CAmount dailyLimit;
    CAmount minimumBalance;
};

struct RateWindow
{
    int64_t started;
    unsigned int count;
};

bool ReadAmountArg(const char* name, const char* defaultValue, CAmount& value)
{
    return ParseMoney(GetArg(name, defaultValue), value) && value > 0;
}

bool IsCanonicalNonce(const std::string& nonce)
{
    if (nonce.size() != 64)
        return false;
    for (std::string::const_iterator it = nonce.begin(); it != nonce.end(); ++it) {
        if (!((*it >= '0' && *it <= '9') || (*it >= 'a' && *it <= 'f')))
            return false;
    }
    return true;
}

bool GetSettings(Settings& settings, std::string& error)
{
    if (!ReadAmountArg("-faucetrate", "1.00000000", settings.ratePerHour) ||
        !ReadAmountArg("-faucetmax", "12.00000000", settings.maximum) ||
        !ReadAmountArg("-faucetmin", "0.25000000", settings.minimum) ||
        !ReadAmountArg("-faucetaddressdaily", "12.00000000", settings.addressDailyLimit) ||
        !ReadAmountArg("-faucetdailylimit", "1000.00000000", settings.dailyLimit) ||
        !ReadAmountArg("-faucetminbalance", "100.00000000", settings.minimumBalance))
    {
        error = "Faucet amount options must be positive SATO amounts with at most eight decimals.";
        return false;
    }
    if (settings.minimum > settings.maximum ||
        settings.addressDailyLimit < settings.minimum ||
        settings.dailyLimit < settings.minimum ||
        settings.maximum > MAX_MONEY / 3600 ||
        settings.ratePerHour > MAX_MONEY / 3600)
    {
        error = "Faucet amount options are outside the supported range.";
        return false;
    }
    return true;
}

std::string DayKey(int64_t timestamp)
{
    return strprintf("%lld", (long long)(timestamp / 86400));
}

class FaucetDatabase
{
public:
    FaucetDatabase() : startedAt(0) {}

    bool Open(std::string& error)
    {
        if (database)
            return true;
        try {
            database.reset(new CDBWrapper(GetDataDir(true) / "faucetdb", 1 << 20, false, false, false));
            int version = 0;
            if (database->Read(std::string("meta:version"), version)) {
                if (version != FAUCET_DB_VERSION) {
                    error = "Unsupported Faucet database version.";
                    database.reset();
                    return false;
                }
                if (!database->Read(std::string("meta:started"), startedAt)) {
                    error = "Faucet database is incomplete; refusing to reset it.";
                    database.reset();
                    return false;
                }
                if (startedAt <= 0 || startedAt > GetTime()) {
                    error = "Faucet database contains an invalid start time.";
                    database.reset();
                    return false;
                }
            } else {
                if (database->Exists(std::string("meta:version"))) {
                    error = "Faucet database metadata is corrupted.";
                    database.reset();
                    return false;
                }
                startedAt = GetTime();
                CDBBatch batch(*database);
                batch.Write(std::string("meta:version"), FAUCET_DB_VERSION);
                batch.Write(std::string("meta:started"), startedAt);
                if (!database->WriteBatch(batch, true)) {
                    error = "Unable to initialize Faucet database.";
                    database.reset();
                    return false;
                }
            }
        } catch (const std::exception& e) {
            error = strprintf("Unable to open Faucet database: %s", e.what());
            database.reset();
            return false;
        }
        return true;
    }

    CDBWrapper& DB() { return *database; }
    int64_t StartedAt() const { return startedAt; }

    template <typename Value>
    bool Read(const std::string& key, Value& value, std::string& error)
    {
        if (database->Read(key, value))
            return true;
        if (database->Exists(key)) {
            error = "Faucet database record is corrupted; refusing the request.";
            return false;
        }
        return false;
    }

private:
    boost::scoped_ptr<CDBWrapper> database;
    int64_t startedAt;
};

class FaucetManager
{
public:
    FaucetManager() {}

    bool GetInfo(CWallet* wallet, const std::string& address, CAmount& balance, CAmount& available,
                 int64_t& lastClaim, int64_t& nextIn, std::string& error)
    {
        LOCK(cs);
        if (!db.Open(error))
            return false;
        if (!wallet) {
            error = "Faucet wallet is not available.";
            return false;
        }
        LOCK2(cs_main, wallet->cs_wallet);
        balance = wallet->GetBalance();
        Settings settings;
        if (!GetSettings(settings, error))
            return false;
        lastClaim = db.StartedAt();
        if (!db.Read(AddressLastKey(address), lastClaim, error) && !error.empty())
            return false;
        const bool hasClaim = db.DB().Exists(AddressLastKey(address));
        if (!hasClaim)
            lastClaim = db.StartedAt();
        else if (lastClaim < 0 || lastClaim > GetTime()) {
            error = "Faucet database contains an invalid claim time.";
            return false;
        }
        const int64_t now = GetTime();
        available = CalculateAccrued(settings.ratePerHour, settings.maximum, now - lastClaim);
        const std::string day = DayKey(now);
        CAmount addressTotal = 0;
        CAmount dailyTotal = 0;
        if (!db.Read(AddressDailyKey(address, day), addressTotal, error) && !error.empty())
            return false;
        if (!db.Read(DailyKey(day), dailyTotal, error) && !error.empty())
            return false;
        if (!MoneyRange(addressTotal) || !MoneyRange(dailyTotal)) {
            error = "Faucet database contains an invalid daily total.";
            return false;
        }
        available = std::min(available, std::max<CAmount>(0, settings.addressDailyLimit - addressTotal));
        available = std::min(available, std::max<CAmount>(0, settings.dailyLimit - dailyTotal));
        nextIn = 0;
        if (available < settings.minimum && settings.ratePerHour > 0) {
            const CAmount remaining = settings.minimum - available;
            const int64_t seconds = (remaining * 3600 + settings.ratePerHour - 1) / settings.ratePerHour;
            nextIn = seconds;
        }
        if (balance < settings.minimumBalance)
            available = 0;
        if (!hasClaim)
            lastClaim = 0;
        return true;
    }

    bool Claim(CWallet* wallet, const std::string& network, const std::string& address,
               const std::string& nonce, int64_t requestTime,
               const std::vector<unsigned char>& signature, const std::string& peer,
               StoredClaim& result, std::string& error)
    {
        LOCK(cs);
        const int64_t now = GetTime();
        const std::string requestHash = ClaimHash(network, address, nonce, requestTime).GetHex();
        if (!db.Open(error))
            return false;

        if (!IsRequestTimeValid(requestTime, now)) {
            error = "Request time is outside the permitted window.";
            return false;
        }
        if (!AllowPeer(peer, now)) {
            error = "Faucet request rate limit exceeded for this peer.";
            return false;
        }
        if (!VerifyClaim(network, address, nonce, requestTime, signature)) {
            error = "Claim signature is invalid or does not match the receiving address.";
            return false;
        }
        StoredClaim existing;
        if (db.Read(RequestKey(requestHash), existing, error)) {
            if (existing.requestHash != requestHash || existing.nonce != nonce ||
                existing.address != address || existing.amount <= 0 ||
                (existing.status != 0 && existing.status != 1) ||
                existing.txid.size() != 64 || !IsHex(existing.txid)) {
                error = "Faucet database contains an invalid claim record.";
                return false;
            }
            result = existing;
            return true;
        }
        if (!error.empty())
            return false;
        std::string originalHash;
        if (db.Read(NonceKey(nonce), originalHash, error)) {
            error = "Nonce has already been used.";
            return false;
        }
        if (!error.empty())
            return false;
        if (db.DB().Exists(NonceKey(nonce))) {
            error = "Nonce has already been used.";
            return false;
        }
        Settings settings;
        if (!GetSettings(settings, error))
            return false;
        int64_t lastClaim = db.StartedAt();
        if (!db.Read(AddressLastKey(address), lastClaim, error) && !error.empty())
            return false;
        if (!db.DB().Exists(AddressLastKey(address)))
            lastClaim = db.StartedAt();
        else if (lastClaim < 0 || lastClaim > now) {
            error = "Faucet database contains an invalid claim time.";
            return false;
        }
        if (now - lastClaim < ADDRESS_CLAIM_INTERVAL) {
            error = "This address may claim only once per minute.";
            return false;
        }

        const CAmount amount = CalculateAccrued(settings.ratePerHour, settings.maximum, now - lastClaim);
        if (amount < settings.minimum) {
            error = "Accrued amount is below the minimum claim amount.";
            return false;
        }
        const std::string day = DayKey(now);
        CAmount addressTotal = 0;
        CAmount dailyTotal = 0;
        if (!db.Read(AddressDailyKey(address, day), addressTotal, error) && !error.empty())
            return false;
        if (!db.Read(DailyKey(day), dailyTotal, error) && !error.empty())
            return false;
        if (!CanPayAmount(amount, settings.minimum, addressTotal,
                          settings.addressDailyLimit, dailyTotal, settings.dailyLimit)) {
            error = "Faucet daily payout limit has been reached.";
            return false;
        }
        if (!wallet) {
            error = "Faucet wallet is not available.";
            return false;
        }
        LOCK2(cs_main, wallet->cs_wallet);
        if (!wallet || wallet->IsLocked() || fWalletUnlockStakingOnly) {
            error = "Faucet wallet is locked; no payment was made.";
            return false;
        }
        if (wallet->GetBalance() < settings.minimumBalance) {
            error = "Faucet is paused because its balance is below the configured minimum.";
            return false;
        }

        const CTxDestination destination = DecodeDestination(address);
        if (!IsValidDestination(destination)) {
            error = "Invalid receiving address.";
            return false;
        }
        const CScript script = GetScriptForDestination(destination);
        CWalletTx transaction(wallet);
        transaction.mapValue["comment"] = "Faucet claim";
        transaction.mapValue["faucet_request"] = requestHash;
        CReserveKey reserveKey(wallet);
        CAmount feeRequired = 0;
        int changePosition = -1;
        std::string createError;
        std::vector<CRecipient> recipients;
        recipients.push_back(CRecipient{script, amount, false});
        if (!wallet->CreateTransaction(recipients, transaction, reserveKey, feeRequired,
                                       changePosition, createError)) {
            error = createError.empty() ? "Unable to create Faucet payment." : createError;
            return false;
        }
        const CAmount balance = wallet->GetBalance();
        if (balance - amount - feeRequired < settings.minimumBalance) {
            error = "Payment would reduce the Faucet balance below its configured minimum.";
            return false;
        }

        result.requestHash = requestHash;
        result.nonce = nonce;
        result.address = address;
        result.requestTime = requestTime;
        result.claimTime = now;
        result.amount = amount;
        result.txid = transaction.GetHash().GetHex();
        result.status = 0;

        CDBBatch reservation(db.DB());
        reservation.Write(RequestKey(requestHash), result);
        reservation.Write(NonceKey(nonce), requestHash);
        reservation.Write(AddressLastKey(address), now);
        reservation.Write(AddressDailyKey(address, day), addressTotal + amount);
        reservation.Write(DailyKey(day), dailyTotal + amount);
        if (!db.DB().WriteBatch(reservation, true)) {
            error = "Unable to reserve Faucet claim in its database.";
            return false;
        }

        if (!wallet->CommitTransaction(transaction, reserveKey)) {
            error = "Faucet payment commit failed; claim is reserved to prevent duplicate payment.";
            return false;
        }
        result.status = 1;
        if (!db.DB().Write(RequestKey(requestHash), result, true)) {
            error = "Payment was committed, but the Faucet database could not mark it complete. Retry the same claim to retrieve its transaction id.";
            return false;
        }
        return true;
    }

private:
    std::string RequestKey(const std::string& hash) const { return "request:" + hash; }
    std::string NonceKey(const std::string& nonce) const { return "nonce:" + nonce; }
    std::string AddressLastKey(const std::string& address) const { return "last:" + address; }
    std::string AddressDailyKey(const std::string& address, const std::string& day) const
    {
        return "address-day:" + day + ":" + address;
    }
    std::string DailyKey(const std::string& day) const { return "day:" + day; }

    bool AllowPeer(const std::string& peer, int64_t now)
    {
        for (std::map<std::string, RateWindow>::iterator it = peerRates.begin();
             it != peerRates.end();) {
            if (now - it->second.started >= IP_RATE_WINDOW)
                peerRates.erase(it++);
            else
                ++it;
        }
        std::map<std::string, RateWindow>::iterator it = peerRates.find(peer);
        if (it == peerRates.end() || now - it->second.started >= IP_RATE_WINDOW) {
            if (peerRates.size() >= 4096)
                return false;
            peerRates[peer] = RateWindow{now, 1};
            return true;
        }
        if (it->second.count >= IP_RATE_LIMIT)
            return false;
        ++it->second.count;
        return true;
    }

    CCriticalSection cs;
    FaucetDatabase db;
    std::map<std::string, RateWindow> peerRates;
};

FaucetManager& Manager()
{
    static FaucetManager manager;
    return manager;
}
}

bool IsNetworkSupported()
{
    const std::string network = Params().NetworkIDString();
    return network == "regtest" || network == "test";
}

bool IsGuiEnabled()
{
    return GetBoolArg("-faucet", false) && IsNetworkSupported();
}

bool IsServerEnabled()
{
    return GetBoolArg("-faucetserver", false) && IsNetworkSupported();
}

CAmount CalculateAccrued(CAmount ratePerHour, CAmount maximum, int64_t elapsed)
{
    if (ratePerHour <= 0 || maximum <= 0 || elapsed <= 0)
        return 0;
    if (maximum > MAX_MONEY / 3600 || ratePerHour > MAX_MONEY / 3600)
        return maximum;
    const CAmount capProduct = maximum * 3600;
    const int64_t capTime = capProduct / ratePerHour + (capProduct % ratePerHour != 0);
    if (elapsed >= capTime)
        return maximum;
    return std::min(maximum, (ratePerHour * elapsed) / 3600);
}

bool IsRequestTimeValid(int64_t requestTime, int64_t now)
{
    return requestTime >= now - REQUEST_TIME_TOLERANCE &&
           requestTime <= now + REQUEST_TIME_TOLERANCE;
}

bool CanPayAmount(CAmount amount, CAmount minimum, CAmount addressSpent,
                  CAmount addressLimit, CAmount dailySpent, CAmount dailyLimit)
{
    return MoneyRange(amount) && amount >= minimum &&
           MoneyRange(addressSpent) && MoneyRange(addressLimit) &&
           MoneyRange(dailySpent) && MoneyRange(dailyLimit) &&
           addressSpent <= addressLimit && dailySpent <= dailyLimit &&
           amount <= addressLimit - addressSpent &&
           amount <= dailyLimit - dailySpent;
}

uint256 ClaimHash(const std::string& network, const std::string& address,
                  const std::string& nonce, int64_t requestTime)
{
    CHashWriter writer(SER_GETHASH, PROTOCOL_VERSION);
    writer << std::string("Satoshe Faucet Claim v1");
    writer << network;
    writer << address;
    writer << nonce;
    writer << requestTime;
    return writer.GetHash();
}

bool VerifyClaim(const std::string& network, const std::string& address,
                 const std::string& nonce, int64_t requestTime,
                 const std::vector<unsigned char>& signature)
{
    if (!IsNetworkSupported() || network != Params().NetworkIDString() ||
        !IsCanonicalNonce(nonce) || signature.size() != 65)
        return false;
    const CTxDestination destination = DecodeDestination(address);
    const CKeyID* keyId = boost::get<CKeyID>(&destination);
    if (!keyId || !IsValidDestination(destination))
        return false;
    CPubKey publicKey;
    if (!publicKey.RecoverCompact(ClaimHash(network, address, nonce, requestTime), signature))
        return false;
    return publicKey.GetID() == *keyId;
}

static UniValue FaucetInfoRPC(const UniValue& params, bool fHelp)
{
    if (fHelp || params.size() != 1 || !params[0].isStr())
        throw std::runtime_error("faucetinfo \"address\"\nReturns the available Faucet amount and status.");
    if (!IsServerEnabled())
        throw JSONRPCError(RPC_METHOD_NOT_FOUND, "Faucet server is disabled on this network or by configuration.");
    if (!pwalletMain)
        throw JSONRPCError(RPC_WALLET_ERROR, "Faucet wallet is not available.");
    const std::string address = params[0].get_str();
    if (address.size() > 128 || !IsValidDestination(DecodeDestination(address)))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid receiving address.");

    CAmount balance = 0;
    CAmount available = 0;
    int64_t lastClaim = 0;
    int64_t nextIn = 0;
    std::string error;
    if (!Manager().GetInfo(pwalletMain, address, balance, available, lastClaim, nextIn, error))
        throw JSONRPCError(RPC_DATABASE_ERROR, error);
    UniValue result(UniValue::VOBJ);
    result.push_back(Pair("available", FormatMoney(available)));
    result.push_back(Pair("balance", FormatMoney(balance)));
    result.push_back(Pair("last_claim", lastClaim));
    result.push_back(Pair("next_in", nextIn));
    result.push_back(Pair("donation_address", GetArg("-faucetdonationaddress", "")));
    return result;
}

static UniValue FaucetClaimRPC(const UniValue& params, bool fHelp)
{
    if (fHelp || params.size() != 5)
        throw std::runtime_error("faucetclaim \"network\" \"address\" \"nonce\" request_time \"signature\"\nSubmit a signed Faucet claim.");
    if (!IsServerEnabled())
        throw JSONRPCError(RPC_METHOD_NOT_FOUND, "Faucet server is disabled on this network or by configuration.");
    if (!pwalletMain)
        throw JSONRPCError(RPC_WALLET_ERROR, "Faucet wallet is not available.");
    if (!params[0].isStr() || !params[1].isStr() || !params[2].isStr() ||
        !params[3].isNum() || !params[4].isStr())
        throw JSONRPCError(RPC_TYPE_ERROR, "Invalid Faucet claim fields.");

    const std::string network = params[0].get_str();
    const std::string address = params[1].get_str();
    const std::string nonce = params[2].get_str();
    const int64_t requestTime = params[3].get_int64();
    const std::string signatureText = params[4].get_str();
    if (network.size() > 16 || address.size() > 128 || nonce.size() != 64 ||
        signatureText.size() > 256 ||
        network.size() + address.size() + nonce.size() + signatureText.size() + 32 > MAX_CLAIM_BYTES ||
        !IsCanonicalNonce(nonce))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Faucet claim exceeds size limits or contains malformed fields.");

    bool invalidBase64 = false;
    const std::vector<unsigned char> signature = DecodeBase64(signatureText.c_str(), &invalidBase64);
    if (invalidBase64 || signature.size() != 65 ||
        EncodeBase64(&signature[0], signature.size()) != signatureText)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Malformed Faucet claim signature.");

    StoredClaim claim;
    std::string error;
    if (!Manager().Claim(pwalletMain, network, address, nonce, requestTime,
                         signature, RPCServer::GetCurrentClientAddress(), claim, error))
        throw JSONRPCError(RPC_WALLET_ERROR, error);

    UniValue result(UniValue::VOBJ);
    result.push_back(Pair("txid", claim.txid));
    result.push_back(Pair("amount", FormatMoney(claim.amount)));
    result.push_back(Pair("status", claim.status == 1 ? "paid" : "pending"));
    return result;
}

void RegisterRPCCommands(CRPCTable& table)
{
    if (!IsServerEnabled())
        return;
    static const CRPCCommand commands[] = {
        { "faucet", "faucetinfo", &FaucetInfoRPC, true },
        { "faucet", "faucetclaim", &FaucetClaimRPC, true }
    };
    for (unsigned int i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i)
        table.appendCommand(commands[i].name, &commands[i]);
}
}
