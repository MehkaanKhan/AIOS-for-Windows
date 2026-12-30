// lab sched: an experiment that shows priority scheduling and starvation.
#pragma once
#include <windows.h>

#include "common/types.h"

struct SchedPhase {
    int priorityA = THREAD_PRIORITY_NORMAL;
    int priorityB = THREAD_PRIORITY_NORMAL;
    double shareA = 0;  // percent of the CPU time the two threads got together
    double shareB = 0;
};

struct SchedResult {
    bool ok = false;
    bool stopped = false;  // the worker began shutting down during the experiment
    int cpu = 0;
    DWORD ms = 0;
    SchedPhase equal;
    SchedPhase unequal;
};

// Two threads spin on the same CPU (affinity), first at equal priority, then one lower.
// Equal: the scheduler shares the CPU round-robin, about 50% each. Unequal: the higher one is
// always ready, so the lower one hardly runs: starvation.
SchedResult runSchedLab(DWORD msPerPhase, HANDLE stopEvent);
Response labSched(const Send& send, HANDLE stopEvent);
