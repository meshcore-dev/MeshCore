#pragma once

#include <Arduino.h>
#include <Mesh.h>

struct MinMaxAvg {
  float _min, _max, _avg;
  uint8_t _lpp_type, _channel;
};

class TimeSeriesData {
  float* data;
  int num_slots, next;
  uint32_t last_timestamp;
  uint32_t interval_secs;

public:
  TimeSeriesData(float* array, int num, uint32_t secs) : num_slots(num), data(array), interval_secs(secs) { 
    reset();
  }
  TimeSeriesData(int num, uint32_t secs) : TimeSeriesData(new float[num], num, secs) { }

  void reset() {
    for (int i = 0; i < num_slots; i++) data[i] = NAN;   // NAN = no data
    next = 0;
    last_timestamp = 0;
  }

  void recordData(mesh::RTCClock* clock, float value);
  void calcMinMaxAvg(mesh::RTCClock* clock, uint32_t start_secs_ago, uint32_t end_secs_ago, MinMaxAvg* dest, uint8_t channel, uint8_t lpp_type) const;
};

