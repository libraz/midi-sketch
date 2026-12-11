cmake_minimum_required(VERSION 3.15)
cmake_policy(SET CMP0048 NEW)
cmake_policy(SET CMP0077 NEW)
project(midi-sketch VERSION 0.4.0 LANGUAGES CXX)

# Get git commit hash and build timestamp
execute_process(
  COMMAND git rev-parse --short=8 HEAD
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  OUTPUT_VARIABLE GIT_COMMIT_HASH
  OUTPUT_STRIP_TRAILING_WHITESPACE
  ERROR_QUIET
)
if(NOT GIT_COMMIT_HASH)
  set(GIT_COMMIT_HASH "unknown")
endif()

string(TIMESTAMP BUILD_TIMESTAMP "%Y%m%d%H%M%S" UTC)

# Generate version_info.h
configure_file(
  ${CMAKE_SOURCE_DIR}/src/core/version_info.h.in
  ${CMAKE_BINARY_DIR}/generated/version_info.h
  @ONLY
)
include_directories(${CMAKE_BINARY_DIR}/generated)

# C++17 standard
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Build options
option(BUILD_CLI "Build CLI executable" ON)
option(BUILD_TESTING "Build tests" ON)
option(BUILD_WASM "Build for WebAssembly" OFF)
option(ENABLE_COVERAGE "Enable code coverage" OFF)
option(MIDISKETCH_NO_PROVENANCE "Build without the NoteEvent provenance fields, as the WASM build does" OFF)

# The provenance fields are members of NoteEvent, so the definition decides that
# type's layout. It has to reach the library and everything linked against it
# alike: a library built with the fields and a test binary built without them
# agree at link time and disagree about where every note member lives. Set it on
# the directory rather than on one target so no future target can be added on
# the wrong side of it.
if(MIDISKETCH_NO_PROVENANCE)
  add_compile_definitions(MIDISKETCH_NO_NOTE_PROVENANCE)
endif()

# Output directories
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

# Enable testing
enable_testing()

# Compiler warnings
if(MSVC)
  add_compile_options(/W4)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
  # Deterministic floating point across platforms: GCC contracts a*b+c into
  # fused multiply-add (and does so across statements), Clang contracts only
  # within expressions. On FMA-capable targets (aarch64, AVX2) this changes
  # float results, which flips score comparisons and desynchronizes the
  # seeded RNG stream between Linux and macOS builds. Generation must be
  # bit-identical on every platform (seed reproducibility, WASM/CLI parity).
  add_compile_options(-ffp-contract=off)
endif()

# Code Coverage
if(ENABLE_COVERAGE AND NOT BUILD_WASM)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    message(STATUS "Enabling code coverage")

    # The coverage target runs ctest in parallel, so several test processes
    # update the same .gcda counters at once. Non-atomic counter updates lose
    # those races and can wrap a count negative, which lcov reports as a hard
    # error rather than as a wrong number -- so the corruption has to be
    # prevented here rather than ignored at capture time.
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag(-fprofile-update=atomic HAVE_FPROFILE_UPDATE_ATOMIC)
    if(HAVE_FPROFILE_UPDATE_ATOMIC)
      set(COVERAGE_ATOMIC_FLAG " -fprofile-update=atomic")
    else()
      set(COVERAGE_ATOMIC_FLAG "")
    endif()

    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} --coverage -O0 -g${COVERAGE_ATOMIC_FLAG}")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} --coverage -O0 -g${COVERAGE_ATOMIC_FLAG}")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} --coverage")
    set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} --coverage")
  else()
    message(WARNING "Code coverage is only supported with GCC or Clang")
  endif()
endif()

# Generate compile_commands.json
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Source directory
set(SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")
include_directories(${SOURCE_DIR})

# WASM configuration
if(BUILD_WASM)
  message(STATUS "Building for WebAssembly")
  set(CMAKE_EXECUTABLE_SUFFIX ".js")

  add_compile_options(-Os -flto)
  # Emscripten 5.0.2 emits an empty JS import map at -Os for this module,
  # leaving the minified WASM imports unbound at instantiation time. Keep
  # size optimization for compilation, but link at -O1 for a runnable bundle.
  add_link_options(-O1 -flto)

  # Note: -sWASM, -sMODULARIZE, -sEXPORT_ES6 are linker options only
  add_link_options(
    -sWASM=1
    -sMODULARIZE=1
    -sEXPORT_ES6=1
    "-sEXPORTED_FUNCTIONS=['_malloc','_free','_midisketch_create','_midisketch_destroy','_midisketch_set_midi_format','_midisketch_get_midi_format','_midisketch_get_midi','_midisketch_get_vocal_preview_midi','_midisketch_free_midi','_midisketch_get_events','_midisketch_free_events','_midisketch_get_dissonance','_midisketch_free_dissonance','_midisketch_structure_count','_midisketch_mood_count','_midisketch_chord_count','_midisketch_structure_name','_midisketch_mood_name','_midisketch_chord_name','_midisketch_chord_display','_midisketch_mood_default_bpm','_midisketch_version','_midisketch_style_preset_count','_midisketch_style_preset_name','_midisketch_style_preset_display_name','_midisketch_style_preset_description','_midisketch_style_preset_tempo_default','_midisketch_style_preset_allowed_attitudes','_midisketch_get_progressions_by_style_ptr','_midisketch_get_forms_by_style_ptr','_midisketch_generate_from_json','_midisketch_create_default_config_json','_midisketch_validate_config_json','_midisketch_error_string','_midisketch_config_error_string','_midisketch_get_last_config_error','_midisketch_generate_vocal_from_json','_midisketch_generate_with_vocal_from_json','_midisketch_regenerate_vocal_from_json','_midisketch_generate_accompaniment','_midisketch_generate_accompaniment_from_json','_midisketch_regenerate_accompaniment','_midisketch_regenerate_accompaniment_from_json','_midisketch_set_vocal_notes_from_json','_midisketch_get_melody_json','_midisketch_set_melody_from_json','_midisketch_get_piano_roll_safety','_midisketch_get_piano_roll_safety_at','_midisketch_get_piano_roll_safety_with_context','_midisketch_free_piano_roll_data','_midisketch_piano_roll_data_count','_midisketch_piano_roll_data_was_truncated','_midisketch_reason_to_string','_midisketch_collision_to_string','_midisketch_blueprint_count','_midisketch_blueprint_name','_midisketch_blueprint_paradigm','_midisketch_blueprint_riff_policy','_midisketch_blueprint_weight','_midisketch_blueprint_drums_required','_midisketch_vocal_style_call_enabled','_midisketch_blueprint_tempo_min','_midisketch_blueprint_tempo_max','_midisketch_get_resolved_blueprint_id','_midisketch_get_warnings_json','_midisketch_free']"
    "-sEXPORTED_RUNTIME_METHODS=['cwrap','ccall','UTF8ToString','stringToUTF8','lengthBytesUTF8','HEAPU8','HEAPU32']"
    -sALLOW_MEMORY_GROWTH=1
    -sSTACK_SIZE=1048576
  )

  set(WASM_OUTPUT_DIR "${CMAKE_SOURCE_DIR}/dist")
endif()

# Subdirectories
add_subdirectory(src)

if(BUILD_TESTING AND NOT BUILD_WASM)
  add_subdirectory(tests)
endif()

# Code Coverage Report Targets
if(ENABLE_COVERAGE AND NOT BUILD_WASM)
  find_program(LCOV_PATH lcov)
  find_program(GENHTML_PATH genhtml)

  if(LCOV_PATH AND GENHTML_PATH)
    include(ProcessorCount)
    ProcessorCount(N)
    if(NOT N EQUAL 0)
      set(CTEST_PARALLEL_ARGS --parallel ${N})
    endif()

    # Detect lcov version to use appropriate options
    execute_process(
      COMMAND ${LCOV_PATH} --version
      OUTPUT_VARIABLE LCOV_VERSION_OUTPUT
      OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    string(REGEX MATCH "[0-9]+\\.[0-9]+" LCOV_VERSION "${LCOV_VERSION_OUTPUT}")
    message(STATUS "Found lcov version: ${LCOV_VERSION}")

    if(LCOV_VERSION VERSION_GREATER_EQUAL "2.0")
      # GCC records a gtest TestBody's end line differently in its declaration and
      # its definition; lcov 2 reports that as a hard 'inconsistent' error.
      set(LCOV_IGNORE_ERRORS --ignore-errors mismatch,gcov,source,unused,inconsistent)
      set(LCOV_BRANCH_OPT --rc branch_coverage=1)
      set(GENHTML_IGNORE_ERRORS --ignore-errors source,unmapped,inconsistent)
    else()
      set(LCOV_IGNORE_ERRORS "")
      set(LCOV_BRANCH_OPT --rc lcov_branch_coverage=1)
      set(GENHTML_IGNORE_ERRORS "")
    endif()

    add_custom_target(coverage
      COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/coverage
      COMMAND ${LCOV_PATH} --directory . --zerocounters
      COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure ${CTEST_PARALLEL_ARGS}
      COMMAND ${LCOV_PATH} --directory . --capture --output-file ${CMAKE_BINARY_DIR}/coverage/coverage.info ${LCOV_BRANCH_OPT} ${LCOV_IGNORE_ERRORS}
      COMMAND ${LCOV_PATH} --remove ${CMAKE_BINARY_DIR}/coverage/coverage.info
        '/usr/*' '*/tests/*' '*/_deps/*'
        --output-file ${CMAKE_BINARY_DIR}/coverage/coverage_filtered.info ${LCOV_BRANCH_OPT} ${LCOV_IGNORE_ERRORS}
      COMMAND ${GENHTML_PATH} ${CMAKE_BINARY_DIR}/coverage/coverage_filtered.info
        --output-directory ${CMAKE_BINARY_DIR}/coverage/html ${LCOV_BRANCH_OPT} ${GENHTML_IGNORE_ERRORS}
      COMMAND ${CMAKE_COMMAND} -E echo "Coverage report generated: ${CMAKE_BINARY_DIR}/coverage/html/index.html"
      WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
      COMMENT "Generating code coverage report"
    )

    add_custom_target(coverage-clean
      COMMAND ${LCOV_PATH} --directory . --zerocounters
      COMMAND ${CMAKE_COMMAND} -E remove_directory ${CMAKE_BINARY_DIR}/coverage
      WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
      COMMENT "Cleaning coverage data"
    )
  else()
    message(WARNING "lcov and genhtml not found. Coverage report target will not be available.")
    message(WARNING "Install with: sudo apt-get install lcov (Linux)")
  endif()
endif()
