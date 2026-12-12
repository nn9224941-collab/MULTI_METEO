idf_component_register(SRCS "gay.c"
                       INCLUDE_DIRS "."
                       REQUIRES esp_driver_i2c esp_driver_gpio esp_rom esp_wifi nvs_flash esp_netif esp_event lwip)
