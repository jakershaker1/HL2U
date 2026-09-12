//=============================================================================
// snd_wiiu.h - the port's sound system.
//
// Source's own audio stack (engine/audio/private) is the closed half of the
// engine: snd_dma.cpp, the channel list, the DSP chain and the mixers are not
// in this tree, and the parts that are (snd_wave_source, the RIFF readers)
// only make sense underneath them. So this is port-owned, and deliberately
// small - it does what a renderer-shaped port can actually use:
//
//   - one output device (AX, the Wii U's audio DSP), running at 48 kHz stereo,
//   - a software mixer with a fixed number of channels,
//   - PCM WAV sources, resampled per channel.
//
// That covers Half-Life 2's content almost exactly. Sampling 300 of the 2911
// WAVs in the shipped VPKs finds format tag 1 (PCM) for every one of them -
// 8- or 16-bit, mono or stereo, at 11025/22050/44100 Hz - so nothing here
// needs a codec. The 54 .mp3 files are the music, and they are refused with
// one warning rather than silently doing nothing.
//
// What it is NOT: there is no 3D attenuation model, no DSP/reverb, no
// sentences, no soundscapes and no game DLL to drive any of them. EmitSound's
// position is used for distance falloff and stereo pan and nothing else.
//=============================================================================

#ifndef HL2U_AUDIO_SND_WIIU_H
#define HL2U_AUDIO_SND_WIIU_H

class IFileSystem;
struct Vector;

namespace snd
{

//-----------------------------------------------------------------------------
// Bring the device up. Safe to call twice; safe to call with a NULL filesystem,
// in which case every later Play is a no-op rather than a crash.
//
// Returns false if AX would not start, which is the one failure worth acting
// on - everything after it is silence either way, but only this one means the
// hardware never came up.
//-----------------------------------------------------------------------------
bool Init( IFileSystem *pFileSystem );
void Shutdown();

//-----------------------------------------------------------------------------
// Load and decode a sound now, so the first play does not pay for the file
// read. Returns false if it could not be loaded at all.
//
// Names are relative to sound/, the way every caller in Source spells them
// ("ui/buttonclick.wav"). Source's channel-prefix characters (# ( ) * etc.)
// are stripped, so a name straight out of a soundscript works.
//-----------------------------------------------------------------------------
bool Precache( const char *pszName );
bool IsPrecached( const char *pszName );

//-----------------------------------------------------------------------------
// How long a sound runs for, in seconds, loading it if it is not resident yet.
// 0 for anything that cannot be loaded - which is also what a caller sees for
// a sound that does not exist, deliberately: both mean "do not wait for it".
//-----------------------------------------------------------------------------
float Duration( const char *pszName );

//-----------------------------------------------------------------------------
// Start a sound. Volume is 0..1. Returns a guid that StopByGuid understands,
// or 0 if nothing started.
//-----------------------------------------------------------------------------
int Play( const char *pszName, float flVolume );

//-----------------------------------------------------------------------------
// The same, positioned. flAttenuation is Source's: 0 means "no falloff, play
// it at full volume everywhere", which is what UI and ambient sounds use.
//-----------------------------------------------------------------------------
int PlayAt( const char *pszName, float flVolume, float flAttenuation,
            const Vector &vOrigin );

//-----------------------------------------------------------------------------
// The same again, looping until something stops it. This is what an
// ambient_generic is: a sound bed at a place, running for the life of the map.
//-----------------------------------------------------------------------------
int PlayLooping( const char *pszName, float flVolume, float flAttenuation,
                 const Vector &vOrigin );

void Stop( const char *pszName );
void StopByGuid( int nGuid );
void StopAll();
bool IsPlaying( int nGuid );
int  ActiveChannelCount();

//-----------------------------------------------------------------------------
// Where the listener is. Panning and distance falloff are computed against
// this; call it with the camera every frame.
//-----------------------------------------------------------------------------
void SetListener( const Vector &vOrigin, const Vector &vForward,
                  const Vector &vRight );

//-----------------------------------------------------------------------------
// Master volume, 0..1. Applied in the mixer, so it affects everything already
// playing.
//-----------------------------------------------------------------------------
void SetMasterVolume( float flVolume );

//-----------------------------------------------------------------------------
// One line of census, for the log. Says whether the device is up, how many
// sounds are resident and how many channels are busy - which is what tells
// "no sound is playing" apart from "sound is playing and nothing is audible".
//-----------------------------------------------------------------------------
void Report();

//-----------------------------------------------------------------------------
// The hook vguimatsurface wants (PlaySoundFunc_t). Install it with
// IMatSystemSurface::InstallPlaySoundFunc - without it every menu click,
// rollover and dialog open calls into a null function pointer check and is
// dropped, which is most of what a main menu is supposed to sound like.
//-----------------------------------------------------------------------------
void VGuiPlaySound( const char *pszFileName );

} // namespace snd

#endif // HL2U_AUDIO_SND_WIIU_H
