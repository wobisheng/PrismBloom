#include "display.h"
#include "studio.h"

#include <string.h>
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

enum {
    LCD_SCLK = 7,
    LCD_MOSI = 6,
    SD_MISO = 5,
    LCD_CS = 14,
    LCD_DC = 15,
    LCD_RESET = 21,
    LCD_BL = 22,
    LCD_WIDTH = AQUARIUM_WIDTH * 2,
    LCD_HEIGHT = AQUARIUM_HEIGHT * 2,
    STRIP_ROWS = 16,
    STRIP_BYTES = LCD_WIDTH * STRIP_ROWS * sizeof(uint16_t),
};

static const char *TAG = "display";
static esp_lcd_panel_handle_t panel;
static StaticSemaphore_t transfer_storage;
static SemaphoreHandle_t transfer_done;
static uint32_t *strips[2];

// Panel register values from the Waveshare ESP32-C6-LCD-1.3 example.
static const struct {
    uint8_t address;
    uint8_t size;
    uint8_t data[14];
} panel_settings[] = {
    {0xB0, 2, {0x00, 0xE8}},
    {0xB2, 5, {0x0C, 0x0C, 0x00, 0x33, 0x33}},
    {0xB7, 1, {0x75}},
    {0xBB, 1, {0x1A}},
    {0xC0, 1, {0x80}},
    {0xC2, 2, {0x01, 0xFF}},
    {0xC3, 1, {0x13}},
    {0xC4, 1, {0x20}},
    {0xC6, 1, {0x0F}},
    {0xD0, 2, {0xA4, 0xA1}},
    {0xE0, 14, {0xD0, 0x0D, 0x14, 0x0D, 0x0D, 0x09, 0x38, 0x44, 0x4E, 0x3A, 0x17, 0x18, 0x2F, 0x30}},
    {0xE1, 14, {0xD0, 0x09, 0x0F, 0x08, 0x07, 0x14, 0x37, 0x44, 0x4D, 0x38, 0x15, 0x16, 0x2C, 0x2E}},
};

static bool on_transfer_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *event, void *arg)
{
    BaseType_t wake = pdFALSE;
    xSemaphoreGiveFromISR(arg, &wake);
    return wake == pdTRUE;
}

esp_err_t display_init(void)
{
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 20000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    const ledc_channel_config_t light = {
        .gpio_num = LCD_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "backlight timer");
    ESP_RETURN_ON_ERROR(ledc_channel_config(&light), TAG, "backlight channel");

    transfer_done = xSemaphoreCreateBinaryStatic(&transfer_storage);
    for (unsigned i = 0; i < 2; ++i) {
        strips[i] = heap_caps_malloc(STRIP_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
        ESP_RETURN_ON_FALSE(strips[i], ESP_ERR_NO_MEM, TAG, "DMA strip allocation");
    }

    const spi_bus_config_t bus = {
        .sclk_io_num = LCD_SCLK,
        .mosi_io_num = LCD_MOSI,
        .miso_io_num = SD_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = STRIP_BYTES,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO), TAG, "SPI bus");
    // Both chip selects must be high before switching the card to SPI mode.
    ESP_RETURN_ON_ERROR(gpio_set_level(LCD_CS, 1), TAG, "LCD chip select");
    ESP_RETURN_ON_ERROR(gpio_set_direction(LCD_CS, GPIO_MODE_OUTPUT), TAG, "LCD chip select");
    const esp_err_t mount_result = studio_mount();
    if (mount_result != ESP_OK)
        ESP_LOGI(TAG, "TF card unavailable: %s", esp_err_to_name(mount_result));

    const esp_lcd_panel_io_spi_config_t bus_io = {
        .cs_gpio_num = LCD_CS,
        .dc_gpio_num = LCD_DC,
        .spi_mode = 0,
        .pclk_hz = 12000000,
        .trans_queue_depth = 1,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .on_color_trans_done = on_transfer_done,
        .user_ctx = transfer_done,
    };
    esp_lcd_panel_io_handle_t io;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi(SPI2_HOST, &bus_io, &io), TAG, "LCD SPI IO");

    const esp_lcd_panel_dev_config_t device = {
        .reset_gpio_num = LCD_RESET,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
        .data_endian = LCD_RGB_DATA_ENDIAN_LITTLE,
        .bits_per_pixel = 16,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7789(io, &device, &panel), TAG, "ST7789 driver");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(panel), TAG, "LCD reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(panel), TAG, "LCD initialization");
    for (unsigned i = 0; i < sizeof(panel_settings) / sizeof(*panel_settings); ++i) {
        ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_param(io, panel_settings[i].address, panel_settings[i].data,
                                                      panel_settings[i].size),
                            TAG, "module register 0x%02x", panel_settings[i].address);
    }
    ESP_RETURN_ON_ERROR(esp_lcd_panel_invert_color(panel, true), TAG, "LCD color inversion");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_mirror(panel, true, false), TAG, "LCD orientation");
    return esp_lcd_panel_disp_on_off(panel, true);
}

static void expand_rows(uint32_t *dst, const aquarium_row_t *src, int y, int rows, bool flip_x, bool flip_y,
                        int offset)
{
    int previous = -1;
    for (int row = 0; row < rows; ++row) {
        // Shift in scene coordinates so up follows the calibrated viewing direction.
        const int panel_y = y + row;
        const int scene_y = (flip_y ? LCD_HEIGHT - 1 - panel_y : panel_y) + offset;
        if (scene_y < 0 || scene_y >= LCD_HEIGHT) {
            memset(dst, 0, AQUARIUM_WIDTH * sizeof(*dst));
            previous = -1;
        } else {
            const int source_y = scene_y / 2;
            if (source_y == previous) {
                memcpy(dst, dst - AQUARIUM_WIDTH, AQUARIUM_WIDTH * sizeof(*dst));
            } else {
                const uint16_t *source = src[source_y];
                for (int x = 0; x < AQUARIUM_WIDTH; ++x) {
                    const uint32_t pixel = source[flip_x ? AQUARIUM_WIDTH - 1 - x : x];
                    dst[x] = pixel | (pixel << 16);
                }
            }
            previous = source_y;
        }
        dst += AQUARIUM_WIDTH;
    }
}

esp_err_t display_present(const aquarium_row_t *pixels, bool flip_x, bool flip_y, int offset)
{
    unsigned buffer = 0;
    for (int y = 0; y < LCD_HEIGHT; y += STRIP_ROWS) {
        const int rows = LCD_HEIGHT - y < STRIP_ROWS ? LCD_HEIGHT - y : STRIP_ROWS;
        expand_rows(strips[buffer], pixels, y, rows, flip_x, flip_y, offset);
        if (y != 0 && xSemaphoreTake(transfer_done, pdMS_TO_TICKS(250)) != pdTRUE) {
            return ESP_ERR_TIMEOUT;
        }
        ESP_RETURN_ON_ERROR(esp_lcd_panel_draw_bitmap(panel, 0, y, LCD_WIDTH, y + rows, strips[buffer]), TAG,
                            "LCD strip transfer");
        buffer ^= 1;
    }
    return xSemaphoreTake(transfer_done, pdMS_TO_TICKS(250)) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t display_set_backlight(uint8_t percent)
{
    if (percent == 100)
        return ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 1);
    const uint32_t duty = 1023U * percent / 100;
    // The aquarium task is the sole writer and does not use hardware fading.
    ESP_RETURN_ON_ERROR(ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty), TAG, "set backlight duty");
    return ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}
