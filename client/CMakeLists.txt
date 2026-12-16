# =============================================================================
# ⚠️ 当前项目路径含中文（D:\我的小项目\TYChat），CMake + mingw32-make 无法工作：
#   mingw32-make 调用 cmake.exe 时命令行按 ANSI 代码页转码，中文路径还原失败，
#   表现为 VerifyGlobs.cmake / AutogenInfo.json "not readable"。
#
#   因此**官方构建入口是 scripts/build-client.ps1**（直接调 g++/moc/windres，
#   工作目录切到 client/，只传 ASCII 相对路径）。
#
#   本文件保留仅作参考：如果将来项目移到纯 ASCII 路径，可改用：
#     cmake -G "MinGW Makefiles" -B build/client -S client ^
#           -DCMAKE_PREFIX_PATH=D:/Qt/6.8.3/mingw_64 -DCMAKE_BUILD_TYPE=Release
#     cmake --build build/client -j
# =============================================================================
cmake_minimum_required(VERSION 3.16)

project(TYChat VERSION 0.1.0 LANGUAGES CXX)

# 共享契约头（tychat-protocol submodule 的 shared/plugin-api.h）。
set(TYCHAT_SHARED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/tychat-protocol/shared" CACHE PATH "共享契约头文件目录")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Qt 自动化：moc / 资源
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Network)

qt_standard_project_setup()

# ---------------------------------------------------------------------------
# 源文件：用 GLOB 是为了多轮开发时新增 .cpp 不必改 CMakeLists
# CONFIGURE_DEPENDS 让新增文件自动触发重新 configure（CMake >= 3.12）
# ---------------------------------------------------------------------------
# 注意：不使用 CONFIGURE_DEPENDS —— 它会生成 VerifyGlobs.cmake，而 mingw32-make
# 在含中文的路径下调用 cmake -P 时会因命令行编码错乱而失败。新增源文件后手动重跑 configure。
file(GLOB_RECURSE TYCHAT_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h"
)

set(TYCHAT_RC "${CMAKE_CURRENT_SOURCE_DIR}/resources/app.rc")
set(TYCHAT_COMMON_SOURCES ${TYCHAT_SOURCES} ${TYCHAT_RC})

# ---------------------------------------------------------------------------
# GUI 客户端（无控制台窗口）
# ---------------------------------------------------------------------------
qt_add_executable(tychat WIN32 ${TYCHAT_COMMON_SOURCES})

target_include_directories(tychat PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/resources"
    "${TYCHAT_SHARED_DIR}"
)

target_link_libraries(tychat PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Network
)

target_compile_definitions(tychat PRIVATE
    TYCHAT_VERSION="${PROJECT_VERSION}"
)

# .rc 里引用同目录的 app.manifest，windres 按该目录解析
set_source_files_properties(${TYCHAT_RC} PROPERTIES
    COMPILE_FLAGS "-I${CMAKE_CURRENT_SOURCE_DIR}/resources"
)

if (MSVC)
    target_compile_options(tychat PRIVATE /W4 /utf-8)
else()
    target_compile_options(tychat PRIVATE -Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8)
    # ⚠️ 不要加 -static-libgcc / -static-libstdc++：
    #    Qt6 的 DLL 依赖动态 libstdc++-6.dll，若主程序静态链接，会出现两套 STL 运行时，
    #    跨 DLL 边界时堆被破坏（实测 STATUS_HEAP_CORRUPTION / ACCESS_VIOLATION）。
    #    运行时依赖 libstdc++-6.dll / libgcc_s_seh-1.dll / libwinpthread-1.dll，由打包步骤带上。
endif()

set_target_properties(tychat PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    VERSION ${PROJECT_VERSION}
)

message(STATUS "TYChat ${PROJECT_VERSION} -> ${CMAKE_BINARY_DIR}/bin/tychat.exe")
