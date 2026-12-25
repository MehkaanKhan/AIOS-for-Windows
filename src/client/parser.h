#pragma once
#include "common/types.h"

#include <string>
#include <vector>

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

// The two steps of parseCommand. Single-command mode uses the second one directly,
// because Windows has already split the command line into words.
bool tokenize(const std::string& line, std::vector<std::string>& words, std::string& error);
bool parseWords(const std::vector<std::string>& words, Request& request, std::string& error);

// Every command with its usage, for the help command.
std::string helpText();
