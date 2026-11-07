// pthread entry points devkitPPC declares but does not implement.
//
// devkitPPC's libsysbase provides a real pthread implementation on top of
// Cafe OS threads (see wut's __syscall_thread_*), but a few calls are
// missing. Only the ones this port actually needs are supplied here.

#include <cerrno>
#include <pthread.h>

extern "C" {

// tier0's ThreadIsThreadIdRunning() probes liveness with the standard
// pthread_kill(tid, 0) idiom, which sends no signal and only reports
// whether the thread exists.
//
// Cafe OS exposes no equivalent query: wut's thread syscalls cover
// create/join/detach/exit/self and nothing else, and there is no
// documented mapping from pthread_t back to an OSThread* that would let
// us call OSIsThreadTerminated. So the probe conservatively reports the
// thread as alive. That direction is the safe one — tier0 only uses the
// result for reporting, and joins through pthread_join, which is real.
//
// Actual signal delivery has no meaning here and is refused rather than
// silently ignored.
int pthread_kill(pthread_t tid, int sig)
{
	if (!tid)
		return ESRCH;
	if (sig < 0)
		return EINVAL;
	return sig == 0 ? 0 : ENOSYS;
}

}
