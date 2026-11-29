#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "rom/ets_sys.h"
#include "dht.h"

static const char *TAG = "METEO";

// --- Конфигурация пинов ---
#define DHT_GPIO        GPIO_NUM_16
#define I2C_SDA_GPIO    GPIO_NUM_25
#define I2C_SCL_GPIO    GPIO_NUM_26
#define LCD_ADDR        0x27 // Если экран пустой, замените на 0x3F

// Биты стандартного I2C-переходника (P0=RS, P1=RW, P2=EN, P3=Backlight)
#define LCD_RS          0x01
#define LCD_EN          0x04
#define LCD_BL          0x08

static i2c_master_dev_handle_t lcd_dev = NULL;

static void lcd_write_byte(uint8_t val) {
    uint8_t data = val | LCD_BL;
    i2c_master_transmit(lcd_dev, &data, 1, 100);
}

static void lcd_pulse_enable(uint8_t data) {
    lcd_write_byte(data | LCD_EN);
    ets_delay_us(50);
    lcd_write_byte(data & ~LCD_EN);
    ets_delay_us(150);
}

static void lcd_send_nibble(uint8_t nibble, uint8_t mode) {
    uint8_t data = (nibble & 0xF0) | mode;
    lcd_write_byte(data);
    lcd_pulse_enable(data);
}

static void lcd_send_byte(uint8_t val, uint8_t mode) {
    lcd_send_nibble(val & 0xF0, mode);
    lcd_send_nibble((val << 4) & 0xF0, mode);
}

static void lcd_cmd(uint8_t cmd) {
    lcd_send_byte(cmd, 0);
    if (cmd == 0x01 || cmd == 0x02) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

static void lcd_print(const char *str) {
    while (*str) {
        lcd_send_byte((uint8_t)(*str++), LCD_RS);
    }
}

static void lcd_set_cursor(uint8_t col, uint8_t row) {
    uint8_t row_offset = (row == 0) ? 0x00 : 0x40;
    lcd_cmd(0x80 | (col + row_offset));
}

static void lcd_init(void) {
    // Ждём стабилизации питания 5В после включения платы
    vTaskDelay(pdMS_TO_TICKS(150));

    // Обязательная процедура синхронизации 4-битного интерфейса HD44780
    lcd_send_nibble(0x30, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    lcd_send_nibble(0x30, 0);
    vTaskDelay(pdMS_TO_TICKS(5));
    lcd_send_nibble(0x30, 0);
    vTaskDelay(pdMS_TO_TICKS(5));
    lcd_send_nibble(0x20, 0); // Перевод в 4-битный режим
    vTaskDelay(pdMS_TO_TICKS(5));

    lcd_cmd(0x28); // 4 бита, 2 строки, шрифт 5x8
    lcd_cmd(0x08); // Выключить дисплей на время очистки
    lcd_cmd(0x01); // Полная очистка экрана
    lcd_cmd(0x06); // Сдвиг курсора слева направо
    lcd_cmd(0x0C); // Включить дисплей, убрать мигающий курсор
}

static void i2c_master_init(void) {
    i2c_master_bus_config_t bus_cfg = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = I2C_NUM_0,
        .scl_io_num = I2C_SCL_GPIO,
        .sda_io_num = I2C_SDA_GPIO,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus_handle;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus_handle));

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = LCD_ADDR,
        .scl_speed_hz = 50000,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus_handle, &dev_cfg, &lcd_dev));
}

void app_main(void) {
    i2c_master_init();
    lcd_init();

    lcd_set_cursor(0, 0);
    lcd_print("Meteo ESP32");
    lcd_set_cursor(0, 1);
    lcd_print("Starting...");
    vTaskDelay(pdMS_TO_TICKS(2000));

    float temperature = 0.0f;
    float humidity = 0.0f;
    char *line1 = calloc(32, sizeof(char));
    char *line2 = calloc(32, sizeof(char));

    while (1) {
        esp_err_t res = dht_read_float_data(DHT_TYPE_DHT11, DHT_GPIO, &humidity, &temperature);

        if (res == ESP_OK) {
            ESP_LOGI(TAG, "Temp: %.1f C, Hum: %.1f %%", temperature, humidity);
            snprintf(line1, 32, "Temp: %.1f C    ", temperature);
            snprintf(line2, 32, "Hum:  %.1f %%    ", humidity);

            lcd_set_cursor(0, 0);
            lcd_print(line1);
            lcd_set_cursor(0, 1);
            lcd_print(line2);
        } else {
            ESP_LOGW(TAG, "DHT11 error: %s", esp_err_to_name(res));
            lcd_set_cursor(0, 0);
            lcd_print("DHT11 Error!    ");
            lcd_set_cursor(0, 1);
            lcd_print("Check wiring... ");
        }

        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}
