cmake_minimum_required(VERSION 3.24)
project(calldesk VERSION 0.1.0 LANGUAGES CXX)

# CallDesk AI — 开源 AI 呼叫中心桌面客户端（GPL-3.0-or-later）
# 规范：../aicall-ui/PRD.md；开工说明：../KICKOFF.md

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(CALLDESK_WITH_QT "构建 Qt 6 客户端目标（M1 起）" ON)
option(CALLDESK_WITH_PJSIP "启用 PJSIP 适配（M1 起）" ON)
option(CALLDESK_BUILD_TESTS "构建单元测试" ON)

# ---- 核心规则库（纯 C++17，不依赖 Qt / PJSIP / 网络，M0 已实现） ----
add_library(calldesk_core STATIC
  src/core/rules/config_rules.cpp
  src/core/rules/transfer_rules.cpp
)
target_include_directories(calldesk_core PUBLIC src)
target_compile_options(calldesk_core PRIVATE
  $<$<CXX_COMPILER_ID:MSVC>:/W4>
  $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra -Wpedantic>
)

# ---- Qt 6（UI 目标在 M1 添加；未安装 Qt 时仍可构建 core 与测试） ----
if(CALLDESK_WITH_QT)
  find_package(Qt6 6.5 QUIET COMPONENTS
    Core Gui Widgets Network WebSockets Sql Multimedia Quick QuickControls2)
  if(Qt6_FOUND)
    message(STATUS "Qt6 ${Qt6_VERSION} found (M1: add 'calldesk' executable here and link calldesk_core)")
    # M1 示例（待 src/app 实现后启用）：
    # add_executable(calldesk WIN32 MACOSX_BUNDLE src/app/main.cpp)
    # target_link_libraries(calldesk PRIVATE calldesk_core Qt6::Widgets Qt6::Network ...)
  else()
    message(STATUS "Qt6 not found — skipping client UI target (core library + tests still build)")
  endif()
endif()

# ---- PJSIP（GPLv2-or-later；客户端以 GPLv3 开源，无需 Teluu 商业授权，见 PRD 3.3.5） ----
if(CALLDESK_WITH_PJSIP)
  find_package(PJSIP QUIET)
  if(PJSIP_FOUND)
    message(STATUS "PJSIP found: ${PJSIP_LIBRARIES}")
  else()
    message(STATUS "PJSIP not found — sip/ adapter stays stubbed (see PRD 3.2 / 7.1)")
  endif()
endif()

# ---- 测试 ----
if(CALLDESK_BUILD_TESTS)
  enable_testing()
  add_executable(calldesk_rules_test tests/rules_test.cpp)
  target_link_libraries(calldesk_rules_test PRIVATE calldesk_core)
  add_test(NAME rules COMMAND calldesk_rules_test)
endif()
