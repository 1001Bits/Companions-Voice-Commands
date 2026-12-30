# ── CommonLibF4 multi-runtime source build ───────────────────────────────────

macro(find_commonlib_path)
    if(CommonLibName AND NOT ${CommonLibName} STREQUAL "")
        find_path(CommonLibPath
            include/REL/Relocation.h
            PATHS ${ROOT_DIR}/external/${CommonLibName}/${CommonLibName}/)
        if(${CommonLibPath} STREQUAL "CommonLibPath-NOTFOUND")
            set_from_environment(${CommonLibName}Path)
            set(CommonLibPath ${${CommonLibName}Path})
        endif()
    endif()
endmacro()

set(CommonLibName "CommonLibF4")
set_root_directory()

find_commonlib_path()
message(STATUS "Building ${PROJECT_NAME} ${PROJECT_VERSION} with ${CommonLibName} at ${CommonLibPath}.")

set(SOURCE_DIR "${ROOT_DIR}/src")
set(SOURCE_FILES
    "${SOURCE_DIR}/main.cpp"
    "${SOURCE_DIR}/PCH.cpp"
    "${SOURCE_DIR}/PCH.h"
    "${SOURCE_DIR}/Settings.h"
    "${SOURCE_DIR}/IpcServer.h"
    "${SOURCE_DIR}/IpcServer.cpp"
    "${SOURCE_DIR}/CompanionCall.h"
    "${SOURCE_DIR}/CompanionCall.cpp"
    "${SOURCE_DIR}/CompanionCommands.h"
    "${SOURCE_DIR}/CompanionCommands.cpp"
    "${SOURCE_DIR}/Launcher.h"
    "${SOURCE_DIR}/Launcher.cpp"
    "${SOURCE_DIR}/FormLookup.h"
    "${SOURCE_DIR}/PluginLifetime.h"
    "${SOURCE_DIR}/PluginLifetime.cpp"
)

source_group(TREE "${ROOT_DIR}" FILES ${SOURCE_FILES})

set(VERSION_HEADER "${CMAKE_CURRENT_BINARY_DIR}/src/Plugin.h")
configure_file(
    "${ROOT_DIR}/cmake/Plugin.h.in"
    "${VERSION_HEADER}"
    @ONLY
)
source_group("src" FILES "${VERSION_HEADER}")

configure_file(
    "${ROOT_DIR}/cmake/version.rc.in"
    "${CMAKE_CURRENT_BINARY_DIR}/version.rc"
    @ONLY
)

add_library(
    "${PROJECT_NAME}"
    SHARED
    ${SOURCE_FILES}
    "${VERSION_HEADER}"
    "${CMAKE_CURRENT_BINARY_DIR}/version.rc"
    "${ROOT_DIR}/.clang-format"
    "${ROOT_DIR}/.editorconfig"
)

target_compile_features("${PROJECT_NAME}" PRIVATE cxx_std_23)

if("${CMAKE_CXX_COMPILER_ID}" STREQUAL "MSVC")
    target_compile_options("${PROJECT_NAME}" PRIVATE
        "/EHa" "/sdl" "/utf-8" "/Zi"
        "/permissive-" "/Zc:preprocessor"
        "/wd4324"
        "$<$<CONFIG:DEBUG>:>"
        "$<$<CONFIG:RELEASE>:/Zc:inline;/JMC-;/Ob3>"
    )
    target_link_options("${PROJECT_NAME}" PRIVATE
        "$<$<CONFIG:DEBUG>:/INCREMENTAL;/OPT:NOREF;/OPT:NOICF>"
        "$<$<CONFIG:RELEASE>:/INCREMENTAL:NO;/OPT:REF;/OPT:ICF;/DEBUG:FULL;/MAP>"
    )
endif()

target_include_directories("${PROJECT_NAME}" PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/src"
    "${SOURCE_DIR}"
)

if(DEFINED CommonLibPath AND NOT ${CommonLibPath} STREQUAL "" AND IS_DIRECTORY ${CommonLibPath})
    add_subdirectory(${CommonLibPath} ${CommonLibName})
else()
    message(FATAL_ERROR "Variable ${CommonLibName}Path is not set or in external/.")
endif()

find_package(fmt REQUIRED CONFIG)
find_package(spdlog REQUIRED CONFIG)
find_package(mmio REQUIRED CONFIG)
find_package(tomlplusplus REQUIRED CONFIG)
find_package(xbyak REQUIRED CONFIG)

add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
add_compile_definitions(_SILENCE_STDEXT_ARR_ITERS_DEPRECATION_WARNING)

target_link_libraries("${PROJECT_NAME}" PRIVATE
    CommonLibF4::CommonLibF4
    fmt::fmt
    mmio::mmio
    spdlog::spdlog
    tomlplusplus::tomlplusplus
    xbyak::xbyak
)

target_compile_definitions("${PROJECT_NAME}" PRIVATE F4SE_SUPPORT_XBYAK)
target_compile_definitions(CommonLibF4 PUBLIC F4SE_SUPPORT_XBYAK _SILENCE_STDEXT_ARR_ITERS_DEPRECATION_WARNING)

target_precompile_headers("${PROJECT_NAME}" PRIVATE "${SOURCE_DIR}/PCH.h")

set(PLUGIN_TOML "${ROOT_DIR}/data/Data/F4SE/Plugins/${PROJECT_NAME}.toml")

handle_data_files(
    FILES
    "$<TARGET_FILE:${PROJECT_NAME}>"
    "${PLUGIN_TOML}"
    DESTINATION "F4SE/Plugins"
)

# ── Dead-code sweep ──────────────────────────────────────────────────────────
# `cmake --build build --target deadcode` fails when a function declared in one
# of our headers has no call site anywhere. Deliberately NOT part of ALL: it is
# a check you run, not a compile step. It exists because IsRecruitedCompanion()
# sat exported and uncalled while DoFollow recruited anything it was handed —
# a safety gate with zero call sites reads, in review, exactly like a working one.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_custom_target(deadcode
        COMMAND "${Python3_EXECUTABLE}" "${ROOT_DIR}/tools/deadcode_check.py" --src "${SOURCE_DIR}"
        WORKING_DIRECTORY "${ROOT_DIR}"
        COMMENT "Checking for declared-but-uncalled functions"
        VERBATIM)
else()
    message(STATUS "Python3 not found - 'deadcode' target unavailable.")
endif()

# ── MO2 auto-deploy ─────────────────────────────────────────────────────────
# Per-project deploy targets. Hardcoded so this DLL doesn't leak into other
# projects' mod folders via the shared $FalloutPluginTargets env var (which
# every CommonLibF4 project shared and which dumped them all into Buffout's
# mod folder — MO2 VFS conflict resolution then picked the wrong copy).
set(__DEPLOY_TARGETS
    "C:/Games/MO2/mods/${PROJECT_NAME}"
    "C:/Games/Fallout.4 1.10.163/Data"
)
foreach(DEPLOY_TARGET ${__DEPLOY_TARGETS})
    if(EXISTS "${DEPLOY_TARGET}")
        message("Adding deployment target ${DEPLOY_TARGET}.")
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "${DEPLOY_TARGET}/F4SE/Plugins/"
            COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:${PROJECT_NAME}> "${DEPLOY_TARGET}/F4SE/Plugins/"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ROOT_DIR}/data/Data/F4SE/Plugins/${PROJECT_NAME}.toml" "${DEPLOY_TARGET}/F4SE/Plugins/")
    else()
        message("Skipping deployment target ${DEPLOY_TARGET} (does not exist).")
    endif()
endforeach()
# ── Zip packaging ────────────────────────────────────────────────────────────
set(ZIP_DIR "${CMAKE_CURRENT_BINARY_DIR}/zip")
set(TARGET_ZIP "${PROJECT_NAME}-${PROJECT_VERSION}.7z")
add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${ZIP_DIR}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${ZIP_DIR}/F4SE/Plugins/"
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:${PROJECT_NAME}> "${ZIP_DIR}/F4SE/Plugins/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PLUGIN_TOML}" "${ZIP_DIR}/F4SE/Plugins/"
    COMMAND ${CMAKE_COMMAND} -E chdir "${ZIP_DIR}" ${CMAKE_COMMAND} -E tar cf "${CMAKE_CURRENT_BINARY_DIR}/${TARGET_ZIP}" --format=7zip -- .)
