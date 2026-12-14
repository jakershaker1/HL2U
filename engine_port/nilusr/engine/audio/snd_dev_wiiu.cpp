//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Wii U output device for Valve's software mixer.
//
// HL2U: not part of Valve's tree. It is the Wii U's counterpart of
// snd_dev_sdl.cpp and follows it call for call: the mixer paints 44.1 kHz,
// 16-bit, interleaved stereo into a power-of-two ring (S_TransferStereo16 does
// that, unchanged), the device reports how far the hardware has read it
// (GetOutputPosition) and tells the mixer how far ahead it may paint
// (PaintBegin). What differs is the hardware end of the ring.
//
// AX (sndcore2) voices are mono, so the interleaved ring is not played
// directly. After each paint, TransferSamples() splits the samples it has just
// written into two mono rings - one per output channel - and the two AX voices
// loop over those at the mixer's rate. Each voice sets its own source rate and
// AX's sample-rate converter takes 44.1 kHz to the DSP's 48 kHz; nothing here
// resamples by hand. The Wii U is big-endian and AX wants big-endian PCM16, so
// the mixer's native-endian shorts go out untouched.
//
// This is the only owner of AX on the engine path ("engine" in hl2u_map.txt):
// the port's own mixer (engine_port/src/audio/snd_wiiu.cpp) is not started
// there. docs/AUDIO.md has the whole picture.
//
//=====================================================================================//

#include "audio_pch.h"

#if !DEDICATED && defined( __WIIU__ )

#include "snd_dev_wiiu.h"
#include "tier0/threadtools.h"

#include <sndcore2/core.h>
#include <sndcore2/voice.h>
#include <sndcore2/device.h>
#include <coreinit/cache.h>
#include <coreinit/memdefaultheap.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#ifdef HL2U_AUDIO_TAP
#include <whb/sdcard.h>
#endif

#include <stdio.h>

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

extern bool snd_firsttime;

ConVar hl2u_snd_flush_main( "hl2u_snd_flush_main", "1", 0, "HL2U: copy and DCFlushRange AX voice rings on the main thread (Core 1) instead of the mixer thread" );

// 64K is about 1/3 second at 16-bit, stereo, 44100 Hz (as in the SDL device).
// The mixer's transfer routine masks with (pair count - 1), so the pair count
// has to stay a power of two.
#define	WAV_BUFFERS             64
#define	WAV_BUFFER_SIZE			0x0400

// Stereo sample pairs in the ring.
#define WIIU_RING_PAIRS			( ( WAV_BUFFERS * WAV_BUFFER_SIZE ) / 4 )

class CAudioDeviceWiiU : public CAudioDeviceBase
{
public:
	CAudioDeviceWiiU();
	virtual ~CAudioDeviceWiiU();

	bool		IsActive( void );
	bool		Init( void );
	void		Shutdown( void );
	void		PaintEnd( void );
	int			GetOutputPosition( void );
	void		Pause( void );
	void		UnPause( void );
	float		MixDryVolume( void );
	bool		Should3DMix( void );
	void		StopAllSounds( void );

	int			PaintBegin( float mixAheadTime, int soundtime, int paintedtime );
	void		ClearBuffer( void );
	void		UpdateListener( const Vector& position, const Vector& forward, const Vector& right, const Vector& up );
	void		TransferSamples( int end );

	const char *DeviceName( void )			{ return "Wii U AX"; }
	int			DeviceChannels( void )		{ return 2; }
	int			DeviceSampleBits( void )	{ return 16; }
	int			DeviceSampleBytes( void )	{ return 2; }
	int			DeviceDmaSpeed( void )		{ return SOUND_DMA_SPEED; }
	int			DeviceSampleCount( void )	{ return m_deviceSampleCount; }

private:
	bool	StartVoice( int nSide );
	void	SetVoicesState( AXVoiceState state );
	void	FreeAll( void );
	void	FlushRangeToAX( int lpaintedtime, int endtime );
	void	FlushPendingToAX( void );

	int			m_deviceSampleCount;	// 16-bit values in the interleaved ring
	int			m_pauseCount;

	// The ring the mixer writes: interleaved L/R shorts, as in the SDL device.
	short		*m_pBuffer;

	// What AX reads: one mono ring per output channel.
	short		*m_pRing[2];
	AXVoice		*m_pVoice[2];

	// Position tracking. AX runs a frame (AXGetInputSamplesPerFrame samples at
	// its own rate) every ~3 ms and calls FrameCallback at each one; the voices
	// consume exactly one frame of source samples per AX frame, so the number
	// of frames gives the hardware read position. This is the same clock the
	// port's own mixer (src/audio/snd_wiiu.cpp) runs on.
	int			m_lastPos;
	volatile uint32_t m_nAXFrames;
	volatile bool m_bAXPaused;
	uint32_t	m_nAXRate;				// cached at Init: AX calls from the main thread can block
	uint32_t	m_nAXFrameSamples;
	bool		m_bCallbackUp;
	static void FrameCallback( void );

	// Census: one line after 300 paints (about 5 s), then every 1800.
	int			m_nPaints;
	int			m_nPairsPainted;
	uint64_t	m_nPaintTicks;
	uint64_t	m_paintBeginTick;
	int			m_nPolls;
	int			m_nReportEvery;
	bool		m_bReportPending;
	int			m_nRepPaints;
	int			m_nRepPairs;
	int			m_nRepUs;
	int			m_nRepPolls;
	int			m_nRepLastPos;
	int			m_nRepPaintedTime;
	int			m_nRepActiveChannels;
	bool		m_bRingPending;
	int			m_nRingFlushedTime;
	int			m_nRingPendingEnd;

#ifdef HL2U_AUDIO_TAP
	short		*m_pTap;
	int			m_nTapPairs;
	bool		m_bTapWritten;
	int			m_nTapLast;
	void		TapWrite( void );
#endif
};

static CAudioDeviceWiiU *g_wiiuDev = NULL;

//-----------------------------------------------------------------------------
CAudioDeviceWiiU::CAudioDeviceWiiU()
{
	m_deviceSampleCount = 0;
	m_pauseCount = 0;
	m_pBuffer = NULL;
	m_pRing[0] = m_pRing[1] = NULL;
	m_pVoice[0] = m_pVoice[1] = NULL;
	m_lastPos = 0;
	m_nAXFrames = 0;
	m_bAXPaused = false;
	m_nAXRate = 48000;
	m_nAXFrameSamples = 144;
	m_bCallbackUp = false;
	m_nPaints = m_nPairsPainted = m_nPolls = 0;
	m_nPaintTicks = 0;
	m_paintBeginTick = 0;
	m_nReportEvery = 300;
	m_bReportPending = false;
	m_nRepPaints = m_nRepPairs = m_nRepUs = m_nRepPolls = 0;
	m_nRepLastPos = m_nRepPaintedTime = m_nRepActiveChannels = 0;
	m_bRingPending = false;
	m_nRingFlushedTime = 0;
	m_nRingPendingEnd = 0;
#ifdef HL2U_AUDIO_TAP
	m_pTap = NULL;
	m_nTapPairs = 0;
	m_nTapLast = 0;
	m_bTapWritten = false;
#endif
}

CAudioDeviceWiiU::~CAudioDeviceWiiU()
{
	Shutdown();
	if ( g_wiiuDev == this )
	{
		g_wiiuDev = NULL;
	}
}

//-----------------------------------------------------------------------------
// Class factory
//-----------------------------------------------------------------------------
IAudioDevice *Audio_CreateWiiUAudioDevice( void )
{
	if ( !g_wiiuDev )
	{
		g_wiiuDev = new CAudioDeviceWiiU;
	}

	if ( g_wiiuDev && !g_wiiuDev->Init() )
	{
		delete g_wiiuDev;
		g_wiiuDev = NULL;
	}

	return g_wiiuDev;
}

//-----------------------------------------------------------------------------
// One AX voice plays one mono ring on a loop. Left is output 0, right output 1.
// The voice's source rate is the mixer's, so AX converts to its own.
//-----------------------------------------------------------------------------
bool CAudioDeviceWiiU::StartVoice( int nSide )
{
	AXVoice *pVoice = AXAcquireVoice( 31, NULL, NULL );
	if ( !pVoice )
	{
		Warning( "HL2U: snd: AXAcquireVoice failed for output channel %d\n", nSide );
		return false;
	}

	AXVoiceBegin( pVoice );

	AXSetVoiceType( pVoice, 0 );

	AXVoiceVeData ve;
	ve.volume = 0x8000;
	ve.delta  = 0;
	AXSetVoiceVe( pVoice, &ve );

	// Bus 0 is the main mix; a voice is mono, so stereo is two voices.
	AXVoiceDeviceMixData mix[6];
	memset( mix, 0, sizeof( mix ) );
	mix[nSide].bus[0].volume = 0x8000;
	AXSetVoiceDeviceMix( pVoice, AX_DEVICE_TYPE_TV, 0, mix );
	AXSetVoiceDeviceMix( pVoice, AX_DEVICE_TYPE_DRC, 0, mix );

	// 44100 -> AX's rate (48000), by AX's own converter.
	AXSetVoiceSrcType( pVoice, AX_VOICE_SRC_TYPE_LINEAR );
	AXSetVoiceSrcRatio( pVoice, (float)DeviceDmaSpeed() / (float)AXGetInputSamplesPerSec() );

	AXVoiceOffsets offsets;
	memset( &offsets, 0, sizeof( offsets ) );
	offsets.dataType       = AX_VOICE_FORMAT_LPCM16;
	offsets.loopingEnabled = AX_VOICE_LOOP_ENABLED;
	offsets.loopOffset     = 0;
	offsets.endOffset      = WIIU_RING_PAIRS - 1;
	offsets.currentOffset  = 0;
	offsets.data           = m_pRing[nSide];
	AXSetVoiceOffsets( pVoice, &offsets );

	AXSetVoiceState( pVoice, AX_VOICE_STATE_PLAYING );

	AXVoiceEnd( pVoice );

	m_pVoice[nSide] = pVoice;
	return true;
}

void CAudioDeviceWiiU::SetVoicesState( AXVoiceState state )
{
	for ( int i = 0; i < 2; ++i )
	{
		if ( m_pVoice[i] )
		{
			AXVoiceBegin( m_pVoice[i] );
			AXSetVoiceState( m_pVoice[i], state );
			AXVoiceEnd( m_pVoice[i] );
		}
	}
}

//-----------------------------------------------------------------------------
bool CAudioDeviceWiiU::Init( void )
{
	if ( m_pVoice[0] )
		return true;

	m_bSurround = false;
	m_bSurroundCenter = false;
	m_bHeadphone = false;
	m_pauseCount = 0;
	m_lastPos = 0;

	if ( !AXIsInit() )
	{
		AXInitParams params;
		memset( &params, 0, sizeof( params ) );
		params.renderer = AX_INIT_RENDERER_48KHZ;
		params.pipeline = AX_INIT_PIPELINE_SINGLE;
		AXInitWithParams( &params );
	}

	if ( !AXIsInit() )
	{
		Warning( "HL2U: snd: AX did not initialise; engine audio stays silent\n" );
		return false;
	}

	m_nAXRate = AXGetInputSamplesPerSec();
	m_nAXFrameSamples = AXGetInputSamplesPerFrame();

	const int nBytes = WIIU_RING_PAIRS * 2 * sizeof( short );
	m_deviceSampleCount = WIIU_RING_PAIRS * 2;

	m_pBuffer = (short *)MEMAllocFromDefaultHeapEx( nBytes, 64 );
	for ( int i = 0; i < 2; ++i )
	{
		// The DSP reads these from RAM and wants them aligned.
		m_pRing[i] = (short *)MEMAllocFromDefaultHeapEx( WIIU_RING_PAIRS * sizeof( short ), 64 );
	}
	if ( !m_pBuffer || !m_pRing[0] || !m_pRing[1] )
	{
		Warning( "HL2U: snd: could not allocate the audio rings\n" );
		FreeAll();
		return false;
	}

	memset( m_pBuffer, 0, nBytes );
	for ( int i = 0; i < 2; ++i )
	{
		memset( m_pRing[i], 0, WIIU_RING_PAIRS * sizeof( short ) );
		DCFlushRange( m_pRing[i], WIIU_RING_PAIRS * sizeof( short ) );
	}

	// Count AX frames from before the voices start, so frame N means N frames
	// of audio have been read.
	m_nAXFrames = 0;
	m_bAXPaused = false;

	if ( AXRegisterAppFrameCallback( FrameCallback ) != 0 )
	{
		Warning( "HL2U: snd: AXRegisterAppFrameCallback failed; no output clock\n" );
		FreeAll();
		return false;
	}
	m_bCallbackUp = true;

	if ( !StartVoice( 0 ) || !StartVoice( 1 ) )
	{
		FreeAll();
		return false;
	}

#ifdef HL2U_AUDIO_TAP
	m_pTap = (short *)MEMAllocFromDefaultHeap( HL2U_AUDIO_TAP * SOUND_DMA_SPEED * 2 * sizeof( short ) );
#endif

	Msg( "HL2U: snd: Wii U AX device up: 2 voices (L,R), %d Hz source -> %d Hz AX, "
		 "%d-sample rings per voice (%d ms), %u AX samples/frame\n",
		 DeviceDmaSpeed(), (int)AXGetInputSamplesPerSec(), (int)WIIU_RING_PAIRS,
		 (int)( WIIU_RING_PAIRS * 1000 / DeviceDmaSpeed() ),
		 (unsigned)AXGetInputSamplesPerFrame() );

	if ( snd_firsttime )
	{
		DevMsg( "Wii U AX sound initialized\n" );
	}
	return true;
}

void CAudioDeviceWiiU::FrameCallback( void )
{
	// AX thread. Only counts; the voices do the reading.
	CAudioDeviceWiiU *pDev = g_wiiuDev;
	if ( pDev && !pDev->m_bAXPaused )
	{
		pDev->m_nAXFrames++;
#if defined(__powerpc__) || defined(__PPC__)
		__asm__ volatile("lwsync" ::: "memory");
#endif
	}
}

void CAudioDeviceWiiU::FreeAll( void )
{
	m_bAXPaused = true;
#if defined(__powerpc__) || defined(__PPC__)
	__asm__ volatile("sync" ::: "memory");
#endif
	if ( m_bCallbackUp )
	{
		AXDeregisterAppFrameCallback( FrameCallback );
		m_bCallbackUp = false;
		// Allow any in-flight 3ms AX frame callback on another core to finish
		OSSleepTicks( OSMillisecondsToTicks( 6 ) );
	}
	for ( int i = 0; i < 2; ++i )
	{
		if ( m_pVoice[i] )
		{
			AXSetVoiceState( m_pVoice[i], AX_VOICE_STATE_STOPPED );
			AXFreeVoice( m_pVoice[i] );
			m_pVoice[i] = NULL;
		}
	}
	for ( int i = 0; i < 2; ++i )
	{
		if ( m_pRing[i] )
		{
			MEMFreeToDefaultHeap( m_pRing[i] );
			m_pRing[i] = NULL;
		}
	}
	if ( m_pBuffer )
	{
		MEMFreeToDefaultHeap( m_pBuffer );
		m_pBuffer = NULL;
	}
#ifdef HL2U_AUDIO_TAP
	if ( m_pTap )
	{
		MEMFreeToDefaultHeap( m_pTap );
		m_pTap = NULL;
	}
#endif
}

void CAudioDeviceWiiU::Shutdown( void )
{
	// The voices go first: they read the rings. AX itself is left up, as the
	// port's own mixer leaves it (other code may still hold voices).
	FreeAll();
}

//-----------------------------------------------------------------------------
// Mixing setup. As in the SDL device.
//-----------------------------------------------------------------------------
int CAudioDeviceWiiU::PaintBegin( float mixAheadTime, int soundtime, int paintedtime )
{
	m_paintBeginTick = (uint64_t)OSGetSystemTime();

	//  soundtime - total samples that have been played out to hardware at dmaspeed
	//  paintedtime - total samples that have been mixed at speed
	//  endtime - target for samples in mixahead buffer at speed
	unsigned int endtime = soundtime + mixAheadTime * DeviceDmaSpeed();

	int samps = DeviceSampleCount() >> (DeviceChannels()-1);

	if ((int)(endtime - soundtime) > samps)
		endtime = soundtime + samps;

	if ((endtime - paintedtime) & 0x3)
	{
		// The difference between endtime and painted time should align on
		// boundaries of 4 samples.  This is important when upsampling from 11khz -> 44khz.
		endtime -= (endtime - paintedtime) & 0x3;
	}

	return endtime;
}

void CAudioDeviceWiiU::PaintEnd( void )
{
	if ( m_paintBeginTick != 0 )
	{
		uint64_t now = (uint64_t)OSGetSystemTime();
		if ( now > m_paintBeginTick )
		{
			uint64_t elapsed = now - m_paintBeginTick;
			// Sanity check: single mix paint should not exceed 50ms
			// (handles stalls / interruptions across map loads)
			if ( OSTicksToMilliseconds( elapsed ) < 50 )
			{
				m_nPaintTicks += elapsed;
			}
		}
		m_paintBeginTick = 0;
	}

	if ( ++m_nPaints >= m_nReportEvery )
	{
		const int nUs = ( m_nPaints > 0 ) ? (int)OSTicksToMicroseconds( m_nPaintTicks / m_nPaints ) : 0;
		const int nActive = g_ActiveChannels.GetActiveCount();
		if ( ThreadInMainThread() )
		{
			Msg( "HL2U: snd: %d paints, %d pairs submitted (%.1f ms of audio), mixer %d us/frame, "
				 "position polls %d, outpos %d, paintedtime %d, active channels %d\n",
				 m_nPaints, m_nPairsPainted, 1000.0f * m_nPairsPainted / DeviceDmaSpeed(), nUs,
				 m_nPolls, m_lastPos, g_paintedtime, nActive );
		}
		else
		{
			m_nRepPaints = m_nPaints;
			m_nRepPairs = m_nPairsPainted;
			m_nRepUs = nUs;
			m_nRepPolls = m_nPolls;
			m_nRepLastPos = m_lastPos;
			m_nRepPaintedTime = g_paintedtime;
			m_nRepActiveChannels = nActive;
			m_bReportPending = true;
		}
		m_nPaints = 0;
		m_nPairsPainted = 0;
		m_nPaintTicks = 0;
		m_nReportEvery = 1800;		// the first report at 5 s, then every 30 s
	}
}

void CAudioDeviceWiiU::UpdateListener( const Vector& /*position*/, const Vector& /*forward*/,
									   const Vector& /*right*/, const Vector& /*up*/ )
{
	FlushPendingToAX();
	if ( m_bReportPending )
	{
		m_bReportPending = false;
		Msg( "HL2U: snd: %d paints, %d pairs submitted (%.1f ms of audio), mixer %d us/frame, "
			 "position polls %d, outpos %d, paintedtime %d, active channels %d\n",
			 m_nRepPaints, m_nRepPairs, 1000.0f * m_nRepPairs / DeviceDmaSpeed(), m_nRepUs,
			 m_nRepPolls, m_nRepLastPos, m_nRepPaintedTime, m_nRepActiveChannels );
	}
}

//-----------------------------------------------------------------------------
// Where AX has read to, in sample pairs, within the ring.
//-----------------------------------------------------------------------------
int CAudioDeviceWiiU::GetOutputPosition( void )
{
	if ( !m_pVoice[0] )
		return 0;

	++m_nPolls;
	// Source samples consumed so far: frames * (samples per frame at AX's rate)
	// * (source rate / AX rate), kept exact in 64 bits.
	const uint32_t nFrames = *(volatile const uint32_t *)&m_nAXFrames;
#if defined(__powerpc__) || defined(__PPC__)
	__asm__ volatile("lwsync" ::: "memory");
#endif
	const uint64_t nSamples = ( (uint64_t)nFrames * m_nAXFrameSamples * DeviceDmaSpeed() ) / m_nAXRate;
	m_lastPos = (int)( nSamples % WIIU_RING_PAIRS );
	return m_lastPos;
}

//-----------------------------------------------------------------------------
// The mixer has just painted [g_paintedtime, end) into the interleaved ring
// (S_TransferStereo16, the same call as the SDL device). Split what it wrote
// into the two mono rings AX reads.
//-----------------------------------------------------------------------------
void CAudioDeviceWiiU::FlushRangeToAX( int lpaintedtime, int endtime )
{
	const int mask = WIIU_RING_PAIRS - 1;
	int nCount = endtime - lpaintedtime;
	if ( nCount <= 0 || !m_pBuffer || !m_pRing[0] || !m_pRing[1] )
		return;
	if ( nCount > WIIU_RING_PAIRS )
	{
		lpaintedtime = endtime - WIIU_RING_PAIRS;
		nCount = WIIU_RING_PAIRS;
	}

	const int nStart = lpaintedtime & mask;
	for ( int i = 0; i < nCount; ++i )
	{
		const int nPos = ( nStart + i ) & mask;
		m_pRing[0][nPos] = m_pBuffer[nPos * 2];
		m_pRing[1][nPos] = m_pBuffer[nPos * 2 + 1];
	}

	// The DSP reads RAM, not this core's cache: flush the (up to two) runs.
	const int nFirst = ( nStart + nCount > (int)WIIU_RING_PAIRS ) ? ( (int)WIIU_RING_PAIRS - nStart ) : nCount;
	for ( int c = 0; c < 2; ++c )
	{
		DCFlushRange( m_pRing[c] + nStart, nFirst * sizeof( short ) );
		if ( nFirst < nCount )
			DCFlushRange( m_pRing[c], ( nCount - nFirst ) * sizeof( short ) );
	}

#ifdef HL2U_AUDIO_TAP
	if ( m_pTap && !m_bTapWritten )
	{
		const int nMax = HL2U_AUDIO_TAP * SOUND_DMA_SPEED;
		for ( int i = 0; i < nCount && m_nTapPairs < nMax; ++i, ++m_nTapPairs )
		{
			const int nPos = ( nStart + i ) & mask;
			m_pTap[m_nTapPairs * 2]     = m_pBuffer[nPos * 2];
			m_pTap[m_nTapPairs * 2 + 1] = m_pBuffer[nPos * 2 + 1];
		}
		if ( m_nTapPairs - m_nTapLast >= 15 * SOUND_DMA_SPEED || m_nTapPairs >= nMax )
		{
			m_nTapLast = m_nTapPairs;
			TapWrite();
		}
	}
#endif
}

void CAudioDeviceWiiU::FlushPendingToAX( void )
{
	if ( !m_bRingPending )
		return;

	const int lstart = m_nRingFlushedTime;
	const int lend = m_nRingPendingEnd;
	m_bRingPending = false;
	m_nRingFlushedTime = lend;
	if ( lend - lstart > 0 )
	{
		FlushRangeToAX( lstart, lend );
	}
}

void CAudioDeviceWiiU::TransferSamples( int end )
{
	int		lpaintedtime = g_paintedtime;
	int		endtime = end;

	if ( !m_pBuffer )
		return;

	S_TransferStereo16( m_pBuffer, PAINTBUFFER, lpaintedtime, endtime );

	int nCount = endtime - lpaintedtime;
	if ( nCount <= 0 )
		return;
	if ( nCount > WIIU_RING_PAIRS )
	{
		lpaintedtime = endtime - WIIU_RING_PAIRS;
		nCount = WIIU_RING_PAIRS;
	}

	m_nPairsPainted += nCount;

	if ( hl2u_snd_flush_main.GetBool() && !ThreadInMainThread() )
	{
		if ( !m_bRingPending )
		{
			m_nRingFlushedTime = lpaintedtime;
			m_bRingPending = true;
		}
		m_nRingPendingEnd = endtime;
		__asm__ volatile("lwsync" ::: "memory");
		return;
	}

	FlushRangeToAX( lpaintedtime, endtime );
}

//-----------------------------------------------------------------------------
// Pausing
//-----------------------------------------------------------------------------
void CAudioDeviceWiiU::Pause( void )
{
	m_pauseCount++;
	if ( m_pauseCount == 1 )
	{
		SetVoicesState( AX_VOICE_STATE_STOPPED );
		m_bAXPaused = true;
	}
}

void CAudioDeviceWiiU::UnPause( void )
{
	if ( m_pauseCount > 0 )
	{
		m_pauseCount--;
		if ( m_pauseCount == 0 )
		{
			m_bAXPaused = false;
			SetVoicesState( AX_VOICE_STATE_PLAYING );
		}
	}
}

bool CAudioDeviceWiiU::IsActive( void )
{
	return ( m_pauseCount == 0 );
}

float CAudioDeviceWiiU::MixDryVolume( void )
{
	return 0;
}

bool CAudioDeviceWiiU::Should3DMix( void )
{
	return false;
}

void CAudioDeviceWiiU::StopAllSounds( void )
{
}

void CAudioDeviceWiiU::ClearBuffer( void )
{
	if ( !m_pBuffer )
		return;

	m_bRingPending = false;
	m_nRingFlushedTime = g_paintedtime;
	m_nRingPendingEnd = g_paintedtime;

	memset( m_pBuffer, 0, DeviceSampleCount() * DeviceSampleBytes() );
	for ( int i = 0; i < 2; ++i )
	{
		memset( m_pRing[i], 0, WIIU_RING_PAIRS * sizeof( short ) );
		DCFlushRange( m_pRing[i], WIIU_RING_PAIRS * sizeof( short ) );
	}
}

#ifdef HL2U_AUDIO_TAP
//-----------------------------------------------------------------------------
// Scratch only: the first HL2U_AUDIO_TAP seconds of what the mixer submitted,
// as a 16-bit stereo WAV on the card.
//-----------------------------------------------------------------------------
static void PutLE32( unsigned char *p, unsigned v ) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

void CAudioDeviceWiiU::TapWrite( void )
{
	if ( m_nTapPairs >= HL2U_AUDIO_TAP * SOUND_DMA_SPEED )
		m_bTapWritten = true;

	const char *pszMount = WHBGetSdCardMountPath();
	char szPath[256];
	Q_snprintf( szPath, sizeof( szPath ), "%s/wiiu/hl2u/r17a_tap.wav", pszMount ? pszMount : "/vol/external01" );
	FILE *fp = fopen( szPath, "wb" );
	if ( !fp )
	{
		Warning( "HL2U: snd: tap: cannot open %s\n", szPath );
		return;
	}

	const unsigned nData = m_nTapPairs * 4;
	unsigned char h[44] = { 'R','I','F','F',0,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,2,0,0,0,0,0,0,0,0,0,4,0,16,0,'d','a','t','a',0,0,0,0 };
	PutLE32( h + 4, 36 + nData );
	PutLE32( h + 24, SOUND_DMA_SPEED );
	PutLE32( h + 28, SOUND_DMA_SPEED * 4 );
	PutLE32( h + 40, nData );
	fwrite( h, 1, 44, fp );

	// The mixer's shorts are big-endian here; a WAV is little-endian.
	for ( int i = 0; i < m_nTapPairs * 2; ++i )
	{
		unsigned char s[2] = { (unsigned char)( (unsigned short)m_pTap[i] & 0xff ), (unsigned char)( (unsigned short)m_pTap[i] >> 8 ) };
		fwrite( s, 1, 2, fp );
	}
	fclose( fp );
	Msg( "HL2U: snd: tap: wrote %d pairs to %s\n", m_nTapPairs, szPath );
}
#endif

#endif // !DEDICATED && __WIIU__
