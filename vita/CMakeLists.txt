# ReChanVita: PS Vita fork of ReChan.
#
# Renderer: pddi/vita (vitaGL over sceGxm, Cg shaders compiled at runtime by
# SceShaccCg). RC_PLATFORM_NULL stays defined, as on Switch: in game code it
# means "no desktop window/OS layer", not "no renderer".
#
#   cmake -S vita -B build-vita -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-vita -j

cmake_minimum_required(VERSION 3.16)

if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  if(NOT DEFINED ENV{VITASDK})
    message(FATAL_ERROR "Set VITASDK (e.g. export VITASDK=$HOME/vitasdk)")
  endif()
  set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "")
endif()

project(ReChanVita C CXX)
include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)

set(VITA_APP_NAME "ReChanVita")
# Title IDs are 4 uppercase letters + 5 digits. The digits echo SLUS-00684.
set(VITA_TITLEID  "RCHN00684")
set(VITA_VERSION  "00.50")   # ReChanVita 0.5

set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)
# For the editor's clangd: real Vita include paths instead of false errors.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)          # gnu++20, matching the Switch build

# Cortex-A9 with NEON, hard-float ABI (the VitaSDK default, stated explicitly).
# -ffunction-sections/-fdata-sections + --gc-sections drop the PC-only code
# that is compiled in but never referenced on Vita.
set(VITA_ARCH_FLAGS "-mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard")
# -fno-strict-aliasing: the decompiled PSX code type-puns through pointers
# (GCC flags explosive.cpp, kicknroll.cpp, colmgr.cpp). At -O3 GCC may reorder
# those accesses; this flag keeps them correct for a typical cost of <1-2%.
set(VITA_OPT_FLAGS "-fno-strict-aliasing")
set(CMAKE_C_FLAGS   "${CMAKE_C_FLAGS} ${VITA_ARCH_FLAGS} ${VITA_OPT_FLAGS} -ffunction-sections -fdata-sections")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${VITA_ARCH_FLAGS} ${VITA_OPT_FLAGS} -ffunction-sections -fdata-sections")
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,--gc-sections")

# Warnings that catch 64-bit-only assumptions when going down to 32-bit:
# pointer<->int truncation, shifts wider than the type, printf width mismatches.
set(RECHAN_WARNINGS -Wall -Wno-unused -Wpointer-arith -Wshift-count-overflow -Wformat=2)
set(RECHAN_C_WARNINGS -Wpointer-to-int-cast -Wint-to-pointer-cast)

set(RECHAN_DEFINES
  RC_PLATFORM_VITA
  RC_PLATFORM_NULL
  IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS
)

# On-console test tools: L+R+Select render views, VRAM dumps (automatic after
# 20 s of gameplay, and on each view switch), autotest_args.txt. Off for
# release builds; -DVITA_DEV_TOOLS=ON for test rounds.
option(VITA_DEV_TOOLS "Build the on-console test tools" OFF)
if(VITA_DEV_TOOLS)
  list(APPEND RECHAN_DEFINES RC_VITA_DEV_TOOLS)
endif()

# ---- libp3d (Pure3D runtime + pddi vitaGL backend + imgui) ------------------
file(GLOB_RECURSE P3D_SRC CONFIGURE_DEPENDS
  ${ROOT}/vendor/libp3d/p3d/*.cpp
  ${ROOT}/vendor/libp3d/pddi/vita/*.cpp)
file(GLOB IMGUI_SRC CONFIGURE_DEPENDS ${ROOT}/vendor/libp3d/vendor/imgui/*.cpp)

add_library(p3d STATIC ${P3D_SRC} ${IMGUI_SRC})
target_include_directories(p3d PUBLIC
  ${ROOT}/vendor/libp3d
  ${ROOT}/vendor/libp3d/vendor/imgui)
target_compile_definitions(p3d PUBLIC ${RECHAN_DEFINES})
# vitaGL and what it needs (vitaShaRK = runtime Cg compiler front end,
# mathneon = vitaGL's NEON maths), then the system stubs for pad and touch.
target_link_libraries(p3d PUBLIC
  vitaGL vitashark SceShaccCgExt mathneon
  SceShaccCg_stub taihen_stub SceKernelDmacMgr_stub SceGxm_stub SceDisplay_stub
  SceCommonDialog_stub SceAppMgr_stub SceSysmodule_stub SceIofilemgr_stub
  SceCtrl_stub SceTouch_stub)

# ---- game -------------------------------------------------------------------
set(GAME_DIRS ai gen fe snd xclib extra pc radlib radmovie)
set(GAME_SRC "")
foreach(d ${GAME_DIRS})
  file(GLOB s CONFIGURE_DEPENDS ${ROOT}/src/${d}/*.cpp ${ROOT}/src/${d}/*.c)
  list(APPEND GAME_SRC ${s})
endforeach()

add_executable(rechan ${GAME_SRC})
target_include_directories(rechan PRIVATE
  ${ROOT}/src
  ${ROOT}/vendor/miniaudio
  ${ROOT}/vendor/cgltf)
target_link_libraries(rechan PRIVATE p3d SceAudio_stub ScePower_stub pthread m)

# Process-param variables (vitaplatform.cpp). Nothing in the program reads
# them, so --gc-sections would drop them. vita-elf-create looks them up by
# name in the final ELF and copies them into the SELF's process param.
#
# pthread_cancel / pthread_once: libstdc++ (gthr-posix, non-glibc) decides
# "threads are active" by the address of the weak symbol pthread_cancel, and
# std::call_once goes through a weak pthread_once. Nothing in the game calls
# either, so the linker never pulled them from libpthread.a: both stayed 0 and
# every std::thread threw EPERM before pthread_create (hardware crash when
# starting the disc extractor, 2026-11-28). Forcing them in fixes both.
target_link_options(rechan PRIVATE
  -Wl,--undefined=sceUserMainThreadStackSize
  -Wl,--undefined=sceUserMainThreadCpuAffinityMask
  -Wl,--undefined=pthread_cancel
  -Wl,--undefined=pthread_once
  -Wl,--undefined=_pthread_stack_default_user
  # VitaSDK linker-script hook: gap between text and the 64 KiB-aligned data
  # segment. When text ends just below that boundary, vita-elf-create cannot fit
  # its SCE tables ("segment 1 overlaps"), and any code growth can trigger it.
  -Wl,--defsym=__sce_headroom=0x2000)

foreach(t p3d rechan)
  target_compile_options(${t} PRIVATE ${RECHAN_WARNINGS}
    $<$<COMPILE_LANGUAGE:C>:${RECHAN_C_WARNINGS}>)
endforeach()

vita_create_self(eboot.bin rechan UNSAFE)

# ReChan's own support files (res/pc: fonts, text, textures; no game data) go
# into the VPK as app0:pc/. vitaplatform.cpp copies them to ux0:data/rechan/pc
# on first launch, because the game opens them relative to its working dir.
#
# Not vita_create_vpk(): it joins every "-a src=dst" into one space-separated
# string, which splits "Europa Grotesk SH DemBol.ttf" into three arguments and
# fails. The two commands below are the same steps as that macro, with each
# argument kept whole (CMake list + VERBATIM).
file(GLOB_RECURSE PC_FILES RELATIVE ${ROOT}/res/pc CONFIGURE_DEPENDS ${ROOT}/res/pc/*)
# Not redistributable (embedded Elsner+Flake licence); the Vita HUD uses Roboto.
list(REMOVE_ITEM PC_FILES "fonts/Europa Grotesk SH DemBol.ttf")
set(PACK_ADD_ARGS "")
set(PACK_DEPS "")
foreach(f ${PC_FILES})
  list(APPEND PACK_ADD_ARGS -a "${ROOT}/res/pc/${f}=pc/${f}")
  list(APPEND PACK_DEPS "${ROOT}/res/pc/${f}")
endforeach()

# Bubble icon + LiveArea, made from res/rechanlogo512.png (ReChan's own logo, no
# game art). 8-bit indexed PNGs: RGBA images can fail promotion (0x8010113D).
foreach(f icon0.png livearea/contents/bg.png livearea/contents/startup.png
          livearea/contents/template.xml)
  list(APPEND PACK_ADD_ARGS -a "${CMAKE_CURRENT_SOURCE_DIR}/sce_sys/${f}=sce_sys/${f}")
  list(APPEND PACK_DEPS "${CMAKE_CURRENT_SOURCE_DIR}/sce_sys/${f}")
endforeach()

# Content stamp of pc/, shipped as app0:pc/.vpk_build (see pcstamp.cmake).
set(PC_LIST ${CMAKE_CURRENT_BINARY_DIR}/pc_files.txt)
string(REPLACE ";" "\n" PC_LIST_TEXT "${PC_FILES}")
file(WRITE ${PC_LIST} "${PC_LIST_TEXT}\n")
set(PC_STAMP ${CMAKE_CURRENT_BINARY_DIR}/pc_stamp.txt)
add_custom_command(OUTPUT ${PC_STAMP}
  COMMAND ${CMAKE_COMMAND} -DLIST=${PC_LIST} -DROOT=${ROOT} -DOUT=${PC_STAMP}
          -P ${CMAKE_CURRENT_SOURCE_DIR}/pcstamp.cmake
  DEPENDS ${PACK_DEPS} ${PC_LIST} ${CMAKE_CURRENT_SOURCE_DIR}/pcstamp.cmake
  COMMENT "Hashing pc/ support files"
  VERBATIM)
list(APPEND PACK_ADD_ARGS -a "${PC_STAMP}=pc/.vpk_build")
list(APPEND PACK_DEPS ${PC_STAMP})

set(SFO ${CMAKE_CURRENT_BINARY_DIR}/param.sfo)
set(VPK ${CMAKE_CURRENT_BINARY_DIR}/ReChanVita.vpk)
add_custom_command(OUTPUT ${SFO}
  COMMAND ${VITA_MKSFOEX} -s APP_VER=${VITA_VERSION} -s TITLE_ID=${VITA_TITLEID} ${VITA_APP_NAME} ${SFO}
  COMMENT "Generating param.sfo"
  VERBATIM)
add_custom_command(OUTPUT ${VPK}
  COMMAND ${VITA_PACK_VPK} ${PACK_ADD_ARGS} -s ${SFO} -b ${CMAKE_CURRENT_BINARY_DIR}/eboot.bin ${VPK}
  DEPENDS ${SFO} eboot.bin ${CMAKE_CURRENT_BINARY_DIR}/eboot.bin ${PACK_DEPS}
  COMMENT "Building ReChanVita.vpk (eboot + pc/ support files)"
  VERBATIM)
add_custom_target(rechan_vpk ALL DEPENDS ${VPK})
