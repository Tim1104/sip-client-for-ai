# FindLAME.cmake — 查找 libmp3lame（MP3 编码）
# 输出：LAME_FOUND, LAME_INCLUDE_DIRS, LAME_LIBRARIES
# 支持 Homebrew（/opt/homebrew、/usr/local）与常见 Linux 路径

find_path(LAME_INCLUDE_DIR
  NAMES lame/lame.h
  HINTS
    /opt/homebrew/include
    /usr/local/include
    /usr/include
  PATH_SUFFIXES lame)

find_library(LAME_LIBRARY
  NAMES mp3lame
  HINTS
    /opt/homebrew/lib
    /usr/local/lib
    /usr/lib
    /usr/lib/x86_64-linux-gnu
    /usr/lib/aarch64-linux-gnu)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(LAME
  REQUIRED_VARS LAME_INCLUDE_DIR LAME_LIBRARY)

if(LAME_FOUND)
  set(LAME_INCLUDE_DIRS ${LAME_INCLUDE_DIR})
  set(LAME_LIBRARIES ${LAME_LIBRARY})
  if(NOT TARGET LAME::LAME)
    add_library(LAME::LAME UNKNOWN IMPORTED)
    set_target_properties(LAME::LAME PROPERTIES
      IMPORTED_LOCATION "${LAME_LIBRARY}"
      INTERFACE_INCLUDE_DIRECTORIES "${LAME_INCLUDE_DIR}")
  endif()
endif()

mark_as_advanced(LAME_INCLUDE_DIR LAME_LIBRARY)
