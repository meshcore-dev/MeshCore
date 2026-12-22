#include <gtest/gtest.h>
#include <cstring>
#include <memory>
#include <vector>
#include <ed_25519.h>

#include "Dispatcher.cpp"
#include "Mesh.cpp"
#include "helpers/AdvertDataHelpers.cpp"
#include "helpers/BaseChatMesh.cpp"

void StrHelper::strncpy(char* dest, const char* src, size_t buf_sz) {
  if (buf_sz == 0) return;
  std::strncpy(dest, src, buf_sz - 1);
  dest[buf_sz - 1] = 0;
}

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
  memset(sig, 0, SIGNATURE_SIZE);
}

void LocalIdentity::calcSharedSecret(uint8_t* secret, const uint8_t* other_pub_key) const {
  ed25519_key_exchange(secret, other_pub_key, prv_key);
}

}  // namespace mesh

namespace {

class DummyRadio : public mesh::Radio {
public:
  int recvRaw(uint8_t*, int) override { return 0; }
  uint32_t getEstAirtimeFor(int) override { return 10; }
  float packetScore(float, int) override { return 1.0f; }
  bool startSendRaw(const uint8_t*, int) override { return true; }
  bool isSendComplete() override { return true; }
  void onSendFinished() override {}
  bool isInRecvMode() const override { return true; }
};

class DummyMillisecondClock : public mesh::MillisecondClock {
public:
  unsigned long getMillis() override { return 1000; }
};

class DummyRNG : public mesh::RNG {
public:
  void random(uint8_t* dest, size_t len) override { memset(dest, 0x42, len); }
};

class DummyRTCClock : public mesh::RTCClock {
  uint32_t _now = 1700000000;
public:
  uint32_t getCurrentTime() override { return _now; }
  void setCurrentTime(uint32_t time) override { _now = time; }
};

class DummyPacketManager : public mesh::PacketManager {
public:
  std::vector<std::unique_ptr<mesh::Packet>> pool;
  std::vector<mesh::Packet*> sent;
  mesh::Packet* allocNew() override {
    pool.emplace_back(new mesh::Packet());
    return pool.back().get();
  }
  void free(mesh::Packet*) override {}
  void queueOutbound(mesh::Packet* pkt, uint8_t, uint32_t) override { sent.push_back(pkt); }
  mesh::Packet* getNextOutbound(uint32_t) override { return nullptr; }
  int getOutboundCount(uint32_t) const override { return 0; }
  int getOutboundTotal() const override { return 0; }
  int getFreeCount() const override { return 16; }
  mesh::Packet* getOutboundByIdx(int) override { return nullptr; }
  mesh::Packet* removeOutboundByIdx(int) override { return nullptr; }
  void queueInbound(mesh::Packet*, uint32_t) override {}
  mesh::Packet* getNextInbound(uint32_t) override { return nullptr; }
};

class DummyMeshTables : public mesh::MeshTables {
public:
  bool wasSeen(const mesh::Packet*) override { return false; }
  void markSeen(const mesh::Packet*) override {}
  void clear(const mesh::Packet*) override {}
};

class TestChatMesh : public BaseChatMesh {
public:
  int messages_received = 0;
  int binary_received = 0;
  bool accept_binary = true;
  std::vector<uint8_t> last_binary;

  TestChatMesh(mesh::Radio& radio, mesh::MillisecondClock& ms, mesh::RNG& rng,
               mesh::RTCClock& rtc, mesh::PacketManager& mgr, mesh::MeshTables& tables)
      : BaseChatMesh(radio, ms, rng, rtc, mgr, tables) {}

  void onDiscoveredContact(ContactInfo&, bool, uint8_t, const uint8_t*) override {}
  ContactInfo* processAck(const uint8_t*) override { return nullptr; }
  void onContactPathUpdated(const ContactInfo&) override {}
  void onMessageRecv(const ContactInfo&, mesh::Packet*, uint32_t, const char*) override {
    messages_received++;
  }
  bool onBinaryMessageRecv(const ContactInfo&, mesh::Packet*, uint32_t, const uint8_t* data, size_t len) override {
    binary_received++;
    last_binary.assign(data, data + len);
    return accept_binary;
  }
  void onCommandDataRecv(const ContactInfo&, mesh::Packet*, uint32_t, const char*) override {}
  void onCLICommandRecv(const ContactInfo&, mesh::Packet*, uint32_t, const char*, char*) override {}
  void onSignedMessageRecv(const ContactInfo&, mesh::Packet*, uint32_t, const uint8_t*, const char*) override {}
  void onChannelMessageRecv(const mesh::GroupChannel&, mesh::Packet*, uint32_t, const char*) override {}
  uint8_t onContactRequest(const ContactInfo&, uint32_t, const uint8_t*, uint8_t, uint8_t*) override { return 0; }
  void onContactResponse(const ContactInfo&, const uint8_t*, uint8_t) override {}
  uint32_t calcFloodTimeoutMillisFor(uint32_t) const override { return 1000; }
  uint32_t calcDirectTimeoutMillisFor(uint32_t, uint8_t) const override { return 1000; }
  void onSendTimeout() override {}

  using BaseChatMesh::resetContacts;
  using BaseChatMesh::searchPeersByHash;
  using BaseChatMesh::getPeerSharedSecret;
  using BaseChatMesh::onPeerDataRecv;
};

struct MeshFixture {
  DummyRadio radio;
  DummyMillisecondClock ms;
  DummyRNG rng;
  DummyRTCClock rtc;
  DummyPacketManager mgr;
  DummyMeshTables tables;
  TestChatMesh chat{radio, ms, rng, rtc, mgr, tables};
};

}  // namespace

// NOTE: the native AES mock doesn't produce real output, so these tests hand the decrypted plaintext
//       straight to onPeerDataRecv(), and compare its ACK with the one sendMessage() told the sender to expect.
class BinaryMessages : public ::testing::Test {
protected:
  static constexpr uint32_t TIMESTAMP = 1700000001;
  MeshFixture alice, bob;

  static ContactInfo makeContact(const mesh::Identity& id) {
    ContactInfo c;
    memset(&c, 0, sizeof(c));
    c.type = ADV_TYPE_CHAT;
    c.lastmod = 1;
    c.id = id;
    c.out_path_len = 0;   // direct, zero hop
    return c;
  }

  void SetUp() override {
    for (int i = 0; i < PUB_KEY_SIZE; i++) {
      alice.chat.self_id.pub_key[i] = 0x10 + i;
      bob.chat.self_id.pub_key[i] = 0x80 + i;
    }
    ASSERT_TRUE(alice.chat.addContact(makeContact(bob.chat.self_id)));
    ASSERT_TRUE(bob.chat.addContact(makeContact(alice.chat.self_id)));
  }

  static std::vector<uint8_t> makeBinary(const std::vector<uint8_t>& blob) {
    std::vector<uint8_t> msg = { 0xFF, 0xFF, (uint8_t)blob.size() };
    msg.insert(msg.end(), blob.begin(), blob.end());
    return msg;
  }

  int send(const std::vector<uint8_t>& msg, uint8_t attempt, uint32_t& expected_ack) {
    uint32_t est_timeout;
    ContactInfo* to = alice.chat.lookupContactByPubKey(bob.chat.self_id.pub_key, PUB_KEY_SIZE);
    return alice.chat.sendMessage(*to, TIMESTAMP, attempt, (const char*)msg.data(), expected_ack, est_timeout,
                                  TXT_TYPE_BINARY, (int)msg.size());
  }

  // deliver to bob, zero-padded to cipher block size
  void deliver(uint8_t txt_type, const std::vector<uint8_t>& msg, uint8_t attempt = 0) {
    uint8_t data[MAX_PACKET_PAYLOAD];
    memset(data, 0xEE, sizeof(data));   // simulate uninitialised bytes after the decrypted data
    uint32_t timestamp = TIMESTAMP;
    memcpy(data, &timestamp, 4);
    data[4] = (txt_type << 2) | (attempt & 3);
    memcpy(&data[5], msg.data(), msg.size());
    size_t len = 5 + msg.size();
    if (attempt > 3) { data[len++] = 0; data[len++] = attempt; }
    while (len % CIPHER_BLOCK_SIZE != 0) data[len++] = 0;

    mesh::Packet pkt;
    pkt.header = ROUTE_TYPE_DIRECT | (PAYLOAD_TYPE_TXT_MSG << PH_TYPE_SHIFT);
    pkt.path_len = 0;
    uint8_t secret[PUB_KEY_SIZE] = { 0 };
    ASSERT_EQ(1, bob.chat.searchPeersByHash(alice.chat.self_id.pub_key));
    bob.chat.onPeerDataRecv(&pkt, PAYLOAD_TYPE_TXT_MSG, 0, secret, data, len);
  }

  void expectAck(uint32_t expected_ack) {
    ASSERT_FALSE(bob.mgr.sent.empty());
    mesh::Packet* ack = bob.mgr.sent.back();
    ASSERT_EQ(PAYLOAD_TYPE_ACK, ack->getPayloadType());
    EXPECT_EQ(0, memcmp(ack->payload, &expected_ack, 4));
  }
};

TEST_F(BinaryMessages, DeliversZerosAndNonUtf8AndAcks) {
  auto msg = makeBinary({ 0x00, 0x01, 0x00, 0xFF, 0xC0, 0x80, 0x00, 0x00 });   // incl. trailing zeros
  uint32_t expected_ack;
  ASSERT_EQ(MSG_SEND_SENT_DIRECT, send(msg, 0, expected_ack));
  deliver(TXT_TYPE_BINARY, msg);
  EXPECT_EQ(1, bob.chat.binary_received);
  EXPECT_EQ(0, bob.chat.messages_received);
  EXPECT_EQ(msg, bob.chat.last_binary);
  expectAck(expected_ack);
}

TEST_F(BinaryMessages, EmptyBlobIsAllowed) {
  auto msg = makeBinary({});
  uint32_t expected_ack;
  ASSERT_EQ(MSG_SEND_SENT_DIRECT, send(msg, 0, expected_ack));
  deliver(TXT_TYPE_BINARY, msg);
  EXPECT_EQ(msg, bob.chat.last_binary);
  expectAck(expected_ack);
}

TEST_F(BinaryMessages, ExtendedAttemptIsNotPartOfBlob) {
  auto msg = makeBinary({ 1, 0, 2 });
  uint32_t expected_ack;
  ASSERT_EQ(MSG_SEND_SENT_DIRECT, send(msg, 6, expected_ack));
  deliver(TXT_TYPE_BINARY, msg, 6);
  EXPECT_EQ(msg, bob.chat.last_binary);
  expectAck(expected_ack);
  EXPECT_EQ(6, bob.mgr.sent.back()->payload[4]);
}

TEST_F(BinaryMessages, AttemptByteIsZeroWhenMessageFillsCipherBlock) {
  deliver(TXT_TYPE_BINARY, makeBinary(std::vector<uint8_t>(8, 0xAB)));   // 5 + 3 + 8 = 16
  ASSERT_EQ(1u, bob.mgr.sent.size());
  EXPECT_EQ(0, bob.mgr.sent.back()->payload[4]);

  deliver(TXT_TYPE_PLAIN, std::vector<uint8_t>(11, 'a'));   // 5 + 11 = 16
  ASSERT_EQ(2u, bob.mgr.sent.size());
  EXPECT_EQ(0, bob.mgr.sent.back()->payload[4]);
}

TEST_F(BinaryMessages, SizeLimits) {
  uint32_t expected_ack;
  auto largest = makeBinary(std::vector<uint8_t>(MAX_TEXT_LEN - BINARY_MSG_HEADER_SIZE, 0xAB));
  ASSERT_EQ(MSG_SEND_SENT_DIRECT, send(largest, 0, expected_ack));
  deliver(TXT_TYPE_BINARY, largest);
  EXPECT_EQ(largest, bob.chat.last_binary);
  expectAck(expected_ack);

  auto too_big = makeBinary(std::vector<uint8_t>(MAX_TEXT_LEN - BINARY_MSG_HEADER_SIZE + 1, 0xAB));
  EXPECT_EQ(MSG_SEND_FAILED, send(too_big, 0, expected_ack));
}

TEST_F(BinaryMessages, MalformedLengthIsDroppedWithoutAck) {
  deliver(TXT_TYPE_BINARY, { 0xFF, 0xFF, 9, 1, 2 });     // one more than fits in the block
  deliver(TXT_TYPE_BINARY, { 0xFF, 0xFF, 255, 1, 2 });
  EXPECT_EQ(0, bob.chat.binary_received);
  EXPECT_TRUE(bob.mgr.sent.empty());
}

TEST_F(BinaryMessages, ReservedDataTypeIsDroppedWithoutAck) {
  deliver(TXT_TYPE_BINARY, { 0x00, 0x00, 2, 1, 2 });
  EXPECT_EQ(0, bob.chat.binary_received);
  EXPECT_TRUE(bob.mgr.sent.empty());
}

TEST_F(BinaryMessages, SendRejectsInvalidContent) {
  uint32_t expected_ack, est_timeout;
  EXPECT_EQ(MSG_SEND_FAILED, send({ 0xFF, 0xFF }, 0, expected_ack));             // no header
  EXPECT_EQ(MSG_SEND_FAILED, send({ 0xFF, 0xFF, 3, 1, 2 }, 0, expected_ack));    // data_len too long
  EXPECT_EQ(MSG_SEND_FAILED, send({ 0xFF, 0xFF, 1, 1, 2 }, 0, expected_ack));    // data_len too short
  EXPECT_EQ(MSG_SEND_FAILED, send({ 0x00, 0x00, 2, 1, 2 }, 0, expected_ack));    // reserved data_type

  ContactInfo* to = alice.chat.lookupContactByPubKey(bob.chat.self_id.pub_key, PUB_KEY_SIZE);
  EXPECT_EQ(MSG_SEND_FAILED, alice.chat.sendMessage(*to, TIMESTAMP, 0, "\xFF\xFF\x01\x01", expected_ack, est_timeout,
                                                    TXT_TYPE_BINARY));   // text_len is required
  EXPECT_TRUE(alice.mgr.sent.empty());
}

TEST_F(BinaryMessages, UnhandledIsNotAcked) {
  bob.chat.accept_binary = false;
  deliver(TXT_TYPE_BINARY, makeBinary({ 1, 2, 3 }));
  EXPECT_EQ(1, bob.chat.binary_received);
  EXPECT_TRUE(bob.mgr.sent.empty());
}

TEST_F(BinaryMessages, PlainTextIsUnchanged) {
  uint32_t expected_ack, est_timeout;
  ContactInfo* to = alice.chat.lookupContactByPubKey(bob.chat.self_id.pub_key, PUB_KEY_SIZE);
  ASSERT_EQ(MSG_SEND_SENT_DIRECT, alice.chat.sendMessage(*to, TIMESTAMP, 0, "hello", expected_ack, est_timeout));
  deliver(TXT_TYPE_PLAIN, { 'h', 'e', 'l', 'l', 'o' });
  EXPECT_EQ(1, bob.chat.messages_received);
  EXPECT_EQ(0, bob.chat.binary_received);
  expectAck(expected_ack);
}

TEST_F(BinaryMessages, PlainTextStillRejectsBinary) {
  deliver(TXT_TYPE_PLAIN, { 0x01, 0xFF, 0xC0 });
  EXPECT_EQ(0, bob.chat.messages_received);
  EXPECT_TRUE(bob.mgr.sent.empty());
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
