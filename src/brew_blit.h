/*
 *  SPDX-FileCopyrightText: Copyright 2012-2023 Fausto "O3" Ribeiro | OpenZeebo <zeebo@tripleoxygen.net>
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef __BREW_BLIT__
#define __BREW_BLIT__

#include "AEE.h" /* boolean */

boolean BREW_VideoInit(void);
void BREW_VideoShutdown(void);
void BREW_SetPalette(const unsigned char *rgb768);
/* 0: not rotated; BREW_ROT_CCW: picture top on the phone's left edge
 * (keypad on the player's left); BREW_ROT_CW: top on the right edge */
#define BREW_ROT_CCW 1
#define BREW_ROT_CW  2
int BREW_VideoIsRotated(void);
void BREW_Blit(void *fb, int width, int height, int depth);

#endif
