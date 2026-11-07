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

constexpr uintptr_t kNumAtomic64Locks = 32;

// Espresso's cache line and lwarx/stwcx. reservation granule is 32 bytes,
// whereas OSSpinLock is 16 bytes. Aligning each stripe to 32 bytes prevents
// two adjacent lock slots from sharing a cache line and clearing each other's
// hardware reservations across the three cores.
//
// Cafe OS zero-initializes .bss, and OSInitSpinLock just clears the struct,
// so the locks are already valid before any static initializer runs. Do NOT
// run a static constructor that calls OSInitSpinLock in a loop: an earlier
// static initializer in another translation unit may have already spawned a
// thread that is acquiring these locks.
struct alignas(32) AlignedAtomic64Lock
{
	OSSpinLock lock;
};

AlignedAtomic64Lock g_atomic64Locks[kNumAtomic64Locks];

class ScopedAtomic64Lock
{
public:
	explicit ScopedAtomic64Lock(const volatile void *ptr)
		: m_pLock(&g_atomic64Locks[((reinterpret_cast<uintptr_t>(ptr) >> 3) ^
		                            (reinterpret_cast<uintptr_t>(ptr) >> 8)) &
		                           (kNumAtomic64Locks - 1)].lock)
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
	volatile uint64_t *p = static_cast<volatile uint64_t *>(ptr);
	ScopedAtomic64Lock lock(ptr);

	const uint64_t current = *p;
	if (current != oldval)
		return false;
	*p = newval;
	return true;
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

uint64_t __sync_fetch_and_or_8(volatile void *ptr, uint64_t value)
{
	volatile uint64_t *p = static_cast<volatile uint64_t *>(ptr);
	ScopedAtomic64Lock lock(ptr);

	const uint64_t previous = *p;
	*p = previous | value;
	return previous;
}

uint64_t __sync_fetch_and_and_8(volatile void *ptr, uint64_t value)
{
	volatile uint64_t *p = static_cast<volatile uint64_t *>(ptr);
	ScopedAtomic64Lock lock(ptr);

	const uint64_t previous = *p;
	*p = previous & value;
	return previous;
}

uint64_t __sync_fetch_and_xor_8(volatile void *ptr, uint64_t value)
{
	volatile uint64_t *p = static_cast<volatile uint64_t *>(ptr);
	ScopedAtomic64Lock lock(ptr);

	const uint64_t previous = *p;
	*p = previous ^ value;
	return previous;
}

uint64_t __sync_add_and_fetch_8(volatile void *ptr, uint64_t value)
{
	volatile uint64_t *p = static_cast<volatile uint64_t *>(ptr);
	ScopedAtomic64Lock lock(ptr);

	const uint64_t next = *p + value;
	*p = next;
	return next;
}

uint64_t __sync_sub_and_fetch_8(volatile void *ptr, uint64_t value)
{
	volatile uint64_t *p = static_cast<volatile uint64_t *>(ptr);
	ScopedAtomic64Lock lock(ptr);

	const uint64_t next = *p - value;
	*p = next;
	return next;
}

uint64_t __sync_or_and_fetch_8(volatile void *ptr, uint64_t value)
{
	volatile uint64_t *p = static_cast<volatile uint64_t *>(ptr);
	ScopedAtomic64Lock lock(ptr);

	const uint64_t next = *p | value;
	*p = next;
	return next;
}

uint64_t __sync_and_and_fetch_8(volatile void *ptr, uint64_t value)
{
	volatile uint64_t *p = static_cast<volatile uint64_t *>(ptr);
	ScopedAtomic64Lock lock(ptr);

	const uint64_t next = *p & value;
	*p = next;
	return next;
}

uint64_t __sync_xor_and_fetch_8(volatile void *ptr, uint64_t value)
{
	volatile uint64_t *p = static_cast<volatile uint64_t *>(ptr);
	ScopedAtomic64Lock lock(ptr);

	const uint64_t next = *p ^ value;
	*p = next;
	return next;
}

} // extern "C"
