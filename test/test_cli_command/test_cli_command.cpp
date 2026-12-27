#include <gtest/gtest.h>

#include <string.h>
#include <helpers/CliCommand.h>

TEST(CliCommand, GetAndSetNames) {
  char reply[160] = "";
  CliCommand get("get radio  ", reply, sizeof(reply));
  EXPECT_TRUE(get.isGet("radio"));
  EXPECT_FALSE(get.isGet("rad"));
  EXPECT_FALSE(get.isGet("radio.rxgain"));
  EXPECT_FALSE(get.isSet("radio"));

  CliCommand set("set  tx  22 ", reply, sizeof(reply));
  EXPECT_FALSE(set.isGet("tx"));
  EXPECT_FALSE(set.isSet("t"));
  EXPECT_FALSE(set.isSet("txdelay"));
  EXPECT_TRUE(set.isSet("tx"));
  EXPECT_STREQ("22 ", set.arg());

  CliCommand no_value("set tx", reply, sizeof(reply));
  EXPECT_TRUE(no_value.isSet("tx"));
  EXPECT_STREQ("", no_value.arg());

  const char* others[] = { "", "get", "set", "gettx", "settx 1", "tx", "tx 1", "forget tx" };
  for (const char* command : others) {
    CliCommand other(command, reply, sizeof(reply));
    EXPECT_FALSE(other.isGet("tx")) << command;
    EXPECT_FALSE(other.isSet("tx")) << command;
  }
  EXPECT_STREQ("", reply);
}

TEST(CliCommand, IntegerVars) {
  char reply[160] = "";
  uint8_t n = 5;
  CliCommand get("get flood.max", reply, sizeof(reply));
  EXPECT_FALSE(get.var("flood", n, 0, 64));
  EXPECT_STREQ("", reply);
  EXPECT_TRUE(get.var("flood.max", n, 0, 64));
  EXPECT_FALSE(get.isChanged());
  EXPECT_STREQ("> 5", reply);

  CliCommand set("set flood.max 64", reply, sizeof(reply));
  EXPECT_TRUE(set.var("flood.max", n, 0, 64));
  EXPECT_TRUE(set.isChanged());
  EXPECT_EQ(64, n);
  EXPECT_STREQ("OK", reply);

  const char* bad[] = { "set flood.max", "set flood.max 65", "set flood.max 256", "set flood.max 1x" };
  for (const char* command : bad) {
    CliCommand cmd(command, reply, sizeof(reply));
    EXPECT_TRUE(cmd.var("flood.max", n, 0, 64)) << command;
    EXPECT_FALSE(cmd.isChanged()) << command;
    EXPECT_EQ(64, n) << command;
    EXPECT_STREQ("Error, must be 0-64", reply) << command;
  }

  int8_t dbm = -3;
  CliCommand get_tx("get tx", reply, sizeof(reply));
  EXPECT_TRUE(get_tx.var("tx", dbm, -9, 30));
  EXPECT_STREQ("> -3", reply);
  CliCommand bad_tx("set tx 31", reply, sizeof(reply));
  EXPECT_TRUE(bad_tx.var("tx", dbm, -9, 30));
  EXPECT_EQ(-3, dbm);
  EXPECT_STREQ("Error, must be from -9 to 30", reply);
}

TEST(CliCommand, FloatAndOnOffVars) {
  char reply[160] = "";
  float f = 0.5f;
  CliCommand get("get af", reply, sizeof(reply));
  EXPECT_TRUE(get.var("af", f, 0, 9));
  EXPECT_STREQ("> 0.5", reply);
  CliCommand nan("set af nan", reply, sizeof(reply));
  EXPECT_TRUE(nan.var("af", f, 0, 9, "ERROR: af must be 0-9"));
  EXPECT_FALSE(nan.isChanged());
  EXPECT_EQ(0.5f, f);
  EXPECT_STREQ("ERROR: af must be 0-9", reply);

  bool enabled = false;
  CliCommand on("set cad on ", reply, sizeof(reply));
  EXPECT_TRUE(on.var("cad", enabled));
  EXPECT_TRUE(on.isChanged());
  EXPECT_TRUE(enabled);
  EXPECT_STREQ("OK", reply);
  CliCommand bad("set cad 0", reply, sizeof(reply));
  EXPECT_TRUE(bad.var("cad", enabled));
  EXPECT_FALSE(bad.isChanged());
  EXPECT_TRUE(enabled);
  EXPECT_STREQ("Error: state must be on or off", reply);
  CliCommand get_cad("get cad", reply, sizeof(reply));
  EXPECT_TRUE(get_cad.var("cad", enabled));
  EXPECT_STREQ("> on", reply);
}

TEST(CliCommand, WiderVars) {
  char reply[160] = "";
  uint32_t baud = 115200;
  uint16_t delay = 500;
  double lat = 48.5;
  CliCommand get("get bridge.baud", reply, sizeof(reply));
  EXPECT_TRUE(get.var("bridge.baud", baud, 9600, 115200));
  EXPECT_STREQ("> 115200", reply);
  CliCommand set_delay("set bridge.delay 10000", reply, sizeof(reply));
  EXPECT_TRUE(set_delay.var("bridge.delay", delay, 0, 10000));
  EXPECT_EQ(10000, delay);
  CliCommand bad_delay("set bridge.delay 65537", reply, sizeof(reply));
  EXPECT_TRUE(bad_delay.var("bridge.delay", delay, 0, 10000));
  EXPECT_FALSE(bad_delay.isChanged());
  EXPECT_EQ(10000, delay);
  CliCommand set_lat("set lat -90", reply, sizeof(reply));
  EXPECT_TRUE(set_lat.var("lat", lat, -90, 90));
  EXPECT_EQ(-90, lat);
  CliCommand bad_lat("set lat 90.1", reply, sizeof(reply));
  EXPECT_TRUE(bad_lat.var("lat", lat, -90, 90));
  EXPECT_EQ(-90, lat);
  EXPECT_STREQ("Error, must be from -90 to 90", reply);
}

TEST(CliCommand, Commands) {
  char reply[160] = "";
  CliCommand reboot("reboot ", reply, sizeof(reply));
  EXPECT_TRUE(reboot.is("reboot"));
  EXPECT_FALSE(reboot.is("re"));
  CliCommand junk("rebootx", reply, sizeof(reply));
  EXPECT_FALSE(junk.is("reboot"));
  CliCommand args("time 5", reply, sizeof(reply));
  EXPECT_FALSE(args.is("time"));
  EXPECT_FALSE(args.isCommand("tim"));
  EXPECT_TRUE(args.isCommand("time"));
  EXPECT_STREQ("5", args.arg());
}

TEST(CliCommand, TextKeepsSpacesAndTellsMissingFromEmpty) {
  char reply[160] = "";
  CliCommand spaces("set name  a b ", reply, sizeof(reply));
  EXPECT_TRUE(spaces.isSet("name"));
  EXPECT_STREQ(" a b ", spaces.text());
  CliCommand empty("set name ", reply, sizeof(reply));
  EXPECT_TRUE(empty.isSet("name"));
  EXPECT_STREQ("", empty.text());
  CliCommand missing("set name", reply, sizeof(reply));
  EXPECT_TRUE(missing.isSet("name"));
  EXPECT_EQ(nullptr, missing.text());
}

TEST(CliCommand, Options) {
  const char* names = "none|share|prefs";
  char reply[160] = "";
  uint8_t value = 2;
  CliCommand get("get advert.loc", reply, sizeof(reply));
  EXPECT_TRUE(get.option("advert.loc", value, names, "bad"));
  EXPECT_STREQ("> prefs", reply);
  value = 3;
  EXPECT_TRUE(get.option("advert.loc", value, names, "bad"));
  EXPECT_STREQ("bad", reply);

  CliCommand set("set advert.loc share ", reply, sizeof(reply));
  EXPECT_TRUE(set.option("advert.loc", value, names, "bad"));
  EXPECT_TRUE(set.isChanged());
  EXPECT_EQ(1, value);
  EXPECT_STREQ("OK", reply);

  const char* bad[] = { "set advert.loc", "set advert.loc shar", "set advert.loc shares", "set advert.loc none|share",
                        "set advert.loc |", "set advert.loc share x" };
  for (const char* command : bad) {
    CliCommand cmd(command, reply, sizeof(reply));
    EXPECT_TRUE(cmd.option("advert.loc", value, names, "bad")) << command;
    EXPECT_FALSE(cmd.isChanged()) << command;
    EXPECT_EQ(1, value) << command;
    EXPECT_STREQ("bad", reply) << command;
  }
}

TEST(CliCommand, OkAndFail) {
  char reply[160] = "";
  CliCommand cmd("set x 1", reply, sizeof(reply));
  cmd.ok("OK - %d", 5);
  EXPECT_TRUE(cmd.isChanged());
  EXPECT_STREQ("OK - 5", reply);
  cmd.fail("100%s");
  EXPECT_FALSE(cmd.isChanged());
  EXPECT_STREQ("100%s", reply);
}

TEST(CliCommand, ReplyIsBounded) {
  char buf[10];
  memset(buf, 'x', sizeof(buf));
  CliCommand cmd("get x", buf, 8);
  cmd.replyf("%s", "0123456789");
  EXPECT_STREQ("0123456", buf);
  EXPECT_EQ('x', buf[8]);
}

int main(int argc, char **argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
