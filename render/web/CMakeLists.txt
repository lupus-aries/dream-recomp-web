# The web backend (WebGL2 on a worker, the page as the window): stands in for dream_render_vk under
# Emscripten, under the same target name, so dream_add_game() links it and the launcher builds
# with DREAM_WITH_RENDERER unchanged. See include/dream/render/vk/renderer.h.
add_library(dream_render_vk STATIC src/gl.cpp src/window.cpp)
# Before render/include, whose Vulkan headers have the same names.
target_include_directories(dream_render_vk BEFORE PUBLIC include)
target_link_libraries(dream_render_vk PUBLIC dream::render)
target_link_options(dream_render_vk PUBLIC
  -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2
  -sOFFSCREENCANVAS_SUPPORT=1 "-sOFFSCREENCANVASES_TO_PTHREAD=#canvas"
  "--pre-js=${CMAKE_CURRENT_SOURCE_DIR}/shell/fetch-length.js")
dream_target_defaults(dream_render_vk)
add_library(dream::render_vk ALIAS dream_render_vk)
message(STATUS "dream::render: WebGL2 backend (web build)")
