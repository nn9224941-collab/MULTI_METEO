#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "rom/ets_sys.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_sntp.h"
#include "dht.h"

#define WIFI_SSID     "WIFI 2.4g"
#define WIFI_PASS     "WIFI_PASS"

#define BUTTON_PIN    GPIO_NUM_12
#define LED_PIN       GPIO_NUM_2
#define DHT_PIN       GPIO_NUM_14

#define I2C_SDA_PIN   GPIO_NUM_25
#define I2C_SCL_PIN   GPIO_NUM_26
#define LCD_ADDR      0x27

#define LCD_RS        (1 << 0)
#define LCD_EN        (1 << 2)
#define LCD_BACKLIGHT (1 << 3)

static i2c_master_dev_handle_t lcd_dev;
static bool backlight_on = false;
static EventGroupHandle_t s_wifi_event_group;
#define WIFI_CONNECTED_BIT BIT0

static void pcf8574_write(uint8_t data)
{
    uint8_t buf = data | (backlight_on ? LCD_BACKLIGHT : 0);
    i2c_master_transmit(lcd_dev, &buf, 1, 100);
}

static void lcd_pulse_enable(uint8_t data)
{
    pcf8574_write(data | LCD_EN);
    ets_delay_us(50);
    pcf8574_write(data & ~LCD_EN);
    ets_delay_us(100);
}

static void lcd_write_4bits(uint8_t nibble)
{
    pcf8574_write(nibble);
    ets_delay_us(20);
    lcd_pulse_enable(nibble);
}

static void lcd_send(uint8_t value, uint8_t mode)
{
    uint8_t high = (value & 0xF0) | mode;
    uint8_t low  = ((value << 4) & 0xF0) | mode;
    lcd_write_4bits(high);
    lcd_write_4bits(low);
}

static void lcd_cmd(uint8_t cmd)
{
    lcd_send(cmd, 0);
    if (cmd == 0x01 || cmd == 0x02) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

static void lcd_char(char c)
{
    lcd_send((uint8_t)c, LCD_RS);
}

static void lcd_print(const char *str)
{
    while (*str) {
        lcd_char(*str++);
    }
}

static void lcd_clear(void)
{
    lcd_cmd(0x01);
}

static void lcd_set_cursor(uint8_t col, uint8_t row)
{
    uint8_t row_offsets[] = {0x00, 0x40};
    lcd_cmd(0x80 | (col + row_offsets[row]));
}

static void lcd_init(void)
{
    vTaskDelay(pdMS_TO_TICKS(100));
    lcd_write_4bits(0x30);
    vTaskDelay(pdMS_TO_TICKS(10));
    lcd_write_4bits(0x30);
    vTaskDelay(pdMS_TO_TICKS(5));
    lcd_write_4bits(0x30);
    vTaskDelay(pdMS_TO_TICKS(5));

    lcd_write_4bits(0x20);
    vTaskDelay(pdMS_TO_TICKS(5));

    lcd_cmd(0x28);
    lcd_cmd(0x08);
    lcd_clear();
    lcd_cmd(0x06);
    lcd_cmd(0x0C);
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        esp_wifi_connect();
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

static void wifi_init_sta(void)
{
    s_wifi_event_group = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    wifi_config_t wifi_config = {
        .sta = {
            .ssid = WIFI_SSID,
            .password = WIFI_PASS,
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
}

static void time_sync_init(void)
{
    setenv("TZ", "MSK-3", 1);
    tzset();

    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "ru.pool.ntp.org");
    esp_sntp_setservername(1, "pool.ntp.org");
    esp_sntp_init();
}

static void set_manual_time(int hour, int min)
{
    time_t now;
    struct tm t_info;
    time(&now);
    localtime_r(&now, &t_info);

    t_info.tm_hour = hour;
    t_info.tm_min  = min;
    t_info.tm_sec  = 0;

    time_t t = mktime(&t_info);
    struct timeval tv = { .tv_sec = t, .tv_usec = 0 };
    settimeofday(&tv, NULL);
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    gpio_reset_pin(LED_PIN);
    gpio_set_direction(LED_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(LED_PIN, 0);

    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << BUTTON_PIN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&io_conf);

    i2c_master_bus_config_t bus_cfg = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = I2C_NUM_0,
        .scl_io_num = I2C_SCL_PIN,
        .sda_io_num = I2C_SDA_PIN,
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

    lcd_init();
    wifi_init_sta();
    time_sync_init();

    const char *weekdays[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
    // 0 = выключен, 1 = время и дата, 2 = температура и влажность, 3 = MADE BY NAZAR, 4 = часы, 5 = минуты
    int screen_state = 0;
    int edit_hour = 12, edit_min = 0;
    int last_sec = -1;

    float temperature = 0.0f;
    float humidity = 0.0f;
    bool dht_ok = false;
    bool dht_updated = true;
    int dht_timer = 2000;

    while (1) {
        // Опрос датчика DHT11 раз в 2 секунды
        dht_timer += 20;
        if (dht_timer >= 2000) {
            dht_timer = 0;
            if (dht_read_float_data(DHT_TYPE_DHT11, DHT_PIN, &humidity, &temperature) == ESP_OK) {
                dht_ok = true;
            }
            dht_updated = true;
        }

        // Проверка кнопки
        if (gpio_get_level(BUTTON_PIN) == 0) {
            uint32_t hold_ms = 0;
            while (gpio_get_level(BUTTON_PIN) == 0) {
                vTaskDelay(pdMS_TO_TICKS(20));
                hold_ms += 20;
            }

            backlight_on = true;

            if (hold_ms >= 800) {
                // Долгое нажатие — ручная настройка часов и минут
                if (screen_state != 4 && screen_state != 5) {
                    time_t now;
                    struct tm t_info;
                    time(&now);
                    localtime_r(&now, &t_info);
                    edit_hour = t_info.tm_hour;
                    edit_min  = t_info.tm_min;
                    screen_state = 4;
                } else if (screen_state == 4) {
                    screen_state = 5;
                } else {
                    set_manual_time(edit_hour, edit_min);
                    screen_state = 1;
                }
            } else {
                // Короткое нажатие — переключение по кругу: Время -> Темп/Влага -> MADE BY NAZAR
                if (screen_state == 0 || screen_state == 3) {
                    screen_state = 1; // Экран 1: Время и дата
                } else if (screen_state == 1) {
                    screen_state = 2; // Экран 2: Температура и влажность
                } else if (screen_state == 2) {
                    screen_state = 3; // Экран 3: Заставка MADE BY NAZAR
                } else if (screen_state == 4) {
                    edit_hour = (edit_hour + 1) % 24;
                } else if (screen_state == 5) {
                    edit_min = (edit_min + 1) % 60;
                }
            }

            lcd_clear();
            if (screen_state == 3) {
                lcd_set_cursor(4, 0);
                lcd_print("MADE BY");
                lcd_set_cursor(5, 1);
                lcd_print("NAZAR");
            }
            last_sec = -1;
            dht_updated = true;
        }

        // Экран 1: Время и дата MSK
        if (screen_state == 1) {
            time_t now;
            struct tm t_info;
            time(&now);
            localtime_r(&now, &t_info);

            if (t_info.tm_sec != last_sec) {
                last_sec = t_info.tm_sec;
                char line1[32];
                char line2[32];

                if (t_info.tm_year < (2025 - 1900)) {
                    lcd_set_cursor(0, 0);
                    lcd_print(" Syncing MSK... ");
                    lcd_set_cursor(0, 1);
                    lcd_print("  Check Wi-Fi   ");
                } else {
                    snprintf(line1, sizeof(line1), "  %02d:%02d:%02d MSK  ",
                             t_info.tm_hour, t_info.tm_min, t_info.tm_sec);
                    snprintf(line2, sizeof(line2), " %02d.%02d.%04d %s ",
                             t_info.tm_mday, t_info.tm_mon + 1, t_info.tm_year + 1900,
                             weekdays[t_info.tm_wday & 7]);

                    lcd_set_cursor(0, 0);
                    lcd_print(line1);
                    lcd_set_cursor(0, 1);
                    lcd_print(line2);
                }
            }
        }
        // Экран 2: Температура и влажность DHT11
        else if (screen_state == 2) {
            if (dht_updated) {
                dht_updated = false;
                char line1[32];
                char line2[32];

                if (dht_ok) {
                    snprintf(line1, sizeof(line1), "Temp:     %2.0f C  ", temperature);
snprintf(line2, sizeof(line2), "Humidity: %2.0f %%  ", humidity);
} else {
snprintf(line1, sizeof(line1), "Temp:     -- C  ");
snprintf(line2, sizeof(line2), "Humidity: -- %%  ");
}
lcd_set_cursor(0, 0);
lcd_print(line1);
lcd_set_cursor(0, 1);
lcd_print(line2);
}
}
// Экран 4-5: Ручная настройка времени
else if (screen_state == 4 || screen_state == 5) {
char line1[32];
char line2[32];
snprintf(line1, sizeof(line1), "Set %s:", (screen_state == 4) ? "HOUR" : "MINUTE");
snprintf(line2, sizeof(line2), "     %02d:%02d      ", edit_hour, edit_min);
lcd_set_cursor(0, 0);
lcd_print(line1);
lcd_set_cursor(0, 1);
lcd_print(line2);
}
vTaskDelay(pdMS_TO_TICKS(20));
}
}