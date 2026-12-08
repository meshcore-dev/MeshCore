#pragma once

#include <Arduino.h>
#include <Wire.h>
#include <esp_ota_ops.h>
#include <helpers/ESP32Board.h>

// PI4IOE5V6408 I/O expander (I2C address 0x43) - same wiring as Meshtastic's
// variants/esp32c6/m5stack_unitc6l/variant.cpp
//   P0 = Button (active low)
//   P1 = (unused input)
//   P5 = LNA_EN (LNA Enable)
//   P6 = ANT_SW (RF Switch)
//   P7 = NRST (LoRa Reset)
#define PI4IO_ADDR 0x43

// PI4IO registers
#define PI4IO_REG_CHIP_RESET 0x01
#define PI4IO_REG_IO_DIR 0x03
#define PI4IO_REG_OUT_SET 0x05
#define PI4IO_REG_OUT_H_IM 0x07
#define PI4IO_REG_IN_DEF_STA 0x09
#define PI4IO_REG_PULL_EN 0x0B
#define PI4IO_REG_PULL_SEL 0x0D
#define PI4IO_REG_IN_STA 0x0F
#define PI4IO_REG_INT_MASK 0x11
#define PI4IO_REG_IRQ_STA 0x13

// PI4IO pins used by the Unit C6L.
#define PI4IO_PIN_BTN 0      // BOOT button, active low
#define PI4IO_PIN_SPARE 1    // second expander input, unused
#define PI4IO_PIN_LNA_EN 5   // external LNA enable
#define PI4IO_PIN_ANT_SW 6   // RF antenna switch
#define PI4IO_PIN_NRST 7     // SX1262 reset

#define PI4IO_PIN_MASK(pin) (1u << (pin))
#define PI4IO_OUTPUT_PINS (PI4IO_PIN_MASK(PI4IO_PIN_LNA_EN) | PI4IO_PIN_MASK(PI4IO_PIN_ANT_SW) | PI4IO_PIN_MASK(PI4IO_PIN_NRST))
#define PI4IO_INPUT_PINS (PI4IO_PIN_MASK(PI4IO_PIN_BTN) | PI4IO_PIN_MASK(PI4IO_PIN_SPARE))
#define PI4IO_USED_PINS (PI4IO_OUTPUT_PINS | PI4IO_INPUT_PINS)
#define PI4IO_UNUSED_PINS ((~PI4IO_USED_PINS) & 0xFF)
#define PI4IO_UNMASKED_PINS ((~PI4IO_INPUT_PINS) & 0xFF)

class UnitC6LBoard : public ESP32Board {
private:
  bool i2c_write_byte(uint8_t addr, uint8_t reg, uint8_t value) {
    Wire.beginTransmission(addr);
    Wire.write(reg);
    Wire.write(value);
    return Wire.endTransmission() == 0;
  }

  bool i2c_read_byte(uint8_t addr, uint8_t reg, uint8_t *value) {
    Wire.beginTransmission(addr);
    Wire.write(reg);
    if (Wire.endTransmission() != 0) return false;
    if (Wire.requestFrom(addr, (uint8_t)1) != 1) return false;
    if (!Wire.available()) return false;
    *value = Wire.read();
    return true;
  }

  void checkOTASwitch() {
    // If BOOT button (P0) is held during startup, switch to the other OTA partition
    if (!isButtonPressed()) return;

    // Button is pressed - wait a moment and confirm it's still held
    delay(500);
    if (!isButtonPressed()) return;

    const esp_partition_t* running = esp_ota_get_running_partition();
    const esp_partition_t* next = esp_ota_get_next_update_partition(running);
    if (next == NULL) {
      Serial.println("OTA switch: no other partition found");
      return;
    }

    // Verify the other partition has valid firmware
    esp_app_desc_t app_desc;
    if (esp_ota_get_partition_description(next, &app_desc) != ESP_OK) {
      Serial.println("OTA switch: other partition has no valid firmware");
#ifdef PIN_BUZZER
      // Error buzzer: three short beeps
      for (int i = 0; i < 3; i++) {
        tone(PIN_BUZZER, 200, 100);
        delay(200);
      }
      noTone(PIN_BUZZER);
#endif
      return;
    }

    Serial.printf("OTA switch: %s -> %s\n", running->label, next->label);

#ifdef PIN_BUZZER
    // Confirmation buzzer: ascending two-tone
    tone(PIN_BUZZER, 1000, 150);
    delay(200);
    tone(PIN_BUZZER, 1500, 150);
    delay(200);
    noTone(PIN_BUZZER);
#endif

    esp_ota_set_boot_partition(next);
    delay(200);
    ESP.restart();
  }

  void initIOExpander() {
    // Initialize PI4IO I/O expander for LoRa control pins
    // P5: LNA Enable, P6: RF Switch, P7: LoRa Reset
    uint8_t in_data;

    // Reset the I/O expander
    i2c_write_byte(PI4IO_ADDR, PI4IO_REG_CHIP_RESET, 0xFF);
    delay(10);

    i2c_read_byte(PI4IO_ADDR, PI4IO_REG_CHIP_RESET, &in_data);
    delay(10);

    // Drive P5/P6/P7 as outputs; the expander boots with every pin as input.
    i2c_write_byte(PI4IO_ADDR, PI4IO_REG_IO_DIR, PI4IO_OUTPUT_PINS);
    delay(10);

    // Keep the unused pins in high-impedance mode, drive only the RF pins.
    i2c_write_byte(PI4IO_ADDR, PI4IO_REG_OUT_H_IM, PI4IO_UNUSED_PINS);
    delay(10);

    // Pull-ups (1: up) on the pins we actually use.
    i2c_write_byte(PI4IO_ADDR, PI4IO_REG_PULL_SEL, PI4IO_USED_PINS);
    delay(10);

    i2c_write_byte(PI4IO_ADDR, PI4IO_REG_PULL_EN, PI4IO_USED_PINS);
    delay(10);

    // Default input state for the button pins (P0, P1) is high.
    i2c_write_byte(PI4IO_ADDR, PI4IO_REG_IN_DEF_STA, PI4IO_INPUT_PINS);
    delay(10);

    // Interrupts only for the button pins (0: enable, 1: disable).
    i2c_write_byte(PI4IO_ADDR, PI4IO_REG_INT_MASK, PI4IO_UNMASKED_PINS);
    delay(10);

    // Release the SX1262 reset first; the RF switch and LNA are enabled below.
    i2c_write_byte(PI4IO_ADDR, PI4IO_REG_OUT_SET, PI4IO_PIN_MASK(PI4IO_PIN_NRST));
    delay(10);

    // Clear IRQ status
    i2c_read_byte(PI4IO_ADDR, PI4IO_REG_IRQ_STA, &in_data);

    // Enable RF switch (P6 high) and LNA (P5 high)
    i2c_read_byte(PI4IO_ADDR, PI4IO_REG_OUT_SET, &in_data);
    in_data |= PI4IO_PIN_MASK(PI4IO_PIN_ANT_SW);
    in_data |= PI4IO_PIN_MASK(PI4IO_PIN_LNA_EN);
    i2c_write_byte(PI4IO_ADDR, PI4IO_REG_OUT_SET, in_data);
  }

public:
  void begin() {
    ESP32Board::begin();

    // Initialize I/O expander for LoRa RF control
    initIOExpander();

#ifdef PIN_BUZZER
    pinMode(PIN_BUZZER, OUTPUT);
    digitalWrite(PIN_BUZZER, LOW);
#endif

    // Check if BOOT button is held to switch firmware
    checkOTASwitch();
  }

  const char* getManufacturerName() const override {
    return "M5Stack Unit C6L";
  }

  // Read button state from I/O expander P0 (active low)
  bool isButtonPressed() {
    uint8_t in_data = 0xFF;  // Default high (button not pressed)
    if (!i2c_read_byte(PI4IO_ADDR, PI4IO_REG_IN_STA, &in_data)) {
      return false;  // I2C error, assume not pressed
    }
    return !(in_data & PI4IO_PIN_MASK(PI4IO_PIN_BTN));  // active low
  }

#ifdef PIN_BUZZER
  void playTone(uint16_t frequency, uint16_t duration_ms) {
    tone(PIN_BUZZER, frequency, duration_ms);
  }

  void stopTone() {
    noTone(PIN_BUZZER);
  }
#endif
};
