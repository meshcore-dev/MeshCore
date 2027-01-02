#include <gtest/gtest.h>

#include <helpers/AclLogin.h>

TEST(RoomLogin, OpenRoomBlankLoginGrantsReadWrite) {
  EXPECT_EQ(PERM_ACL_READ_WRITE, resolveRoomLoginPerm("", "password", "", false));
}

TEST(RoomLogin, ReadOnlyRoomBlankLoginGrantsGuest) {
  EXPECT_EQ(PERM_ACL_GUEST, resolveRoomLoginPerm("", "password", "", true));
}

TEST(RoomLogin, MatchingGuestPasswordGrantsReadWrite) {
  EXPECT_EQ(PERM_ACL_READ_WRITE, resolveRoomLoginPerm("hello", "password", "hello", false));
  EXPECT_EQ(PERM_ACL_READ_WRITE, resolveRoomLoginPerm("hello", "password", "hello", true));
}

TEST(RoomLogin, MatchingAdminPasswordGrantsAdmin) {
  EXPECT_EQ(PERM_ACL_ADMIN, resolveRoomLoginPerm("password", "password", "hello", false));
  EXPECT_EQ(PERM_ACL_ADMIN, resolveRoomLoginPerm("password", "password", "", true));
}

TEST(RoomLogin, ClosedRoomRejectsWrongPassword) {
  EXPECT_EQ(ACL_LOGIN_REJECTED, resolveRoomLoginPerm("wrong", "password", "hello", false));
  EXPECT_EQ(ACL_LOGIN_REJECTED, resolveRoomLoginPerm("", "password", "hello", false));
}

TEST(RoomLogin, ReadOnlyRoomWrongPasswordGrantsGuest) {
  EXPECT_EQ(PERM_ACL_GUEST, resolveRoomLoginPerm("wrong", "password", "hello", true));
}

TEST(RoomPost, ReadOnlyCannotPost) {
  EXPECT_FALSE(canPostToRoom(PERM_ACL_GUEST));
  EXPECT_FALSE(canPostToRoom(PERM_ACL_READ_ONLY));
  EXPECT_TRUE(canPostToRoom(PERM_ACL_READ_WRITE));
  EXPECT_TRUE(canPostToRoom(PERM_ACL_ADMIN));
}

TEST(AclStick, SetpermReadOnlyStaysReadOnlyOnRoomPassword) {
  EXPECT_EQ(PERM_ACL_READ_ONLY, mergeLoginPerm(PERM_ACL_READ_ONLY, PERM_ACL_READ_WRITE));
}

TEST(AclStick, AdminPasswordStillGrantsAdmin) {
  EXPECT_EQ(PERM_ACL_ADMIN, mergeLoginPerm(PERM_ACL_GUEST, PERM_ACL_ADMIN));
  EXPECT_EQ(PERM_ACL_ADMIN, mergeLoginPerm(PERM_ACL_READ_ONLY, PERM_ACL_ADMIN));
  EXPECT_EQ(PERM_ACL_ADMIN, mergeLoginPerm(PERM_ACL_READ_WRITE, PERM_ACL_ADMIN));
  EXPECT_EQ(PERM_ACL_ADMIN, mergeLoginPerm(PERM_ACL_ADMIN, PERM_ACL_ADMIN));
}

TEST(AclStick, GuestUpgradesWithRoomPassword) {
  EXPECT_EQ(PERM_ACL_READ_WRITE, mergeLoginPerm(PERM_ACL_GUEST, PERM_ACL_READ_WRITE));
}

TEST(AclStick, AdminStaysAdminOnGuestPassword) {
  EXPECT_EQ(PERM_ACL_ADMIN, mergeLoginPerm(PERM_ACL_ADMIN, PERM_ACL_READ_WRITE));
  EXPECT_EQ(PERM_ACL_ADMIN, mergeLoginPerm(PERM_ACL_ADMIN, PERM_ACL_GUEST));
}

TEST(AclStick, NeverDemoteHigherStoredRole) {
  EXPECT_EQ(PERM_ACL_READ_WRITE, mergeLoginPerm(PERM_ACL_READ_WRITE, PERM_ACL_GUEST));
  EXPECT_EQ(PERM_ACL_READ_ONLY, mergeLoginPerm(PERM_ACL_READ_ONLY, PERM_ACL_GUEST));
}

TEST(LoginReplay, RejectsEqualOrOlderTimestamp) {
  EXPECT_TRUE(isLoginReplay(100, 100));
  EXPECT_TRUE(isLoginReplay(99, 100));
  EXPECT_FALSE(isLoginReplay(101, 100));
  EXPECT_FALSE(isLoginReplay(1, 0));
}

TEST(LoginReplay, BlankAclReloginRejectedOnRoomRepeaterAndSensor) {
  // Room, repeater, and sensor all call isLoginReplay() on the blank ACL path.
  const uint32_t last_timestamp = 42;
  EXPECT_TRUE(isLoginReplay(42, last_timestamp));
  EXPECT_TRUE(isLoginReplay(41, last_timestamp));
  EXPECT_FALSE(isLoginReplay(43, last_timestamp));
}

int main(int argc, char **argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
