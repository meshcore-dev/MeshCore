#pragma once

#include <stddef.h>
#include <stdint.h>

// STM32 flash erased cells read as 0xFF. A LittleFS region that has never
// been formatted is still in that erased state.
inline bool stm32FlashRegionIsBlank(const uint8_t* data, size_t len) {
  if (data == nullptr) return false;
  for (size_t i = 0; i < len; i++) {
    if (data[i] != 0xFF) return false;
  }
  return true;
}

// After a failed mount, format only a never-written volume. A region that
// already holds programmed bytes is left alone so a later mount error cannot
// wipe contacts and prefs. FORMAT_FS is an explicit wipe and is handled
// separately in InternalFileSystem::begin().
inline bool stm32ShouldFormatAfterFailedMount(bool region_is_blank) {
  return region_is_blank;
}
