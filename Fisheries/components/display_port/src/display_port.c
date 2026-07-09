#include "display_port.h"

#include <stdbool.h>
#include <stdint.h>

#include "app_core.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_io_spi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"

static const char *TAG = "display_port";

#define PIN_LCD_BL GPIO_NUM_5
#define PIN_LCD_RST GPIO_NUM_39
#define PIN_LCD_SCK GPIO_NUM_40
#define PIN_LCD_DC GPIO_NUM_41
#define PIN_LCD_CS GPIO_NUM_42
#define PIN_LCD_MOSI GPIO_NUM_45
#define PIN_LCD_MISO GPIO_NUM_46

#define PIN_TP_SDA GPIO_NUM_1
#define PIN_TP_RST GPIO_NUM_2
#define PIN_TP_SCL GPIO_NUM_3
#define PIN_TP_INT GPIO_NUM_4

#define LCD_HOST SPI3_HOST
#define TOUCH_I2C_PORT I2C_NUM_1
#define TOUCH_I2C_ADDR 0x58
#define TOUCH_I2C_TIMEOUT_MS 1000
#define DRAW_BUF_ROWS 40

#define CST3530_END_READ_REG 0xD00002AB
#define CST3530_DATA_REG 0xD0070000
#define CST3530_COORD_NEXT_REG 0xD0070900
#define CST3530_MAX_POINTS 5

static esp_lcd_panel_handle_t s_panel;
static i2c_master_bus_handle_t s_touch_bus;
static i2c_master_dev_handle_t s_touch_dev;
static bool s_touch_ready;
static lv_disp_draw_buf_t s_draw_buf;
static lv_color_t *s_buf1;
static lv_color_t *s_buf2;
static esp_timer_handle_t s_tick_timer;
static int64_t s_last_touch_log_us;

typedef struct {
    uint16_t x[CST3530_MAX_POINTS];
    uint16_t y[CST3530_MAX_POINTS];
    uint16_t strength[CST3530_MAX_POINTS];
    uint8_t count;
} touch_points_t;

static uint16_t clamp_coord(uint16_t value, uint16_t max)
{
    return value >= max ? (uint16_t)(max - 1) : value;
}

static void map_touch_to_lvgl(uint16_t raw_x, uint16_t raw_y, lv_point_t *point)
{
    uint16_t mapped_x = clamp_coord(raw_y, DISPLAY_PORT_H_RES);
    point->x = (lv_coord_t)(DISPLAY_PORT_H_RES - 1 - mapped_x);
    point->y = clamp_coord(raw_x, DISPLAY_PORT_V_RES);
}

static inline void cst3530_pack_reg(uint32_t reg, uint8_t out[4])
{
    out[0] = (uint8_t)((reg >> 24) & 0xFF);
    out[1] = (uint8_t)((reg >> 16) & 0xFF);
    out[2] = (uint8_t)((reg >> 8) & 0xFF);
    out[3] = (uint8_t)(reg & 0xFF);
}

static esp_err_t cst3530_write_cmd(i2c_master_dev_handle_t dev, uint32_t reg)
{
    uint8_t tx[4];
    cst3530_pack_reg(reg, tx);
    return i2c_master_transmit(dev, tx, sizeof(tx), TOUCH_I2C_TIMEOUT_MS);
}

static esp_err_t cst3530_read_reg(i2c_master_dev_handle_t dev, uint32_t reg, uint8_t *data, size_t len)
{
    uint8_t tx[4];
    cst3530_pack_reg(reg, tx);
    return i2c_master_transmit_receive(dev, tx, sizeof(tx), data, len, TOUCH_I2C_TIMEOUT_MS);
}

static void scan_touch_bus(void)
{
    bool found = false;
    for (uint16_t addr = 0x08; addr < 0x78; addr++) {
        if (i2c_master_probe(s_touch_bus, addr, 50) == ESP_OK) {
            ESP_LOGI(TAG, "touch i2c found addr=0x%02X", addr);
            found = true;
        }
    }
    if (!found) {
        ESP_LOGW(TAG, "touch i2c scan found no devices on GPIO%d/GPIO%d", PIN_TP_SDA, PIN_TP_SCL);
    }
}

static esp_err_t cst3530_read_points(i2c_master_dev_handle_t dev, touch_points_t *points)
{
    uint8_t buf[9 + (CST3530_MAX_POINTS - 1) * 5] = {0};
    ESP_RETURN_ON_FALSE(points != NULL, ESP_ERR_INVALID_ARG, TAG, "touch points is null");
    points->count = 0;

    ESP_RETURN_ON_ERROR(cst3530_read_reg(dev, CST3530_DATA_REG, buf, 9), TAG, "touch read first point failed");

    uint8_t touch_cnt = buf[3] & 0x0F;
    if (touch_cnt == 0 || (buf[8] & 0xF0) == 0x00) {
        return cst3530_write_cmd(dev, CST3530_END_READ_REG);
    }

    if (touch_cnt > CST3530_MAX_POINTS) {
        touch_cnt = CST3530_MAX_POINTS;
    }

    if (touch_cnt > 1) {
        ESP_RETURN_ON_ERROR(cst3530_read_reg(dev, CST3530_COORD_NEXT_REG, &buf[9], (touch_cnt - 1) * 5),
                            TAG,
                            "touch read next points failed");
    }

    ESP_RETURN_ON_ERROR(cst3530_write_cmd(dev, CST3530_END_READ_REG), TAG, "touch end read failed");

    for (uint8_t i = 0; i < touch_cnt; i++) {
        const uint8_t base = i * 5;
        points->x[i] = (uint16_t)(((buf[base + 7] & 0x0F) << 8) | buf[base + 4]);
        points->y[i] = (uint16_t)(((buf[base + 7] & 0xF0) << 4) | buf[base + 5]);
        points->strength[i] = buf[base + 6];
    }
    points->count = touch_cnt;
    return ESP_OK;
}

static void lv_tick_cb(void *arg)
{
    (void)arg;
    lv_tick_inc(2);
}

static void flush_cb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_map)
{
    (void)drv;
    if (s_panel == NULL) {
        lv_disp_flush_ready(drv);
        return;
    }

    esp_err_t err = esp_lcd_panel_draw_bitmap(s_panel,
                                              area->x1,
                                              area->y1,
                                              area->x2 + 1,
                                              area->y2 + 1,
                                              color_map);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "flush failed: %s", esp_err_to_name(err));
    }
    lv_disp_flush_ready(drv);
}

static void touch_cb(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    i2c_master_dev_handle_t touch_dev = (i2c_master_dev_handle_t)drv->user_data;
    if (!s_touch_ready || touch_dev == NULL) {
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }

    touch_points_t points = {0};
    esp_err_t err = cst3530_read_points(touch_dev, &points);
    if (err == ESP_OK && points.count > 0) {
        map_touch_to_lvgl(points.x[0], points.y[0], &data->point);
        data->state = LV_INDEV_STATE_PRESSED;
        int64_t now_us = esp_timer_get_time();
        if (now_us - s_last_touch_log_us > 100000) {
            s_last_touch_log_us = now_us;
            ESP_LOGI(TAG, "touch raw=%u,%u mapped=%d,%d count=%u strength=%u",
                     points.x[0],
                     points.y[0],
                     data->point.x,
                     data->point.y,
                     points.count,
                     points.strength[0]);
        }
    } else {
        if (err != ESP_OK) {
            ESP_LOGD(TAG, "touch read failed: %s", esp_err_to_name(err));
        }
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

void display_port_set_backlight(bool on)
{
    gpio_set_level(PIN_LCD_BL, on ? 1 : 0);
}

static esp_err_t init_lcd(void)
{
    gpio_config_t backlight_config = {
        .pin_bit_mask = 1ULL << PIN_LCD_BL,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&backlight_config), TAG, "backlight gpio config failed");
    display_port_set_backlight(true);

    spi_bus_config_t bus_config = {
        .sclk_io_num = PIN_LCD_SCK,
        .mosi_io_num = PIN_LCD_MOSI,
        .miso_io_num = PIN_LCD_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = DISPLAY_PORT_H_RES * DRAW_BUF_ROWS * sizeof(lv_color_t),
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(LCD_HOST, &bus_config, SPI_DMA_CH_AUTO), TAG, "spi bus init failed");

    esp_lcd_panel_io_handle_t io_handle = NULL;
    esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = PIN_LCD_DC,
        .cs_gpio_num = PIN_LCD_CS,
        .pclk_hz = 40000000,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 10,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io_config, &io_handle),
                        TAG,
                        "panel io failed");

    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = PIN_LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .data_endian = LCD_RGB_DATA_ENDIAN_LITTLE,
        .bits_per_pixel = 16,
        .flags = {
            .reset_active_high = false,
        },
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7789(io_handle, &panel_config, &s_panel), TAG, "panel init failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "panel reset failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "panel init sequence failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_invert_color(s_panel, true), TAG, "panel invert failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_swap_xy(s_panel, true), TAG, "panel swap xy failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_mirror(s_panel, false, true), TAG, "panel mirror failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(s_panel, true), TAG, "panel display on failed");
    return ESP_OK;
}

static esp_err_t init_touch(void)
{
    i2c_master_bus_config_t i2c_config = {
        .i2c_port = TOUCH_I2C_PORT,
        .sda_io_num = PIN_TP_SDA,
        .scl_io_num = PIN_TP_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags = {
            .enable_internal_pullup = true,
        },
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&i2c_config, &s_touch_bus), TAG, "touch i2c bus failed");

    scan_touch_bus();

    gpio_config_t rst_config = {
        .pin_bit_mask = 1ULL << PIN_TP_RST,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&rst_config), TAG, "touch reset gpio failed");

    gpio_config_t int_config = {
        .pin_bit_mask = 1ULL << PIN_TP_INT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&int_config), TAG, "touch int gpio failed");

    gpio_set_level(PIN_TP_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(100));
    gpio_set_level(PIN_TP_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(500));

    i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = TOUCH_I2C_ADDR,
        .scl_speed_hz = 400000,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(s_touch_bus, &dev_config, &s_touch_dev), TAG, "touch add device failed");

    ESP_RETURN_ON_ERROR(cst3530_write_cmd(s_touch_dev, CST3530_END_READ_REG), TAG, "touch clear failed");
    s_touch_ready = true;
    app_core_set_touch_online(true);
    ESP_LOGI(TAG, "CST3530 init OK addr=0x%02X", TOUCH_I2C_ADDR);
    return ESP_OK;
}

static esp_err_t init_lvgl(void)
{
    lv_init();

    const size_t pixel_count = DISPLAY_PORT_H_RES * DRAW_BUF_ROWS;
    s_buf1 = heap_caps_malloc(pixel_count * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    s_buf2 = heap_caps_malloc(pixel_count * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (s_buf1 == NULL || s_buf2 == NULL) {
        return ESP_ERR_NO_MEM;
    }

    lv_disp_draw_buf_init(&s_draw_buf, s_buf1, s_buf2, pixel_count);

    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = DISPLAY_PORT_H_RES;
    disp_drv.ver_res = DISPLAY_PORT_V_RES;
    disp_drv.flush_cb = flush_cb;
    disp_drv.draw_buf = &s_draw_buf;
    lv_disp_drv_register(&disp_drv);

    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = touch_cb;
    indev_drv.user_data = s_touch_dev;
    lv_indev_drv_register(&indev_drv);

    esp_timer_create_args_t tick_args = {
        .callback = lv_tick_cb,
        .name = "lv_tick",
    };
    ESP_RETURN_ON_ERROR(esp_timer_create(&tick_args, &s_tick_timer), TAG, "lv tick timer create failed");
    ESP_RETURN_ON_ERROR(esp_timer_start_periodic(s_tick_timer, 2000), TAG, "lv tick timer start failed");
    return ESP_OK;
}

esp_err_t display_port_init(void)
{
    ESP_RETURN_ON_ERROR(init_lcd(), TAG, "lcd init failed");
    esp_err_t touch_err = init_touch();
    if (touch_err != ESP_OK) {
        ESP_LOGW(TAG, "touch init failed, UI will run without touch: %s", esp_err_to_name(touch_err));
        app_core_set_touch_online(false);
    }
    ESP_RETURN_ON_ERROR(init_lvgl(), TAG, "lvgl init failed");
    ESP_LOGI(TAG, "display port initialized");
    return ESP_OK;
}
