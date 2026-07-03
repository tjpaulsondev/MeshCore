#include <gtest/gtest.h>
#include <cstring>
#include "Utils.h"

using namespace mesh;

// --- Utils::fromHex: the guarantee is exact length (strlen == dest_size*2) ---

TEST(UtilsFromHex, DecodesUppercaseByte) {
    uint8_t dest[1] = {0};
    EXPECT_TRUE(Utils::fromHex(dest, 1, "AB"));
    EXPECT_EQ(0xAB, dest[0]);
}

TEST(UtilsFromHex, DecodesLowercaseByte) {
    uint8_t dest[1] = {0};
    EXPECT_TRUE(Utils::fromHex(dest, 1, "ab"));
    EXPECT_EQ(0xAB, dest[0]);
}

TEST(UtilsFromHex, DecodesMultipleBytes) {
    uint8_t dest[2] = {0};
    EXPECT_TRUE(Utils::fromHex(dest, 2, "0102"));
    EXPECT_EQ(0x01, dest[0]);
    EXPECT_EQ(0x02, dest[1]);
}

TEST(UtilsFromHex, RejectsWrongLengthTooLong) {
    uint8_t dest[1] = {0};
    EXPECT_FALSE(Utils::fromHex(dest, 1, "ABC"));  // strlen 3 != 2
}

TEST(UtilsFromHex, RejectsEmptyForNonZeroSize) {
    uint8_t dest[1] = {0};
    EXPECT_FALSE(Utils::fromHex(dest, 1, ""));  // strlen 0 != 2
}

// --- Utils::parseTextParts: in-place split on a separator ---

TEST(UtilsParseTextParts, SplitsThreeParts) {
    char text[] = "alpha,beta,gamma";
    const char* parts[8] = {0};
    int n = Utils::parseTextParts(text, parts, 8, ',');
    ASSERT_EQ(3, n);
    EXPECT_STREQ("alpha", parts[0]);
    EXPECT_STREQ("beta", parts[1]);
    EXPECT_STREQ("gamma", parts[2]);
}

TEST(UtilsParseTextParts, SingleTokenNoSeparator) {
    char text[] = "solo";
    const char* parts[8] = {0};
    int n = Utils::parseTextParts(text, parts, 8, ',');
    ASSERT_EQ(1, n);
    EXPECT_STREQ("solo", parts[0]);
}

TEST(UtilsParseTextParts, EmptyStringYieldsZeroParts) {
    char text[] = "";
    const char* parts[8] = {0};
    int n = Utils::parseTextParts(text, parts, 8, ',');
    EXPECT_EQ(0, n);
}
