#pragma once

// Select a single OS backend. Detect cross-compiled VxWorks targets first.
#if defined(__VXWORKS__) || defined(__vxworks)
#define LAT_PLATFORM_VXWORKS 1
#elif defined(_WIN32)
#define LAT_PLATFORM_WINDOWS 1
#elif defined(__linux__)
#define LAT_PLATFORM_LINUX 1
#elif defined(__APPLE__)
#define LAT_PLATFORM_APPLE 1
#endif
