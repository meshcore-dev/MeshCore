#include <gtest/gtest.h>
#include <string.h>

#include "Dispatcher.cpp"
#include "Mesh.cpp"
#include "helpers/SimpleMeshTables.h"

using namespace mesh;

namespace mesh {

Identity::Identity() {
  memset(pub_key, 0, sizeof(pub_key));
}

bool Identity::verify(const uint8_t*, const uint8_t*, int) const {
  return true;
}

LocalIdentity::LocalIdentity() : Identity() {
  memset(prv_key, 0, sizeof(prv_key));
}

void LocalIdentity::sign(uint8_t* sig, const uint8_t*, int) const {
  memset(sig, 0x5A, SIGNATURE_SIZE);
}

void LocalIdentity::calcSharedSecret(uint8_t* secret, const uint8_t*) const {
  memset(secret, 0x11, PUB_KEY_SIZE);
}

}

// ── Packet::readFrom ──────────────────────────────────────────────────────────

static void fill_direct_ack(Packet* pkt, uint8_t path_count, uint8_t payload_n) {
  pkt->header = ROUTE_TYPE_DIRECT | (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT);
  pkt->path_len = path_count;  // hash_size 1
  memset(pkt->path, 0xA5, path_count);
  pkt->payload_len = payload_n;
  for (uint8_t i = 0; i < payload_n; i++) pkt->payload[i] = (uint8_t)(0x10 + i);
}

TEST(PacketReadFrom, RejectsEmptyAndOneByte) {
  Packet pkt;
  uint8_t buf[4] = {0};
  EXPECT_FALSE(pkt.readFrom(buf, 0));
  EXPECT_FALSE(pkt.readFrom(buf, 1));
}

TEST(PacketReadFrom, RejectsHeaderAndPathLenWithoutPayload) {
  Packet pkt;
  uint8_t buf[2] = {(uint8_t)(ROUTE_TYPE_DIRECT | (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT)), 0};
  EXPECT_FALSE(pkt.readFrom(buf, 2));
}

TEST(PacketReadFrom, AcceptsMinimalDirectPacket) {
  Packet src;
  fill_direct_ack(&src, 0, 1);
  uint8_t raw[8];
  uint8_t n = src.writeTo(raw);

  Packet dst;
  ASSERT_TRUE(dst.readFrom(raw, n));
  EXPECT_EQ(src.header, dst.header);
  EXPECT_EQ(src.path_len, dst.path_len);
  EXPECT_EQ(src.payload_len, dst.payload_len);
  EXPECT_EQ(src.payload[0], dst.payload[0]);
}

TEST(PacketReadFrom, RejectsTruncatedPathBytes) {
  Packet src;
  fill_direct_ack(&src, 5, 4);
  uint8_t raw[64];
  uint8_t n = src.writeTo(raw);
  ASSERT_GT(n, 4);

  Packet dst;
  EXPECT_FALSE(dst.readFrom(raw, 4));
}

TEST(PacketReadFrom, RejectsTruncatedTransportCodes) {
  Packet src;
  src.header = ROUTE_TYPE_TRANSPORT_DIRECT | (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT);
  src.transport_codes[0] = 0x1111;
  src.transport_codes[1] = 0x2222;
  src.path_len = 0;
  src.payload_len = 4;
  memset(src.payload, 0x33, 4);

  uint8_t raw[32];
  uint8_t n = src.writeTo(raw);
  ASSERT_GE(n, 7);

  Packet dst;
  EXPECT_FALSE(dst.readFrom(raw, 1));
  EXPECT_FALSE(dst.readFrom(raw, 5));
  EXPECT_FALSE(dst.readFrom(raw, 6));
  ASSERT_TRUE(dst.readFrom(raw, n));
  EXPECT_EQ(src.transport_codes[0], dst.transport_codes[0]);
  EXPECT_EQ(src.transport_codes[1], dst.transport_codes[1]);
}

TEST(PacketReadFrom, RoundTripLongPathAndPayload) {
  Packet src;
  fill_direct_ack(&src, 63, 8);
  uint8_t raw[128];
  uint8_t n = src.writeTo(raw);

  Packet dst;
  ASSERT_TRUE(dst.readFrom(raw, n));
  EXPECT_EQ(63, dst.getPathHashCount());
  EXPECT_EQ(8, dst.payload_len);
  EXPECT_EQ(0, memcmp(src.path, dst.path, 63));
}

TEST(PacketReadFrom, RejectsInvalidPathLenEncoding) {
  Packet pkt;
  uint8_t buf[4] = {(uint8_t)(ROUTE_TYPE_DIRECT | (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT)), 0xC0, 0x01};
  EXPECT_FALSE(pkt.readFrom(buf, 3));
}

// ── Packet::copyPath ──────────────────────────────────────────────────────────

TEST(PacketCopyPath, CopiesValidPathAndReturnsPathLen) {
  uint8_t src[8] = {1, 2, 3, 4, 5, 6, 7, 8};
  uint8_t dest[MAX_PATH_SIZE];
  memset(dest, 0xFF, sizeof(dest));
  EXPECT_EQ(5, Packet::copyPath(dest, src, 5));
  EXPECT_EQ(0, memcmp(dest, src, 5));
}

TEST(PacketCopyPath, EmptyPathIsNotAnError) {
  uint8_t dest[MAX_PATH_SIZE];
  EXPECT_EQ(0, Packet::copyPath(dest, dest, 0));
  EXPECT_EQ(0x40, Packet::copyPath(dest, dest, 0x40));
}

TEST(PacketCopyPath, OversizedPathReturnsZero) {
  uint8_t src[MAX_PATH_SIZE];
  uint8_t dest[MAX_PATH_SIZE];
  memset(src, 0x7E, sizeof(src));
  memset(dest, 0x11, sizeof(dest));
  EXPECT_EQ(0, Packet::copyPath(dest, src, 0xBF));
  EXPECT_EQ(0x11, dest[0]);
}

// ── Mesh TRACE hop cap and sendDirect ─────────────────────────────────────────

class FakeRadio : public Radio {
public:
  int recvRaw(uint8_t*, int) override { return 0; }
  uint32_t getEstAirtimeFor(int) override { return 10; }
  float packetScore(float, int) override { return 1.0f; }
  bool startSendRaw(const uint8_t*, int) override { return true; }
  bool isSendComplete() override { return true; }
  void onSendFinished() override {}
  bool isInRecvMode() const override { return true; }
};

class FakeMillis : public MillisecondClock {
public:
  unsigned long getMillis() override { return 1000; }
};

class FakeRNG : public RNG {
public:
  void random(uint8_t* dest, size_t sz) override { memset(dest, 0x01, sz); }
};

class FakeRTC : public RTCClock {
public:
  uint32_t getCurrentTime() override { return 0; }
  void setCurrentTime(uint32_t) override {}
};

class TestPacketManager : public PacketManager {
  Packet pool[8];
  bool used[8] = {};
  Packet* outbound[8] = {};
  int n_out = 0;
public:
  Packet* allocNew() override {
    for (int i = 0; i < 8; i++) {
      if (!used[i]) {
        used[i] = true;
        return &pool[i];
      }
    }
    return nullptr;
  }
  void free(Packet* p) override {
    for (int i = 0; i < 8; i++) {
      if (&pool[i] == p) {
        used[i] = false;
        return;
      }
    }
  }
  void queueOutbound(Packet* p, uint8_t, uint32_t) override { outbound[n_out++] = p; }
  Packet* getNextOutbound(uint32_t) override { return nullptr; }
  int getOutboundCount(uint32_t) const override { return n_out; }
  int getOutboundTotal() const override { return n_out; }
  int getFreeCount() const override {
    int n = 0;
    for (int i = 0; i < 8; i++) if (!used[i]) n++;
    return n;
  }
  Packet* getOutboundByIdx(int i) override { return (i >= 0 && i < n_out) ? outbound[i] : nullptr; }
  Packet* removeOutboundByIdx(int) override { return nullptr; }
  void queueInbound(Packet*, uint32_t) override {}
  Packet* getNextInbound(uint32_t) override { return nullptr; }
};

class TestMesh : public Mesh {
public:
  TestMesh(Radio& radio, MillisecondClock& ms, RNG& rng, RTCClock& rtc, PacketManager& mgr, MeshTables& tables)
    : Mesh(radio, ms, rng, rtc, mgr, tables) {}
  using Mesh::onRecvPacket;
  bool allowPacketForward(const Packet*) override { return true; }
  int traces = 0;
  uint8_t last_trace_len = 0;
  void onTraceRecv(Packet*, uint32_t, uint32_t, uint8_t, const uint8_t*, const uint8_t*, uint8_t path_len) override {
    traces++;
    last_trace_len = path_len;
  }
};

struct MeshHarness {
  FakeRadio radio;
  FakeMillis ms;
  FakeRNG rng;
  FakeRTC rtc;
  TestPacketManager mgr;
  SimpleMeshTables tables;
  TestMesh mesh;
  MeshHarness() : mesh(radio, ms, rng, rtc, mgr, tables) {
    mesh.self_id.pub_key[0] = 0xAB;
  }
};

static Packet makeTrace(uint16_t hop_count, uint8_t remaining_hashes, uint8_t match_at) {
  Packet pkt;
  pkt.header = ROUTE_TYPE_DIRECT | (PAYLOAD_TYPE_TRACE << PH_TYPE_SHIFT);
  pkt.path_len = hop_count;
  memset(pkt.path, 0, sizeof(pkt.path));
  memset(pkt.payload, 0, sizeof(pkt.payload));
  pkt.payload[8] = 0;  // flags: path_sz = 0 => 1-byte hashes
  memset(&pkt.payload[9], 0x00, remaining_hashes);
  if (match_at < remaining_hashes) pkt.payload[9 + match_at] = 0xAB;
  pkt.payload_len = 9 + remaining_hashes;
  return pkt;
}

TEST(TraceHopCap, SixtyThirdHopStillForwards) {
  MeshHarness h;
  Packet pkt = makeTrace(62, 63, 62);
  DispatcherAction action = h.mesh.onRecvPacket(&pkt);
  EXPECT_NE(ACTION_RELEASE, action);
  EXPECT_EQ(63, pkt.path_len);
  EXPECT_EQ(0, h.mesh.traces);
}

TEST(TraceHopCap, SixtyFourthHopIsReleased) {
  MeshHarness h;
  Packet pkt = makeTrace(63, 64, 63);
  DispatcherAction action = h.mesh.onRecvPacket(&pkt);
  EXPECT_EQ(ACTION_RELEASE, action);
  EXPECT_EQ(63, pkt.path_len);
  EXPECT_EQ(0, h.mesh.traces);
}

TEST(TraceHopCap, FinishedSixtyThreeHopTraceStillDelivered) {
  MeshHarness h;
  Packet pkt = makeTrace(63, 63, 0);
  DispatcherAction action = h.mesh.onRecvPacket(&pkt);
  EXPECT_EQ(ACTION_RELEASE, action);
  EXPECT_EQ(1, h.mesh.traces);
  EXPECT_EQ(63, h.mesh.last_trace_len);
}

TEST(SendDirect, TraceOverflowReleasesPacketAndReturnsFalse) {
  MeshHarness h;
  int free_before = h.mgr.getFreeCount();
  Packet* pkt = h.mesh.createTrace(0x11111111, 0x22222222, 0);
  ASSERT_NE(nullptr, pkt);
  EXPECT_EQ(free_before - 1, h.mgr.getFreeCount());

  uint8_t path[176];
  memset(path, 0x5A, sizeof(path));
  EXPECT_FALSE(h.mesh.sendDirect(pkt, path, 176));
  EXPECT_EQ(free_before, h.mgr.getFreeCount());
  EXPECT_EQ(0, h.mgr.getOutboundTotal());
}

TEST(SendDirect, TraceWithinLimitIsQueued) {
  MeshHarness h;
  Packet* pkt = h.mesh.createTrace(1, 2, 0);
  ASSERT_NE(nullptr, pkt);
  uint8_t path[10];
  memset(path, 0x11, sizeof(path));
  EXPECT_TRUE(h.mesh.sendDirect(pkt, path, 10));
  EXPECT_EQ(1, h.mgr.getOutboundTotal());
  EXPECT_EQ(19, pkt->payload_len);
  EXPECT_EQ(0, pkt->path_len);
}

TEST(SendDirect, InvalidPathIsReleasedAndReturnsFalse) {
  MeshHarness h;
  int free_before = h.mgr.getFreeCount();
  Packet* pkt = h.mesh.obtainNewPacket();
  ASSERT_NE(nullptr, pkt);
  pkt->header = PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT;
  pkt->payload_len = 4;

  uint8_t dummy[MAX_PATH_SIZE];
  memset(dummy, 0x22, sizeof(dummy));
  EXPECT_FALSE(h.mesh.sendDirect(pkt, dummy, 0xBF));
  EXPECT_EQ(free_before, h.mgr.getFreeCount());
  EXPECT_EQ(0, h.mgr.getOutboundTotal());
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
