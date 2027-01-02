cmake_minimum_required(VERSION 3.28)
cmake_policy(SET CMP0054 NEW)

# set up cmake to download the external projects
include(FetchContent)

if(CMAKE_BUILD_TYPE STREQUAL "Debug")
	message("Building In Debug Mode")
	set(RELEASE false)
	set(DEBUG_FLAG "-g -O3")
else()
	set(DEBUG_FLAG "-O3")
	set(RELEASE true)
endif()

project(web-ifc LANGUAGES CXX)
enable_testing()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

option(WEB_IFC_WASM_NATIVE_EXCEPTIONS "Use native WebAssembly exception handling (requires a compatible runtime)" ON)
option(BUILD_SHARED_LIBS "Build web-ifc as a shared library instead of static" OFF)
set(WEB_IFC_WASM_EXCEPTION_FLAG "-fexceptions")
# The brep engine catches its own refusals with native wasm exceptions: a build with it uses them throughout.
if(WEB_IFC_WASM_NATIVE_EXCEPTIONS OR BREP_ENGINE OR BREP_HAVE_KERNEL)
	set(WEB_IFC_WASM_EXCEPTION_FLAG "-fwasm-exceptions")
endif()

# collect source files
file(GLOB_RECURSE web-ifc-source web-ifc/*.cpp)
file(GLOB_RECURSE web-ifc-wasm wasm/*.cpp)

set(FETCHCONTENT_UPDATES_DISCONNECTED ON)

# download the external projects and save their paths
Message("Downloading FastFloat")
FetchContent_Declare(fastfloat GIT_REPOSITORY "https://github.com/fastfloat/fast_float" GIT_TAG "59cafef0c72a1d341484d89675eb97ef39efb370" SOURCE_SUBDIR "../")
FetchContent_MakeAvailable(fastfloat)

Message("Downloading TinyNURBS")
FetchContent_Declare(tinynurbs GIT_REPOSITORY "https://github.com/QuimMoya/tinynurbs" GIT_TAG "47115cd9b6e922b27bbc4ab01fdeac2e9ea597a4" SOURCE_SUBDIR "../")
FetchContent_MakeAvailable(tinynurbs)

Message("Downloading TinyCPPTest")
FetchContent_Declare(tinycpptest GIT_REPOSITORY "https://github.com/kovacsv/TinyCppTest" GIT_TAG "12e42c8ac6e032ce450fb3f772ebdfd1ddc6008c" SOURCE_SUBDIR "../")
FetchContent_MakeAvailable(tinycpptest)

Message("Downloading GLM")
FetchContent_Declare(glm GIT_REPOSITORY "https://github.com/g-truc/glm" GIT_TAG "8d1fd52e5ab5590e2c81768ace50c72bae28f2ed" SOURCE_SUBDIR "../")
FetchContent_MakeAvailable(glm)

Message("Downloading Earcut")
FetchContent_Declare(earcut GIT_REPOSITORY "https://github.com/mapbox/earcut.hpp" GIT_TAG "90269656e5fddf8facd511d8bd6e77cbf2e492e7" SOURCE_SUBDIR "../")
FetchContent_MakeAvailable(earcut)

Message("Downloading CDT")
FetchContent_Declare(cdt GIT_REPOSITORY "https://github.com/artem-ogre/CDT" GIT_TAG "d66c2024ea3d7f06dca22bcbea93a8d5211ef5fb" SOURCE_SUBDIR "../")
FetchContent_MakeAvailable(cdt)

Message("Downloading spdlog")
FetchContent_Declare(spdlog GIT_REPOSITORY "https://github.com/gabime/spdlog" GIT_TAG "79524ddd08a4ec981b7fea76afd08ee05f83755d" SOURCE_SUBDIR "../")
FetchContent_MakeAvailable(spdlog)

Message("Downloading StdUUID")
FetchContent_Declare(stduuid GIT_REPOSITORY "https://github.com/mariusbancila/stduuid" GIT_TAG "3afe7193facd5d674de709fccc44d5055e144d7a" SOURCE_SUBDIR "../")
FetchContent_MakeAvailable(stduuid)

Message("Downloading unordered_dense")
FetchContent_Declare(unordered_dense GIT_REPOSITORY "https://github.com/martinus/unordered_dense" GIT_TAG "c7c88e03668c376117887863051a49937fac1c74" SOURCE_SUBDIR "../")
FetchContent_MakeAvailable(unordered_dense)

set(MANIFOLD_CROSS_SECTION OFF CACHE BOOL "" FORCE)
set(MANIFOLD_PAR OFF CACHE BOOL "" FORCE)
set(MANIFOLD_TEST OFF CACHE BOOL "" FORCE)
set(MANIFOLD_JSBIND OFF CACHE BOOL "" FORCE)
set(MANIFOLD_PYBIND OFF CACHE BOOL "" FORCE)
FetchContent_Declare(manifold GIT_REPOSITORY "https://github.com/elalish/manifold"
	GIT_TAG "2800e3b453e4c16b4c28530d8cdaa6451d423369") # v4.0.0
FetchContent_MakeAvailable(manifold)
if(EMSCRIPTEN)
	target_compile_options(manifold PRIVATE ${WEB_IFC_WASM_EXCEPTION_FLAG} -msimd128 -flto)
	# Atomics in the threaded WASM build require a separately compiled library.
	get_target_property(manifold_sources manifold SOURCES)
	get_target_property(manifold_source_directory manifold SOURCE_DIR)
	list(TRANSFORM manifold_sources PREPEND "${manifold_source_directory}/")
	add_library(web-ifc-manifold-mt STATIC ${manifold_sources})
	foreach(property IN ITEMS INCLUDE_DIRECTORIES INTERFACE_INCLUDE_DIRECTORIES
		COMPILE_DEFINITIONS INTERFACE_COMPILE_DEFINITIONS COMPILE_OPTIONS)
		get_target_property(value manifold ${property})
		if(value)
			set_property(TARGET web-ifc-manifold-mt PROPERTY ${property} "${value}")
		endif()
	endforeach()
	target_compile_features(web-ifc-manifold-mt PUBLIC cxx_std_17)
	target_compile_options(web-ifc-manifold-mt PRIVATE -pthread)
endif()

Message("Downloads Finished")

function(PARAM_SETTER THE_EXECUTABLE)
	if(THE_EXECUTABLE STREQUAL "web-ifc-mt")
		target_link_libraries(${THE_EXECUTABLE} PRIVATE web-ifc-manifold-mt)
	else()
		target_link_libraries(${THE_EXECUTABLE} PRIVATE manifold)
	endif()
	target_include_directories(${THE_EXECUTABLE} PUBLIC
		$<BUILD_INTERFACE:${glm_SOURCE_DIR}/>
		$<BUILD_INTERFACE:${glm_SOURCE_DIR}/glm>
	)

	target_include_directories(${THE_EXECUTABLE} PRIVATE
		$<BUILD_INTERFACE:${tinynurbs_SOURCE_DIR}/include>
		$<BUILD_INTERFACE:${fastfloat_SOURCE_DIR}/include>
		$<BUILD_INTERFACE:${cdt_SOURCE_DIR}/CDT/include>
		$<BUILD_INTERFACE:${earcut_SOURCE_DIR}/include>
		$<BUILD_INTERFACE:${spdlog_SOURCE_DIR}/include>
		$<BUILD_INTERFACE:${stduuid_SOURCE_DIR}/include>
		$<BUILD_INTERFACE:${unordered_dense_SOURCE_DIR}/include>
	)

	if(NOT MSVC)
		target_compile_options(${THE_EXECUTABLE} PRIVATE -Wall -Wextra -Wpedantic)

		if(EMSCRIPTEN)
			# Enable C++ exception catching in the WASM build so the geometry
			# engine's recovery guards (e.g. BoolProcess try/catch) work instead
			# of aborting the whole module on a recoverable throw.
			target_compile_options(${THE_EXECUTABLE} PRIVATE
				-fexperimental-library
				${WEB_IFC_WASM_EXCEPTION_FLAG}
				-msimd128
			)
			if(RELEASE)
				# LTO needs bitcode from the compilation step, not only a linker flag.
				target_compile_options(${THE_EXECUTABLE} PRIVATE -flto)
			endif()
		endif()

		if(RELEASE)
			target_compile_options(${THE_EXECUTABLE} PRIVATE -O3)
		endif()
	else()
		# Force UTF-8 for Windows MSVC
		target_compile_options(${THE_EXECUTABLE} PRIVATE /utf-8)
	endif()
endfunction()

if(EMSCRIPTEN)
	# build parameters for web-ifc
	add_executable(web-ifc ${web-ifc-source} ${web-ifc-wasm})
	param_setter(web-ifc)
	target_link_options(web-ifc PRIVATE
		"SHELL:${DEBUG_FLAG}"
		${WEB_IFC_WASM_EXCEPTION_FLAG}
		--bind -msimd128 -flto
		--define-macro=REAL_T_IS_DOUBLE
		-sALLOW_MEMORY_GROWTH=1
		-sDYNAMIC_EXECUTION=0
		-sMAXIMUM_MEMORY=4GB
		-sSTACK_SIZE=5MB
		-sEXPORT_NAME=WebIFCWasm
		-sMODULARIZE=1
		-sENVIRONMENT=web
		-sASSERTIONS=1
		"-sEXPORTED_RUNTIME_METHODS=['HEAPU8','HEAPU32','HEAPF32']"
	)

	add_executable(web-ifc-node ${web-ifc-source} ${web-ifc-wasm})
	param_setter(web-ifc-node)
	target_link_options(web-ifc-node PRIVATE
		"SHELL:${DEBUG_FLAG}"
		${WEB_IFC_WASM_EXCEPTION_FLAG}
		--bind -msimd128 -flto
		--define-macro=REAL_T_IS_DOUBLE
		-sALLOW_MEMORY_GROWTH=1
		-sDYNAMIC_EXECUTION=0
		-sMAXIMUM_MEMORY=4GB
		-sSTACK_SIZE=5MB
		-sEXPORT_NAME=WebIFCWasm
		-sMODULARIZE=1
		"-sEXPORTED_RUNTIME_METHODS=['HEAPU8','HEAPU32','HEAPF32']"
	)

	# multi-threaded versions
	add_executable(web-ifc-mt ${web-ifc-source} ${web-ifc-wasm})
	param_setter(web-ifc-mt)
	target_compile_options(web-ifc-mt PRIVATE -pthread)
	target_link_options(web-ifc-mt PRIVATE
		"SHELL:${DEBUG_FLAG}"
		${WEB_IFC_WASM_EXCEPTION_FLAG}
		-msimd128 -pthread
		-sPTHREAD_POOL_SIZE=navigator.hardwareConcurrency
		--bind -flto
		--define-macro=REAL_T_IS_DOUBLE
		-sSTACK_SIZE=5MB
		-sALLOW_MEMORY_GROWTH=1
		-sDYNAMIC_EXECUTION=0
		-sMAXIMUM_MEMORY=4GB
		-sEXPORT_NAME=WebIFCWasm
		-sMODULARIZE=1
		-sENVIRONMENT=web,worker
	)

	# Opt-in: the brep kernel as an alternative geometry engine (StreamAllBrepMeshes / StreamBrepMeshes).
	# It catches its own refusals, so these builds use native wasm exceptions (see WEB_IFC_WASM_EXCEPTION_FLAG).
	if(BREP_ENGINE)
		file(GLOB brep-engine-source brep/*.cpp)
		list(FILTER brep-engine-source EXCLUDE REGEX ".*(bench_main|_test|sampler)\\.cpp$")
		foreach(THE_TARGET web-ifc web-ifc-node)
			target_sources(${THE_TARGET} PRIVATE ${brep-engine-source} "./brep/sampler.cpp")
			target_compile_definitions(${THE_TARGET} PUBLIC BREP_ENGINE BREP_HAVE_KERNEL)
			target_compile_options(${THE_TARGET} PRIVATE -ffp-contract=off)
		endforeach()
	endif()

	# brep kernel bench as wasm under node: both paths (web-ifc mesh + getShellData, and the kernel)
	# in one wasm module, reading the IFC straight from disk, to compare them on the shipping stack.
	if(BREP_HAVE_KERNEL)
		file(GLOB brep-source brep/*.cpp)
		list(FILTER brep-source EXCLUDE REGEX ".*(bench_main|_test)\\.cpp$")
		add_executable(brep-bench-wasm ${web-ifc-source} ${brep-source} "./brep/bench_main.cpp")
		param_setter(brep-bench-wasm)
		target_compile_definitions(brep-bench-wasm PUBLIC BREP_HAVE_KERNEL)
		target_compile_options(brep-bench-wasm PRIVATE -ffp-contract=off)
		target_link_options(brep-bench-wasm PRIVATE
			"SHELL:${DEBUG_FLAG}"
			${WEB_IFC_WASM_EXCEPTION_FLAG}
			-flto
			--define-macro=REAL_T_IS_DOUBLE
			-sALLOW_MEMORY_GROWTH=1
			-sMAXIMUM_MEMORY=4GB
			-sSTACK_SIZE=16MB
			-sINITIAL_MEMORY=64MB
			-sNODERAWFS=1
			-sENVIRONMENT=node
			-sEXIT_RUNTIME=1
		)
	endif()
endif()

if(NOT EMSCRIPTEN)
	include(GNUInstallDirs)
	include(CMakePackageConfigHelpers)

	# build web-ifc as a static or shared library (controlled by BUILD_SHARED_LIBS)
	add_library(web-ifc-library ${web-ifc-source})
	param_setter(web-ifc-library)

	# Export symbols on Windows (Needed for shared library)
	set_target_properties(web-ifc-library PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)

	# Add generator expressions for install support
	target_include_directories(web-ifc-library PUBLIC
		$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
		$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/web-ifc>
		$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
		$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/web-ifc>
	)

	# build parameters for web-ifc-test
	add_executable(web-ifc-test ${web-ifc-source}
		"./test/main.cpp"
		"./test/io_helpers.cpp"
		"./test/encoding_test.cpp"
		"./test/binary_literal_test.cpp"
		"./test/get_schema_test.cpp"
		"./test/issue65_material_test.cpp"
		"./test/issue533_annotation_curve3d_test.cpp"
		"./test/malformed_input_test.cpp"
		"./test/scan_lines_test.cpp"
		"./test/surface_curve_swept_area_test.cpp"
		"./test/profile_position_test.cpp"
		"./test/touching_face_bounds_test.cpp"
		"./test/solid_classification_test.cpp"
		"./test/boolean_intersection_test.cpp"
		"./test/manifold_boolean_test.cpp"
		"./test/parabola_sagitta_test.cpp"
		"./test/bspline_curve_test.cpp"
	)
	param_setter(web-ifc-test)
	target_include_directories(web-ifc-test PUBLIC ${tinycpptest_SOURCE_DIR}/Sources)
	target_compile_definitions(web-ifc-test PRIVATE WEB_IFC_TEST_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../tests/functional/fixtures")

	add_test(web-ifc-test web-ifc-test)
	set_tests_properties(web-ifc-test PROPERTIES LABELS "web-ifc")

	# brep kernel bench (native only), built only with the kernel: default builds are unchanged.
	if(BREP_HAVE_KERNEL)
		file(GLOB brep-source brep/*.cpp)
		list(FILTER brep-source EXCLUDE REGEX ".*(bench_main|_test)\\.cpp$")
		add_executable(brep-bench ${brep-source} "./brep/bench_main.cpp")
		target_link_libraries(brep-bench web-ifc-library)
		if(WIN32)
			target_link_libraries(brep-bench winmm)
		endif()
		param_setter(brep-bench)
		# JS never fuses multiply-adds; the kernel's exact predicates rely on that.
		target_compile_options(brep-bench PUBLIC "-ffp-contract=off" "-g")
		target_compile_definitions(brep-bench PUBLIC BREP_HAVE_KERNEL)
		if(BREP_MIMALLOC)
			target_compile_definitions(brep-bench PUBLIC BREP_MIMALLOC)
			target_include_directories(brep-bench PUBLIC "${BREP_MIMALLOC}/include")
			target_link_libraries(brep-bench "${BREP_MIMALLOC}/../mimalloc-static.o")
		endif()
	endif()

	# build parameters for web-ifc in testing environment
	add_executable(web-ifc ${web-ifc-source} "./test/web-ifc-test.cpp" "./test/io_helpers.cpp")
	param_setter(web-ifc)
	target_include_directories(web-ifc PUBLIC ${tinycpptest_SOURCE_DIR}/Sources)

	# comment these to prevent debug files being generated
	if(NOT RELEASE)
		target_compile_options(web-ifc PRIVATE -DCSG_DEBUG_OUTPUT -DDEBUG_DUMP_SVG)
	endif()

	# Installation rules
	install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../LICENSE.manifold.txt"
		DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/web-ifc")
	# Install the static library
	install(TARGETS web-ifc-library
		EXPORT web-ifc-targets
		ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
		LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
		RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
	)

	# Install web-ifc headers
	# boolean-utils/ is entirely internal (all headers only ever included from .cpp files)
	# curve-utils.h, mesh_utils.h and geometryutils.h are implementation-only helpers
	# bim-geometry/utils.h and representation/ are part of the transitive public API
	# bim-geometry/booleanUtils.h is internal (used only by boolean.cpp)
	install(DIRECTORY web-ifc/
		DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/web-ifc
		FILES_MATCHING
		PATTERN "*.h"
		PATTERN "curve-utils.h" EXCLUDE
		PATTERN "mesh_utils.h" EXCLUDE
		PATTERN "geometryutils.h" EXCLUDE
		PATTERN "booleanUtils.h" EXCLUDE
		REGEX "boolean-utils" EXCLUDE
	)

	# Install version.h
	install(FILES version.h
		DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/web-ifc
	)

	# Install bundled dependency headers (all header-only)
	install(DIRECTORY ${glm_SOURCE_DIR}/glm
		DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
	)

	install(DIRECTORY ${unordered_dense_SOURCE_DIR}/include/
		DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
	)

	install(DIRECTORY ${earcut_SOURCE_DIR}/include/
		DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
	)

	# Export targets with namespace
	install(EXPORT web-ifc-targets
		FILE web-ifc-targets.cmake
		NAMESPACE web-ifc::
		DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/web-ifc
	)

	# Generate and install CMake config file
	configure_package_config_file(
		${CMAKE_CURRENT_SOURCE_DIR}/cmake/web-ifc-config.cmake.in
		${CMAKE_CURRENT_BINARY_DIR}/web-ifc-config.cmake
		INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/web-ifc
	)

	install(FILES ${CMAKE_CURRENT_BINARY_DIR}/web-ifc-config.cmake
		DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/web-ifc
	)
endif()
