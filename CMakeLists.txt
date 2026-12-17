cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)

if(NOT DEFINED PROJECT_VER)
    set(PROJECT_VER "ota-1.11.13")
endif()

project(neon_aquarium)
