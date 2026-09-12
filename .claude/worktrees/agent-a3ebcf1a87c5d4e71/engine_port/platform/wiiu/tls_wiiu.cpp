// Thread-local storage backend for devkitPPC's pthreads.
//
// devkitPPC's libsysbase implements real threads on top of Cafe OS
// (pthread_create/join/mutex/cond all work), but its TLS entry points are
// stubs: pthread_key_create and pthread_setspecific return ENOSYS and
// pthread_getspecific returns NULL.
//
// Without this, tier0 dies before main(). Its g_nThreadID is a
// CThreadLocalInt whose constructor runs during static init and calls
// Error("Out of thread local storage!") when pthread_key_create fails,
// which exits the process. Cemu shows this as a coreinit.exit(1) with a
// __do_global_ctors_aux -> _GLOBAL__sub_I_g_nThreadID -> Error stack.
//
// libsysbase resolves these four functions as weak references and
// tail-calls them when present, falling back to ENOSYS when their address
// is zero, so defining them here is the intended extension point rather
// than an override — no symbol collision with the library's own pthread
// objects.
//
// Cafe OS exposes only 14 thread-specific slots (0-13; 14 and 15 are
// reserved by wut), far fewer than callers expect of pthread keys, so one
// slot holds a per-thread key table instead of mapping keys to slots.

#include <coreinit/spinlock.h>
#include <coreinit/thread.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <pthread.h>

namespace {

constexpr OSThreadSpecificID kKeyTableSlot = OS_THREAD_SPECIFIC_0;
constexpr uint32_t kMaxKeys = 64;

struct KeySlot
{
	bool inUse;
	void (*destructor)(void *);
};

// Reached from static initializers, so this must be usable before any of
// our own init code runs. Zero-initialized .bss plus an uninterruptible
// spinlock (which OSInitSpinLock only clears) satisfies that: the lock is
// valid in its zeroed state.
KeySlot g_keys[kMaxKeys];
OSSpinLock g_keyLock;

void **CurrentThreadValues(bool createIfMissing)
{
	void **values = static_cast<void **>(OSGetThreadSpecific(kKeyTableSlot));
	if (!values && createIfMissing)
	{
		values = static_cast<void **>(calloc(kMaxKeys, sizeof(void *)));
		OSSetThreadSpecific(kKeyTableSlot, values);
	}
	return values;
}

} // namespace

extern "C" {

// pthread_key_create() has already rejected a null key by this point.
int __syscall_tls_create(pthread_key_t *key, void (*destructor)(void *))
{
	OSUninterruptibleSpinLock_Acquire(&g_keyLock);

	for (uint32_t i = 0; i < kMaxKeys; ++i)
	{
		if (!g_keys[i].inUse)
		{
			g_keys[i].inUse = true;
			g_keys[i].destructor = destructor;
			*key = i;
			OSUninterruptibleSpinLock_Release(&g_keyLock);
			return 0;
		}
	}

	OSUninterruptibleSpinLock_Release(&g_keyLock);
	return EAGAIN;
}

int __syscall_tls_delete(pthread_key_t key)
{
	if (key >= kMaxKeys)
		return EINVAL;

	OSUninterruptibleSpinLock_Acquire(&g_keyLock);
	g_keys[key].inUse = false;
	g_keys[key].destructor = nullptr;
	OSUninterruptibleSpinLock_Release(&g_keyLock);
	return 0;
}

int __syscall_tls_set(pthread_key_t key, const void *value)
{
	if (key >= kMaxKeys)
		return EINVAL;

	void **values = CurrentThreadValues(true);
	if (!values)
		return ENOMEM;

	values[key] = const_cast<void *>(value);
	return 0;
}

void *__syscall_tls_get(pthread_key_t key)
{
	if (key >= kMaxKeys)
		return nullptr;

	void **values = CurrentThreadValues(false);
	return values ? values[key] : nullptr;
}

} // extern "C"
