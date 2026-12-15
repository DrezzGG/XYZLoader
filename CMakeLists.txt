cmake_minimum_required(VERSION 3.22.1)
project(XYZLoader LANGUAGES CXX)

if(NOT DEFINED AML_SDK_ROOT OR NOT EXISTS "${AML_SDK_ROOT}/mod/amlmod.h")
    message(FATAL_ERROR "AML_SDK_ROOT must point to a checked-out AndroidModLoader repository")
endif()

add_library(xyzloader32 SHARED
    src/main/cpp/xyzloader.cpp
)

target_compile_features(xyzloader32 PRIVATE cxx_std_17)
target_compile_options(xyzloader32 PRIVATE -Wall -Wextra -Wpedantic)
target_include_directories(xyzloader32 PRIVATE "${AML_SDK_ROOT}")
find_library(log-lib log)
find_library(dl-lib dl)
target_link_libraries(xyzloader32 PRIVATE ${log-lib} ${dl-lib})
