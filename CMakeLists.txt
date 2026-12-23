# PrBoom for BREW handsets (software rendering), built with brew-cmake-toolchain.
#
#   cmake -B build -DCMAKE_TOOLCHAIN_FILE=/path/to/brew-cmake-toolchain/brew.cmake \
#         -DUSE_SYSTEM_TOOLCHAIN=ON .
#   cmake --build build
#
# The toolchain expects the platform SDK in <toolchain>/platform_sdk_root/sdk.
# The original Zeebo/OpenGL ES build is still src/Makefile.

cmake_minimum_required(VERSION 3.17)
project(prboom_brew C)

option(BREW_SOUND  "Build the IMedia sound + MIDI backend (needs AEEIMedia.h)" OFF)
option(BREW_ROTATE "Turn the picture 90 degrees on portrait screens" ON)

set(DOOM_SRC
    r_demo.c r_sky.c doomdef.c p_setup.c m_menu.c r_fps.c g_game.c m_argv.c
    md5.c p_enemy.c p_ceilng.c p_lights.c brew.c brew_blit.c p_saveg.c
    r_draw.c z_zone.c d_deh.c lprintf.c p_plats.c i_sshot.c p_pspr.c
    mathfixed.c p_tick.c d_items.c p_maputl.c wi_stuff.c v_video.c m_misc.c
    st_lib.c p_floor.c p_doors.c m_random.c p_checksum.c p_user.c w_wad.c
    hu_lib.c p_inter.c s_sound.c m_cheat.c p_map.c p_sight.c prboom.c info.c
    i_main.c r_things.c w_memcache.c r_plane.c p_telept.c version.c r_patch.c
    p_switch.c p_mobj.c r_data.c i_video.c mmus2mid.c am_map.c p_genlin.c
    r_main.c hu_stuff.c f_wipe.c d_client.c i_network.c i_joy.c tables.c
    f_finale.c i_system.c sounds.c r_segs.c r_bsp.c d_main.c doomstat.c
    r_filter.c dstrings.c st_stuff.c z_bmalloc.c m_bbox.c p_spec.c)

option(BREW_MUSIC "MIDI music through the phone's synthesizer (IMedia); sound effects stay silent" ON)

if (BREW_SOUND)
    # the original Zeebo ADPCM/IAudioSource backend (needs AEEIMedia.h)
    list(APPEND DOOM_SRC i_sound.c IAudioSource.c)
elseif (BREW_MUSIC)
    list(APPEND DOOM_SRC i_sound_brew.c)
else()
    list(APPEND DOOM_SRC i_sound_null.c)
endif()

list(TRANSFORM DOOM_SRC PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/src/)

add_brew_module(prboom
    ${BREW_PLATFORM_SDK_ROOT}/src/AEEModGen.c
    ${BREW_PLATFORM_SDK_ROOT}/src/AEEAppGen.c
    ${DOOM_SRC})

target_include_directories(prboom PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(prboom PRIVATE BREW HAVE_CONFIG_H)
target_compile_options(prboom PRIVATE -std=gnu99 -O2 -fno-builtin)

# ARMv5TE adds LDRD/STRD, which fault on an ARM926 when the data is only
# 4-byte aligned (BREW's heap and module loader don't promise 8). ARMv5T
# code runs the same on ARM926 and ARM11 and never emits them.
option(BREW_ARMV5T "Build for ARMv5T (no LDRD/STRD) instead of ARMv5TE" ON)
if (BREW_ARMV5T)
    target_compile_options(prboom PRIVATE -march=armv5t)
endif()

if (NOT BREW_SOUND)
    target_compile_definitions(prboom PRIVATE BREW_NO_SOUND)
endif()
if (BREW_MUSIC AND NOT BREW_SOUND)
    target_compile_definitions(prboom PRIVATE BREW_MUSIC)
    # Experimental: sound effects through PCM IMedia players alongside the
    # MIDI music. Many phones can't play both at once.
    option(BREW_SFX "Sound effects through PCM IMedia players (experimental)" OFF)
    set(BREW_SFX_CHANNELS 8 CACHE STRING "Most PCM players for sound effects (1-16; fewer if the phone refuses)")
    if (BREW_SFX)
        target_compile_definitions(prboom PRIVATE BREW_SFX
                                   BREW_SFX_CHANNELS=${BREW_SFX_CHANNELS})
    endif()
endif()
option(BREW_DEBUG_LOG "Write everything to doom.log (start-up stages, 2 s heartbeat, sound details); off: only warnings and errors" OFF)
if (BREW_DEBUG_LOG)
    target_compile_definitions(prboom PRIVATE BREW_DEBUG_LOG)
endif()

option(BREW_FORCE_OFFSCREEN "Always draw into an own DIB and BitBlt it (skip the direct device-bitmap path)" OFF)
if (BREW_FORCE_OFFSCREEN)
    target_compile_definitions(prboom PRIVATE BREW_FORCE_OFFSCREEN)
endif()
option(BREW_ROTATE_CW "On portrait screens put the picture's top on the phone's right edge (keypad on the player's right) instead of the left" OFF)
if (BREW_ROTATE_CW)
    target_compile_definitions(prboom PRIVATE BREW_ROTATE_CW)
endif()
if (NOT BREW_ROTATE)
    target_compile_definitions(prboom PRIVATE BREW_NO_ROTATE)
endif()

# PrBoom pulls in a few libm/libgcc helpers (64-bit divide etc.).
target_link_libraries(prboom PRIVATE gcc)
