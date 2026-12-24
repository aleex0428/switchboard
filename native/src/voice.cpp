#include "voice.hpp"

#include <cstdint>
#include <cstdio>

namespace sw {

std::string clip_path(std::string_view spoken)
{
    uint64_t h = 0xcbf29ce484222325ull;
    for (const char ch : spoken) h = (h ^ (unsigned char)ch) * 0x100000001b3ull;
    char b[40];
    std::snprintf(b, sizeof b, "audio/%016llx.wav", (unsigned long long)h);
    return b;
}

} // namespace sw
