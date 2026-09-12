//=============================================================================
// Minimal <sys/vfs.h> stand-in for CafeOS / newlib.
//
// On glibc this header exists only to pull in the statfs family, and that is
// exactly how the vendored source uses it: vgui2/src/system_posix.cpp takes
// the "#elif defined(LINUX)" branch and includes <sys/vfs.h> for statfs64().
// This build defines LINUX=1, so that branch is live here too.
//
// Defer to the same stand-in the OSX/BSD branch would have used.
//=============================================================================

#pragma once

#include <sys/mount.h>
