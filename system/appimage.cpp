#include "appimage.hpp"

#ifdef __linux__
#include "processfilepath.hpp"

#include <algorithm>
#include <cstdlib>
#include <system_error>

std::filesystem::path runningAppImagePath()
{
	const char* const appImage = std::getenv("APPIMAGE");
	const char* const appDir = std::getenv("APPDIR");
	if (!appImage || !appDir)
		return {};

	// Programs started from an AppImage inherit both variables: the executable must be inside the AppImage's folder too
	std::error_code error;
	const std::filesystem::path folder = std::filesystem::canonical(appDir, error);
	if (error)
		return {};

	const std::filesystem::path executable = processFilePath();
	const bool inside = std::mismatch(folder.begin(), folder.end(), executable.begin(), executable.end()).first == folder.end();
	return inside ? std::filesystem::path{ appImage } : std::filesystem::path{};
}
#else
std::filesystem::path runningAppImagePath()
{
	return {};
}
#endif
