#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "../../examples/companion_radio/AtomicFileCommit.h"
#include "../../src/helpers/stm32/InternalFlashFormat.h"

static const size_t kContactRecordSize = 152;

// ExtraFS(0xD4000, 0x19000, 128) on nRF52 companion builds.
static const size_t kNrf52ExtraFsBytes = 0x19000;
static const size_t kNrf52ExtraFsBlock = 128;
static const size_t kNrf52MaxBlobRecs = 100;

// STM32 InternalFS default: 16 x 2048-byte pages.
static const size_t kStm32FsBytes = 16 * 2048;
static const size_t kStm32FsBlock = 2048;
static const size_t kStm32MaxBlobRecs = 20;

// BlobRec in DataStore.cpp: timestamp + 7-byte key + len + advert payload.
static const size_t kBlobRecBytes =
    4 + 7 + 1 + (2 + 32 + 32 + 4 + 64 + 32);  // 178
static const size_t kChannelRecordSize = 68;

struct MemFS;

struct MemFile {
  MemFS* fs = nullptr;
  std::string name;
  bool valid = false;
  bool closed = false;

  explicit operator bool() const { return valid && !closed; }

  size_t write(const uint8_t* data, size_t n);
  size_t write(uint8_t ch) { return write(&ch, 1); }
  void close() {
    closed = true;
    valid = false;
  }
};

struct MemFS {
  std::map<std::string, std::string> files;
  size_t max_bytes = SIZE_MAX;
  bool fail_next_rename = false;
  int open_write_count = 0;

  size_t used() const {
    size_t n = 0;
    for (const auto& kv : files) n += kv.second.size();
    return n;
  }

  bool exists(const char* name) const { return files.count(name) > 0; }

  bool remove(const char* name) { return files.erase(name) > 0; }

  bool rename(const char* from, const char* to) {
    if (fail_next_rename) {
      fail_next_rename = false;
      return false;
    }
    auto it = files.find(from);
    if (it == files.end()) return false;
    if (files.find(to) != files.end()) return false;
    files[to] = std::move(it->second);
    files.erase(it);
    return true;
  }

  MemFile openWrite(const char* name) {
    open_write_count++;
    remove(name);
    files[name] = std::string();
    MemFile file;
    file.fs = this;
    file.name = name;
    file.valid = true;
    return file;
  }
};

size_t MemFile::write(const uint8_t* data, size_t n) {
  if (!valid || closed || fs == nullptr) return 0;
  const size_t used = fs->used();
  const size_t room = used >= fs->max_bytes ? 0 : fs->max_bytes - used;
  const size_t w = n < room ? n : room;
  fs->files[name].append(reinterpret_cast<const char*>(data), w);
  return w;
}

static MemFile openWrite(MemFS* fs, const char* name) { return fs->openWrite(name); }

static std::string contactsPayload(size_t count, uint8_t fill) {
  return std::string(count * kContactRecordSize, static_cast<char>(fill));
}

static bool writePayload(MemFile& file, const std::string& payload) {
  const auto n = file.write(reinterpret_cast<const uint8_t*>(payload.data()), payload.size());
  return n == payload.size();
}

// Same order DataStore::loadContacts uses: live file first, then .bak, and
// only a whole number of records counts as a complete copy.
static const char* pickContactsFile(MemFS* fs) {
  auto complete = [&](const char* name) {
    if (!fs->exists(name)) return false;
    return isWholeRecordFile(fs->files[name].size(), kContactRecordSize);
  };
  if (complete("/contacts3")) return "/contacts3";
  if (complete("/contacts3.bak")) return "/contacts3.bak";
  return nullptr;
}

static size_t blocksFor(size_t bytes, size_t block) {
  return (bytes + block - 1) / block;
}

// Contact copies share the volume with a pre-allocated advert blob file,
// a channels file, and LittleFS superblock/directory blocks.
static size_t maxContactsForCopies(size_t fs_bytes, size_t block, size_t blob_bytes,
                                   size_t channel_bytes, size_t metadata_blocks,
                                   int copies) {
  const size_t reserved_blocks =
      blocksFor(blob_bytes, block) + blocksFor(channel_bytes, block) + metadata_blocks;
  const size_t total_blocks = fs_bytes / block;
  if (reserved_blocks >= total_blocks) return 0;
  const size_t contact_blocks = total_blocks - reserved_blocks;
  const size_t blocks_per_copy = contact_blocks / static_cast<size_t>(copies);
  return (blocks_per_copy * block) / kContactRecordSize;
}

TEST(Stm32BlankFlash, ErasedRegionIsBlank) {
  uint8_t region[64];
  std::memset(region, 0xFF, sizeof(region));
  EXPECT_TRUE(stm32FlashRegionIsBlank(region, sizeof(region)));
  EXPECT_TRUE(stm32ShouldFormatAfterFailedMount(true));
}

TEST(Stm32BlankFlash, ProgrammedByteIsNotBlankAndDoesNotFormat) {
  uint8_t region[64];
  std::memset(region, 0xFF, sizeof(region));
  region[0] = 0x00;
  EXPECT_FALSE(stm32FlashRegionIsBlank(region, sizeof(region)));
  EXPECT_FALSE(stm32ShouldFormatAfterFailedMount(false));
}

TEST(Stm32BlankFlash, LittleFsMagicIsNotBlank) {
  uint8_t region[64];
  std::memset(region, 0xFF, sizeof(region));
  const char magic[] = "littlefs";
  std::memcpy(region, magic, 8);
  EXPECT_FALSE(stm32FlashRegionIsBlank(region, sizeof(region)));
  EXPECT_FALSE(stm32ShouldFormatAfterFailedMount(stm32FlashRegionIsBlank(region, sizeof(region))));
}

TEST(Stm32BlankFlash, TrailingCorruptionIsNotBlank) {
  uint8_t region[256];
  std::memset(region, 0xFF, sizeof(region));
  region[255] = 0xA5;
  EXPECT_FALSE(stm32FlashRegionIsBlank(region, sizeof(region)));
}

TEST(Stm32BlankFlash, NullRegionIsNotBlank) {
  EXPECT_FALSE(stm32FlashRegionIsBlank(nullptr, 32));
  EXPECT_FALSE(stm32ShouldFormatAfterFailedMount(false));
}

TEST(AtomicCommit, RemovesBakImmediatelyAfterSuccessfulSwap) {
  MemFS fs;
  fs.files["/contacts3"] = contactsPayload(4, 0x11);

  const std::string next = contactsPayload(4, 0x22);
  ASSERT_TRUE(saveReplacingOrInPlace(
      &fs, "/contacts3", "/contacts3.tmp", "/contacts3.bak", openWrite,
      [&](MemFile& file) { return writePayload(file, next); }));

  EXPECT_TRUE(fs.exists("/contacts3"));
  EXPECT_FALSE(fs.exists("/contacts3.bak"));
  EXPECT_FALSE(fs.exists("/contacts3.tmp"));
  EXPECT_EQ(next, fs.files["/contacts3"]);
  EXPECT_EQ(1, fs.open_write_count);
}

TEST(AtomicCommit, DropsLeftoverBakBeforeWritingTmp) {
  MemFS fs;
  const std::string live = contactsPayload(3, 0x31);
  const std::string leftover = contactsPayload(3, 0x30);
  const std::string next = contactsPayload(3, 0x32);
  fs.files["/contacts3"] = live;
  fs.files["/contacts3.bak"] = leftover;
  // Room for live + tmp, but not live + leftover bak + tmp.
  fs.max_bytes = live.size() + next.size();

  ASSERT_TRUE(saveReplacingOrInPlace(
      &fs, "/contacts3", "/contacts3.tmp", "/contacts3.bak", openWrite,
      [&](MemFile& file) { return writePayload(file, next); }));

  EXPECT_EQ(next, fs.files["/contacts3"]);
  EXPECT_FALSE(fs.exists("/contacts3.bak"));
  EXPECT_FALSE(fs.exists("/contacts3.tmp"));
  EXPECT_EQ(1, fs.open_write_count);
}

TEST(AtomicCommit, InterruptedSwapKeepsBakForLoad) {
  MemFS fs;
  const std::string previous = contactsPayload(5, 0x41);
  const std::string incoming = contactsPayload(5, 0x42);
  fs.files["/contacts3"] = previous;
  fs.files["/contacts3.tmp"] = incoming;

  ASSERT_TRUE(fs.rename("/contacts3", "/contacts3.bak"));
  // Power lost before tmp was renamed to live.
  EXPECT_FALSE(fs.exists("/contacts3"));
  EXPECT_TRUE(fs.exists("/contacts3.bak"));
  EXPECT_TRUE(fs.exists("/contacts3.tmp"));

  const char* loaded = pickContactsFile(&fs);
  ASSERT_NE(nullptr, loaded);
  EXPECT_STREQ("/contacts3.bak", loaded);
  EXPECT_EQ(previous, fs.files[loaded]);
}

TEST(AtomicCommit, TruncatedLiveFallsBackToBak) {
  MemFS fs;
  fs.files["/contacts3"] = contactsPayload(2, 0x51).substr(0, kContactRecordSize + 10);
  fs.files["/contacts3.bak"] = contactsPayload(2, 0x50);

  EXPECT_FALSE(isWholeRecordFile(fs.files["/contacts3"].size(), kContactRecordSize));
  const char* loaded = pickContactsFile(&fs);
  ASSERT_NE(nullptr, loaded);
  EXPECT_STREQ("/contacts3.bak", loaded);
}

TEST(AtomicCommit, NextSaveAfterInterruptedSwapStillRecoversThenReplaces) {
  MemFS fs;
  const std::string previous = contactsPayload(2, 0x61);
  const std::string stale_tmp = contactsPayload(2, 0x00);
  const std::string next = contactsPayload(2, 0x62);
  fs.files["/contacts3.bak"] = previous;
  fs.files["/contacts3.tmp"] = stale_tmp;

  ASSERT_TRUE(saveReplacingOrInPlace(
      &fs, "/contacts3", "/contacts3.tmp", "/contacts3.bak", openWrite,
      [&](MemFile& file) { return writePayload(file, next); }));

  EXPECT_EQ(next, fs.files["/contacts3"]);
  EXPECT_FALSE(fs.exists("/contacts3.bak"));
  EXPECT_FALSE(fs.exists("/contacts3.tmp"));
}

TEST(AtomicCommit, LowSpaceFallsBackToInPlaceAndCleansTmp) {
  MemFS fs;
  const std::string previous = contactsPayload(6, 0x71);
  const std::string next = contactsPayload(6, 0x72);
  fs.files["/contacts3"] = previous;
  // One copy fits; two copies do not.
  fs.max_bytes = previous.size() + 40;

  ASSERT_TRUE(saveReplacingOrInPlace(
      &fs, "/contacts3", "/contacts3.tmp", "/contacts3.bak", openWrite,
      [&](MemFile& file) { return writePayload(file, next); }));

  EXPECT_EQ(next, fs.files["/contacts3"]);
  EXPECT_FALSE(fs.exists("/contacts3.tmp"));
  EXPECT_FALSE(fs.exists("/contacts3.bak"));
  EXPECT_EQ(2, fs.open_write_count);
}

TEST(AtomicCommit, FailedInPlaceKeepsBakForRecovery) {
  MemFS fs;
  const std::string previous = contactsPayload(4, 0x81);
  fs.files["/contacts3.bak"] = previous;
  // No live file: previous swap was interrupted. Not enough room for a new copy.
  fs.max_bytes = previous.size();

  const std::string next = contactsPayload(4, 0x82);
  EXPECT_FALSE(saveReplacingOrInPlace(
      &fs, "/contacts3", "/contacts3.tmp", "/contacts3.bak", openWrite,
      [&](MemFile& file) { return writePayload(file, next); }));

  EXPECT_FALSE(fs.exists("/contacts3.tmp"));
  EXPECT_TRUE(fs.exists("/contacts3.bak"));
  EXPECT_EQ(previous, fs.files["/contacts3.bak"]);
  size_t live_size = 0;
  if (fs.exists("/contacts3")) live_size = fs.files["/contacts3"].size();
  EXPECT_FALSE(isWholeRecordFile(live_size, kContactRecordSize));
  const char* loaded = pickContactsFile(&fs);
  ASSERT_NE(nullptr, loaded);
  EXPECT_STREQ("/contacts3.bak", loaded);
}

TEST(AtomicCommit, EmptyLiveDoesNotHideBak) {
  MemFS fs;
  fs.files["/contacts3"] = "";
  fs.files["/contacts3.bak"] = contactsPayload(1, 0xA1);
  const char* loaded = pickContactsFile(&fs);
  ASSERT_NE(nullptr, loaded);
  EXPECT_STREQ("/contacts3.bak", loaded);
}

TEST(AtomicCommit, RenameFailureDuringSwapRestoresBakAndFallsBack) {
  MemFS fs;
  const std::string previous = contactsPayload(2, 0x91);
  const std::string next = contactsPayload(2, 0x92);
  fs.files["/contacts3"] = previous;
  fs.fail_next_rename = true;

  ASSERT_TRUE(saveReplacingOrInPlace(
      &fs, "/contacts3", "/contacts3.tmp", "/contacts3.bak", openWrite,
      [&](MemFile& file) { return writePayload(file, next); }));

  EXPECT_EQ(next, fs.files["/contacts3"]);
  EXPECT_FALSE(fs.exists("/contacts3.tmp"));
  EXPECT_EQ(2, fs.open_write_count);
}

TEST(ContactCapacity, Nrf52ExtraFsAndStm32Thresholds) {
  const size_t nrf_blobs = kNrf52MaxBlobRecs * kBlobRecBytes;
  const size_t nrf_channels = 40 * kChannelRecordSize;
  const size_t nrf_meta_blocks = 16;  // superblock pair + directory
  const size_t nrf_1 = maxContactsForCopies(kNrf52ExtraFsBytes, kNrf52ExtraFsBlock, nrf_blobs,
                                            nrf_channels, nrf_meta_blocks, 1);
  const size_t nrf_2 = maxContactsForCopies(kNrf52ExtraFsBytes, kNrf52ExtraFsBlock, nrf_blobs,
                                            nrf_channels, nrf_meta_blocks, 2);
  const size_t nrf_3 = maxContactsForCopies(kNrf52ExtraFsBytes, kNrf52ExtraFsBlock, nrf_blobs,
                                            nrf_channels, nrf_meta_blocks, 3);

  // Matches the host LittleFS run: ~260 on a 2-copy save, ~170 once a leftover
  // .bak made it 3 copies. After the fix every atomic save is 2 copies, and a
  // 1-copy in-place write covers MAX_CONTACTS=350.
  EXPECT_NEAR(static_cast<double>(nrf_2), 260.0, 20.0);
  EXPECT_NEAR(static_cast<double>(nrf_3), 170.0, 20.0);
  EXPECT_GE(nrf_1, 350u);
  EXPECT_GE(nrf_2, 240u);
  EXPECT_LE(nrf_2, 280u);

  const size_t stm_blobs = kStm32MaxBlobRecs * kBlobRecBytes;
  const size_t stm_channels = 8 * kChannelRecordSize;
  const size_t stm_meta_blocks = 3;  // two superblocks + directory
  const size_t stm_1 = maxContactsForCopies(kStm32FsBytes, kStm32FsBlock, stm_blobs,
                                            stm_channels, stm_meta_blocks, 1);
  const size_t stm_2 = maxContactsForCopies(kStm32FsBytes, kStm32FsBlock, stm_blobs,
                                            stm_channels, stm_meta_blocks, 2);
  const size_t stm_3 = maxContactsForCopies(kStm32FsBytes, kStm32FsBlock, stm_blobs,
                                            stm_channels, stm_meta_blocks, 3);

  EXPECT_GE(stm_3, 20u);
  EXPECT_LE(stm_3, 60u);
  EXPECT_GE(stm_1, 100u);
  EXPECT_GE(stm_2, 50u);

  printf("nRF52 ExtraFS thresholds: atomic(2-copy)=%zu in-place(1-copy)=%zu old-3-copy=%zu\n",
         nrf_2, nrf_1, nrf_3);
  printf("STM32 32KiB thresholds: atomic(2-copy)=%zu in-place(1-copy)=%zu old-3-copy=%zu\n",
         stm_2, stm_1, stm_3);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
