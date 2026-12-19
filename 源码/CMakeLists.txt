cmake_minimum_required(VERSION 3.24)
project(RealtimeEarthVk LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Vulkan REQUIRED)
find_package(glfw3 CONFIG QUIET)

if (NOT glfw3_FOUND)
    include(FetchContent)
    FetchContent_Declare(
        glfw
        GIT_REPOSITORY https://github.com/glfw/glfw.git
        GIT_TAG 3.4
        GIT_SHALLOW TRUE
    )
    set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(glfw)
endif()

find_program(GLSLC glslc
    HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VK_SDK_PATH}/Bin"
)
if (NOT GLSLC)
    message(FATAL_ERROR "glslc was not found. Install the Vulkan SDK and add its Bin directory to PATH.")
endif()

set(SHADER_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/shaders)
set(SHADER_BINARY_DIR ${CMAKE_CURRENT_BINARY_DIR}/shaders)
file(MAKE_DIRECTORY ${SHADER_BINARY_DIR})

set(SHADERS
    fullscreen.vert
    sky.frag
    atmosphere.vert
    atmosphere.frag
    earth.vert
    earth.frag
    cloud.vert
    cloud.frag
    cloud_composite.frag
    transmittance.comp
    scattering.comp
    multiple_scattering.comp
)

set(SPIRV_FILES)
foreach(SHADER ${SHADERS})
    set(INPUT ${SHADER_SOURCE_DIR}/${SHADER})
    set(OUTPUT ${SHADER_BINARY_DIR}/${SHADER}.spv)
    add_custom_command(
        OUTPUT ${OUTPUT}
        COMMAND ${GLSLC} -I${SHADER_SOURCE_DIR} -O ${INPUT} -o ${OUTPUT}
        DEPENDS ${INPUT} ${SHADER_SOURCE_DIR}/common.glsl
        COMMENT "Compiling ${SHADER}"
        VERBATIM
    )
    list(APPEND SPIRV_FILES ${OUTPUT})
endforeach()
add_custom_target(shaders ALL DEPENDS ${SPIRV_FILES})

add_executable(realtime_earth
    src/main.cpp
    src/earth_renderer.cpp
    src/earth_renderer.hpp
    src/hdr_loader.hpp
    src/image_loader.hpp
)
add_dependencies(realtime_earth shaders)
target_include_directories(realtime_earth PRIVATE src)
target_link_libraries(realtime_earth PRIVATE Vulkan::Vulkan glfw)
if (WIN32)
    target_link_libraries(realtime_earth PRIVATE windowscodecs ole32)
endif()

if (WIN32)
    target_compile_definitions(realtime_earth PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

add_custom_command(TARGET realtime_earth POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${SHADER_BINARY_DIR} $<TARGET_FILE_DIR:realtime_earth>/shaders
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/assets $<TARGET_FILE_DIR:realtime_earth>/assets
)





