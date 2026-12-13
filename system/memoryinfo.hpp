#pragma once

#include <cstdint>

// The physical memory available to the OS, in bytes
// 0 on failure
[[nodiscard]] uint64_t physicalMemoryBytes();
