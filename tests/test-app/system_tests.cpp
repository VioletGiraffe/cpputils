#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include "3rdparty/catch2/catch.hpp"
RESTORE_COMPILER_WARNINGS

#include "system/appimage.hpp"
#include "system/cpuinfo.hpp"

#ifdef __linux__
#include "system/processfilepath.hpp"

#include <cstdlib>
#include <filesystem>
#endif

#if defined _WIN32 || defined __APPLE__
#include "system/systemthumbnail.hpp"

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

TEST_CASE("runningAppImagePath is empty outside an AppImage", "[system]")
{
	CHECK(runningAppImagePath().empty());
}

#ifdef __linux__
TEST_CASE("runningAppImagePath needs the executable inside the folder of the AppImage", "[system]")
{
	::setenv("APPIMAGE", "/apps/App.AppImage", 1);
	CHECK(runningAppImagePath().empty());

	::setenv("APPDIR", processFilePath().parent_path().c_str(), 1);
	CHECK(runningAppImagePath() == "/apps/App.AppImage");

	::setenv("APPDIR", "/usr/bin", 1);
	CHECK(runningAppImagePath().empty());

	::unsetenv("APPIMAGE");
	::unsetenv("APPDIR");
}
#endif

#if defined _WIN32 || defined __APPLE__
namespace {

constexpr int bmpWidth = 64, bmpHeight = 32;

// BITMAPFILEHEADER and BITMAPV5HEADER, little-endian like every target here
#pragma pack(push, 1)
struct BmpFileHeader {
	uint16_t type = 0x4D42; // "BM"
	uint32_t size = 0;
	uint32_t reserved = 0;
	uint32_t pixelsOffset = 0;
};
#pragma pack(pop)

struct BmpV5Header {
	uint32_t size = sizeof(BmpV5Header);
	int32_t width = 0, height = 0;
	uint16_t planes = 1, bitCount = 0;
	uint32_t compression = 0, imageSize = 0;
	int32_t xPixelsPerMeter = 0, yPixelsPerMeter = 0;
	uint32_t coloursUsed = 0, coloursImportant = 0;
	uint32_t redMask = 0, greenMask = 0, blueMask = 0, alphaMask = 0;
	uint32_t colourSpace = 0;
	int32_t endpoints[9]{};
	uint32_t gammaRed = 0, gammaGreen = 0, gammaBlue = 0;
	uint32_t intent = 0, profileOffset = 0, profileSize = 0, reserved = 0;
};

static_assert(sizeof(BmpFileHeader) == 14 && sizeof(BmpV5Header) == 124);

// A bottom-up 32 bpp BMP: the top half is topColour, the bottom half bottomColour, both 0xAARRGGBB with straight alpha.
// Without withAlpha, readers ignore the alpha byte.
void writeTwoToneBmp(const std::filesystem::path& path, const bool withAlpha, const uint32_t topColour, const uint32_t bottomColour)
{
	BmpV5Header header;
	header.width = bmpWidth;
	header.height = bmpHeight;
	header.bitCount = 32;
	header.colourSpace = 0x73524742; // LCS_sRGB, 'sRGB'
	if (withAlpha)
	{
		header.compression = 3; // BI_BITFIELDS
		header.redMask = 0x00FF0000;
		header.greenMask = 0x0000FF00;
		header.blueMask = 0x000000FF;
		header.alphaMask = 0xFF000000;
	}
	else
		header.compression = 0; // BI_RGB

	std::vector<uint32_t> pixels(static_cast<size_t>(bmpWidth) * bmpHeight);
	for (int row = 0; row < bmpHeight; ++row)
		std::fill_n(pixels.begin() + static_cast<ptrdiff_t>(row) * bmpWidth, bmpWidth, row < bmpHeight / 2 ? bottomColour : topColour);

	const uint32_t pixelBytes = static_cast<uint32_t>(pixels.size() * sizeof(uint32_t));
	BmpFileHeader fileHeader;
	fileHeader.pixelsOffset = sizeof fileHeader + sizeof header;
	fileHeader.size = fileHeader.pixelsOffset + pixelBytes;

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
	// A new path per run: Windows keys its thumbnail cache by path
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

#ifdef _WIN32
	SECTION("Cache only: nothing before an extraction, the extracted thumbnail after it")
	{
		writeTwoToneBmp(path, false, 0x00FF0000, 0x000000FF);
		CHECK(!systemThumbnail(path, 256, ThumbnailSource::CacheOnly));
		REQUIRE(systemThumbnail(path, 256, ThumbnailSource::CacheOrExtract));
		const auto cached = systemThumbnail(path, 256, ThumbnailSource::CacheOnly);
		REQUIRE(cached);
		CHECK(cached->width == bmpWidth);
		CHECK(!cached->lowQuality);
	}

	SECTION("Extracted without storing: still not cached after the extraction")
	{
		writeTwoToneBmp(path, false, 0x00FF0000, 0x000000FF);
		const auto thumbnail = systemThumbnail(path, 256, ThumbnailSource::CacheOrExtractWithoutStoring);
		REQUIRE(thumbnail);
		CHECK(thumbnail->width == bmpWidth);
		CHECK(!systemThumbnail(path, 256, ThumbnailSource::CacheOnly));
	}
#else
	SECTION("Cache only: always nothing on macOS")
	{
		writeTwoToneBmp(path, false, 0x00FF0000, 0x000000FF);
		REQUIRE(systemThumbnail(path, 256, ThumbnailSource::CacheOrExtract));
		CHECK(!systemThumbnail(path, 256, ThumbnailSource::CacheOnly));
	}
#endif

	SECTION("No file: a failure with a reason")
	{
		for (const ThumbnailSource source : { ThumbnailSource::CacheOrExtract, ThumbnailSource::CacheOrExtractWithoutStoring, ThumbnailSource::CacheOnly })
		{
			const auto thumbnail = systemThumbnail(path, 256, source);
			REQUIRE(!thumbnail);
			CHECK(!thumbnail.error().empty());
#ifdef _WIN32
			CHECK(thumbnail.error().find("0x") != std::string::npos); // The failing step's HRESULT
#endif
		}
	}
}
#endif

#ifdef _WIN32
TEST_CASE("hasThumbnailProvider", "[system]")
{
	CHECK(hasThumbnailProvider(std::filesystem::path{ L"C:\\a.bmp" }));
	CHECK(hasThumbnailProvider(std::filesystem::path{ L"C:\\.bmp" })); // The shell reads a name that is only an extension as one
	CHECK(!hasThumbnailProvider(std::filesystem::path{ L"C:\\a.cpputils-no-such-type" }));
	CHECK(!hasThumbnailProvider(std::filesystem::path{ L"C:\\no-extension" }));
}
#endif
