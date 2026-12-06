cmake_minimum_required(VERSION 3.16)

# Secrets (WiFi) live in sdkconfig.local, which is git-ignored.
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.local")
  set(SDKCONFIG_DEFAULTS "sdkconfig.defaults;sdkconfig.local")
endif()

# Version comes from version.txt (CI overwrites it from the git tag).
file(READ "${CMAKE_CURRENT_LIST_DIR}/version.txt" PROJECT_VER)
string(STRIP "${PROJECT_VER}" PROJECT_VER)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(audio_bridge)
