//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================//

#include "pch_tier0.h"

#include <stdio.h>
#include "tier0/fasttimer.h"

#if defined( __WIIU__ )
// HL2U: OSTimerClockSpeed, for CClockSpeedInit::Init below. Included the same
// way tier0/cpu.cpp includes <coreinit/core.h> for OSGetCoreCount.
#include <coreinit/time.h>
#endif

// g_dwClockSpeed is only exported for backwards compatibility.
PLATFORM_INTERFACE unsigned long g_dwClockSpeed;

uint64 g_ClockSpeed;	// Clocks/sec
// Storing CPU clock speed in a 32-bit variable is dangerous and can already overflow
// on some CPUs. This variable is deprecated.
unsigned long g_dwClockSpeed;
#if defined( _X360 ) && defined( _CERT )
unsigned long g_dwFakeFastCounter;
#endif
double g_ClockSpeedMicrosecondsMultiplier;
double g_ClockSpeedMillisecondsMultiplier;
double g_ClockSpeedSecondsMultiplier;

// Constructor init the clock speed.
CClockSpeedInit g_ClockSpeedInit CONSTRUCT_EARLY;

void CClockSpeedInit::Init()
{
	const CPUInformation& cpuinfo = *GetCPUInformation();

	g_ClockSpeed = cpuinfo.m_Speed;

	// cycle counter runs as doc'd at 1/64 Xbox 3.2GHz clock speed, thus 50 Mhz
	if ( IsX360() )
	{
		g_ClockSpeed /= 64L;
	}

#if defined( __WIIU__ )
	// HL2U: the same correction as the IsX360() line above, for the same
	// reason. g_ClockSpeed must be the rate of the counter CCycleCount
	// samples, not the CPU's. On PowerPC, Plat_Rdtsc() (platform.h) reads the
	// time-base register with mftbu/mftb, and Espresso's TBR advances at the
	// bus clock / 4 - about 62.16 MHz - while cpuinfo.m_Speed above is the
	// 1.243125 GHz core clock that cpu_posix.cpp's CalculateCPUFreq() returns.
	// Left uncorrected, every CFastTimer duration reads twenty times short.
	// Ask Cafe OS for the timer's own rate rather than scaling the CPU one by
	// a hardcoded ratio: OSTimerClockSpeed is OSGetSystemInfo()->busClockSpeed
	// / 4, which is by definition the rate mftb ticks at.
	g_ClockSpeed = OSTimerClockSpeed;
#endif

	// Avoid integer overflow when writing to g_dwClockSpeed
	if ( g_ClockSpeed <= ULONG_MAX )
		g_dwClockSpeed = (unsigned long)g_ClockSpeed;
	else
		g_dwClockSpeed = ULONG_MAX;

	g_ClockSpeedMicrosecondsMultiplier = 1000000.0 / (double)g_ClockSpeed;
	g_ClockSpeedMillisecondsMultiplier = 1000.0 / (double)g_ClockSpeed;
	g_ClockSpeedSecondsMultiplier = 1.0 / (double)g_ClockSpeed;
}
