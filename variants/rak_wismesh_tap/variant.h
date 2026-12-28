#pragma once

#include "WVariant.h"

// WisMesh TAP V1: RAK4631 module with a RAK14014 ST7789 TFT and a RAK12500 GPS

#define USE_LFXO                 // 32.768 kHz crystal oscillator
#define VARIANT_MCK              (64000000ul)

// Number of pins
#define PINS_COUNT               (48)
#define NUM_DIGITAL_PINS         (48)
#define NUM_ANALOG_INPUTS        (6)
#define NUM_ANALOG_OUTPUTS       (0)

// Power
#define PIN_3V3_EN               (34)   // 3V3_S rail: TFT, touch and GPS
#define PIN_VBAT_READ            (5)
#define ADC_RESOLUTION           (14)

// RakI2cGpsDriver power-cycles WB_IO2, WB_IO4 and WB_IO5 to find a RAK12500, and drives the one
// that worked LOW for "gps off". Here they are the shared 3V3_S rail, the TFT DC line and the
// button, so they stay unassigned (pin writes above PINS_COUNT are ignored).
#define WB_IO2                   (0xff)
#define WB_IO4                   (0xff)
#define WB_IO5                   (0xff)

// UART
#define PIN_SERIAL1_RX           (15)
#define PIN_SERIAL1_TX           (16)

// I2C
#define WIRE_INTERFACES_COUNT    (1)
#define PIN_WIRE_SDA             (13)
#define PIN_WIRE_SCL             (14)
#define PIN_BOARD_SDA            PIN_WIRE_SDA
#define PIN_BOARD_SCL            PIN_WIRE_SCL

// SPI (LoRa) and SPI1 (TFT)
#define SPI_INTERFACES_COUNT     (2)
#define PIN_SPI_MISO             (45)
#define PIN_SPI_MOSI             (44)
#define PIN_SPI_SCK              (43)
#define PIN_SPI1_MISO            (29)
#define PIN_SPI1_MOSI            (30)
#define PIN_SPI1_SCK             (3)

// LEDs
#define LED_GREEN                (35)
#define LED_BLUE                 (36)
#define LED_BUILTIN              LED_GREEN
#define LED_STATE_ON             HIGH

// Button
#define PIN_USER_BTN             (9)

// LoRa
#define USE_SX1262
#define P_LORA_NSS               (42)
#define P_LORA_DIO_1             (47)
#define P_LORA_BUSY              (46)
#define P_LORA_RESET             (38)
#define P_LORA_SCLK              PIN_SPI_SCK
#define P_LORA_MISO              PIN_SPI_MISO
#define P_LORA_MOSI              PIN_SPI_MOSI
#define SX126X_POWER_EN          (37)
#define SX126X_DIO2_AS_RF_SWITCH true
#define SX126X_DIO3_TCXO_VOLTAGE 1.8

// TFT
#define PIN_TFT_CS               (26)
#define PIN_TFT_DC               (4)
#define PIN_TFT_RST              (-1)   // not wired
#define PIN_TFT_VDD_CTL          (-1)   // powered from 3V3_S
#define PIN_TFT_LEDA_CTL         (21)
#define PIN_TFT_LEDA_CTL_ACTIVE  HIGH

// GPS
#define PIN_GPS_TX               PIN_SERIAL1_RX
#define PIN_GPS_RX               PIN_SERIAL1_TX
#define PIN_GPS_EN               (-1)
