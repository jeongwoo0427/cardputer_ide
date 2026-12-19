# Add the ESP-IDF components whose headers you include (esp_driver_i2c, ...).
idf_component_register(SRCS "main.c"
                       REQUIRES esp_driver_gpio)
