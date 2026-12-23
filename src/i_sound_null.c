/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *
 *  Silent sound backend for first bring-up on BREW handsets.
 *  Link this instead of i_sound.c + IAudioSource.c (CMake option
 *  BREW_SOUND=OFF). Swap back once video/input/memory are known to work.
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif
#include "doomtype.h"
#include "i_sound.h"

int snd_card = 0;
int mus_card = 0;
int detect_voices = 0;
int snd_samplerate = 11025;

void I_InitSound(void) {}
void I_ShutdownSound(void) {}
void I_SetChannels(void) {}
int  I_GetSfxLumpNum(sfxinfo_t *sfx) { (void)sfx; return -1; }
int  I_StartSound(int id, int channel, int vol, int sep, int pitch, int priority)
{ (void)id; (void)vol; (void)sep; (void)pitch; (void)priority; return channel; }
void I_StopSound(int handle) { (void)handle; }
boolean I_SoundIsPlaying(int handle) { (void)handle; return false; }
boolean I_AnySoundStillPlaying(void) { return false; }
void I_UpdateSoundParams(int handle, int vol, int sep, int pitch)
{ (void)handle; (void)vol; (void)sep; (void)pitch; }
void I_UpdateSound(void *unused, int *stream, int len)
{ (void)unused; (void)stream; (void)len; }

void I_InitMusic(void) {}
void I_ShutdownMusic(void) {}
void I_UpdateMusic(void) {}
void I_SetMusicVolume(int volume) { (void)volume; }
void I_PauseSong(int handle) { (void)handle; }
void I_ResumeSong(int handle) { (void)handle; }
int  I_RegisterSong(const void *data, size_t len) { (void)data; (void)len; return 0; }
int  I_RegisterMusic(const char *filename, musicinfo_t *music)
{ (void)filename; (void)music; return 1; }
void I_PlaySong(int handle, int looping) { (void)handle; (void)looping; }
void I_StopSong(int handle) { (void)handle; }
void I_UnRegisterSong(int handle) { (void)handle; }
