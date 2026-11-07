// POSIX entry points devkitPPC declares but does not implement.
//
// The companion to pthread_compat_wiiu.cpp, and written to the same rule:
// newlib's headers declare these, so every call site compiles, but no object
// in libc/libsysbase defines them, so the link fails. Only the ones the full
// engine actually references are here, each with the reason its answer is the
// honest one rather than a placeholder.
//
// None of these is a stub standing in for work that ought to be done later.
// Every one of them names a host-OS facility the Wii U genuinely does not
// have (process signals, a user database, per-process resource accounting),
// and in every case Valve's caller already handles the "not available"
// answer, because these are the same paths a dedicated server or a stripped
// console build takes upstream.

#include <cerrno>
#include <malloc.h>
#include <pwd.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <unistd.h>

extern "C" {

// tier0/platform_posix.cpp's watchdog timer: Plat_BeginWatchdogTimer arms
// signal(SIGALRM) + alarm(nSecs) so that a hung frame trips a handler, and
// Plat_EndWatchdogTimer disarms it with alarm(0). Cafe OS has no signal
// delivery at all - newlib's signal() here is a no-op that records the
// handler and nothing ever raises SIGALRM - so an alarm that expired could
// not call anything regardless.
//
// Returning 0 is what POSIX specifies for "no alarm was previously
// scheduled", which is always true here, so the disarm path reads correctly
// too. The watchdog silently never fires; it exists to catch hangs in a
// shipping PC build and is not a correctness dependency of anything.
unsigned alarm(unsigned /*seconds*/)
{
	return 0;
}

// engine/host_phonehome.cpp asks getpwuid(getuid()) for the local account
// name, to label the machine in Valve's internal usage telemetry. There is no
// user database on this console: every title runs as the one system account,
// and the closest thing to an identity - the Mii/NNID - is not a POSIX uid
// and is not something a port should be volunteering anywhere.
//
// 0 is the conventional "no meaningful uid" answer and is what getpwuid below
// is written to expect.
uid_t getuid(void)
{
	return 0;
}

// The other half of that call. Valve's caller is guarded - `if ( pass )`,
// falling back to the string "???" - so returning NULL would be correct and
// is what a missing user database should produce. It returns a real record
// instead for one reason: the caller copies pass->pw_name straight into a
// fixed buffer, and a named answer that is obviously not a person is easier
// to recognise in a log than the generic fallback. Everything else in the
// structure is zeroed, including the shell and home directory, which nothing
// in this engine reads.
struct passwd *getpwuid(uid_t uid)
{
	static char s_name[] = "wiiu";
	static char s_empty[] = "";
	static struct passwd s_pw = []() {
		struct passwd pw;
		memset( &pw, 0, sizeof( pw ) );
		pw.pw_name = s_name;
		pw.pw_passwd = s_empty;
		pw.pw_gecos = s_empty;
		pw.pw_dir = s_empty;
		pw.pw_shell = s_empty;
		return pw;
	}();

	if ( uid != 0 )
		return NULL;

	s_pw.pw_name = s_name;
	return &s_pw;
}

// engine/baseserver.cpp's CPU-usage stat samples getrusage(RUSAGE_SELF) once
// a second and reports the delta as the server's CPU percentage. Cafe OS
// exposes no per-process accounting of that kind; OSGetTime-based sampling
// would measure wall clock, not CPU time, and reporting wall clock as CPU
// usage is worse than reporting nothing.
//
// Failing is the supported answer: the call site is `if ( getrusage(...) == 0
// )`, so a non-zero return skips the whole computation and leaves the stat at
// its last value. errno is set the way newlib's own unimplemented syscalls
// set it.
int getrusage(int /*who*/, struct rusage *usage)
{
	if ( usage )
		memset( usage, 0, sizeof( *usage ) );
	errno = ENOSYS;
	return -1;
}

// public/XUnzip.cpp stamps an extracted file with the modification time
// recorded in the zip's central directory, through futimes on the still-open
// descriptor. devkitPPC declares it (sys/time.h:421) but libsysbase's file
// layer has no timestamp-setting hook behind it.
//
// Reporting success rather than failure is deliberate and is the one place
// here where the two differ in behaviour: TUnzip::Unzip treats a futimes
// failure as a failed extraction and unwinds the file it just wrote
// correctly. The content is what the caller wanted; only the mtime is
// unavailable, and no Source code reads the mtime of a file it just
// unpacked.
int futimes(int /*fd*/, const struct timeval /*tv*/[2])
{
	return 0;
}

// getcwd, without the devoptab prefix. Linked with -Wl,--wrap=getcwd (the one
// hl2u link flag this file needs), so every call in the image lands here.
//
// libsysbase answers with the device name attached: after
// chdir("/vol/external01/wiiu/hl2u") the string is
// "fs:/vol/external01/wiiu/hl2u". Source's POSIX path code (V_IsAbsolutePath,
// V_MakeAbsolutePath, CBaseFileSystem's own absolutisation) only treats a
// leading '/' as absolute, so it takes the whole string for a relative path
// and prepends the cwd again: "fs:/vol/external01/fs:/vol/external01/...".
// That is the whole of the gameui CONFIG-path bug (CGameUI::Start builds
// "<getcwd>/platform/config") and the first reason FileSystem_LoadSearchPaths
// mounted nothing (docs/ENGINE_BRINGUP.md section 9.10).
//
// Measured under Cemu: open()/fopen() take "/vol/external01/..." and the
// "fs:/vol/external01/..." spelling alike, and chdir() takes either, so the
// prefix carries no information the filesystem needs; the unprefixed form is
// valid wherever the prefixed one was. Nothing else about getcwd changes,
// including a null buffer (malloc'd by the real one) and the error returns.
extern "C" char *__real_getcwd(char *buf, size_t size);

extern "C" char *__wrap_getcwd(char *buf, size_t size)
{
	char *pszCwd = __real_getcwd(buf, size);
	if (!pszCwd)
		return pszCwd;

	// "<device>:/path" - scan only up to the first '/' or ':' so an already
	// unprefixed "/vol/..." path stops at byte 0 instead of walking the full
	// string twice with strchr().
	const char *p = pszCwd;
	while (*p && *p != ':' && *p != '/')
		++p;

	if (*p == ':')
	{
		const char *pszSlash = strchr(p + 1, '/');
		if (pszSlash == p + 1)
			memmove(pszCwd, pszSlash, strlen(pszSlash) + 1);
		else if (pszSlash)
			memmove(pszCwd, p + 1, strlen(p + 1) + 1);
	}

	return pszCwd;
}

// realloc, without newlib's inline small-block copy. Linked with
// -Wl,--wrap=realloc, so every realloc() call in the image lands here: the
// engine's (CStdMemAlloc::Realloc, which CUtlMemory::Grow uses), freetype's,
// libpng's. newlib's own internal growth calls go to _realloc_r directly and
// are not covered.
//
// This works around a Cemu bug, not a bug in newlib or in the guest code.
// When newlib's _realloc_r has to move a block it copies the old contents
// with an unrolled word loop (MALLOC_COPY). For an old chunk of 40 bytes (a
// 29..36-byte request; a CUtlVector of pointers at 8 elements is exactly
// this) the copy is 36 bytes, and the code picks the 9-word arm with a
// `beq cr0` whose cr0 was set by `cmplwi r5,36` two cr7 branches earlier.
// Under Cemu 2.6's PPC recompiler that branch is not taken, so only 7 words
// (28 bytes) arrive and the 8th pointer is whatever the new chunk held
// before. The same image under --force-interpreter copies all 9 words. A
// probe of 3,000 moving reallocs each of 32- and 36-byte blocks lost word 7
// of every moved block once the code was recompiled (6 of 6 runs), and none
// in 6 runs under the interpreter. It is what crashed
// CBaseFileSystem::FindOrAddPathIDInfo: m_PathIDInfos grew from 8 to 16 and
// its 8th CPathIDInfo* came back as stale bytes of
// hl2_sound_vo_english_dir.vpk (0xff62725f is the bytes ff "br_").
// docs/ENGINE_BRINGUP.md section 9.12 has the measurements.
//
// So a block that grows is moved here, with memcpy, and newlib's copy is
// never reached. Everything else goes to the real realloc unchanged: a null
// pointer (malloc), a zero size, and a block whose usable size already covers
// the request (newlib shrinks by splitting the chunk in place, no copy). The
// cost is that growth never extends a block in place.
//
// Only the public names (malloc, free, malloc_usable_size, realloc) are used.
// Referencing newlib's _r entry points from here would make the linker take
// them from libwut's wut_malloc.o, a different allocator over the default
// heap, which is never initialised in this image; it hangs at startup.
void *__real_realloc(void *pOld, size_t nBytes);

void *__wrap_realloc(void *pOld, size_t nBytes)
{
	if (!pOld || nBytes == 0)
		return __real_realloc(pOld, nBytes);

	const size_t nOldUsable = malloc_usable_size(pOld);
	if (nBytes <= nOldUsable)
		return __real_realloc(pOld, nBytes);

	void *pNew = malloc(nBytes);
	if (!pNew)
		return nullptr;   // errno set by malloc; pOld untouched, as realloc

	memcpy(pNew, pOld, nOldUsable);
	free(pOld);
	return pNew;
}

} // extern "C"
