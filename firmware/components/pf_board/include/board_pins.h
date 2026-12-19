/*
 * Cardputer ADV pin map.
 * Source: https://docs.m5stack.com/en/core/Cardputer-Adv
 */
#pragma once

/* LCD: ST7789V2, 240x135, SPI */
#define BOARD_LCD_MOSI      35
#define BOARD_LCD_SCLK      36
#define BOARD_LCD_CS        37
#define BOARD_LCD_DC        34
#define BOARD_LCD_RST       33
#define BOARD_LCD_BL        38  /* also powers the RGB LED */
#define BOARD_LCD_SPI_HOST  SPI2_HOST
#define BOARD_LCD_WIDTH     240
#define BOARD_LCD_HEIGHT    135

/* Internal I2C bus (also on EXT header pins 8/10) */
#define BOARD_I2C_SDA       8
#define BOARD_I2C_SCL       9
#define BOARD_I2C_ADDR_ES8311   0x18
#define BOARD_I2C_ADDR_TCA8418  0x34
#define BOARD_I2C_ADDR_BMI270   0x69  /* SDO high on ADV (verified on device, P0) */

/* Keyboard controller interrupt */
#define BOARD_KBD_INT       11

/* Audio: ES8311 over I2S */
#define BOARD_I2S_SCLK      41
#define BOARD_I2S_LRCK      43
#define BOARD_I2S_DSDIN     42  /* ESP32 -> codec (speaker) */
#define BOARD_I2S_ASDOUT    46  /* codec -> ESP32 (mic) */

/* IR transmitter */
#define BOARD_IR_TX         44

/* microSD: SPI (shared with EXT header SPI) */
#define BOARD_SD_SCLK       40
#define BOARD_SD_MOSI       14
#define BOARD_SD_MISO       39
#define BOARD_SD_CS         12
#define BOARD_SD_SPI_HOST   SPI3_HOST

/* Battery voltage (ADC1) */
#define BOARD_BAT_ADC       10

/* Buttons */
#define BOARD_BTN_G0        0

/* Grove HY2.0-4P */
#define BOARD_GROVE_G1      1
#define BOARD_GROVE_G2      2

/* EXT 2.54-14P */
#define BOARD_EXT_SPI_CS    5
#define BOARD_EXT_UART_TX   13
#define BOARD_EXT_UART_RX   15
#define BOARD_EXT_G3        3
#define BOARD_EXT_G4        4
#define BOARD_EXT_G6        6
