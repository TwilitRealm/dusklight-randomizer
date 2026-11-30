cmake_minimum_required(VERSION 3.25)
project(randomizer CXX)
set(CMAKE_CXX_STANDARD 23)

if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    # Fetch dusklight if we are invoking this as the root CMakeLists.txt
    if (NOT DUSKLIGHT_VERSION)
        set(DUSKLIGHT_VERSION "v2.0.0")
    endif ()
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/FetchDusklight.cmake")
    option(DUSK_MOD_USE_FULL_TREE "Use full build instead of the minimal mod SDK" OFF)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    if (DUSK_MOD_USE_FULL_TREE)
        add_subdirectory("${DUSKLIGHT_DIR}" dusk EXCLUDE_FROM_ALL)
    else ()
        add_subdirectory("${DUSKLIGHT_DIR}/sdk" dusk-sdk EXCLUDE_FROM_ALL)
    endif ()
endif ()

# Generator dependencies, linked statically into the mod library (no CRT crossing).
include(FetchContent)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(YAML_CPP_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_BUILD_CONTRIB OFF CACHE BOOL "" FORCE)
set(YAML_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(B_PRODUCTION_MODE ON)

if (NOT TARGET nlohmann_json::nlohmann_json)
    find_package(nlohmann_json 3 CONFIG QUIET GLOBAL)
    if (NOT nlohmann_json_FOUND)
        include(FetchContent)
        FetchContent_Declare(nlohmann_json
                URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
                URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
                DOWNLOAD_EXTRACT_TIMESTAMP FALSE
        )
        FetchContent_MakeAvailable(nlohmann_json)
    endif ()
endif ()

message(STATUS "randomizer: Fetching yaml-cpp")
FetchContent_Declare(
        yaml-cpp
        GIT_REPOSITORY https://github.com/jbeder/yaml-cpp.git
        GIT_TAG yaml-cpp-0.9.0
)
message(STATUS "randomizer: Fetching base64pp")
set(_randomizer_exclude_from_all)
if (CMAKE_VERSION VERSION_GREATER_EQUAL 3.28)
    set(_randomizer_exclude_from_all EXCLUDE_FROM_ALL)
endif ()
FetchContent_Declare(
        base64pp
        GIT_REPOSITORY https://github.com/matheusgomes28/base64pp.git
        GIT_TAG v0.2.0-rc0
        ${_randomizer_exclude_from_all}
)

message(STATUS "randomizer: Fetching battery-embed")
FetchContent_Declare(
        battery-embed
        GIT_REPOSITORY https://github.com/TwilitRealm/embed.git
        GIT_TAG        twilit-v2
)

FetchContent_MakeAvailable(yaml-cpp base64pp battery-embed)

set(RANDOMIZER_GENERATOR_SOURCES
        generator/logic/area.cpp
        generator/logic/dungeon.cpp
        generator/logic/entrance.cpp
        generator/logic/entrance_shuffle.cpp
        generator/logic/fill.cpp
        generator/logic/flatten/bits.cpp
        generator/logic/flatten/flatten.cpp
        generator/logic/flatten/simplify_algebraic.cpp
        generator/logic/hints.cpp
        generator/logic/item.cpp
        generator/logic/item_pool.cpp
        generator/logic/location.cpp
        generator/logic/plandomizer.cpp
        generator/logic/requirement.cpp
        generator/logic/search.cpp
        generator/logic/spoiler_log.cpp
        generator/logic/world.cpp
        generator/randomizer.cpp
        generator/seedgen/config.cpp
        generator/seedgen/seed.cpp
        generator/seedgen/settings.cpp
        generator/utility/color.cpp
        generator/utility/common.cpp
        generator/utility/endian.cpp
        generator/utility/file.cpp
        generator/utility/log.cpp
        generator/utility/path.cpp
        generator/utility/platform.cpp
        generator/utility/random.cpp
        generator/utility/string.cpp
        generator/utility/text.cpp
        generator/utility/time.cpp
)

set(RANDOMIZER_SOURCES
        src/archipelago.cpp
        src/draw.cpp
        src/flags.cpp
        src/messages.cpp
        src/randomizer_context.cpp
        src/stages.cpp
        src/tools.cpp
        src/verify_item_functions.cpp
        src/paths.cpp
        src/session.cpp
        src/hooks.cpp
        src/item.cpp
        src/ui/config_store.cpp
        src/ui/rando_seed_generation.cpp
        src/ui/rando_config.cpp
        src/ui/ui.cpp
        src/ui/tracker.cpp
        src/ui/ui_popup_thread.cpp
        src/archi/ap_settings_convert.cpp
)

# Embed the generator's YAML data into the mod library. Paths are relative to this
# directory and must match the RANDO_DATA_PATH-based b::embed<> identifiers in code.
file(GLOB_RECURSE RANDOMIZER_DATA RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/generator/data/*")

# Create an OBJECT library to hold all battery-embed generated files so we can add it
# to both the mod and the standalone generator
add_library(randomizer_embeds OBJECT)

foreach (RANDOMIZER_FILE IN LISTS RANDOMIZER_DATA)
    if (RANDOMIZER_FILE MATCHES "^generator/data/tests")
        continue()
    endif ()
    b_embed(randomizer_embeds "${RANDOMIZER_FILE}")
endforeach ()

# Versioning
set(RANDOMIZER_VERSION "1.0.6")
find_package(Git QUIET)
if(GIT_FOUND)
    execute_process(
            COMMAND ${GIT_EXECUTABLE} rev-parse --short HEAD
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            OUTPUT_VARIABLE GIT_COMMIT_HASH
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
    )

    execute_process(
            COMMAND ${GIT_EXECUTABLE} rev-parse --abbrev-ref HEAD
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            OUTPUT_VARIABLE GIT_BRANCH
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
    )

    execute_process(
            COMMAND ${GIT_EXECUTABLE} status --porcelain
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            OUTPUT_VARIABLE GIT_STATUS_OUTPUT
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
    )

    set(FULL_RANDOMIZER_VERSION "v${RANDOMIZER_VERSION}-${GIT_BRANCH}-${GIT_COMMIT_HASH}")

    if(NOT GIT_STATUS_OUTPUT STREQUAL "")
        set(FULL_RANDOMIZER_VERSION "${FULL_RANDOMIZER_VERSION}-dirty")
    endif()
else()
    set(FULL_RANDOMIZER_VERSION "v${RANDOMIZER_VERSION}-unknown")
endif()

configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/mod.json.in"
        "${CMAKE_CURRENT_SOURCE_DIR}/mod.json"
        @ONLY
        NEWLINE_STYLE LF
)

add_mod(randomizer
    FEATURES game fmt
    SOURCES  src/mod.cpp ${RANDOMIZER_GENERATOR_SOURCES} ${RANDOMIZER_SOURCES}
    MOD_JSON mod.json
    RES_DIR  res
    BUNDLE
)

target_link_libraries(randomizer PRIVATE yaml-cpp::yaml-cpp nlohmann_json::nlohmann_json base64pp randomizer_embeds)

string(LENGTH "${CMAKE_CURRENT_SOURCE_DIR}/" RANDOMIZER_SOURCE_PATH_SIZE)
target_compile_definitions(randomizer PRIVATE
        FULL_RANDOMIZER_VERSION="${FULL_RANDOMIZER_VERSION}"
        RANDO_DATA_PATH="generator/data/"
        SOURCE_PATH_SIZE=${RANDOMIZER_SOURCE_PATH_SIZE}
)

# standalone randomizer generator for testing
add_executable(randomizer_generator ${CMAKE_CURRENT_SOURCE_DIR}/generator/generator_only.cpp ${RANDOMIZER_GENERATOR_SOURCES})
target_link_libraries(randomizer_generator PRIVATE
        dusklight_mod_api yaml-cpp::yaml-cpp base64pp fmt::fmt randomizer_embeds)
target_compile_definitions(randomizer_generator PRIVATE
        FULL_RANDOMIZER_VERSION="${FULL_RANDOMIZER_VERSION}"
        RANDO_DATA_PATH="generator/data/"
        SOURCE_PATH_SIZE=${RANDOMIZER_SOURCE_PATH_SIZE}
        RANDO_SAVE_PATH="${CMAKE_BINARY_DIR}/randomizer/"
        RANDOMIZER_ONLY
        RANDO_DEBUG)

# standalone tests
add_executable(randomizer_generator_tests ${CMAKE_CURRENT_SOURCE_DIR}/generator/test/test.cpp ${RANDOMIZER_GENERATOR_SOURCES})
target_link_libraries(randomizer_generator_tests PRIVATE
        dusklight_mod_api yaml-cpp::yaml-cpp base64pp fmt::fmt randomizer_embeds)
set(RANDO_LOGIC_TESTS_PATH "${CMAKE_SOURCE_DIR}/mods/randomizer/generator/data/tests/logic")
if (NOT EXISTS "${RANDO_LOGIC_TESTS_PATH}")
    set(RANDO_LOGIC_TESTS_PATH "${CMAKE_SOURCE_DIR}/generator/data/tests/logic")
endif()

target_compile_definitions(randomizer_generator_tests PRIVATE
        FULL_RANDOMIZER_VERSION="${FULL_RANDOMIZER_VERSION}"
        RANDO_DATA_PATH="generator/data/"
        SOURCE_PATH_SIZE=${RANDOMIZER_SOURCE_PATH_SIZE}
        RANDO_SAVE_PATH="${CMAKE_BINARY_DIR}/randomizer tests/"
        RANDO_LOGIC_TESTS_PATH="${RANDO_LOGIC_TESTS_PATH}"
        SETTINGS_PATH="${CMAKE_BINARY_DIR}/randomizer tests/settings.yaml"
        PREFERENCES_PATH="${CMAKE_BINARY_DIR}/randomizer tests/preferences.yaml"
        RANDOMIZER_ONLY)
