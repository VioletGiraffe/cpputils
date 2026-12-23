#pragma once

#include "commandlink.hpp"

// Creates linkPath and its folder as root, replacing a link already there. Blocks until the user closes the system's credentials dialog.
// Main thread only. The error is the system's message.
[[nodiscard]] std::expected<CommandLinkOutcome, std::string> createLinkAsAdministrator(const std::filesystem::path& linkPath, const std::filesystem::path& target);
