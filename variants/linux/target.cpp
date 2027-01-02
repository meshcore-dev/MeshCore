#include <Arduino.h>
#include "target.h"
#include <helpers/ArduinoHelpers.h>
#include <helpers/linux/LinuxRadioLibHal.h>

// defaults of the pin settings, for a build that is made for one board
#ifndef P_LORA_NSS
  #define P_LORA_NSS -1     // the kernel drives the chip select of the SPI device
#endif
#ifndef P_LORA_DIO_1
  #define P_LORA_DIO_1 -1
#endif
#ifndef P_LORA_RESET
  #define P_LORA_RESET -1
#endif
#ifndef P_LORA_BUSY
  #define P_LORA_BUSY -1
#endif

LinuxBoard board;
LinuxRadioSettings linux_radio;

static LinuxRadioLibHal radio_hal(SPI);
static Module radio_module(&radio_hal, RADIOLIB_NC, RADIOLIB_NC, RADIOLIB_NC, RADIOLIB_NC);
RADIO_CLASS radio(&radio_module);
WRAPPER_CLASS radio_driver(radio, board);

LinuxRTCClock rtc_clock;
SensorManager sensors;

// a pin setting: a line number of the GPIO chip, or -1 when the board has no such line
static uint32_t pinSetting(const char* key, long def) {
  long pin = linuxConfigInt(key, def);
  return pin < 0 ? RADIOLIB_NC : (uint32_t)pin;
}

bool radio_init() {
  linuxSetGpioChip(linuxConfig("gpio_chip", "/dev/gpiochip0"));
  SPI.setDevice(linuxConfig("spi_dev", "/dev/spidev0.0"));

  uint32_t nss = pinSetting("lora_nss", P_LORA_NSS);
  uint32_t dio1 = pinSetting("lora_dio_1", P_LORA_DIO_1);
  uint32_t reset = pinSetting("lora_reset", P_LORA_RESET);
  uint32_t busy = pinSetting("lora_busy", P_LORA_BUSY);
  if (dio1 == RADIOLIB_NC || busy == RADIOLIB_NC) {
    fprintf(stderr, "The settings lora_dio_1 and lora_busy are required: the GPIO lines of the radio's DIO1 and BUSY pins.\n");
    exit(2);
  }
  radio_module = Module(&radio_hal, nss, dio1, reset, busy);

  linux_radio.dio2_as_rf_switch = linuxConfigBool("sx126x_dio2_as_rf_switch", linux_radio.dio2_as_rf_switch);
  linux_radio.dio3_tcxo_voltage = linuxConfigFloat("sx126x_dio3_tcxo_voltage", linux_radio.dio3_tcxo_voltage);
  linux_radio.rx_boosted_gain = linuxConfigBool("sx126x_rx_boosted_gain", linux_radio.rx_boosted_gain);
  linux_radio.rxen = pinSetting("sx126x_rxen", -1);
  linux_radio.txen = pinSetting("sx126x_txen", -1);
  linux_radio.current_limit = linuxConfigFloat("sx126x_current_limit", linux_radio.current_limit);

  SPI.begin();
  if (!radio.std_init(NULL)) {
    exit(1);   // std_init() has printed the error; a service manager can start the program again
  }
  return true;
}

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng);  // create new random identity
}
