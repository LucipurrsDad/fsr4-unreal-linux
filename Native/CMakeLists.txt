cmake_minimum_required(VERSION 3.20)
project(FFXFsr4Features LANGUAGES CXX)

find_package(Vulkan REQUIRED)
add_library(ffx_fsr4_features SHARED fsr4_features.cpp)
target_compile_features(ffx_fsr4_features PRIVATE cxx_std_20)
target_link_libraries(ffx_fsr4_features PRIVATE Vulkan::Headers)
set_target_properties(ffx_fsr4_features PROPERTIES CXX_VISIBILITY_PRESET hidden)
