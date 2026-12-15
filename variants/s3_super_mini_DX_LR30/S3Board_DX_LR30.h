#pragma once

#include <Arduino.h>
#include <helpers/ESP32Board.h>

class S3SuperMiniDXLR30Board : public ESP32Board {
public:
  S3SuperMiniDXLR30Board() { }

  const char* getManufacturerName() const override {
    return "ESP32-S3 Super Mini DX-LR30";
  }
};
