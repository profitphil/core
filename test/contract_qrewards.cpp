#define NO_UEFI

#include "contract_testing.h"

// Tests for the QREWARDS loyalty & dividend platform (pure-snapshot model).
//
// Dividends accumulate into per-currency pots and are distributed at END_EPOCH by
// LIVE weighted holdings (read straight from the asset ledger). There is no claim
// step, no persistent reward-token balance, and no stale "ghost" positions.

static id qrUser(unsigned long long i)
{
    return id(i, i / 2 + 4, i + 10, i * 3 + 8);
}

static const id QR_ADMIN = qrUser(100);
static const id QR_ALICE = qrUser(1);
static const id QR_BOB   = qrUser(2);
static const id QR_CAROL = qrUser(3); // QREWARDS shareholder (contract shares)
static const id QR_FUND  = qrUser(5); // neutral depositor (never a pool holder)
static const uint64 QR_TOKEN = 123456789ULL; // reward-earning asset
static const uint64 QR_DOGE  = 987654321ULL; // a dividend-currency asset

class QRewardsChecker : public QREWARDS, public QREWARDS::StateData
{
public:
    uint32 numPoolsOf() const { return numPools; }
    id poolAdminOf(uint64 p) const { return poolMeta.get(p).admin; }
    uint32 poolNumAssets(uint64 p) const { return poolMeta.get(p).numAssets; }
    uint8 poolNumCurrencies(uint64 p) const { return poolMeta.get(p).numCurrencies; }
    uint8 poolActive(uint64 p) const { return poolMeta.get(p).active; }
    uint64 poolLastTotalWeight(uint64 p) const { return poolMeta.get(p).lastTotalWeight; }
    uint64 poolPot(uint64 p, uint32 k) const { return poolMeta.get(p).currencies.get(k).pot; }
    uint64 poolDistributable(uint64 p, uint32 k) const { return poolMeta.get(p).currencies.get(k).distributable; }
    uint64 pendingDivFeeQUOf() const { return pendingDivFeeQU; }
    uint64 qpayBurnPotOf() const { return qpayBurnPot; }
    uint64 qdogeBuyPotOf() const { return qdogeBuyPot; }
    uint64 qdogeUnburnedOf() const { return qdogeUnburned; }
    id devAddrOf() const { return devAddress; }
    id qpayTokenAddrOf() const { return qpayTokenDividendsAddress; }
    uint8 distributionModeOf() const { return distributionMode; }
    uint8 cycleActiveOf() const { return cycleActive; }
};

class ContractTestingQRewards : public ContractTesting
{
public:
    ContractTestingQRewards()
    {
        initEmptySpectrum();
        initEmptyUniverse();
        system.epoch = contractDescriptions[QREWARDS_CONTRACT_INDEX].constructionEpoch;
        INIT_CONTRACT(QREWARDS);
        callSystemProcedure(QREWARDS_CONTRACT_INDEX, INITIALIZE);
        INIT_CONTRACT(QX);
        callSystemProcedure(QX_CONTRACT_INDEX, INITIALIZE);
        // Interface stubs QREWARDS routes revenue to (QPAYHUB id(29), QTREAT id(30)).
        INIT_CONTRACT(QPAYHUB);
        callSystemProcedure(QPAYHUB_CONTRACT_INDEX, INITIALIZE);
        INIT_CONTRACT(QTREAT);
        callSystemProcedure(QTREAT_CONTRACT_INDEX, INITIALIZE);
        INIT_CONTRACT(QPUMP);
        callSystemProcedure(QPUMP_CONTRACT_INDEX, INITIALIZE);
    }

    QRewardsChecker* getState() { return (QRewardsChecker*)contractStates[QREWARDS_CONTRACT_INDEX]; }

    sint64 issueAsset(const id& issuer, uint64 assetName, sint64 numberOfShares)
    {
        QX::IssueAsset_input input{ assetName, numberOfShares, 0, 0 };
        QX::IssueAsset_output output;
        invokeUserProcedure(QX_CONTRACT_INDEX, 1, input, output, issuer, 1000000000ULL);
        return output.issuedNumberOfShares;
    }

    sint64 transferAsset(const id& issuer, uint64 assetName, const id& from, sint64 n, const id& to)
    {
        QX::TransferShareOwnershipAndPossession_input input;
        QX::TransferShareOwnershipAndPossession_output output;
        input.assetName = assetName; input.issuer = issuer;
        input.newOwnerAndPossessor = to; input.numberOfShares = n;
        invokeUserProcedure(QX_CONTRACT_INDEX, 2, input, output, from, 100);
        return output.transferredNumberOfShares;
    }

    sint64 grantMgmtToQRewards(const id& issuer, uint64 assetName, const id& owner, sint64 n)
    {
        QX::TransferShareManagementRights_input input;
        QX::TransferShareManagementRights_output output;
        input.asset.assetName = assetName; input.asset.issuer = issuer;
        input.newManagingContractIndex = QREWARDS_CONTRACT_INDEX;
        input.numberOfShares = n;
        invokeUserProcedure(QX_CONTRACT_INDEX, 9, input, output, owner, 0);
        return output.transferredNumberOfShares;
    }

    uint64 createPool(const id& creator, uint64 label, uint64 fee)
    {
        QREWARDS::createPool_input input{ label };
        QREWARDS::createPool_output output;
        invokeUserProcedure(QREWARDS_CONTRACT_INDEX, 1, input, output, creator, fee);
        return output.poolId;
    }

    sint32 registerAsset(const id& caller, uint64 poolId, uint64 assetName, const id& issuer, uint64 unit, uint32 weightBps, uint8 kind)
    {
        QREWARDS::registerAsset_input input{ poolId, assetName, issuer, unit, weightBps, kind };
        QREWARDS::registerAsset_output output;
        invokeUserProcedure(QREWARDS_CONTRACT_INDEX, 2, input, output, caller, 0);
        return output.returnCode;
    }

    uint32 registerAssetsBatch(const id& caller, uint64 poolId, uint32 count, const id& issuer, uint64 unit)
    {
        QREWARDS::registerAssets_input input;
        memset(&input, 0, sizeof(input));
        input.poolId = poolId; input.count = count;
        for (uint32 i = 0; i < count; i++)
        {
            QREWARDS::AssetSpec s;
            s.assetName = QR_TOKEN; s.issuer = issuer; s.unit = unit; s.weightBps = 10000; s.kind = 0;
            input.specs.set(i, s);
        }
        QREWARDS::registerAssets_output output;
        invokeUserProcedure(QREWARDS_CONTRACT_INDEX, 10, input, output, caller, 0);
        return output.added;
    }

    sint32 addDivCurrency(const id& caller, uint64 poolId, uint64 assetName, const id& issuer)
    {
        QREWARDS::addDividendCurrency_input input{ poolId, assetName, issuer };
        QREWARDS::addDividendCurrency_output output;
        invokeUserProcedure(QREWARDS_CONTRACT_INDEX, 11, input, output, caller, 0);
        return output.returnCode;
    }

    void depositQU(const id& caller, uint64 poolId, uint64 amount)
    {
        QREWARDS::depositDividend_input input{ poolId, 0, 0 };
        QREWARDS::depositDividend_output output;
        invokeUserProcedure(QREWARDS_CONTRACT_INDEX, 6, input, output, caller, amount);
    }

    QREWARDS::BuyAndBurnQpay_output buyAndBurnQpay(const id& caller, uint64 reward)
    {
        QREWARDS::BuyAndBurnQpay_input input{};
        QREWARDS::BuyAndBurnQpay_output output;
        invokeUserProcedure(QREWARDS_CONTRACT_INDEX, 21, input, output, caller, reward);
        return output;
    }

    sint32 depositAsset(const id& caller, uint64 poolId, uint32 currencyIndex, uint64 amount)
    {
        QREWARDS::depositDividend_input input{ poolId, currencyIndex, amount };
        QREWARDS::depositDividend_output output;
        invokeUserProcedure(QREWARDS_CONTRACT_INDEX, 6, input, output, caller, 0);
        return output.returnCode;
    }

    sint32 setPlatformParams(const id& caller, uint64 createFee)
    {
        QREWARDS::setPlatformParams_input input{ createFee };
        QREWARDS::setPlatformParams_output output;
        invokeUserProcedure(QREWARDS_CONTRACT_INDEX, 8, input, output, caller, 0);
        return output.returnCode;
    }

    sint32 setFundingRoute(const id& caller, uint64 poolId, bit clear)
    {
        QREWARDS::setFundingRoute_input input{ poolId, clear };
        QREWARDS::setFundingRoute_output output;
        invokeUserProcedure(QREWARDS_CONTRACT_INDEX, 12, input, output, caller, 0);
        return output.returnCode;
    }

    sint32 setExcluded(const id& caller, uint64 poolId, const id& address, bit excluded)
    {
        QREWARDS::setExcludedAddress_input input{ poolId, address, excluded };
        QREWARDS::setExcludedAddress_output output;
        invokeUserProcedure(QREWARDS_CONTRACT_INDEX, 13, input, output, caller, 0);
        return output.returnCode;
    }

    sint32 setTargetMode(const id& caller, uint64 poolId, uint8 mode)
    {
        QREWARDS::setTargetMode_input input{ poolId, mode };
        QREWARDS::setTargetMode_output output;
        invokeUserProcedure(QREWARDS_CONTRACT_INDEX, 15, input, output, caller, 0);
        return output.returnCode;
    }

    sint32 addRecipients(const id& caller, uint64 poolId, uint32 count,
                         const id* ws, const uint64* weights, uint32& added)
    {
        QREWARDS::addRecipients_input input;
        memset(&input, 0, sizeof(input));
        input.poolId = poolId; input.count = count;
        for (uint32 i = 0; i < count; i++) { input.wallets.set(i, ws[i]); input.weights.set(i, weights[i]); }
        QREWARDS::addRecipients_output output;
        invokeUserProcedure(QREWARDS_CONTRACT_INDEX, 16, input, output, caller, 0);
        added = output.added;
        return output.returnCode;
    }

    sint32 clearRecipients(const id& caller, uint64 poolId)
    {
        QREWARDS::clearRecipients_input input{ poolId };
        QREWARDS::clearRecipients_output output;
        invokeUserProcedure(QREWARDS_CONTRACT_INDEX, 17, input, output, caller, 0);
        return output.returnCode;
    }

    void endEpoch()
    {
        callSystemProcedure(QREWARDS_CONTRACT_INDEX, END_EPOCH);
    }

    void beginEpoch()
    {
        callSystemProcedure(QREWARDS_CONTRACT_INDEX, BEGIN_EPOCH);
    }

    void endTick()
    {
        callSystemProcedure(QREWARDS_CONTRACT_INDEX, END_TICK);
    }

    sint32 setDistributionMode(const id& caller, uint8 mode)
    {
        QREWARDS::setDistributionMode_input input{ mode };
        QREWARDS::setDistributionMode_output output;
        invokeUserProcedure(QREWARDS_CONTRACT_INDEX, 14, input, output, caller, 0);
        return output.returnCode;
    }

    // platformOwner is hardcoded in INITIALIZE (no bootstrap), so tests set it directly.
    void becomeOwner() { getState()->platformOwner = QR_ADMIN; }

    // Enable streamed mode (owner = QR_ADMIN) with a given batch size. The 24h delay is fixed in
    // the contract, so streamed tests advance system.tick past it to trigger a cycle.
    void enableStreamed(uint32 batchSize)
    {
        becomeOwner();
        EXPECT_EQ(setDistributionMode(QR_ADMIN, QREWARDS_DIST_STREAMED), QREWARDS_SUCCESS);
        getState()->streamBatchSize = batchSize;
    }

    // Simulate a plain (standard) QU transfer landing on the contract address, which the
    // kernel delivers to POST_INCOMING_TRANSFER. (invokeUserProcedure only ever fires the
    // procedureTransaction type, which the funding-route path ignores.)
    void simulateIncomingTransfer(const id& from, sint64 amount)
    {
        increaseEnergy(id(QREWARDS_CONTRACT_INDEX, 0, 0, 0), amount);
        QpiContextSystemProcedureCall qpiContext(QREWARDS_CONTRACT_INDEX, POST_INCOMING_TRANSFER);
        QPI::PostIncomingTransfer_input input{ from, amount, QPI::TransferType::standardTransaction };
        qpiContext.call(input);
    }

    uint64 previewWeight(uint64 poolId, const id& user)
    {
        QREWARDS::previewWeight_input input{ poolId, user };
        QREWARDS::previewWeight_output output;
        callFunction(QREWARDS_CONTRACT_INDEX, 8, input, output);
        return output.weight;
    }

    // Returns getPool's derived staleness view: active, stale, inactiveEpochs.
    void getPoolStale(uint64 poolId, uint8& active, uint8& stale, uint32& inactiveEpochs)
    {
        QREWARDS::getPool_input input{ poolId };
        QREWARDS::getPool_output output;
        callFunction(QREWARDS_CONTRACT_INDEX, 1, input, output);
        active = output.active;
        stale = output.stale;
        inactiveEpochs = output.inactiveEpochs;
    }

    uint64 getPoolPot(uint64 poolId, uint32 k, uint64& lastTotalWeight)
    {
        QREWARDS::getPool_input input{ poolId };
        QREWARDS::getPool_output output;
        callFunction(QREWARDS_CONTRACT_INDEX, 1, input, output);
        lastTotalWeight = output.lastTotalWeight;
        return output.currencyPot.get(k);
    }

    uint32 getAllPoolAssets(uint64 poolId)
    {
        QREWARDS::getAllPoolAssets_input input{ poolId };
        QREWARDS::getAllPoolAssets_output output;
        callFunction(QREWARDS_CONTRACT_INDEX, 3, input, output);
        return output.count;
    }

    uint32 getPoolsByAdmin(const id& admin, uint32 offset, uint64& first, uint32& total)
    {
        QREWARDS::getPoolsByAdmin_input input{ admin, offset };
        QREWARDS::getPoolsByAdmin_output output;
        callFunction(QREWARDS_CONTRACT_INDEX, 6, input, output);
        first = output.poolIds.get(0);
        total = output.totalMatched;
        return output.count;
    }

    bit isExcluded(uint64 poolId, const id& address)
    {
        QREWARDS::isExcluded_input input{ poolId, address };
        QREWARDS::isExcluded_output output;
        callFunction(QREWARDS_CONTRACT_INDEX, 7, input, output);
        return output.excluded;
    }

    // Sum the shares of (assetName, issuer) possessed by `holder`, across any managing contract.
    uint64 tokenBalanceOf(uint64 assetName, const id& issuer, const id& holder)
    {
        Asset asset(issuer, assetName);
        uint64 total = 0;
        for (AssetPossessionIterator iter(asset); !iter.reachedEnd(); iter.next())
        {
            if (iter.possessor() == holder)
                total += (uint64)iter.numberOfPossessedShares();
        }
        return total;
    }

    // Retained for call-site compatibility. Pools no longer have an operating fee and are never
    // paused/deactivated, so this just claims platform ownership for owner-gated setup.
    void disableOperatingFee()
    {
        becomeOwner();
    }
};

TEST(ContractQRewards, CreatePoolAndWeight)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_ALICE, 5000000000ULL);

    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    EXPECT_EQ(t.getState()->numPoolsOf(), 1u);
    EXPECT_EQ(t.getState()->poolAdminOf(pool), QR_ADMIN);

    t.issueAsset(QR_ALICE, QR_TOKEN, 50000000LL);
    EXPECT_EQ(t.registerAsset(QR_ADMIN, pool, QR_TOKEN, QR_ALICE, 1000000ULL, 10000, 0), QREWARDS_SUCCESS);

    // 50,000,000 / 1,000,000 = 50 pts -> x1.5 multiplier -> weight 75.
    EXPECT_EQ(t.previewWeight(pool, QR_ALICE), 75u);
    EXPECT_EQ(t.previewWeight(pool, QR_BOB), 0u);
}

// Pools created with more than the create fee refund the excess to the creator (there is no
// operating fee to seed), and the pool stays active forever.
TEST(ContractQRewards, CreatePoolRefundsExcessAndRunsForever)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_FUND, 5000000000ULL);

    long long adminBefore = getBalance(QR_ADMIN);
    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE + 50000ULL);
    // The 50,000 excess over the create fee is refunded to the creator.
    EXPECT_EQ(adminBefore - getBalance(QR_ADMIN), (long long)QREWARDS_DEFAULT_CREATE_FEE);

    t.depositQU(QR_FUND, pool, 10000ULL); // pot 9900 (fee 100)
    EXPECT_EQ(t.getState()->poolPot(pool, 0), 9900u);

    // Many epochs pass with no operating fee: the pool is never paused or deactivated.
    t.endEpoch(); t.endEpoch(); t.endEpoch(); t.endEpoch();
    EXPECT_EQ(t.getState()->poolActive(pool), 1);
}

// Regression: the weight multiply must not overflow uint64. With unit=1, weight=100x and a
// 2e9 holding, pts*mult*weightBps = 2e9 * 20000 * 1e6 = 4e19 > 2^64 would wrap in 64-bit math;
// the 128-bit path yields the correct 4e11.
TEST(ContractQRewards, WeightNoOverflow)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_ALICE, 5000000000ULL);

    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    t.issueAsset(QR_ALICE, QR_TOKEN, 2000000000LL); // 2e9 shares
    EXPECT_EQ(t.registerAsset(QR_ADMIN, pool, QR_TOKEN, QR_ALICE, 1ULL, 1000000u, 0), QREWARDS_SUCCESS);
    // pts = 2e9 -> x2.0 multiplier -> 2e9 * 20000 * 1e6 / 1e8 = 400,000,000,000.
    EXPECT_EQ(t.previewWeight(pool, QR_ALICE), 400000000000ULL);
}

TEST(ContractQRewards, QuDividendDistributedAtEpoch)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_ALICE, 5000000000ULL);
    increaseEnergy(QR_FUND, 5000000000ULL);

    t.disableOperatingFee();
    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    t.issueAsset(QR_ALICE, QR_TOKEN, 50000000LL);
    t.registerAsset(QR_ADMIN, pool, QR_TOKEN, QR_ALICE, 1000000ULL, 10000, 0);

    // Deposit 10,000 QU: 1% (100) fee, 9,900 into the pot; Alice (sole holder) gets it all.
    t.depositQU(QR_FUND, pool, 10000ULL);
    EXPECT_EQ(t.getState()->poolPot(pool, 0), 9900u);
    EXPECT_EQ(t.getState()->pendingDivFeeQUOf(), 100u);

    long long aliceBefore = getBalance(QR_ALICE);
    t.endEpoch();
    EXPECT_EQ(getBalance(QR_ALICE) - aliceBefore, 9900LL);
    EXPECT_EQ(t.getState()->poolPot(pool, 0), 0u);
    EXPECT_EQ(t.getState()->poolLastTotalWeight(pool), 75u);
    EXPECT_EQ(t.getState()->pendingDivFeeQUOf(), 0u); // fee flushed
}

// THE KEY TEST: holder 1 earns in epoch 1, sells, holder 2 buys, epoch 2 pays only
// holder 2 -- the same tokens are never counted twice and the seller gets nothing.
TEST(ContractQRewards, SellThenRebuyNoDoubleCount)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_ALICE, 5000000000ULL);
    increaseEnergy(QR_BOB, 5000000000ULL);
    increaseEnergy(QR_FUND, 5000000000ULL);

    t.disableOperatingFee();
    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    t.issueAsset(QR_ALICE, QR_TOKEN, 50000000LL); // Alice issues & holds all 50M
    t.registerAsset(QR_ADMIN, pool, QR_TOKEN, QR_ALICE, 1000000ULL, 10000, 0);

    // --- Epoch 1: Alice is the sole holder (weight 75). ---
    t.depositQU(QR_FUND, pool, 10000ULL); // pot 9900
    long long aliceStart = getBalance(QR_ALICE);
    long long bobStart = getBalance(QR_BOB);
    t.endEpoch();
    EXPECT_EQ(getBalance(QR_ALICE) - aliceStart, 9900LL); // Alice paid
    EXPECT_EQ(getBalance(QR_BOB) - bobStart, 0LL);

    // --- Alice sells ALL her tokens to Bob (contract is never told). ---
    EXPECT_EQ(t.transferAsset(QR_ALICE, QR_TOKEN, QR_ALICE, 50000000LL, QR_BOB), 50000000LL);
    EXPECT_EQ(t.previewWeight(pool, QR_ALICE), 0u);  // Alice now weightless
    EXPECT_EQ(t.previewWeight(pool, QR_BOB), 75u);   // Bob now has the weight

    // --- Epoch 2: deposit again. Only Bob should be paid; Alice gets nothing. ---
    t.depositQU(QR_FUND, pool, 10000ULL); // pot 9900
    long long aliceMid = getBalance(QR_ALICE);
    long long bobMid = getBalance(QR_BOB);
    t.endEpoch();

    EXPECT_EQ(getBalance(QR_BOB) - bobMid, 9900LL);   // Bob gets the FULL 9900
    EXPECT_EQ(getBalance(QR_ALICE) - aliceMid, 0LL);  // the seller gets NOTHING
    EXPECT_EQ(t.getState()->poolLastTotalWeight(pool), 75u); // not 150 -> no double count
    EXPECT_EQ(t.getState()->poolPot(pool, 0), 0u);
}

TEST(ContractQRewards, ProRataSplitBetweenHolders)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_ALICE, 5000000000ULL);
    increaseEnergy(QR_BOB, 5000000000ULL);
    increaseEnergy(QR_FUND, 5000000000ULL);

    t.disableOperatingFee();
    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    // unit 1M, weight 1x. Alice 50M -> 50 pts -> x1.5 -> 75. Bob 50M via issue too.
    t.issueAsset(QR_ALICE, QR_TOKEN, 50000000LL);
    t.registerAsset(QR_ADMIN, pool, QR_TOKEN, QR_ALICE, 1000000ULL, 10000, 0);
    // Give Bob 50M of the same asset (Alice transfers half? issue is one-issuer). Alice sends 25M to Bob.
    t.transferAsset(QR_ALICE, QR_TOKEN, QR_ALICE, 25000000LL, QR_BOB);
    // Alice now 25M -> 25 pts -> x1.25 -> weight = 25*12500/10000 = 31.
    // Bob 25M -> 25 pts -> x1.25 -> weight 31. total 62.
    EXPECT_EQ(t.previewWeight(pool, QR_ALICE), 31u);
    EXPECT_EQ(t.previewWeight(pool, QR_BOB), 31u);

    t.depositQU(QR_FUND, pool, 10000ULL); // pot 9900, total weight 62
    long long a0 = getBalance(QR_ALICE), b0 = getBalance(QR_BOB);
    t.endEpoch();
    // each gets floor(9900 * 31 / 62) = floor(4950) = 4950.
    EXPECT_EQ(getBalance(QR_ALICE) - a0, 4950LL);
    EXPECT_EQ(getBalance(QR_BOB) - b0, 4950LL);
    EXPECT_EQ(t.getState()->poolPot(pool, 0), 0u); // 9900 fully distributed
}

TEST(ContractQRewards, ExcludedHolderGetsNothing)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_ALICE, 5000000000ULL);
    increaseEnergy(QR_BOB, 5000000000ULL);
    increaseEnergy(QR_FUND, 5000000000ULL);

    t.disableOperatingFee();
    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    t.issueAsset(QR_ALICE, QR_TOKEN, 50000000LL);
    t.registerAsset(QR_ADMIN, pool, QR_TOKEN, QR_ALICE, 1000000ULL, 10000, 0);
    t.transferAsset(QR_ALICE, QR_TOKEN, QR_ALICE, 25000000LL, QR_BOB); // Alice 25M, Bob 25M

    // Exclude Bob: Alice should take the whole pot, Bob zero, and Bob must not dilute.
    EXPECT_EQ(t.setExcluded(QR_ADMIN, pool, QR_BOB, 1), QREWARDS_SUCCESS);
    EXPECT_EQ(t.isExcluded(pool, QR_BOB), 1);
    EXPECT_EQ(t.previewWeight(pool, QR_BOB), 0u);

    t.depositQU(QR_FUND, pool, 10000ULL); // pot 9900
    long long a0 = getBalance(QR_ALICE), b0 = getBalance(QR_BOB);
    t.endEpoch();
    EXPECT_EQ(getBalance(QR_ALICE) - a0, 9900LL); // Alice gets all (Bob excluded)
    EXPECT_EQ(getBalance(QR_BOB) - b0, 0LL);
    EXPECT_EQ(t.getState()->poolLastTotalWeight(pool), 31u); // only Alice's 31 counted
}

TEST(ContractQRewards, TokenDividendDistributedAtEpoch)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_ALICE, 5000000000ULL);
    increaseEnergy(QR_FUND, 5000000000ULL);

    t.disableOperatingFee();
    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    t.issueAsset(QR_ALICE, QR_TOKEN, 50000000LL);
    t.registerAsset(QR_ADMIN, pool, QR_TOKEN, QR_ALICE, 1000000ULL, 10000, 0); // Alice weight 75

    // QDOGE as currency 1, funded by QR_FUND.
    t.issueAsset(QR_FUND, QR_DOGE, 5000000LL);
    EXPECT_EQ(t.addDivCurrency(QR_ADMIN, pool, QR_DOGE, QR_FUND), QREWARDS_SUCCESS);

    // Deposit 150,000 QDOGE: 1% (1,500) token fee -> QPAY wallet (no QREWARDS shareholders
    // seeded, so the 20% shareholder leg folds to QPAY). 148,500 into the pot.
    t.grantMgmtToQRewards(QR_FUND, QR_DOGE, QR_FUND, 150000LL);
    EXPECT_EQ(t.depositAsset(QR_FUND, pool, 1, 150000ULL), QREWARDS_SUCCESS);
    EXPECT_EQ(t.getState()->poolPot(pool, 1), 148500u);
    EXPECT_EQ(t.tokenBalanceOf(QR_DOGE, QR_FUND, t.getState()->qpayTokenAddrOf()), 1500u);

    t.endEpoch();
    EXPECT_EQ(t.tokenBalanceOf(QR_DOGE, QR_FUND, QR_ALICE), 148500u); // Alice (sole holder) paid in QDOGE
    EXPECT_EQ(t.getState()->poolPot(pool, 1), 0u);
}

// Six-way split of the 1% QU dividend-fee revenue, flushed at END_EPOCH:
//   30% shareholders / 10% dev / 20% QTREAT / 18% QPAYHUB / 10% QDOGE buy-burn / 10% QPAY buy-burn,
//   with the remaining 2% (plus any leg that can't execute) burned.
// The QDOGE and QPAY legs are earmarked to carry-over pots (qdogeBuyPot / qpayBurnPot): the QDOGE
// swap runs inline only once its pot clears the threshold, and the QX QPAY buy runs separately via
// BuyAndBurnQpay. Below the threshold nothing is burned -- the pots accumulate for a later epoch.
TEST(ContractQRewards, QuDividendRevenueSixWaySplit)
{
    ContractTestingQRewards t;

    std::vector<std::pair<m256i, unsigned int>> owners = { { QR_CAROL, NUMBER_OF_COMPUTORS } };
    issueContractShares(QREWARDS_CONTRACT_INDEX, owners, false);

    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_ALICE, 5000000000ULL);
    increaseEnergy(QR_FUND, 5000000000ULL);

    const id hub = id(QPAYHUB_CONTRACT_INDEX, 0, 0, 0);   // 18% QPAYHUB leg
    const id qtreat = id(QTREAT_CONTRACT_INDEX, 0, 0, 0);  // 20% QTREAT leg
    const id dev = t.getState()->devAddrOf();              // 10% dev leg

    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    t.issueAsset(QR_ALICE, QR_TOKEN, 50000000LL);
    t.registerAsset(QR_ADMIN, pool, QR_TOKEN, QR_ALICE, 1000000ULL, 10000, 0);

    long long carolBefore = getBalance(QR_CAROL);
    long long hubBefore = getBalance(hub);
    long long qtreatBefore = getBalance(qtreat);
    long long devBefore = getBalance(dev);

    // Deposit 67,600,000 QU -> 1% fee = 676,000 accrues to pendingDivFeeQU.
    // Split of 676,000: sh=202,800 (perShare 300 x 676) / dev=67,600 / QTREAT=135,200 /
    // QPAYHUB=121,680 / QDOGE=67,600 (-> qdogeBuyPot, below swap threshold) /
    // QPAY=67,600 (-> qpayBurnPot) / burn=13,520 (just the 2% remainder).
    t.depositQU(QR_FUND, pool, 67600000ULL);
    EXPECT_EQ(t.getState()->pendingDivFeeQUOf(), 676000u);

    t.endEpoch();
    EXPECT_EQ(t.getState()->pendingDivFeeQUOf(), 0u);
    EXPECT_EQ(getBalance(QR_CAROL) - carolBefore, 202800LL); // 30% to the sole shareholder
    EXPECT_EQ(getBalance(dev) - devBefore, 67600LL);         // 10% dev wallet
    EXPECT_EQ(getBalance(qtreat) - qtreatBefore, 135200LL);  // 20% QTREAT (DepositDividends)
    EXPECT_EQ(getBalance(hub) - hubBefore, 121680LL);        // 18% QPAYHUB
    EXPECT_EQ(t.getState()->qdogeBuyPotOf(), 67600u);        // 10% QDOGE earmarked (carries over, not burned)
    EXPECT_EQ(t.getState()->qpayBurnPotOf(), 67600u);        // 10% QPAY earmarked for buy-burn
}

// BuyAndBurnQpay is a safe no-op when the pot is below the per-share ceiling and there is no
// QPAY on QX: nothing is spent/bought/burned and any reward sent with the call is refunded.
TEST(ContractQRewards, BuyAndBurnQpayNoLiquidityIsSafe)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 10000000000ULL);

    long long before = getBalance(QR_ADMIN);
    QREWARDS::BuyAndBurnQpay_output out = t.buyAndBurnQpay(QR_ADMIN, 5000ULL);
    EXPECT_EQ(out.returnCode, 0u);
    EXPECT_EQ(out.spent, 0u);
    EXPECT_EQ(out.bought, 0u);
    EXPECT_EQ(out.burned, 0u);
    EXPECT_EQ(out.potLeft, 0u);
    EXPECT_EQ(getBalance(QR_ADMIN) - before, 0LL); // reward fully refunded (no fee taken)
}

// The QDOGE leg never burns just because an epoch is small: the 10% cut accumulates in
// qdogeBuyPot across epochs until it clears the swap threshold (no QSWAP call, no burn, below it).
TEST(ContractQRewards, QdogeBuyPotCarriesOverSmallEpochs)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_ALICE, 5000000000ULL);
    increaseEnergy(QR_FUND, 500000000000ULL);

    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    t.issueAsset(QR_ALICE, QR_TOKEN, 50000000LL);
    t.registerAsset(QR_ADMIN, pool, QR_TOKEN, QR_ALICE, 1000000ULL, 10000, 0);

    // Epoch 1: fee 676,000 -> QDOGE cut 67,600 (< 1,000,000 threshold) earmarked, not burned.
    t.depositQU(QR_FUND, pool, 67600000ULL);
    t.endEpoch();
    EXPECT_EQ(t.getState()->qdogeBuyPotOf(), 67600u);
    EXPECT_EQ(t.getState()->qdogeUnburnedOf(), 0u); // still below threshold: no swap

    // Epoch 2: another 67,600 carries onto the pot -> 135,200, still nothing burned or swapped.
    t.depositQU(QR_FUND, pool, 67600000ULL);
    t.endEpoch();
    EXPECT_EQ(t.getState()->qdogeBuyPotOf(), 135200u);
    EXPECT_EQ(t.getState()->qdogeUnburnedOf(), 0u);
}

// Token dividend fee: 20% -> QREWARDS shareholders (paid in the token), 80% -> QPAY wallet.
TEST(ContractQRewards, TokenDividendFeeSplit)
{
    ContractTestingQRewards t;

    std::vector<std::pair<m256i, unsigned int>> owners = { { QR_CAROL, NUMBER_OF_COMPUTORS } };
    issueContractShares(QREWARDS_CONTRACT_INDEX, owners, false);

    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_ALICE, 5000000000ULL);
    increaseEnergy(QR_FUND, 5000000000ULL);

    t.disableOperatingFee();
    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    t.issueAsset(QR_ALICE, QR_TOKEN, 50000000LL);
    t.registerAsset(QR_ADMIN, pool, QR_TOKEN, QR_ALICE, 1000000ULL, 10000, 0);

    t.issueAsset(QR_FUND, QR_DOGE, 5000000LL);
    EXPECT_EQ(t.addDivCurrency(QR_ADMIN, pool, QR_DOGE, QR_FUND), QREWARDS_SUCCESS);

    // Deposit 1,352,000 QDOGE: 1% fee = 13,520. shareholder leg 20% = 2,704; perShare = 4;
    // distributed = 2,704 -> Carol. QPAY leg = 10,816 -> QPAY wallet. 1,338,480 into pot.
    t.grantMgmtToQRewards(QR_FUND, QR_DOGE, QR_FUND, 1352000LL);
    EXPECT_EQ(t.depositAsset(QR_FUND, pool, 1, 1352000ULL), QREWARDS_SUCCESS);
    EXPECT_EQ(t.getState()->poolPot(pool, 1), 1338480u);
    EXPECT_EQ(t.tokenBalanceOf(QR_DOGE, QR_FUND, QR_CAROL), 2704u);
    EXPECT_EQ(t.tokenBalanceOf(QR_DOGE, QR_FUND, t.getState()->qpayTokenAddrOf()), 10816u);
}

TEST(ContractQRewards, BatchRegisterAndListAssets)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_ALICE, 5000000000ULL);

    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    t.issueAsset(QR_ALICE, QR_TOKEN, 50000000LL);
    EXPECT_EQ(t.registerAssetsBatch(QR_ADMIN, pool, 3, QR_ALICE, 1000000ULL), 3u);
    EXPECT_EQ(t.getState()->poolNumAssets(pool), 3u);
    EXPECT_EQ(t.getAllPoolAssets(pool), 3u);
}

TEST(ContractQRewards, GetPoolsByAdmin)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 20000000000ULL);
    increaseEnergy(QR_ALICE, 20000000000ULL);

    t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    t.createPool(QR_ALICE, 0, QREWARDS_DEFAULT_CREATE_FEE);
    t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);

    uint64 first = 0; uint32 total = 0;
    uint32 count = t.getPoolsByAdmin(QR_ADMIN, 0, first, total);
    EXPECT_EQ(total, 2u);
    EXPECT_EQ(count, 2u);
    EXPECT_EQ(first, 0u);
}

TEST(ContractQRewards, FundingRouteCreditsPot)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_ALICE, 5000000000ULL);
    increaseEnergy(QR_FUND, 5000000000ULL);

    t.disableOperatingFee();
    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    t.issueAsset(QR_ALICE, QR_TOKEN, 50000000LL);
    t.registerAsset(QR_ADMIN, pool, QR_TOKEN, QR_ALICE, 1000000ULL, 10000, 0);

    // QR_FUND routes its plain QU transfers to this pool.
    EXPECT_EQ(t.setFundingRoute(QR_FUND, pool, 0), QREWARDS_SUCCESS);
    // A plain 20,000 QU transfer from QR_FUND -> 1% fee (200) -> 19,800 into the pot.
    t.simulateIncomingTransfer(QR_FUND, 20000LL);
    EXPECT_EQ(t.getState()->poolPot(pool, 0), 19800u);
    EXPECT_EQ(t.getState()->pendingDivFeeQUOf(), 200u);

    // An unrouted sender is ignored (no pot change).
    t.simulateIncomingTransfer(QR_ALICE, 5000LL);
    EXPECT_EQ(t.getState()->poolPot(pool, 0), 19800u);
}

// Streamed mode: END_EPOCH does NOT distribute; END_TICK pays out across the epoch.
// With a large batch the whole cycle finishes in one END_TICK.
TEST(ContractQRewards, StreamedDistributionOneTick)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_ALICE, 5000000000ULL);
    increaseEnergy(QR_FUND, 5000000000ULL);

    t.enableStreamed(100000u); // streamed, no delay, big batch
    EXPECT_EQ(t.getState()->distributionModeOf(), QREWARDS_DIST_STREAMED);

    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    t.issueAsset(QR_ALICE, QR_TOKEN, 50000000LL);
    t.registerAsset(QR_ADMIN, pool, QR_TOKEN, QR_ALICE, 1000000ULL, 10000, 0); // Alice weight 75
    t.depositQU(QR_FUND, pool, 10000ULL); // pot 9900 (fee 100)

    t.beginEpoch();
    long long a0 = getBalance(QR_ALICE);

    // END_EPOCH in streamed mode must NOT pay (distribution is END_TICK's job).
    t.endEpoch();
    EXPECT_EQ(getBalance(QR_ALICE) - a0, 0LL);
    EXPECT_EQ(t.getState()->poolPot(pool, 0), 9900u); // still pending

    // Before the ~24h delay elapses, END_TICK starts no cycle.
    t.endTick();
    EXPECT_EQ(getBalance(QR_ALICE) - a0, 0LL);
    EXPECT_EQ(t.getState()->poolPot(pool, 0), 9900u);

    // Advance past the hardcoded delay; one END_TICK (big batch) completes the cycle:
    // roll pot->distributable, pay Alice the whole 9900.
    system.tick += QREWARDS_STREAM_DELAY_TICKS;
    t.endTick();
    EXPECT_EQ(getBalance(QR_ALICE) - a0, 9900LL);
    EXPECT_EQ(t.getState()->poolPot(pool, 0), 0u);
    EXPECT_EQ(t.getState()->poolDistributable(pool, 0), 0u);
    EXPECT_EQ(t.getState()->cycleActiveOf(), 0);

    // Further END_TICKs in the same epoch are no-ops (one cycle per epoch).
    t.endTick();
    EXPECT_EQ(getBalance(QR_ALICE) - a0, 9900LL);
}

// Streamed mode with batchSize = 1: the cycle spans many END_TICKs but still pays everyone
// exactly once (resumable cursor, no double-pay).
TEST(ContractQRewards, StreamedDistributionAcrossTicks)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_ALICE, 5000000000ULL);
    increaseEnergy(QR_BOB, 5000000000ULL);
    increaseEnergy(QR_FUND, 5000000000ULL);

    t.enableStreamed(1u); // one work unit per tick

    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    t.issueAsset(QR_ALICE, QR_TOKEN, 50000000LL);
    t.registerAsset(QR_ADMIN, pool, QR_TOKEN, QR_ALICE, 1000000ULL, 10000, 0);
    t.transferAsset(QR_ALICE, QR_TOKEN, QR_ALICE, 25000000LL, QR_BOB); // Alice 25M, Bob 25M -> weight 31 each
    t.depositQU(QR_FUND, pool, 10000ULL); // pot 9900

    t.beginEpoch();
    system.tick += QREWARDS_STREAM_DELAY_TICKS; // past the ~24h delay
    long long a0 = getBalance(QR_ALICE), b0 = getBalance(QR_BOB);

    // Drive many ticks; the cycle advances one unit each and finishes within a handful.
    for (int i = 0; i < 12; i++) t.endTick();

    EXPECT_EQ(t.getState()->cycleActiveOf(), 0);
    EXPECT_EQ(getBalance(QR_ALICE) - a0, 4950LL); // floor(9900 * 31 / 62)
    EXPECT_EQ(getBalance(QR_BOB) - b0, 4950LL);
    EXPECT_EQ(t.getState()->poolPot(pool, 0), 0u);
    EXPECT_EQ(t.getState()->poolDistributable(pool, 0), 0u);
}

// List-mode pool: admin uploads a weighted recipient list; the pot is distributed pro-rata to that
// list each epoch (no assets, no holder lookup). No QU is attached per wallet -- it comes from the pot.
TEST(ContractQRewards, ListModeDistribution)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_FUND, 5000000000ULL);

    t.disableOperatingFee();
    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);

    // Switch to list mode and upload three recipients: weights 1, 1, 2 (total 4).
    EXPECT_EQ(t.setTargetMode(QR_ADMIN, pool, QREWARDS_TARGET_LIST), QREWARDS_SUCCESS);
    const id ws[3] = { QR_ALICE, QR_BOB, QR_FUND };
    const uint64 wts[3] = { 1ULL, 1ULL, 2ULL };
    uint32 added = 0;
    EXPECT_EQ(t.addRecipients(QR_ADMIN, pool, 3, ws, wts, added), QREWARDS_SUCCESS);
    EXPECT_EQ(added, 3u);

    t.depositQU(QR_FUND, pool, 10000ULL); // pot 9900
    long long a0 = getBalance(QR_ALICE), b0 = getBalance(QR_BOB), f0 = getBalance(QR_FUND);

    t.endEpoch();
    // pot 9900 over total weight 4: Alice 1/4 = 2475, Bob 1/4 = 2475, Fund 2/4 = 4950.
    EXPECT_EQ(getBalance(QR_ALICE) - a0, 2475LL);
    EXPECT_EQ(getBalance(QR_BOB) - b0, 2475LL);
    EXPECT_EQ(getBalance(QR_FUND) - f0, 4950LL);
    EXPECT_EQ(t.getState()->poolPot(pool, 0), 0u);
}

// addRecipients with weight 0 removes an entry; clearRecipients invalidates the whole list; and
// only the pool admin may manage the list.
TEST(ContractQRewards, ListModeEditAndAuth)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_FUND, 5000000000ULL);

    t.disableOperatingFee();
    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    EXPECT_EQ(t.setTargetMode(QR_ADMIN, pool, QREWARDS_TARGET_LIST), QREWARDS_SUCCESS);

    // A non-admin cannot set the mode or the list.
    uint32 added = 0;
    const id one[1] = { QR_ALICE };
    const uint64 onew[1] = { 1ULL };
    EXPECT_EQ(t.setTargetMode(QR_BOB, pool, QREWARDS_TARGET_LIST), QREWARDS_NOT_ADMIN);
    EXPECT_EQ(t.addRecipients(QR_BOB, pool, 1, one, onew, added), QREWARDS_NOT_ADMIN);
    EXPECT_EQ(t.clearRecipients(QR_BOB, pool), QREWARDS_NOT_ADMIN);

    // Equal split across Alice and Bob (weight 1 each).
    const id ws[2] = { QR_ALICE, QR_BOB };
    const uint64 wts[2] = { 1ULL, 1ULL };
    EXPECT_EQ(t.addRecipients(QR_ADMIN, pool, 2, ws, wts, added), QREWARDS_SUCCESS);
    EXPECT_EQ(added, 2u);

    // Remove Bob (weight 0); only Alice remains and takes the whole pot.
    const id bob[1] = { QR_BOB };
    const uint64 zero[1] = { 0ULL };
    EXPECT_EQ(t.addRecipients(QR_ADMIN, pool, 1, bob, zero, added), QREWARDS_SUCCESS);

    t.depositQU(QR_FUND, pool, 10000ULL); // pot 9900
    long long a0 = getBalance(QR_ALICE), b0 = getBalance(QR_BOB);
    t.endEpoch();
    EXPECT_EQ(getBalance(QR_ALICE) - a0, 9900LL); // sole recipient
    EXPECT_EQ(getBalance(QR_BOB) - b0, 0LL);      // removed
    EXPECT_EQ(t.getState()->poolPot(pool, 0), 0u);

    // clearRecipients empties the list: a later deposit has no recipients and the pot carries over.
    EXPECT_EQ(t.clearRecipients(QR_ADMIN, pool), QREWARDS_SUCCESS);
    t.depositQU(QR_FUND, pool, 10000ULL); // pot 9900
    long long a1 = getBalance(QR_ALICE);
    t.endEpoch();
    EXPECT_EQ(getBalance(QR_ALICE) - a1, 0LL);        // nobody to pay
    EXPECT_EQ(t.getState()->poolPot(pool, 0), 9900u); // pot retained
}

// -------------------------------------------------------------------------------------
// Fix 1: contracts (and NULL_ID) must never earn weight or receive a payout.
// A contract-shaped id has its upper 192 bits zero (isReservedId). It is excluded in
// holdings mode, in list mode, and in previewWeight.
// -------------------------------------------------------------------------------------

// Holdings mode + previewWeight: a contract-shaped holder is skipped, so the whole pot
// goes to the real (non-contract) holder and nothing dilutes to a contract.
TEST(ContractQRewards, ContractHolderExcludedFromWeightAndPayout)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_ALICE, 5000000000ULL);
    increaseEnergy(QR_FUND, 5000000000ULL);

    t.disableOperatingFee();
    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    t.issueAsset(QR_ALICE, QR_TOKEN, 50000000LL);
    t.registerAsset(QR_ADMIN, pool, QR_TOKEN, QR_ALICE, 1000000ULL, 10000, 0);

    // Give a contract-shaped id (upper 192 bits zero, not SELF) an equal holding.
    const id contractish = id(123, 0, 0, 0);
    t.transferAsset(QR_ALICE, QR_TOKEN, QR_ALICE, 25000000LL, contractish); // Alice 25M, contractish 25M

    EXPECT_GT(t.previewWeight(pool, QR_ALICE), 0u);
    EXPECT_EQ(t.previewWeight(pool, contractish), 0u); // excluded in previewWeight

    t.depositQU(QR_FUND, pool, 10000ULL); // pot 9900
    long long a0 = getBalance(QR_ALICE), c0 = getBalance(contractish);
    t.endEpoch();
    EXPECT_EQ(getBalance(QR_ALICE) - a0, 9900LL);   // sole eligible holder takes the whole pot
    EXPECT_EQ(getBalance(contractish) - c0, 0LL);   // contract paid nothing
    EXPECT_EQ(t.getState()->poolPot(pool, 0), 0u);
}

// List mode: a contract-shaped recipient is skipped in the snapshot.
TEST(ContractQRewards, ListModeExcludesContractRecipient)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_FUND, 5000000000ULL);

    t.disableOperatingFee();
    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    EXPECT_EQ(t.setTargetMode(QR_ADMIN, pool, QREWARDS_TARGET_LIST), QREWARDS_SUCCESS);

    const id contractish = id(77, 0, 0, 0);
    const id ws[2] = { QR_ALICE, contractish };
    const uint64 wt[2] = { 1ULL, 1ULL };
    uint32 added = 0;
    EXPECT_EQ(t.addRecipients(QR_ADMIN, pool, 2, ws, wt, added), QREWARDS_SUCCESS);

    t.depositQU(QR_FUND, pool, 10000ULL); // pot 9900
    long long a0 = getBalance(QR_ALICE), c0 = getBalance(contractish);
    t.endEpoch();
    EXPECT_EQ(getBalance(QR_ALICE) - a0, 9900LL); // Alice takes the whole pot
    EXPECT_EQ(getBalance(contractish) - c0, 0LL); // contract recipient skipped
}

// -------------------------------------------------------------------------------------
// Fix 3: streamed mode must keep `distributable` accurate and reset the cycle on a mode
// switch, so funds are never recreated or double-spent.
// -------------------------------------------------------------------------------------

// Switching streamed -> END_EPOCH mid-cycle aborts the stream; distributable reflects only
// the unpaid remainder, and the total ever paid equals the pot (no recreated funds).
TEST(ContractQRewards, ModeSwitchMidStreamNoDoublePay)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_ALICE, 5000000000ULL);
    increaseEnergy(QR_BOB, 5000000000ULL);
    increaseEnergy(QR_FUND, 5000000000ULL);

    t.enableStreamed(1u); // one holder paid per tick
    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    t.issueAsset(QR_ALICE, QR_TOKEN, 50000000LL);
    t.registerAsset(QR_ADMIN, pool, QR_TOKEN, QR_ALICE, 1000000ULL, 10000, 0);
    t.transferAsset(QR_ALICE, QR_TOKEN, QR_ALICE, 25000000LL, QR_BOB); // Alice 25M, Bob 25M -> 31 each
    t.depositQU(QR_FUND, pool, 10000ULL); // pot 9900

    t.beginEpoch();
    system.tick += QREWARDS_STREAM_DELAY_TICKS;
    long long a0 = getBalance(QR_ALICE), b0 = getBalance(QR_BOB);

    t.endTick(); // start cycle + freeze pool (roll 9900 -> distributable, snapshot)
    t.endTick(); // currency start (capture frozen amount)
    t.endTick(); // pay exactly one holder (4950)

    EXPECT_EQ((getBalance(QR_ALICE) - a0) + (getBalance(QR_BOB) - b0), 4950LL); // one holder paid
    EXPECT_EQ(t.getState()->cycleActiveOf(), 1);                               // cycle still in flight
    EXPECT_EQ(t.getState()->poolDistributable(pool, 0), 4950u);               // fix 3a: only the remainder

    EXPECT_EQ(t.setDistributionMode(QR_ADMIN, QREWARDS_DIST_END_EPOCH), QREWARDS_SUCCESS);
    EXPECT_EQ(t.getState()->cycleActiveOf(), 0); // fix 3b: cycle aborted on mode switch

    t.endEpoch(); // END_EPOCH drains the 4950 remainder; total paid == the 9900 pot
    EXPECT_EQ((getBalance(QR_ALICE) - a0) + (getBalance(QR_BOB) - b0), 9900LL);
    EXPECT_EQ(t.getState()->poolPot(pool, 0), 0u);
    EXPECT_EQ(t.getState()->poolDistributable(pool, 0), 0u);
}

// Stale-pool lifecycle: a pool with no activity (deposit or payout) for QREWARDS_STALE_EPOCHS
// epochs is flagged stale; QREWARDS_DELETE_AFTER_STALE epochs later it is deleted (tombstoned)
// and its remaining funds are refunded to the admin.
TEST(ContractQRewards, StalePoolFlaggedThenDeletedAndRefunded)
{
    ContractTestingQRewards t;
    increaseEnergy(QR_ADMIN, 10000000000ULL);
    increaseEnergy(QR_FUND, 5000000000ULL);

    uint64 pool = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    t.depositQU(QR_FUND, pool, 10000ULL); // pot 9900; deposit counts as activity this epoch
    EXPECT_EQ(t.getState()->poolPot(pool, 0), 9900u);

    uint8 active = 0, stale = 0; uint32 idle = 0;

    // Advance to exactly QREWARDS_STALE_EPOCHS idle epochs (no deposits/payouts: no registered
    // holders, so END_EPOCH distributes nothing and the pot carries).
    for (int e = 0; e < QREWARDS_STALE_EPOCHS; e++) { system.epoch++; t.endEpoch(); }
    t.getPoolStale(pool, active, stale, idle);
    EXPECT_EQ(active, 1);                         // not deleted yet
    EXPECT_EQ(stale, 1);                          // flagged stale (up for deletion)
    EXPECT_EQ(idle, (uint32)QREWARDS_STALE_EPOCHS);
    EXPECT_EQ(t.getState()->poolPot(pool, 0), 9900u); // funds still held

    // QREWARDS_DELETE_AFTER_STALE more idle epochs -> deletion + refund of the 9900 pot to admin.
    long long adminBefore = getBalance(QR_ADMIN);
    for (int e = 0; e < QREWARDS_DELETE_AFTER_STALE; e++) { system.epoch++; t.endEpoch(); }
    EXPECT_EQ(t.getState()->poolActive(pool), 0); // tombstoned (deleted)
    EXPECT_EQ(getBalance(QR_ADMIN) - adminBefore, 9900LL); // remaining pot refunded
    EXPECT_EQ(t.getState()->poolPot(pool, 0), 0u);

    // A deposit activity in the epoch keeps the clock reset: fund a fresh pool, advance fewer than
    // the stale threshold, and it stays un-stale.
    uint64 pool2 = t.createPool(QR_ADMIN, 0, QREWARDS_DEFAULT_CREATE_FEE);
    for (int e = 0; e < QREWARDS_STALE_EPOCHS - 1; e++) { system.epoch++; t.endEpoch(); }
    t.getPoolStale(pool2, active, stale, idle);
    EXPECT_EQ(stale, 0);
    EXPECT_EQ(active, 1);
}
