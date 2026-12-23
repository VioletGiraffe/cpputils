#pragma once

// A terminal command for the user: a symbolic link to the program, in a folder meant for PATH. Linux, FreeBSD and macOS only.
#ifndef _WIN32

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>

// Where the command's link belongs:
//   macOS - /usr/local/bin: on the default PATH, not writable by the user on every Mac
//   other - ~/.local/bin: on PATH depending on the distribution and the shell
[[nodiscard]] std::filesystem::path commandLinkPath(const std::string& commandName);

enum class CommandLinkOutcome : uint8_t {
	Created,
	AlreadyInstalled, // linkPath already leads to the target
	Cancelled // Only on macOS: the user dismissed the credentials dialog
};

struct CommandLinkError
{
	enum class Reason : uint8_t {
		NotALink, // Something other than a link is at linkPath
		LinksElsewhere, // linkPath is a link to another existing file
		SystemError
	};

	Reason reason;
	std::string details; // LinksElsewhere: the path the link holds. SystemError: the system's message. Empty for NotALink.
};

// Creates linkPath and its missing folders, pointing at target, an absolute path to an existing file. Replaces only a dangling link.
// macOS: where the user may not write, the system asks for administrator credentials. That blocks, and requires the main thread.
[[nodiscard]] std::expected<CommandLinkOutcome, CommandLinkError> installCommandLink(const std::filesystem::path& linkPath, const std::filesystem::path& target);

// Checks this process's PATH. On macOS an app started from Finder does not have the terminal's PATH.
[[nodiscard]] bool isFolderOnPath(const std::filesystem::path& folder);

#endif
