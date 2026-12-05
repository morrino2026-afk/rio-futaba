cmake_minimum_required(VERSION 3.20)
project(unicore LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

add_library(imgui STATIC
  third_party/imgui/imgui.cpp
  third_party/imgui/imgui_draw.cpp
  third_party/imgui/imgui_tables.cpp
  third_party/imgui/imgui_widgets.cpp
  third_party/imgui/backends/imgui_impl_dx11.cpp
  third_party/imgui/backends/imgui_impl_win32.cpp)
target_include_directories(imgui PUBLIC
  third_party/imgui
  third_party/imgui/backends)
target_link_libraries(imgui PUBLIC d3d11 dxgi d3dcompiler dwmapi)

add_executable(unicore
  src/main.cpp
  src/access.cpp
  src/drv.cpp
  src/game.cpp
  src/features.cpp
  src/overlay.cpp)
target_include_directories(unicore PRIVATE include)
target_link_libraries(unicore PRIVATE
  imgui d3d11 dxgi d3dcompiler dwmapi psapi winmm ntdll)
target_compile_definitions(unicore PRIVATE UNICODE _UNICODE NOMINMAX)
target_compile_options(unicore PRIVATE
  -O2 -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter)
target_link_options(unicore PRIVATE
  -static -static-libgcc -static-libstdc++ -mwindows -municode)

set_target_properties(unicore PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/run")

if(EXISTS "${CMAKE_SOURCE_DIR}/driver/kmem.sys")
  add_custom_command(TARGET unicore POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:unicore>/driver"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/driver/kmem.sys"
            "$<TARGET_FILE_DIR:unicore>/driver/kmem.sys"
    COMMENT "Copying signed kernel driver")
endif()
