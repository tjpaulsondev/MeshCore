#include <gtest/gtest.h>
#include <vector>
#include "helpers/AdvertDataHelpers.h"

// A well-formed advert: type byte + LATLON flag + 8 bytes lat/lon + name.
TEST(AdvertParser, ParsesValidLatLonAndName) {
    std::vector<uint8_t> d;
    d.push_back(ADV_TYPE_REPEATER | ADV_LATLON_MASK | ADV_NAME_MASK);
    int32_t lat = 45012345, lon = -93567890;
    for (int k = 0; k < 4; k++) d.push_back(((uint8_t*)&lat)[k]);
    for (int k = 0; k < 4; k++) d.push_back(((uint8_t*)&lon)[k]);
    const char* name = "Repeater1";
    for (const char* s = name; *s; s++) d.push_back((uint8_t)*s);

    AdvertDataParser p(d.data(), (uint8_t)d.size());
    ASSERT_TRUE(p.isValid());
    EXPECT_TRUE(p.hasLatLon());
    EXPECT_EQ(45012345, p.getIntLat());
    EXPECT_EQ(-93567890, p.getIntLon());
    EXPECT_STREQ("Repeater1", p.getName());
}

// LATLON flag set but only 3 of the required 8 coordinate bytes present.
TEST(AdvertParser, RejectsTruncatedLatLon) {
    std::vector<uint8_t> d = { (uint8_t)(ADV_TYPE_REPEATER | ADV_LATLON_MASK), 0x01, 0x02, 0x03 };
    AdvertDataParser p(d.data(), (uint8_t)d.size());  // must not over-read
    EXPECT_FALSE(p.isValid());
}

// Zero-length app_data (no type byte at all).
TEST(AdvertParser, RejectsEmpty) {
    uint8_t dummy = 0;
    AdvertDataParser p(&dummy, 0);   // must not read dummy
    EXPECT_FALSE(p.isValid());
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
