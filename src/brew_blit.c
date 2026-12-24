/*
 *  SPDX-FileCopyrightText: Copyright 2012-2023 Fausto "O3" Ribeiro | OpenZeebo <zeebo@tripleoxygen.net>
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *
 *  Handset (software-only) video path added for BREW phones without
 *  OpenGL ES. Build with -DZEEBO_GLES to get the original Zeebo blitter.
 */

#include "brew_blit.h"
#include "brew.h"
#include "AEEStdLib.h"
#include "AEEFile.h"
#include "prboom.h"

#ifdef ZEEBO_GLES
/* ------------------------------------------------------------------ */
/* Original Zeebo path: upload the 16bpp frame as a texture and draw it */
/* ------------------------------------------------------------------ */

boolean BREW_VideoInit(void) { return TRUE; } /* GL set up in prboom.c */
void BREW_VideoShutdown(void) {}
void BREW_SetPalette(const unsigned char *rgb) { (void)rgb; }
int BREW_VideoIsRotated(void) { return 0; }

void BREW_Blit(void *fb, int width, int height, int depth)
{
  GLint pScreenCoords[5] = {
      (int)((640 / 2) - (640 / 2)),
      (int)((480 / 2) - (400 / 2)),
      0,
      640,
      400};

  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 512, 256, 0,
               GL_RGB, GL_UNSIGNED_SHORT_5_6_5, fb);

  pApp->glDrawTexivOES(pScreenCoords);

  eglSwapBuffers(pApp->eglDisplay, pApp->eglSurface);
}

#else
/* ------------------------------------------------------------------ */
/* Handset path: palette-indexed 8bpp frame -> display DIB, scaled and  */
/* optionally rotated 90 degrees for portrait screens.                 */
/* ------------------------------------------------------------------ */

#include "AEEDisp.h"
#include "AEEBitmap.h"

static IDIB    *s_dib = NULL;      /* what we write pixels into           */
static boolean  s_offscreen;       /* TRUE: s_dib is ours, BitBlt to LCD  */
static int      s_rotate;          /* 0, BREW_ROT_CCW or BREW_ROT_CW */
static int      s_physw, s_physh;  /* physical screen size               */
static int      s_ox, s_oy, s_ow, s_oh; /* output rect, logical coords   */
static int      s_srcw = -1, s_srch = -1;
static uint16  *s_xmap = NULL;     /* output column -> source column     */
static uint16  *s_ymap = NULL;     /* output row    -> source row        */
static uint32   s_pal[256];        /* palette index -> device pixel      */

static uint32 PackRGB(int r, int g, int b)
{
  switch (s_dib->nColorScheme)
  {
  case IDIB_COLORSCHEME_444:
    return ((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4);
  case IDIB_COLORSCHEME_555:
    return ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
  case IDIB_COLORSCHEME_666:
    return ((r >> 2) << 12) | ((g >> 2) << 6) | (b >> 2);
  case IDIB_COLORSCHEME_888:
    return ((uint32)r << 16) | ((uint32)g << 8) | (uint32)b;
  case IDIB_COLORSCHEME_565:
  default:
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
  }
}

static void ClearDIB(void)
{
  int y;
  for (y = 0; y < s_dib->cy; y++)
    MEMSET(s_dib->pBmp + y * s_dib->nPitch, 0, s_dib->cx * (s_dib->nDepth / 8));
}

/* video.cfg (optional, next to the MOD): "rotate = ccw | cw | off".
 * On a portrait screen the picture is normally turned 90 degrees (the
 * phone is held sideways). "off" keeps the phone upright instead: a
 * smaller picture, but the d-pad and keypad keep their usual meaning.
 * Without the file, or with another word, the build's default is used. */
#define VIDEO_CFG "fs:/~/video.cfg"

static int Video_Low(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static boolean Video_Eq(const char *a, const char *b)
{
  while (*a && *b)
    if (Video_Low(*a++) != Video_Low(*b++))
      return FALSE;
  return *a == *b;
}

static void Video_Warn(const char *what, const char *val)
{
  char m[96];
  snprintf(m, sizeof m, "%s '%.30s'", what, val);
  BREW_LogMessage(1, m); /* always logged, release builds too */
}

/* returns -1 (no choice), 0 (portrait, no rotation), BREW_ROT_CCW or BREW_ROT_CW */
static int Video_LoadConfig(void)
{
  static char buf[1024];
  IFile *f;
  int n, result = -1;
  char *p, *eol;

  if (IFILEMGR_Test(pApp->m_pIFileMgr, VIDEO_CFG) != SUCCESS)
  {
    BREW_printf("video: no video.cfg, using the build's rotation");
    return -1;
  }
  f = IFILEMGR_OpenFile(pApp->m_pIFileMgr, VIDEO_CFG, _OFM_READ);
  if (!f)
  {
    BREW_printf("video: video.cfg found but could not be opened");
    return -1;
  }
  n = (int)IFILE_Read(f, buf, sizeof buf - 1);
  IFILE_Release(f);
  if (n <= 0)
    return -1;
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
      continue;
    *v++ = '\0';
    for (e = k + STRLEN(k); e > k && (e[-1] == ' ' || e[-1] == '\t'); e--) ;
    *e = '\0';
    while (*v == ' ' || *v == '\t') v++;
    for (e = v + STRLEN(v); e > v && (e[-1] == ' ' || e[-1] == '\t'); e--) ;
    *e = '\0';
    if (!Video_Eq(k, "rotate"))
    {
      Video_Warn("video.cfg: unknown setting", k);
      continue;
    }
    if (Video_Eq(v, "ccw"))
      result = BREW_ROT_CCW;
    else if (Video_Eq(v, "cw"))
      result = BREW_ROT_CW;
    else if (Video_Eq(v, "off") || Video_Eq(v, "no") || Video_Eq(v, "none") ||
             Video_Eq(v, "portrait") || Video_Eq(v, "0"))
      result = 0;
    else
    {
      Video_Warn("video.cfg: rotate needs ccw, cw or off, got", v);
      continue;
    }
    {
      char m[64];
      snprintf(m, sizeof m, "video.cfg: rotate = %.20s", v);
      BREW_LogMessage(1, m);
    }
  }
  return result;
}

boolean BREW_VideoInit(void)
{
  IDisplay *disp = pApp->a.m_pIDisplay;
  IBitmap *dev = NULL;

  s_physw = pApp->m_DeviceInfo.cxScreen;
  s_physh = pApp->m_DeviceInfo.cyScreen;

#ifdef BREW_NO_ROTATE
  s_rotate = 0;
#else
  /* portrait LCD: turn the phone sideways */
#ifdef BREW_ROTATE_CW
  s_rotate = (s_physh > s_physw) ? BREW_ROT_CW : 0;
#else
  s_rotate = (s_physh > s_physw) ? BREW_ROT_CCW : 0;
#endif
  if (s_physh > s_physw)
  {
    int want = Video_LoadConfig();
    if (want >= 0)
      s_rotate = want;
  }
#endif

  /* Fast path: write straight into the device bitmap if it is a DIB with
   * a pixel size we handle. Not every handset exposes this. */
#ifndef BREW_FORCE_OFFSCREEN
  if (IDISPLAY_GetDeviceBitmap(disp, &dev) == SUCCESS)
  {
    if (IBITMAP_QueryInterface(dev, AEECLSID_DIB, (void **)&s_dib) == SUCCESS)
    {
      if (s_dib->nDepth != 16 && s_dib->nDepth != 32)
      {
        IDIB_Release(s_dib);
        s_dib = NULL;
      }
    }
    IBITMAP_Release(dev);
  }
#endif

  s_offscreen = (s_dib == NULL);

  /* Portable path: our own 16bpp RGB565 DIB, BitBlt'd every frame. */
  if (s_offscreen)
  {
    if (IDISPLAY_CreateDIBitmap(disp, &s_dib, 16, (uint16)s_physw,
                                (uint16)s_physh) != SUCCESS)
    {
      DBGPRINTF("BREW_VideoInit: CreateDIBitmap failed");
      return FALSE;
    }
    s_dib->nColorScheme = IDIB_COLORSCHEME_565;
  }

  BREW_printf("video: %dx%d depth %d scheme %d pitch %d %s%s",
            s_physw, s_physh, s_dib->nDepth, s_dib->nColorScheme,
            s_dib->nPitch, s_offscreen ? "offscreen" : "direct",
            s_rotate == BREW_ROT_CCW ? " rotated ccw" :
            s_rotate == BREW_ROT_CW ? " rotated cw" :
            s_physh > s_physw ? " portrait (not rotated)" : "");

  IDISPLAY_ClearScreen(disp);
  ClearDIB();
  return TRUE;
}

void BREW_VideoShutdown(void)
{
  if (s_dib)
  {
    IDIB_Release(s_dib);
    s_dib = NULL;
  }
  if (s_xmap) { FREE(s_xmap); s_xmap = NULL; }
  if (s_ymap) { FREE(s_ymap); s_ymap = NULL; }
  s_srcw = s_srch = -1;
}

int BREW_VideoIsRotated(void) { return s_rotate; }

/* rgb: 256 gamma-corrected RGB triplets */
void BREW_SetPalette(const unsigned char *rgb)
{
  int i;
  if (!s_dib)
    return;
  for (i = 0; i < 256; i++, rgb += 3)
    s_pal[i] = PackRGB(rgb[0], rgb[1], rgb[2]);
}

/* Recompute the scaling tables when the source size changes. */
static boolean SetupScale(int srcw, int srch)
{
  int lw = s_rotate ? s_physh : s_physw; /* logical (landscape) size */
  int lh = s_rotate ? s_physw : s_physh;
  int i;

  if (srcw == s_srcw && srch == s_srch)
    return TRUE;

  /* Keep Doom's 320:200 pixel aspect, fit inside the screen. */
  if (lw * srch <= lh * srcw)
  {
    s_ow = lw;
    s_oh = lw * srch / srcw;
  }
  else
  {
    s_oh = lh;
    s_ow = lh * srcw / srch;
  }
  s_ox = (lw - s_ow) / 2;
  s_oy = (lh - s_oh) / 2;

  if (s_xmap) FREE(s_xmap);
  if (s_ymap) FREE(s_ymap);
  s_xmap = (uint16 *)MALLOC(s_ow * sizeof(uint16));
  s_ymap = (uint16 *)MALLOC(s_oh * sizeof(uint16));
  if (!s_xmap || !s_ymap)
    return FALSE;

  for (i = 0; i < s_ow; i++)
    s_xmap[i] = (uint16)(i * srcw / s_ow);
  for (i = 0; i < s_oh; i++)
    s_ymap[i] = (uint16)(i * srch / s_oh);

  s_srcw = srcw;
  s_srch = srch;
  ClearDIB();
  return TRUE;
}

/* Pointer to physical pixel (x, y) in the target DIB. */
#define PIX(x, y) (s_dib->pBmp + (y) * s_dib->nPitch + (x) * bpp)

void BREW_Blit(void *fb, int width, int height, int depth)
{
  const uint8 *src = (const uint8 *)fb;
  const int pitch = width * depth; /* see I_CalculateRes */
  const int bpp = s_dib ? s_dib->nDepth / 8 : 0;
  int i, j;

  static int frames = 0;

  if (!s_dib || depth != 1 || !SetupScale(width, height))
  {
    if (frames == 0)
      BREW_printf("blit: skipped (dib %p depth %d)", (void *)s_dib, depth);
    return;
  }

  if (frames < 2)
    BREW_printf("blit: frame %d %dx%d -> %dx%d at %d,%d", frames, width,
                height, s_ow, s_oh, s_ox, s_oy);
  frames++;

  for (j = 0; j < s_oh; j++)
  {
    const uint8 *row = src + s_ymap[j] * pitch;

    if (!s_rotate)
    {
      uint8 *d = PIX(s_ox, s_oy + j);
      if (bpp == 2)
      {
        uint16 *d16 = (uint16 *)d;
        for (i = 0; i < s_ow; i++)
          d16[i] = (uint16)s_pal[row[s_xmap[i]]];
      }
      else
      {
        uint32 *d32 = (uint32 *)d;
        for (i = 0; i < s_ow; i++)
          d32[i] = s_pal[row[s_xmap[i]]];
      }
    }
    else if (s_rotate == BREW_ROT_CW)
    {
      /* 90 degrees clockwise: logical top edge -> physical right edge.
       * logical (lx, ly) -> physical (physw - 1 - ly, lx) */
      const int px = s_physw - 1 - (s_oy + j);
      uint8 *d = PIX(px, s_ox);
      const int step = s_dib->nPitch;
      if (bpp == 2)
      {
        for (i = 0; i < s_ow; i++, d += step)
          *(uint16 *)d = (uint16)s_pal[row[s_xmap[i]]];
      }
      else
      {
        for (i = 0; i < s_ow; i++, d += step)
          *(uint32 *)d = s_pal[row[s_xmap[i]]];
      }
    }
    else
    {
      /* 90 degrees counter-clockwise: logical top edge -> physical left
       * edge, so the keypad is on the player's left.
       * logical (lx, ly) -> physical (ly, physh - 1 - lx) */
      const int px = s_oy + j;
      uint8 *d = PIX(px, s_physh - 1 - s_ox);
      const int step = -s_dib->nPitch;
      if (bpp == 2)
      {
        for (i = 0; i < s_ow; i++, d += step)
          *(uint16 *)d = (uint16)s_pal[row[s_xmap[i]]];
      }
      else
      {
        for (i = 0; i < s_ow; i++, d += step)
          *(uint32 *)d = s_pal[row[s_xmap[i]]];
      }
    }
  }

  if (s_offscreen)
  {
    IDISPLAY_BitBlt(pApp->a.m_pIDisplay, 0, 0, s_physw, s_physh,
                    IDIB_TO_IBITMAP(s_dib), 0, 0, AEE_RO_COPY);
  }
  else
  {
    /* Pixels written straight into the device bitmap don't mark it dirty,
     * so IDISPLAY_Update may have nothing to send to the LCD. */
    AEERect rc;
    rc.x = 0;
    rc.y = 0;
    rc.dx = (int16)s_physw;
    rc.dy = (int16)s_physh;
    IBitmap_Invalidate(IDIB_TO_IBITMAP(s_dib), &rc);
  }

  IDISPLAY_Update(pApp->a.m_pIDisplay);
}

#endif /* ZEEBO_GLES */
