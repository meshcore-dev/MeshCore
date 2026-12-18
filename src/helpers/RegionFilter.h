#pragma once

#include <stdint.h>

class RegionFilter {
public:
  static constexpr unsigned MAX_EXTRA = 9;
  static constexpr unsigned MAX_BOUNDED_EXTRA = 5;

  static uint16_t encode(const uint32_t* hashes, unsigned count, bool bounded = false);
  static bool exceedsLimit(uint16_t word, uint8_t regions, bool bounded);

  explicit RegionFilter(uint16_t word, bool bounded = false);
  bool matches(uint32_t hash) const;

private:
  uint16_t word;
  bool bounded;
  uint8_t q = 0, degree = 0;
  uint8_t coeff[MAX_EXTRA];
};
