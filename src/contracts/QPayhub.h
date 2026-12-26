using namespace QPI;

// -----------------------------------------------------------------------------------------
// QPAYHUB -- interface-compatible STUB (live-chain CONTRACT_INDEX 29).
//
// The real QPAYHUB is a large contract that ships with qubic/core v1.318.0 and is written
// against that release's qpi. This fork intentionally does NOT rebase the node onto v1.318.0,
// so the genuine contract cannot be compiled here. This stub exists only to occupy index 29 as
// a valid contract so that:
//   * QRewards (and any other contract) can route a QU fee leg to id(29) with qpi.transfer, and
//   * the test harness has something real at the index.
// On the live network, id(29) is the genuine QPAYHUB and the same plain QU transfer credits its
// fee pool. QRewards only ever transfers QU here (never calls a procedure), so an empty contract
// that simply receives QU into its balance is a faithful stand-in. Do not add real logic here.
// -----------------------------------------------------------------------------------------
struct QPAYHUB2
{
};

struct QPAYHUB : public ContractBase
{
    struct StateData
    {
        uint64 totalReceived; // QU received (for test visibility; the real contract tracks far more)
    };

    struct POST_INCOMING_TRANSFER_locals {};
    POST_INCOMING_TRANSFER_WITH_LOCALS()
    {
        if (input.amount > 0) state.mut().totalReceived += (uint64)input.amount;
    }

    REGISTER_USER_FUNCTIONS_AND_PROCEDURES()
    {
    }

    INITIALIZE()
    {
        state.mut().totalReceived = 0;
    }
};
