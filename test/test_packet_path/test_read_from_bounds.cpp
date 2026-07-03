#include <gtest/gtest.h>
#include <vector>
#include <cstring>
#include "Packet.h"

using namespace mesh;

// Round-trip: a valid packet must still parse and match after hardening.
TEST(ReadFromBounds, ValidPacketRoundTrips) {
    Packet p;
    p.header = ROUTE_TYPE_FLOOD | (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT);
    p.setPathHashSizeAndCount(1, 2);
    p.path[0] = 0x11; p.path[1] = 0x22;
    p.payload[0] = 0xDE; p.payload[1] = 0xAD; p.payload_len = 2;

    uint8_t buf[256];
    uint8_t n = p.writeTo(buf);

    Packet q;
    ASSERT_TRUE(q.readFrom(buf, n));
    EXPECT_EQ(p.header, q.header);
    EXPECT_EQ(2, q.getPathHashCount());
    EXPECT_EQ(0x11, q.path[0]);
    EXPECT_EQ(2u, q.payload_len);
    EXPECT_EQ(0xDE, q.payload[0]);
}

// Transport-code header but buffer too short to contain the 4 code bytes.
TEST(ReadFromBounds, RejectsTruncatedTransportCodes) {
    // header only; ROUTE_TYPE_TRANSPORT_FLOOD claims 4 transport bytes follow
    std::vector<uint8_t> buf = { (uint8_t)(ROUTE_TYPE_TRANSPORT_FLOOD | (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT)) };
    Packet q;
    EXPECT_FALSE(q.readFrom(buf.data(), (uint8_t)buf.size()));  // must not over-read
}

// path_len byte declares path bytes that are not present in the buffer.
TEST(ReadFromBounds, RejectsTruncatedPath) {
    // header (flood), path_len = 5 hops * 1 byte, but no path/payload bytes follow
    std::vector<uint8_t> buf = {
        (uint8_t)(ROUTE_TYPE_FLOOD | (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT)),
        0x05  // 5 hops, 1-byte hashes -> needs 5 path bytes that aren't here
    };
    Packet q;
    EXPECT_FALSE(q.readFrom(buf.data(), (uint8_t)buf.size()));
}

// Buffer with valid path but zero payload bytes is rejected (existing contract).
TEST(ReadFromBounds, RejectsMissingPayload) {
    std::vector<uint8_t> buf = {
        (uint8_t)(ROUTE_TYPE_FLOOD | (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT)),
        0x00  // 0 hops; no payload after
    };
    Packet q;
    EXPECT_FALSE(q.readFrom(buf.data(), (uint8_t)buf.size()));
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
