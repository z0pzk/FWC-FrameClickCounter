cmake_minimum_required(VERSION 3.21)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Включите эту строку, если проект собран на Apple Silicon и нужны универсальные бинарники:
# set(CMAKE_OSX_ARCHITECTURES "x86_64;arm64")

project(FrameClickCounter VERSION 1.0.0)

file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS src/*.cpp)
add_library(${PROJECT_NAME} SHARED ${SOURCES})

if (NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR
        "Unable to find Geode SDK! Please set the GEODE_SDK environment variable "
        "or add a geode.sdk file to local/env.json with the path to the SDK."
    )
else()
    message(STATUS "Found Geode SDK: $ENV{GEODE_SDK}")
endif()

add_subdirectory($ENV{GEODE_SDK} ${CMAKE_CURRENT_BINARY_DIR}/geode)

# ImGui для оверлея: gd-imgui-cocos тянет dear imgui через CPM (идёт вместе с Geode SDK).
# Тег 1.0.0 несовместим с Geode v6 — пиним голову ветки geode (v6-совместимая, imgui 1.92.4).
CPMAddPackage("gh:matcool/gd-imgui-cocos#934958c68b1f050a8976d893584fa71368c1df1f")
target_link_libraries(${PROJECT_NAME} imgui-cocos)

setup_geode_mod(${PROJECT_NAME})
