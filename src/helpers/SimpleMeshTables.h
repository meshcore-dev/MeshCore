#pragma once

#include <Mesh.h>

#ifdef ESP32
  #include <FS.h>
#endif

#define MAX_PACKET_HASHES  (128+32)
#define MAX_PACKET_ACKS     64
#define ACK_KEY_LEN         5     // ack_crc (4 bytes) + extended attempt byte; the random byte is left out

class SimpleMeshTables : public mesh::MeshTables {
  uint8_t _hashes[MAX_PACKET_HASHES*MAX_HASH_SIZE];
  int _next_idx;
  uint8_t _acks[MAX_PACKET_ACKS][ACK_KEY_LEN];
  uint8_t _ack_lens[MAX_PACKET_ACKS];   // bytes of the key that are valid; 0 = free entry
  int _next_ack_idx;
  uint32_t _direct_dups, _flood_dups;

  // The key of an ACK is the start of its payload, never more than ACK_KEY_LEN bytes.
  static uint8_t ackKeyLen(const mesh::Packet* packet) {
    return (packet->payload_len < ACK_KEY_LEN) ? (uint8_t)packet->payload_len : (uint8_t)ACK_KEY_LEN;
  }
  int findAck(const uint8_t* key, uint8_t len) const {
    for (int i = 0; i < MAX_PACKET_ACKS; i++) {
      if (_ack_lens[i] == len && memcmp(_acks[i], key, len) == 0) return i;
    }
    return -1;
  }

public:
  SimpleMeshTables() {
    memset(_hashes, 0, sizeof(_hashes));
    _next_idx = 0;
    memset(_acks, 0, sizeof(_acks));
    memset(_ack_lens, 0, sizeof(_ack_lens));
    _next_ack_idx = 0;
    _direct_dups = _flood_dups = 0;
  }

#ifdef ESP32
  void restoreFrom(File f) {
    f.read(_hashes, sizeof(_hashes));
    f.read((uint8_t *) &_next_idx, sizeof(_next_idx));
  }
  void saveTo(File f) {
    f.write(_hashes, sizeof(_hashes));
    f.write((const uint8_t *) &_next_idx, sizeof(_next_idx));
  }
#endif

  bool wasSeen(const mesh::Packet* packet) override {
    // ACK packets get a dedicated deduplication table:
    //
    // 1. The key is the start of the ACK payload: the ack_crc (4 bytes) and, for the 6-byte ACK a
    //    companion sends for a plain text message, the extended attempt byte. The random last byte
    //    of that ACK is left out on purpose: it only exists to make the packet hash unique. A plain
    //    byte comparison is cheaper than the SHA256 of the general path below. The attempt byte is
    //    part of the key because the CRC only covers `attempt & 3`: from the 5th attempt on, a
    //    retry of the same message would otherwise look like a duplicate of an earlier one.
    // 2. ACKs do not use up entries of the shared _hashes[] table, which dedups flood packets.
    // 3. Only as many bytes as the payload has are compared (ACKs of 4, 6 and other lengths exist);
    //    nothing is read past the payload.
    //
    // Note: wasSeen() is a pure predicate and does NOT insert. Every miss must be
    // followed by markSeen() at the call site to record the packet (see Mesh.cpp).
    if (packet->getPayloadType() == PAYLOAD_TYPE_ACK && packet->payload_len > 0) {
      int i = findAck(packet->payload, ackKeyLen(packet));
      if (i >= 0) {
        if (packet->isRouteDirect()) {
          _direct_dups++;   // keep some stats
        } else {
          _flood_dups++;
        }
        uint32_t ack = 0;   // first (up to) 4 bytes, for the log line
        memcpy(&ack, packet->payload, (packet->payload_len < 4) ? packet->payload_len : 4);
        MESH_DEBUG_PRINTLN("SimpleMeshTables::wasSeen(): ACK already seen (crc=%08x)", (unsigned)ack);
        return true;
      }
      return false;
    }

    packet->calculatePacketHash();

    const uint8_t* sp = _hashes;
    for (int i = 0; i < MAX_PACKET_HASHES; i++, sp += MAX_HASH_SIZE) {
      if (memcmp(packet->hash, sp, MAX_HASH_SIZE) == 0) {
        if (packet->isRouteDirect()) {
          _direct_dups++;
        } else {
          _flood_dups++;
        }
        return true;
      }
    }
    return false;
  }

  void markSeen(const mesh::Packet* packet) override {
    if (packet->getPayloadType() == PAYLOAD_TYPE_ACK && packet->payload_len > 0) {
      uint8_t len = ackKeyLen(packet);
      memset(_acks[_next_ack_idx], 0, ACK_KEY_LEN);
      memcpy(_acks[_next_ack_idx], packet->payload, len);
      _ack_lens[_next_ack_idx] = len;
      _next_ack_idx = (_next_ack_idx + 1) % MAX_PACKET_ACKS;  // cyclic table
      return;
    }

    packet->calculatePacketHash();
    memcpy(&_hashes[_next_idx * MAX_HASH_SIZE], packet->hash, MAX_HASH_SIZE);
    _next_idx = (_next_idx + 1) % MAX_PACKET_HASHES;  // cyclic table
  }

  void clear(const mesh::Packet* packet) override {
    if (packet->getPayloadType() == PAYLOAD_TYPE_ACK && packet->payload_len > 0) {
      int i = findAck(packet->payload, ackKeyLen(packet));
      if (i >= 0) _ack_lens[i] = 0;
    } else {
      packet->calculatePacketHash();

      uint8_t* sp = _hashes;
      for (int i = 0; i < MAX_PACKET_HASHES; i++, sp += MAX_HASH_SIZE) {
        if (memcmp(packet->hash, sp, MAX_HASH_SIZE) == 0) { 
          memset(sp, 0, MAX_HASH_SIZE);
          break;
        }
      }
    }
  }

  uint32_t getNumDirectDups() const { return _direct_dups; }
  uint32_t getNumFloodDups() const { return _flood_dups; }

  void resetStats() { _direct_dups = _flood_dups = 0; }
};
