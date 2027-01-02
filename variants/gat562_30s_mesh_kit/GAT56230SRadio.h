#pragma once

#include <helpers/radiolib/CustomSX1262.h>

class GAT56230SRadio : public CustomSX1262 {
public:
  using CustomSX1262::CustomSX1262;
  using SX1262::setOutputPower;

  int16_t setOutputPower(int8_t dbm) override {
    // Measured connector output at 869 MHz in tenths of a dBm, indexed by
    // SX1262 drive in dBm. The external PA saturates at 15 dBm drive.
    // https://shop.mtoolstec.com/gat562-30s-tx-power-settings-869mhz-output-reference.html
    static constexpr int16_t output[] = {
      136, 162, 184, 200, 214, 226, 238, 248, 258, 268, 274, 282, 288, 294, 298, 300
    };

    // Advance only past the midpoint so ties use the lower drive.
    constexpr int count = sizeof(output) / sizeof(output[0]);
    int8_t drive = 0;
    while (drive + 1 < count && 20 * dbm > output[drive] + output[drive + 1]) {
      ++drive;
    }
    return SX1262::setOutputPower(drive);
  }
};
