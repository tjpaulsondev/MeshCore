#include <gtest/gtest.h>
#include <cstring>
#include "helpers/net/NetPrefs.h"

static NetPrefs sample() {
  NetPrefs p; p.setDefaults();
  p.wifi_enabled = 1;
  strcpy(p.wifi_ssid, "MSPMeshSupport");
  strcpy(p.wifi_pwd, "supersecret1");
  strcpy(p.api_token, "0123456789abcdef0123");
  strcpy(p.ingest_url, "https://potato.local/api");
  strcpy(p.ingest_token, "fedcba9876543210fedc");
  p.push_interval_secs = 120;
  return p;
}

TEST(NetPrefsCodec, RoundTrip) {
  NetPrefs a = sample();
  uint8_t buf[512];
  size_t n = netPrefsSerialize(buf, sizeof(buf), a);
  ASSERT_GT(n, 0u);
  NetPrefs b; b.setDefaults();
  ASSERT_TRUE(netPrefsDeserialize(b, buf, n));
  EXPECT_EQ(1, b.wifi_enabled);
  EXPECT_STREQ("MSPMeshSupport", b.wifi_ssid);
  EXPECT_STREQ("supersecret1", b.wifi_pwd);
  EXPECT_STREQ("https://potato.local/api", b.ingest_url);
  EXPECT_EQ(120, b.push_interval_secs);
}

TEST(NetPrefsCodec, RejectsBadMagic) {
  uint8_t buf[8] = {0,0,0,0, 1, 0,0,0};
  NetPrefs b; b.setDefaults();
  EXPECT_FALSE(netPrefsDeserialize(b, buf, sizeof(buf)));
}

TEST(NetPrefsCodec, RejectsTruncated) {
  NetPrefs a = sample();
  uint8_t buf[512];
  size_t n = netPrefsSerialize(buf, sizeof(buf), a);
  ASSERT_GT(n, 5u);
  NetPrefs b; b.setDefaults();
  EXPECT_FALSE(netPrefsDeserialize(b, buf, n - 1));   // one byte short
}

TEST(NetPrefsCodec, SerializeFailsOnSmallCap) {
  NetPrefs a = sample();
  uint8_t buf[4];
  EXPECT_EQ(0u, netPrefsSerialize(buf, sizeof(buf), a));
}

TEST(NetPrefsCodec, InvalidFieldResetToDefaultOnLoad) {
  NetPrefs a = sample();
  memset(a.ingest_url, 'x', sizeof(a.ingest_url));   // no null term -> invalid on load
  uint8_t buf[512];
  size_t n = netPrefsSerialize(buf, sizeof(buf), a);
  ASSERT_GT(n, 0u);
  NetPrefs b; b.setDefaults();
  ASSERT_TRUE(netPrefsDeserialize(b, buf, n));       // magic ok -> true
  EXPECT_STREQ("", b.ingest_url);                    // invalid field defaulted
}

TEST(NetPrefsDefaults, SafeDefaults) {
  NetPrefs p; p.setDefaults();
  EXPECT_EQ(0, p.wifi_enabled);
  EXPECT_STREQ("", p.wifi_ssid);
  EXPECT_EQ(60, p.push_interval_secs);
}

int main(int argc, char** argv){ ::testing::InitGoogleTest(&argc, argv); return RUN_ALL_TESTS(); }
