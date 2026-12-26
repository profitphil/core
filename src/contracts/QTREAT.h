using namespace QPI;

// -----------------------------------------------------------------------------------------
// QTREAT -- interface-compatible STUB (live-chain CONTRACT_INDEX 30).
//
// The real QTREAT is a large contract that ships with qubic/core v1.318.0. This fork does NOT
// rebase the node onto v1.318.0, so the genuine contract cannot be compiled here. This stub
// exists only to occupy index 30 as a valid contract and to expose the SAME call surface that
// QRewards uses: the PUBLIC_PROCEDURE DepositDividends (registered index 1), with the exact
// v1.318.0 signature (empty input; output carries a return code). QRewards routes a QU leg of
// its dividend-revenue split to QTREAT's fund by INVOKE_OTHER_CONTRACT_PROCEDURE with the cut
// as the invocation reward; the reward is auto-credited to this contract's QU balance, exactly
// as it would be on the live network. Do not add further logic here.
// -----------------------------------------------------------------------------------------
struct QTREAT2
{
};

struct QTREAT : public ContractBase
{
    struct StateData
    {
        uint64 dividendFund; // cumulative QU received via DepositDividends (test visibility)
    };

    // --- DepositDividends: v1.318.0-compatible interface -----------------------------------
    struct DepositDividends_input
    {
    };
    struct DepositDividends_output
    {
        uint32 returnCode;
    };
    struct DepositDividends_locals
    {
    };
    PUBLIC_PROCEDURE_WITH_LOCALS(DepositDividends)
    {
        // The invocation reward (the caller's cut) is credited to SELF's balance by the kernel.
        if (qpi.invocationReward() > 0)
        {
            state.mut().dividendFund += (uint64)qpi.invocationReward();
        }
        output.returnCode = 0;
    }

    REGISTER_USER_FUNCTIONS_AND_PROCEDURES()
    {
        REGISTER_USER_PROCEDURE(DepositDividends, 1);
    }

    INITIALIZE()
    {
        state.mut().dividendFund = 0;
    }
};
