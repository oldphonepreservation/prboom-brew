/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *
 *  BREW handset sound backend: Doom's music through the phone's MIDI
 *  synthesizer (IMedia, AEECLSID_MEDIAMIDI). Sound effects are silent for
 *  now. Each song's MUS lump is converted to a standard MIDI file in RAM
 *  (mmus2mid + MIDIToMidi) and handed to IMedia as a buffer.
 *
 *  Built instead of i_sound.c when the CMake option BREW_MUSIC is ON.
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "doomtype.h"
#include "doomstat.h"
#include "d_main.h"     /* nomusicparm */
#include "i_sound.h"
#include "mmus2mid.h"
#include "lprintf.h"
#include "z_zone.h"
#include "brew.h"
#include "prboom.h"

#include "AEEMedia.h"

/* ---------------------------------------------------------------- */
/* Globals the rest of PrBoom expects from the sound module          */
/* ---------------------------------------------------------------- */

int snd_card = 0;          /* settings table overwrites these */
int mus_card = 0;
int detect_voices = 0;
int snd_samplerate = 11025;

extern int mus_pause_opt;  /* m_misc.c: 0 stop, 1 pause, 2 keep playing */

/* ---------------------------------------------------------------- */
/* Music state                                                       */
/* ---------------------------------------------------------------- */

/* Song changes (and switching to/from the silent song at volume 0) use a
 * freshly created IMedia each time: on the Casio C781, Stop followed by
 * new data on the same player left it refusing Play (EBADSTATE), while a
 * new player always worked. Loop restarts reuse the player, and fall back
 * to a fresh one if Play keeps failing. */

#define SONG_HANDLE    1     /* only one song is registered at a time */
#define PLAY_RETRIES   30    /* 3 s of retries in all */
#define REOPEN_AFTER   10    /* retries before trying a fresh player */
#define RETRY_MS       100

static IMedia  *s_media = NULL;
static UBYTE   *s_midi = NULL;    /* song as a MIDI file, must outlive playback */
static int      s_midiLen = 0;
static const void *s_cur = NULL;  /* data the player holds (song or silent song) */
static uint32   s_curLen = 0;
static boolean  s_looping = false;
static boolean  s_wantPlay = false; /* a play (or loop restart) is pending */
static boolean  s_paused = false;
static int      s_retries = 0;
static int      s_volume = 8;       /* Doom scale 0..15 */
static boolean  s_silent = false;   /* volume 0: the silent song is playing */
static boolean  s_inited = false;
static int      s_notifyLogs = 0;
static boolean  s_playOnResume = false; /* player was replaced while paused */
/* Neither test phone sends the end-of-song notification, so playback is
 * also watched by polling IMEDIA_GetState from the main loop. */
static boolean  s_expectPlaying = false; /* Play succeeded and nothing stopped it */
static unsigned s_playStartMs = 0;
static int      s_notPlayingPolls = 0;
static boolean  s_checkedStart = false;  /* the 1-second check after Play done */
static int      s_stateLogs = 0;
static unsigned s_lastSfxMs = 0;     /* when a sound effect last started (0 = none yet) */
static int      s_quickStops = 0;   /* "stopped right after starting" in a row */
static boolean  s_pollOff = false;  /* GetState looks unreliable on this phone */
#define SONG_START_DELAY_MS 300  /* let sound effects finish stopping first */
#define NOT_PLAYING_POLLS   5    /* ~5 frames not playing = song ended or died */

/* A 20-second MIDI file nobody can hear: one note at velocity 1 on a
 * channel whose volume and expression are 0. At music volume 0 it plays
 * (looped) instead of the song: on phones that mix sound effects through
 * the MIDI synth, a paused or zero-volume player silences the effects too.
 * (A song with no notes at all ended at once on the ZTE E520.) */
static const UBYTE s_silentMidi[] = {
  'M','T','h','d', 0,0,0,6,  0,0,  0,1,  0,96,       /* format 0, 1 track, 96 ppq */
  'M','T','r','k', 0,0,0,28,
  0x00, 0xFF,0x51,0x03, 0x07,0xA1,0x20,             /* tempo 120 bpm */
  0x00, 0xB0,0x07,0x00,                              /* channel volume 0 */
  0x00, 0xB0,0x0B,0x00,                              /* expression 0 */
  0x00, 0x90,0x3C,0x01,                              /* note on, velocity 1 */
  0x9E,0x00, 0x80,0x3C,0x00,                         /* 3840 ticks (20 s): note off */
  0x00, 0xFF,0x2F,0x00                               /* end of track */
};

static void Music_TryPlay(void *unused);
static void Media_ShareChannel(IMedia *m, const char *what);

/* ---- optional sound.cfg (next to the module) ------------------------
 * Lets a phone that struggles with sound effects be tuned without a
 * rebuild. Lines are "name = value"; # starts a comment line.
 *   music      = on | off    MIDI music
 *   sfx        = on | off    sound effects
 *   musicshare = on | off    ask the phone to share its audio channel
 *   sfxshare   = on | off      (IMEDIA_EnableChannelShare) for each
 *   bits       = 8 | 16      sample size of the sound effects handed over
 *   players    = 1..16       most sound effects played at once (0 = the
 *                            build's default); 1 for single-voice phones */
static boolean s_cfgShareMusic = TRUE, s_cfgShareSfx = TRUE;
static int     s_cfgBits = 8;
static int     s_cfgPlayers = 0;

static int Cfg_Low(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static boolean Cfg_Eq(const char *a, const char *b)
{
  while (*a && *b)
    if (Cfg_Low(*a++) != Cfg_Low(*b++))
      return FALSE;
  return *a == *b;
}
static boolean Cfg_On(const char *v, boolean def)
{
  if (Cfg_Eq(v, "on") || Cfg_Eq(v, "yes") || Cfg_Eq(v, "1")) return TRUE;
  if (Cfg_Eq(v, "off") || Cfg_Eq(v, "no") || Cfg_Eq(v, "0")) return FALSE;
  return def;
}

static void Sound_LoadConfig(void)
{
  static char buf[4096];
  IFile *f;
  int n;
  char *p, *eol;

  lprintf(LO_INFO, "sound: looking for fs:/~/sound.cfg\n");
  if (IFILEMGR_Test(pApp->m_pIFileMgr, "fs:/~/sound.cfg") != SUCCESS)
  {
    lprintf(LO_INFO, "sound: no sound.cfg (it must be named exactly that, in lower case, "
            "next to the module)\n");
    return;
  }
  f = IFILEMGR_OpenFile(pApp->m_pIFileMgr, "fs:/~/sound.cfg", _OFM_READ);
  if (!f)
  {
    lprintf(LO_WARN, "sound.cfg: found but could not be opened\n");
    return;
  }
  n = (int)IFILE_Read(f, buf, sizeof buf - 1);
  IFILE_Release(f);
  lprintf(LO_WARN, "sound.cfg: read %d bytes\n", n);
  if (n <= 0)
    return;
  if (n >= (int)sizeof buf - 1)
    lprintf(LO_WARN, "sound.cfg: longer than %d bytes, the rest is ignored\n", (int)sizeof buf - 1);
  buf[n] = '\0';
  for (p = buf; *p; p = eol)
  {
    char *k = p, *v, *e;
    eol = p;
    while (*eol && *eol != '\n' && *eol != '\r') eol++;
    if (*eol)
      *eol++ = '\0';
    while (*k == ' ' || *k == '\t') k++;
    if (!*k || *k == '#')
      continue;
    for (v = k; *v && *v != '='; v++) ;
    if (!*v)
    {
      lprintf(LO_WARN, "sound.cfg: ignoring a line without '='\n");
      continue;
    }
    *v++ = '\0';
    for (e = k + strlen(k); e > k && (e[-1] == ' ' || e[-1] == '\t'); e--) ;
    *e = '\0';
    while (*v == ' ' || *v == '\t') v++;
    for (e = v + strlen(v); e > v && (e[-1] == ' ' || e[-1] == '\t'); e--) ;
    *e = '\0';

    if (Cfg_Eq(k, "music"))           nomusicparm = !Cfg_On(v, !nomusicparm);
    else if (Cfg_Eq(k, "sfx"))        nosfxparm = !Cfg_On(v, !nosfxparm);
    else if (Cfg_Eq(k, "musicshare")) s_cfgShareMusic = Cfg_On(v, TRUE);
    else if (Cfg_Eq(k, "sfxshare"))   s_cfgShareSfx = Cfg_On(v, TRUE);
    else if (Cfg_Eq(k, "bits"))       s_cfgBits = Cfg_Eq(v, "16") ? 16 : 8;
    else if (Cfg_Eq(k, "players"))
    {
      int n = 0;
      const char *q = v;
      while (*q >= '0' && *q <= '9' && n < 1000) n = n * 10 + (*q++ - '0');
      if (q == v || *q)
      {
        lprintf(LO_WARN, "sound.cfg: players needs a number from 1 to 16, got '%s'\n", v);
        continue;
      }
      if (n < 1) n = 1;
      if (n > 16) n = 16;
      s_cfgPlayers = n;
    }
    else
    {
      lprintf(LO_WARN, "sound.cfg: unknown setting '%s'\n", k);
      continue;
    }
    lprintf(LO_WARN, "sound.cfg: %s = %s\n", k, v);
  }
}
static void Music_Notify(void *user, AEEMediaCmdNotify *n);

static void Music_CancelPending(void)
{
  s_wantPlay = false;
  s_expectPlaying = false;
  ISHELL_CancelTimer(pApp->a.m_pIShell, Music_TryPlay, NULL);
}

static void Music_CloseMedia(void)
{
  Music_CancelPending();
  if (s_media)
  {
    IMEDIA_RegisterNotify(s_media, NULL, NULL);
    IMEDIA_Stop(s_media);
    IMEDIA_Release(s_media);
    s_media = NULL;
  }
}

/* Replace the player with a new one holding data. */
static boolean Music_Open(const void *data, uint32 len)
{
  AEEMediaData md;
  int ret;

  Music_CloseMedia();
  s_cur = data;
  s_curLen = len;
  if (ISHELL_CreateInstance(pApp->a.m_pIShell, AEECLSID_MEDIAMIDI,
                            (void **)&s_media) != SUCCESS || !s_media)
  {
    lprintf(LO_WARN, "music: no MIDI player on this phone\n");
    s_media = NULL;
    return false;
  }
  IMEDIA_RegisterNotify(s_media, Music_Notify, NULL);
  Media_ShareChannel(s_media, "music");

  md.clsData = MMD_BUFFER;
  md.pData = (void *)data;
  md.dwSize = len;
  ret = IMEDIA_SetMediaData(s_media, &md);
  if (ret != SUCCESS)
  {
    lprintf(LO_WARN, "music: IMEDIA_SetMediaData failed (%d)\n", ret);
    Music_CloseMedia();
    return false;
  }
  return true;
}

static void Music_SetPlayerVolume(void)
{
  if (s_media)
    IMEDIA_SetVolume(s_media, (uint16)(s_silent ? AEE_MAX_VOLUME / 2
                                                : s_volume * AEE_MAX_VOLUME / 15));
}

static void Music_RequestPlay(int delayMs)
{
  s_wantPlay = true;
  s_retries = 0;
  ISHELL_CancelTimer(pApp->a.m_pIShell, Music_TryPlay, NULL);
  ISHELL_SetTimer(pApp->a.m_pIShell, delayMs, Music_TryPlay, NULL);
}

/* Start playback, retrying from a timer: some phones need a moment after
 * SetMediaData. After REOPEN_AFTER failures, try a fresh player once. */
static void Music_TryPlay(void *unused)
{
  int ret;

  (void)unused;
  if (!s_media || !s_wantPlay)
    return;

  ret = IMEDIA_Play(s_media);
  if (ret == SUCCESS)
  {
    s_wantPlay = false;
    s_expectPlaying = true;
    s_playStartMs = BREW_GetTicks();
    s_notPlayingPolls = 0;
    s_checkedStart = false;
    if (s_retries)
      lprintf(LO_INFO, "music: playing after %d retries\n", s_retries);
    Music_SetPlayerVolume(); /* some phones reset volume on play */
    return;
  }

  ++s_retries;
  if (s_retries == REOPEN_AFTER)
  {
    lprintf(LO_INFO, "music: Play refused (%d), trying a fresh player\n", ret);
    if (!Music_Open(s_cur, s_curLen))
      return;
    s_wantPlay = true;
  }
  if (s_retries <= PLAY_RETRIES)
    ISHELL_SetTimer(pApp->a.m_pIShell, RETRY_MS, Music_TryPlay, NULL);
  else
  {
    lprintf(LO_WARN, "music: IMEDIA_Play failed (%d), giving up\n", ret);
    s_wantPlay = false;
  }
}

/* Load other data (song or silent song) into a fresh player and play it. */
static void Music_Switch(const void *data, uint32 len, const char *what)
{
  lprintf(LO_INFO, "music: switching to %s\n", what);
  s_quickStops = 0;
  s_pollOff = false;
  if (!Music_Open(data, len))
    return;
  if (s_paused)
    s_playOnResume = true;   /* a new player can't be "resumed" */
  else
    Music_RequestPlay(0);
}

/* Volume 0 swaps in the silent song instead of muting the player. */
static void Music_ApplyVolume(void)
{
  if (!s_media && !s_cur)
    return;
  if (s_volume == 0 && !s_silent)
  {
    s_silent = true;
    Music_Switch(s_silentMidi, sizeof s_silentMidi, "the silent song (volume 0)");
  }
  else if (s_volume > 0 && s_silent && s_midi)
  {
    s_silent = false;
    Music_Switch(s_midi, (uint32)s_midiLen, "the song (it restarts)");
  }
  else
    Music_SetPlayerVolume();
}

/* IMedia status callback. Called from the BREW event loop. */
static void Music_Notify(void *user, AEEMediaCmdNotify *n)
{
  (void)user;
  if (!n)
    return;
  if (s_notifyLogs < 8)
  {
    s_notifyLogs++;
    lprintf(LO_INFO, "music: notification cmd %d status %d\n", n->nCmd, n->nStatus);
  }
  if (n->nCmd != MM_CMD_PLAY || n->nStatus != MM_STATUS_DONE)
    return;
  /* end of song: restart it from a timer, not from inside the callback */
  if ((s_looping || s_silent) && !s_paused)
  {
    s_expectPlaying = false;
    Music_RequestPlay(0);
  }
}

static void Music_Release(void)
{
  Music_CloseMedia();
  if (s_midi)
  {
    free(s_midi);
    s_midi = NULL;
    s_midiLen = 0;
  }
  s_cur = NULL;
  s_curLen = 0;
  s_looping = false;
  s_paused = false;
  s_silent = false;
  s_playOnResume = false;
}

/* Called every frame. Detects a song that has stopped playing without
 * telling us (end of song on these phones, or knocked out by the sound
 * effects starting/stopping) and starts it again on a fresh player. */
static void Music_Poll(void)
{
  boolean changing = FALSE;
  int st;
  unsigned now;

  if (!s_media || !s_expectPlaying || s_paused || s_pollOff)
    return;

  st = IMEDIA_GetState(s_media, &changing);
  now = BREW_GetTicks();

  if (!s_checkedStart && now - s_playStartMs >= 1000)
  {
    s_checkedStart = true;
    if (s_stateLogs < 6)
    {
      s_stateLogs++;
      lprintf(LO_INFO, "music: 1 s after Play the player is %s (state %d%s)\n",
              st == MM_STATE_PLAY ? "playing" : "NOT playing", st,
              changing ? ", changing" : "");
    }
  }

  if (changing || st == MM_STATE_PLAY || st == MM_STATE_PLAY_PAUSE)
  {
    s_notPlayingPolls = 0;
    if (st == MM_STATE_PLAY && now - s_playStartMs >= 2000)
      s_quickStops = 0;   /* it really plays: not a quick stop */
    return;
  }
  if (++s_notPlayingPolls < NOT_PLAYING_POLLS)
    return;

  s_expectPlaying = false;
  if (!(s_looping || s_silent))
    return; /* a one-shot song (intermission etc.) simply ended */

  if (now - s_playStartMs < 2000)
  {
    if (++s_quickStops >= 3)
    {
      lprintf(LO_WARN, "music: player keeps stopping right away (state %d); "
              "not restarting this song\n", st);
      if (s_lastSfxMs && now - s_lastSfxMs < 5000)
        lprintf(LO_WARN, "music: gave up on the song; a sound effect started %u ms ago, so "
                "this phone probably cannot play MIDI music and sound effects together "
                "(set 'sfx = off' or 'music = off' in sound.cfg)\n", now - s_lastSfxMs);
      else
        lprintf(LO_WARN, "music: gave up on the song; no sound effect was playing, so the "
                "music player itself is refusing to keep playing\n");
      s_pollOff = true;
      return;
    }
    lprintf(LO_INFO, "music: player stopped right after starting (state %d), using a fresh one\n", st);
  }
  else if (s_stateLogs < 12)
  {
    s_stateLogs++;
    lprintf(LO_INFO, "music: song ended (state %d), looping\n", st);
  }
  if (Music_Open(s_cur, s_curLen))
    Music_RequestPlay(0);
}

/* ---------------------------------------------------------------- */
/* Music interface                                                   */
/* ---------------------------------------------------------------- */

void I_InitMusic(void)
{
  s_inited = true;
  lprintf(LO_INFO, "I_InitMusic: MIDI music through IMedia\n");
}

void I_ShutdownMusic(void)
{
  if (!s_inited)
    return;
  Music_Release();
  s_inited = false;
}

void I_UpdateMusic(void)
{
}

void I_SetMusicVolume(int volume)
{
  if (volume < 0)
    volume = 0;
  if (volume > 15)
    volume = 15;
  s_volume = volume;
  Music_ApplyVolume();
}

/* PrBoom asks for an external music file first; there isn't one. */
int I_RegisterMusic(const char *filename, musicinfo_t *music)
{
  (void)filename;
  (void)music;
  return 1; /* "failed": use the MUS lump via I_RegisterSong */
}

int I_RegisterSong(const void *data, size_t len)
{
  if (!s_inited)
    return 0;

  Music_Release(); /* one song at a time */

  if (len >= 4 && memcmp(data, "MUS\x1a", 4) == 0)
  {
    MIDI *mid = malloc(sizeof(MIDI));
    int err;

    if (!mid)
      return 0;
    memset(mid, 0, sizeof(MIDI)); /* free_mididata must not see garbage */
    err = mmus2mid((const UBYTE *)data, mid, 89, 0);
    if (err == 0)
      err = MIDIToMidi(mid, &s_midi, &s_midiLen);
    free_mididata(mid);
    free(mid);
    if (err != 0 || !s_midi)
    {
      lprintf(LO_WARN, "music: MUS to MIDI conversion failed (%d)\n", err);
      s_midi = NULL;
      return 0;
    }
  }
  else if (len >= 4 && memcmp(data, "MThd", 4) == 0)
  {
    /* PWADs may carry standard MIDI files already */
    s_midi = malloc(len);
    if (!s_midi)
      return 0;
    memcpy(s_midi, data, len);
    s_midiLen = (int)len;
  }
  else
  {
    lprintf(LO_WARN, "music: unknown music lump format\n");
    return 0;
  }

  lprintf(LO_INFO, "music: song registered, %d bytes of MIDI\n", s_midiLen);
  return SONG_HANDLE;
}

void I_PlaySong(int handle, int looping)
{
  if (handle != SONG_HANDLE || !s_midi)
    return;
  s_looping = looping ? true : false;
  s_paused = false;
  s_silent = (s_volume == 0); /* volume 0: keep the synth running silently */
  s_quickStops = 0;             /* polling guard is per song */
  s_pollOff = false;
  if (s_silent ? Music_Open(s_silentMidi, sizeof s_silentMidi)
               : Music_Open(s_midi, (uint32)s_midiLen))
    Music_RequestPlay(SONG_START_DELAY_MS);
}

void I_StopSong(int handle)
{
  (void)handle;
  if (!s_media)
    return;
  s_looping = false;
  s_paused = false;
  Music_CancelPending();
  IMEDIA_Stop(s_media);
}

void I_UnRegisterSong(int handle)
{
  (void)handle;
  Music_Release();
}

void I_PauseSong(int handle)
{
  if (!s_media)
    return;
  switch (mus_pause_opt)
  {
  case 0:
    I_StopSong(handle);
    break;
  case 1:
    s_paused = true;
    Music_CancelPending();
    IMEDIA_Pause(s_media);
    break;
  default:
    break;
  }
}

void I_ResumeSong(int handle)
{
  if (!s_media)
    return;
  switch (mus_pause_opt)
  {
  case 0:
    I_PlaySong(handle, 1);
    break;
  case 1:
    s_paused = false;
    if (s_playOnResume)
    {
      s_playOnResume = false;
      Music_RequestPlay(0);
    }
    else
    {
      IMEDIA_Resume(s_media);
      s_expectPlaying = true;
      s_playStartMs = BREW_GetTicks();
      s_notPlayingPolls = 0;
      s_checkedStart = true;
    }
    break;
  default:
    break;
  }
}

/* ---------------------------------------------------------------- */
/* Sound effects                                                     */
/* ---------------------------------------------------------------- */

#ifdef BREW_SFX
/* Experimental: each Doom sound is turned into a WAV file in RAM (once,
 * on first use) and played by one of a few PCM IMedia players. On the
 * phones tested, the PCM players are mixed through the MIDI synthesizer
 * (IMEDIA_EnableChannelShare), so the music player must keep running.
 *
 * A player is only given a new sound once the phone has confirmed the
 * previous one stopped (its notify callback); calling SetMediaData during
 * a Stop fails, and re-creating players in a hurry left the audio driver
 * looping a buffer (a stuck buzz). Players are kept for the whole game. */

#include "sounds.h"
#include "w_wad.h"

#ifndef BREW_SFX_CHANNELS
#define BREW_SFX_CHANNELS 8
#endif
#if BREW_SFX_CHANNELS > 16
#error BREW_SFX_CHANNELS is limited to 16
#endif
#define SFX_MAX_PLAYERS 16 /* sound.cfg can raise or lower the count up to this */

#define SFX_LATE_START_MS 250 /* a phone may take this long to start a sound */
#define SFX_OVERRUN_MS  400  /* grace after a sound's length before Stop */
#define SFX_STOPWAIT_MS 300  /* how long to wait for the phone to confirm a Stop */
#define SFX_SETTLE_DROP_MS  500  /* a sound waiting this long for a busy player is dropped */
#define SFX_SETTLE_RESET_MS 3000 /* a player busy ("changing") this long is replaced */

enum { SFX_IDLE, SFX_PLAYING, SFX_STOPPING };

typedef struct
{
  IMedia  *media;
  int      state;
  int      handle;     /* handle of the sound playing, or queued after a stop */
  int      priority;   /* its Doom priority: lower = more important */
  unsigned started;    /* start order, to replace the oldest on ties */
  unsigned deadline;   /* ms: PLAYING -> expected end + grace; STOPPING -> give up waiting */
  unsigned startMs;    /* when Play was accepted */
  int      failures;   /* consecutive start failures */
  boolean  wasStopped; /* IMEDIA_Stop was called on this player */
  boolean  used;       /* has played a sound */
  boolean  sawPlay;    /* the phone has reported this sound as playing */
  int      lenMs;      /* length of the sound handed to Play */
  unsigned waitSince;  /* ms when we started waiting for it to settle, 0 = not */
  /* sound waiting for this player to finish stopping */
  int      pendId, pendVol, pendHandle, pendPrio;
} sfxchan_t;

static sfxchan_t s_chan[SFX_MAX_PLAYERS];
static int       s_players = BREW_SFX_CHANNELS; /* lowered if the phone refuses more */
static unsigned  s_handleSeq = 0;
static UBYTE    *s_wav[NUMSFX];
static int       s_wavLen[NUMSFX];
static int       s_wavMs[NUMSFX];
static int       s_sfxLogs = 0;   /* rate-limit the log */
static int       s_sfxPlays = 0;
static boolean   s_loggedShareSfx = false, s_loggedShareMusic = false;
/* Set when a player that has already played (or was stopped) refuses a
 * new sound with EBADSTATE, as on the Casio C781 and ZTE E520: there each
 * player plays only once. From then on every player is replaced by a fresh
 * one as soon as its sound ends by itself, sounds are never cut off (a
 * sound the engine stops just plays out), and a new sound only takes a
 * free player. Players are never released while playing. */
static boolean   s_stopBreaks = false;
#ifndef EBADSTATE
#define EBADSTATE 13
#endif

#define SFX_LOG(...) do { if (s_sfxLogs < 24) { s_sfxLogs++; lprintf(LO_INFO, __VA_ARGS__); } } while (0)

/* Some phones lock up completely when they are first asked to play a sound
 * effect (the LG VX5500 did). Before the first sound a marker file is
 * written; it is removed again once the game has run on for a couple of
 * seconds. If the marker is still there at the next start, the last run
 * froze (or was killed) at that point, so sound effects are switched off
 * with a second file, sfx.off, which can be deleted to try again. */
#define SFX_TRY_FILE  "fs:/~/sfx.try"
#define SFX_OFF_FILE  "fs:/~/sfx.off"
#define SFX_TRY_OK_MS 2000
static boolean   s_sfxDisabled = false;
static boolean   s_tryMarked = false, s_tryCleared = false;
static unsigned  s_tryAt = 0;
static int       s_traceLogs = 0;
#define SFX_TRACE(...) do { if (s_traceLogs < 14) { s_traceLogs++; lprintf(LO_INFO, __VA_ARGS__); } } while (0)

static void Sfx_Touch(const char *path)
{
  IFile *f = IFILEMGR_OpenFile(pApp->m_pIFileMgr, path, _OFM_CREATE);
  if (f)
    IFILE_Release(f);
}

static void Put16(UBYTE *p, unsigned v) { p[0] = (UBYTE)v; p[1] = (UBYTE)(v >> 8); }
static void Put32(UBYTE *p, unsigned long v)
{
  p[0] = (UBYTE)v; p[1] = (UBYTE)(v >> 8); p[2] = (UBYTE)(v >> 16); p[3] = (UBYTE)(v >> 24);
}

/* DMX sound lump -> 8-bit mono WAV. Read with byte loads: lump data must
 * not be assumed aligned for 16/32-bit reads on ARM926. */
static boolean Sfx_Load(int id)
{
  int lump = S_sfx[id].lumpnum;
  const UBYTE *d;
  int len, fmt, rate;
  unsigned long n, bytes;
  const UBYTE *src;
  UBYTE *wav;

  if (lump < 0)
    return false;
  len = W_LumpLength(lump);
  if (len < 8)
    return false;

  d = W_CacheLumpNum(lump);
  fmt = d[0] | (d[1] << 8);
  rate = d[2] | (d[3] << 8);
  n = (unsigned long)d[4] | ((unsigned long)d[5] << 8) |
      ((unsigned long)d[6] << 16) | ((unsigned long)d[7] << 24);
  if (fmt != 3 || rate == 0)
  {
    W_UnlockLumpNum(lump);
    SFX_LOG("sfx: %s is not a DMX sound\n", S_sfx[id].name);
    return false;
  }
  if (n > (unsigned long)(len - 8))
    n = len - 8;
  src = d + 8;
  if (n > 32)
  {
    src += 16; /* DMX pads each sound with 16 bytes at both ends */
    n -= 32;
  }

  bytes = (s_cfgBits == 16) ? 2 * n : n;
  wav = malloc(44 + bytes);
  if (!wav)
  {
    W_UnlockLumpNum(lump);
    return false;
  }
  memcpy(wav, "RIFF", 4);
  Put32(wav + 4, 36 + bytes);
  memcpy(wav + 8, "WAVEfmt ", 8);
  Put32(wav + 16, 16);       /* fmt chunk size */
  Put16(wav + 20, 1);        /* PCM */
  Put16(wav + 22, 1);        /* mono */
  Put32(wav + 24, rate);
  Put32(wav + 28, (unsigned long)rate * (s_cfgBits == 16 ? 2 : 1));
  Put16(wav + 32, s_cfgBits == 16 ? 2 : 1);  /* block align */
  Put16(wav + 34, s_cfgBits);                /* bits per sample */
  memcpy(wav + 36, "data", 4);
  Put32(wav + 40, bytes);
  if (s_cfgBits == 16)
  {
    unsigned long k;
    for (k = 0; k < n; k++)  /* unsigned 8 bit -> signed 16 bit */
      Put16(wav + 44 + 2 * k, (unsigned)(((int)src[k] - 128) * 256) & 0xffff);
  }
  else
    memcpy(wav + 44, src, n);
  W_UnlockLumpNum(lump);

  s_wav[id] = wav;
  s_wavLen[id] = (int)(44 + bytes);
  s_wavMs[id] = (int)(n * 1000UL / (unsigned long)rate);
  return true;
}

static void Media_ShareChannel(IMedia *m, const char *what)
{
  boolean *logged = (what[0] == 'm') ? &s_loggedShareMusic : &s_loggedShareSfx;
  if (what[0] == 'm' ? !s_cfgShareMusic : !s_cfgShareSfx)
  {
    (void)m;
    return;   /* switched off in sound.cfg */
  }
#ifdef IMEDIA_EnableChannelShare
  int ret = IMEDIA_EnableChannelShare(m, TRUE);
  if (!*logged || ret != SUCCESS)
    SFX_LOG("sfx: channel share for %s: %s (%d)\n", what,
            ret == SUCCESS ? "ok" : "refused", ret);
#else
  (void)m;
  if (!*logged)
    SFX_LOG("sfx: channel share for %s: not in this SDK's headers\n", what);
#endif
  *logged = true;
}

static void Sfx_StartPending(void *user);

static void Sfx_Notify(void *user, AEEMediaCmdNotify *n)
{
  sfxchan_t *c = (sfxchan_t *)user;
  if (!c || !n || n->nCmd != MM_CMD_PLAY)
    return;
  if (n->nStatus != MM_STATUS_DONE && n->nStatus != MM_STATUS_ABORT)
    return;

  if (c->pendId > 0)
  {
    /* the player is free now: start the queued sound from a timer, not
     * from inside the media callback */
    ISHELL_SetTimer(pApp->a.m_pIShell, 0, Sfx_StartPending, c);
    c->deadline = BREW_GetTicks() + SFX_STOPWAIT_MS;
  }
  else
    c->state = SFX_IDLE;
}

static boolean Sfx_OpenChannel(sfxchan_t *c)
{
  SFX_TRACE("sfx: opening player %d\n", (int)(c - s_chan));
  if (ISHELL_CreateInstance(pApp->a.m_pIShell, AEECLSID_MEDIAPCM,
                            (void **)&c->media) != SUCCESS || !c->media)
  {
    c->media = NULL;
    return false;
  }
  SFX_TRACE("sfx: player %d created\n", (int)(c - s_chan));
  IMEDIA_RegisterNotify(c->media, Sfx_Notify, c);
  Media_ShareChannel(c->media, "a sound player");
  c->wasStopped = false;
  c->used = false;
  c->waitSince = 0;
  return true;
}

static void Sfx_CloseChannel(sfxchan_t *c)
{
  ISHELL_CancelTimer(pApp->a.m_pIShell, Sfx_StartPending, c);
  if (c->media)
  {
    IMEDIA_RegisterNotify(c->media, NULL, NULL);
    IMEDIA_Stop(c->media);
    IMEDIA_Release(c->media);
    c->media = NULL;
  }
  c->state = SFX_IDLE;
  c->pendId = 0;
}

/* Last resort: a player that won't confirm a Stop or keeps failing. */
static void Sfx_ResetChannel(sfxchan_t *c, const char *why)
{
  if (why)
    SFX_LOG("sfx: resetting player %d (%s)\n", (int)(c - s_chan), why);
  Sfx_CloseChannel(c);
  c->failures = 0;
  Sfx_OpenChannel(c);
}

/* Hand a sound to an idle player. */
/* Park a sound on a player that isn't ready yet; housekeeping starts it
 * once the player has settled, or drops it after SFX_SETTLE_DROP_MS. */
static boolean Sfx_Wait(sfxchan_t *c, int id, int vol, int handle, int prio)
{
  unsigned now = BREW_GetTicks();
  if (!c->waitSince)
    c->waitSince = now;
  c->state = SFX_STOPPING;     /* "busy, sound queued" */
  c->deadline = now + 50;      /* look again soon */
  c->pendId = id;
  c->pendVol = vol;
  c->pendHandle = handle;
  c->pendPrio = prio;
  c->handle = handle;
  c->priority = prio;
  c->started = (unsigned)handle >> 4;
  return true;
}

static boolean Sfx_Begin(sfxchan_t *c, int id, int vol, int handle, int prio)
{
  AEEMediaData md;
  boolean chg = FALSE;
  int ret;

  /* A player still setting itself up (a fresh one, or one finishing a
   * stop) rejects sounds, and releasing it in that state is what left the
   * C781 looping a buffer. Wait for it instead. */
  IMEDIA_GetState(c->media, &chg);
  if (chg)
    return Sfx_Wait(c, id, vol, handle, prio);

  md.clsData = MMD_BUFFER;
  md.pData = s_wav[id];
  md.dwSize = (uint32)s_wavLen[id];
  SFX_TRACE("sfx: player %d SetMediaData (%s)\n", (int)(c - s_chan), S_sfx[id].name);
  ret = IMEDIA_SetMediaData(c->media, &md);
  SFX_TRACE("sfx: SetMediaData returned %d\n", ret);
  if (ret == SUCCESS)
  {
    SFX_TRACE("sfx: SetVolume\n");
    IMEDIA_SetVolume(c->media, (uint16)(vol * AEE_MAX_VOLUME / 127));
    SFX_TRACE("sfx: Play\n");
    ret = IMEDIA_Play(c->media);
    SFX_TRACE("sfx: Play returned %d\n", ret);
  }
  if (ret != SUCCESS)
  {
    int st = IMEDIA_GetState(c->media, &chg);
    if (chg)  /* became busy meanwhile: not a real failure, wait */
      return Sfx_Wait(c, id, vol, handle, prio);
    SFX_LOG("sfx: player %d could not start %s (%d; player state %d%s)\n",
            (int)(c - s_chan), S_sfx[id].name, ret, st, chg ? ", changing" : "");
    c->state = SFX_IDLE;
    if (ret == EBADSTATE && (c->wasStopped || c->used))
    {
      if (!s_stopBreaks)
      {
        s_stopBreaks = true;
        lprintf(LO_INFO, "sfx: this phone's sound players only play once; "
                "each sound gets a fresh player and sounds play out\n");
      }
      Sfx_ResetChannel(c, NULL);
      if (c->media && !c->used)
        return Sfx_Begin(c, id, vol, handle, prio); /* once, on the fresh player */
      return false;
    }
    if (++c->failures >= 3)
      Sfx_ResetChannel(c, "3 failed starts");
    return false;
  }

  c->failures = 0;
  c->waitSince = 0;
  c->used = true;
  c->sawPlay = false;
  c->lenMs = s_wavMs[id];
  c->state = SFX_PLAYING;
  c->handle = handle;
  c->priority = prio;
  c->started = (unsigned)handle >> 4;
  c->startMs = BREW_GetTicks();
  s_lastSfxMs = c->startMs ? c->startMs : 1;
  c->deadline = c->startMs + s_wavMs[id] + SFX_OVERRUN_MS;
  if (s_sfxPlays++ < 3)
    lprintf(LO_INFO, "sfx: playing %s on player %d (%d bytes, %d ms)\n",
            S_sfx[id].name, (int)(c - s_chan), s_wavLen[id], s_wavMs[id]);
  return true;
}

static void Sfx_StartPending(void *user)
{
  sfxchan_t *c = (sfxchan_t *)user;
  int id = c->pendId;

  if (id <= 0 || !c->media)
    return;
  c->pendId = 0;
  c->state = SFX_IDLE;
  Sfx_Begin(c, id, c->pendVol, c->pendHandle, c->pendPrio);
}

/* Called whenever the engine checks on sounds (every tic): catch sounds
 * that should have ended and players whose Stop was never confirmed. */
static void Sfx_Housekeeping(void)
{
  static unsigned last = 0;
  unsigned now = BREW_GetTicks();
  int i;

  if (s_tryMarked && !s_tryCleared && now - s_tryAt >= SFX_TRY_OK_MS)
  {
    s_tryCleared = true;
    IFILEMGR_Remove(pApp->m_pIFileMgr, SFX_TRY_FILE);
    SFX_TRACE("sfx: first sound survived, marker removed\n");
  }
  if (now == last)
    return;   /* the engine asks once per channel per tic */
  last = now;

  for (i = 0; i < s_players; i++)
  {
    sfxchan_t *c = &s_chan[i];
    boolean chg = FALSE;
    int st;

    if (!c->media || c->state == SFX_IDLE)
      continue;

    /* No end/stop notifications on the test phones: ask the player. A
     * sound that ended by itself frees the player without a Stop. */
    st = IMEDIA_GetState(c->media, &chg);
    if (st == MM_STATE_PLAY || st == MM_STATE_PLAY_PAUSE)
      c->sawPlay = true;
    /* A phone can take a while to report a sound as playing (a slow
     * frame, a level starting). Not seeing it play yet is not the same as
     * it being over, and releasing a player that is still starting is what
     * makes the C781 buzz. So a PLAYING sound counts as ended only once the
     * phone has been seen playing it and has stopped, or once it is well
     * past the sound's length. */
    if (!chg && st != MM_STATE_PLAY && st != MM_STATE_PLAY_PAUSE &&
        (c->state == SFX_STOPPING ||
         (c->sawPlay && now - c->startMs >= 60) ||
         now - c->startMs >= (unsigned)c->lenMs + SFX_LATE_START_MS))
    {
      ISHELL_CancelTimer(pApp->a.m_pIShell, Sfx_StartPending, c);
      c->waitSince = 0;
      if (s_stopBreaks && (c->used || c->wasStopped))
      {
        /* spent: swap in a fresh player now, before the next sound needs it */
        int id = c->pendId, vol = c->pendVol, h = c->pendHandle, pr = c->pendPrio;
        Sfx_ResetChannel(c, NULL);
        c->state = SFX_IDLE;
        if (id > 0 && c->media)
          Sfx_Begin(c, id, vol, h, pr);
      }
      else if (c->pendId > 0)
        Sfx_StartPending(c);
      else
        c->state = SFX_IDLE;
      continue;
    }

    if ((int)(now - c->deadline) < 0)
      continue;

    if (c->state == SFX_PLAYING)
    {
      SFX_LOG("sfx: player %d ran past its sound's end, stopping it\n", i);
      c->state = SFX_STOPPING;
      c->deadline = now + SFX_STOPWAIT_MS;
      c->wasStopped = true;
      c->waitSince = now;
      IMEDIA_Stop(c->media);
      /* once it has settled, the natural-end check above replaces it if
       * this phone's players can't be reused */
    }
    else /* SFX_STOPPING past its deadline */
    {
      if (chg || st == MM_STATE_PLAY)
      {
        /* still settling: never release it in this state, except as a
         * last resort after SFX_SETTLE_RESET_MS */
        if (!c->waitSince)
          c->waitSince = now;
        if (now - c->waitSince >= SFX_SETTLE_RESET_MS)
        {
          Sfx_ResetChannel(c, "busy for 3 s");
          c->state = SFX_IDLE;
        }
        else
        {
          if (c->pendId > 0 && now - c->waitSince >= SFX_SETTLE_DROP_MS)
            c->pendId = 0;           /* too late to be worth playing */
          c->deadline = now + 50;
        }
        continue;
      }
      /* settled, but no confirmation: assume it stopped and go on.
       * Sfx_Begin resets the player after 3 failed starts in a row. */
      ISHELL_CancelTimer(pApp->a.m_pIShell, Sfx_StartPending, c);
      c->waitSince = 0;
      if (c->pendId > 0)
        Sfx_StartPending(c);
      else
        c->state = SFX_IDLE;
    }
  }
}

int I_GetSfxLumpNum(sfxinfo_t *sfx)
{
  char namebuf[9];
  if (sfx->link)
    sfx = sfx->link;              /* e.g. chaingun uses the pistol sound */
  sprintf(namebuf, "ds%s", sfx->name);
  return W_CheckNumForName(namebuf); /* -1 is fine: sound is skipped */
}

int I_StartSound(int id, int channel, int vol, int sep, int pitch, int priority)
{
  sfxchan_t *best = NULL;
  int i, handle;

  (void)sep; (void)pitch;
  if (s_sfxDisabled || id <= 0 || id >= NUMSFX || channel < 0)
    return -1;
  if (!s_wav[id] && !Sfx_Load(id))
    return -1;

  Sfx_Housekeeping();

  if (!s_tryMarked)
  {
    s_tryMarked = true;
    s_tryAt = BREW_GetTicks();
    SFX_TRACE("sfx: first sound (%s): writing marker\n", S_sfx[id].name);
    Sfx_Touch(SFX_TRY_FILE);
  }

  handle = (int)(((++s_handleSeq & 0x7ffffff) << 4));

  /* 1. an idle player that is already open */
  for (i = 0; i < s_players; i++)
    if (s_chan[i].media && s_chan[i].state == SFX_IDLE)
    {
      best = &s_chan[i];
      handle |= i;
      return Sfx_Begin(best, id, vol, handle, priority) ? handle : -1;
    }

  /* 2. open one more player, only when none is free: opening many at once
   *    is hard on phones with little RAM. Stop at the first the phone
   *    refuses. */
  for (i = 0; i < s_players; i++)
    if (!s_chan[i].media)
    {
      if (!Sfx_OpenChannel(&s_chan[i]))
      {
        if (i == 0)
        {
          SFX_LOG("sfx: no PCM player (AEECLSID_MEDIAPCM) on this phone\n");
          return -1;
        }
        s_players = i;
        lprintf(LO_INFO, "sfx: phone allows %d sound players\n", s_players);
        break;
      }
      best = &s_chan[i];
      handle |= i;
      return Sfx_Begin(best, id, vol, handle, priority) ? handle : -1;
    }

  if (s_stopBreaks)
    return -1; /* can't cut a sound off on this phone: skip the new one */

  /* 3. replace the least important sound (playing or queued), oldest on
   *    ties, if it is no more important than the new one */
  for (i = 0; i < s_players; i++)
  {
    sfxchan_t *c = &s_chan[i];
    if (c->priority < priority)
      continue;
    if (!best || c->priority > best->priority ||
        (c->priority == best->priority && c->started < best->started))
      best = c;
  }
  if (!best)
    return -1; /* everything playing matters more */

  handle |= (int)(best - s_chan);
  if (best->state == SFX_PLAYING)
  {
    best->state = SFX_STOPPING;
    best->deadline = BREW_GetTicks() + SFX_STOPWAIT_MS;
    best->wasStopped = true;
    IMEDIA_Stop(best->media);
  }
  /* queue (or replace the queued sound); it starts once the stop is confirmed */
  best->pendId = id;
  best->pendVol = vol;
  best->pendHandle = handle;
  best->pendPrio = priority;
  best->handle = handle;
  best->priority = priority;
  best->started = (unsigned)handle >> 4;
  return handle;
}

static sfxchan_t *Sfx_Owned(int handle)
{
  sfxchan_t *c;
  if (handle < 0 || (handle & 15) >= SFX_MAX_PLAYERS)
    return NULL;
  c = &s_chan[handle & 15];
  return (c->handle == handle) ? c : NULL;
}

void I_StopSound(int handle)
{
  sfxchan_t *c = Sfx_Owned(handle);
  if (!c || !c->media)
    return;
  if (s_stopBreaks)
  {
    c->handle = -1; /* engine forgets it; the player frees itself at the end */
    c->pendId = 0;
    return;
  }
  if (c->state == SFX_STOPPING)
  {
    c->pendId = 0;   /* drop the queued sound; the stop is already on its way */
    return;
  }
  if (c->state == SFX_PLAYING)
  {
    c->state = SFX_STOPPING;
    c->deadline = BREW_GetTicks() + SFX_STOPWAIT_MS;
    c->wasStopped = true;
    IMEDIA_Stop(c->media);
  }
}

boolean I_SoundIsPlaying(int handle)
{
  sfxchan_t *c;
  Sfx_Housekeeping();
  c = Sfx_Owned(handle);
  return (c && c->state != SFX_IDLE &&
          (c->state == SFX_PLAYING || c->pendHandle == handle)) ? true : false;
}

boolean I_AnySoundStillPlaying(void)
{
  int i;
  for (i = 0; i < s_players; i++)
    if (s_chan[i].state != SFX_IDLE)
      return true;
  return false;
}

/* Volume follows the listener each tic; skipped, since every call
 * goes to the phone's audio driver. */
void I_UpdateSoundParams(int handle, int vol, int sep, int pitch)
{ (void)handle; (void)vol; (void)sep; (void)pitch; }

static void Sfx_Init(void)
{
  int i;
  for (i = 0; i < SFX_MAX_PLAYERS; i++)
  {
    memset(&s_chan[i], 0, sizeof s_chan[i]);
    s_chan[i].state = SFX_IDLE;
    s_chan[i].handle = -1;
  }
  s_players = s_cfgPlayers ? s_cfgPlayers : BREW_SFX_CHANNELS;
  s_sfxDisabled = false;
  s_tryMarked = s_tryCleared = false;
  if (IFILEMGR_Test(pApp->m_pIFileMgr, SFX_OFF_FILE) == SUCCESS)
  {
    s_sfxDisabled = true;
    lprintf(LO_WARN, "sfx: sound effects are off because sfx.off exists "
            "(delete it to try again)\n");
  }
  else if (IFILEMGR_Test(pApp->m_pIFileMgr, SFX_TRY_FILE) == SUCCESS)
  {
    s_sfxDisabled = true;
    Sfx_Touch(SFX_OFF_FILE);
    IFILEMGR_Remove(pApp->m_pIFileMgr, SFX_TRY_FILE);
    lprintf(LO_WARN, "sfx: the last run stopped while its first sound effect was "
            "starting, so sound effects are now off (delete sfx.off to try again)\n");
  }
  else
    lprintf(LO_INFO, "I_InitSound: sound effects on up to %d PCM players (experimental)\n",
            s_players);
}

static void Sfx_Shutdown(void)
{
  int i;
  /* reaching a clean shutdown means the first sound did not freeze the phone */
  if (s_tryMarked && !s_tryCleared)
  {
    s_tryCleared = true;
    IFILEMGR_Remove(pApp->m_pIFileMgr, SFX_TRY_FILE);
  }
  for (i = 0; i < SFX_MAX_PLAYERS; i++)
    Sfx_CloseChannel(&s_chan[i]);
  for (i = 0; i < NUMSFX; i++)
    if (s_wav[i])
    {
      free(s_wav[i]);
      s_wav[i] = NULL;
    }
  lprintf(LO_INFO, "sfx: %d sounds played\n", s_sfxPlays);
}

#else /* !BREW_SFX: silent */

int  I_GetSfxLumpNum(sfxinfo_t *sfx) { (void)sfx; return -1; }
int  I_StartSound(int id, int channel, int vol, int sep, int pitch, int priority)
{ (void)id; (void)vol; (void)sep; (void)pitch; (void)priority; return channel; }
void I_StopSound(int handle) { (void)handle; }
boolean I_SoundIsPlaying(int handle) { (void)handle; return false; }
boolean I_AnySoundStillPlaying(void) { return false; }
void I_UpdateSoundParams(int handle, int vol, int sep, int pitch)
{ (void)handle; (void)vol; (void)sep; (void)pitch; }
static void Sfx_Init(void) {}
static void Sfx_Shutdown(void) {}
static void Media_ShareChannel(IMedia *m, const char *what) { (void)m; (void)what; }

#endif /* BREW_SFX */

/* Called every frame from the main loop (I_UpdateMusic isn't called by
 * this PrBoom build). */
void BREW_SoundPoll(void)
{
  if (s_inited)
    Music_Poll();
#ifdef BREW_SFX
  if (!nosfxparm && !s_sfxDisabled)
    Sfx_Housekeeping();
#endif
}

void I_InitSound(void)
{
  Sound_LoadConfig();
  if (!nomusicparm)
    I_InitMusic();
  if (!nosfxparm)
    Sfx_Init();
}

void I_ShutdownSound(void)
{
  I_ShutdownMusic();
  Sfx_Shutdown();
}

void I_SetChannels(void) {}
void I_UpdateSound(void *unused, int *stream, int len)
{ (void)unused; (void)stream; (void)len; }
