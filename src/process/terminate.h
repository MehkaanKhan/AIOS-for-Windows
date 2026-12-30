// kill: terminate a process, after the guard and a confirmation.
#pragma once
#include "common/types.h"

// kill pid=N              -> CONFIRM with the process's creation time; nothing changes yet
// kill pid=N confirm=1 ctime=T -> terminates, if PID N is still the process created at T
Response killProcess(const Request& request);
