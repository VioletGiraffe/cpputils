#pragma once

#include <filesystem>

// The AppImage file this process runs from. Empty when it runs from none, always so outside Linux.
[[nodiscard]] std::filesystem::path runningAppImagePath();
