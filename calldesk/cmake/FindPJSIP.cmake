# SPDX-License-Identifier: GPL-3.0-or-later
# 查找 PJSIP（pjproject 2.14+，GPLv2-or-later / 商业双许可；客户端整体 GPLv3）。
# 产物：PJSIP_FOUND / PJSIP_INCLUDE_DIRS / PJSIP_LIBRARIES / PJSIP_ROOT
# 需要：pjsua2（C++ 封装）、pj（core）、pjlib-util、pjmedia（含 codec/audiodev/videodev）、
#       pjnath、pjsip-simple、pjsip-ua、pjsip，以及 OpenSSL（启用 TLS 时）。
# 由 scripts/build_pjsip.sh 编译安装到 calldesk/third_party/pjsip（不入库），
# 也可通过 -DPJSIP_ROOT=... 或环境变量 PJSIP_ROOT 指向自定义安装前缀。

set(PJSIP_ROOT "${PJSIP_ROOT}" CACHE PATH "PJSIP 安装前缀（含 include/ 与 lib/）")

set(_pjsip_hints
  ${PJSIP_ROOT}
  $ENV{PJSIP_ROOT}
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pjsip
  ${CMAKE_CURRENT_LIST_DIR}/../third_party/pjsip
)

find_path(PJSIP_INCLUDE_DIR pjsua2.hpp
  PATH_SUFFIXES include
  HINTS ${_pjsip_hints}
)

# 静态库可能带目标三元组后缀（例如 macOS 上 libpjsua2-arm-apple-darwin23.6.0.a），
# 先按 CMake 标准名查找，找不到再从 include 上级的 lib/ 目录做通配查找。
find_library(PJSIP_PJSUA2_LIBRARY NAMES pjsua2
  HINTS ${_pjsip_hints}
  PATH_SUFFIXES lib
)

set(_pjsip_prefix "")
if(PJSIP_INCLUDE_DIR)
  get_filename_component(_pjsip_prefix "${PJSIP_INCLUDE_DIR}" DIRECTORY)
endif()
set(PJSIP_LIB_DIR "${_pjsip_prefix}/lib")

if(PJSIP_INCLUDE_DIR AND NOT PJSIP_PJSUA2_LIBRARY)
  file(GLOB _cand "${PJSIP_LIB_DIR}/libpjsua2*.a" "${PJSIP_LIB_DIR}/libpjsua2*.lib")
  if(_cand)
    list(SORT _cand)
    list(GET _cand 0 PJSIP_PJSUA2_LIBRARY)
  endif()
endif()

if(PJSIP_INCLUDE_DIR AND PJSIP_PJSUA2_LIBRARY)
  if(NOT PJSIP_ROOT)
    set(PJSIP_ROOT "${_pjsip_prefix}")
  endif()

  set(PJSIP_LIBRARIES "${PJSIP_PJSUA2_LIBRARY}")
  # 从 pjsua2 库文件名推导平台三元组后缀（如 -x86_64-unknown-linux-gnu / -arm-apple-darwin...），
  # 用于精确拼接各库文件名，避免 lib<base>-*.a 通配把子库（pjsip-simple/pjmedia-codec）误当本体
  get_filename_component(_pjsua2_name "${PJSIP_PJSUA2_LIBRARY}" NAME_WE)
  set(_pjsip_triplet "")
  if(_pjsua2_name MATCHES "^libpjsua2(.+)$")
    set(_pjsip_triplet "${CMAKE_MATCH_1}")
  endif()

  # 静态库链接顺序：上层依赖在前，底层依赖在后
  foreach(_base pjsua pjsip-ua pjsip-simple pjsip pjmedia-codec pjmedia-videodev
                pjmedia-audiodev pjmedia pjnath pjlib-util srtp resample gsmcodec
                speex ilbccodec g7221codec pj)
    set(_lib "")
    find_library(_std_${_base} NAMES ${_base}
      HINTS ${_pjsip_hints}
      PATH_SUFFIXES lib
    )
    if(_std_${_base})
      set(_lib "${_std_${_base}}")
    else()
      # 1) 精确无后缀名：lib<base>.a / lib<base>.lib
      if(EXISTS "${PJSIP_LIB_DIR}/lib${_base}.a")
        set(_lib "${PJSIP_LIB_DIR}/lib${_base}.a")
      elseif(EXISTS "${PJSIP_LIB_DIR}/lib${_base}.lib")
        set(_lib "${PJSIP_LIB_DIR}/lib${_base}.lib")
      # 2) 精确带三元组名：lib<base><triplet>.a / .lib（与 pjsua2 同三元组）
      elseif(_pjsip_triplet AND EXISTS "${PJSIP_LIB_DIR}/lib${_base}${_pjsip_triplet}.a")
        set(_lib "${PJSIP_LIB_DIR}/lib${_base}${_pjsip_triplet}.a")
      elseif(_pjsip_triplet AND EXISTS "${PJSIP_LIB_DIR}/lib${_base}${_pjsip_triplet}.lib")
        set(_lib "${PJSIP_LIB_DIR}/lib${_base}${_pjsip_triplet}.lib")
      else()
        # 3) 兜底：通配查找（保留旧行为）
        file(GLOB _c "${PJSIP_LIB_DIR}/lib${_base}*.a" "${PJSIP_LIB_DIR}/lib${_base}*.lib")
        if(_c)
          list(SORT _c)
          list(GET _c 0 _lib)
        endif()
      endif()
    endif()
    if(_lib)
      list(APPEND PJSIP_LIBRARIES "${_lib}")
    endif()
  endforeach()

  # OpenSSL：PJSIP 以 --with-ssl 编译时需要（TLS 传输 + SRTP 密钥交换）
  if(NOT OPENSSL_ROOT_DIR)
    foreach(_ssl /opt/homebrew/opt/openssl@3 /usr/local/opt/openssl@3
                 /opt/homebrew/opt/openssl /usr/local/opt/openssl)
      if(EXISTS "${_ssl}/include/openssl/ssl.h")
        set(OPENSSL_ROOT_DIR "${_ssl}")
        break()
      endif()
    endforeach()
  endif()
  find_package(OpenSSL QUIET)
  if(OpenSSL_FOUND)
    list(APPEND PJSIP_LIBRARIES OpenSSL::SSL OpenSSL::Crypto)
  else()
    message(WARNING "PJSIP: OpenSSL not found — TLS transport / SRTP 可能链接失败")
  endif()

  find_package(Threads REQUIRED)
  list(APPEND PJSIP_LIBRARIES Threads::Threads)
  if(APPLE)
    list(APPEND PJSIP_LIBRARIES
      "-framework CoreAudio" "-framework CoreServices" "-framework AudioUnit"
      "-framework AudioToolbox" "-framework Foundation" "-framework AppKit")
  elseif(UNIX)
    find_library(_PJSIP_ASOUND asound)
    if(_PJSIP_ASOUND)
      list(APPEND PJSIP_LIBRARIES "${_PJSIP_ASOUND}")
    endif()
    # Linux 上 pjlib 的 guid_uuid.c 依赖 libuuid（uuid_generate/uuid_unparse）
    find_library(_PJSIP_UUID uuid)
    if(_PJSIP_UUID)
      list(APPEND PJSIP_LIBRARIES "${_PJSIP_UUID}")
    endif()
  endif()
endif()

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(PJSIP DEFAULT_MSG PJSIP_INCLUDE_DIR PJSIP_PJSUA2_LIBRARY)

if(PJSIP_FOUND)
  set(PJSIP_INCLUDE_DIRS ${PJSIP_INCLUDE_DIR})
endif()

mark_as_advanced(PJSIP_INCLUDE_DIR PJSIP_PJSUA2_LIBRARY PJSIP_LIB_DIR PJSIP_ROOT)
