cmake_minimum_required(VERSION 3.28)
project(YurbaEmbed LANGUAGES C CXX)
# yurba_require() comes with YurbaHTML: the sibling folder, or downloaded
if(NOT COMMAND yurba_require)
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/../YurbaHTML/cmake/YurbaCommon.cmake)
        include(${CMAKE_CURRENT_SOURCE_DIR}/../YurbaHTML/cmake/YurbaCommon.cmake)
    else()
        set(YURBA_GIT_BASE https://github.com/Yurba-Studio CACHE STRING "Where the Yurba projects not in YURBA_WORKSPACE are downloaded from")
        set(YURBA_GIT_TAG main CACHE STRING "The branch or tag of a downloaded Yurba project whose yurba_require names no TAG")
        include(FetchContent)
        FetchContent_Declare(YurbaHTML GIT_REPOSITORY ${YURBA_GIT_BASE}/yurba-html.git GIT_TAG ${YURBA_GIT_TAG}
            GIT_SHALLOW TRUE SOURCE_SUBDIR _none)
        FetchContent_MakeAvailable(YurbaHTML)
        include(${yurbahtml_SOURCE_DIR}/cmake/YurbaCommon.cmake)
    endif()
endif()
# OFF: no developer tools and no remote debugging (open_devtools and start_remote_debugging fail)
option(YURBA_EMBED_DEVTOOLS "Build YurbaEmbed with YurbaHTML-DevTools" ON)
if(YURBA_EMBED_DEVTOOLS)
    yurba_require(YurbaHTML-DevTools)
else()
    yurba_require(YurbaHTML-Net)
endif()
yurba_require(YurbaHTML-Render)

add_library(yurba-embed STATIC
    src/embed.cpp
    src/embed_input.cpp
    src/embed_a11y.cpp
    src/embed_page.cpp
    src/embed_frames.cpp
    src/embed_render.cpp
    src/embed_bridge.cpp
    src/embed_print.cpp
    src/json.cpp
    src/a11y.cpp
)
# yurba/embed/curl.h includes YurbaHTML-Net's yurba/html/net/curl.h, so the network library is PUBLIC
target_include_directories(yurba-embed PUBLIC include)
target_compile_definitions(yurba-embed PRIVATE
    _WIN32_WINNT=0x0A00 WINVER=0x0A00 _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE _WINSOCK_DEPRECATED_NO_WARNINGS
    NOMINMAX _USE_MATH_DEFINES)
target_compile_options(yurba-embed PRIVATE /wd4996)
target_link_libraries(yurba-embed PUBLIC yurba-html-net PRIVATE yurba-html yurba-html-render yurba-html-js)
if(YURBA_EMBED_DEVTOOLS)
    target_link_libraries(yurba-embed PRIVATE yurba-html-devtools)
    target_compile_definitions(yurba-embed PRIVATE YURBA_EMBED_DEVTOOLS=1)
else()
    target_compile_definitions(yurba-embed PRIVATE YURBA_EMBED_DEVTOOLS=0)
endif()
yurba_standard(yurba-embed 23)

set(YURBA_EMBED_LIBS yurba-embed)

if(YURBA_PLATFORM STREQUAL x64)
    add_executable(yurba-embed-d3d11 WIN32 samples/d3d11/main.cpp samples/common.h)
    add_executable(yurba-embed-d3d12 WIN32 samples/d3d12/main.cpp samples/common.h)
    add_executable(yurba-embed-vulkan WIN32 samples/vulkan/main.cpp samples/common.h)
    foreach(t yurba-embed-d3d11 yurba-embed-d3d12 yurba-embed-vulkan)
        target_compile_definitions(${t} PRIVATE WIN32 _WINDOWS _CRT_SECURE_NO_WARNINGS NOMINMAX
            SAMPLE_UI_DIR=L"${CMAKE_CURRENT_SOURCE_DIR}/samples/ui")
        target_link_libraries(${t} PRIVATE ${YURBA_EMBED_LIBS})
        target_link_options(${t} PRIVATE /STACK:8388608)
        yurba_standard(${t} 23)
    endforeach()
    # vulkan-1.dll is loaded at run time, so only the headers are needed
    set(_yurba_vk_deps ${YURBA_WORKSPACE}/deps/angle/vulkan-headers/include)
    set(YURBA_VULKAN_HEADERS ${_yurba_vk_deps} CACHE PATH "The folder with vulkan/vulkan.h for the Vulkan sample")
    if(NOT EXISTS ${YURBA_VULKAN_HEADERS}/vulkan/vulkan.h AND NOT EXISTS ${_yurba_vk_deps}/vulkan/vulkan.h)
        yurba_fetch_deps(angle)
    endif()
    # a cache that points at ANGLE's work folder (anglebuild) is moved to the deps copy
    if((NOT EXISTS ${YURBA_VULKAN_HEADERS}/vulkan/vulkan.h OR YURBA_VULKAN_HEADERS MATCHES "/anglebuild/")
       AND EXISTS ${_yurba_vk_deps}/vulkan/vulkan.h)
        set(YURBA_VULKAN_HEADERS ${_yurba_vk_deps} CACHE PATH "The folder with vulkan/vulkan.h for the Vulkan sample" FORCE)
    endif()
    if(EXISTS ${YURBA_VULKAN_HEADERS}/vulkan/vulkan.h)
        target_include_directories(yurba-embed-vulkan PRIVATE ${YURBA_VULKAN_HEADERS})
    else()
        message(STATUS "yurba-embed-vulkan: no vulkan/vulkan.h in YURBA_VULKAN_HEADERS, so it is not built")
        set_target_properties(yurba-embed-vulkan PROPERTIES EXCLUDE_FROM_ALL TRUE)
    endif()

    add_executable(embed_c_test tests/embed_c_test.cpp tests/embed_c_header.c)
    target_include_directories(embed_c_test PRIVATE include)
    target_compile_definitions(embed_c_test PRIVATE YURBA_EMBED_DLL WIN32 _CONSOLE _CRT_SECURE_NO_WARNINGS NOMINMAX)
    target_link_libraries(embed_c_test PRIVATE yurba-embed-dll d3d11)
    yurba_standard(embed_c_test 23)
endif()

# The DLL is built for Win32 too: a launcher that keeps the engine beside itself needs one DLL per
# architecture of the programs it starts.
# Import library yurba-embed-dll.lib: yurba-embed.lib is the static library.
add_library(yurba-embed-dll SHARED src/c_api.cpp)
set_target_properties(yurba-embed-dll PROPERTIES OUTPUT_NAME yurba-embed ARCHIVE_OUTPUT_NAME yurba-embed-dll)
target_compile_definitions(yurba-embed-dll PRIVATE YURBA_EMBED_BUILD_DLL WIN32 _CRT_SECURE_NO_WARNINGS NOMINMAX)
target_link_libraries(yurba-embed-dll PRIVATE ${YURBA_EMBED_LIBS} d3d11 dxgi)
yurba_standard(yurba-embed-dll 23)
yurba_add_snapshot(yurba-embed-dll)

# The same C++ interface over that DLL (yurba/embed/client.h): a program links this instead of
# yurba-embed and keeps the engine in the DLL. Never both: json.cpp is in each of them.
add_library(yurba-embed-client STATIC src/client.cpp src/json.cpp)
target_include_directories(yurba-embed-client PUBLIC include)
# the header-only codecs and JSON of YurbaHTML, without linking the engine
target_include_directories(yurba-embed-client PRIVATE $<TARGET_PROPERTY:yurba-html,INTERFACE_INCLUDE_DIRECTORIES>)
target_compile_definitions(yurba-embed-client PRIVATE WIN32 _CRT_SECURE_NO_WARNINGS NOMINMAX)
yurba_standard(yurba-embed-client 23)
# debug information inside the .lib (/Z7): the SDK ships the library without the build's .pdb
set_target_properties(yurba-embed-client PROPERTIES MSVC_DEBUG_INFORMATION_FORMAT Embedded)

# it loads the DLL from its own folder, so both land in dist\<preset>
add_executable(embed_client_test tests/embed_client_test.cpp)
target_compile_definitions(embed_client_test PRIVATE WIN32 _CONSOLE _CRT_SECURE_NO_WARNINGS NOMINMAX)
target_link_libraries(embed_client_test PRIVATE yurba-embed-client ole32)
add_dependencies(embed_client_test yurba-embed-dll)
yurba_standard(embed_client_test 23)

# the D3D11 sample over the DLL: what the SDK (tools/pack-sdk.ps1) ships as its sample
if(YURBA_PLATFORM STREQUAL x64)
    add_executable(yurba-embed-d3d11-client WIN32 samples/d3d11/main.cpp samples/common.h)
    target_compile_definitions(yurba-embed-d3d11-client PRIVATE SAMPLE_CLIENT WIN32 _WINDOWS _CRT_SECURE_NO_WARNINGS
        NOMINMAX SAMPLE_UI_DIR=L"${CMAKE_CURRENT_SOURCE_DIR}/samples/ui")
    target_link_libraries(yurba-embed-d3d11-client PRIVATE yurba-embed-client)
    add_dependencies(yurba-embed-d3d11-client yurba-embed-dll)
    yurba_standard(yurba-embed-d3d11-client 23)
endif()

add_executable(embed_test
    tests/embed_test.cpp
)
target_compile_definitions(embed_test PRIVATE WIN32 _CONSOLE _CRT_SECURE_NO_WARNINGS NOMINMAX
    YURBA_EMBED_DEVTOOLS=$<BOOL:${YURBA_EMBED_DEVTOOLS}>)
target_link_libraries(embed_test PRIVATE ${YURBA_EMBED_LIBS})
target_link_options(embed_test PRIVATE /STACK:8388608)
yurba_standard(embed_test 23)

yurba_export(yurba-embed yurba-embed-client yurba-embed-dll)
