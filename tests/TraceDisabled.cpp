#include "detail/Trace.h"

// Built twice: with CYTEXYR_TRACE=0, and with CYTEXYR_TRACE left undefined and
// CYINSIGHTLIB_ENABLED=0, where the trace follows CyInsightLib.
static_assert(CYTEXYR_TRACE == 0, "the trace must be off in this test");

int main() {
    int evaluations = 0;
    CYTEXYR_TRACE_SCOPE(++evaluations);
    CYTEXYR_TRACE_THREAD(++evaluations);
    CYTEXYR_TRACE_ADD(nonexistentMetric, ++evaluations);
    CYTEXYR_TRACE_VALUE(nonexistentMetric, ++evaluations);
    CYTEXYR_TRACE_ERROR(++evaluations);
    return evaluations;
}
