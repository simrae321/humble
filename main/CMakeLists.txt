# The firmware; the core (../core) is shared with the PC tool and tests.
idf_component_register(
    SRCS "main.c" "board.c" "lv_mem_psram.c" "sd.c" "audio_out.c" "ui.c" "ui_kit.c" "player.c" "fm.c" "patches.c" "usb_core.c" "mic.c" "mic_core.c" "notes_edit.c"
         "../core/hum.c" "../core/wav.c" "../core/demo.c"
    INCLUDE_DIRS "." "../core"
)

# LVGL calls the PSRAM memory functions in lv_mem_psram.c, but it is linked after
# this component, so make sure the linker keeps them.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u lv_malloc_core")
