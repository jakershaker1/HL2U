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
constexpr uint32_t kMaxKeys = 128;

struct KeySlot
{
	// Odd values mean the key is currently allocated; even values (including
	// the initial zero in .bss) mean free. Incrementing on both create and
	// delete gives every key lifetime a distinct odd generation so a deleted
	// and re-allocated key never sees stale thread-local values from an
	// earlier lifetime without needing to walk other threads' tables.
	uint32_t generation;
	void (*destructor)(void *);
};

struct ThreadTlsEntry
{
	void *value;
	uint32_t generation;
};

// Reached from static initializers, so this must be usable before any of
// our own init code runs. Zero-initialized .bss plus an uninterruptible
// spinlock (which OSInitSpinLock only clears) satisfies that: the lock is
// valid in its zeroed state.
KeySlot g_keys[kMaxKeys];
uint32_t g_nextKeyHint;
OSSpinLock g_keyLock;

ThreadTlsEntry *CurrentThreadEntries(bool createIfMissing)
{
	ThreadTlsEntry *entries = static_cast<ThreadTlsEntry *>(OSGetThreadSpecific(kKeyTableSlot));
	if (!entries && createIfMissing)
	{
		entries = static_cast<ThreadTlsEntry *>(calloc(kMaxKeys, sizeof(ThreadTlsEntry)));
		if (entries)
			OSSetThreadSpecific(kKeyTableSlot, entries);
	}
	return entries;
}

uint32_t NextOddGeneration(uint32_t currentEven)
{
	uint32_t next = currentEven + 1u;
	if ((next & 1u) == 0u)
		++next;
	return next;
}

} // namespace

extern "C" {

// pthread_key_create() has already rejected a null key by this point.
int __syscall_tls_create(pthread_key_t *key, void (*destructor)(void *))
{
	OSUninterruptibleSpinLock_Acquire(&g_keyLock);

	const uint32_t start = g_nextKeyHint;
	for (uint32_t offset = 0; offset < kMaxKeys; ++offset)
	{
		const uint32_t i = (start + offset) & (kMaxKeys - 1);
		const uint32_t gen = __atomic_load_n(&g_keys[i].generation, __ATOMIC_RELAXED);
		if ((gen & 1u) == 0u)
		{
			const uint32_t newGen = NextOddGeneration(gen);
			g_keys[i].destructor = destructor;
			__atomic_store_n(&g_keys[i].generation, newGen, __ATOMIC_RELEASE);
			g_nextKeyHint = (i + 1u) & (kMaxKeys - 1);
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
	const uint32_t gen = __atomic_load_n(&g_keys[key].generation, __ATOMIC_RELAXED);
	if ((gen & 1u) == 0u)
	{
		OSUninterruptibleSpinLock_Release(&g_keyLock);
		return EINVAL;
	}
	__atomic_store_n(&g_keys[key].generation, gen + 1u, __ATOMIC_RELEASE);
	g_keys[key].destructor = nullptr;
	g_nextKeyHint = key;
	OSUninterruptibleSpinLock_Release(&g_keyLock);
	return 0;
}

int __syscall_tls_set(pthread_key_t key, const void *value)
{
	if (key >= kMaxKeys)
		return EINVAL;

	const uint32_t gen = __atomic_load_n(&g_keys[key].generation, __ATOMIC_ACQUIRE);
	if ((gen & 1u) == 0u)
		return EINVAL;

	// Avoid allocating a per-thread table when clearing a slot to NULL on a
	// thread that has never stored a non-null TLS value.
	ThreadTlsEntry *entries = CurrentThreadEntries(value != nullptr);
	if (!entries)
		return value ? ENOMEM : 0;

	entries[key].value = const_cast<void *>(value);
	entries[key].generation = gen;
	return 0;
}

void *__syscall_tls_get(pthread_key_t key)
{
	if (key >= kMaxKeys)
		return nullptr;

	ThreadTlsEntry *entries = CurrentThreadEntries(false);
	if (!entries)
		return nullptr;

	const uint32_t gen = __atomic_load_n(&g_keys[key].generation, __ATOMIC_ACQUIRE);
	if ((gen & 1u) == 0u || entries[key].generation != gen)
		return nullptr;

	return entries[key].value;
}

} // extern "C"
