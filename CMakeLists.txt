cmake_minimum_required(VERSION 3.16)
project(kwomo VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

find_package(SDL3 REQUIRED CONFIG)
find_package(Threads REQUIRED)

# Everything but the window. The tests use only this.
add_library(kwomo_core STATIC src/Decoder.cpp src/Playlist.cpp src/Engine.cpp)
target_include_directories(kwomo_core PUBLIC src)
target_include_directories(kwomo_core SYSTEM PRIVATE third_party)
target_link_libraries(kwomo_core PUBLIC SDL3::SDL3 Threads::Threads)

# The fonts go inside the program, so it is one file that works anywhere.
set(FONTS_CPP ${CMAKE_CURRENT_BINARY_DIR}/Fonts.cpp)
add_custom_command(OUTPUT ${FONTS_CPP}
    COMMAND ${CMAKE_COMMAND} -DOUT=${FONTS_CPP} -DDIR=${CMAKE_CURRENT_SOURCE_DIR}/assets
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed-fonts.cmake
    DEPENDS cmake/embed-fonts.cmake assets/AtkinsonHyperlegibleNext-Medium.ttf assets/AtkinsonHyperlegibleMono-Medium.ttf)

add_executable(kwomo WIN32 src/main.cpp src/App.cpp src/Canvas.cpp ${FONTS_CPP})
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
