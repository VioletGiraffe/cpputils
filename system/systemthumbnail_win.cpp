#include "systemthumbnail.hpp"
#include "shellextension.hpp"
#include "shellidlist.hpp"
#include "../assert/advanced_assert.h"
#include "utility/on_scope_exit.hpp"

#include <Windows.h>
#include <ShObjIdl.h>
#include <Shlwapi.h>
#include <thumbcache.h>
#include <wrl/client.h>

#include <algorithm>

#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shlwapi.lib")

using Microsoft::WRL::ComPtr;

namespace {

// GetObject reports a positive (bottom-up) height for thumbnails stored either way; GetDIBits converts by the actual row order
bool readTopDownPixels(const HBITMAP bitmap, SystemThumbnail& thumbnail) noexcept
{
	BITMAPINFO format{};
	format.bmiHeader.biSize = sizeof format.bmiHeader;
	format.bmiHeader.biWidth = static_cast<LONG>(thumbnail.width);
	format.bmiHeader.biHeight = -static_cast<LONG>(thumbnail.height);
	format.bmiHeader.biPlanes = 1;
	format.bmiHeader.biBitCount = 32;
	format.bmiHeader.biCompression = BI_RGB;

	const HDC dc = ::CreateCompatibleDC(nullptr);
	if (!dc)
		return false;

	const int rows = ::GetDIBits(dc, bitmap, 0, thumbnail.height, thumbnail.pixels.data(), &format, DIB_RGB_COLORS);
	::DeleteDC(dc);
	return rows == static_cast<int>(thumbnail.height);
}

void premultiply(std::vector<uint32_t>& pixels) noexcept
{
	for (uint32_t& pixel : pixels)
	{
		const uint32_t alpha = pixel >> 24;
		const auto scaled = [alpha](const uint32_t channel) { return (channel * alpha + 127) / 255; };
		pixel = (alpha << 24) | (scaled((pixel >> 16) & 0xFF) << 16) | (scaled((pixel >> 8) & 0xFF) << 8) | scaled(pixel & 0xFF);
	}
}

} // namespace

bool hasThumbnailProvider(const std::filesystem::path& path)
{
	// The shell's own extension rule: a name that is only an extension (".mp4") has one
	const wchar_t* const extension = ::PathFindExtensionW(path.c_str());
	if (*extension == L'\0')
		return false;

	// The thumbnail cache uses both interfaces: measured on fonts, which register only IExtractImage
	return inProcessShellExtension(extension, __uuidof(IThumbnailProvider)) || inProcessShellExtension(extension, __uuidof(IExtractImage));
}

std::optional<SystemThumbnail> systemThumbnail(const std::filesystem::path& path, const uint32_t requestedSize, const ThumbnailSource source)
{
	assert_debug_only(path.is_absolute());

	// Either apartment works: a thread already in one keeps it. Declared before the COM objects, so they are released first.
	const HRESULT comInitialized = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	EXEC_ON_SCOPE_EXIT([comInitialized] {
		if (SUCCEEDED(comInitialized))
			::CoUninitialize();
	});

	ComPtr<IShellItem> item;
	if (FAILED(shellItemForPath(path.c_str(), &item)))
		return std::nullopt;

	ComPtr<IThumbnailCache> cache;
	if (FAILED(::CoCreateInstance(CLSID_LocalThumbnailCache, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&cache))))
		return std::nullopt;

	// No WTS_SCALETOREQUESTEDSIZE: the caller scales with its own resampler
	const WTS_FLAGS flags = source == ThumbnailSource::CacheOnly ? WTS_INCACHEONLY
		: source == ThumbnailSource::CacheOrExtractWithoutStoring ? WTS_EXTRACT | WTS_EXTRACTDONOTCACHE
		: WTS_EXTRACT;
	ComPtr<ISharedBitmap> shared;
	WTS_CACHEFLAGS cacheFlags = WTS_DEFAULT;
	if (FAILED(cache->GetThumbnail(item.Get(), requestedSize, flags, &shared, &cacheFlags, nullptr)))
		return std::nullopt;

	WTS_ALPHATYPE alphaType = WTSAT_UNKNOWN;
	HBITMAP bitmap = nullptr; // Owned by shared
	BITMAP bitmapInfo{};
	if (FAILED(shared->GetFormat(&alphaType)) || FAILED(shared->GetSharedBitmap(&bitmap)) || !::GetObjectW(bitmap, sizeof bitmapInfo, &bitmapInfo)
		|| bitmapInfo.bmWidth <= 0 || bitmapInfo.bmHeight <= 0)
		return std::nullopt;

	SystemThumbnail thumbnail;
	thumbnail.width = static_cast<uint32_t>(bitmapInfo.bmWidth);
	thumbnail.height = static_cast<uint32_t>(bitmapInfo.bmHeight);
	thumbnail.pixels.resize(static_cast<size_t>(thumbnail.width) * thumbnail.height);
	thumbnail.lowQuality = (cacheFlags & WTS_LOWQUALITY) != 0;
	if (!readTopDownPixels(bitmap, thumbnail))
		return std::nullopt;

	// WTSAT_ARGB is straight alpha: measured on the photo and theme providers.
	// WTSAT_UNKNOWN is treated as having alpha unless every alpha byte is 0, which would make the image invisible.
	const bool hasAlpha = alphaType == WTSAT_ARGB
		|| (alphaType == WTSAT_UNKNOWN && std::ranges::any_of(thumbnail.pixels, [](const uint32_t pixel) { return (pixel >> 24) != 0; }));
	if (hasAlpha)
		premultiply(thumbnail.pixels);
	else
	{
		// WTSAT_RGB: the alpha channel is invalid
		for (uint32_t& pixel : thumbnail.pixels)
			pixel |= 0xFF000000u;
	}

	return thumbnail;
}
