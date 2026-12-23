# PrBoom for Qualcomm BREW-enabled phones

[![Doom running on a ZTE C70](./images/C70.png)]

[![Doom running on a Samsung Convoy SCH-U640](./images/U640.png)]

This is a port of the PrBoom engine specifically for feature phones that support Qualcomm's [BREW runtime](https://lpcwiki.miraheze.org/wiki/Qualcomm_BREW). It is based off of TripleOxygen's port of PrBoom to the Zeebo, except with software rendering and "functional" MIDI + SFX playback (*largely* dependent on the phone).

This project also makes use of usernameak's [BREW CMake toolchain](https://github.com/usernameak/brew-cmake-toolchain/), which itself requires libraries from the Brew MP SDK. (if you installed the unofficial installer that works on Windows 8+, the necessary `platform_sdk_root` files should be in `C:\Program Files\Qualcomm\Brew MP SDK\Platforms\1.0.4.601 Pro\platform`)

This tree builds two different ways, one for the Zeebo with OpenGL ES rendering, and software rendering for any other BREW handset:

- **Zeebo**: use `src/Makefile` and compile with `-DZEEBO_GLES`.
- **Handsets**: uses `CMakeLists.txt` with the aforementioned brew-cmake-toolchain.

## Build

    cmake -S . -B build \
      -DCMAKE_TOOLCHAIN_FILE=/path/to/brew-cmake-toolchain/brew.cmake \
      -DUSE_SYSTEM_TOOLCHAIN=ON -DBREW_SFX=ON -DBREW_SFX_CHANNELS=16
    cmake --build build

### Options

All options are ON/OFF toggles unless otherwise stated.

`-DBREW_DEBUG_LOG=`: debug logging, see relevant section below.

`-DBREW_SOUND=`: ON to enable music + SFX, OFF to disable entirely. 

`-DBREW_MUSIC=`: disables all music playback.

`-DBREW_SFX=`: enables sound effect playback, though this can be overridden for specific phones with a CFG file.

`-DBREW_SFX_CHANNELS=N`: how many SFX channels? The largest number I've tried is 16, but most BREW phones have at least 48-poly CMX synth, so you may be able to push this higher.

`-DBREW_ROTATE_CW=ON`: rotate the screen clockwise.

`-DBREW_FORCE_OFFSCREEN=ON`: always draw into a bitmap then BitBlt it, rather than writing into the screen's bitmap.

`-DBREW_ROTATE=OFF`: don't rotate the picture on portrait screens.

## Loading onto a BREW phone

**Note**: you *must* [patch the phone's firmware to run unsigned BREW apps](https://lpcwiki.miraheze.org/wiki/Running_unsigned_code_on_BREW_devices) first, otherwise the app will not open at all.

## System Requirements

This is all from my own testing, it is not down to an exact science, but I would not count on the app to run on anything weaker than what's mentioned here.

**CPU**: ARM926EJ-S or better. (oldest tested so far has been [MSM6100](https://lpcwiki.miraheze.org/wiki/Qualcomm_systems-on-chip/MSM6100))

**RAM available to BREW**: *minimum* 5 MB, but ideally you will want at least as much space as your WAD file. For example, if your WAD file is 12 MB, aim for at least that much.

**Display**: no hard requirement, it'll "run" on phones with a 128 × 160 screen as it scales, but good luck reading the HUD..

**BREW version**: BREW v3.1.x or higher. Not yet tested on BREW 2.x and I don't really expect it to run.


## Keypad Controls
These are just the defaults, you can change them to whatever you'd like with `keys.cfg` placed in the folder where the `.mod`, `.sig` and other important app files live.

| Key | Action |
|---|---|
| 2 / 8, Up / Down | forward / back |
| 4 / 6, Left / Right | turn |
| 5, Select | fire |
| 1 | strafe |
| 3 | next weapon |
| * | use / open |
| 0 | run |
| # | automap / quit |
| Soft1, Soft2, CLR | menu |

## Debug logging

By setting `-DBREW_DEBUG_LOG=ON`, a `doom.log` file is placed in the same folder where the `.mod` lives. At absolute minimum, this should tell you how much RAM is available to BREW alongside how much RAM is free when the app is started. Without this line, `doom.log` will only be generated when there are problems that the app can detect. If no problems, no `doom.log`.

I personally recommend trying the debug build first to know how much BREW heap is available, alongside if anything weird happens during testing, then switch to non-debug build when you know it runs fine on your phone.

## sound.cfg

Some phones, (especially LG models) do not like playing MIDI music and PCM sound effects at the same time. Either the music will restart, the sounds will cut out, or the phone will just full-on lock up as soon as a sound effect tries to play. To remedy this, you can place a `sound.cfg` file in the same folder as the .MOD to either disable music, sounds, or change if sounds get shared with the music.

## Compatibility

This is not a comprehensive list, but should give an idea on phones this BREW app should run on.

|Model|BREW heap|Notes|
|---|---|---|
|Casio Gz'One Ravine|80.7 MB|Works without any issues.|
|Casio Gz'One Ravine 2|100.6 MB|Works without any issues, doesn't seem to drop a single frame.|
|LG VX5400|5.24 MB|Needs either music or SFX disabled with `sound.cfg`. Technically "runs" but later levels are almost unplayable.|
|LG VX5500|10.48 MB|Needs either music or SFX disabled with `sound.cfg`. Works fine otherwise.|
|LG VX8550 "Chocolate Spin"|13.6 MB|Needs either music or SFX disabled with `sound.cfg`. Works fine otherwise.|
|Samsung SCH-U350|? MB|Runs fine, but the keypad only lets you press one button at a time, which greatly reduces playability.|
|Samsung SCH-U640|52.4 MB|BOTH music and SFX must be disabled with `sound.cfg`, or the whole phone freezes on the title screen. Plays fine otherwise.|
|Sanyo W64SA|70 MB|Works without any issues with debug logging disabled. Frame hitches with debug builds each time doom.log is written to.
|ZTE C70|12.5 MB|Works without issue.|
|ZTE E520|12 MB|Works without issue.|