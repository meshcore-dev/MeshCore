#include <gtest/gtest.h>

#include "helpers/StaticPoolPacketManager.cpp"

// a received packet held back by rxdelay has to keep the node awake until it is processed
TEST(StaticPoolPacketManager, DelayedInboundIsCountedUntilTaken) {
  StaticPoolPacketManager mgr(4);
  EXPECT_EQ(mgr.getInboundTotal(), 0);

  mesh::Packet* pkt = mgr.allocNew();
  ASSERT_NE(pkt, nullptr);
  mgr.queueInbound(pkt, 1500);
  EXPECT_EQ(mgr.getInboundTotal(), 1);
  EXPECT_EQ(mgr.getOutboundTotal(), 0);

  EXPECT_EQ(mgr.getNextInbound(1000), nullptr);   // not due yet
  EXPECT_EQ(mgr.getInboundTotal(), 1);
  EXPECT_EQ(mgr.getNextInbound(1500), pkt);
  EXPECT_EQ(mgr.getInboundTotal(), 0);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
