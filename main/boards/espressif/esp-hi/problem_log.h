#pragma once

#include <string>

// Peppe: the last problem the robot ran into (Wi-Fi, internet, server), kept in
// NVS so that it can be read after the robot has been switched off and on
// again, e.g. after a demo where it did not connect. Read it with GET /problem.
//
// Each record carries the boot it happened in, so that it is clear whether it
// is from this session or an earlier one, and the Rome time when known.
namespace problem_log {

// Counts this boot and logs the last problem, so that it also shows in GET /log.
void Init();

// Saves text as the last problem. Safe from any task. A repeat of the problem
// already saved is not written again, so retry loops do not wear the flash.
void Record(const std::string& text);

// {"boot":14,"problem":{"boot":12,"time":"29/11 18:42","text":"..."}};
// "problem" is null when nothing has been recorded.
std::string ToJson();

void Clear();

}  // namespace problem_log
