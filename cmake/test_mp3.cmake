# Embeds an optional test MP3 (cache variable MP3PW_TEST_MP3 = path) into the firmware flash image.
# Generates <build>/test_mp3.S with .incbin (symbols mp3pw_test_mp3_start / mp3pw_test_mp3_end) and sets
# MP3PW_TEST_MP3_SOURCES / MP3PW_TEST_MP3_DEFS for the target. Never commit the MP3 file.

set(MP3PW_TEST_MP3 "" CACHE FILEPATH "Test MP3 embedded into the firmware (never committed)")
set(MP3PW_TEST_MP3_SOURCES "")
set(MP3PW_TEST_MP3_DEFS MP3PW_HAS_TEST_MP3=0)

# Flash budget: the last 4 KB sector holds the configuration (see flash_cfg.c)
math(EXPR MP3PW_FLASH_LIMIT "${PICO_FLASH_SIZE_BYTES} - 4096")

if(MP3PW_TEST_MP3)
    get_filename_component(MP3PW_TEST_MP3_ABS "${MP3PW_TEST_MP3}" ABSOLUTE)
    if(NOT EXISTS "${MP3PW_TEST_MP3_ABS}")
        message(FATAL_ERROR "MP3PW_TEST_MP3: file not found: ${MP3PW_TEST_MP3_ABS}")
    endif()
    file(SIZE "${MP3PW_TEST_MP3_ABS}" MP3PW_TEST_MP3_SIZE)
    if(MP3PW_TEST_MP3_SIZE GREATER ${MP3PW_FLASH_LIMIT})
        message(FATAL_ERROR "MP3PW_TEST_MP3 is ${MP3PW_TEST_MP3_SIZE} bytes, larger than the flash budget "
                            "${MP3PW_FLASH_LIMIT} (PICO_FLASH_SIZE_BYTES - 4096)")
    endif()
    set(MP3PW_TEST_MP3_ASM "${CMAKE_CURRENT_BINARY_DIR}/test_mp3.S")
    file(GENERATE OUTPUT "${MP3PW_TEST_MP3_ASM}" CONTENT
"    .section .rodata.mp3pw_test_mp3, \"a\"
    .balign 4
    .global mp3pw_test_mp3_start
    .global mp3pw_test_mp3_end
mp3pw_test_mp3_start:
    .incbin \"${MP3PW_TEST_MP3_ABS}\"
mp3pw_test_mp3_end:
    .balign 4
")
    set_source_files_properties("${MP3PW_TEST_MP3_ASM}" PROPERTIES GENERATED TRUE OBJECT_DEPENDS "${MP3PW_TEST_MP3_ABS}")
    set(MP3PW_TEST_MP3_SOURCES "${MP3PW_TEST_MP3_ASM}")
    set(MP3PW_TEST_MP3_DEFS MP3PW_HAS_TEST_MP3=1)
endif()
