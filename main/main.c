/*
 * Humble: humming to notes, on the ESP32-P4 7" board (Waveshare ESP32-P4-WIFI6-Touch-LCD-7B).
 *
 *   the USB microphone (mic.c, mic_core.c) /
 *   the demo tune / a WAV on the card ──> core/hum.c (pitch, notes, tuning, key, grid) ──> ui (piano roll)
 *                                                                                    └──> player ──> audio_out
 *
 * The screen, the card and the sound output come from Sienna 16 (board.c, sd.c, audio_out.c), as does
 * the built-in sound (Sienna's FM engine, fm.c, and its built-in sounds, patches.c).
 */
#include "esp_log.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "nvs_flash.h"
#include "board.h"
#include "player.h"
#include "audio_out.h"
#include "ui.h"
#include "mic.h"

static const char *TAG = "humble";

static void ram_note(const char *when)
{
    ESP_LOGI(TAG, "internal RAM %s: %u KB free, largest DMA block %u KB; PSRAM %u KB free", when,
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
}

void app_main(void)
{
    ESP_LOGI(TAG, "Humble %s", esp_app_get_description()->version);
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    ram_note("at start");
    lv_display_t *disp = board_display_start();
    if (!disp) ESP_LOGE(TAG, "the screen didn't start");
    player_init(AUDIO_RATE);
    if (disp && ui_lock(-1)) {
        ui_start();
        ui_unlock();
        board_brightness(100);
    }
    if (!audio_out_start()) ESP_LOGE(TAG, "no sound output");
    mic_start();                                        /* the USB port: a microphone, whenever one is plugged in */
    ram_note("all started");
}
