# Post-build check (cmake -P): the firmware image (incl. embedded test MP3) must leave the config sector free.
# Arguments: -DBIN=<file> -DLIMIT=<bytes>
file(SIZE "${BIN}" bin_size)
if(bin_size GREATER ${LIMIT})
    message(FATAL_ERROR "Firmware image is ${bin_size} bytes, exceeds the flash budget ${LIMIT} "
                        "(PICO_FLASH_SIZE_BYTES - 4096 for the config sector). Use a smaller MP3PW_TEST_MP3.")
endif()
