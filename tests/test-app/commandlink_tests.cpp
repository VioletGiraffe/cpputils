#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include "3rdparty/catch2/catch.hpp"
RESTORE_COMPILER_WARNINGS

#ifndef _WIN32
#include "system/commandlink.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

namespace {

struct TemporaryFolder
{
	TemporaryFolder()
	{
		std::string pattern = (std::filesystem::canonical(std::filesystem::temp_directory_path()) / "commandlink-XXXXXX").string();
		REQUIRE(::mkdtemp(pattern.data()));
		path = pattern;
	}
	~TemporaryFolder()
	{
		std::error_code ignored;
		std::filesystem::remove_all(path, ignored);
	}
	TemporaryFolder(const TemporaryFolder&) = delete;
	TemporaryFolder& operator=(const TemporaryFolder&) = delete;

	[[nodiscard]] std::filesystem::path createFile(const std::string& name) const
	{
		std::ofstream{ path / name } << name;
		return path / name;
	}

	std::filesystem::path path;
};

// Restores the variable's value when destroyed
class PathVariable
{
public:
	explicit PathVariable(const std::string& value) { ::setenv("PATH", value.c_str(), 1); }
	~PathVariable() { ::setenv("PATH", _previous.c_str(), 1); }
	PathVariable(const PathVariable&) = delete;
	PathVariable& operator=(const PathVariable&) = delete;

private:
	const std::string _previous = std::getenv("PATH");
};

} // namespace

TEST_CASE("installCommandLink creates the link and its missing folders; a second call finds it installed", "[commandlink]")
{
	const TemporaryFolder folder;
	const auto program = folder.createFile("program");
	const auto link = folder.path / "local" / "bin" / "command";

	CHECK(installCommandLink(link, program) == CommandLinkOutcome::Created);
	CHECK(std::filesystem::read_symlink(link) == program);
	CHECK(installCommandLink(link, program) == CommandLinkOutcome::AlreadyInstalled);
}

TEST_CASE("installCommandLink replaces a dangling link", "[commandlink]")
{
	const TemporaryFolder folder;
	const auto program = folder.createFile("program");
	const auto link = folder.path / "command";
	std::filesystem::create_symlink(folder.path / "missing", link);

	CHECK(installCommandLink(link, program) == CommandLinkOutcome::Created);
	CHECK(std::filesystem::read_symlink(link) == program);
}

TEST_CASE("installCommandLink keeps a link to another file and a file that is no link", "[commandlink]")
{
	const TemporaryFolder folder;
	const auto program = folder.createFile("program");
	const auto other = folder.createFile("other");
	const auto link = folder.path / "command";
	std::filesystem::create_symlink(other, link);

	const auto linkedElsewhere = installCommandLink(link, program);
	REQUIRE(!linkedElsewhere);
	CHECK(linkedElsewhere.error().reason == CommandLinkError::Reason::LinksElsewhere);
	CHECK(linkedElsewhere.error().details == other.string());
	CHECK(std::filesystem::read_symlink(link) == other);

	const auto notALink = installCommandLink(other, program);
	REQUIRE(!notALink);
	CHECK(notALink.error().reason == CommandLinkError::Reason::NotALink);
	CHECK(std::filesystem::is_regular_file(std::filesystem::symlink_status(other)));
}

TEST_CASE("installCommandLink accepts the program itself at the link's path and a link leading to it through another", "[commandlink]")
{
	const TemporaryFolder folder;
	const auto program = folder.createFile("program");
	std::filesystem::create_symlink(program, folder.path / "first");
	std::filesystem::create_symlink(folder.path / "first", folder.path / "second");

	CHECK(installCommandLink(program, program) == CommandLinkOutcome::AlreadyInstalled);
	CHECK(installCommandLink(folder.path / "second", program) == CommandLinkOutcome::AlreadyInstalled);
}

#ifndef __APPLE__ // There the system would ask for administrator credentials
TEST_CASE("installCommandLink reports a folder it may not write to", "[commandlink]")
{
	if (::geteuid() == 0)
		return; // root may write anywhere

	const TemporaryFolder folder;
	const auto program = folder.createFile("program");
	const auto locked = folder.path / "locked";
	std::filesystem::create_directory(locked);
	std::filesystem::permissions(locked, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec);

	const auto result = installCommandLink(locked / "command", program);
	REQUIRE(!result);
	CHECK(result.error().reason == CommandLinkError::Reason::SystemError);
	CHECK(!result.error().details.empty());
}
#endif

TEST_CASE("isFolderOnPath compares folders and not their spelling", "[commandlink]")
{
	const TemporaryFolder folder;
	const auto bin = folder.path / "bin";
	std::filesystem::create_directory(bin);

	{
		const PathVariable variable{ "/usr/bin::" + bin.string() + "/" };
		CHECK(isFolderOnPath(bin));
		CHECK(!isFolderOnPath(folder.path));
	}
	const PathVariable variable{ "" };
	CHECK(!isFolderOnPath(bin));
}
#endif
