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
#include "netbase.h"
#include "random.h"
#include "rpc/protocol.h"
#include "rpc/server.h"
#include "scheduler.h"
#include "script/standard.h"
#include "sync.h"
#include "util.h"
#include "utilmoneystr.h"
#include "utilstrencodings.h"
#include "wallet.h"
#include "world/explore/explore.h"

#include <boost/foreach.hpp>
#include <boost/scoped_ptr.hpp>

#include <algorithm>
#include <limits>
#include <map>
#include <set>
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
static const unsigned int IP_RATE_LIMIT = 60;
static const size_t MAX_CLAIM_BYTES = 4096;
static const size_t MAX_TREASURE_COUNT = 10000;
static const size_t MAX_TREASURES_PER_SESSION = 64;
static const int64_t TREASURE_ROUND_SECONDS = 60;

enum TreasureStatus
{
    TREASURE_OPEN = 0,
    TREASURE_ROUND = 1,
    TREASURE_PAYMENT_PENDING = 2,
    TREASURE_PAID = 3,
    TREASURE_EXPIRED = 4,
    TREASURE_REVOKED = 5
};

std::string TreasureStatusName(int status)
{
    switch (status) {
    case TREASURE_OPEN: return "open";
    case TREASURE_ROUND: return "round";
    case TREASURE_PAYMENT_PENDING: return "payment_pending";
    case TREASURE_PAID: return "paid";
    case TREASURE_EXPIRED: return "expired";
    case TREASURE_REVOKED: return "revoked";
    }
    return "invalid";
}

std::string SensorBandName(int band)
{
    switch (band) {
    case SENSOR_NO_SIGNAL: return "NO_SIGNAL";
    case SENSOR_VERY_WEAK: return "VERY_WEAK";
    case SENSOR_WEAK: return "WEAK";
    case SENSOR_MEDIUM: return "MEDIUM";
    case SENSOR_STRONG: return "STRONG";
    case SENSOR_VERY_STRONG: return "VERY_STRONG";
    case SENSOR_MAXIMUM: return "MAXIMUM";
    }
    return "NO_SIGNAL";
}

bool IsCanonicalTreasureId(const std::string& id)
{
    if (id.empty() || id.size() > 64)
        return false;
    for (size_t i = 0; i < id.size(); ++i) {
        const char ch = id[i];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
              (ch >= '0' && ch <= '9') || ch == '-' || ch == '_'))
            return false;
    }
    return true;
}

uint256 AddressHash(const std::string& address)
{
    CHashWriter writer(SER_GETHASH, PROTOCOL_VERSION);
    writer << std::string("Satoshe Faucet address hash v1");
    writer << address;
    return writer.GetHash();
}

uint256 SensorRequestHash(const std::string& treasureId, const std::string& sessionId,
                          const std::string& nonce, int64_t requestTime)
{
    CHashWriter writer(SER_GETHASH, PROTOCOL_VERSION);
    writer << std::string("Satoshe Treasure Sensor v1");
    writer << Params().GenesisBlock().GetHash();
    writer << treasureId;
    writer << sessionId;
    writer << nonce;
    writer << requestTime;
    return writer.GetHash();
}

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

struct TreasureParticipant
{
    std::string sessionId;
    std::string address;
    std::string requestHash;
    std::string displayName;
    int64_t distance;
    int64_t distanceSince;
    std::vector<std::pair<int64_t, int64_t> > distanceHistory;

    TreasureParticipant() : distance(0), distanceSince(0) {}

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action, int nType, int nVersion)
    {
        READWRITE(sessionId);
        READWRITE(address);
        READWRITE(requestHash);
        READWRITE(displayName);
        READWRITE(distance);
        READWRITE(distanceSince);
        READWRITE(distanceHistory);
    }
};

struct StoredTreasure
{
    std::string id;
    int32_t secretX;
    int32_t secretY;
    CAmount reward;
    uint32_t anchorHeight;
    uint32_t expiryHeight;
    uint32_t maxParticipants;
    uint32_t participantCount;
    int64_t roundStartedAt;
    int status;
    std::vector<TreasureParticipant> participants;
    std::string winnerSession;
    std::string winnerDisplayName;
    std::string winnerAddress;
    std::string winnerAddressHash;
    std::string winnerRequestHash;
    std::string txid;
    int finalBand;

    StoredTreasure() : secretX(0), secretY(0), reward(0), anchorHeight(0),
        expiryHeight(0), maxParticipants(0), participantCount(0),
        roundStartedAt(0), status(0), finalBand(-1) {}

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action, int nType, int nVersion)
    {
        READWRITE(id);
        READWRITE(secretX);
        READWRITE(secretY);
        READWRITE(reward);
        READWRITE(anchorHeight);
        READWRITE(expiryHeight);
        READWRITE(maxParticipants);
        READWRITE(participantCount);
        READWRITE(roundStartedAt);
        READWRITE(status);
        READWRITE(participants);
        READWRITE(winnerSession);
        READWRITE(winnerDisplayName);
        READWRITE(winnerAddress);
        READWRITE(winnerAddressHash);
        READWRITE(winnerRequestHash);
        READWRITE(txid);
        READWRITE(finalBand);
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

bool ValidateTreasureDisplayName(const std::string& name)
{
    return Explore::ValidateDisplayName(name);
}

uint64_t AverageBlockSpacingSeconds()
{
    return (uint64_t)std::max<int64_t>(1, Params().GetConsensus().nTargetSpacing);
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

    bool CreateTreasure(const std::string& id, int32_t x, int32_t y, CAmount reward,
                        uint32_t currentHeight, uint32_t expiryHeight,
                        uint32_t maxParticipants, std::string& error)
    {
        LOCK(cs);
        if (!Explore::IsEnabled()) {
            error = "Explore must be enabled on this node to manage treasures.";
            return false;
        }
        if (!IsCanonicalTreasureId(id) || !Explore::IsValidPosition(x, y) ||
            !MoneyRange(reward) || reward <= 0 ||
            expiryHeight <= currentHeight || maxParticipants == 0 ||
            maxParticipants > 256) {
            error = "Treasure parameters are invalid.";
            return false;
        }
        if (!db.Open(error))
            return false;
        if (!EnsureTreasureNetwork(error))
            return false;
        std::vector<std::string> ids;
        if (!ReadTreasureIds(ids, error))
            return false;
        if (ids.size() >= MAX_TREASURE_COUNT) {
            error = "Treasure database has reached its record limit.";
            return false;
        }
        if (std::find(ids.begin(), ids.end(), id) != ids.end()) {
            error = "Treasure ID already exists.";
            return false;
        }

        StoredTreasure treasure;
        treasure.id = id;
        treasure.secretX = x;
        treasure.secretY = y;
        treasure.reward = reward;
        treasure.anchorHeight = currentHeight;
        treasure.expiryHeight = expiryHeight;
        treasure.maxParticipants = maxParticipants;
        ids.push_back(id);
        CDBBatch batch(db.DB());
        batch.Write(TreasureKey(id), treasure);
        batch.Write(std::string("treasure:index"), ids);
        if (!db.DB().WriteBatch(batch, true)) {
            error = "Unable to save the treasure record.";
            return false;
        }
        return true;
    }

    bool ListTreasures(std::vector<StoredTreasure>& treasures, std::string& error)
    {
        LOCK(cs);
        if (!db.Open(error))
            return false;
        if (!EnsureTreasureNetwork(error))
            return false;
        std::vector<std::string> ids;
        if (!ReadTreasureIds(ids, error))
            return false;
        treasures.clear();
        for (size_t i = 0; i < ids.size(); ++i) {
            StoredTreasure treasure;
            if (!ReadTreasure(ids[i], treasure, error))
                return false;
            treasures.push_back(treasure);
        }
        return true;
    }

    bool RevokeTreasure(const std::string& id, std::string& error)
    {
        LOCK(cs);
        if (!db.Open(error))
            return false;
        if (!EnsureTreasureNetwork(error))
            return false;
        StoredTreasure treasure;
        if (!ReadTreasure(id, treasure, error))
            return false;
        if (treasure.status != TREASURE_OPEN) {
            error = "Only an open treasure can be revoked.";
            return false;
        }
        treasure.status = TREASURE_REVOKED;
        treasure.secretX = 0;
        treasure.secretY = 0;
        return WriteTreasure(treasure, error);
    }

    bool JoinTreasure(CWallet* wallet, const std::string& id,
                      const std::string& network, const std::string& sessionId,
                      const std::string& address, const std::string& nonce,
                      int64_t requestTime,
                      const std::vector<unsigned char>& walletSignature,
                      const std::vector<unsigned char>& sessionSignature,
                      const std::string& peer, uint32_t currentHeight,
                      std::string& error)
    {
        LOCK(cs);
        const int64_t now = GetTime();
        const uint256 requestHash = TreasureJoinHash(id, network, sessionId,
                                                      address, nonce, requestTime);
        if (!db.Open(error))
            return false;
        if (!EnsureTreasureNetwork(error))
            return false;
        if (!IsRequestTimeValid(requestTime, now)) {
            error = "Treasure request time is outside the permitted window.";
            return false;
        }
        if (!AllowPeer(peer, now)) {
            error = "Treasure request rate limit exceeded for this peer.";
            return false;
        }

        std::string existingTreasure;
        if (db.Read(TreasureRequestKey(requestHash.GetHex()), existingTreasure, error)) {
            if (existingTreasure != id) {
                error = "Treasure request record conflicts with its database entry.";
                return false;
            }
            return true;
        }
        if (!error.empty())
            return false;
        std::string existingNonce;
        if (db.Read(TreasureNonceKey(nonce), existingNonce, error) ||
            db.DB().Exists(TreasureNonceKey(nonce))) {
            error = "Treasure nonce has already been used.";
            return false;
        }
        if (!error.empty())
            return false;

        StoredTreasure treasure;
        if (!ReadTreasure(id, treasure, error))
            return false;
        if (treasure.status != TREASURE_OPEN && treasure.status != TREASURE_ROUND) {
            error = "Treasure is not accepting participants.";
            return false;
        }
        if (currentHeight > treasure.expiryHeight) {
            error = "Treasure has expired.";
            return false;
        }
        if (treasure.status == TREASURE_ROUND &&
            IsTreasureRoundClosed(treasure.roundStartedAt, now)) {
            error = "Treasure round is closed; refresh its status.";
            return false;
        }
        if (!Explore::IsEnabled()) {
            error = "Explore presence is unavailable on this node.";
            return false;
        }
        if (!IsCanonicalTreasureId(id) || sessionId.size() != 64 || !IsHex(sessionId) ||
            sessionId != uint256S(sessionId).GetHex() ||
            !IsCanonicalNonce(nonce) || network.size() > 16 || address.size() > 128) {
            error = "Treasure ownership signature or request fields are invalid.";
            return false;
        }

        Explore::Presence presence;
        int64_t lastSeen = 0;
        const uint256 sessionKeyId = uint256S(sessionId);
        if (!Explore::GetManager().PresenceFor(sessionKeyId, now, presence, &lastSeen) ||
            now - lastSeen >= 15 ||
            !Explore::VerifySessionSignature(presence.sessionPublicKey, requestHash,
                                             sessionSignature)) {
            error = "Treasure session identity is not present or its signature is invalid.";
            return false;
        }
        const int64_t distance = ManhattanDistance(presence.x, presence.y,
                                                   treasure.secretX, treasure.secretY);
        if ((uint64_t)distance > TreasureRadius(treasure.anchorHeight, currentHeight)) {
            error = "Treasure is outside its current reception radius.";
            return false;
        }
        if (treasure.participants.size() >= treasure.maxParticipants) {
            error = "Treasure has reached its participant limit.";
            return false;
        }
        if (!wallet || !VerifyTreasureJoin(id, network, sessionId, address, nonce,
                                           requestTime, walletSignature,
                                           presence.sessionPublicKey, sessionSignature)) {
            error = "Treasure wallet ownership signature is invalid.";
            return false;
        }
        const std::string canonicalAddress = EncodeDestination(DecodeDestination(address));
        for (size_t i = 0; i < treasure.participants.size(); ++i) {
            if (treasure.participants[i].sessionId == sessionId) {
                error = "This Explore session already joined this treasure.";
                return false;
            }
            if (treasure.participants[i].address == canonicalAddress) {
                error = "This receiving address already joined this treasure.";
                return false;
            }
        }
        std::vector<std::string> sessionTreasures;
        if (!ReadSessionTreasures(sessionId, sessionTreasures, error))
            return false;
        if (sessionTreasures.size() >= MAX_TREASURES_PER_SESSION) {
            error = "This Explore session has reached its active Treasure limit.";
            return false;
        }
        if (!treasure.roundStartedAt) {
            treasure.roundStartedAt = now;
            treasure.status = TREASURE_ROUND;
        }
        TreasureParticipant participant;
        participant.sessionId = sessionId;
        participant.address = canonicalAddress;
        participant.requestHash = requestHash.GetHex();
        participant.displayName = presence.displayName.empty()
            ? "Anonymous-" + sessionId.substr(0, 4)
            : presence.displayName;
        if (presence.displayName.empty()) {
            for (size_t i = 10; i < participant.displayName.size(); ++i) {
                if (participant.displayName[i] >= 'a' && participant.displayName[i] <= 'f')
                    participant.displayName[i] =
                        (char)(participant.displayName[i] - 'a' + 'A');
            }
        }
        participant.distance = distance;
        participant.distanceSince = now;
        participant.distanceHistory.push_back(std::make_pair(distance, now));
        treasure.participants.push_back(participant);
        treasure.participantCount = treasure.participants.size();

        CDBBatch batch(db.DB());
        batch.Write(TreasureKey(id), treasure);
        batch.Write(TreasureNonceKey(nonce), requestHash.GetHex());
        batch.Write(TreasureRequestKey(requestHash.GetHex()), id);
        sessionTreasures.push_back(id);
        batch.Write(SessionTreasuresKey(sessionId), sessionTreasures);
        if (!db.DB().WriteBatch(batch, true)) {
            error = "Unable to save the Treasure join request.";
            return false;
        }
        return true;
    }

    bool GetTreasureSensor(const std::string& id, const std::string& sessionId,
                           const std::string& nonce, int64_t requestTime,
                           const std::vector<unsigned char>& signature,
                           const std::string& peer, int64_t now, uint32_t currentHeight,
                           int& band, std::string& error)
    {
        LOCK(cs);
        if (!db.Open(error))
            return false;
        if (!EnsureTreasureNetwork(error))
            return false;
        if (!IsCanonicalTreasureId(id) || sessionId.size() != 64 ||
            !IsHex(sessionId) || sessionId != uint256S(sessionId).GetHex() ||
            !IsCanonicalNonce(nonce) || !IsRequestTimeValid(requestTime, now) ||
            signature.size() != 65) {
            error = "Treasure sensor request is malformed.";
            return false;
        }
        if (!AllowPeer(peer, now)) {
            error = "Treasure sensor request rate limit exceeded for this peer.";
            return false;
        }
        for (std::map<std::string, int64_t>::iterator it = sensorRequestTimes.begin();
             it != sensorRequestTimes.end();) {
            if (now >= it->second && now - it->second >= IP_RATE_WINDOW)
                sensorRequestTimes.erase(it++);
            else
                ++it;
        }
        std::map<std::string, int64_t>::iterator last = sensorRequestTimes.find(sessionId);
        if (last != sensorRequestTimes.end() && now - last->second < 1) {
            error = "Treasure sensor requests are limited to one per second.";
            return false;
        }
        if (last == sensorRequestTimes.end() &&
            sensorRequestTimes.size() >= Explore::MAX_TRACKED_PEERS) {
            error = "Treasure sensor request tracking is full.";
            return false;
        }
        Explore::Presence presence;
        int64_t lastSeen = 0;
        if (!Explore::GetManager().PresenceFor(uint256S(sessionId), now, presence, &lastSeen) ||
            now - lastSeen >= 15 ||
            !Explore::VerifySessionSignature(presence.sessionPublicKey,
                SensorRequestHash(id, sessionId, nonce, requestTime), signature)) {
            error = "Treasure sensor session signature is invalid or stale.";
            return false;
        }
        StoredTreasure treasure;
        if (!ReadTreasure(id, treasure, error))
            return false;
        if ((treasure.status != TREASURE_OPEN && treasure.status != TREASURE_ROUND) ||
            currentHeight > treasure.expiryHeight) {
            error = "Treasure sensor is unavailable for this treasure.";
            return false;
        }
        const int64_t distance = ManhattanDistance(presence.x, presence.y,
                                                   treasure.secretX, treasure.secretY);
        band = GetSensorBand(distance);
        sensorRequestTimes[sessionId] = now;
        return true;
    }

    bool GetTreasureStatus(CWallet* wallet, const std::string& id, uint32_t currentHeight,
                           const std::string& peer, StoredTreasure& treasure,
                           std::string& error)
    {
        LOCK(cs);
        if (!db.Open(error) || !EnsureTreasureNetwork(error) ||
            !ReadTreasure(id, treasure, error))
            return false;
        const int64_t now = GetTime();
        if (!peer.empty() && !AllowPeer(peer, now)) {
            error = "Treasure status request rate limit exceeded for this peer.";
            return false;
        }
        if (treasure.status == TREASURE_ROUND &&
            IsTreasureRoundClosed(treasure.roundStartedAt, now)) {
            if (!FinalizeTreasure(treasure, now, error))
                return false;
        }
        if (treasure.status == TREASURE_OPEN && currentHeight > treasure.expiryHeight) {
            treasure.status = TREASURE_EXPIRED;
            treasure.secretX = 0;
            treasure.secretY = 0;
            if (!WriteTreasure(treasure, error))
                return false;
        }
        if (treasure.status == TREASURE_PAYMENT_PENDING)
            if (!PayTreasure(wallet, treasure, error))
                treasure.status = TREASURE_PAYMENT_PENDING;
        return true;
    }

    void ObservePresence(const Explore::Presence& presence, int64_t now)
    {
        LOCK(cs);
        std::string error;
        if (!db.Open(error)) {
            LogPrintf("Faucet treasure database update failed: %s\n", error);
            return;
        }
        if (!EnsureTreasureNetwork(error)) {
            LogPrintf("Faucet treasure database update failed: %s\n", error);
            return;
        }
        const std::string sessionId = Explore::SessionId(presence.sessionPublicKey).GetHex();
        std::vector<std::string> ids;
        if (!ReadSessionTreasures(sessionId, ids, error)) {
            LogPrintf("Faucet treasure database update failed: %s\n", error);
            return;
        }
        for (size_t i = 0; i < ids.size(); ++i) {
            StoredTreasure treasure;
            if (!ReadTreasure(ids[i], treasure, error)) {
                LogPrintf("Faucet treasure database update failed: %s\n", error);
                return;
            }
            if (treasure.status != TREASURE_ROUND ||
                IsTreasureRoundClosed(treasure.roundStartedAt, now))
                continue;
            bool changed = false;
            for (size_t j = 0; j < treasure.participants.size(); ++j) {
                TreasureParticipant& participant = treasure.participants[j];
                if (participant.sessionId != sessionId)
                    continue;
                const int64_t distance = ManhattanDistance(presence.x, presence.y,
                    treasure.secretX, treasure.secretY);
                if (participant.distance != distance) {
                    participant.distance = distance;
                    participant.distanceSince = now;
                    changed = true;
                }
                participant.distanceSince = now;
                changed = true;
                std::string displayName = presence.displayName.empty()
                    ? "Anonymous-" + sessionId.substr(0, 4)
                    : presence.displayName;
                if (presence.displayName.empty()) {
                    for (size_t k = 10; k < displayName.size(); ++k) {
                        if (displayName[k] >= 'a' && displayName[k] <= 'f')
                            displayName[k] =
                                (char)(displayName[k] - 'a' + 'A');
                    }
                }
                if (participant.displayName != displayName) {
                    participant.displayName = displayName;
                    changed = true;
                }
                bool observed = false;
                for (size_t k = 0; k < participant.distanceHistory.size(); ++k) {
                    if (participant.distanceHistory[k].first == distance) {
                        observed = true;
                        break;
                    }
                }
                if (!observed && participant.distanceHistory.size() < 512) {
                    participant.distanceHistory.push_back(std::make_pair(distance, now));
                    changed = true;
                }
            }
            if (changed && !WriteTreasure(treasure, error)) {
                LogPrintf("Faucet treasure database update failed: %s\n", error);
                return;
            }
        }
    }

    void Maintenance(CWallet* wallet, uint32_t currentHeight)
    {
        std::vector<StoredTreasure> treasures;
        std::string error;
        if (!ListTreasures(treasures, error)) {
            LogPrintf("Faucet Treasure maintenance stopped: %s\n", error);
            return;
        }
        const int64_t now = GetTime();
        for (size_t i = 0; i < treasures.size(); ++i) {
            const StoredTreasure& item = treasures[i];
            if ((item.status == TREASURE_ROUND &&
                 IsTreasureRoundClosed(item.roundStartedAt, now)) ||
                item.status == TREASURE_PAYMENT_PENDING ||
                (item.status == TREASURE_OPEN && currentHeight > item.expiryHeight)) {
                StoredTreasure updated;
                error.clear();
                if (!GetTreasureStatus(wallet, item.id, currentHeight, "",
                                       updated, error) &&
                    !error.empty())
                    LogPrintf("Faucet Treasure maintenance failed: %s\n", error);
            }
        }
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

    std::string TreasureKey(const std::string& id) const
    {
        return "treasure:record:" + id;
    }

    std::string TreasureNonceKey(const std::string& nonce) const
    {
        return "treasure:nonce:" + nonce;
    }

    std::string TreasureRequestKey(const std::string& hash) const
    {
        return "treasure:request:" + hash;
    }

    std::string SessionTreasuresKey(const std::string& sessionId) const
    {
        return "treasure:session:" + sessionId;
    }

    bool ReadSessionTreasures(const std::string& sessionId,
                              std::vector<std::string>& ids, std::string& error)
    {
        if (!db.Read(SessionTreasuresKey(sessionId), ids, error))
            return error.empty();
        if (ids.size() > MAX_TREASURES_PER_SESSION) {
            error = "Treasure session index exceeds its record limit.";
            return false;
        }
        for (size_t i = 0; i < ids.size(); ++i) {
            if (!IsCanonicalTreasureId(ids[i])) {
                error = "Treasure session index is corrupted; automatic payout is stopped.";
                return false;
            }
        }
        return true;
    }

    bool ReadTreasureIds(std::vector<std::string>& ids, std::string& error)
    {
        if (db.Read(std::string("treasure:index"), ids, error))
            if (ids.size() <= MAX_TREASURE_COUNT)
                return true;
            else {
                error = "Treasure database index exceeds its record limit.";
                return false;
            }
        return error.empty();
    }

    bool EnsureTreasureNetwork(std::string& error)
    {
        const std::string key = "treasure:meta:network";
        std::string storedNetwork;
        if (db.Read(key, storedNetwork, error)) {
            if (storedNetwork != Params().GenesisBlock().GetHash().GetHex()) {
                error = "Treasure database belongs to a different network; automatic payout is stopped.";
                return false;
            }
            return true;
        }
        if (!error.empty())
            return false;
        if (db.DB().Exists(std::string("treasure:index"))) {
            error = "Treasure database network metadata is missing; automatic payout is stopped.";
            return false;
        }
        if (!db.DB().Write(key, Params().GenesisBlock().GetHash().GetHex(), true)) {
            error = "Unable to initialize Treasure database network metadata.";
            return false;
        }
        return true;
    }

    bool ReadTreasure(const std::string& id, StoredTreasure& treasure, std::string& error)
    {
        if (!IsCanonicalTreasureId(id)) {
            error = "Treasure ID is invalid.";
            return false;
        }
        if (!db.Read(TreasureKey(id), treasure, error)) {
            if (error.empty())
                error = "Treasure ID was not found.";
            return false;
        }
        if (treasure.id != id || !Explore::IsValidPosition(treasure.secretX, treasure.secretY) ||
            !MoneyRange(treasure.reward) || treasure.reward <= 0 ||
            treasure.expiryHeight <= treasure.anchorHeight ||
            treasure.maxParticipants == 0 || treasure.maxParticipants > 256 ||
            treasure.participantCount > treasure.maxParticipants ||
            treasure.status < TREASURE_OPEN || treasure.status > TREASURE_REVOKED ||
            treasure.participants.size() > treasure.maxParticipants ||
            treasure.finalBand < -1 || treasure.finalBand > SENSOR_MAXIMUM ||
            (treasure.status == TREASURE_ROUND && treasure.roundStartedAt <= 0) ||
            (treasure.status == TREASURE_PAID &&
             (treasure.txid.size() != 64 || !IsHex(treasure.txid)))) {
            error = "Treasure database record is invalid; automatic payout is stopped.";
            return false;
        }
        if (treasure.status == TREASURE_PAYMENT_PENDING ||
            treasure.status == TREASURE_PAID) {
            const CTxDestination winnerDestination = DecodeDestination(treasure.winnerAddress);
            const bool hasCanonicalWinnerAddress =
                IsValidDestination(winnerDestination) &&
                EncodeDestination(winnerDestination) == treasure.winnerAddress;
            const bool hasCanonicalTransactionId = treasure.txid.empty() ||
                (treasure.txid.size() == 64 && IsHex(treasure.txid) &&
                 uint256S(treasure.txid).GetHex() == treasure.txid);
            if (treasure.secretX != 0 || treasure.secretY != 0 ||
                !treasure.participants.empty() ||
                treasure.winnerSession.size() != 64 || !IsHex(treasure.winnerSession) ||
                treasure.winnerSession != uint256S(treasure.winnerSession).GetHex() ||
                treasure.winnerRequestHash.size() != 64 ||
                !IsHex(treasure.winnerRequestHash) ||
                !hasCanonicalTransactionId ||
                (treasure.status == TREASURE_PAYMENT_PENDING &&
                 !hasCanonicalWinnerAddress) ||
                (treasure.status == TREASURE_PAID &&
                 (!treasure.winnerAddress.empty() || treasure.txid.size() != 64)) ||
                !ValidateTreasureDisplayName(treasure.winnerDisplayName)) {
                error = "Treasure payout record is invalid; automatic payout is stopped.";
                return false;
            }
            if (treasure.winnerAddressHash.size() != 64 ||
                !IsHex(treasure.winnerAddressHash) ||
                (!treasure.winnerAddress.empty() &&
                 treasure.winnerAddressHash != AddressHash(treasure.winnerAddress).GetHex())) {
                error = "Treasure payout address hash is invalid; automatic payout is stopped.";
                return false;
            }
        } else if (treasure.status != TREASURE_EXPIRED &&
                   (treasure.participantCount != treasure.participants.size() ||
                    treasure.finalBand != -1 || !treasure.txid.empty())) {
            error = "Treasure open-round record is inconsistent; automatic payout is stopped.";
            return false;
        }
        if ((treasure.status == TREASURE_OPEN && treasure.participantCount != 0) ||
            (treasure.status == TREASURE_ROUND &&
             (treasure.participants.empty() || treasure.participantCount == 0)) ||
            ((treasure.status == TREASURE_EXPIRED || treasure.status == TREASURE_REVOKED) &&
             (!treasure.participants.empty() || treasure.secretX != 0 ||
              treasure.secretY != 0))) {
            error = "Treasure status record is inconsistent; automatic payout is stopped.";
            return false;
        }
        for (size_t i = 0; i < treasure.participants.size(); ++i) {
            const TreasureParticipant& participant = treasure.participants[i];
            if (participant.sessionId.size() != 64 || !IsHex(participant.sessionId) ||
                participant.sessionId != uint256S(participant.sessionId).GetHex() ||
                participant.address.size() > 128 || participant.requestHash.size() != 64 ||
                !IsHex(participant.requestHash) ||
                participant.requestHash != uint256S(participant.requestHash).GetHex() ||
                participant.distance < 0 || participant.distance > 8000000 ||
                participant.distanceSince < 0 ||
                participant.distanceSince > GetTime() ||
                participant.displayName.size() > 48 ||
                !ValidateTreasureDisplayName(participant.displayName) ||
                participant.distanceHistory.empty() ||
                participant.distanceHistory.size() > 512) {
                error = "Treasure participant record is invalid; automatic payout is stopped.";
                return false;
            }
            const CTxDestination participantDestination = DecodeDestination(participant.address);
            if (!IsValidDestination(participantDestination) ||
                EncodeDestination(participantDestination) != participant.address) {
                error = "Treasure participant address is invalid; automatic payout is stopped.";
                return false;
            }
            for (size_t j = 0; j < participant.distanceHistory.size(); ++j) {
                if (participant.distanceHistory[j].first < 0 ||
                    participant.distanceHistory[j].first > 8000000 ||
                    participant.distanceHistory[j].second < 0) {
                    error = "Treasure distance history is invalid; automatic payout is stopped.";
                    return false;
                }
            }
        }
        return true;
    }

    bool WriteTreasure(const StoredTreasure& treasure, std::string& error)
    {
        if (!db.DB().Write(TreasureKey(treasure.id), treasure, true)) {
            error = "Unable to update the Treasure database.";
            return false;
        }
        return true;
    }

    bool FinalizeTreasure(StoredTreasure& treasure, int64_t now, std::string& error)
    {
        std::vector<TreasureCandidate> candidates;
        std::vector<std::string> participantSessions;
        for (size_t i = 0; i < treasure.participants.size(); ++i) {
            TreasureParticipant& participant = treasure.participants[i];
            participantSessions.push_back(participant.sessionId);
            if (now < participant.distanceSince || now - participant.distanceSince >= 15)
                continue;
            const int64_t distance = participant.distance;
            int64_t firstReached = participant.distanceSince;
            bool historyRecorded = false;
            for (size_t j = 0; j < participant.distanceHistory.size(); ++j) {
                if (participant.distanceHistory[j].first == distance) {
                    firstReached = participant.distanceHistory[j].second;
                    historyRecorded = true;
                    break;
                }
            }
            if (!historyRecorded && participant.distanceHistory.size() < 512) {
                participant.distanceHistory.push_back(
                    std::make_pair(distance, participant.distanceSince));
                firstReached = participant.distanceSince;
            }
            TreasureCandidate candidate;
            candidate.sessionId = participant.sessionId;
            candidate.requestHash = participant.requestHash;
            candidate.distance = distance;
            candidate.firstReached = firstReached;
            candidates.push_back(candidate);
        }
        treasure.secretX = 0;
        treasure.secretY = 0;
        const std::string winnerSession = SelectTreasureWinner(candidates);
        if (!winnerSession.empty()) {
            const TreasureParticipant* winner = 0;
            int64_t winningDistance = 0;
            for (size_t i = 0; i < treasure.participants.size(); ++i) {
                if (treasure.participants[i].sessionId == winnerSession) {
                    winner = &treasure.participants[i];
                    break;
                }
            }
            if (!winner) {
                error = "Treasure winner is missing from its participant records.";
                return false;
            }
            winningDistance = candidates[0].distance;
            for (size_t i = 0; i < candidates.size(); ++i) {
                if (candidates[i].sessionId == winnerSession) {
                    winningDistance = candidates[i].distance;
                    break;
                }
            }
            treasure.status = TREASURE_PAYMENT_PENDING;
            treasure.winnerSession = winner->sessionId;
            treasure.winnerDisplayName = winner->displayName;
            treasure.winnerAddress = winner->address;
            treasure.winnerAddressHash = AddressHash(winner->address).GetHex();
            treasure.winnerRequestHash = winner->requestHash;
            treasure.finalBand = GetSensorBand(winningDistance);
        } else {
            treasure.status = TREASURE_EXPIRED;
            treasure.finalBand = SENSOR_NO_SIGNAL;
        }
        treasure.participants.clear();
        CDBBatch batch(db.DB());
        batch.Write(TreasureKey(treasure.id), treasure);
        for (size_t i = 0; i < participantSessions.size(); ++i) {
            std::vector<std::string> sessionTreasures;
            if (!ReadSessionTreasures(participantSessions[i], sessionTreasures, error))
                return false;
            sessionTreasures.erase(std::remove(sessionTreasures.begin(),
                                                sessionTreasures.end(), treasure.id),
                                   sessionTreasures.end());
            if (sessionTreasures.empty())
                batch.Erase(SessionTreasuresKey(participantSessions[i]));
            else
                batch.Write(SessionTreasuresKey(participantSessions[i]), sessionTreasures);
        }
        if (!db.DB().WriteBatch(batch, true)) {
            error = "Unable to finalize Treasure round in its database.";
            return false;
        }
        return true;
    }

    bool PayTreasure(CWallet* wallet, StoredTreasure& treasure, std::string& error)
    {
        if (!wallet) {
            error = "Faucet wallet is not available; Treasure payout remains pending.";
            return false;
        }
        LOCK2(cs_main, wallet->cs_wallet);
        if (wallet->IsLocked() || fWalletUnlockStakingOnly) {
            error = "Faucet wallet is locked; Treasure payout remains pending.";
            return false;
        }
        if (!treasure.txid.empty()) {
            const uint256 txid = uint256S(treasure.txid);
            if (wallet->GetWalletTx(txid)) {
                treasure.status = TREASURE_PAID;
                const std::string winnerAddress = treasure.winnerAddress;
                treasure.winnerAddress.clear();
                if (!WriteTreasure(treasure, error)) {
                    treasure.status = TREASURE_PAYMENT_PENDING;
                    treasure.winnerAddress = winnerAddress;
                    return false;
                }
                return true;
            }
            error = "Treasure payment has a reserved transaction ID; refusing to create a duplicate payment.";
            return false;
        }
        Settings settings;
        if (!GetSettings(settings, error))
            return false;
        if (wallet->GetBalance() < settings.minimumBalance) {
            error = "Faucet balance is below the configured minimum; Treasure payout remains pending.";
            return false;
        }
        const int64_t now = GetTime();
        const std::string day = DayKey(now);
        CAmount addressTotal = 0;
        CAmount dailyTotal = 0;
        if (!db.Read(AddressDailyKey(treasure.winnerAddress, day), addressTotal, error) &&
            !error.empty())
            return false;
        if (!db.Read(DailyKey(day), dailyTotal, error) && !error.empty())
            return false;
        int64_t lastClaim = db.StartedAt();
        if (!db.Read(AddressLastKey(treasure.winnerAddress), lastClaim, error) &&
            !error.empty())
            return false;
        if (!db.DB().Exists(AddressLastKey(treasure.winnerAddress)))
            lastClaim = db.StartedAt();
        else if (lastClaim < 0 || lastClaim > now) {
            error = "Faucet database contains an invalid claim time.";
            return false;
        }
        if (now - lastClaim < ADDRESS_CLAIM_INTERVAL) {
            error = "This address may receive a Faucet payment only once per minute.";
            return false;
        }
        if (!CanPayAmount(treasure.reward, settings.minimum, addressTotal,
                          settings.addressDailyLimit, dailyTotal, settings.dailyLimit)) {
            error = "Faucet daily payout limit prevents this Treasure payment.";
            return false;
        }
        const CTxDestination destination = DecodeDestination(treasure.winnerAddress);
        if (!IsValidDestination(destination)) {
            error = "Treasure receiving address is invalid; payout remains pending.";
            return false;
        }
        CWalletTx transaction(wallet);
        transaction.mapValue["comment"] = "Explore treasure reward";
        transaction.mapValue["treasure_id"] = treasure.id;
        transaction.mapValue["treasure_request"] = treasure.winnerRequestHash;
        CReserveKey reserveKey(wallet);
        CAmount feeRequired = 0;
        int changePosition = -1;
        std::string createError;
        std::vector<CRecipient> recipients;
        recipients.push_back(CRecipient{GetScriptForDestination(destination),
                                          treasure.reward, false});
        if (!wallet->CreateTransaction(recipients, transaction, reserveKey, feeRequired,
                                       changePosition, createError)) {
            error = createError.empty() ? "Unable to create Treasure payment." : createError;
            return false;
        }
        if (wallet->GetBalance() - treasure.reward - feeRequired < settings.minimumBalance) {
            error = "Treasure payment would reduce Faucet balance below its configured minimum.";
            return false;
        }
        treasure.txid = transaction.GetHash().GetHex();
        CDBBatch reservation(db.DB());
        reservation.Write(TreasureKey(treasure.id), treasure);
        reservation.Write(AddressLastKey(treasure.winnerAddress), now);
        reservation.Write(AddressDailyKey(treasure.winnerAddress, day),
                          addressTotal + treasure.reward);
        reservation.Write(DailyKey(day), dailyTotal + treasure.reward);
        if (!db.DB().WriteBatch(reservation, true)) {
            error = "Unable to reserve the Treasure payment in the Faucet database.";
            return false;
        }
        if (!wallet->CommitTransaction(transaction, reserveKey)) {
            error = "Treasure payment commit failed; its reserved transaction ID prevents duplicate payment.";
            return false;
        }
        treasure.status = TREASURE_PAID;
        const std::string winnerAddress = treasure.winnerAddress;
        treasure.winnerAddress.clear();
        if (!WriteTreasure(treasure, error)) {
            treasure.status = TREASURE_PAYMENT_PENDING;
            treasure.winnerAddress = winnerAddress;
            return false;
        }
        return true;
    }

    CCriticalSection cs;
    FaucetDatabase db;
    std::map<std::string, RateWindow> peerRates;
    std::map<std::string, int64_t> sensorRequestTimes;
};

FaucetManager& Manager()
{
    static FaucetManager manager;
    return manager;
}

bool IsLocalRpcClient()
{
    const std::string client = RPCServer::GetCurrentClientAddress();
    CNetAddr address;
    return !client.empty() && LookupHost(client.c_str(), address, false) && address.IsLocal();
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

int64_t ManhattanDistance(int32_t x1, int32_t y1, int32_t x2, int32_t y2)
{
    return llabs((int64_t)x1 - x2) + llabs((int64_t)y1 - y2);
}

SensorBand GetSensorBand(int64_t distance)
{
    if (distance < 0 || distance > 1000)
        return SENSOR_NO_SIGNAL;
    if (distance > 500)
        return SENSOR_VERY_WEAK;
    if (distance > 200)
        return SENSOR_WEAK;
    if (distance > 100)
        return SENSOR_MEDIUM;
    if (distance > 50)
        return SENSOR_STRONG;
    if (distance > 10)
        return SENSOR_VERY_STRONG;
    return SENSOR_MAXIMUM;
}

uint32_t TreasureRadius(uint32_t anchorHeight, uint32_t currentHeight)
{
    if (currentHeight < anchorHeight)
        return 100;
    const uint64_t elapsedBlocks = currentHeight - anchorHeight;
    const uint64_t blockSpacing = AverageBlockSpacingSeconds();
    const uint64_t blocks6Hours = (6 * 60 * 60) / blockSpacing;
    const uint64_t blocks24Hours = (24 * 60 * 60) / blockSpacing;
    const uint64_t blocks72Hours = (72 * 60 * 60) / blockSpacing;
    if (elapsedBlocks >= blocks72Hours)
        return std::numeric_limits<uint32_t>::max();
    if (elapsedBlocks >= blocks24Hours)
        return 10000;
    if (elapsedBlocks >= blocks6Hours)
        return 1000;
    return 100;
}

bool IsTreasureRoundClosed(int64_t roundStartedAt, int64_t now)
{
    return roundStartedAt > 0 && now >= roundStartedAt &&
           now - roundStartedAt >= TREASURE_ROUND_SECONDS;
}

std::string SelectTreasureWinner(const std::vector<TreasureCandidate>& candidates)
{
    if (candidates.empty())
        return std::string();
    const TreasureCandidate* winner = &candidates[0];
    for (size_t i = 1; i < candidates.size(); ++i) {
        const TreasureCandidate& candidate = candidates[i];
        if (candidate.distance < winner->distance ||
            (candidate.distance == winner->distance &&
             candidate.firstReached < winner->firstReached) ||
            (candidate.distance == winner->distance &&
             candidate.firstReached == winner->firstReached &&
             candidate.requestHash < winner->requestHash) ||
            (candidate.distance == winner->distance &&
             candidate.firstReached == winner->firstReached &&
             candidate.requestHash == winner->requestHash &&
             candidate.sessionId < winner->sessionId))
            winner = &candidate;
    }
    return winner->sessionId;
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

uint256 TreasureJoinHash(const std::string& treasureId, const std::string& network,
                         const std::string& sessionId, const std::string& address,
                         const std::string& nonce, int64_t requestTime)
{
    CHashWriter writer(SER_GETHASH, PROTOCOL_VERSION);
    writer << std::string("Satoshe Treasure Join v1");
    writer << treasureId;
    writer << network;
    writer << sessionId;
    writer << address;
    writer << nonce;
    writer << requestTime;
    return writer.GetHash();
}

uint256 TreasureSensorHash(const std::string& treasureId, const std::string& sessionId,
                           const std::string& nonce, int64_t requestTime)
{
    return SensorRequestHash(treasureId, sessionId, nonce, requestTime);
}

bool VerifyTreasureJoin(const std::string& treasureId, const std::string& network,
                        const std::string& sessionId, const std::string& address,
                        const std::string& nonce, int64_t requestTime,
                        const std::vector<unsigned char>& walletSignature,
                        const CPubKey& sessionKey,
                        const std::vector<unsigned char>& sessionSignature)
{
    if (!IsNetworkSupported() || network != Params().NetworkIDString() ||
        !IsCanonicalTreasureId(treasureId) || sessionId.size() != 64 ||
        !IsHex(sessionId) || sessionId != uint256S(sessionId).GetHex() ||
        !IsCanonicalNonce(nonce) || address.size() > 128 ||
        walletSignature.size() != 65 ||
        sessionId != Explore::SessionId(sessionKey).GetHex())
        return false;
    const CTxDestination destination = DecodeDestination(address);
    const CKeyID* keyId = boost::get<CKeyID>(&destination);
    if (!keyId || !IsValidDestination(destination))
        return false;
    const uint256 requestHash = TreasureJoinHash(treasureId, network, sessionId,
                                                  address, nonce, requestTime);
    CPubKey recoveredWalletKey;
    if (!recoveredWalletKey.RecoverCompact(requestHash, walletSignature) ||
        recoveredWalletKey.GetID() != *keyId)
        return false;
    return Explore::VerifySessionSignature(sessionKey, requestHash, sessionSignature);
}

void ObservePresence(const Explore::Presence& presence, int64_t now)
{
    if (IsServerEnabled())
        Manager().ObservePresence(presence, now);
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

static uint32_t CurrentChainHeight()
{
    LOCK(cs_main);
    return (uint32_t)std::max(0, chainActive.Height());
}

static void FaucetMaintenanceTask()
{
    if (!IsServerEnabled() || !Explore::IsEnabled())
        return;
    const uint32_t height = CurrentChainHeight();
    Manager().Maintenance(pwalletMain, height);
}

void StartMaintenance(CScheduler& scheduler)
{
    if (IsServerEnabled())
        scheduler.scheduleEvery(&FaucetMaintenanceTask, 1);
}

static UniValue TreasureStatusObject(const StoredTreasure& treasure, uint32_t height,
                                     const std::string& paymentError)
{
    UniValue result(UniValue::VOBJ);
    const uint32_t radius = TreasureRadius(treasure.anchorHeight, height);
    const uint64_t blocksElapsed =
        height >= treasure.anchorHeight ? height - treasure.anchorHeight : 0;
    uint64_t nextBlocks = 0;
    if (blocksElapsed < 360)
        nextBlocks = 360 - blocksElapsed;
    else if (blocksElapsed < 1440)
        nextBlocks = 1440 - blocksElapsed;
    else if (blocksElapsed < 4320)
        nextBlocks = 4320 - blocksElapsed;
    const int64_t now = GetTime();
    const int64_t roundElapsed = now >= treasure.roundStartedAt
        ? now - treasure.roundStartedAt : 0;
    const int64_t remaining = treasure.status == TREASURE_ROUND
        ? std::max<int64_t>(0, TREASURE_ROUND_SECONDS - roundElapsed)
        : 0;
    result.push_back(Pair("treasure_id", treasure.id));
    result.push_back(Pair("reward", FormatMoney(treasure.reward)));
    result.push_back(Pair("status", TreasureStatusName(treasure.status)));
    result.push_back(Pair("anchor_height", (int)treasure.anchorHeight));
    result.push_back(Pair("expiry_height", (int)treasure.expiryHeight));
    result.push_back(Pair("reception_radius", (uint64_t)radius));
    result.push_back(Pair("next_expansion_blocks", nextBlocks));
    result.push_back(Pair("next_expansion_seconds",
        nextBlocks * AverageBlockSpacingSeconds()));
    result.push_back(Pair("remaining_seconds", remaining));
    result.push_back(Pair("participants", (int)treasure.participantCount));
    UniValue participantList(UniValue::VARR);
    for (size_t i = 0; i < treasure.participants.size(); ++i) {
        UniValue participant(UniValue::VOBJ);
        std::string shortId = treasure.participants[i].sessionId.substr(0, 4);
        for (size_t j = 0; j < shortId.size(); ++j) {
            if (shortId[j] >= 'a' && shortId[j] <= 'f')
                shortId[j] = (char)(shortId[j] - 'a' + 'A');
        }
        participant.push_back(Pair("display_name", treasure.participants[i].displayName));
        participant.push_back(Pair("session_id", shortId));
        participantList.push_back(participant);
    }
    result.push_back(Pair("participant_list", participantList));
    result.push_back(Pair("txid", treasure.txid));
    if (treasure.status == TREASURE_PAYMENT_PENDING || treasure.status == TREASURE_PAID) {
        std::string shortId = treasure.winnerSession.substr(0, 4);
        for (size_t i = 0; i < shortId.size(); ++i) {
            if (shortId[i] >= 'a' && shortId[i] <= 'f')
                shortId[i] = (char)(shortId[i] - 'a' + 'A');
        }
        result.push_back(Pair("winner_display_name", treasure.winnerDisplayName));
        result.push_back(Pair("winner_session_id", shortId));
    }
    if (!paymentError.empty())
        result.push_back(Pair("payment_error", paymentError));
    return result;
}

static UniValue TreasureCreateRPC(const UniValue& params, bool fHelp)
{
    if (fHelp || params.size() != 6)
        throw std::runtime_error("treasurecreate \"id\" x y \"reward\" expiry_height max_participants\nCreate a hidden Explore treasure. Local RPC only.");
    if (!IsServerEnabled() || !Explore::IsEnabled())
        throw JSONRPCError(RPC_METHOD_NOT_FOUND, "Treasure RPC is disabled on this network or by configuration.");
    if (!IsLocalRpcClient())
        throw JSONRPCError(RPC_FORBIDDEN_BY_SAFE_MODE, "Treasure administration is restricted to localhost.");
    if (!params[0].isStr() || !params[1].isNum() || !params[2].isNum() ||
        !params[3].isStr() || !params[4].isNum() || !params[5].isNum())
        throw JSONRPCError(RPC_TYPE_ERROR, "Invalid Treasure creation fields.");
    const int64_t x = params[1].get_int64();
    const int64_t y = params[2].get_int64();
    const int64_t expiryHeight = params[4].get_int64();
    const int64_t maxParticipants = params[5].get_int64();
    CAmount reward = 0;
    if (x < Explore::WORLD_MIN || x > Explore::WORLD_MAX ||
        y < Explore::WORLD_MIN || y > Explore::WORLD_MAX ||
        expiryHeight < 0 || expiryHeight > UINT32_MAX ||
        maxParticipants < 1 || maxParticipants > 256 ||
        !ParseMoney(params[3].get_str(), reward) || reward <= 0 ||
        (uint64_t)params[0].get_str().size() > 64)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Treasure creation fields are outside supported limits.");
    std::string error;
    if (!Manager().CreateTreasure(params[0].get_str(), (int32_t)x, (int32_t)y, reward,
                                  CurrentChainHeight(), (uint32_t)expiryHeight,
                                  (uint32_t)maxParticipants, error))
        throw JSONRPCError(RPC_DATABASE_ERROR, error);
    UniValue result(UniValue::VOBJ);
    result.push_back(Pair("treasure_id", params[0].get_str()));
    result.push_back(Pair("status", "open"));
    return result;
}

static UniValue TreasureListRPC(const UniValue& params, bool fHelp)
{
    if (fHelp || params.size() != 0)
        throw std::runtime_error("treasurelist\nList public Treasure metadata. Local RPC only.");
    if (!IsServerEnabled() || !Explore::IsEnabled())
        throw JSONRPCError(RPC_METHOD_NOT_FOUND, "Treasure RPC is disabled on this network or by configuration.");
    if (!IsLocalRpcClient())
        throw JSONRPCError(RPC_FORBIDDEN_BY_SAFE_MODE, "Treasure administration is restricted to localhost.");
    std::vector<StoredTreasure> treasures;
    std::string error;
    if (!Manager().ListTreasures(treasures, error))
        throw JSONRPCError(RPC_DATABASE_ERROR, error);
    const uint32_t height = CurrentChainHeight();
    UniValue result(UniValue::VARR);
    for (size_t i = 0; i < treasures.size(); ++i)
        result.push_back(TreasureStatusObject(treasures[i], height, ""));
    return result;
}

static UniValue TreasureRevokeRPC(const UniValue& params, bool fHelp)
{
    if (fHelp || params.size() != 1 || !params[0].isStr())
        throw std::runtime_error("treasurerevoke \"id\"\nRevoke an open Treasure. Local RPC only.");
    if (!IsServerEnabled() || !Explore::IsEnabled())
        throw JSONRPCError(RPC_METHOD_NOT_FOUND, "Treasure RPC is disabled on this network or by configuration.");
    if (!IsLocalRpcClient())
        throw JSONRPCError(RPC_FORBIDDEN_BY_SAFE_MODE, "Treasure administration is restricted to localhost.");
    std::string error;
    if (!Manager().RevokeTreasure(params[0].get_str(), error))
        throw JSONRPCError(RPC_DATABASE_ERROR, error);
    UniValue result(UniValue::VOBJ);
    result.push_back(Pair("status", "revoked"));
    return result;
}

static UniValue TreasureSensorRPC(const UniValue& params, bool fHelp)
{
    if (fHelp || params.size() != 5)
        throw std::runtime_error("treasuresensor \"id\" \"session_id\" \"nonce\" request_time \"session_signature\"\nReturn only a distance band.");
    if (!IsServerEnabled() || !Explore::IsEnabled())
        throw JSONRPCError(RPC_METHOD_NOT_FOUND, "Treasure RPC is disabled on this network or by configuration.");
    if (!params[0].isStr() || !params[1].isStr() || !params[2].isStr() ||
        !params[3].isNum() || !params[4].isStr())
        throw JSONRPCError(RPC_TYPE_ERROR, "Invalid Treasure sensor fields.");
    const std::string id = params[0].get_str();
    const std::string sessionId = params[1].get_str();
    const std::string nonce = params[2].get_str();
    const int64_t requestTime = params[3].get_int64();
    const std::string signatureText = params[4].get_str();
    if (id.size() > 64 || sessionId.size() != 64 || nonce.size() != 64 ||
        signatureText.size() > 128 ||
        id.size() + sessionId.size() + nonce.size() + signatureText.size() + 32 > MAX_CLAIM_BYTES)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Treasure sensor request exceeds size limits.");
    bool invalidBase64 = false;
    const std::vector<unsigned char> signature = DecodeBase64(signatureText.c_str(), &invalidBase64);
    if (invalidBase64 || signature.size() != 65 ||
        EncodeBase64(&signature[0], signature.size()) != signatureText)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Malformed Treasure sensor signature.");
    int band = SENSOR_NO_SIGNAL;
    std::string error;
    if (!Manager().GetTreasureSensor(id, sessionId, nonce, requestTime, signature,
        RPCServer::GetCurrentClientAddress(), GetTime(), CurrentChainHeight(), band, error))
        throw JSONRPCError(RPC_INVALID_PARAMETER, error);
    UniValue result(UniValue::VOBJ);
    result.push_back(Pair("treasure_id", id));
    result.push_back(Pair("sensor_band", SensorBandName(band)));
    result.push_back(Pair("band", band));
    return result;
}

static UniValue TreasureJoinRPC(const UniValue& params, bool fHelp)
{
    if (fHelp || params.size() != 8)
        throw std::runtime_error("treasurejoin \"id\" \"network\" \"session_id\" \"address\" \"nonce\" request_time \"wallet_signature\" \"session_signature\"\nJoin a Treasure round with wallet and ephemeral-session signatures.");
    if (!IsServerEnabled() || !Explore::IsEnabled())
        throw JSONRPCError(RPC_METHOD_NOT_FOUND, "Treasure RPC is disabled on this network or by configuration.");
    if (!pwalletMain)
        throw JSONRPCError(RPC_WALLET_ERROR, "Faucet wallet is not available.");
    for (unsigned int i = 0; i < 5; ++i) {
        if (!params[i].isStr())
            throw JSONRPCError(RPC_TYPE_ERROR, "Invalid Treasure join fields.");
    }
    if (!params[5].isNum() || !params[6].isStr() || !params[7].isStr())
        throw JSONRPCError(RPC_TYPE_ERROR, "Invalid Treasure join signatures or timestamp.");
    const std::string id = params[0].get_str();
    const std::string network = params[1].get_str();
    const std::string sessionId = params[2].get_str();
    const std::string address = params[3].get_str();
    const std::string nonce = params[4].get_str();
    const int64_t requestTime = params[5].get_int64();
    const std::string walletSignatureText = params[6].get_str();
    const std::string sessionSignatureText = params[7].get_str();
    if (id.size() > 64 || network.size() > 16 || sessionId.size() != 64 ||
        address.size() > 128 || nonce.size() != 64 ||
        walletSignatureText.size() > 128 || sessionSignatureText.size() > 128 ||
        id.size() + network.size() + sessionId.size() + address.size() + nonce.size() +
            walletSignatureText.size() + sessionSignatureText.size() + 32 > MAX_CLAIM_BYTES)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Treasure join request exceeds size limits.");
    bool invalidWalletBase64 = false, invalidSessionBase64 = false;
    const std::vector<unsigned char> walletSignature =
        DecodeBase64(walletSignatureText.c_str(), &invalidWalletBase64);
    const std::vector<unsigned char> sessionSignature =
        DecodeBase64(sessionSignatureText.c_str(), &invalidSessionBase64);
    if (invalidWalletBase64 || invalidSessionBase64 ||
        walletSignature.size() != 65 || sessionSignature.size() != 65 ||
        EncodeBase64(&walletSignature[0], walletSignature.size()) != walletSignatureText ||
        EncodeBase64(&sessionSignature[0], sessionSignature.size()) != sessionSignatureText)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Malformed Treasure join signature.");

    std::string error;
    if (!Manager().JoinTreasure(pwalletMain, id, network, sessionId, address, nonce,
        requestTime, walletSignature, sessionSignature,
        RPCServer::GetCurrentClientAddress(), CurrentChainHeight(), error))
        throw JSONRPCError(RPC_WALLET_ERROR, error);
    UniValue result(UniValue::VOBJ);
    result.push_back(Pair("treasure_id", id));
    result.push_back(Pair("status", "joined"));
    return result;
}

static UniValue TreasureStatusRPC(const UniValue& params, bool fHelp)
{
    if (fHelp || params.size() != 1 || !params[0].isStr())
        throw std::runtime_error("treasurestatus \"id\"\nReturn public Treasure status without hidden coordinates.");
    if (!IsServerEnabled() || !Explore::IsEnabled())
        throw JSONRPCError(RPC_METHOD_NOT_FOUND, "Treasure RPC is disabled on this network or by configuration.");
    StoredTreasure treasure;
    std::string error;
    if (!Manager().GetTreasureStatus(pwalletMain, params[0].get_str(),
                                    CurrentChainHeight(),
                                    RPCServer::GetCurrentClientAddress(),
                                    treasure, error))
        throw JSONRPCError(RPC_DATABASE_ERROR, error);
    return TreasureStatusObject(treasure, CurrentChainHeight(), error);
}

void RegisterRPCCommands(CRPCTable& table)
{
    if (!IsServerEnabled())
        return;
    static const CRPCCommand commands[] = {
        { "faucet", "faucetinfo", &FaucetInfoRPC, true },
        { "faucet", "faucetclaim", &FaucetClaimRPC, true },
        { "faucet", "treasurecreate", &TreasureCreateRPC, true },
        { "faucet", "treasurelist", &TreasureListRPC, true },
        { "faucet", "treasurerevoke", &TreasureRevokeRPC, true },
        { "faucet", "treasuresensor", &TreasureSensorRPC, true },
        { "faucet", "treasurejoin", &TreasureJoinRPC, true },
        { "faucet", "treasurestatus", &TreasureStatusRPC, true }
    };
    for (unsigned int i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i)
        table.appendCommand(commands[i].name, &commands[i]);
}
}
