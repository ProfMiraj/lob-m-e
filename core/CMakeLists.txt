cmake_minimum_required(VERSION 3.20)
project(lob_core VERSION 0.1.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
# Sanitizers for every target, passed to -fsanitize= (e.g. address,undefined or thread).
set(LOB_SANITIZE "" CACHE STRING "Sanitizer list for -fsanitize=; empty means none")
if(LOB_SANITIZE)
  # no-recover: a UBSan finding must fail the test, not only print.
  add_compile_options(-fsanitize=${LOB_SANITIZE} -fno-sanitize-recover=all -fno-omit-frame-pointer)
  add_link_options(-fsanitize=${LOB_SANITIZE})
endif()
add_library(lob_headers INTERFACE)
target_include_directories(lob_headers INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(lob_headers INTERFACE cxx_std_20)
# Edge code (decimal <-> tick conversion) lives outside core/include (design D1).
add_library(lob_gateway STATIC src/gateway/price_convert.cpp src/gateway/gateway.cpp)
target_include_directories(lob_gateway PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(lob_gateway PUBLIC lob_headers)
# Event log (T09), snapshot (T10), replay (T11) and recovery (T12): file I/O, so outside
# core/include like the gateway.
add_library(lob_log STATIC src/log/event_log.cpp src/log/snapshot.cpp src/log/replay.cpp
            src/log/recovery.cpp)
target_include_directories(lob_log PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(lob_log PUBLIC lob_headers)
# The commit that lob_replay and lob_bench record with their results, "-dirty" if a tracked file has
# changes. shortcut: read at configure time, so a rebuild without a reconfigure keeps the old one; CI
# configures each run, and a recorded benchmark needs a fresh build directory (bench/README.md).
execute_process(COMMAND git rev-parse HEAD WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                OUTPUT_VARIABLE LOB_GIT_SHA OUTPUT_STRIP_TRAILING_WHITESPACE
                RESULT_VARIABLE git_failed ERROR_QUIET)
execute_process(COMMAND git status --porcelain --untracked-files=no
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                OUTPUT_VARIABLE git_changes ERROR_QUIET)
if(git_failed OR NOT LOB_GIT_SHA)
  set(LOB_GIT_SHA unknown)
elseif(git_changes)
  string(APPEND LOB_GIT_SHA "-dirty")
endif()
# Replay report CLI (T11).
add_executable(lob_replay src/replay_main.cpp)
target_link_libraries(lob_replay PRIVATE lob_log)
target_compile_definitions(lob_replay PRIVATE LOB_GIT_SHA="${LOB_GIT_SHA}")
find_package(Threads REQUIRED)
# Matching thread (T15): ring -> lob::submit -> event log -> execution reports. The JSON log lines
# (T28) are here and not in lob_metrics, which links this library: the engine writes one too.
add_library(lob_engine STATIC src/engine/engine.cpp src/metrics/log.cpp)
target_link_libraries(lob_engine PUBLIC lob_gateway lob_log Threads::Threads)
# Observability (T28): the metrics text; fed by the report sink and engine::Stats.
add_library(lob_metrics STATIC src/metrics/metrics.cpp)
target_link_libraries(lob_metrics PUBLIC lob_engine)
# API edge (T17): routes, JSON and the read model, with no transport (part 2 adds the server).
# Matching, book and risk never link it (design-doc/02 2).
add_library(lob_api STATIC src/api/json.cpp src/api/feed.cpp src/api/event_tail.cpp
            src/api/replays.cpp src/api/api.cpp)
target_link_libraries(lob_api PUBLIC lob_metrics)
# The HTTP and WebSocket server (T17 part 2) around the API: parsers of bytes, then sockets.
add_library(lob_server STATIC src/server/http.cpp src/server/websocket.cpp src/server/server.cpp)
target_link_libraries(lob_server PUBLIC lob_api)
add_executable(lob_core src/main.cpp)
target_link_libraries(lob_core PRIVATE lob_server)
# Benchmark harness (T18): lob_bench is never run by ctest; test_bench runs it at a tiny N.
# The method fields come from here.
string(TOUPPER "${CMAKE_BUILD_TYPE}" build_type_upper)
string(STRIP "${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${build_type_upper}}" bench_flags)
if(LOB_SANITIZE)
  string(APPEND bench_flags " -fsanitize=${LOB_SANITIZE}")
endif()
# Book B's engine (T21): the same source with LOB_BOOK_B, which selects ArrayBook (engine.hpp).
# For the benchmark only: lob_core keeps Book A. Never link both engines into one program.
add_library(lob_engine_b STATIC src/engine/engine.cpp)
target_link_libraries(lob_engine_b PUBLIC lob_gateway lob_log Threads::Threads)
target_compile_definitions(lob_engine_b PUBLIC LOB_BOOK_B)
# lob_bench runs Book A and lob_bench_b runs Book B: same sources, same flags.
foreach(b "" _b)
  add_library(lob_bench_lib${b} STATIC bench/workload.cpp bench/bench.cpp)
  target_include_directories(lob_bench_lib${b} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(lob_bench_lib${b} PUBLIC lob_engine${b})
  target_compile_definitions(lob_bench_lib${b} PRIVATE
    "LOB_COMPILER=\"${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}\""
    "LOB_BUILD_TYPE=\"${CMAKE_BUILD_TYPE}\"" "LOB_FLAGS=\"${bench_flags}\""
    "LOB_GIT_SHA=\"${LOB_GIT_SHA}\"")
  add_executable(lob_bench${b} bench/main.cpp)
  target_link_libraries(lob_bench${b} PRIVATE lob_bench_lib${b})
endforeach()
enable_testing()
# New tests need no CMake edit: just add core/tests/test_<name>.cpp (ctest name <name>).
file(GLOB LOB_TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_*.cpp)
foreach(src ${LOB_TEST_SOURCES})
  get_filename_component(exe ${src} NAME_WE)
  string(REGEX REPLACE "^test_" "" name ${exe})
  add_executable(${exe} ${src})
  target_link_libraries(${exe} PRIVATE lob_gateway Threads::Threads)
  # The invariant checker (lob/invariants.hpp, T07) is on in tests only; off by default elsewhere.
  target_compile_definitions(${exe} PRIVATE LOB_INVARIANTS=1)
  add_test(NAME ${name} COMMAND ${exe})
  list(APPEND LOB_TEST_TARGETS ${exe})
endforeach()
# Fails test_array_book if an emptied side of Book B scans the band (emptied_side_is_not_scanned).
set_tests_properties(array_book PROPERTIES TIMEOUT 60)
target_link_libraries(test_event_log PRIVATE lob_log)
target_link_libraries(test_snapshot PRIVATE lob_log)
# T11 clause 2 runs the CLI; its report stays in the build directory as the artefact.
target_link_libraries(test_replay PRIVATE lob_log)
add_dependencies(test_replay lob_replay)
target_compile_definitions(test_replay PRIVATE LOB_REPLAY_EXE="$<TARGET_FILE:lob_replay>"
                           LOB_REPLAY_REPORT="${CMAKE_BINARY_DIR}/replay-report.json")
target_link_libraries(test_engine PRIVATE lob_engine)
target_link_libraries(test_metrics PRIVATE lob_metrics)
# The binary itself: metrics scrape, ops health check and log inspection (T28).
add_test(NAME metrics_scrape COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/metrics_scrape.sh
         $<TARGET_FILE_DIR:lob_core> ${CMAKE_CURRENT_SOURCE_DIR}/../ops)
target_link_libraries(test_api PRIVATE lob_api)
# The contract's examples are the test's cases (clause 1 of #17).
target_compile_definitions(test_api PRIVATE LOB_API_DOC="${CMAKE_CURRENT_SOURCE_DIR}/../docs/api.md")
target_link_libraries(test_http PRIVATE lob_server)
target_link_libraries(test_websocket PRIVATE lob_server)
target_link_libraries(test_server PRIVATE lob_server)
target_link_libraries(test_process PRIVATE lob_api)
add_dependencies(test_process lob_core)
target_compile_definitions(test_process PRIVATE LOB_CORE_EXE="$<TARGET_FILE:lob_core>")
# A lock or a thread that waits for ever must fail these, not hang the run.
set_tests_properties(api server process PROPERTIES TIMEOUT 300)
target_link_libraries(test_recovery PRIVATE lob_engine)
# T12: the runbook's scripted kill and restart, on the binaries of this build.
add_test(NAME crash_recovery_drill
         COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/../docs/runbooks/crash-recovery-drill.sh
                 $<TARGET_FILE_DIR:lob_core>)
set_tests_properties(crash_recovery_drill PROPERTIES TIMEOUT 300)
# The core and the Python service together: an order through both (T35), attacks on the order routes, and a part that is
# killed or stands still (T39). 77 is the exit code for "skipped".
foreach(t stack attacks failures)
  add_test(NAME ${t} COMMAND sh -c
           "command -v python3 >/dev/null || { echo 'skipped: no python3'; exit 77; }; exec python3 \"$0\" \"$1\""
           ${CMAKE_CURRENT_SOURCE_DIR}/../test_${t}.py $<TARGET_FILE:lob_core>)
  set_tests_properties(${t} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
endforeach()
target_link_libraries(test_bench PRIVATE lob_bench_lib)
# test_bench.cpp again, on Book B (T21): it must give the same pinned streams and counts.
add_executable(test_bench_b tests/test_bench.cpp)
target_link_libraries(test_bench_b PRIVATE lob_bench_lib_b)
add_test(NAME bench_b COMMAND test_bench_b)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  foreach(t lob_core lob_gateway lob_log lob_engine lob_metrics lob_api lob_server lob_replay
            lob_bench_lib lob_bench ${LOB_TEST_TARGETS} lob_engine_b lob_bench_lib_b lob_bench_b test_bench_b)
    target_compile_options(${t} PRIVATE -Wall -Wextra -Wpedantic)
  endforeach()
endif()
# Clause "no floating point in core headers": the audit must pass on core/include
# and must catch every float in the fixture (6 lines), with no false positives.
set(audit ${CMAKE_CURRENT_SOURCE_DIR}/tests/no_float_audit.sh)
add_test(NAME no_float_in_core_headers COMMAND sh ${audit} ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_test(NAME no_float_audit_catches_fixture
         COMMAND sh ${audit} ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/float_header)
set_tests_properties(no_float_audit_catches_fixture PROPERTIES
                     PASS_REGULAR_EXPRESSION "floating point found \\(6 lines\\)")
# Determinism (T11): core/include reads no clock, random source, environment or file. The audit
# must pass there and catch every violation in the fixture (10 lines), with no false positives.
set(det_audit ${CMAKE_CURRENT_SOURCE_DIR}/tests/determinism_audit.sh)
add_test(NAME core_reads_no_clock_random_env_or_files
         COMMAND sh ${det_audit} ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_test(NAME determinism_audit_catches_fixture
         COMMAND sh ${det_audit} ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/nondeterministic_header)
set_tests_properties(determinism_audit_catches_fixture PROPERTIES
                     PASS_REGULAR_EXPRESSION "nondeterminism found \\(10 lines\\)")
