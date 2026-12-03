cmake_minimum_required(VERSION 3.20)
project(hack LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(imgui STATIC
  third_party/imgui/imgui.cpp
  third_party/imgui/imgui_draw.cpp
  third_party/imgui/imgui_tables.cpp
  third_party/imgui/imgui_widgets.cpp
  third_party/imgui/backends/imgui_impl_dx11.cpp
  third_party/imgui/backends/imgui_impl_win32.cpp)
target_include_directories(imgui PUBLIC third_party/imgui third_party/imgui/backends)
target_link_libraries(imgui PUBLIC d3d11 dxgi d3dcompiler dwmapi)

add_library(hack SHARED src/main.cpp src/il2cpp.cpp resource.rc)
target_include_directories(hack PRIVATE include)
target_link_libraries(hack PRIVATE imgui d3d11 dxgi d3dcompiler dwmapi)
target_compile_definitions(hack PRIVATE UNICODE _UNICODE NOMINMAX)
target_compile_options(hack PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
target_link_options(hack PRIVATE -static -static-libgcc -static-libstdc++)

add_executable(inject src/inject.cpp resource.rc)
target_compile_definitions(inject PRIVATE UNICODE _UNICODE)
target_compile_options(inject PRIVATE -Wall -Wextra)
target_link_options(inject PRIVATE -static -static-libgcc -static-libstdc++)
