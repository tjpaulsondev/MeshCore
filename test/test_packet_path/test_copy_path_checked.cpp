#include <gtest/gtest.h>
#include <cstring>
#include "Packet.h"

using namespace mesh;

// path_len_byte helpers: hash_size 1..3 valid, count 0..63.
static uint8_t plen(uint8_t hash_size, uint8_t count) {
    return ((hash_size - 1) << 6) | (count & 63);
}

TEST(CopyPathChecked, CopiesValidPath) {
    uint8_t src[5] = {0xA1, 0xB2, 0xC3, 0xD4, 0xE5};
    uint8_t dest[MAX_PATH_SIZE];
    size_t out = 999;
    // 5 hops, 1-byte hashes => 5 bytes
    EXPECT_TRUE(Packet::copyPathChecked(dest, sizeof(dest), src, sizeof(src), plen(1, 5), &out));
    EXPECT_EQ(5u, out);
    EXPECT_EQ(0, memcmp(dest, src, 5));
}

TEST(CopyPathChecked, RejectsWhenSourceTooShort) {
    uint8_t src[3] = {0xA1, 0xB2, 0xC3};
    uint8_t dest[MAX_PATH_SIZE];
    size_t out = 999;
    // declares 5 bytes but src only has 3 -> reject, no over-read
    EXPECT_FALSE(Packet::copyPathChecked(dest, sizeof(dest), src, sizeof(src), plen(1, 5), &out));
    EXPECT_EQ(0u, out);
}

TEST(CopyPathChecked, RejectsWhenDestTooSmall) {
    uint8_t src[64];
    memset(src, 0x7F, sizeof(src));
    uint8_t small_dest[8];
    size_t out = 999;
    // 20 hops * 2-byte = 40 bytes, dest only 8 -> reject
    EXPECT_FALSE(Packet::copyPathChecked(small_dest, sizeof(small_dest), src, sizeof(src), plen(2, 20), &out));
    EXPECT_EQ(0u, out);
}

TEST(CopyPathChecked, RejectsReservedHashSize) {
    uint8_t src[64] = {0};
    uint8_t dest[MAX_PATH_SIZE];
    size_t out = 999;
    // hash_size code 0b11 => hash_size 4 => reserved/invalid
    uint8_t bad = (3 << 6) | 1;
    EXPECT_FALSE(Packet::copyPathChecked(dest, sizeof(dest), src, sizeof(src), bad, &out));
    EXPECT_EQ(0u, out);
}

TEST(CopyPathChecked, ZeroHopsCopiesNothing) {
    uint8_t src[1] = {0xFF};
    uint8_t dest[MAX_PATH_SIZE];
    size_t out = 999;
    EXPECT_TRUE(Packet::copyPathChecked(dest, sizeof(dest), src, 0, plen(1, 0), &out));
    EXPECT_EQ(0u, out);
}

TEST(CopyPathChecked, ExactFitSucceeds) {
    uint8_t src[6] = {1,2,3,4,5,6};
    uint8_t dest[6];
    size_t out = 999;
    // 3 hops * 2 bytes = 6, src exactly 6, dest exactly 6
    EXPECT_TRUE(Packet::copyPathChecked(dest, sizeof(dest), src, sizeof(src), plen(2, 3), &out));
    EXPECT_EQ(6u, out);
}
