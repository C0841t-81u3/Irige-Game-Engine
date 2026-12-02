cmake_minimum_required(VERSION 3.20)
project(cpp_camera_bob VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(cpp_camera_bob SHARED
    camera_bob.cpp
)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    target_include_directories(cpp_camera_bob PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../include"
    )
else()
    target_include_directories(cpp_camera_bob PRIVATE
        "${CMAKE_SOURCE_DIR}/include"
    )
    set_target_properties(cpp_camera_bob PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:irige_engine>/scripts"
        RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:irige_engine>/scripts"
        LIBRARY_OUTPUT_DIRECTORY_DEBUG "$<TARGET_FILE_DIR:irige_engine>/scripts"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "$<TARGET_FILE_DIR:irige_engine>/scripts"
        LIBRARY_OUTPUT_DIRECTORY_RELEASE "$<TARGET_FILE_DIR:irige_engine>/scripts"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "$<TARGET_FILE_DIR:irige_engine>/scripts"
        LIBRARY_OUTPUT_DIRECTORY_RELWITHDEBINFO "$<TARGET_FILE_DIR:irige_engine>/scripts"
        RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "$<TARGET_FILE_DIR:irige_engine>/scripts"
        LIBRARY_OUTPUT_DIRECTORY_MINSIZEREL "$<TARGET_FILE_DIR:irige_engine>/scripts"
        RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "$<TARGET_FILE_DIR:irige_engine>/scripts"
    )
endif()

if(WIN32)
    set_target_properties(cpp_camera_bob PROPERTIES PREFIX "")
endif()

if(MSVC)
    target_compile_options(cpp_camera_bob PRIVATE /W4)
else()
    target_compile_options(cpp_camera_bob PRIVATE -Wall -Wextra -Wpedantic)
endif()
