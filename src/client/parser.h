#pragma once
#include "common/types.h"

#include <string>

// Turns one line of input into a Request. Returns false and sets error if invalid.
//
// Argument names that every module relies on:
//   info, suspend, resume   pid
//   kill                    pid [yes=1]
//   priority                pid level
//   run                     program, then arg (repeated, in order)
//   top                     count sort
//   monitor                 [seconds]
//   lab, svc                name
// To confirm kill or priority, the client repeats the request with ctime and confirm=1.
bool parseCommand(const std::string& line, Request& request, std::string& error);
