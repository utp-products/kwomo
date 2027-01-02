cmake_minimum_required(VERSION 3.16)
project(kwomo VERSION 0.18.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

find_package(SDL3 REQUIRED CONFIG)
find_package(Threads REQUIRED)

# The skins in skins/ go inside the program too.
set(SKINS ${CMAKE_CURRENT_BINARY_DIR}/Skins.cpp)
file(GLOB SKIN_FILES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/skins/*.txt)
add_custom_command(OUTPUT ${SKINS}
    COMMAND ${CMAKE_COMMAND} -DOUT=${SKINS} -DDIR=${CMAKE_CURRENT_SOURCE_DIR}/skins -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/skins.cmake
    DEPENDS cmake/skins.cmake ${SKIN_FILES})

# Everything but the window. The tests use only this.
add_library(kwomo_core STATIC src/Decoder.cpp src/Tags.cpp src/Playlist.cpp src/Engine.cpp src/Modules.cpp src/Find.cpp src/Skin.cpp src/Json.cpp src/Programs.cpp src/Instance.cpp src/Defaults.cpp ${SKINS})
target_include_directories(kwomo_core PUBLIC src)
target_compile_definitions(kwomo_core PRIVATE KWOMO_MODULE_DIR="${CMAKE_INSTALL_PREFIX}/lib/kwomo/modules"
                                              KWOMO_LIBEXEC_DIR="${CMAKE_INSTALL_PREFIX}/libexec/kwomo")
target_include_directories(kwomo_core SYSTEM PRIVATE third_party)
target_link_libraries(kwomo_core PUBLIC SDL3::SDL3 Threads::Threads)

# The fonts and window icons go inside the program, so it is one file that works anywhere.
set(EMBEDDED ${CMAKE_CURRENT_BINARY_DIR}/Embedded.cpp)
file(GLOB ICONS assets/icons/*.png)
add_custom_command(OUTPUT ${EMBEDDED}
    COMMAND ${CMAKE_COMMAND} -DOUT=${EMBEDDED} -DDIR=${CMAKE_CURRENT_SOURCE_DIR}/assets
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
    DEPENDS cmake/embed.cmake assets/AtkinsonHyperlegibleNext-Medium.ttf assets/AtkinsonHyperlegibleMono-Medium.ttf assets/sounds/welcome.mp3 assets/sounds/skip.mp3 ${ICONS})

add_executable(kwomo WIN32 src/main.cpp src/App.cpp src/Canvas.cpp ${EMBEDDED})
set_source_files_properties(src/main.cpp src/App.cpp PROPERTIES COMPILE_DEFINITIONS KWOMO_VERSION="${PROJECT_VERSION}")   # not the whole target: the Windows resource compiler trips on the quotes
target_include_directories(kwomo SYSTEM PRIVATE third_party)
target_link_libraries(kwomo PRIVATE kwomo_core)
if(WIN32)                                        # the icon and version Explorer shows
    enable_language(RC)
    configure_file(packaging/kwomo.rc.in ${CMAKE_CURRENT_BINARY_DIR}/kwomo.rc @ONLY)
    target_sources(kwomo PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/kwomo.rc)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(kwomo_core PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(kwomo PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Modules. Each is built only if what it needs is here, and kWomo runs without any of them.
option(KWOMO_FFMPEG "Build the FFmpeg module: M4A, Ogg, Opus, WMA and more" ON)
if(KWOMO_FFMPEG)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(FFMPEG IMPORTED_TARGET libavformat libavcodec libavutil)
    endif()
    if(FFMPEG_FOUND)
        add_library(kwomo-ffmpeg MODULE modules/ffmpeg/ffmpeg.cpp)
        set_target_properties(kwomo-ffmpeg PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/modules
            CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
        target_link_libraries(kwomo-ffmpeg PRIVATE PkgConfig::FFMPEG)
        install(TARGETS kwomo-ffmpeg DESTINATION lib/kwomo/modules)
    elseif(KWOMO_REQUIRE_FFMPEG)
        message(FATAL_ERROR "The FFmpeg module needs libavformat-dev, libavcodec-dev, libavutil-dev and pkg-config.")
    else()
        message(STATUS "No FFmpeg module: M4A, Ogg, Opus and WMA won't play. It needs libavformat-dev, libavcodec-dev and libavutil-dev.")
    endif()
endif()
# Windows has decoders of its own for M4A and WMA.
if(WIN32)
    add_library(kwomo-windows MODULE modules/windows/windows.cpp)
    set_target_properties(kwomo-windows PROPERTIES PREFIX "" OUTPUT_NAME windows CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/modules)
    target_compile_definitions(kwomo-windows PRIVATE _WIN32_WINNT=0x0A00 UNICODE _UNICODE)
    target_link_libraries(kwomo-windows PRIVATE mfplat mfreadwrite mfuuid ole32 propsys shell32 uuid)
    add_executable(mfcheck tests/mfcheck.cpp)
    if(MINGW)
        target_link_options(kwomo-windows PRIVATE -static)       # no DLLs of the compiler's beside it
        target_link_options(mfcheck PRIVATE -municode)
    endif()
    install(TARGETS kwomo-windows LIBRARY DESTINATION lib/kwomo/modules)
endif()

# What runs the modules written in Lua. Lua is built without the parts that open files or start programs.
file(GLOB LUA third_party/lua/*.c)
set_source_files_properties(${LUA} PROPERTIES LANGUAGE CXX)      # so an error in a script unwinds our C++ properly
add_library(lua STATIC ${LUA})
find_package(CURL QUIET)
if(NOT WIN32 AND NOT CURL_FOUND)
    if(KWOMO_REQUIRE_CURL)
        message(FATAL_ERROR "Fetch lyrics needs libcurl's development files.")
    endif()
    message(STATUS "No libcurl: modules in Lua won't be able to go online.")
endif()
foreach(t kwomo-script kwomo-script-test)        # the second asks a stand-in on this computer, never the internet
    add_executable(${t} src/script/main.cpp src/script/Net.cpp src/script/Fence.cpp src/Json.cpp)
    target_link_libraries(${t} PRIVATE lua Threads::Threads)
    if(WIN32)
        target_link_libraries(${t} PRIVATE winhttp)
        set_target_properties(${t} PROPERTIES WIN32_EXECUTABLE ON)      # or a black window would open beside kWomo
    elseif(CURL_FOUND)
        target_link_libraries(${t} PRIVATE CURL::libcurl)
        target_compile_definitions(${t} PRIVATE KWOMO_CURL)
    endif()
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${t} PRIVATE -Wall -Wextra)
    endif()
endforeach()
target_compile_definitions(kwomo-script-test PRIVATE KWOMO_SCRIPT_TEST)
if(WIN32)
    install(TARGETS kwomo-script DESTINATION bin)
else()
    install(TARGETS kwomo-script DESTINATION libexec/kwomo)     # kWomo runs it; you don't
endif()
# The ones that are programs of their own. They're only copied.
set(PROGRAMS lyrics fetch-lyrics)
foreach(p ${PROGRAMS})
    install(DIRECTORY modules/${p} DESTINATION lib/kwomo/modules)
    list(APPEND COPY_PROGRAMS COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/modules/${p} ${CMAKE_BINARY_DIR}/modules/${p})
endforeach()
add_custom_target(programs ALL ${COPY_PROGRAMS})
install(FILES include/kwomo_module.h DESTINATION include)

enable_testing()
add_executable(kwomo_tests tests/tests.cpp)
target_link_libraries(kwomo_tests PRIVATE kwomo_core)
add_library(beep MODULE tests/module.c)
set_target_properties(beep PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/test-modules C_VISIBILITY_PRESET hidden)
add_dependencies(kwomo_tests beep)
target_compile_definitions(kwomo_tests PRIVATE TEST_MODULES="${CMAKE_BINARY_DIR}/test-modules")
add_test(NAME kwomo COMMAND kwomo_tests)
find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND AND NOT Python3_VERSION VERSION_LESS 3.8 AND NOT CMAKE_CROSSCOMPILING)
    add_test(NAME script COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/script.py $<TARGET_FILE:kwomo-script> $<TARGET_FILE:kwomo-script-test>)
    add_test(NAME lyrics COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/lyrics.py $<TARGET_FILE:kwomo-script>)
    if(CURL_FOUND OR WIN32)
        add_test(NAME fetch-lyrics COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/fetch.py $<TARGET_FILE:kwomo-script-test>)
    endif()
endif()

install(TARGETS kwomo DESTINATION bin)
if(UNIX AND NOT APPLE AND NOT HAIKU)
    # The file is named after the app id, which is how a Wayland desktop finds the icon.
    configure_file(data/kwomo.desktop.in org.uncletallest.kwomo.desktop @ONLY)
    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/org.uncletallest.kwomo.desktop DESTINATION share/applications)
    foreach(size 16 22 24 32 48 64 128 256 512)
        install(FILES assets/icons/kwomo-${size}.png DESTINATION share/icons/hicolor/${size}x${size}/apps RENAME kwomo.png)
    endforeach()
    # No scalable one: some menus would shrink the big drawing, and it turns to mud when small.

    # Run once by someone who had kWomo before 0.18.0, to move their files where the XDG rules put them.
    install(PROGRAMS data/kwomo-move-files.sh DESTINATION bin RENAME kwomo-move-files)

    # The manual page. Debian wants them compressed; FreeBSD's ports compress their own.
    configure_file(data/kwomo.1.in kwomo.1 @ONLY)
    find_program(GZIP_PROGRAM gzip)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND GZIP_PROGRAM)
        add_custom_command(OUTPUT kwomo.1.gz COMMAND ${GZIP_PROGRAM} -9nc kwomo.1 > kwomo.1.gz DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/kwomo.1 VERBATIM)
        add_custom_target(manual ALL DEPENDS kwomo.1.gz)
        install(FILES ${CMAKE_CURRENT_BINARY_DIR}/kwomo.1.gz DESTINATION share/man/man1)
    else()
        install(FILES ${CMAKE_CURRENT_BINARY_DIR}/kwomo.1 DESTINATION share/man/man1)
    endif()
endif()

# A Debian package. packaging/deb.sh builds one the way it should be built.
if(UNIX AND NOT APPLE AND NOT HAIKU)
    install(FILES LICENSE DESTINATION share/doc/kwomo RENAME copyright)
    install(FILES assets/OFL.txt DESTINATION share/doc/kwomo)
    install(FILES third_party/lua/LICENSE DESTINATION share/doc/kwomo RENAME Lua-LICENSE)
endif()
set(CPACK_PACKAGE_NAME kwomo)
set(CPACK_PACKAGE_VENDOR "Uncle Tallest Productions")
set(CPACK_PACKAGE_CONTACT "Jerry Jackson <tallest@uncletallest-productions.org>")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "small, quick audio player")
set(CPACK_DEBIAN_PACKAGE_DESCRIPTION
"Plays files and playlists with no gap between tracks, and shows less the
smaller you make it. Plays MP3, FLAC and WAV, and through FFmpeg also M4A,
Ogg, Opus, WMA and more. Other sound modules can be added.")
set(CPACK_STRIP_FILES ON)
set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SECTION sound)
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)           # works out which SDL3 and FFmpeg it was built against
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS zenity)       # shows the Add and Save windows where the desktop doesn't
if(NOT CPACK_DEBIAN_PACKAGE_RELEASE)
    set(CPACK_DEBIAN_PACKAGE_RELEASE 1)
endif()
set(CPACK_FREEBSD_PACKAGE_LICENSE MIT)           # pkg won't make a package without one
set(CPACK_FREEBSD_PACKAGE_ORIGIN audio/kwomo)    # or it files itself under misc/bogus
include(CPack)
