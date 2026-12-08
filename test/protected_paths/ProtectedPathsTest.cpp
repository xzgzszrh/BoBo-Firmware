#include <gtest/gtest.h>

#include "network/ProtectedPaths.h"

using protectedpaths::isSensitivePath;
using protectedpaths::isShortAlias;

namespace {
bool alias(const char* name) { return isShortAlias(name, name + strlen(name)); }
}  // namespace

TEST(ProtectedPaths, CredentialStoresAreSensitive) {
  EXPECT_TRUE(isSensitivePath("/.bobo/wifi.json"));
  EXPECT_TRUE(isSensitivePath("/.bobo/settings.json"));
  EXPECT_TRUE(isSensitivePath("/.bobo/weread/session.bin"));
  EXPECT_TRUE(isSensitivePath("/.bobo/weread/native-session.bin"));
  EXPECT_TRUE(isSensitivePath("/.bobo/wifi.json.tmp"));
  EXPECT_TRUE(isSensitivePath("/.BoBo/WIFI.json"));
}

TEST(ProtectedPaths, SpellingVariantsCannotDodgeTheMatch) {
  EXPECT_TRUE(isSensitivePath("/.bobo/./wifi.json"));
  EXPECT_TRUE(isSensitivePath("//.bobo//wifi.json"));
  EXPECT_TRUE(isSensitivePath("/.bobo/plugins/../wifi.json"));
  EXPECT_TRUE(isSensitivePath(".bobo/wifi.json"));
}

TEST(ProtectedPaths, NamesSdFatWouldTrimOrAliasStillMatch) {
  EXPECT_TRUE(isSensitivePath("/.bobo/wifi.json."));
  EXPECT_TRUE(isSensitivePath("/.bobo./wifi.json"));
  EXPECT_TRUE(isSensitivePath("/ .bobo/ wifi.json"));
  EXPECT_TRUE(isSensitivePath("/.bobo ./wifi.json"));
  EXPECT_TRUE(isSensitivePath("/BOBO~1/wifi.json"));
  EXPECT_TRUE(isSensitivePath("/bobo~1/wifi.json"));    // SdFat matches 8.3 names case-blind
  EXPECT_TRUE(isSensitivePath("/BOB~1A2B/wifi.json"));  // SdFat's hash alias when BOBO~1 is taken
  EXPECT_TRUE(isSensitivePath("/.bobo/WIFI~1.JSO"));
  EXPECT_TRUE(isSensitivePath("/BOBO~1/WIFI~1.JSO"));
  EXPECT_TRUE(isSensitivePath("/BOBO~1"));  // WebDAV PROPFIND would list the stores
  EXPECT_TRUE(isSensitivePath("/.bobo/weread/SESSIO~1.BIN"));
  EXPECT_FALSE(isSensitivePath("/Books/Photos/IMG~1.JPG"));  // too deep to reach a store
  EXPECT_FALSE(isSensitivePath("/Books/a~b.epub"));
  EXPECT_FALSE(isSensitivePath("/a~b.txt"));  // one letter after '~' is no alias
}

TEST(ProtectedPaths, ShortAliasShapes) {
  EXPECT_TRUE(alias("BOBO~1"));
  EXPECT_TRUE(alias("CROSSP~1"));
  EXPECT_TRUE(alias("BOB~1A2B"));
  EXPECT_TRUE(alias("bob~1a2b"));
  EXPECT_TRUE(alias("WIFI~1.JSO"));
  EXPECT_TRUE(alias("FOO~12"));
  EXPECT_FALSE(alias("a~b.txt"));
  EXPECT_FALSE(alias("BOB~1A2.TXT"));  // neither a number nor four hex digits
  EXPECT_FALSE(alias("LONGNAME~1"));   // base longer than 8
  EXPECT_FALSE(alias("NAME~1.JPEG"));  // extension longer than 3
  EXPECT_FALSE(alias("NAME.T~1"));     // the '~' is in the extension
  EXPECT_FALSE(alias("NAME~"));
}

TEST(ProtectedPaths, TheOldDataFolderIsOffLimits) {
  // Left beside /.bobo when both exist (util/DataDirMigration.h): the old stores, all of it.
  EXPECT_TRUE(isSensitivePath("/.crosspoint"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/wifi.json"));
  EXPECT_TRUE(isSensitivePath("/.CrossPoint/library/index.idx"));
  EXPECT_TRUE(isSensitivePath("/ .crosspoint/weread/session.bin"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint./settings.json"));
  EXPECT_TRUE(isSensitivePath("/CROSSP~1/wifi.json"));
  EXPECT_FALSE(isSensitivePath("/.crosspoint-notes.txt"));
}

TEST(ProtectedPaths, VoiceCapturesAreSensitive) {
  EXPECT_TRUE(isSensitivePath("/.bobo/capsules"));
  EXPECT_TRUE(isSensitivePath("/.bobo/capsules/"));
  EXPECT_TRUE(isSensitivePath("/.bobo/capsules/1793025000000-4200-0a1b2c3d.bcap"));
  EXPECT_TRUE(isSensitivePath("/.bobo/capsules/failed/0-900-deadbeef.bcap"));
  EXPECT_TRUE(isSensitivePath("/.BoBo/Capsules/x.bcap.part"));
  EXPECT_TRUE(isSensitivePath("/.bobo/planner/../capsules./x.bcap"));
  EXPECT_TRUE(isSensitivePath("/.bobo/CAPSUL~1/x.bcap"));
  EXPECT_FALSE(isSensitivePath("/.bobo/capsules-notes.txt"));
}

TEST(ProtectedPaths, SyncJournalAndOwnerDirectoriesAreSensitive) {
  EXPECT_TRUE(isSensitivePath("/.bobo/sync"));
  EXPECT_TRUE(isSensitivePath("/.bobo/SYNC/v1/account/journal"));
  EXPECT_FALSE(isSensitivePath("/.bobo/sync-notes.txt"));
}

TEST(ProtectedPaths, AppTokensAreSensitive) {
  EXPECT_TRUE(isSensitivePath("/.bobo/apps/mijia/state.json"));
  EXPECT_TRUE(isSensitivePath("/.bobo/apps/mijia/state.json.tmp"));
  EXPECT_TRUE(isSensitivePath("/.bobo/apps/mijia/STATE~1.JSO"));
  EXPECT_FALSE(isSensitivePath("/.bobo/apps/mijia/app.json"));
}

TEST(ProtectedPaths, EverythingElseStaysReachable) {
  EXPECT_FALSE(isSensitivePath("/.bobo/library.idx"));
  EXPECT_FALSE(isSensitivePath("/.bobo/month-wallpaper.json"));
  EXPECT_FALSE(isSensitivePath("/.fonts/Noto/Noto_14.cpfont"));
  EXPECT_FALSE(isSensitivePath("/Books/wifi.json"));
  EXPECT_FALSE(isSensitivePath("/bobo/wifi.json"));
}
