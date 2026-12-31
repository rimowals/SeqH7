cmake_minimum_required(VERSION 3.20)
project(SeqH7Sim C)

# Windows simulator of the board. core/ and app/ are the very same files
# that go into the STM32 Appli project; only sim/main.c replaces port_stm32/.
set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(SHARED_SRC
    ${ROOT}/core/src/seq_engine.c
    ${ROOT}/core/src/seq_model.c
    ${ROOT}/core/src/harmony.c
    ${ROOT}/core/src/ctl_map.c
    ${ROOT}/core/src/midi_out.c
    ${ROOT}/core/src/midi_route.c
    ${ROOT}/core/src/demo_pattern.c
    ${ROOT}/core/src/ins.c
    ${ROOT}/core/src/project.c
    ${ROOT}/core/src/song_edit.c
    ${ROOT}/core/src/smf.c
    ${ROOT}/core/src/sty.c
    ${ROOT}/core/src/clip_job.c
    ${ROOT}/core/src/seq_record.c
    ${ROOT}/core/src/midi_in.c
    ${ROOT}/app/projects.c
    ${ROOT}/app/import.c
    ${ROOT}/app/app.c
    ${ROOT}/app/sections.c
    ${ROOT}/app/parts.c
    ${ROOT}/app/mixer.c
    ${ROOT}/app/hands.c
    ${ROOT}/app/inputs.c
    ${ROOT}/app/metronome.c
    ${ROOT}/app/harms.c
    ${ROOT}/app/song.c
    ${ROOT}/app/tracks.c
    ${ROOT}/app/control.c
    ${ROOT}/app/chords.c
    ${ROOT}/app/encoder.c
    ${ROOT}/app/mapping.c
    ${ROOT}/app/usb_in.c
    ${ROOT}/app/usb_out.c
    ${ROOT}/app/devices.c
    ${ROOT}/app/typing.c
    ${ROOT}/app/pattern.c
    ${ROOT}/app/sounds.c
    ${ROOT}/app/ins_data.c
    ${ROOT}/app/ui.c
    ${ROOT}/app/gfx.c
    ${ROOT}/app/splash.c
    ${ROOT}/app/splash_data.c
    ${ROOT}/app/version.c
    ${ROOT}/app/touch.c
    ${ROOT}/app/ui_font_data.c
)

add_executable(seqsim WIN32 main.c mock_song.c storage_win.c ${SHARED_SRC})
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
    ${ROOT}/core/src/seq_engine.c ${ROOT}/core/src/seq_model.c ${ROOT}/core/src/midi_out.c ${ROOT}/core/src/midi_route.c ${ROOT}/core/src/demo_pattern.c ${ROOT}/core/src/ctl_map.c
    ${ROOT}/core/src/project.c ${ROOT}/core/src/song_edit.c ${ROOT}/core/src/seq_record.c ${ROOT}/core/src/midi_in.c ${ROOT}/core/src/clip_job.c ${ROOT}/core/src/harmony.c)
target_include_directories(host_test PRIVATE ${ROOT}/core/inc)
if(MSVC)
    target_compile_definitions(host_test PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME core COMMAND host_test)

# chords and how patterns follow them
add_executable(harmony_test ${ROOT}/test/harmony_test.c ${ROOT}/core/src/harmony.c)
target_include_directories(harmony_test PRIVATE ${ROOT}/core/inc)
if(MSVC)
    target_compile_options(harmony_test PRIVATE /W4 /utf-8)
    target_compile_definitions(harmony_test PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME harmony COMMAND harmony_test)

# MIDI files as projects; smf_test FILE.mid... also plays these and compares
add_executable(smf_test ${ROOT}/test/smf_test.c
    ${ROOT}/core/src/smf.c ${ROOT}/core/src/seq_engine.c ${ROOT}/core/src/seq_model.c ${ROOT}/core/src/midi_out.c ${ROOT}/core/src/midi_route.c
    ${ROOT}/core/src/project.c ${ROOT}/core/src/harmony.c)
target_include_directories(smf_test PRIVATE ${ROOT}/core/inc)
if(MSVC)
    target_compile_options(smf_test PRIVATE /W4 /utf-8)
    target_compile_definitions(smf_test PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME smf COMMAND smf_test)

# Yamaha styles; sty_test FILE.sty... tells about these and plays them
add_executable(sty_test ${ROOT}/test/sty_test.c ${ROOT}/core/src/sty.c
    ${ROOT}/core/src/smf.c ${ROOT}/core/src/seq_engine.c ${ROOT}/core/src/seq_model.c ${ROOT}/core/src/midi_out.c ${ROOT}/core/src/midi_route.c
    ${ROOT}/core/src/project.c ${ROOT}/core/src/harmony.c)
target_include_directories(sty_test PRIVATE ${ROOT}/core/inc)
if(MSVC)
    target_compile_options(sty_test PRIVATE /W4 /utf-8)
    target_compile_definitions(sty_test PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME sty COMMAND sty_test)

# Screen and controls without a window: app/ with a fake board, two frame buffers.
# ui_test --bmp DIR also saves the screens as BMP files.
add_executable(ui_test ${ROOT}/test/ui_test.c mock_song.c ${SHARED_SRC})
target_include_directories(ui_test PRIVATE ${ROOT}/core/inc ${ROOT}/app ${CMAKE_CURRENT_SOURCE_DIR})
set_property(TARGET ui_test PROPERTY C_STANDARD 11)
if(MSVC)
    target_compile_options(ui_test PRIVATE /W4 /wd4201 /utf-8)
    target_compile_definitions(ui_test PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME ui COMMAND ui_test)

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

if (MSVC)
# the USB host driver on a model of the USB core; tusb_config.h of the board is not used (empty one here)
file(WRITE "${CMAKE_BINARY_DIR}/usb_test/tusb_config.h" "/* see usb_driver_test.c */\n")
add_executable(usb_driver_test ../test/usb_driver_test.c)
target_include_directories(usb_driver_test PRIVATE ../lib/tinyusb/src ../lib/tinyusb/src/portable/synopsys/dwc2 "${CMAKE_BINARY_DIR}/usb_test")
target_compile_options(usb_driver_test PRIVATE /std:c11 /Zc:preprocessor /W1 /wd5312 /wd4305 /wd4133 /wd4244)
add_test(NAME usb_driver COMMAND usb_driver_test)
add_executable(usb_enum_test ../test/usb_enum_test.c)
target_include_directories(usb_enum_test PRIVATE ../lib/tinyusb/src "${CMAKE_BINARY_DIR}/usb_test")
target_compile_options(usb_enum_test PRIVATE /std:c11 /Zc:preprocessor /W1 /wd5312 /wd4305 /wd4133 /wd4244)
add_test(NAME usb_enum COMMAND usb_enum_test)
endif()
