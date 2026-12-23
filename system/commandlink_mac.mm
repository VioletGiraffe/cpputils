#include "commandlink_mac.hpp"

#import <Foundation/Foundation.h>

#include <string_view>

namespace {

// In single quotes, for sh
std::string shellQuoted(const std::string_view text)
{
	std::string quoted{ '\'' };
	for (const char c : text)
	{
		if (c == '\'')
			quoted += "'\\''";
		else
			quoted += c;
	}
	quoted += '\'';
	return quoted;
}

std::string appleScriptQuoted(const std::string_view text)
{
	std::string quoted{ '"' };
	for (const char c : text)
	{
		if (c == '"' || c == '\\')
			quoted += '\\';
		quoted += c;
	}
	quoted += '"';
	return quoted;
}

} // namespace

std::expected<CommandLinkOutcome, std::string> createLinkAsAdministrator(const std::filesystem::path& linkPath, const std::filesystem::path& target)
{
	static constexpr NSInteger userCancelledError = -128; // userCanceledErr

	// -f: installCommandLink() may have failed to remove a dangling link
	const std::string command = "mkdir -p " + shellQuoted(linkPath.parent_path().native())
		+ " && ln -sfn " + shellQuoted(target.native()) + ' ' + shellQuoted(linkPath.native());
	const std::string source = "do shell script " + appleScriptQuoted(command) + " with administrator privileges";

	@autoreleasepool
	{
		// In-process, not through osascript: the credentials dialog names the process that asks
		NSAppleScript* const script = [[NSAppleScript alloc] initWithSource:[NSString stringWithUTF8String:source.c_str()]];
		NSDictionary* error = nil;
		const bool ran = [script executeAndReturnError:&error] != nil;
		[script release];
		if (ran)
			return CommandLinkOutcome::Created;

		if ([error[NSAppleScriptErrorNumber] integerValue] == userCancelledError)
			return CommandLinkOutcome::Cancelled;

		NSString* const message = error[NSAppleScriptErrorBriefMessage];
		return std::unexpected{ std::string{ message ? message.UTF8String : "the request for administrator rights failed" } };
	}
}
