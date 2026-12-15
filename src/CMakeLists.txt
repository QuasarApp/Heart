#
# Copyright (C) 2018-2027 QuasarApp.
# Distributed under the lgplv3 software license, see the accompanying
# Everyone is permitted to copy and distribute verbatim copies
# of this license document, but changing it is not allowed.
#

cmake_minimum_required(VERSION 3.19)


set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)


add_definitions(-DHEART_LIBRARY)

if (HEART_PRINT_SQL_QUERIES)
    add_definitions(-DHEART_PRINT_SQL_QUERIES)
endif()


if (HEART_PRINT_PACKAGES)
    add_definitions(-DHEART_PRINT_PACKAGES)
endif()

if (HEART_VALIDATE_PACKS)
    add_definitions(-DHEART_VALIDATE_PACKS)
endif()

configure_file_in(${PROJECT_NAME} "${CMAKE_CURRENT_SOURCE_DIR}/heart_global.cpp")

file(GLOB SOURCE_CPP
    "*.cpp" "*.h" "*.qrc"
    "public/*.cpp" "public/*.h" "public/*.qrc"
    "public/packages/*.cpp" "public/packages/*.h" "public/packages/*.qrc"
    "private/*.cpp" "private/*.h" "private/*.qrc"
)

set(PUBLIC_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(PUBLIC_INCLUDE_DIR ${PUBLIC_INCLUDE_DIR} "${CMAKE_CURRENT_SOURCE_DIR}/public")
set(PUBLIC_INCLUDE_DIR ${PUBLIC_INCLUDE_DIR} "${CMAKE_CURRENT_SOURCE_DIR}/public/packages")
set(PRIVATE_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/private")


add_library(${PROJECT_NAME} ${SOURCE_CPP})
target_link_libraries(${PROJECT_NAME} PUBLIC Qt::Core Qt::Network Qt::Sql Qt::Concurrent QuasarApp crc xxh3)
if (HEART_SSL)
    target_link_libraries(${PROJECT_NAME} PUBLIC easyssl)
    # USE_HEART_SSL changes the layout of the public AbstractNode class (the
    # define guards its data members and virtual methods), so it must be a
    # PUBLIC interface definition of the target: every consumer that includes
    # abstractnode.h - HeartTests and the downstream Games/Ecliptica projects -
    # has to compile the header with the same define. A directory scoped
    # add_definitions() would define it for libHeart only, and the mismatching
    # sizeof(QH::AbstractNode) / vtable layout is an ODR violation that
    # corrupts the heap and hangs the node tests.
    target_compile_definitions(${PROJECT_NAME} PUBLIC USE_HEART_SSL)
endif()

target_include_directories(${PROJECT_NAME} PUBLIC ${PUBLIC_INCLUDE_DIR})
target_include_directories(${PROJECT_NAME} PRIVATE ${PRIVATE_INCLUDE_DIR})
