#include <gtest/gtest.h>
#include <string>
#include <initializer_list>
#include "src/websocket/websocket.h"

using namespace blue::ws;

namespace {

std::string Bytes(std::initializer_list<uint8_t> xs)
{
    std::string s;
    s.reserve(xs.size());
    for (auto x : xs) s.push_back(static_cast<char>(x));
    return s;
}

} // namespace

// 编解码往返：覆盖长度分界
TEST(WsFrame, EncodeDecodeRoundTrip)
{
    for (size_t len : {size_t(0), size_t(1), size_t(125),
                       size_t(126), size_t(65535), size_t(65536)})
    {
        SCOPED_TRACE("len=" + std::to_string(len));
        std::string payload(len, 'x');
        auto frame = EncodeFrame(OpCode::TEXT, payload);

        Frame f;
        size_t off = 0;
        auto r = DecodeFrame(frame, f, off);

        ASSERT_EQ(r, DFResult::Ok);
        EXPECT_TRUE(f.fin);
        EXPECT_EQ(f.opcode, OpCode::TEXT);
        EXPECT_FALSE(f.masked);
        EXPECT_EQ(f.payload, payload);
        EXPECT_EQ(off, frame.size());
    }
}

// 掩码解码正确
TEST(WsFrame, MaskedDecode)
{
    std::string payload = "hi";
    uint8_t mask[4] = {0x12, 0x34, 0x56, 0x78};

    std::string raw;
    raw.push_back(static_cast<char>(0x81));                 // FIN|TEXT
    raw.push_back(static_cast<char>(0x80 | payload.size())); // MASK|len
    raw.append(reinterpret_cast<const char *>(mask), 4);
    for (size_t i = 0; i < payload.size(); ++i)
    {
        raw.push_back(static_cast<char>(
            static_cast<uint8_t>(payload[i]) ^ mask[i & 3]));
    }

    Frame f;
    size_t off = 0;
    auto r = DecodeFrame(raw, f, off);

    ASSERT_EQ(r, DFResult::Ok);
    EXPECT_TRUE(f.masked);
    EXPECT_EQ(f.payload, payload);
}

// 半包返回 NeedMore 且 offset 不变
TEST(WsFrame, NeedMore)
{
    Frame f;
    size_t off = 0;

    std::string buf = Bytes({0x81});
    EXPECT_EQ(DecodeFrame(buf, f, off), DFResult::NeedMore);
    EXPECT_EQ(off, 0u);

    buf = Bytes({0x81, 0x7E, 0x01}); // 126 但长度字段不全
    EXPECT_EQ(DecodeFrame(buf, f, off), DFResult::NeedMore);
    EXPECT_EQ(off, 0u);
}

// 协议非法帧
TEST(WsFrame, ProtocolErrors)
{
    Frame f;
    size_t off = 0;

    // RSV 位非零
    EXPECT_EQ(DecodeFrame(Bytes({0xC1, 0x00}), f, off), DFResult::ProtocolError);
    // 保留 opcode 0xB
    EXPECT_EQ(DecodeFrame(Bytes({0x8B, 0x00}), f, off), DFResult::ProtocolError);
    // 控制帧 FIN=0
    EXPECT_EQ(DecodeFrame(Bytes({0x08, 0x00}), f, off), DFResult::ProtocolError);
    // 126 编码但长度 < 126
    EXPECT_EQ(DecodeFrame(Bytes({0x81, 0x7E, 0x00, 0x10}), f, off),
              DFResult::ProtocolError);
    // 8 字节长度最高位为 1
    EXPECT_EQ(DecodeFrame(Bytes({0x81, 0x7F, 0x80, 0, 0, 0, 0, 0, 0, 0}), f, off),
              DFResult::ProtocolError);
}

// 偏移量连续解两帧
TEST(WsFrame, OffsetConsumption)
{
    auto f1 = EncodeFrame(OpCode::TEXT, "one");
    auto f2 = EncodeFrame(OpCode::TEXT, "two");
    std::string buf = f1 + f2;

    size_t off = 0;
    Frame f;

    ASSERT_EQ(DecodeFrame(buf, f, off), DFResult::Ok);
    EXPECT_EQ(f.payload, "one");

    ASSERT_EQ(DecodeFrame(buf, f, off), DFResult::Ok);
    EXPECT_EQ(f.payload, "two");

    EXPECT_EQ(off, buf.size());
}