#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include "3rdparty/catch2/catch.hpp"
RESTORE_COMPILER_WARNINGS

#include "system/cpuinfo.hpp"

#ifdef _WIN32
#include "system/systemthumbnail.hpp"
#include "system/win_utils.hpp"

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#endif

TEST_CASE("cpuModelName", "[system]")
{
	const std::string name = cpuModelName();
	INFO(name);
	CHECK(!name.empty());
}

#ifdef _WIN32
namespace {

constexpr int bmpWidth = 64, bmpHeight = 32;

// A bottom-up 32 bpp BMP: the top half is topColour, the bottom half bottomColour, both 0xAARRGGBB with straight alpha.
// Without withAlpha, readers ignore the alpha byte.
void writeTwoToneBmp(const std::filesystem::path& path, const bool withAlpha, const uint32_t topColour, const uint32_t bottomColour)
{
	BITMAPV5HEADER header{};
	header.bV5Size = sizeof header;
	header.bV5Width = bmpWidth;
	header.bV5Height = bmpHeight;
	header.bV5Planes = 1;
	header.bV5BitCount = 32;
	header.bV5CSType = LCS_sRGB;
	if (withAlpha)
	{
		header.bV5Compression = BI_BITFIELDS;
		header.bV5RedMask = 0x00FF0000;
		header.bV5GreenMask = 0x0000FF00;
		header.bV5BlueMask = 0x000000FF;
		header.bV5AlphaMask = 0xFF000000;
	}
	else
		header.bV5Compression = BI_RGB;

	std::vector<uint32_t> pixels(static_cast<size_t>(bmpWidth) * bmpHeight);
	for (int row = 0; row < bmpHeight; ++row)
		std::fill_n(pixels.begin() + static_cast<ptrdiff_t>(row) * bmpWidth, bmpWidth, row < bmpHeight / 2 ? bottomColour : topColour);

	const uint32_t pixelBytes = static_cast<uint32_t>(pixels.size() * sizeof(uint32_t));
	BITMAPFILEHEADER fileHeader{};
	fileHeader.bfType = 0x4D42; // "BM"
	fileHeader.bfOffBits = sizeof fileHeader + sizeof header;
	fileHeader.bfSize = fileHeader.bfOffBits + pixelBytes;

	std::ofstream file{ path, std::ios::binary };
	file.write(reinterpret_cast<const char*>(&fileHeader), sizeof fileHeader);
	file.write(reinterpret_cast<const char*>(&header), sizeof header);
	file.write(reinterpret_cast<const char*>(pixels.data()), pixelBytes);
}

bool channelsNear(const uint32_t actual, const uint32_t expected)
{
	for (int shift = 0; shift < 32; shift += 8)
	{
		if (std::abs(static_cast<int>((actual >> shift) & 0xFF) - static_cast<int>((expected >> shift) & 0xFF)) > 2)
			return false;
	}
	return true;
}

} // namespace

TEST_CASE("systemThumbnail", "[system]")
{
	CO_INIT_HELPER(COINIT_MULTITHREADED);

	// A new path per run: the thumbnail cache is keyed by path
	const std::filesystem::path path = std::filesystem::temp_directory_path()
		/ ("cpputils_thumbnail_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".bmp");
	struct RemoveFile {
		const std::filesystem::path& path;
		~RemoveFile() { std::error_code ec; std::filesystem::remove(path, ec); }
	} removeFile{ path };

	SECTION("No alpha channel: top-down rows, alpha 255, not upscaled")
	{
		writeTwoToneBmp(path, false, 0x00FF0000, 0x000000FF);
		const auto thumbnail = systemThumbnail(path, 256, ThumbnailSource::CacheOrExtract);
		REQUIRE(thumbnail);
		CHECK(thumbnail->width == bmpWidth);
		CHECK(thumbnail->height == bmpHeight);
		REQUIRE(thumbnail->pixels.size() == static_cast<size_t>(bmpWidth) * bmpHeight);
		CHECK(channelsNear(thumbnail->pixels.front(), 0xFFFF0000));
		CHECK(channelsNear(thumbnail->pixels.back(), 0xFF0000FF));
	}

	SECTION("Semi-transparent: premultiplied")
	{
		writeTwoToneBmp(path, true, 0x80FF0000, 0xFF0000FF);
		const auto thumbnail = systemThumbnail(path, 256, ThumbnailSource::CacheOrExtract);
		REQUIRE(thumbnail);
		REQUIRE(!thumbnail->pixels.empty());
		CHECK(channelsNear(thumbnail->pixels.front(), 0x80800000));
		CHECK(channelsNear(thumbnail->pixels.back(), 0xFF0000FF));
	}

	SECTION("No file")
	{
		CHECK(!systemThumbnail(path, 256, ThumbnailSource::CacheOrExtract));
	}
}

TEST_CASE("hasThumbnailProvider", "[system]")
{
	CHECK(hasThumbnailProvider(std::filesystem::path{ L"C:\\a.bmp" }));
	CHECK(hasThumbnailProvider(std::filesystem::path{ L"C:\\.bmp" })); // The shell reads a name that is only an extension as one
	CHECK(!hasThumbnailProvider(std::filesystem::path{ L"C:\\a.cpputils-no-such-type" }));
	CHECK(!hasThumbnailProvider(std::filesystem::path{ L"C:\\no-extension" }));
}
#endif
