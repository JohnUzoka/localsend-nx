cmake_minimum_required(VERSION 3.13)

project(localsend VERSION 0.1.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

file(GLOB_RECURSE APP_SRC ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
add_executable(localsend ${APP_SRC})
target_compile_definitions(localsend PRIVATE LOCALSEND_SWITCH_VERSION="${PROJECT_VERSION}")
target_include_directories(localsend PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nlohmann)
target_compile_options(localsend PRIVATE -Wall -Wextra)

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)

if (NINTENDO_SWITCH)
    # Static: SDL2_ttf's own dependencies (freetype, harfbuzz, ...) come from pkg-config's private libraries.
    pkg_check_modules(SDL REQUIRED sdl2 SDL2_ttf)
    target_include_directories(localsend PRIVATE ${SDL_STATIC_INCLUDE_DIRS})
    target_link_libraries(localsend PRIVATE ${SDL_STATIC_LDFLAGS} mbedtls mbedx509 mbedcrypto Threads::Threads)

    nx_generate_nacp(localsend.nacp NAME "LocalSend" AUTHOR "JohnUzoka" VERSION "${PROJECT_VERSION}")
    # Switch 2 (libounce's toolchain sets NINTENDO_SWITCH2): its own .nro, released next to the Switch one. The link map
    # lets scripts/build.sh check that nothing from libnx or Switch 1 Mesa got in.
    set(NRO localsend.nro)
    if (NINTENDO_SWITCH2)
        set(NRO localsend-switch2.nro)
        target_link_options(localsend PRIVATE -Wl,-Map=${CMAKE_BINARY_DIR}/localsend.map)
    endif ()
    nx_create_nro(localsend
        OUTPUT ${NRO}
        NACP localsend.nacp
        ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/icon/icon.jpg
        ROMFS ${CMAKE_CURRENT_SOURCE_DIR}/resources)
else ()
    pkg_check_modules(SDL REQUIRED IMPORTED_TARGET sdl2 SDL2_ttf)
    target_link_libraries(localsend PRIVATE PkgConfig::SDL mbedtls mbedx509 mbedcrypto Threads::Threads)
    # Desktop builds read the resources next to the program.
    add_custom_command(TARGET localsend POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/resources $<TARGET_FILE_DIR:localsend>/resources)
endif ()
