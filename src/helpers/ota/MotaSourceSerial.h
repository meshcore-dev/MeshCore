#pragma once

#include <Arduino.h>
#include "OtaSource.h"
#include "SeederLink.h"

// A MotaSource backed by a host "mota-seeder" daemon (motatool serve) over a SeederLink. The device pulls
// catalog + bytes on demand (MotaSeederProto.h); the folder image is never held on the device — it streams
// through. Catalog reads (count / describe / manifest + leaves) are synchronous and rare; the per-block
// payload read used when serving is asynchronous (read_start / read_poll), so answering requests out of
// the folder never stalls the mesh loop.

namespace mesh {
namespace ota {

class SerialMotaSource : public MotaSource {
public:
  explicit SerialMotaSource(SeederLink& link) : _link(link) {}

  uint8_t count() override;
  bool    describe(uint8_t idx, MotaDesc& out) override;
  bool    read(uint8_t idx, uint32_t off, uint8_t* buf, uint32_t len) override;
  bool    read_async() const override { return true; }
  bool    read_start(uint8_t idx, uint32_t off, uint8_t* buf, uint32_t len) override;
  int     read_poll() override { return _link.poll(); }
  void    read_abort() override { _link.abort(); }

private:
  SeederLink& _link;
};

} // namespace ota
} // namespace mesh
