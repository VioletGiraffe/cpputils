#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include "3rdparty/catch2/catch.hpp"
RESTORE_COMPILER_WARNINGS

#include "system/shellwords.hpp"

#include <string>
#include <vector>

using Words = std::vector<std::string>;

TEST_CASE("splitShellWords splits on runs of whitespace", "[splitShellWords]")
{
	CHECK(splitShellWords("  a\tb \n c  ") == Words{ "a", "b", "c" });
	CHECK(splitShellWords(std::string{}) == Words{});
	CHECK(splitShellWords("   ") == Words{});
}

TEST_CASE("splitShellWords keeps single-quoted text literal", "[splitShellWords]")
{
	CHECK(splitShellWords("'a  b' '$x\\' '\"'") == Words{ "a  b", "$x\\", "\"" });
}

TEST_CASE("splitShellWords applies backslash escapes", "[splitShellWords]")
{
	CHECK(splitShellWords("a\\ b \\' \\\\") == Words{ "a b", "'", "\\" });
	CHECK(splitShellWords("a\\\nb") == Words{ "ab" });
	// Inside double quotes only $ ` " \ are escapable
	CHECK(splitShellWords("\"\\$ \\` \\\" \\\\ \\x '\"") == Words{ "$ ` \" \\ \\x '" });
}

TEST_CASE("splitShellWords joins adjacent pieces and keeps empty quoted words", "[splitShellWords]")
{
	CHECK(splitShellWords("a'b'\"c\"d") == Words{ "abcd" });
	CHECK(splitShellWords("'' \"\"") == Words{ std::string{}, std::string{} });
}

TEST_CASE("splitShellWords passes UTF-8 through intact", "[splitShellWords]")
{
	// U+00FC quoted, escaped and bare
	CHECK(splitShellWords("'\xC3\xBC' \\\xC3\xBC \xC3\xBC") == Words{ "\xC3\xBC", "\xC3\xBC", "\xC3\xBC" });
}

TEST_CASE("splitShellWords fails on an unfinished quote or escape", "[splitShellWords]")
{
	CHECK(!splitShellWords("a 'b"));
	CHECK(!splitShellWords("a \"b"));
	CHECK(!splitShellWords("a\\"));
}
