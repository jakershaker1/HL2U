//=============================================================================
// snd_wiiu.cpp - AX output, a software mixer, and PCM WAV sources.
//
// The shape of it, top to bottom:
//
//   AX runs a frame every 3 ms and calls FrameCallback. That callback mixes
//   exactly one AX frame of samples (AXGetInputSamplesPerFrame, 144 at 48 kHz)
//   into a pair of looping ring buffers, one per output channel, that two AX
//   voices play continuously. Because the callback is driven by the same clock
//   the voices consume at, the write cursor stays a fixed distance ahead of
//   the play cursor on its own - no rate matching, no drift correction, and
//   nothing for a 40 ms frame hitch during a map load to disturb.
//
//   Mixing on the game thread was the alternative and is not viable here: this
//   port renders at about 17 ms a frame and spikes far past that while a level
//   loads, so a game-thread mixer would need a buffer longer than the worst
//   hitch and would still break on the ones it guessed wrong about.
//
// The DSP reads RAM directly and Espresso's caches are not coherent with it,
// so every write to a ring buffer is followed by DCFlushRange over exactly the
// range written. This is the same rule the GX2 vertex path follows, and gets
// the same class of bug when it is skipped: the hardware plays whatever was in
// that memory before, which sounds like noise rather than like a missing flush.
//=============================================================================

#include "snd_wiiu.h"

#include "filesystem.h"
#include "mathlib/vector.h"
#include "tier0/dbg.h"
#include "tier1/interface.h"
#include "tier1/strtools.h"
#include "SoundEmitterSystem/isoundemittersystembase.h"

#include <sndcore2/core.h>
#include <sndcore2/voice.h>
#include <sndcore2/device.h>
#include <coreinit/cache.h>
#include <coreinit/memdefaultheap.h>
#include <coreinit/spinlock.h>

#include <string.h>
#include <stdlib.h>

namespace snd
{

namespace
{

//-----------------------------------------------------------------------------
// Constants.
//-----------------------------------------------------------------------------

// AX's own rate once AX_INIT_RENDERER_48KHZ is asked for. Everything in the
// mixer works at this rate; sources are resampled into it.
const int kOutputRate = 48000;

// The ring, per channel. 8192 samples is 170 ms - far more than the 3 ms the
// callback consumes, and the extra costs 32 KiB in total.
const int kRingSamples = 8192;

// How far ahead of the play cursor the writer starts. Two AX frames is enough
// to absorb a callback that runs late without ever letting the voice reach
// unwritten samples.
const int kLeadFrames = 2;

const int kMaxChannels = 24;
const int kMaxSounds   = 256;

// A source longer than this is refused rather than made resident. 4 MiB of
// 16-bit mono is 47 seconds at 44.1 kHz, longer than any effect in the game;
// anything past it is music, and music belongs in a streaming path this does
// not have.
const int kMaxSoundBytes = 4 * 1024 * 1024;

//-----------------------------------------------------------------------------
// A decoded source.
//
// Kept at its own rate and its own channel count rather than converted on
// load: resampling in the mixer costs one fetch per output sample, and
// converting on load would cost up to four times the memory for an 11 kHz one.
//-----------------------------------------------------------------------------
struct Sound_t
{
    // Wide enough for the longest path ResolvePath can produce, which is what
    // FindSound compares against. A shorter field would truncate the stored
    // name, the lookup would then miss every time, and a long-named sound
    // would be re-read and re-decoded on every play until the table filled.
    char     m_szName[160];
    int16_t *m_pSamples;     // interleaved when m_nChannels == 2
    int      m_nFrames;      // sample frames, NOT int16 count
    int      m_nChannels;    // 1 or 2
    int      m_nRate;
};

struct Channel_t
{
    const Sound_t *m_pSound;
    double         m_flPos;      // in source frames
    double         m_flStep;     // source frames per output sample
    float          m_flLeft;     // resolved gains, 0..1
    float          m_flRight;
    int            m_nGuid;
    bool           m_bActive;

    // Ambient beds loop forever; effects do not. A looping channel never frees
    // itself, so it is only ever stopped by name, by guid, or by StopAll on a
    // map change - which is exactly what an ambient_generic wants.
    bool           m_bLoop;

    // Where it is, and how hard it falls off. Kept rather than resolved once
    // at the start, because a sound bed has to track the listener: an ambient
    // is placed at a train and started when the map loads, and the listener
    // is nowhere near it yet. Baking the gain at that moment gives the train
    // a volume from the other side of the level and holds it there forever.
    Vector         m_vOrigin;
    float          m_flAttenuation;   // 0 = everywhere, no pan
    float          m_flBaseVolume;
    bool           m_bPositioned;
};

//-----------------------------------------------------------------------------
// Module state.
//-----------------------------------------------------------------------------
IFileSystem *g_pFileSystem = NULL;
bool         g_bDeviceUp   = false;

AXVoice *g_pVoice[2] = { NULL, NULL };
int16_t *g_pRing[2]  = { NULL, NULL };

// Where the mixer writes next, in samples, shared by both rings.
uint32_t g_nWriteOffset = 0;

Sound_t   g_Sounds[kMaxSounds];
int       g_nSounds = 0;

Channel_t g_Channels[kMaxChannels];
int       g_nNextGuid = 1;

Vector g_vListenerOrigin( 0.0f, 0.0f, 0.0f );
Vector g_vListenerRight( 0.0f, -1.0f, 0.0f );

float g_flMasterVolume = 1.0f;

int g_nStarted = 0;
int g_nDropped = 0;
int g_nRefused = 0;

// Guards the channel array, which the game thread writes and the AX callback
// reads. Held for the length of a start or a stop, which is a handful of
// stores - short enough that the callback spinning on it cannot miss its
// deadline, and the alternative (a lock-free command queue) is more machinery
// than this needs.
OSSpinLock g_ChannelLock;

//-----------------------------------------------------------------------------
// Little-endian readers. The WAV files are little-endian and this target is
// big-endian, so nothing may be read by pointing a cast at the buffer.
//-----------------------------------------------------------------------------
inline uint16_t ReadU16LE( const unsigned char *p )
{
    return (uint16_t)( p[0] | ( p[1] << 8 ) );
}

inline uint32_t ReadU32LE( const unsigned char *p )
{
    return (uint32_t)p[0] | ( (uint32_t)p[1] << 8 ) |
           ( (uint32_t)p[2] << 16 ) | ( (uint32_t)p[3] << 24 );
}

//-----------------------------------------------------------------------------
// Normalise a sound name to a path under sound/.
//
// Source spells the channel and flags of a sound in the first characters of
// its name - '#' for "bypass the soundscape", ')' for "spatialise", '^' for
// "distance variant", and others. They are not part of the filename, and the
// file does not exist under the decorated name.
//-----------------------------------------------------------------------------
void ResolvePath( const char *pszName, char *pszOut, int nOutLen )
{
    pszOut[0] = '\0';
    if ( !pszName )
        return;

    static const char kPrefixes[] = ")}$!?#^@*<>";
    while ( *pszName && strchr( kPrefixes, *pszName ) )
        ++pszName;

    if ( !*pszName )
        return;

    // A name that already starts at sound/ is relative to the game dir.
    if ( !Q_strnicmp( pszName, "sound/", 6 ) ||
         !Q_strnicmp( pszName, "sound\\", 6 ) )
        V_strncpy( pszOut, pszName, nOutLen );
    else
        Q_snprintf( pszOut, nOutLen, "sound/%s", pszName );

    V_FixSlashes( pszOut, '/' );
}

//-----------------------------------------------------------------------------
// Parse a RIFF/WAVE buffer into a Sound_t. Returns false, and says why, if the
// file is something this cannot play.
//-----------------------------------------------------------------------------
bool ParseWav( const unsigned char *pData, int nBytes, const char *pszName,
               Sound_t &out )
{
    if ( nBytes < 44 || memcmp( pData, "RIFF", 4 ) != 0 ||
         memcmp( pData + 8, "WAVE", 4 ) != 0 )
    {
        Warning( "HL2U: snd: %s is not a RIFF/WAVE file\n", pszName );
        return false;
    }

    int nFormat = 0, nChannels = 0, nRate = 0, nBits = 0;
    const unsigned char *pSamples = NULL;
    int nSampleBytes = 0;

    // Chunks are an 8-byte header plus an even-padded payload. Walked rather
    // than assumed: HL2's WAVs carry 'cue ', 'LIST' and Valve's own sound
    // cache chunks, and several put them BEFORE the data chunk.
    int nPos = 12;
    while ( nPos + 8 <= nBytes )
    {
        const unsigned char *pId = pData + nPos;
        const uint32_t nSize = ReadU32LE( pData + nPos + 4 );
        const int nBody = nPos + 8;

        if ( (double)nBody + (double)nSize > (double)nBytes )
            break;

        if ( memcmp( pId, "fmt ", 4 ) == 0 && nSize >= 16 )
        {
            nFormat   = ReadU16LE( pData + nBody );
            nChannels = ReadU16LE( pData + nBody + 2 );
            nRate     = (int)ReadU32LE( pData + nBody + 4 );
            nBits     = ReadU16LE( pData + nBody + 14 );
        }
        else if ( memcmp( pId, "data", 4 ) == 0 )
        {
            pSamples = pData + nBody;
            nSampleBytes = (int)nSize;
        }

        nPos = nBody + (int)nSize + ( ( nSize & 1 ) ? 1 : 0 );
    }

    if ( !pSamples || nSampleBytes <= 0 || nChannels < 1 || nRate <= 0 )
    {
        Warning( "HL2U: snd: %s has no usable fmt/data chunk\n", pszName );
        return false;
    }

    // Format 1 is PCM, which is what every sampled sound in HL2 turned out to
    // be. Naming the format that was found matters more than guessing at it,
    // because a wrong guess is noise at full volume.
    if ( nFormat != 1 || ( nBits != 8 && nBits != 16 ) || nChannels > 2 )
    {
        Warning( "HL2U: snd: %s is format %d, %d-bit, %d channel(s) - only "
                 "8/16-bit PCM mono or stereo is supported\n",
                 pszName, nFormat, nBits, nChannels );
        return false;
    }

    const int nBytesPerFrame = nChannels * ( nBits / 8 );
    const int nFrames = nSampleBytes / nBytesPerFrame;
    if ( nFrames <= 0 )
        return false;

    const int nOutBytes = nFrames * nChannels * (int)sizeof( int16_t );
    if ( nOutBytes > kMaxSoundBytes )
    {
        Warning( "HL2U: snd: %s decodes to %d KiB, past the %d KiB cap\n",
                 pszName, nOutBytes / 1024, kMaxSoundBytes / 1024 );
        return false;
    }

    int16_t *pOut = (int16_t *)MEMAllocFromDefaultHeap( (uint32_t)nOutBytes );
    if ( !pOut )
    {
        Warning( "HL2U: snd: out of memory for %s (%d KiB)\n",
                 pszName, nOutBytes / 1024 );
        return false;
    }

    if ( nBits == 16 )
    {
        // 16-bit PCM is little-endian in the file and the mixer wants host
        // order, so this is a swap, not a copy.
        const unsigned char *p = pSamples;
        for ( int i = 0; i < nFrames * nChannels; ++i, p += 2 )
            pOut[i] = (int16_t)ReadU16LE( p );
    }
    else
    {
        // 8-bit PCM is unsigned, with 128 as silence.
        for ( int i = 0; i < nFrames * nChannels; ++i )
            pOut[i] = (int16_t)( ( (int)pSamples[i] - 128 ) << 8 );
    }

    V_strncpy( out.m_szName, pszName, sizeof( out.m_szName ) );
    out.m_pSamples  = pOut;
    out.m_nFrames   = nFrames;
    out.m_nChannels = nChannels;
    out.m_nRate     = nRate;
    return true;
}

//-----------------------------------------------------------------------------
// Valve's soundscript system, brought up on first use.
//
// Almost nothing in Half-Life 2 names a wav file. A map says
// "Trainyard.train_idle" and a soundscript says that means
// ambient/machines/train_idle.wav at VOL_NORM and SNDLVL_60dB; there are 5640
// of those across 61 files, and without the indirection an ambient_generic is
// a name that resolves to nothing.
//
// Lazy rather than at Init, for two reasons: a map that never asks does not pay
// the ~1 MiB of script parsing, and it sidesteps the question of whether the
// filesystem's search paths are complete at the moment the mixer comes up.
//-----------------------------------------------------------------------------
ISoundEmitterSystemBase *g_pEmitter = NULL;
bool g_bEmitterTried = false;

ISoundEmitterSystemBase *Emitter()
{
    if ( g_bEmitterTried )
        return g_pEmitter;

    g_bEmitterTried = true;

    CreateInterfaceFn factory = Sys_GetFactoryThis();
    ISoundEmitterSystemBase *pEmitter = (ISoundEmitterSystemBase *)factory(
        SOUNDEMITTERSYSTEM_INTERFACE_VERSION, NULL );
    if ( !pEmitter )
    {
        Warning( "HL2U: snd: %s did not resolve - soundscript names will not "
                 "resolve to files. The soundemitter sources are probably not "
                 "linked whole-archive, so its InterfaceReg never ran.\n",
                 SOUNDEMITTERSYSTEM_INTERFACE_VERSION );
        return NULL;
    }

    if ( !pEmitter->Connect( factory ) )
    {
        Warning( "HL2U: snd: soundemitter Connect failed\n" );
        return NULL;
    }

    pEmitter->Init();

    if ( !pEmitter->ModInit() )
    {
        Warning( "HL2U: snd: soundemitter ModInit failed - is "
                 "scripts/game_sounds_manifest.txt mounted?\n" );
        return NULL;
    }

    Msg( "HL2U: snd: soundscripts loaded, %d entry(ies)\n",
         pEmitter->GetSoundCount() );

    g_pEmitter = pEmitter;
    return g_pEmitter;
}

//-----------------------------------------------------------------------------
// A name that is not a file is a soundscript entry. Returns the wav it means,
// and the volume and attenuation the script asks for.
//
// The test is the extension rather than a lookup-and-fall-back, so an entry
// that is genuinely missing reports as missing instead of being retried as a
// filename every time it is played.
//-----------------------------------------------------------------------------
bool LooksLikeAFile( const char *pszName )
{
    if ( !pszName )
        return false;
    const int nLen = Q_strlen( pszName );
    return nLen > 4 && ( !Q_stricmp( pszName + nLen - 4, ".wav" ) ||
                         !Q_stricmp( pszName + nLen - 4, ".mp3" ) );
}

//-----------------------------------------------------------------------------
const Sound_t *FindSound( const char *pszPath )
{
    for ( int i = 0; i < g_nSounds; ++i )
    {
        if ( !Q_stricmp( g_Sounds[i].m_szName, pszPath ) )
            return &g_Sounds[i];
    }
    return NULL;
}

//-----------------------------------------------------------------------------
// Load on demand, then keep. A menu clicks the same three files thousands of
// times, and a level re-uses one footstep per step.
//-----------------------------------------------------------------------------
const Sound_t *LoadSound( const char *pszName )
{
    char szPath[160];
    ResolvePath( pszName, szPath, sizeof( szPath ) );
    if ( !szPath[0] )
        return NULL;

    const Sound_t *pExisting = FindSound( szPath );
    if ( pExisting )
        return pExisting;

    if ( !g_pFileSystem || g_nSounds >= kMaxSounds )
    {
        ++g_nRefused;
        return NULL;
    }

    // Music is the one thing in the game's sound folder this cannot decode,
    // and it is worth one clear line rather than a RIFF complaint about a file
    // that is a perfectly good MP3.
    const int nLen = Q_strlen( szPath );
    if ( nLen > 4 && !Q_stricmp( szPath + nLen - 4, ".mp3" ) )
    {
        static bool s_bSaidMp3 = false;
        if ( !s_bSaidMp3 )
        {
            Msg( "HL2U: snd: .mp3 sources are not decoded (%s); the game's "
                 "music will be silent, its effects will not.\n", szPath );
            s_bSaidMp3 = true;
        }
        ++g_nRefused;
        return NULL;
    }

    FileHandle_t hFile = g_pFileSystem->Open( szPath, "rb", "GAME" );
    if ( hFile == FILESYSTEM_INVALID_HANDLE )
    {
        ++g_nRefused;
        return NULL;
    }

    const int nBytes = (int)g_pFileSystem->Size( hFile );
    if ( nBytes <= 0 || nBytes > kMaxSoundBytes )
    {
        g_pFileSystem->Close( hFile );
        ++g_nRefused;
        return NULL;
    }

    unsigned char *pData = (unsigned char *)malloc( (size_t)nBytes );
    if ( !pData )
    {
        g_pFileSystem->Close( hFile );
        ++g_nRefused;
        return NULL;
    }

    const int nRead = g_pFileSystem->Read( pData, nBytes, hFile );
    g_pFileSystem->Close( hFile );

    Sound_t sound;
    memset( &sound, 0, sizeof( sound ) );
    const bool bOk = ( nRead == nBytes ) &&
                     ParseWav( pData, nBytes, szPath, sound );
    free( pData );

    if ( !bOk )
    {
        ++g_nRefused;
        return NULL;
    }

    g_Sounds[g_nSounds] = sound;
    return &g_Sounds[g_nSounds++];
}

//-----------------------------------------------------------------------------
// Mix one AX frame into the rings.
//
// Runs on AX's thread, every 3 ms. It must not allocate, must not touch the
// filesystem and must not log in the ordinary case; everything it reads is
// either already resident or guarded by g_ChannelLock.
//-----------------------------------------------------------------------------
void FrameCallback()
{
    if ( !g_bDeviceUp || !g_pRing[0] || !g_pRing[1] )
        return;

    const int nSamples = (int)AXGetInputSamplesPerFrame();
    if ( nSamples <= 0 )
        return;

    // Accumulate at 32 bits so several loud channels can overlap without
    // wrapping, and clamp once at the end. Wrapping is what turns a busy
    // moment into a crack rather than into distortion.
    static int32_t s_Mix[2][512];
    const int nChunk = ( nSamples > 512 ) ? 512 : nSamples;

    memset( s_Mix[0], 0, sizeof( int32_t ) * nChunk );
    memset( s_Mix[1], 0, sizeof( int32_t ) * nChunk );

    OSUninterruptibleSpinLock_Acquire( &g_ChannelLock );

    for ( int c = 0; c < kMaxChannels; ++c )
    {
        Channel_t &ch = g_Channels[c];
        if ( !ch.m_bActive || !ch.m_pSound )
            continue;

        const Sound_t *pSnd = ch.m_pSound;
        const int nSrcChannels = pSnd->m_nChannels;

        const float flLeft  = ch.m_flLeft * g_flMasterVolume;
        const float flRight = ch.m_flRight * g_flMasterVolume;

        for ( int i = 0; i < nChunk; ++i )
        {
            int nFrame = (int)ch.m_flPos;
            if ( nFrame >= pSnd->m_nFrames )
            {
                if ( !ch.m_bLoop )
                {
                    ch.m_bActive = false;
                    ch.m_pSound = NULL;
                    break;
                }

                // Back to the start, keeping the fractional part so the loop
                // does not gain or lose a sample every pass and drift against
                // the source rate.
                ch.m_flPos -= (double)pSnd->m_nFrames;
                if ( ch.m_flPos < 0.0 )
                    ch.m_flPos = 0.0;
                nFrame = (int)ch.m_flPos;
                if ( nFrame >= pSnd->m_nFrames )
                    nFrame = 0;
            }

            // Nearest-neighbour, not interpolated. The worst source here is
            // 11 kHz into 48 kHz, where interpolation would be audibly
            // smoother - but it also costs a second fetch and a multiply per
            // output sample per channel inside a 3 ms deadline shared with the
            // renderer. Step up to linear here first if anything sounds gritty.
            const int16_t *pSrc = pSnd->m_pSamples + nFrame * nSrcChannels;
            const int32_t nL = pSrc[0];
            const int32_t nR = ( nSrcChannels == 2 ) ? pSrc[1] : nL;

            s_Mix[0][i] += (int32_t)( nL * flLeft );
            s_Mix[1][i] += (int32_t)( nR * flRight );

            ch.m_flPos += ch.m_flStep;
        }
    }

    OSUninterruptibleSpinLock_Release( &g_ChannelLock );

    // Into the rings, wrapping. Written as two runs rather than a modulo per
    // sample, so the flush below covers each run in one call.
    const uint32_t nStart = g_nWriteOffset % kRingSamples;
    const int nFirst = ( (int)nStart + nChunk > kRingSamples )
                           ? ( kRingSamples - (int)nStart )
                           : nChunk;
    const int nSecond = nChunk - nFirst;

    for ( int ch = 0; ch < 2; ++ch )
    {
        int16_t *pRing = g_pRing[ch];

        for ( int i = 0; i < nFirst; ++i )
        {
            int32_t v = s_Mix[ch][i];
            if ( v >  32767 ) v =  32767;
            if ( v < -32768 ) v = -32768;
            pRing[nStart + i] = (int16_t)v;
        }
        for ( int i = 0; i < nSecond; ++i )
        {
            int32_t v = s_Mix[ch][nFirst + i];
            if ( v >  32767 ) v =  32767;
            if ( v < -32768 ) v = -32768;
            pRing[i] = (int16_t)v;
        }

        // The DSP reads RAM, not this core's cache.
        DCFlushRange( pRing + nStart, (uint32_t)( nFirst * sizeof( int16_t ) ) );
        if ( nSecond > 0 )
            DCFlushRange( pRing, (uint32_t)( nSecond * sizeof( int16_t ) ) );
    }

    g_nWriteOffset = ( nStart + nChunk ) % kRingSamples;
}

//-----------------------------------------------------------------------------
// Set one voice playing its whole ring on a loop, panned hard to one side.
//-----------------------------------------------------------------------------
bool StartVoice( int nIndex )
{
    AXVoice *pVoice = AXAcquireVoice( 31, NULL, NULL );
    if ( !pVoice )
    {
        Warning( "HL2U: snd: AXAcquireVoice failed for output channel %d\n",
                 nIndex );
        return false;
    }

    AXVoiceBegin( pVoice );

    AXSetVoiceType( pVoice, 0 );

    AXVoiceVeData ve;
    ve.volume = 0x8000;
    ve.delta  = 0;
    AXSetVoiceVe( pVoice, &ve );

    // Bus 0 is the main mix. The left voice goes to output 0 and the right to
    // output 1: an AX voice is mono, so stereo here is two voices rather than
    // one interleaved buffer.
    AXVoiceDeviceMixData mix[6];
    memset( mix, 0, sizeof( mix ) );
    mix[nIndex].bus[0].volume = 0x8000;

    AXSetVoiceDeviceMix( pVoice, AX_DEVICE_TYPE_TV, 0, mix );
    AXSetVoiceDeviceMix( pVoice, AX_DEVICE_TYPE_DRC, 0, mix );

    // The ring is already at the output rate, so the sample-rate converter has
    // nothing to do. Asking for NONE rather than a 1.0 ratio keeps it out of
    // the path entirely.
    AXSetVoiceSrcType( pVoice, AX_VOICE_SRC_TYPE_NONE );
    AXSetVoiceSrcRatio( pVoice, 1.0f );

    AXVoiceOffsets offsets;
    memset( &offsets, 0, sizeof( offsets ) );
    offsets.dataType       = AX_VOICE_FORMAT_LPCM16;
    offsets.loopingEnabled = AX_VOICE_LOOP_ENABLED;
    offsets.loopOffset     = 0;
    offsets.endOffset      = kRingSamples - 1;
    offsets.currentOffset  = 0;
    offsets.data           = g_pRing[nIndex];
    AXSetVoiceOffsets( pVoice, &offsets );

    AXSetVoiceState( pVoice, AX_VOICE_STATE_PLAYING );

    AXVoiceEnd( pVoice );

    g_pVoice[nIndex] = pVoice;
    return true;
}

//-----------------------------------------------------------------------------
// Distance falloff and stereo pan, against the current listener.
//
// Attenuation 0 is Source's "everywhere, at full volume", which is what UI
// sounds and SF_AMBIENT_SOUND_EVERYWHERE ambients use.
//-----------------------------------------------------------------------------
void ComputeGains( const Vector &vOrigin, float flAttenuation, float flVolume,
                   float &flLeft, float &flRight )
{
    if ( flAttenuation <= 0.0f )
    {
        flLeft = flVolume;
        flRight = flVolume;
        return;
    }

    Vector vDelta = vOrigin - g_vListenerOrigin;
    const float flDist = vDelta.Length();

    // Gain falls off past a reference distance scaled by the attenuation.
    // Clamped to 1 so standing on top of a sound does not amplify it.
    const float kReference = 240.0f;
    float flGain = kReference / ( kReference + flAttenuation * flDist );
    if ( flGain > 1.0f ) flGain = 1.0f;
    if ( flGain < 0.0f ) flGain = 0.0f;

    // Pan by which side of the listener it is on. The 0.5 floor keeps a
    // hard-panned sound at half gain on its own side rather than silencing the
    // other, which is what a field of point sources needs to stay legible on a
    // television's speakers.
    float flPan = 0.0f;
    if ( flDist > 0.001f )
    {
        vDelta *= ( 1.0f / flDist );
        flPan = DotProduct( vDelta, g_vListenerRight );
    }

    flLeft  = flVolume * flGain * ( 0.5f - 0.5f * flPan );
    flRight = flVolume * flGain * ( 0.5f + 0.5f * flPan );
}

//-----------------------------------------------------------------------------
// Pick a channel. Prefers a free one; steals the one closest to its end
// otherwise, because that is the one about to stop anyway.
//-----------------------------------------------------------------------------
int AllocChannel()
{
    for ( int i = 0; i < kMaxChannels; ++i )
    {
        if ( !g_Channels[i].m_bActive )
            return i;
    }

    int nBest = -1;
    double flBestRemaining = 0.0;
    for ( int i = 0; i < kMaxChannels; ++i )
    {
        const Channel_t &ch = g_Channels[i];
        if ( !ch.m_pSound )
            continue;
        const double flRemaining = (double)ch.m_pSound->m_nFrames - ch.m_flPos;
        if ( nBest < 0 || flRemaining < flBestRemaining )
        {
            nBest = i;
            flBestRemaining = flRemaining;
        }
    }
    return nBest;
}

//-----------------------------------------------------------------------------
int StartChannel( const char *pszName, float flVolume, float flAttenuation,
                  const Vector *pOrigin, bool bLoop )
{
    if ( !g_bDeviceUp || !pszName )
        return 0;

    // A soundscript name resolves to a file, a volume and a soundlevel. The
    // script's volume multiplies the caller's rather than replacing it: the
    // caller is saying how loud this instance should be relative to the sound,
    // and the script is saying how loud the sound is.
    const char *pszFile = pszName;
    char szResolved[160];

    if ( !LooksLikeAFile( pszName ) )
    {
        ISoundEmitterSystemBase *pEmitter = Emitter();
        if ( !pEmitter )
            return 0;

        CSoundParameters params;
        if ( !pEmitter->GetParametersForSound( pszName, params, GENDER_NONE ) ||
             !params.soundname[0] )
        {
            ++g_nRefused;
            return 0;
        }

        V_strncpy( szResolved, params.soundname, sizeof( szResolved ) );
        pszFile = szResolved;

        flVolume *= params.volume;

        // Attenuation only when the caller did not state one. A soundlevel is
        // the script's opinion about how far the sound carries; a caller
        // passing 0 means "everywhere", and that is a deliberate override.
        if ( flAttenuation > 0.0f )
            flAttenuation = SNDLVL_TO_ATTN( params.soundlevel );
    }

    const Sound_t *pSnd = LoadSound( pszFile );
    if ( !pSnd )
        return 0;

    const bool bPositioned = ( pOrigin != NULL );
    const Vector vOrigin = pOrigin ? *pOrigin : Vector( 0.0f, 0.0f, 0.0f );

    float flLeft = 0.0f, flRight = 0.0f;
    ComputeGains( vOrigin, bPositioned ? flAttenuation : 0.0f, flVolume,
                  flLeft, flRight );

    // A positioned sound that is inaudible right now is still started. It is
    // placed in the world and the listener moves; refusing it here is what
    // made a map's ambient beds depend on where the camera happened to be at
    // the instant the level finished loading. A one-shot at zero volume is
    // different - nothing will ever make it audible - so that one is dropped.
    if ( !bPositioned && flLeft <= 0.0f && flRight <= 0.0f )
        return 0;

    OSUninterruptibleSpinLock_Acquire( &g_ChannelLock );

    const int nChannel = AllocChannel();
    int nGuid = 0;
    if ( nChannel >= 0 )
    {
        Channel_t &ch = g_Channels[nChannel];
        ch.m_pSound  = pSnd;
        ch.m_flPos   = 0.0;
        ch.m_flStep  = (double)pSnd->m_nRate / (double)kOutputRate;
        ch.m_flLeft  = flLeft;
        ch.m_flRight = flRight;
        ch.m_vOrigin = vOrigin;
        ch.m_flAttenuation = bPositioned ? flAttenuation : 0.0f;
        ch.m_flBaseVolume = flVolume;
        ch.m_bPositioned = bPositioned;
        ch.m_nGuid   = g_nNextGuid++;
        ch.m_bLoop   = bLoop;
        ch.m_bActive = true;
        nGuid = ch.m_nGuid;
        ++g_nStarted;
    }
    else
    {
        ++g_nDropped;
    }

    OSUninterruptibleSpinLock_Release( &g_ChannelLock );
    return nGuid;
}

} // anonymous namespace

//=============================================================================
// Public interface.
//=============================================================================

bool Init( IFileSystem *pFileSystem )
{
    if ( g_bDeviceUp )
        return true;

    g_pFileSystem = pFileSystem;

    memset( g_Channels, 0, sizeof( g_Channels ) );
    OSInitSpinLock( &g_ChannelLock );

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
        Warning( "HL2U: snd: AX did not initialise; there will be no audio\n" );
        return false;
    }

    // Aligned, and zeroed before any voice is pointed at it: the DSP would
    // otherwise start by playing whatever the heap left there.
    const uint32_t nRingBytes = kRingSamples * sizeof( int16_t );
    for ( int i = 0; i < 2; ++i )
    {
        g_pRing[i] = (int16_t *)MEMAllocFromDefaultHeapEx( nRingBytes, 64 );
        if ( !g_pRing[i] )
        {
            Warning( "HL2U: snd: could not allocate the %u-byte mix ring\n",
                     nRingBytes );
            Shutdown();
            return false;
        }
        memset( g_pRing[i], 0, nRingBytes );
        DCFlushRange( g_pRing[i], nRingBytes );
    }

    if ( !StartVoice( 0 ) || !StartVoice( 1 ) )
    {
        Shutdown();
        return false;
    }

    // Start the writer ahead of the voices; the callback keeps the gap from
    // then on, because it runs on the clock the voices drain at.
    g_nWriteOffset = (uint32_t)( kLeadFrames * AXGetInputSamplesPerFrame() ) %
                     kRingSamples;

    g_bDeviceUp = true;

    if ( AXRegisterAppFrameCallback( FrameCallback ) != 0 )
    {
        Warning( "HL2U: snd: AXRegisterAppFrameCallback failed; the mixer "
                 "would never run\n" );
        g_bDeviceUp = false;
        Shutdown();
        return false;
    }

    Msg( "HL2U: snd: AX up at %d Hz, %u samples/frame, %d mix channel(s)\n",
         (int)AXGetInputSamplesPerSec(), AXGetInputSamplesPerFrame(),
         kMaxChannels );
    return true;
}

//-----------------------------------------------------------------------------
void Shutdown()
{
    if ( AXIsInit() )
        AXDeregisterAppFrameCallback( FrameCallback );

    g_bDeviceUp = false;

    for ( int i = 0; i < 2; ++i )
    {
        if ( g_pVoice[i] )
        {
            AXSetVoiceState( g_pVoice[i], AX_VOICE_STATE_STOPPED );
            AXFreeVoice( g_pVoice[i] );
            g_pVoice[i] = NULL;
        }
    }

    for ( int i = 0; i < g_nSounds; ++i )
    {
        if ( g_Sounds[i].m_pSamples )
            MEMFreeToDefaultHeap( g_Sounds[i].m_pSamples );
    }
    g_nSounds = 0;

    for ( int i = 0; i < 2; ++i )
    {
        if ( g_pRing[i] )
        {
            MEMFreeToDefaultHeap( g_pRing[i] );
            g_pRing[i] = NULL;
        }
    }

    memset( g_Channels, 0, sizeof( g_Channels ) );
}

//-----------------------------------------------------------------------------
bool Precache( const char *pszName )
{
    return LoadSound( pszName ) != NULL;
}

bool IsPrecached( const char *pszName )
{
    char szPath[160];
    ResolvePath( pszName, szPath, sizeof( szPath ) );
    return szPath[0] && FindSound( szPath ) != NULL;
}

float Duration( const char *pszName )
{
    const Sound_t *pSnd = LoadSound( pszName );
    if ( !pSnd || pSnd->m_nRate <= 0 )
        return 0.0f;
    return (float)pSnd->m_nFrames / (float)pSnd->m_nRate;
}

//-----------------------------------------------------------------------------
int Play( const char *pszName, float flVolume )
{
    return StartChannel( pszName, flVolume, 0.0f, NULL, false );
}

int PlayAt( const char *pszName, float flVolume, float flAttenuation,
            const Vector &vOrigin )
{
    return StartChannel( pszName, flVolume, flAttenuation, &vOrigin, false );
}

int PlayLooping( const char *pszName, float flVolume, float flAttenuation,
                 const Vector &vOrigin )
{
    return StartChannel( pszName, flVolume, flAttenuation, &vOrigin, true );
}

//-----------------------------------------------------------------------------
void Stop( const char *pszName )
{
    char szPath[160];
    ResolvePath( pszName, szPath, sizeof( szPath ) );
    if ( !szPath[0] )
        return;

    OSUninterruptibleSpinLock_Acquire( &g_ChannelLock );
    for ( int i = 0; i < kMaxChannels; ++i )
    {
        Channel_t &ch = g_Channels[i];
        if ( ch.m_bActive && ch.m_pSound &&
             !Q_stricmp( ch.m_pSound->m_szName, szPath ) )
        {
            ch.m_bActive = false;
            ch.m_pSound = NULL;
        }
    }
    OSUninterruptibleSpinLock_Release( &g_ChannelLock );
}

void StopByGuid( int nGuid )
{
    if ( nGuid <= 0 )
        return;

    OSUninterruptibleSpinLock_Acquire( &g_ChannelLock );
    for ( int i = 0; i < kMaxChannels; ++i )
    {
        if ( g_Channels[i].m_nGuid == nGuid )
        {
            g_Channels[i].m_bActive = false;
            g_Channels[i].m_pSound = NULL;
        }
    }
    OSUninterruptibleSpinLock_Release( &g_ChannelLock );
}

void StopAll()
{
    OSUninterruptibleSpinLock_Acquire( &g_ChannelLock );
    for ( int i = 0; i < kMaxChannels; ++i )
    {
        g_Channels[i].m_bActive = false;
        g_Channels[i].m_pSound = NULL;
    }
    OSUninterruptibleSpinLock_Release( &g_ChannelLock );
}

bool IsPlaying( int nGuid )
{
    if ( nGuid <= 0 )
        return false;

    for ( int i = 0; i < kMaxChannels; ++i )
    {
        if ( g_Channels[i].m_nGuid == nGuid && g_Channels[i].m_bActive )
            return true;
    }
    return false;
}

int ActiveChannelCount()
{
    int n = 0;
    for ( int i = 0; i < kMaxChannels; ++i )
    {
        if ( g_Channels[i].m_bActive )
            ++n;
    }
    return n;
}

//-----------------------------------------------------------------------------
void SetListener( const Vector &vOrigin, const Vector & /*vForward*/,
                  const Vector &vRight )
{
    g_vListenerOrigin = vOrigin;
    g_vListenerRight = vRight;

    // Everything placed in the world is re-levelled against the new listener.
    //
    // Here rather than in the mix callback: this runs once a frame over at
    // most 24 channels, where the callback runs every 3 ms and holds a lock
    // the game thread also wants. A sound bed does not need its gain updated
    // at 333 Hz.
    OSUninterruptibleSpinLock_Acquire( &g_ChannelLock );
    for ( int i = 0; i < kMaxChannels; ++i )
    {
        Channel_t &ch = g_Channels[i];
        if ( !ch.m_bActive || !ch.m_bPositioned )
            continue;

        ComputeGains( ch.m_vOrigin, ch.m_flAttenuation, ch.m_flBaseVolume,
                      ch.m_flLeft, ch.m_flRight );
    }
    OSUninterruptibleSpinLock_Release( &g_ChannelLock );
}

void SetMasterVolume( float flVolume )
{
    if ( flVolume < 0.0f ) flVolume = 0.0f;
    if ( flVolume > 1.0f ) flVolume = 1.0f;
    g_flMasterVolume = flVolume;
}

//-----------------------------------------------------------------------------
void Report()
{
    Msg( "HL2U: snd: device %s - %d sound(s) resident, %d active, "
         "%d started, %d dropped, %d refused\n",
         g_bDeviceUp ? "UP" : "DOWN", g_nSounds, ActiveChannelCount(),
         g_nStarted, g_nDropped, g_nRefused );
}

//-----------------------------------------------------------------------------
void VGuiPlaySound( const char *pszFileName )
{
    Play( pszFileName, 1.0f );
}

} // namespace snd
