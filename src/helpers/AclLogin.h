#pragma once

#include <stdint.h>
#include <string.h>

#ifndef PERM_ACL_ROLE_MASK
#define PERM_ACL_ROLE_MASK     3
#define PERM_ACL_GUEST         0
#define PERM_ACL_READ_ONLY     1
#define PERM_ACL_READ_WRITE    2
#define PERM_ACL_ADMIN         3
#endif

#define ACL_LOGIN_REJECTED     0xFF

// Room password path. Admin is checked first. A blank guest password is a
// read-write match only when allow_read_only is off (open rooms). With
// allow_read_only on, a blank guest password is not a match, so the caller
// can assign GUEST instead of read-write.
inline uint8_t resolveRoomLoginPerm(const char* supplied, const char* admin_password,
                                    const char* guest_password, bool allow_read_only) {
  if (strcmp(supplied, admin_password) == 0) {
    return PERM_ACL_ADMIN;
  }
  if ((guest_password[0] != 0 || !allow_read_only) &&
      strcmp(supplied, guest_password) == 0) {
    return PERM_ACL_READ_WRITE;
  }
  if (allow_read_only) {
    return PERM_ACL_GUEST;
  }
  return ACL_LOGIN_REJECTED;
}

// Keep a stored ACL role over a password login when the stored role is higher,
// or when setperm READ_ONLY would otherwise be upgraded by the room password.
// Admin password still wins (ADMIN is the highest role). GUEST (0) still
// upgrades when the room password matches. Rooms never assign READ_ONLY on
// login; that role only comes from setperm.
inline uint8_t mergeLoginPerm(uint8_t existing_permissions, uint8_t login_perm) {
  uint8_t existing = existing_permissions & PERM_ACL_ROLE_MASK;
  uint8_t perm = login_perm & PERM_ACL_ROLE_MASK;
  if (existing > perm) return existing;
  if (existing == PERM_ACL_READ_ONLY && perm == PERM_ACL_READ_WRITE) return existing;
  return perm;
}

inline bool canPostToRoom(uint8_t permissions) {
  return (permissions & PERM_ACL_ROLE_MASK) >= PERM_ACL_READ_WRITE;
}

inline bool isLoginReplay(uint32_t sender_timestamp, uint32_t last_timestamp) {
  return sender_timestamp <= last_timestamp;
}
