cmake_minimum_required(VERSION 3.16)
project(LumanovOS VERSION 2.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# Compiler flags
set(CMAKE_CXX_FLAGS_DEBUG "-g -O0 -Wall -Wextra")
set(CMAKE_CXX_FLAGS_RELEASE "-O2 -Wall")

# Find packages
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)
pkg_check_modules(SDL2_IMAGE REQUIRED SDL2_image)
pkg_check_modules(CAIRO REQUIRED cairo)
pkg_check_modules(PANGO REQUIRED pangocairo)
pkg_check_modules(RSVG REQUIRED librsvg-2.0)

# Include directories
include_directories(
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/libs
    ${SDL2_INCLUDE_DIRS}
    ${SDL2_IMAGE_INCLUDE_DIRS}
    ${CAIRO_INCLUDE_DIRS}
    ${PANGO_INCLUDE_DIRS}
    ${RSVG_INCLUDE_DIRS}
)

# Link directories
link_directories(
    ${SDL2_LIBRARY_DIRS}
    ${SDL2_IMAGE_LIBRARY_DIRS}
    ${CAIRO_LIBRARY_DIRS}
    ${PANGO_LIBRARY_DIRS}
    ${RSVG_LIBRARY_DIRS}
)

# Collect all library flags
set(ALL_LIBS
    ${SDL2_LIBRARIES}
    ${SDL2_IMAGE_LIBRARIES}
    ${CAIRO_LIBRARIES}
    ${PANGO_LIBRARIES}
    ${RSVG_LIBRARIES}
)

# =============================================================================
# LUI Library (LumanovOS UI)
# =============================================================================
add_library(lui STATIC
    libs/core/window.cpp
    libs/core/event.cpp
    libs/core/renderer.cpp
    libs/graphics/cairo_utils.cpp
    libs/graphics/colors.cpp
    libs/text/font_manager.cpp
    libs/text/text_layout.cpp
    libs/ui/widget.cpp
    libs/ui/button.cpp
    libs/ui/label.cpp
    libs/ui/panel.cpp
    libs/ui/textbox.cpp
    libs/ui/slider.cpp
    libs/ui/listview.cpp
    libs/ui/dock.cpp
    libs/animation/tween.cpp
    libs/animation/animator.cpp
    libs/theme/theme.cpp
)

target_link_libraries(lui ${ALL_LIBS})

# =============================================================================
# Shell (Main Desktop)
# =============================================================================
add_executable(lumanovos-shell core/shell.cpp)
target_link_libraries(lumanovos-shell lui ${ALL_LIBS})

# =============================================================================
# Applications
# =============================================================================
# Files Manager
add_executable(files apps/files/main.cpp)
target_link_libraries(files lui ${ALL_LIBS})

# Settings
add_executable(settings apps/settings/main.cpp)
target_link_libraries(settings lui ${ALL_LIBS})

# Terminal
add_executable(terminal apps/terminal/main.cpp)
target_link_libraries(terminal lui ${ALL_LIBS})

# Notepad
add_executable(notepad apps/notepad/main.cpp)
target_link_libraries(notepad lui ${ALL_LIBS})

# Browser Launcher
add_executable(browser apps/browser/main.cpp)
target_link_libraries(browser lui ${ALL_LIBS})

# System Monitor
add_executable(monitor apps/monitor/main.cpp)
target_link_libraries(monitor lui ${ALL_LIBS})

# =============================================================================
# Output directories
# =============================================================================
set_target_properties(lumanovos-shell PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set_target_properties(files PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin/apps)
set_target_properties(settings PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin/apps)
set_target_properties(terminal PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin/apps)
set_target_properties(notepad PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin/apps)
set_target_properties(browser PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin/apps)
set_target_properties(monitor PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin/apps)

# =============================================================================
# Install
# =============================================================================
install(TARGETS lumanovos-shell files settings terminal notepad browser monitor
    RUNTIME DESTINATION bin
)
install(DIRECTORY assets/ DESTINATION share/lumanovos)
