#include "memoryinfo.hpp"
#include "../assert/advanced_assert.h"

#ifdef _WIN32
#include <Windows.h>
#elif defined __APPLE__
#include <sys/sysctl.h>
#else
#include <unistd.h>
#endif

#ifdef _WIN32
uint64_t physicalMemoryBytes()
{
	MEMORYSTATUSEX status{};
	status.dwLength = sizeof(status);
	assert_and_return_message_r(::GlobalMemoryStatusEx(&status) != 0, "GlobalMemoryStatusEx failed", 0);

	return status.ullTotalPhys;
}
#elif defined __APPLE__
uint64_t physicalMemoryBytes()
{
	uint64_t bytes = 0;
	size_t size = sizeof(bytes);
	assert_and_return_message_r(::sysctlbyname("hw.memsize", &bytes, &size, nullptr, 0) == 0, "sysctlbyname failed", 0);

	return bytes;
}
#else
uint64_t physicalMemoryBytes()
{
	const long pages = ::sysconf(_SC_PHYS_PAGES);
	const long pageSize = ::sysconf(_SC_PAGE_SIZE);
	assert_and_return_message_r(pages > 0 && pageSize > 0, "sysconf failed", 0);

	return static_cast<uint64_t>(pages) * static_cast<uint64_t>(pageSize);
}
#endif
