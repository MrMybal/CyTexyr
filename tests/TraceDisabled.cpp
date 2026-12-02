#include "detail/Trace.h"

int main() {
    int evaluations = 0;
    CYTEXYR_TRACE_SCOPE(++evaluations);
    CYTEXYR_TRACE_THREAD(++evaluations);
    CYTEXYR_TRACE_ADD(nonexistentMetric, ++evaluations);
    CYTEXYR_TRACE_VALUE(nonexistentMetric, ++evaluations);
    CYTEXYR_TRACE_ERROR(++evaluations);
    return evaluations;
}
