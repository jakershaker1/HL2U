//=============================================================================
// Minimal <sys/mount.h> stand-in for CafeOS / newlib.
//
// vgui2/src/system_posix.cpp includes this purely for statfs64(), which it
// uses in exactly one place - CSystem::GetFreeDiskSpace(). newlib has no
// statfs at all, and CafeOS exposes free space through FSGetFreeSpaceSize on
// an already-mounted FSClient rather than through a POSIX mount table.
//
// Reporting failure here is the honest answer: GetFreeDiskSpace treats a
// negative return as "unknown" and yields 0.0, which every caller already
// handles. Wiring this to FSGetFreeSpaceSize would mean threading an FSClient
// down into vgui for a number only the save-game UI consults, so it is
// deliberately left until something actually needs it.
//
// Placed in platform/wiiu/compat/ alongside dlfcn.h so the vendored source
// keeps compiling unmodified. Only sys/mount.h is shadowed; every other
// <sys/...> header still resolves to newlib's.
//=============================================================================

#pragma once

#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

struct statfs
{
    long f_bsize;   // filesystem block size
    long f_blocks;  // total blocks
    long f_bfree;   // free blocks
    long f_bavail;  // blocks available to non-root
};

struct statfs64
{
    long f_bsize;
    long f_blocks;
    long f_bfree;
    long f_bavail;
};

static inline int statfs(const char *path, struct statfs *buf)
{
    (void)path;
    (void)buf;
    return -1;   // "unknown"; callers fall back to 0 bytes free
}

static inline int statfs64(const char *path, struct statfs64 *buf)
{
    (void)path;
    (void)buf;
    return -1;
}

#ifdef __cplusplus
}
#endif
