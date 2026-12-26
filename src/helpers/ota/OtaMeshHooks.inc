// Included INSIDE `class Mesh` (src/Mesh.h) when ENABLE_OTA is defined: the only OTA declarations the core
// mesh class carries. Kept in the OTA module so the core files hold three one-line hooks and nothing else
// (see OtaMesh.cpp for the definitions and the state, which is file-static there).

// Packet payload type used by OTA-over-LoRa. One place to change if upstream ever assigns this value.
#ifndef PAYLOAD_TYPE_OTA
  #define PAYLOAD_TYPE_OTA 0x0C
#endif

public:
  void otaBegin();                                   // from Mesh::begin()
  void otaLoop();                                    // from Mesh::loop()
  DispatcherAction otaRecv(Packet* pkt);             // from Mesh::onRecvPacket(), case PAYLOAD_TYPE_OTA
  void otaSend(const uint8_t* msg, uint16_t len);    // OtaManager -> radio (flood, lowest priority)
  uint32_t otaAirtime(uint16_t len);                 // est. on-air ms of one OTA packet (serve budget)
protected:
