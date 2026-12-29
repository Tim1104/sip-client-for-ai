cmake_minimum_required(VERSION 3.24)
project(calldesk VERSION 0.1.0 LANGUAGES CXX)

# 自定义 Find 模块（FindPJSIP）
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# CallDesk AI — 开源 AI 呼叫中心桌面客户端（GPL-3.0-or-later）
# 规范：../aicall-ui/PRD.md；开工说明：../KICKOFF.md

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(CALLDESK_WITH_QT "构建 Qt 6 客户端目标" ON)
option(CALLDESK_WITH_PJSIP "启用 PJSIP 适配" ON)
option(CALLDESK_BUILD_TESTS "构建单元测试" ON)
option(CALLDESK_WITH_MP3 "启用 MP3 录音编码（依赖 libmp3lame）" ON)

set(CALLDESK_SOURCE_URL "https://gitee.com/calldesk/calldesk" CACHE STRING "关于页显示的开源源码地址")

# ---- 核心与各业务模块（纯 C++17，不依赖 Qt / PJSIP；Qt 源文件以 *_qt.cpp 结尾） ----
set(CORE_DIRS
  src/core src/storage src/calls src/sip src/media src/transcription src/records src/contacts
  src/ai src/mail src/telemetry src/updater src/autostart src/diagnostics src/app)
set(CALLDESK_CORE_SOURCES "")
foreach(dir IN LISTS CORE_DIRS)
  file(GLOB_RECURSE _found CONFIGURE_DEPENDS "${dir}/*.cpp")
  list(APPEND CALLDESK_CORE_SOURCES ${_found})
endforeach()
list(FILTER CALLDESK_CORE_SOURCES EXCLUDE REGEX "(_qt\\.cpp$|main_qt\\.cpp$|pjsip_)")

find_package(SQLite3 REQUIRED)
if(TARGET SQLite3::SQLite3)
  set(CALLDESK_SQLITE_TARGET SQLite3::SQLite3)
else()
  set(CALLDESK_SQLITE_TARGET SQLite::SQLite3)
endif()

add_library(calldesk_core STATIC ${CALLDESK_CORE_SOURCES})
target_include_directories(calldesk_core PUBLIC src)
target_link_libraries(calldesk_core PUBLIC ${CALLDESK_SQLITE_TARGET})
target_compile_definitions(calldesk_core PUBLIC
  CALLDESK_VERSION="${PROJECT_VERSION}"
  CALLDESK_SOURCE_URL="${CALLDESK_SOURCE_URL}")

# ---- MP3 录音编码（libmp3lame，LGPL-2.0，与 GPL-3.0 兼容）----
if(CALLDESK_WITH_MP3)
  find_package(LAME QUIET)
  if(LAME_FOUND)
    message(STATUS "LAME found: ${LAME_LIBRARIES}")
    target_link_libraries(calldesk_core PUBLIC LAME::LAME)
    target_compile_definitions(calldesk_core PUBLIC CALLDESK_HAVE_MP3=1)
  else()
    message(STATUS "libmp3lame not found — MP3 录音不可用，回退 WAV（brew install lame 或 apt install libmp3lame-dev）")
  endif()
endif()
target_compile_options(calldesk_core PRIVATE
  $<$<CXX_COMPILER_ID:MSVC>:/W4>
  $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra -Wpedantic>)
if(APPLE)
  target_link_libraries(calldesk_core PUBLIC "-framework Security" "-framework CoreFoundation")
endif()

# ---- Qt 6 客户端（未安装 Qt 时仍可构建 core 与测试） ----
if(CALLDESK_WITH_QT)
  find_package(Qt6 6.5 QUIET COMPONENTS Core Gui Widgets Network WebSockets Sql Multimedia)
  if(Qt6_FOUND)
    message(STATUS "Qt6 ${Qt6_VERSION} found — building calldesk executable")
    file(GLOB_RECURSE CALLDESK_QT_SOURCES CONFIGURE_DEPENDS
      "src/app/main_qt.cpp" "src/ui/*_qt.cpp")
    add_executable(calldesk WIN32 MACOSX_BUNDLE ${CALLDESK_QT_SOURCES})
    target_include_directories(calldesk PRIVATE src)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/packaging/macos/Info.plist.in")
      set_target_properties(calldesk PROPERTIES
        MACOSX_BUNDLE_BUNDLE_NAME "CallDesk AI"
        MACOSX_BUNDLE_GUI_IDENTIFIER "cn.calldesk.app"
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/packaging/macos/Info.plist.in")
    else()
      set_target_properties(calldesk PROPERTIES
        MACOSX_BUNDLE_BUNDLE_NAME "CallDesk AI"
        MACOSX_BUNDLE_GUI_IDENTIFIER "cn.calldesk.app")
    endif()
    target_link_libraries(calldesk PRIVATE calldesk_core
      Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::WebSockets Qt6::Sql Qt6::Multimedia)

    # ---- 国际化（lupdate 提取 / lrelease 编译 .qm；默认 zh-CN，en 为 P2 全量）----
    find_package(Qt6 6.5 QUIET COMPONENTS LinguistTools)
    if(Qt6LinguistTools_FOUND)
      set(CALLDESK_TS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/i18n")
      set(CALLDESK_TS_FILES
        "${CALLDESK_TS_DIR}/calldesk_zh_CN.ts"
        "${CALLDESK_TS_DIR}/calldesk_en.ts")
      # 手动更新翻译：cmake --build . --target update_translations
      add_custom_target(update_translations
        COMMAND Qt6::lupdate -locations relative -no-obsolete
          ${CALLDESK_QT_SOURCES} -ts ${CALLDESK_TS_FILES}
        COMMENT "lupdate：从源码提取可翻译字符串到 .ts"
        VERBATIM)
      qt_add_lrelease(calldesk QM_FILES_OUTPUT_VARIABLE CALLDESK_QM_FILES
        TS_FILES ${CALLDESK_TS_FILES})
      add_custom_target(translations DEPENDS ${CALLDESK_QM_FILES})
      add_dependencies(calldesk translations)
      foreach(qm IN LISTS CALLDESK_QM_FILES)
        get_filename_component(qm_name "${qm}" NAME)
        # 部署 .qm 到构建目录 translations/ 子目录（运行时搜索路径之一）
        add_custom_command(TARGET calldesk POST_BUILD
          COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:calldesk>/translations"
          COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${qm}" "$<TARGET_FILE_DIR:calldesk>/translations/${qm_name}"
          COMMENT "部署翻译 ${qm_name}")
      endforeach()
    else()
      message(STATUS "Qt6 LinguistTools not found — skipping .ts/.qm translation build")
    endif()
  else()
    message(STATUS "Qt6 not found — skipping client UI target (core library + tests still build)")
  endif()
endif()

# ---- PJSIP（GPLv2-or-later；客户端以 GPLv3 开源，无需 Teluu 商业授权，见 PRD 3.3.5） ----
if(CALLDESK_WITH_PJSIP)
  find_package(PJSIP QUIET)
  if(PJSIP_FOUND)
    message(STATUS "PJSIP found: ${PJSIP_LIBRARIES}")
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/sip/pjsip_engine.cpp")
      target_sources(calldesk_core PRIVATE src/sip/pjsip_engine.cpp)
      target_include_directories(calldesk_core PRIVATE ${PJSIP_INCLUDE_DIRS})
      target_link_libraries(calldesk_core PUBLIC ${PJSIP_LIBRARIES})
      target_compile_definitions(calldesk_core PUBLIC CALLDESK_HAVE_PJSIP=1 PJ_AUTOCONF=1)
      # 与 scripts/build_pjsip.sh 生成的 libpjproject.pc 一致的字节序定义（pj/config.h 必需）
      include(TestBigEndian)
      test_big_endian(CALLDESK_IS_BIG_ENDIAN)
      if(CALLDESK_IS_BIG_ENDIAN)
        target_compile_definitions(calldesk_core PUBLIC PJ_IS_BIG_ENDIAN=1 PJ_IS_LITTLE_ENDIAN=0)
      else()
        target_compile_definitions(calldesk_core PUBLIC PJ_IS_BIG_ENDIAN=0 PJ_IS_LITTLE_ENDIAN=1)
      endif()
    else()
      message(STATUS "src/sip/pjsip_engine.cpp not present yet — using MockSipEngine")
    endif()
  else()
    message(STATUS "PJSIP not found — sip/ uses MockSipEngine (see PRD 3.2 / 7.1)")
  endif()
endif()

# ---- 测试 ----
if(CALLDESK_BUILD_TESTS)
  enable_testing()
  add_executable(calldesk_rules_test tests/rules_test.cpp)
  target_link_libraries(calldesk_rules_test PRIVATE calldesk_core)
  add_test(NAME rules COMMAND calldesk_rules_test)

  file(GLOB_RECURSE UNIT_TEST_SOURCES CONFIGURE_DEPENDS "tests/test_*.cpp")
  add_executable(calldesk_unit_tests ${UNIT_TEST_SOURCES})
  target_include_directories(calldesk_unit_tests PRIVATE tests)
  target_link_libraries(calldesk_unit_tests PRIVATE calldesk_core)
  add_test(NAME unit COMMAND calldesk_unit_tests)
endif()
