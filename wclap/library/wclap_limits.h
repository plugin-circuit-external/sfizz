// What a WCLAP's 2 GB of memory leave for samples. FilePool.cpp keeps to it, factory.cpp tells the user what it had to leave out.
#pragma once

#include <atomic>
#include <cstdint>
#include <set>
#include <string>

namespace wclap_limits
{
/** Decoded samples, 4 bytes a value: what is loaded with the instrument, and that with the notes that play. */
constexpr uint64_t maxPreloadedBytes = 512u << 20, maxDecodedBytes = 1024u << 20;

/** Samples of the last instrument that weren't found or didn't fit. */
struct Report
{
    std::set<std::string> missing;
    int tooLarge = 0;
};
Report& report(); // main thread
} // namespace wclap_limits
