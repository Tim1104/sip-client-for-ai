# 最小 FindPJSIP 模块（GPLv2-or-later）。M1 起可用，留给实现 Agent 完善：
# 产物：PJSIP_FOUND / PJSIP_INCLUDE_DIRS / PJSIP_LIBRARIES
# 需要：pjsua2（C++ 封装）、pj（core）、pjlib-util、pjmedia、pjnath、pjsip-simple、pjsip-ua、pjsip
# 建议由第三方构建脚本（scripts/build_pjsip.sh，待写）统一以 GPL 版源码编译并安装到 third_party/pjsip。

find_path(PJSIP_INCLUDE_DIR pjsua2.hpp
  PATH_SUFFIXES include
  HINTS ${PJSIP_ROOT} $ENV{PJSIP_ROOT} ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/pjsip/include
)
find_library(PJSIP_LIBRARY NAMES pjsua2
  HINTS ${PJSIP_ROOT} $ENV{PJSIP_ROOT} ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/pjsip/lib
)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(PJSIP DEFAULT_MSG PJSIP_INCLUDE_DIR PJSIP_LIBRARY)

if(PJSIP_FOUND)
  set(PJSIP_INCLUDE_DIRS ${PJSIP_INCLUDE_DIR})
  set(PJSIP_LIBRARIES ${PJSIP_LIBRARY} pjmedia pjnath pjsip-ua pjsip-simple pjsip pjlib-util pj)
endif()
mark_as_advanced(PJSIP_INCLUDE_DIR PJSIP_LIBRARY)
