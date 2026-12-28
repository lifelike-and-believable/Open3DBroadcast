cmake_minimum_required(VERSION 3.13)
project(O3DBWebReceiverSpike CXX)

# Builds from the plugin's mirror of the core (ADR 0003), the exact sources the
# plugin compiles, without exceptions or RTTI as the plugin does. Not part of
# the root CMake build.
#   native:      the fixture tool (o3ds_spike_fixture)
#   emcmake:     the browser decoder (o3ds_decoder.mjs + .wasm)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release)
endif()

set(CORE_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../ProjectSandbox/Plugins/Open3DBroadcast/Source/ThirdParty/Open3DStreamCore)
file(GLOB_RECURSE CORE_SOURCES CONFIGURE_DEPENDS ${CORE_DIR}/o3ds/*.cpp)

add_library(o3ds_core_mirror STATIC ${CORE_SOURCES})
target_include_directories(o3ds_core_mirror PUBLIC ${CORE_DIR})
target_compile_definitions(o3ds_core_mirror PUBLIC CRCPP_USE_NAMESPACE)
target_compile_options(o3ds_core_mirror PUBLIC -fno-exceptions -fno-rtti)

if(EMSCRIPTEN)
	add_executable(o3ds_decoder decoder_wasm.cpp)
	target_link_libraries(o3ds_decoder PRIVATE o3ds_core_mirror)
	set_target_properties(o3ds_decoder PROPERTIES SUFFIX ".mjs")
	target_link_options(o3ds_decoder PRIVATE
		-sMODULARIZE=1 -sEXPORT_ES6=1 -sENVIRONMENT=web,node
		-sALLOW_MEMORY_GROWTH=1 -sFILESYSTEM=0
		-sEXPORTED_FUNCTIONS=_malloc,_free
		-sEXPORTED_RUNTIME_METHODS=UTF8ToString,HEAPU8,HEAPF32,HEAP32)
else()
	add_executable(o3ds_spike_fixture fixture_main.cpp spike_rig.cpp)
	target_link_libraries(o3ds_spike_fixture PRIVATE o3ds_core_mirror)

	# The rig as a library, for the native test sender.
	add_library(o3ds_spike_rig STATIC spike_rig.cpp)
	target_link_libraries(o3ds_spike_rig PUBLIC o3ds_core_mirror)
endif()
