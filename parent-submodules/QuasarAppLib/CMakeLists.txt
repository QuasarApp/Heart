#
# Copyright (C) 2018-2027 QuasarApp.
# Distributed under the lgplv3 software license, see the accompanying
# Everyone is permitted to copy and distribute verbatim copies
# of this license document, but changing it is not allowed.
#

if(DEFINED QUASARAPP_LIBRARY)
  return()
else()
  set(QUASARAPP_LIBRARY 1)
  add_definitions(-DQUASARAPP_LIBRARY)
endif()

cmake_minimum_required(VERSION 3.19)

project(QuasarApp)

if(TARGET ${PROJECT_NAME})
  message("The ${PROJECT_NAME} already included in main Project")
  return()
endif()


include(CMake/QuasarApp.cmake)
include(CMake/Version.cmake)

set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

if (NOT QT_VERSION_MAJOR)
    find_package(QT NAMES Qt6 Qt5 COMPONENTS Core REQUIRED)
endif()

find_package(Qt${QT_VERSION_MAJOR} COMPONENTS Core REQUIRED)

option(QA_DISABLE_LOG "Disabled all logs (force sets verbose to 0)" OFF)

if (ANDROID OR IOS)
    option(QA_TESTS "Enable or disable tests of the QuasarApp library" OFF)
else()
    option(QA_TESTS "Enable or disable tests of the QuasarApp library" ON)
endif()

if (QA_DISABLE_LOG)
    add_definitions(-DQA_DISABLE_LOG)
endif()

file(GLOB SOURCE_CPP
    "src/*.cpp" "src/*.h"
    "src/Core/*.cpp" "src/Core/*.h"
    "src/Params/*.cpp" "src/Params/*.h"
    "src/Settings/*.cpp" "src/Settings/*.h"
    "src/Locales/*.cpp" "src/Locales/*.h"
    "src/HelpData/*.cpp" "src/HelpData/*.h"
    "src/OptionData/*.cpp" "src/OptionData/*.h"
    "src/Utils/*.cpp" "src/Utils/*.h"
)

qt_add_library(${PROJECT_NAME} ${SOURCE_CPP})
target_link_libraries(${PROJECT_NAME} PUBLIC Qt${QT_VERSION_MAJOR}::Core)
target_include_directories(${PROJECT_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/QuasarAppTests)

setVersion(1 6 0)

if (QA_TESTS)
    add_subdirectory(QuasarAppTests)
endif()

initAll()
make_directory("${CMAKE_CURRENT_SOURCE_DIR}/Distro")

addDoc(${PROJECT_NAME}Docs ${CMAKE_CURRENT_SOURCE_DIR}/doxygen.conf)


install(TARGETS ${PROJECT_NAME}
    BUNDLE DESTINATION .
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
