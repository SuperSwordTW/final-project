cmake_minimum_required(VERSION 3.14)
project(final_project LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# raylib: windowing, input and 2D drawing
include(FetchContent)
set(FETCHCONTENT_UPDATES_DISCONNECTED ON)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_GAMES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(raylib
  GIT_REPOSITORY https://github.com/raysan5/raylib
  GIT_TAG 5.5
  GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(raylib)

add_executable(main src/main.cpp src/game.cpp src/render.cpp)
target_link_libraries(main PRIVATE raylib)

# Core pictures: copied next to the executable, and the source folder is a fallback
target_compile_definitions(main PRIVATE CORE_IMAGE_DIR="${CMAKE_SOURCE_DIR}/src/image")
add_custom_command(TARGET main POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/src/image $<TARGET_FILE_DIR:main>/image)

if(MSVC)
  # Let the source files be read as UTF-8 and keep the console out of the way
  target_compile_options(main PRIVATE /utf-8)
  set_target_properties(main PROPERTIES WIN32_EXECUTABLE TRUE LINK_FLAGS "/ENTRY:mainCRTStartup")
endif()
if(APPLE)
  target_link_libraries(main PRIVATE "-framework IOKit" "-framework Cocoa" "-framework OpenGL")
endif()
