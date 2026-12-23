#include "commandlink.hpp"
#ifdef __APPLE__
#include "commandlink_mac.hpp"
#endif
#include "../assert/advanced_assert.h"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <string_view>
#include <system_error>

std::filesystem::path commandLinkPath(const std::string& commandName)
{
#ifdef __APPLE__
	// /etc/paths puts it on PATH. Unlike /usr/bin, SIP does not protect it.
	return std::filesystem::path{ "/usr/local/bin" } / commandName;
#else
	// The user's folder for executables in the XDG base directory specification
	const char* const home = std::getenv("HOME");
	return std::filesystem::path{ home && *home ? home : "/" } / ".local/bin" / commandName;
#endif
}

std::expected<CommandLinkOutcome, CommandLinkError> installCommandLink(const std::filesystem::path& linkPath, const std::filesystem::path& target)
{
	using Reason = CommandLinkError::Reason;
	assert_r(linkPath.is_absolute() && target.is_absolute());

	std::error_code ignored;
	if (std::filesystem::equivalent(linkPath, target, ignored))
		return CommandLinkOutcome::AlreadyInstalled;

	std::error_code error;
	if (const std::filesystem::file_status existing = std::filesystem::symlink_status(linkPath, ignored); std::filesystem::is_symlink(existing))
	{
		// not_found alone means dangling: a target that cannot be examined has another type
		if (std::filesystem::status(linkPath, ignored).type() != std::filesystem::file_type::not_found)
			return std::unexpected{ CommandLinkError{ Reason::LinksElsewhere, std::filesystem::read_symlink(linkPath, ignored).string() } };

		std::filesystem::remove(linkPath, error);
	}
	else if (std::filesystem::exists(existing))
		return std::unexpected{ CommandLinkError{ Reason::NotALink, {} } };

	if (!error)
		std::filesystem::create_directories(linkPath.parent_path(), error);
	if (!error)
		std::filesystem::create_symlink(target, linkPath, error);
	if (!error)
		return CommandLinkOutcome::Created;

#ifdef __APPLE__
	if (error == std::errc::permission_denied || error == std::errc::operation_not_permitted)
	{
		const std::expected<CommandLinkOutcome, std::string> elevated = createLinkAsAdministrator(linkPath, target);
		if (!elevated)
			return std::unexpected{ CommandLinkError{ Reason::SystemError, elevated.error() } };
		return *elevated;
	}
#endif
	return std::unexpected{ CommandLinkError{ Reason::SystemError, error.message() } };
}

bool isFolderOnPath(const std::filesystem::path& folder)
{
	const char* const variable = std::getenv("PATH");
	std::string_view remaining{ variable ? variable : "" };
	while (!remaining.empty())
	{
		const size_t length = std::min(remaining.find(':'), remaining.size());
		std::error_code ignored;
		if (length > 0 && std::filesystem::equivalent(remaining.substr(0, length), folder, ignored))
			return true;
		remaining.remove_prefix(std::min(length + 1, remaining.size()));
	}
	return false;
}
