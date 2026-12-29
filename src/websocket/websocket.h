#pragma once
#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <mutex>
#include <atomic>
#include "src/core/task.h"
#include "src/core/asyncio.h"
#include "src/http/httpsession.h"
#include "src/util/util.h"
#include "src/core/wait_group.h"

namespace blue
{
    namespace ws
    {
        enum class OpCode : uint8_t
        {
            CONTINUATION = 0x0,
            TEXT = 0x1,
            BINARY = 0x2,
            CLOSE = 0x8,
            PING = 0x9,
            PONG = 0xA,
        };

        enum class DFResult
        {
            Ok,           // 成功解析一帧，offset 已前进
            NeedMore,     // 数据不足，offset 不变，等待更多字节
            ProtocolError // 帧格式非法，offset 不变，调用方应关闭连接
        };

        struct Frame
        {
            bool fin{false};             // FIN标志
            OpCode opcode{OpCode::TEXT}; // 操作码
            bool masked{false};          // 掩码
            std::string payload{};       // 负载数据
        };

        // 把帧编码为字节流 -- server -> client
        inline std::string EncodeFrame(OpCode op, const std::string &payload, bool fin = true)
        {
            std::string out;
            out.reserve(payload.size() + 10);
            // 第一个字节 最高位7 FIN, 6-4 RSV1/RSV2/RSV3, 3-0 opcode
            out.push_back(static_cast<char>((fin ? 0x80 : 0x00) | static_cast<uint8_t>(op)));

            size_t len = payload.size();
            if (len < 126) // 0 ~ 125 短负载
            {
                out.push_back(static_cast<char>(len));
            }
            else if (len <= 0xFFFF) // 2 ^ 16 - 1 -- 126 ~ 65535
            {
                // 第二个字节写 126 表示后续有 2字节(16bit)长度
                out.push_back(static_cast<char>(126));
                // 先写高字节再写低字节
                out.push_back(static_cast<char>((len >> 8) & 0xFF));
                out.push_back(static_cast<char>(len & 0xFF));
            }
            else // > 65535
            {
                // 127表示后续有8字节长度
                out.push_back(static_cast<char>(127));
                for (int i{7}; i >= 0; i--)
                {
                    out.push_back(static_cast<char>((len >> (i * 8)) & 0xFF));
                }
            }
            out.append(payload);
            return out;
        }

        static inline bool HasByte(const std::string &buf, size_t pos, uint64_t need)
        {
            if (need > buf.size() || pos > buf.size() - static_cast<size_t>(need))
            {
                return false;
            }
            return true;
        }

        // 从buf[offset] 解析帧，返回是否成功
        // 成功：offset 前进 consumed 字节，返回 true。
        // 数据不足：offset 不变，返回 false（调用方应等待更多数据）。
        // 格式非法：offset 不变，返回 false（调用方应关闭连接；如需区分可改返回枚举）。
        inline DFResult DecodeFrame(const std::string &buf, Frame &frame, size_t &offset)
        {
            const size_t total = buf.size();
            if (offset > total)
            {
                return DFResult::ProtocolError;
            }

            if (total - offset < 2)
            {
                return DFResult::NeedMore;
            }

            const uint8_t *p = reinterpret_cast<const uint8_t *>(buf.data()) + offset;

            uint8_t b0{p[0]};
            uint8_t b1{p[1]};

            // RSV1~3：未协商扩展时必须为 0
            if (b0 & 0x70)
            {
                return DFResult::ProtocolError;
            }

            // FIN
            frame.fin = (b0 & 0x80) != 0;
            // 低四位是 opcode
            frame.opcode = static_cast<OpCode>(b0 & 0x0F);
            frame.masked = (b1 & 0x80) != 0;

            uint8_t op = b0 & 0x0F;
            if (op > 0x0A)
            {
                return DFResult::ProtocolError;
            }

            // 控制帧（0x8~0xA）规则：FIN 必须为 1，负载 ≤ 125，不能分片
            bool isControl{(op & 0x08) != 0};
            uint64_t len{static_cast<uint64_t>(b1 & 0x7F)};
            if (isControl)
            {
                if (!frame.fin)
                {
                    return DFResult::ProtocolError;
                }
                if (len > 125)
                {
                    return DFResult::ProtocolError;
                }
            }

            size_t pos{2};

            if (len == 126)
            {
                if (!HasByte(buf, pos + offset, 2))
                {
                    return DFResult::NeedMore;
                }
                len = (static_cast<uint8_t>(p[pos]) << 8) | p[pos + 1];
                if (len < 126)
                {
                    return DFResult::ProtocolError;
                }
                pos += 2;
            }
            else if (len == 127)
            {
                if (!HasByte(buf, pos + offset, 8))
                {
                    return DFResult::NeedMore;
                }
                len = 0;
                for (int i{}; i < 8; i++)
                {
                    len = (len << 8) | p[pos + i];
                }
                pos += 8;
                if (len & 0x8000000000000000ULL)
                {
                    return DFResult::ProtocolError;
                }
                if (len <= 0xFFFF)
                {
                    return DFResult::ProtocolError;
                }
            }

            const size_t maskLen = frame.masked ? 4 : 0;
            if (!HasByte(buf, pos, maskLen))
            {
                return DFResult::NeedMore;
            }
            const size_t payloadPos = pos + maskLen;
            if (!HasByte(buf, payloadPos + offset, len))
            {
                return DFResult::NeedMore;
            }

            const uint8_t *mask = frame.masked ? (p + pos) : nullptr;

            frame.payload.resize(static_cast<size_t>(len));
            if (frame.masked)
            {
                for (size_t i{}; i < frame.payload.size(); i++)
                {
                    frame.payload[i] = static_cast<char>(static_cast<uint8_t>(p[payloadPos + i]) ^ mask[i & 3]);
                }
            }
            else if (len > 0)
            {
                std::memcpy(frame.payload.data(), p + payloadPos, static_cast<size_t>(len));
            }

            offset += payloadPos + static_cast<size_t>(len);
            return DFResult::Ok;
        }

        std::string ComputeAcceptKey(const std::string &clientKey);

        class WebSocketConn : public std::enable_shared_from_this<WebSocketConn>
        {
        public:
            using WsMsgCallBack = std::function<Task<void>(const std::shared_ptr<WebSocketConn> &, const std::string &)>;
            using WsCloseCallBack = std::function<void(const std::shared_ptr<WebSocketConn> &)>;

        public:
            WebSocketConn(http::HttpSession::HttpSessionPtr session,
                          http::HttpRequest::HttpRequestPtr req);

            // 握手：发 101，成功返回 true
            Task<bool> accept();

            // 帧循环：读帧、分发、直到 close/error
            Task<void> run();

            // 处理帧
            Task<void> handleFrame(Frame frame);

            // 发送文本
            Task<void> sendText(std::string text);

            Task<void> sendPing(std::string payload);

            Task<void> sendRaw(const std::string &frame, std::shared_ptr<WaitGroup> wg);

            // 关闭
            Task<void> sendClose();

            void setOnMessage(WsMsgCallBack cb) { m_onMessage = std::move(cb); }
            void setOnClose(WsCloseCallBack cb) { m_onClose = std::move(cb); }

            const std::string &path() const { return m_req->getPath(); }
            const std::string &nickName() const noexcept { return m_nickname; }
            const std::string &room() const noexcept { return m_room; }
            void setNickName(const std::string &n) noexcept { m_nickname = n; }
            void setRoom(const std::string &room) noexcept { m_room = room; }

            // 心跳
            void touch()
            {
                m_lastActiveMs.store(blue::GetCurrentMsbySysClock(), std::memory_order_release);
            }

            uint64_t lastActiveMs() const noexcept
            {
                return m_lastActiveMs.load(std::memory_order_acquire);
            }

            // 心跳定时器
            void startHeartBeat(blue::IOManager *iom, uint64_t intervalMs, uint64_t timeoutMs);
            void stopHeartBeat();
        private:
            http::HttpSession::HttpSessionPtr m_session;
            http::HttpRequest::HttpRequestPtr m_req;
            WsMsgCallBack m_onMessage;
            WsCloseCallBack m_onClose;
            std::atomic<bool> m_close{false};
            std::atomic<uint64_t> m_lastActiveMs{0};
            std::string m_nickname;
            std::string m_room;
            std::shared_ptr<blue::Timer> m_heartbeatTimer;
            std::mutex m_timerMutex;
            std::mutex m_writeMutex;
        };
    }
}