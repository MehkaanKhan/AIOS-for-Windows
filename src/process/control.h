// suspend, resume and priority: change the state or priority of a process.
#pragma once
#include "common/types.h"
#include "process/job_table.h"

// Only AIOS jobs may be suspended or resumed; anything else is NOT_MANAGED.
Response suspendJob(JobTable& jobs, const Request& request);
Response resumeJob(JobTable& jobs, const Request& request);

// Called when the worker stops: nobody could resume these jobs afterwards.
void resumeAllJobs(JobTable& jobs);

// priority pid=N level=idle|below|normal|above|high, confirmed like kill. Real-time is not
// offered: a busy real-time process can starve Windows' own input and disk threads.
Response setPriority(const Request& request);

// Adds or removes one suspension from every thread of a process. Returns the number of threads.
int suspendThreads(DWORD pid, bool suspend);
