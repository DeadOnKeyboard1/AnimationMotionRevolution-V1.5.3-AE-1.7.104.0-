cmake_minimum_required(VERSION 3.25)
if(POLICY CMP0141)
	cmake_policy(SET CMP0141 NEW)
endif()
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT Embedded)

########################################################################################################################
## Define project
########################################################################################################################

project(
	AnimationMotionRevolution
	VERSION 1.6.0
	LANGUAGES C CXX
)

if("${PROJECT_VERSION_TWEAK}" STREQUAL "")
	set(AMR_VERSION_TWEAK 0)
else()
	set(AMR_VERSION_TWEAK "${PROJECT_VERSION_TWEAK}")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_DEBUG OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(AMR_BUILD_TESTS "Build the offline AMR regression tests" OFF)
option(AMR_MOTION_DIAGNOSTICS "Build optional bounded motion tracing" OFF)

if(MSVC)
    foreach(prefix IN ITEMS "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}" "$ENV{USERPROFILE}" "$ENV{VCPKG_ROOT}")
        if(prefix)
            file(TO_CMAKE_PATH "${prefix}" prefix)
            add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/pathmap:${prefix}=$<ANGLE-R>DoK<>")
        endif()
    endforeach()
    add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/experimental:deterministic>")
endif()

include(FetchContent)
FetchContent_Declare(hde64
    GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
    GIT_TAG c3fcafdc10146beb5919319d0683e44e3c30d537
    SOURCE_SUBDIR src/hde
)
FetchContent_MakeAvailable(hde64)
set(AMR_HDE_DIR "${hde64_SOURCE_DIR}/src/hde")
add_library(amr_instruction_decoder STATIC "${AMR_HDE_DIR}/hde64.c")
target_include_directories(amr_instruction_decoder PUBLIC "${AMR_HDE_DIR}")

configure_file(
	${CMAKE_CURRENT_SOURCE_DIR}/cmake/version.rc.in
	${CMAKE_CURRENT_BINARY_DIR}/version.rc
	@ONLY
)

set(headers
	include/utils/CallPatchRollback.h
	include/utils/HookValidation.h
	include/utils/Trampoline.h
	include/utils/Logger.h
	include/utils/RuntimeStorefront.h
	include/AnimMotionHandler.h
	include/CharacterClipAnimMotionMap.h
	include/Hooks.h
	include/Motion.h
	include/MotionDiagnostics.h
	include/pch.h
	include/RuntimeLayout.h
	include/Settings.h
	include/VerticalMotion.h
)

set(sources
	source/Hooks.cpp
	source/main.cpp
	source/pch.cpp
	source/Settings.cpp
	source/VerticalMotion.cpp
)

source_group(
	TREE
		${CMAKE_CURRENT_SOURCE_DIR}
	FILES
		${headers}
		${sources}
)

########################################################################################################################
## Configure target DLL
########################################################################################################################

set(CMAKE_MAP_IMPORTED_CONFIG_RELWITHDEBINFO Release)
set(ENABLE_SKYRIM_SE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_AE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_VR OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SKSE_SUPPORT_XBYAK ON CACHE BOOL "" FORCE)
set(COMMONLIB_ENABLE_IPO OFF CACHE BOOL "" FORCE)
set(COMMONLIB_PREBUILT OFF CACHE BOOL "" FORCE)
set(AMR_COMMONLIB_VERSION "19.0.0")
set(AMR_COMMONLIB_REVISION "645723cf22c207e648db86b7170429eada48bad6")
set(AMR_COMMONLIB_ROOT "$ENV{SKSE_COMMONLIB_SOURCE_ROOT}" CACHE PATH "Pinned CommonLibSSE-NG source")
find_package(Git REQUIRED)
if(NOT AMR_COMMONLIB_ROOT)
	set(AMR_COMMONLIB_ROOT "${CMAKE_CURRENT_BINARY_DIR}/_deps/commonlibsse-ng-src")
	if(NOT EXISTS "${AMR_COMMONLIB_ROOT}/CMakeLists.txt")
		file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/_deps")
		execute_process(
			COMMAND "${GIT_EXECUTABLE}" clone --filter=blob:none --single-branch --branch "v${AMR_COMMONLIB_VERSION}"
				https://github.com/alandtse/CommonLibSSE-NG.git "${AMR_COMMONLIB_ROOT}"
			COMMAND_ERROR_IS_FATAL ANY
		)
	endif()
endif()
execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD WORKING_DIRECTORY "${AMR_COMMONLIB_ROOT}"
	OUTPUT_VARIABLE amr_commonlib_commit OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
if(NOT amr_commonlib_commit STREQUAL AMR_COMMONLIB_REVISION)
	message(FATAL_ERROR "AMR requires CommonLibSSE-NG v${AMR_COMMONLIB_VERSION} at ${AMR_COMMONLIB_REVISION}")
endif()
find_package(xbyak CONFIG REQUIRED)
find_package(spdlog 1.16 CONFIG REQUIRED)
get_target_property(amr_spdlog_options spdlog::spdlog INTERFACE_COMPILE_DEFINITIONS)
if(NOT "SPDLOG_WCHAR_TO_UTF8_SUPPORT" IN_LIST amr_spdlog_options)
	message(FATAL_ERROR "AMR requires spdlog with the wchar feature for CommonLibSSE-NG's REX logger")
endif()
# Keep the established loaded-module override/name behavior, adding NG's main-module fallback.
file(READ "${AMR_COMMONLIB_ROOT}/include/REL/Module.h" amr_module_header)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ModuleDiscovery.inl" amr_module_discovery)
set(amr_module_anchor "const REX::W32::HMODULE moduleHandle = REX::W32::GetModuleHandleW(nullptr);")
string(FIND "${amr_module_header}" "${amr_module_anchor}" amr_module_position)
if(amr_module_position LESS 0)
	message(FATAL_ERROR "CommonLib module discovery anchor changed; review required")
endif()
string(REPLACE "${amr_module_anchor}" "${amr_module_discovery}" amr_module_header "${amr_module_header}")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/commonlib-overlay/REL")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/commonlib-overlay/REL/Module.h" CONTENT "${amr_module_header}" @ONLY)
add_subdirectory("${AMR_COMMONLIB_ROOT}" CommonLibSSE)
target_link_libraries(CommonLibSSE PUBLIC xbyak::xbyak)
target_include_directories(CommonLibSSE BEFORE PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/commonlib-overlay>")

configure_file(cmake/PluginMetadata.cpp.in "${CMAKE_CURRENT_BINARY_DIR}/__${PROJECT_NAME}Plugin.cpp" @ONLY)
add_library(${PROJECT_NAME} SHARED ${headers} ${sources}
	"${CMAKE_CURRENT_BINARY_DIR}/__${PROJECT_NAME}Plugin.cpp" "${CMAKE_CURRENT_BINARY_DIR}/version.rc")
add_library("${PROJECT_NAME}::${PROJECT_NAME}" ALIAS "${PROJECT_NAME}")

target_include_directories(
	${PROJECT_NAME}
	BEFORE PRIVATE
		"${CMAKE_CURRENT_BINARY_DIR}/commonlib-overlay"
		"${AMR_COMMONLIB_ROOT}/include"
		"${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(
	${PROJECT_NAME}
	PRIVATE
		CommonLibSSE::CommonLibSSE
		spdlog::spdlog
		amr_instruction_decoder
)
target_compile_definitions(${PROJECT_NAME} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
if(AMR_MOTION_DIAGNOSTICS)
	target_compile_definitions(${PROJECT_NAME} PRIVATE AMR_MOTION_DIAGNOSTICS=1)
endif()
target_compile_options(${PROJECT_NAME} PRIVATE /W4 /permissive- /Zc:preprocessor /EHsc /utf-8)
target_link_options(${PROJECT_NAME} PRIVATE /DEBUG:FULL /PDBALTPATH:%_PDB%)

if(AMR_BUILD_TESTS)
	enable_testing()
	add_executable(amr_regression_tests tests/Regression.cpp source/Settings.cpp "${CMAKE_CURRENT_BINARY_DIR}/version.rc")
	target_include_directories(amr_regression_tests BEFORE PRIVATE
		"${CMAKE_CURRENT_BINARY_DIR}/commonlib-overlay" "${AMR_COMMONLIB_ROOT}/include"
		"${CMAKE_CURRENT_SOURCE_DIR}/include")
	target_compile_definitions(amr_regression_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
	target_compile_options(amr_regression_tests PRIVATE /permissive- /Zc:preprocessor /EHsc /utf-8)
	target_link_libraries(amr_regression_tests PRIVATE CommonLibSSE::CommonLibSSE amr_instruction_decoder spdlog::spdlog)
	add_test(NAME amr_regressions COMMAND amr_regression_tests)
	file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ini-fixtures")
	add_test(NAME amr_ini_regressions COMMAND amr_regression_tests --ini-fixtures "${CMAKE_CURRENT_BINARY_DIR}/ini-fixtures")
	add_library(amr_module_stub SHARED tests/ModuleStub.cpp "${CMAKE_CURRENT_BINARY_DIR}/version.rc")
endif()

if (MSVC)
	target_link_options(
		${PROJECT_NAME}
		PRIVATE
			"$<$<CONFIG:DEBUG>:/INCREMENTAL;/OPT:NOREF;/OPT:NOICF>"
			"$<$<CONFIG:RELEASE>:/INCREMENTAL:NO;/OPT:REF;/OPT:ICF>"
	)
endif()

target_precompile_headers(
	${PROJECT_NAME}
	PRIVATE
		"${CMAKE_CURRENT_SOURCE_DIR}/include/pch.h"
)

########################################################################################################################
## Optional plugin deployment
########################################################################################################################

option(AMR_ENABLE_AUTO_DEPLOY "Copy the DLL to the selected Skyrim installation after building" OFF)
set(SKYRIM_SE_DIR "" CACHE PATH "Skyrim Special Edition installation directory")

if (AMR_ENABLE_AUTO_DEPLOY)
	if (NOT EXISTS "${SKYRIM_SE_DIR}/Data/SKSE/Plugins")
		message(FATAL_ERROR "SKYRIM_SE_DIR must point to a Skyrim installation with Data/SKSE/Plugins")
	endif()

	add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:${PROJECT_NAME}>
		"${SKYRIM_SE_DIR}/Data/SKSE/Plugins/$<TARGET_FILE_NAME:${PROJECT_NAME}>"
	)
endif()
