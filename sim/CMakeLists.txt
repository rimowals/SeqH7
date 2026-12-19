cmake_minimum_required(VERSION 3.20)
project(SeqH7Sim C)

# Windows simulator of the board. core/ and app/ are the very same files
# that go into the STM32 Appli project; only sim/main.c replaces port_stm32/.
set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(SHARED_SRC
    ${ROOT}/core/src/seq_engine.c
    ${ROOT}/core/src/seq_model.c
    ${ROOT}/core/src/ctl_map.c
    ${ROOT}/core/src/midi_out.c
    ${ROOT}/core/src/demo_pattern.c
    ${ROOT}/core/src/ins.c
    ${ROOT}/app/app.c
)

add_executable(seqsim WIN32 main.c ${SHARED_SRC})
target_include_directories(seqsim PRIVATE ${ROOT}/core/inc ${ROOT}/app)
target_link_libraries(seqsim PRIVATE winmm gdi32 user32)
set_property(TARGET seqsim PROPERTY C_STANDARD 11)

if(MSVC)
    target_compile_options(seqsim PRIVATE /W4 /wd4201 /utf-8)
    target_compile_definitions(seqsim PRIVATE _CRT_SECURE_NO_WARNINGS)
    set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT seqsim)
else()
    target_compile_options(seqsim PRIVATE -Wall -Wextra)
endif()

# Core tests (same as test/host_test.c on Linux): ctest -C Release
enable_testing()
add_executable(host_test ${ROOT}/test/host_test.c
    ${ROOT}/core/src/seq_engine.c ${ROOT}/core/src/seq_model.c ${ROOT}/core/src/midi_out.c ${ROOT}/core/src/demo_pattern.c ${ROOT}/core/src/ctl_map.c)
target_include_directories(host_test PRIVATE ${ROOT}/core/inc)
if(MSVC)
    target_compile_definitions(host_test PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME core COMMAND host_test)

# .ins reader: tests (run in test/, they read test/data/sample.ins) and a dump tool
add_executable(ins_test ${ROOT}/test/ins_test.c ${ROOT}/core/src/ins.c)
target_include_directories(ins_test PRIVATE ${ROOT}/core/inc)
add_test(NAME ins COMMAND ins_test WORKING_DIRECTORY ${ROOT}/test)

add_executable(ins_dump ${ROOT}/tools/ins_dump.c ${ROOT}/core/src/ins.c)
target_include_directories(ins_dump PRIVATE ${ROOT}/core/inc)

if(MSVC)
    target_compile_definitions(ins_test PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_definitions(ins_dump PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
