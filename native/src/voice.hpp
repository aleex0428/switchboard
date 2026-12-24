// The engineer's voice: the audio file of each thing he says. Pure C++.
#pragma once
#include <string>
#include <string_view>

namespace sw {

// "audio/<FNV-1a, 64 bits, in 16 hex digits>.wav" of the exact words: a line that changes asks for another file, so a
// clip never says something else than its text. tools/voz_sb.py makes the files with the same rule.
std::string clip_path(std::string_view spoken);

} // namespace sw
