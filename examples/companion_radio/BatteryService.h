#pragma once

#include <Mesh.h>
#include <CayenneLPP.h>
#include <helpers/BatteryGauge.h>

class DataStore;

class BatteryService {
  BatteryGauge _gauge;
  DataStore* _store;
  mesh::Dispatcher* _dispatcher;
  uint32_t _last_tick_ms, _last_sample_ms;
  uint32_t _sum_mv;
  uint8_t _num_samples;
  uint16_t _filtered_mv;
  ChargerStatus _charger;
  uint32_t _last_airtime;
  bool _display_on, _gps_on;
  uint32_t _display_since_ms, _gps_since_ms;
  uint32_t _display_on_ms, _gps_on_ms;

  void sample(uint32_t now);
  void trackLoads(uint32_t now);
  void tick(uint32_t now);
  void saveIfDue();

public:
  void begin(DataStore& store, mesh::Dispatcher& dispatcher);
  void loop();

  const BatteryGauge& gauge() const { return _gauge; }
  uint16_t milliVolts() const { return _filtered_mv; }
  ChargerStatus chargerStatus() const { return _charger; }
  int percent() const { return _gauge.displayPercent(); }   // -1 until the first estimate
  bool shutdownNow() const { return _gauge.shutdownNow(); }
  void addTelemetry(CayenneLPP& lpp) const;
};

extern BatteryService battery_service;
