# YurbaEmbed SDK: the engine in yurba-embed.dll, used from C++ through yurba-embed-client or from C through the C API.
#   find_package(YurbaEmbed CONFIG REQUIRED PATHS <the SDK folder>)
#   target_link_libraries(game PRIVATE yurba-embed-client)   # C++: yurba/embed/client.h
#   target_link_libraries(tool PRIVATE yurba-embed-c)        # C: yurba/embed/c.h
#   yurba_embed_copy_runtime(game)                            # yurba-embed.dll and ANGLE next to the exe
include_guard(GLOBAL)

get_filename_component(_ye_root ${CMAKE_CURRENT_LIST_DIR}/.. ABSOLUTE)
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(_ye_cpu x64)
else()
    set(_ye_cpu x86)
endif()
if(NOT EXISTS ${_ye_root}/bin/${_ye_cpu}/yurba-embed.dll)
    message(FATAL_ERROR "YurbaEmbed SDK: no ${_ye_cpu} build in ${_ye_root}")
endif()
if(NOT MSVC)
    message(FATAL_ERROR "YurbaEmbed SDK: yurba-embed-client.lib is built with MSVC")
endif()

# a static C++ library built with /MD: the program uses the DLL CRT too
add_library(yurba-embed-client STATIC IMPORTED)
set_target_properties(yurba-embed-client PROPERTIES
    IMPORTED_LOCATION ${_ye_root}/lib/${_ye_cpu}/yurba-embed-client.lib
    INTERFACE_INCLUDE_DIRECTORIES ${_ye_root}/include
    INTERFACE_COMPILE_FEATURES cxx_std_23)

add_library(yurba-embed-c SHARED IMPORTED)
set_target_properties(yurba-embed-c PROPERTIES
    IMPORTED_LOCATION ${_ye_root}/bin/${_ye_cpu}/yurba-embed.dll
    IMPORTED_IMPLIB ${_ye_root}/lib/${_ye_cpu}/yurba-embed-dll.lib
    INTERFACE_INCLUDE_DIRECTORIES ${_ye_root}/include
    INTERFACE_COMPILE_DEFINITIONS YURBA_EMBED_DLL)

set(YurbaEmbed_RUNTIME_DIR ${_ye_root}/bin/${_ye_cpu} CACHE INTERNAL "yurba-embed.dll and the DLLs that go with it")

# yurba-embed.dll and its snapshot, the DLL CRT, and libEGL.dll and libGLESv2.dll for WebGL (x64), next to the target's exe
function(yurba_embed_copy_runtime target)
    file(GLOB _dlls ${YurbaEmbed_RUNTIME_DIR}/*.dll ${YurbaEmbed_RUNTIME_DIR}/*.snapshot.bin)
    foreach(_dll ${_dlls})
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_dll} $<TARGET_FILE_DIR:${target}>)
    endforeach()
endfunction()
