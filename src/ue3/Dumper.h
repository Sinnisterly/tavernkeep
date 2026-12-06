#pragma once
#include <string>

namespace UE3::Dumper {
// Writes classes.txt (every class with its properties and functions) and rpcs.txt
// (every network function) into folder. Returns false if the folder can't be written.
bool Run(const std::wstring& folder);
}  // namespace UE3::Dumper
