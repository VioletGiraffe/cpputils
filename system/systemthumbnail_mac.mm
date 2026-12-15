#include "systemthumbnail.hpp"
#include "../assert/advanced_assert.h"
#include "utility/on_scope_exit.hpp"

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <QuickLookThumbnailing/QuickLookThumbnailing.h>

namespace {

// Providers return various formats (measured: 8 and 16 bits per component, sRGB, Display P3, RGBA): redrawn into the one this API returns
bool readPremultipliedPixels(const CGImageRef image, SystemThumbnail& thumbnail) noexcept
{
	CGColorSpaceRef const colorSpace = ::CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
	// 0xAARRGGBB words: premultiplied ARGB, little-endian. The first row of the buffer is the image's top row.
	const uint32_t bitmapInfo = static_cast<uint32_t>(kCGImageAlphaPremultipliedFirst) | static_cast<uint32_t>(kCGBitmapByteOrder32Little);
	CGContextRef const context = ::CGBitmapContextCreate(thumbnail.pixels.data(), thumbnail.width, thumbnail.height, 8, thumbnail.width * sizeof(uint32_t), colorSpace, bitmapInfo);
	::CGColorSpaceRelease(colorSpace);
	if (!context)
		return false;

	::CGContextSetBlendMode(context, kCGBlendModeCopy);
	::CGContextDrawImage(context, ::CGRectMake(0, 0, thumbnail.width, thumbnail.height), image);
	::CGContextRelease(context);
	return true;
}

} // namespace

std::expected<SystemThumbnail, std::string> systemThumbnail(const std::filesystem::path& path, const uint32_t requestedSize, const ThumbnailSource source)
{
	assert_debug_only(path.is_absolute());

	// Quick Look generates on a cache miss even when the request is cancelled at once (measured)
	if (source == ThumbnailSource::CacheOnly)
		return std::unexpected{ std::string{ "not in the thumbnail cache: Quick Look has no cache-only lookup" } };

	@autoreleasepool
	{
		NSURL* const url = [NSURL fileURLWithFileSystemRepresentation:path.c_str() isDirectory:NO relativeToURL:nil];
		// Not Icon: Quick Look returns the type's icon in place of a failure
		QLThumbnailGenerationRequest* const request = [[QLThumbnailGenerationRequest alloc] initWithFileAtURL:url
			size:CGSizeMake(requestedSize, requestedSize) scale:1 representationTypes:QLThumbnailGenerationRequestRepresentationTypeThumbnail];

		__block CGImageRef answeredImage = nullptr;
		__block std::string answeredError;
		const dispatch_semaphore_t answer = ::dispatch_semaphore_create(0);
		[QLThumbnailGenerator.sharedGenerator generateBestRepresentationForRequest:request completionHandler:^(QLThumbnailRepresentation* representation, NSError* error) {
			if (representation)
				answeredImage = ::CGImageRetain(representation.CGImage);
			else if (const char* const description = error.localizedDescription.UTF8String)
				answeredError = description;
			::dispatch_semaphore_signal(answer);
		}];
		::dispatch_semaphore_wait(answer, DISPATCH_TIME_FOREVER);
		dispatch_release(answer);
		[request release];

		CGImageRef const image = answeredImage;
		if (!image)
			return std::unexpected{ answeredError.empty() ? std::string{ "Quick Look made no thumbnail" } : "Quick Look made no thumbnail: " + answeredError };

		EXEC_ON_SCOPE_EXIT([image] { ::CGImageRelease(image); });
		SystemThumbnail thumbnail;
		thumbnail.width = static_cast<uint32_t>(::CGImageGetWidth(image));
		thumbnail.height = static_cast<uint32_t>(::CGImageGetHeight(image));
		thumbnail.pixels.resize(static_cast<size_t>(thumbnail.width) * thumbnail.height);
		if (thumbnail.width == 0 || thumbnail.height == 0 || !readPremultipliedPixels(image, thumbnail))
			return std::unexpected{ std::string{ "unreadable thumbnail image" } };

		return thumbnail;
	}
}
