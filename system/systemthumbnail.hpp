#pragma once

#ifdef _WIN32
#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

struct SystemThumbnail
{
	uint32_t width = 0, height = 0;
	std::vector<uint32_t> pixels; // Top-down rows without padding, 0xAARRGGBB premultiplied: QImage::Format_ARGB32_Premultiplied
	bool lowQuality = false; // Served from a smaller cached size than requested: a fresh extraction may give a larger image
};

enum class ThumbnailSource {
	CacheOnly,
	CacheOrExtract // Runs the file type's thumbnail provider on a cache miss: can take hundreds of ms (video)
};

// Whether the file's type has a thumbnail provider (IThumbnailProvider or IExtractImage) this process can load.
// A provider can still produce nothing for a given file: an audio file without cover art, a shortcut to a file without a thumbnail.
[[nodiscard]] bool hasThumbnailProvider(const std::filesystem::path& path);

// The thumbnail Explorer shows for an existing file at an absolute path. Requires COM on the calling thread, in either apartment.
// Not scaled to requestedSize: the image is the cache's stored size, or the source's own size when that is smaller.
// Empty when the file has no thumbnail, or with CacheOnly when none is cached.
[[nodiscard]] std::optional<SystemThumbnail> systemThumbnail(const std::filesystem::path& path, uint32_t requestedSize, ThumbnailSource source);
#endif
