// 64-bit __sync atomics for 32-bit PowerPC (Wii U Espresso).
//
// The Espresso is a 32-bit PPC750 derivative: its load-reserved/store-
// conditional pair (lwarx/stwcx.) is 32-bit only, and the 64-bit forms
// (ldarx/stdcx.) exist solely on 64-bit PowerPC. GCC therefore cannot
// inline any 8-byte __sync/__atomic builtin and emits a libcall instead,
// which devkitPPC's libgcc does not provide for this target.
//
// tier0's threadtools.cpp needs these for its 64-bit interlocked
// operations (ThreadInterlockedAssignIf64 and friends), so they are
// implemented here the same way libatomic does on such targets: a lock
// around the read-modify-write.
//
// An uninterruptible spinlock is the right primitive rather than a mutex.
// These can be called from any context, must not block or reschedule, and
// the critical sections are a handful of instructions. Disabling
// interrupts while held also keeps them safe against a preempting thread
// on the same core, while the spinlock itself covers the other two cores.

#include <coreinit/spinlock.h>

#include <cstdint>

namespace {

constexpr uintptr_t kNumAtomic64Locks = 16;
OSSpinLock g_atomic64Locks[kNumAtomic64Locks];

// Cafe OS zero-initializes .bss, and OSInitSpinLock just clears the
// struct, so the locks are already valid before static init runs. This
// matters because these builtins can be reached from other static
// initializers, before any init function of ours would have run.
struct Atomic64LockInit
{
	Atomic64LockInit()
	{
		for (uintptr_t i = 0; i < kNumAtomic64Locks; ++i)
			OSInitSpinLock(&g_atomic64Locks[i]);
	}
};
Atomic64LockInit g_atomic64LockInit;

class ScopedAtomic64Lock
{
public:
	explicit ScopedAtomic64Lock(const volatile void *ptr)
		: m_pLock(&g_atomic64Locks[((reinterpret_cast<uintptr_t>(ptr) >> 3) ^
		                            (reinterpret_cast<uintptr_t>(ptr) >> 7)) &
		                           (kNumAtomic64Locks - 1)])
	{
		OSUninterruptibleSpinLock_Acquire(m_pLock);
	}
	~ScopedAtomic64Lock() { OSUninterruptibleSpinLock_Release(m_pLock); }

private:
	OSSpinLock *m_pLock;
};

} // namespace

extern "C" {

uint64_t __sync_val_compare_and_swap_8(volatile void *ptr, uint64_t oldval, uint64_t newval)
{
	volatile uint64_t *p = static_cast<volatile uint64_t *>(ptr);
	ScopedAtomic64Lock lock(ptr);

	const uint64_t current = *p;
	if (current == oldval)
		*p = newval;
	return current;
}

bool __sync_bool_compare_and_swap_8(volatile void *ptr, uint64_t oldval, uint64_t newval)
{
	return __sync_val_compare_and_swap_8(ptr, oldval, newval) == oldval;
}

uint64_t __sync_lock_test_and_set_8(volatile void *ptr, uint64_t value)
{
	volatile uint64_t *p = static_cast<volatile uint64_t *>(ptr);
	ScopedAtomic64Lock lock(ptr);

	const uint64_t previous = *p;
	*p = value;
	return previous;
}

uint64_t __sync_fetch_and_add_8(volatile void *ptr, uint64_t value)
{
	volatile uint64_t *p = static_cast<volatile uint64_t *>(ptr);
	ScopedAtomic64Lock lock(ptr);

	const uint64_t previous = *p;
	*p = previous + value;
	return previous;
}

uint64_t __sync_fetch_and_sub_8(volatile void *ptr, uint64_t value)
{
	volatile uint64_t *p = static_cast<volatile uint64_t *>(ptr);
	ScopedAtomic64Lock lock(ptr);

	const uint64_t previous = *p;
	*p = previous - value;
	return previous;
}

} // extern "C"
