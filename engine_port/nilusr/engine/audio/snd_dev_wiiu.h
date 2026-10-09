//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Wii U (AX / sndcore2) output for Valve's software mixer.
//
// HL2U: not part of Valve's tree. Modelled on snd_dev_sdl.cpp.
//
//=====================================================================================//

#ifndef SND_DEV_WIIU_H
#define SND_DEV_WIIU_H
#pragma once

class IAudioDevice;
IAudioDevice *Audio_CreateWiiUAudioDevice( void );

#endif // SND_DEV_WIIU_H
