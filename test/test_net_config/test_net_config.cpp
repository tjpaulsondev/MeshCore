#include <gtest/gtest.h>
#include <string>
#include "helpers/net/NetConfigValidate.h"

using namespace netcfg;
static std::string rep(char c, int n){ return std::string(n, c); }

TEST(Ssid, Valid)   { EXPECT_TRUE(validSsid("MyNet")); EXPECT_TRUE(validSsid(rep('a',32).c_str())); }
TEST(Ssid, Invalid) {
  EXPECT_FALSE(validSsid(""));
  EXPECT_FALSE(validSsid(rep('a',33).c_str()));
  EXPECT_FALSE(validSsid("a\tb"));
  EXPECT_FALSE(validSsid(nullptr));
}

TEST(WifiPw, Valid)   { EXPECT_TRUE(validWifiPassword("")); EXPECT_TRUE(validWifiPassword("12345678")); EXPECT_TRUE(validWifiPassword(rep('x',63).c_str())); }
TEST(WifiPw, Invalid) {
  EXPECT_FALSE(validWifiPassword("1234567"));           // 7 < 8
  EXPECT_FALSE(validWifiPassword(rep('x',64).c_str())); // 64 > 63
  EXPECT_FALSE(validWifiPassword("pa\nss123"));
}

TEST(Token, Valid)   { EXPECT_TRUE(validToken(rep('a',16).c_str())); EXPECT_TRUE(validToken(rep('a',64).c_str())); }
TEST(Token, Invalid) {
  EXPECT_FALSE(validToken(rep('a',15).c_str()));
  EXPECT_FALSE(validToken(rep('a',65).c_str()));
  EXPECT_FALSE(validToken("tok with spaces!"));         // space
  EXPECT_FALSE(validToken(std::string(16,'\x01').c_str()));
}

TEST(Url, Valid) {
  EXPECT_TRUE(validIngestUrl("http://192.168.3.216:4567/api"));
  EXPECT_TRUE(validIngestUrl("https://potato.example.com/api/telemetry"));
  EXPECT_TRUE(validIngestUrl("https://host"));
}
TEST(Url, Invalid) {
  EXPECT_FALSE(validIngestUrl("ftp://host"));
  EXPECT_FALSE(validIngestUrl("http://"));
  EXPECT_FALSE(validIngestUrl("http://host:99999/x"));
  EXPECT_FALSE(validIngestUrl("http://host:/x"));
  EXPECT_FALSE(validIngestUrl("http://ho st/x"));
  EXPECT_FALSE(validIngestUrl(""));
  EXPECT_FALSE(validIngestUrl(("http://h/" + rep('a',200)).c_str()));
  EXPECT_FALSE(validIngestUrl("http://host:0/x"));
  EXPECT_FALSE(validIngestUrl("http://hostx bad"));     // path not starting '/'
}

TEST(Interval, Range) {
  EXPECT_TRUE(validPushInterval(15));
  EXPECT_TRUE(validPushInterval(3600));
  EXPECT_TRUE(validPushInterval(60));
  EXPECT_FALSE(validPushInterval(14));
  EXPECT_FALSE(validPushInterval(3601));
  EXPECT_FALSE(validPushInterval(0));
  EXPECT_FALSE(validPushInterval(-5));
}

int main(int argc, char** argv){ ::testing::InitGoogleTest(&argc, argv); return RUN_ALL_TESTS(); }
