# The Direct3D 11 sample over yurba-embed.dll. In this folder:
#   cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release     (from a Visual Studio x64 developer prompt)
#   cmake --build build
#   build\yurba-embed-d3d11.exe
cmake_minimum_required(VERSION 3.28)
project(yurba-embed-sample LANGUAGES CXX)

# yurba-embed-client.lib is built with the DLL release CRT
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(YurbaEmbed CONFIG REQUIRED PATHS ${CMAKE_CURRENT_SOURCE_DIR}/.. NO_DEFAULT_PATH)

add_executable(yurba-embed-d3d11 WIN32 d3d11/main.cpp common.h)
target_compile_definitions(yurba-embed-d3d11 PRIVATE SAMPLE_CLIENT UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS
    SAMPLE_UI_DIR=L"${CMAKE_CURRENT_SOURCE_DIR}/ui")
target_compile_options(yurba-embed-d3d11 PRIVATE /utf-8 /EHsc)
target_link_libraries(yurba-embed-d3d11 PRIVATE yurba-embed-client d3d11 dxgi)
yurba_embed_copy_runtime(yurba-embed-d3d11)
