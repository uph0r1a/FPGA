# Builds the camera programs:   sender, tune_thresholds, make_synthetic_video, test_sender, capture_trace
# The programs end up in camera/bin/.   Use ./build_cpp.sh from the project folder, or:
#     cmake -S camera -B camera/build && cmake --build camera/build -j
cmake_minimum_required(VERSION 3.10)
project(traffic_camera CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
if(MSVC)
  add_compile_options(/W3 /utf-8)
else()
  add_compile_options(-Wall -Wextra)
endif()
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/bin)
# (Visual Studio puts programs into a Debug/Release subfolder unless told otherwise)
foreach(config RELEASE DEBUG RELWITHDEBINFO MINSIZEREL)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${config} ${CMAKE_CURRENT_SOURCE_DIR}/bin)
endforeach()

find_package(OpenCV REQUIRED)
find_package(Threads REQUIRED)

add_library(camera_lib STATIC camera_common.cpp serial_port.cpp synthetic_video.cpp)
target_include_directories(camera_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${OpenCV_INCLUDE_DIRS})
target_link_libraries(camera_lib PUBLIC ${OpenCV_LIBS} Threads::Threads)
if(WIN32)
  target_link_libraries(camera_lib PUBLIC ws2_32 advapi32)   # sockets and the list of COM ports
endif()

add_executable(sender sender.cpp)
target_link_libraries(sender camera_lib)

add_executable(tune_thresholds tune_thresholds.cpp)
target_link_libraries(tune_thresholds camera_lib)

add_executable(make_synthetic_video make_synthetic_video.cpp)
target_link_libraries(make_synthetic_video camera_lib)

add_executable(test_sender test_sender.cpp)
target_link_libraries(test_sender camera_lib)

# Windows only: checks the Windows serial / socket code (no camera, no board needed)
if(WIN32)
  add_executable(windows_smoke_test windows_smoke_test.cpp)
  target_link_libraries(windows_smoke_test camera_lib)
endif()

# records what the sender writes to a pseudo serial port (needs no OpenCV itself; Linux and macOS only: it uses a pty)
if(NOT WIN32)
  add_executable(capture_trace capture_trace.cpp)
endif()
