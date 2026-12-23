/* Emacs style mode select   -*- C++ -*-
 *-----------------------------------------------------------------------------
 *
 *
 *  PrBoom: a Doom port merged with LxDoom and LSDLDoom
 *  based on BOOM, a modified and improved DOOM engine
 *  Copyright (C) 1999 by
 *  id Software, Chi Hoang, Lee Killough, Jim Flynn, Rand Phares, Ty Halderman
 *  Copyright (C) 1999-2000 by
 *  Jess Haas, Nicolas Kalkhof, Colin Phipps, Florian Schulze
 *  Copyright 2005, 2006 by
 *  Florian Schulze, Colin Phipps, Neil Stevens, Andrey Budko
 *
 *  This program is free software; you can redistribute it and/or
 *  modify it under the terms of the GNU General Public License
 *  as published by the Free Software Foundation; either version 2
 *  of the License, or (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA
 *  02111-1307, USA.
 *
 * DESCRIPTION:
 *   Joystick handling for Linux
 *
 *-----------------------------------------------------------------------------
 */

#ifndef lint
#endif /* lint */

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "brew.h"   /* fopen, fread, access, ... must be the BREW versions */

#include "doomdef.h"
#include "doomtype.h"
#include "m_argv.h"
#include "d_event.h"
#include "d_main.h"
#include "i_joy.h"
#include "lprintf.h"
#include "prboom.h"
#include "brew_blit.h"
#ifdef ZEEBO_GLES
#include "AEEHIDDevice_Joystick.h"
#include "AEEHIDButtons.h"
#endif

extern PrBoomApp *pApp;

int joyleft;
int joyright;
int joyup;
int joydown;

int usejoystick;

#define JOYSTICK_OFFSET 128
#define JOYSTICK_THRESHOLD 20

extern void M_QuitDOOM(int choice);
static void I_DispatchEvent();

static void I_EndJoystick(void)
{
  lprintf(LO_DEBUG, "I_EndJoystick : closing joystick\n");
}

#ifndef ZEEBO_GLES
/* ---- Handset key bindings -------------------------------------------
 * Every control is an action with up to KEYS_PER_ACTION keys. The
 * defaults are below; "keys.cfg" next to the module (see keys.cfg.example)
 * can replace them. */
enum
{
  ACT_FORWARD, ACT_BACK, ACT_LEFT, ACT_RIGHT,
  ACT_FIRE, ACT_STRAFE, ACT_RUN, ACT_USE, ACT_WEAPON, ACT_MAP, ACT_MENU,
  ACT_COUNT
};
#define KEYS_PER_ACTION 6

static const char *const s_actName[ACT_COUNT] =
{
  "forward", "back", "left", "right",
  "fire", "strafe", "run", "use", "weapon", "map", "menu"
};
/* the button each action presses (directions use the keyboard axes) */
static const int s_actButton[ACT_COUNT] =
{
  -1, -1, -1, -1,
  ZEEBO_BUTTON_SHOULDER_RIGHT, ZEEBO_BUTTON_NORTH, ZEEBO_BUTTON_SOUTH,
  ZEEBO_BUTTON_WEST, ZEEBO_BUTTON_EAST, ZEEBO_BUTTON_SHOULDER_LEFT,
  ZEEBO_BUTTON_HOME
};

static uint16 s_keys[ACT_COUNT][KEYS_PER_ACTION]; /* 0 = unused slot */
static unsigned char s_held[ACT_COUNT];            /* bit per slot held down */
static boolean s_keysLoaded = FALSE;

typedef struct { const char *name; uint16 code; } keyname_t;
static const keyname_t s_keyNames[] =
{
  {"0", AVK_0}, {"1", AVK_1}, {"2", AVK_2}, {"3", AVK_3}, {"4", AVK_4},
  {"5", AVK_5}, {"6", AVK_6}, {"7", AVK_7}, {"8", AVK_8}, {"9", AVK_9},
  {"star", AVK_STAR}, {"*", AVK_STAR}, {"pound", AVK_POUND}, {"#", AVK_POUND},
  {"up", AVK_UP}, {"down", AVK_DOWN}, {"left", AVK_LEFT}, {"right", AVK_RIGHT},
  {"select", AVK_SELECT}, {"ok", AVK_SELECT},
  {"soft1", AVK_SOFT1}, {"soft2", AVK_SOFT2},
  {"clr", AVK_CLR}, {"clear", AVK_CLR}, {"end", AVK_END}, {"send", AVK_SEND},
  {NULL, 0}
};

static void Keys_Bind(int act, uint16 code)
{
  int a, i;
  /* a key does one thing: take it away from every other action */
  for (a = 0; a < ACT_COUNT; a++)
    if (a != act)
      for (i = 0; i < KEYS_PER_ACTION; i++)
        if (s_keys[a][i] == code)
          s_keys[a][i] = 0;
  for (i = 0; i < KEYS_PER_ACTION; i++)
    if (s_keys[act][i] == code)
      return;
  for (i = 0; i < KEYS_PER_ACTION; i++)
    if (!s_keys[act][i])
    {
      s_keys[act][i] = code;
      return;
    }
  lprintf(LO_WARN, "keys: too many keys for %s, ignoring one\n", s_actName[act]);
}

static void Keys_Defaults(void)
{
  static const struct { int act; uint16 key; } d[] =
  {
    {ACT_FORWARD, AVK_UP},   {ACT_FORWARD, AVK_2},
    {ACT_BACK,    AVK_DOWN}, {ACT_BACK,    AVK_8},
    {ACT_LEFT,    AVK_LEFT}, {ACT_LEFT,    AVK_4},
    {ACT_RIGHT,   AVK_RIGHT},{ACT_RIGHT,   AVK_6},
    {ACT_FIRE,    AVK_SELECT},{ACT_FIRE,   AVK_5},
    {ACT_STRAFE,  AVK_1},    {ACT_WEAPON,  AVK_3},
    {ACT_USE,     AVK_STAR}, {ACT_RUN,     AVK_0},
    {ACT_MAP,     AVK_POUND},
    {ACT_MENU,    AVK_SOFT1},{ACT_MENU,    AVK_SOFT2}, {ACT_MENU, AVK_CLR},
  };
  unsigned i;
  memset(s_keys, 0, sizeof s_keys);
  for (i = 0; i < sizeof d / sizeof d[0]; i++)
    Keys_Bind(d[i].act, d[i].key);
}

static int Keys_Lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

static boolean Keys_NameEq(const char *a, const char *b)
{
  while (*a && *b)
    if (Keys_Lower(*a++) != Keys_Lower(*b++))
      return FALSE;
  return *a == *b;
}

/* "name" or "code:123" / "code:0x4f2" -> key code; FALSE if unknown */
static boolean Keys_Parse(const char *tok, uint16 *code)
{
  const keyname_t *k;
  if (Keys_Lower(tok[0]) == 'c' && Keys_Lower(tok[1]) == 'o' &&
      Keys_Lower(tok[2]) == 'd' && Keys_Lower(tok[3]) == 'e' && tok[4] == ':')
  {
    unsigned long v = 0;
    const char *p = tok + 5;
    int base = 10;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { base = 16; p += 2; }
    if (!*p)
      return FALSE;
    for (; *p; p++)
    {
      int d = (*p >= '0' && *p <= '9') ? *p - '0' :
              (base == 16 && Keys_Lower(*p) >= 'a' && Keys_Lower(*p) <= 'f') ? Keys_Lower(*p) - 'a' + 10 : -1;
      if (d < 0)
        return FALSE;
      v = v * base + d;
      if (v > 0xffff)
        return FALSE;
    }
    *code = (uint16)v;
    return v != 0;
  }
  for (k = s_keyNames; k->name; k++)
    if (Keys_NameEq(tok, k->name))
    {
      *code = k->code;
      return TRUE;
    }
  return FALSE;
}

static void Keys_ParseLine(char *line)
{
  char *name, *p;
  int act, a;
  boolean first = TRUE;

  while (*line == ' ' || *line == '\t') line++;
  if (!*line || *line == '#')
    return;                         /* blank line or comment */
  name = line;
  for (p = line; *p && *p != '=' && *p != ' ' && *p != '\t'; p++) ;
  if (*p != '=')
  {
    char *q = p;
    while (*q == ' ' || *q == '\t') q++;
    if (*q != '=')
    {
      lprintf(LO_WARN, "keys: ignoring line without '='\n");
      return;
    }
    *p = '\0';
    p = q;
  }
  *p++ = '\0';
  act = -1;
  for (a = 0; a < ACT_COUNT; a++)
    if (Keys_NameEq(name, s_actName[a]))
      act = a;
  if (act < 0)
  {
    lprintf(LO_WARN, "keys: unknown action '%s'\n", name);
    return;
  }
  for (;;)
  {
    char *tok;
    uint16 code;
    while (*p == ' ' || *p == '\t' || *p == ',') p++;
    if (!*p)
      break;
    tok = p;
    while (*p && *p != ' ' && *p != '\t' && *p != ',') p++;
    if (*p)
      *p++ = '\0';
    if (Keys_NameEq(tok, "none"))
    {
      if (first)
        memset(s_keys[act], 0, sizeof s_keys[act]);
      first = FALSE;
      continue;
    }
    if (!Keys_Parse(tok, &code))
    {
      lprintf(LO_WARN, "keys: unknown key '%s' for %s\n", tok, s_actName[act]);
      continue;
    }
    if (first)
      memset(s_keys[act], 0, sizeof s_keys[act]); /* replaces the defaults */
    first = FALSE;
    Keys_Bind(act, code);
  }
}

static void Keys_Load(void)
{
  static char buf[4096];
  FILE *f;
  int n;
  char *p, *eol;

  s_keysLoaded = TRUE;
  Keys_Defaults();
  /* Only open the file if it is there: opening a missing file for reading
   * is not something these phones are known to survive, and the rest of
   * the port always checks first (IFILEMGR_Test, via access()). */
  lprintf(LO_INFO, "keys: looking for keys.cfg\n");
  if (access("fs:/~/keys.cfg", 0) != 0)
  {
    lprintf(LO_INFO, "keys: no keys.cfg, using the built-in layout\n");
    return;
  }
  f = fopen("fs:/~/keys.cfg", "r");
  if (!f)
    return;
  n = (int)fread(buf, 1, sizeof buf - 1, f);
  fclose(f);
  if (n <= 0)
    return;
  buf[n] = '\0';
  lprintf(LO_INFO, "keys: reading keys.cfg (%d bytes)\n", n);
  if (n >= (int)sizeof buf - 1)
    lprintf(LO_WARN, "keys: keys.cfg is longer than %d bytes, the rest is ignored\n", (int)sizeof buf - 1);
  for (p = buf; *p; p = eol)
  {
    eol = p;
    while (*eol && *eol != '\n' && *eol != '\r') eol++;
    if (*eol)
      *eol++ = '\0';
    Keys_ParseLine(p);
  }
}

/* Returns FALSE for a key nothing is bound to. Otherwise updates the
 * direction axes and sets *bid to the button to press (or -1). */
static boolean Keys_Handle(PrBoomApp *pApp, uint16 key, byte state, int *bid)
{
  static int reported = 0;
  int a, i, nx, ny;

  if (!s_keysLoaded)
    Keys_Load();

  for (a = 0; a < ACT_COUNT; a++)
    for (i = 0; i < KEYS_PER_ACTION; i++)
      if (s_keys[a][i] == key)
        goto found;
  if (state && reported < 8)
  {
    reported++;
    lprintf(LO_WARN, "keys: unbound key code 0x%x (%d); bind it with code:%d\n",
            key, key, key);
  }
  return FALSE;

found:
  if (state)
    s_held[a] |= (unsigned char)(1 << i);
  else
    s_held[a] &= (unsigned char)~(1 << i);

  nx = (s_held[ACT_RIGHT] ? 1 : 0) - (s_held[ACT_LEFT] ? 1 : 0);
  ny = (s_held[ACT_BACK] ? 1 : 0) - (s_held[ACT_FORWARD] ? 1 : 0);
  pApp->keyboard_nX = nx;
  pApp->keyboard_nY = ny;

  *bid = -1;
  if (s_actButton[a] >= 0)
  {
    *bid = s_actButton[a];
    pApp->m_JoystickButtonStates[*bid] = s_held[a] ? 1 : 0;
    *bid = -1; /* state already set from all of this action's keys */
  }
  return TRUE;
}
#endif /* !ZEEBO_GLES */

void I_EventFromKey(PrBoomApp *pApp, uint16 key, byte state)
{
  int bid = -1;

#ifdef ZEEBO_GLES
  switch (key)
  {
  case AVK_LEFT:
    pApp->keyboard_nX = state ? -1 : 0;
    break;
  case AVK_RIGHT:
    pApp->keyboard_nX = state ? 1 : 0;
    break;
  case AVK_UP:
    pApp->keyboard_nY = state ? -1 : 0;
    break;
  case AVK_DOWN:
    pApp->keyboard_nY = state ? 1 : 0;
    break;
  case AVK_SOFT1:
    bid = ZEEBO_BUTTON_HOME;
    break;
  case AVK_SELECT:
    bid = ZEEBO_BUTTON_SHOULDER_RIGHT;
    break;
  case AVK_1:
    bid = ZEEBO_BUTTON_NORTH;
    break;
  case AVK_2:
    bid = ZEEBO_BUTTON_WEST;
    break;
  case AVK_3:
    bid = ZEEBO_BUTTON_EAST;
    break;
  case AVK_4:
    bid = ZEEBO_BUTTON_SHOULDER_LEFT;
    break;
  }

#else
  /* With the picture turned 90 degrees (portrait LCD held sideways,
   * top of picture on the phone's right edge), turn the d-pad with it:
   * the arrows then name the direction on the screen's picture. */
  if (BREW_VideoIsRotated() == BREW_ROT_CW)
  {
    /* phone's right edge is up */
    switch (key)
    {
    case AVK_UP:    key = AVK_LEFT;  break;
    case AVK_RIGHT: key = AVK_UP;    break;
    case AVK_DOWN:  key = AVK_RIGHT; break;
    case AVK_LEFT:  key = AVK_DOWN;  break;
    }
  }
  else if (BREW_VideoIsRotated() == BREW_ROT_CCW)
  {
    /* phone's left edge is up */
    switch (key)
    {
    case AVK_UP:    key = AVK_RIGHT; break;
    case AVK_RIGHT: key = AVK_DOWN;  break;
    case AVK_DOWN:  key = AVK_LEFT;  break;
    case AVK_LEFT:  key = AVK_UP;    break;
    }
  }

  if (!Keys_Handle(pApp, key, state, &bid))
    return; /* let unknown keys go without posting an event */

#endif
  if (bid != -1)
    pApp->m_JoystickButtonStates[bid] = state;

  I_DispatchEvent();
}

void I_PollJoystick(void)
{
#ifdef ZEEBO_GLES
  AEEResult ret = EFAILED;
  AEEHIDButtonInfo bi;
  AEEHIDPositionInfo pi;
  uint32 pdwTimestamp;
  boolean pbDroppedEvents;
  int axis_value;
  event_t ev;
  int i;

  if (pApp->m_IHIDDevice == NULL || pApp->m_JoystickButtonStates == NULL)
    return;

  if (AEEHIDButton_GetNextButtonEvent(pApp->m_IHIDDevice, &bi, &pdwTimestamp, &pbDroppedEvents) == SUCCESS)
  {
    pApp->m_JoystickButtonStates[bi.nButtonID] = (boolean)bi.nState;

    // printf("%d%d%d%d%d%d%d%d%d%d%d%d%d%d%d%d",
    //        pApp->m_JoystickButtonStates[0],
    //        pApp->m_JoystickButtonStates[1],
    //        pApp->m_JoystickButtonStates[2],
    //        pApp->m_JoystickButtonStates[3],
    //        pApp->m_JoystickButtonStates[4],
    //        pApp->m_JoystickButtonStates[5],
    //        pApp->m_JoystickButtonStates[6],
    //        pApp->m_JoystickButtonStates[7],
    //        pApp->m_JoystickButtonStates[8],
    //        pApp->m_JoystickButtonStates[9],
    //        pApp->m_JoystickButtonStates[10],
    //        pApp->m_JoystickButtonStates[11],
    //        pApp->m_JoystickButtonStates[12],
    //        pApp->m_JoystickButtonStates[13],
    //        pApp->m_JoystickButtonStates[14],
    //        pApp->m_JoystickButtonStates[15]
    //     );
  }

  if (IHIDDevice_GetPositionState(pApp->m_IHIDDevice, &pi) == SUCCESS)
  {
    // Doom X + Strafe
    pApp->axis_nX = 0;
    axis_value = (pi.nX - JOYSTICK_OFFSET);
    if (abs(axis_value) > JOYSTICK_THRESHOLD)
    {
      pApp->axis_nX = (axis_value < 0) ? -1 : 1;
    }

    // Doom X
    pApp->axis_nZ = 0;
    axis_value = (pi.nZ - JOYSTICK_OFFSET);
    if (abs(axis_value) > JOYSTICK_THRESHOLD)
    {
      pApp->axis_nZ = (axis_value < 0) ? -1 : 1;
    }

    // Doom Y
    pApp->axis_nY = 0;
    axis_value = pi.nY - JOYSTICK_OFFSET;
    if (abs(axis_value) > JOYSTICK_THRESHOLD)
    {
      pApp->axis_nY = (axis_value < 0) ? -1 : 1;
    }
  }

  //     printf("bRelativeAxes = %d", pi.bRelativeAxes);
  //     printf("nX %d nY %d nZ %d", pi.nX, pi.nY, pi.nZ);
  //     printf("nRx %d nRy %d nRz %d", pi.nRx, pi.nRy, pi.nRz);
  //     printf("nVX %d nVY %d nVZ %d", pi.nVX, pi.nVY, pi.nVZ);
  //     printf("nVRx %d nVRy %d nVRz %d", pi.nVRx, pi.nVRy, pi.nVRz);
  //     printf("nAX %d nAY %d nAZ %d", pi.nAX, pi.nAY, pi.nAZ);
  //     printf("nARx %d nARy %d nARz %d", pi.nARx, pi.nARy, pi.nARz);
  //     printf("nFX %d nFY %d nFZ %d", pi.nFX, pi.nFY, pi.nFZ);
  //     printf("nFRx %d nFRy %d nFRz %d", pi.nFRx, pi.nFRy, pi.nFRz);

  // if(ev.data1 != 0 || ev.data2 != 0 || ev.data3 != 0) {
  //   printf("ev.data1 = %d", ev.data1);
  //   printf("ev.data2 = %d", ev.data2);
  //   printf("ev.data3 = %d", ev.data3);
  // }

#endif
  I_DispatchEvent();
}

static void I_DispatchEvent()
{
  event_t ev;

  ev.type = ev_joystick;
  ev.data1 = ev.data2 = ev.data3 = 0;

  ev.data1 =
      (pApp->m_JoystickButtonStates[ZEEBO_BUTTON_SHOULDER_RIGHT] << 0) | // Fire
      (pApp->m_JoystickButtonStates[ZEEBO_BUTTON_NORTH] << 1) |          // Strafe
      (pApp->m_JoystickButtonStates[ZEEBO_BUTTON_SOUTH] << 2) |          // Run
      (pApp->m_JoystickButtonStates[ZEEBO_BUTTON_WEST] << 3) |           // Use
      (pApp->m_JoystickButtonStates[ZEEBO_BUTTON_HOME] << 4) |           // Escape
      (pApp->m_JoystickButtonStates[ZEEBO_BUTTON_SHOULDER_LEFT] << 5) |  // 'y'
      (pApp->m_JoystickButtonStates[ZEEBO_BUTTON_EAST] << 6);            // change weapon

  if (pApp->keyboard_nX || pApp->keyboard_nY)
  {
    ev.data2 = pApp->keyboard_nX;
    ev.data3 = pApp->keyboard_nY;
  }
  else
  {
    ev.data3 = pApp->axis_nY;

    if (pApp->axis_nX != 0)
    {
      ev.data1 |= (1 << 1);
      ev.data2 = pApp->axis_nX;
    }

    if (pApp->axis_nZ != 0)
    {
      ev.data1 &= ~(1 << 1);
      ev.data2 = pApp->axis_nZ;
    }
  }

  D_PostEvent(&ev);
}

void I_InitJoystick(void)
{
#ifdef HAVE_SDL_JOYSTICKGETAXIS
  const char *fname = "I_InitJoystick : ";
  int num_joysticks;

  if (!usejoystick)
    return;
  SDL_InitSubSystem(SDL_INIT_JOYSTICK);
  num_joysticks = SDL_NumJoysticks();
  if (M_CheckParm("-nojoy") || (usejoystick > num_joysticks) || (usejoystick < 0))
  {
    if ((usejoystick > num_joysticks) || (usejoystick < 0))
      lprintf(LO_WARN, "%sinvalid joystick %d\n", fname, usejoystick);
    else
      lprintf(LO_INFO, "%suser disabled\n", fname);
    return;
  }
  joystick = SDL_JoystickOpen(usejoystick - 1);
  if (!joystick)
    lprintf(LO_ERROR, "%serror opening joystick %s\n", fname, SDL_JoystickName(usejoystick - 1));
  else
  {
    atexit(I_EndJoystick);
    lprintf(LO_INFO, "%sopened %s\n", fname, SDL_JoystickName(usejoystick - 1));
    joyup = 32767;
    joydown = -32768;
    joyright = 32767;
    joyleft = -32768;
  }
#endif
}
