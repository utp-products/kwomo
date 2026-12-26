cmake_minimum_required(VERSION 3.16)
project(kwomo VERSION 0.2.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

find_package(SDL3 REQUIRED CONFIG)
find_package(Threads REQUIRED)

# Everything but the window. The tests use only this.
add_library(kwomo_core STATIC src/Decoder.cpp src/Tags.cpp src/Playlist.cpp src/Engine.cpp)
target_include_directories(kwomo_core PUBLIC src)
target_include_directories(kwomo_core SYSTEM PRIVATE third_party)
target_link_libraries(kwomo_core PUBLIC SDL3::SDL3 Threads::Threads)

# The fonts and window icons go inside the program, so it is one file that works anywhere.
set(EMBEDDED ${CMAKE_CURRENT_BINARY_DIR}/Embedded.cpp)
file(GLOB ICONS assets/icons/*.png)
add_custom_command(OUTPUT ${EMBEDDED}
    COMMAND ${CMAKE_COMMAND} -DOUT=${EMBEDDED} -DDIR=${CMAKE_CURRENT_SOURCE_DIR}/assets
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
    DEPENDS cmake/embed.cmake assets/AtkinsonHyperlegibleNext-Medium.ttf assets/AtkinsonHyperlegibleMono-Medium.ttf ${ICONS})

add_executable(kwomo WIN32 src/main.cpp src/App.cpp src/Canvas.cpp ${EMBEDDED})
target_include_directories(kwomo SYSTEM PRIVATE third_party)
target_link_libraries(kwomo PRIVATE kwomo_core)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(kwomo_core PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(kwomo PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()
add_executable(kwomo_tests tests/tests.cpp)
target_link_libraries(kwomo_tests PRIVATE kwomo_core)
add_test(NAME kwomo COMMAND kwomo_tests)

install(TARGETS kwomo DESTINATION bin)
if(UNIX AND NOT APPLE AND NOT HAIKU)
    # The file is named after the app id, which is how a Wayland desktop finds the icon.
    configure_file(data/kwomo.desktop.in org.uncletallest.kwomo.desktop @ONLY)
    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/org.uncletallest.kwomo.desktop DESTINATION share/applications)
    foreach(size 16 22 24 32 48 64 128 256 512)
        install(FILES assets/icons/kwomo-${size}.png DESTINATION share/icons/hicolor/${size}x${size}/apps RENAME kwomo.png)
    endforeach()
    # No scalable one: some menus would shrink the big drawing, and it turns to mud when small.
endif()
