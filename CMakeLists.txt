cmake_minimum_required(VERSION 3.15)
project(despeckle CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(despeckle src/main.cpp src/despeckle_core.cpp)
target_include_directories(despeckle PRIVATE third_party)

find_package(OpenMP)
if(OpenMP_CXX_FOUND)
  target_link_libraries(despeckle PRIVATE OpenMP::OpenMP_CXX)
endif()

if(MSVC)
  target_compile_options(despeckle PRIVATE /W3)
endif()
