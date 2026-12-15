cmake_minimum_required(VERSION 3.22.1)
project(XYZLoader LANGUAGES CXX)

add_library(xyzloader32 SHARED
    src/main/cpp/xyzloader.cpp
)

target_compile_features(xyzloader32 PRIVATE cxx_std_17)
target_compile_options(xyzloader32 PRIVATE -Wall -Wextra -Wpedantic)
find_library(log-lib log)
target_link_libraries(xyzloader32 PRIVATE ${log-lib})
