# Builds the virtual board and its end-to-end test:   virtual_board, test_e2e   (into virtual_board/bin/)
# Use ./build_cpp.sh from the project folder.  No OpenCV is needed here. (The simulated chip, harness.cpp, is not
# built by CMake: virtual_board builds it with Verilator the first time it runs.)
cmake_minimum_required(VERSION 3.10)
project(traffic_virtual_board CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
add_compile_options(-Wall -Wextra)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/bin)

find_package(Threads REQUIRED)

add_executable(virtual_board virtual_board.cpp)
target_link_libraries(virtual_board Threads::Threads)

add_executable(test_e2e test_e2e.cpp)
target_link_libraries(test_e2e Threads::Threads)
