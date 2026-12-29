#include <openssl/sha.h>
#include <openssl/evp.h>
#include "src/websocket/websocket.h"
#include "src/util/log.h"
#include "src/util/crypto.h"

namespace blue
{
    namespace ws
    {
        static Logger::LoggerPtr g_logger = BLUE_LOG_NAME("system");
        static const char *WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

        std::string ComputeAcceptKey(const std::string &clientKey)
        {
            std::string combined = clientKey + WS_GUID;
            auto digest = crypto::Sha1(combined);
            return crypto::Base64Encode(digest);
        }

        WebSocketConn::WebSocketConn(http::HttpSession::HttpSessionPtr session,
                                     http::HttpRequest::HttpRequestPtr req)
            : m_session(std::move(session)), m_req(std::move(req))
        {
        }

        void WebSocketConn::startHeartBeat(blue::IOManager *iom, uint64_t intervalMs, uint64_t timeoutMs)
        {
            if (!iom)
            {
                return;
            }
            touch();

            std::weak_ptr<WebSocketConn> wp = shared_from_this();
            // 添加一个循环定时器
            m_heartbeatTimer = iom->addTimer(intervalMs, nullptr, [wp, iom, intervalMs, timeoutMs]()
                                             {
                auto sp = wp.lock();
                if (!sp)
                {
                    return;
                }
                uint64_t now = blue::GetCurrentMsbySysClock();
                uint64_t last = sp->lastActiveMs();
                if (now - last > timeoutMs)
                {
                    // 超时，关闭
                    BLUE_LOG_WARN(g_logger) << "WS heartbeat timeout, close conn";
                    // 不能在这个回调里 co_await，schedule 一个 close 任务
                    iom->schedule(sp->sendClose());
                    return;
                }
                std::string empty{};
                iom->schedule(sp->sendPing(empty)); }, -1, true);
        }

        void WebSocketConn::stopHeartBeat()
        {
            std::lock_guard<std::mutex> lock(m_timerMutex);
            if (m_heartbeatTimer)
            {
                m_heartbeatTimer->cancel();
                m_heartbeatTimer = nullptr;
            }
        }

        Task<bool> WebSocketConn::accept()
        {
            auto key = m_req->getHeader("Sec-WebSocket-Key");
            if (key.empty())
            {
                co_return false;
            }

            crypto::Bytes raw;
            if (!crypto::Base64Decode(key, raw) || raw.size() != 16)
            {
                co_return false; // 非法 key
            }

            auto accept = ComputeAcceptKey(key);

            std::string resp =
                "HTTP/1.1 101 Switching Protocols\r\n"
                "Upgrade: websocket\r\n"
                "Connection: Upgrade\r\n"
                "Sec-WebSocket-Accept: " +
                accept + "\r\n"
                         "\r\n";
            ssize_t n = co_await m_session->writeFixSize(resp.c_str(), resp.size());
            co_return n > 0;
        }

        Task<void> WebSocketConn::run()
        {
            std::string buf{};
            size_t readOffset{};
            char tmp[4096];
            while (!m_close.load(std::memory_order_acquire))
            {
                ssize_t n = co_await m_session->read(tmp, sizeof(tmp));
                if (n <= 0)
                {
                    break;
                }
                buf.append(tmp, n);

                while (true)
                {
                    Frame frame;
                    DFResult r = DecodeFrame(buf, frame, readOffset);
                    if (r == DFResult::Ok)
                    {
                        co_await handleFrame(std::move(frame));
                        continue;
                    }
                    if (r == DFResult::NeedMore)
                    {
                        break;
                    }
                    // ProtocolError
                    if (m_onClose)
                    {
                        m_onClose(shared_from_this());
                    }
                    co_return;
                }
                if (readOffset > 64 * 1024)
                {
                    buf.erase(0, readOffset);
                    readOffset = 0;
                }
            }
        }

        Task<void> WebSocketConn::handleFrame(Frame frame)
        {
            touch();
            switch (frame.opcode)
            {
            case OpCode::CLOSE:
            {
                co_await sendClose();
                if (m_onClose)
                {
                    m_onClose(shared_from_this());
                }
                co_return;
            }
            case OpCode::PING:
            {
                auto pong = EncodeFrame(OpCode::PONG, frame.payload);
                {
                    std::lock_guard<std::mutex> lock(m_writeMutex);
                    co_await m_session->writeFixSize(pong.c_str(), pong.size());
                }
                co_return;
            }
            case OpCode::PONG:
            {
                co_return;
            }
            case OpCode::TEXT:
                [[fallthrough]];
            case OpCode::BINARY:
            {
                if (m_onMessage)
                {
                    co_await m_onMessage(shared_from_this(), frame.payload);
                }
                co_return;
            }
            }
        }

        Task<void> WebSocketConn::sendText(std::string text)
        {
            if (m_close.load(std::memory_order_acquire))
            {
                co_return;
            }
            auto frame = EncodeFrame(OpCode::TEXT, text);
            std::lock_guard<std::mutex> lock(m_writeMutex);
            co_await m_session->writeFixSize(frame.c_str(), frame.size());
        }

        Task<void> WebSocketConn::sendClose()
        {
            if (m_close.exchange(true, std::memory_order_acq_rel))
            {
                co_return;
            }
            auto frame = EncodeFrame(OpCode::CLOSE, "");
            std::lock_guard<std::mutex> lock(m_writeMutex);
            co_await m_session->writeFixSize(frame.c_str(), frame.size());
        }

        Task<void> WebSocketConn::sendPing(std::string payload)
        {
            if (m_close.load(std::memory_order_acquire))
            {
                co_return;
            }
            auto frame = EncodeFrame(OpCode::PING, payload);
            std::lock_guard<std::mutex> lock(m_writeMutex);
            co_await m_session->writeFixSize(frame.c_str(), frame.size());
        }

        Task<void> WebSocketConn::sendRaw(const std::string &frame, std::shared_ptr<WaitGroup> wg)
        {
            if (m_close.load(std::memory_order_acquire))
            {
                co_return;
            }
            std::lock_guard<std::mutex> lock(m_writeMutex);
            co_await m_session->writeFixSize(frame.c_str(), frame.size());
            wg->Done();
        }
    }
}