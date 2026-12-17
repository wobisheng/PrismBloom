#include "aquarium.h"
#include "community.h"
#include "control.h"
#include "display.h"
#include "ota.h"
#include "studio.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

enum {
    BUTTON_FEED = 1,
    BUTTON_NEXT_PLANTS = 2,
    BUTTON_SAMPLE_US = 8000,
    BUTTON_DEBOUNCE_US = 24000,
    BUTTON_LONG_PRESS_US = 800000,
    FRAME_RATE = AQUARIUM_FRAME_RATE,
};

static const char *TAG = "neon_aquarium";

static void poll_boot_button(void *arg)
{
    static bool raw_pressed;
    static bool pressed;
    static bool long_press;
    static int64_t raw_changed_at;
    static int64_t pressed_at;

    const TaskHandle_t aquarium_task = arg;
    const bool sample = gpio_get_level(DISPLAY_BOOT_GPIO) == 0;
    const int64_t now = esp_timer_get_time();
    if (sample != raw_pressed) {
        raw_pressed = sample;
        raw_changed_at = now;
    }
    if (raw_pressed != pressed && now - raw_changed_at >= BUTTON_DEBOUNCE_US) {
        pressed = raw_pressed;
        if (pressed) {
            pressed_at = raw_changed_at;
            long_press = false;
        } else if (!long_press) {
            const uint32_t event =
                raw_changed_at - pressed_at >= BUTTON_LONG_PRESS_US ? BUTTON_NEXT_PLANTS : BUTTON_FEED;
            xTaskNotify(aquarium_task, event, eSetBits);
        }
    }
    if (pressed && raw_pressed && !long_press && now - pressed_at >= BUTTON_LONG_PRESS_US) {
        long_press = true;
        xTaskNotify(aquarium_task, BUTTON_NEXT_PLANTS, eSetBits);
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(display_init());
    const gpio_config_t boot_gpio = {
        .pin_bit_mask = 1ULL << DISPLAY_BOOT_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&boot_gpio));

    aquarium_init(esp_random());
    const esp_err_t control_result = control_start();
    if (control_result != ESP_OK) {
        ESP_LOGW(TAG, "Wi-Fi control unavailable: %s", esp_err_to_name(control_result));
        firmware_ota_control_failed();
    }
    community_start();

    const esp_timer_create_args_t button_args = {
        .callback = poll_boot_button,
        .arg = xTaskGetCurrentTaskHandle(),
        .name = "aquarium_boot",
    };
    esp_timer_handle_t button_timer;
    ESP_ERROR_CHECK(esp_timer_create(&button_args, &button_timer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(button_timer, BUTTON_SAMPLE_US));

    ESP_LOGI(TAG, "棱镜万花 | BOOT: tap to feed, hold to change plants");

    static aquarium_sprite_t sprites[AQUARIUM_ASSET_SLOTS];
    uint32_t sprite_revision = 0;
    int64_t calibration_end = 0;
    uint8_t brightness = 0;
    TickType_t last_wake = xTaskGetTickCount();
    unsigned tick_remainder = 0;
    int64_t report_start = esp_timer_get_time();
    unsigned frames = 0;
    unsigned startup_frames = 0;
    uint8_t cycle_scene = SCENE_AQUARIUM;
    int64_t cycle_start = 0;
    while (true) {
        uint32_t event = 0;
        xTaskNotifyWait(0, UINT32_MAX, &event, 0);
        if (event & BUTTON_NEXT_PLANTS)
            control_next_plants();

        aquarium_settings_t settings;
        fireworks_settings_t fireworks;
        landscape_settings_t landscapes[LANDSCAPE_COUNT];
        uint8_t clouds_hidden, day_cycle;
        display_offset_t offset;
        control_actions_t actions;
        const bool sprites_changed =
            control_snapshot(&settings, sprites, &sprite_revision, &actions, &fireworks, landscapes,
                             &clouds_hidden, &day_cycle, &offset);
        studio_frame(&settings, sprites, sprites_changed);
        community_set_active(settings.scene == SCENE_COMMUNITY);
        if (actions.feed || (event & BUTTON_FEED)) {
            const int x = actions.feed ? actions.x : AQUARIUM_WIDTH / 2;
            const int y = actions.feed ? actions.y : 20;
            aquarium_feed(x, y);
        }
        if (actions.burst)
            aquarium_bubble_burst();
        if (actions.calibrate)
            calibration_end = esp_timer_get_time() + 5000000;
        for (unsigned i = 0; i < actions.play_count; ++i) {
            const uint8_t *action = actions.play[i];
            aquarium_play(action, actions.play_size[i]);
        }

        aquarium_step(&settings);
        fireworks_step(&fireworks, settings.scene == SCENE_FIREWORKS);
        landscape_step(settings.scene, landscapes);
        const int64_t frame_time = esp_timer_get_time();
        const uint8_t next_cycle_scene =
            day_cycle & aquarium_sky_scene_bit(settings.scene) ? settings.scene : SCENE_AQUARIUM;
        if (cycle_scene != next_cycle_scene) {
            cycle_scene = next_cycle_scene;
            cycle_start = frame_time;
        }
        const int cycle_ms =
            cycle_scene == SCENE_AQUARIUM ? -1 : (frame_time - cycle_start) / 1000 % DAY_CYCLE_MS;
        const bool calibrating = frame_time < calibration_end;
        const bool flip_x = settings.rotate != settings.mirror;
        aquarium_row_t *frame =
            aquarium_render(&settings, calibrating, clouds_hidden, cycle_ms, studio_paint);
        ESP_ERROR_CHECK(display_present(frame, flip_x, settings.rotate != 0, offset.live));
        if (brightness != settings.brightness) {
            brightness = settings.brightness;
            const esp_err_t backlight_result = display_set_backlight(brightness);
            if (backlight_result == ESP_OK) {
                ESP_LOGI(TAG, "LCD backlight set to %u%%", brightness);
            } else {
                ESP_LOGE(TAG, "LCD backlight update failed: %s", esp_err_to_name(backlight_result));
            }
        }
        if (startup_frames < FRAME_RATE * 2 && ++startup_frames == FRAME_RATE * 2) {
            firmware_ota_screen_ready();
        }

        ++frames;
        const int64_t now = esp_timer_get_time();
        if (now - report_start >= 8000000) {
            const unsigned fps_tenths = (unsigned)(frames * 10000000ULL / (now - report_start));
            ESP_LOGI(TAG, "%u.%u FPS", fps_tenths / 10, fps_tenths % 10);
            frames = 0;
            report_start = now;
        }

        TickType_t interval = configTICK_RATE_HZ / FRAME_RATE;
        tick_remainder += configTICK_RATE_HZ % FRAME_RATE;
        if (tick_remainder >= FRAME_RATE) {
            tick_remainder -= FRAME_RATE;
            ++interval;
        }
        if (xTaskDelayUntil(&last_wake, interval) == pdFALSE) {
            vTaskDelay(1);
            last_wake = xTaskGetTickCount();
        }
    }
}
