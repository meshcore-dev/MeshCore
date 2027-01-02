#include <gtest/gtest.h>

#include "../../src/helpers/IdentityStore.cpp"

namespace mesh {

Identity::Identity() { memset(pub_key, 0, sizeof(pub_key)); }

LocalIdentity::LocalIdentity() {}

bool g_id_write_ok = true;

bool LocalIdentity::writeTo(Stream& s) const {
  (void)s;
  return g_id_write_ok;
}

bool LocalIdentity::readFrom(Stream& s) {
  (void)s;
  return true;
}

}  // namespace mesh

class IdentityStoreSave : public ::testing::Test {
protected:
  void SetUp() override {
    mesh::g_id_write_ok = true;
    fs.open_ok = true;
    fs.write_n = SIZE_MAX;
  }

  fs::FS fs;
  mesh::LocalIdentity id;
};

TEST_F(IdentityStoreSave, ReturnsFalseWhenOpenFails) {
  fs.open_ok = false;
  IdentityStore store(fs, "/id");

  EXPECT_FALSE(store.save("node", id));
}

TEST_F(IdentityStoreSave, ReturnsWriteResultOnSuccess) {
  IdentityStore store(fs, "/id");

  EXPECT_TRUE(store.save("node", id));
}

TEST_F(IdentityStoreSave, ReturnsFalseWhenIdentityWriteFails) {
  mesh::g_id_write_ok = false;
  IdentityStore store(fs, "/id");

  EXPECT_FALSE(store.save("node", id));
}

TEST_F(IdentityStoreSave, NamedSaveReturnsFalseWhenOpenFails) {
  fs.open_ok = false;
  IdentityStore store(fs, "/id");

  EXPECT_FALSE(store.save("node", id, "Repeater"));
}

TEST_F(IdentityStoreSave, NamedSaveReturnsFalseWhenIdentityWriteFails) {
  mesh::g_id_write_ok = false;
  IdentityStore store(fs, "/id");

  EXPECT_FALSE(store.save("node", id, "Repeater"));
}

TEST_F(IdentityStoreSave, NamedSaveReturnsFalseWhenNameWriteIsShort) {
  fs.write_n = 16;
  IdentityStore store(fs, "/id");

  EXPECT_FALSE(store.save("node", id, "Repeater"));
}

TEST_F(IdentityStoreSave, NamedSaveReturnsTrueWhenIdentityAndNameWrite) {
  IdentityStore store(fs, "/id");

  EXPECT_TRUE(store.save("node", id, "Repeater"));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
