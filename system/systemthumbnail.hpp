#pragma once

// Declared on every platform: qtutils' freedesktop.org thumbnails take it too
enum class ThumbnailSource {
	CacheOnly, // Always fails on macOS: Quick Look has no lookup that does not generate on a miss
	CacheOrExtract, // Runs the file type's thumbnail provider on a cache miss, and caches the result: can take hundreds of ms (video)
	// As CacheOrExtract, but an extracted thumbnail is not cached. The same as CacheOrExtract on macOS: Quick Look has no such request.
	CacheOrExtractWithoutStoring
};

#if defined _WIN32 || defined __APPLE__
#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <vector>

struct SystemThumbnail
{
	uint32_t width = 0, height = 0;
	std::vector<uint32_t> pixels; // Top-down rows without padding, 0xAARRGGBB premultiplied: QImage::Format_ARGB32_Premultiplied
	bool lowQuality = false; // Served from a smaller cached size than requested: a fresh extraction may give a larger image. Never on macOS.
};

#ifdef _WIN32
// Whether the file's type has a thumbnail provider (IThumbnailProvider or IExtractImage) this process can load.
// A provider can still produce nothing for a given file: an audio file without cover art, a shortcut to a file without a thumbnail.
// Absent on macOS: it has no API that lists Quick Look's thumbnail providers.
[[nodiscard]] bool hasThumbnailProvider(const std::filesystem::path& path);
#endif

// The thumbnail Explorer or Finder shows for an existing file at an absolute path. Any thread; blocks, and cannot be cut short.
// The image's size, never larger than the source's own:
//   Windows - the cache's stored size, not scaled to requestedSize. The cache stores at most 2560 px: a larger request is extracted on every call.
//   macOS - scaled down to fit in requestedSize
// Fails when the file has no thumbnail, or with CacheOnly when none is cached. The error is the reason, in English, for logs:
// on Windows the failing step and its HRESULT, on macOS Quick Look's error.
// macOS: a cache hit takes a few ms, and a file type without a provider fails within a few ms (measured).
// macOS: providers also render text files, and can return a generic placeholder, such as a music note for audio without cover art.
[[nodiscard]] std::expected<SystemThumbnail, std::string> systemThumbnail(const std::filesystem::path& path, uint32_t requestedSize, ThumbnailSource source);
#endif
