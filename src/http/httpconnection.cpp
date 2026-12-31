/*
 * BlueRedis - High Performance Redis Server based on C++20 Coroutine
 * Copyright (C) 2026 blue
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "httpconnection.h"
#include <string>
#include <fcntl.h>
#include "src/util/log.h"
#include "src/core/asyncio.h"
#include "src/util/configinit.h"
#include "src/util/macro.h"

// http connnection
namespace blue
{
    namespace http
    {
        static blue::Logger::LoggerPtr g_logger = BLUE_LOG_NAME("system");

        HttpConnection::HttpConnection(SocketStream::SocketStreamPtr stream, uint64_t time, bool owner)
            : SocketStream(stream->getSock(), /*owner=*/false),
              m_stream(stream),
              m_createTime(time)
        {
        }

        HttpConnection::~HttpConnection()
        {
            // BLUE_LOG_INFO(g_logger) << "HttpConnection::~HttpConnection";
        }

        void HttpConnection::reset()
        {
            m_isBusy.store(false, std::memory_order_release);
            auto sock = getSock();
            if (sock && sock->isConnected())
            {
                int fd = sock->getSocketfd();

                // 循环读取并丢弃所有残留数据
                constexpr int kBUfferSize = 4096 * 2;
                auto buf = std::make_unique<char[]>(kBUfferSize);
                // 清理残留，用 MSG_DONTWAIT
                while (::recv(fd, buf.get(), kBUfferSize, MSG_DONTWAIT) > 0)
                {
                }
            }
            m_leftover.clear();
            return;
        }

        Task<HttpConnection::ReturnType> HttpConnection::recvResponse(uint64_t timeout)
        {
            m_isFinish.store(false, std::memory_order_release);
            auto parser = Parser::CreateHttpResponseParser();

            // 解析完成的回调函数
            parser->on_MessageComplate([this, &parser](blue::http::HttpResponse::HttpResponsePtr ptr) -> int
                                       {
                m_isFinish.store(true, std::memory_order_release);
                parser->Pause();
                return 0; });

            // 是否开启流式
            if (m_isStreaming)
            {
                parser->on_Body([](const std::string &data) -> int
                                {
                    BLUE_LOG_INFO(g_logger) << data << std::flush;
                    return 0; });
            }
            // 初始化解析器
            parser->Init();

            std::string pending = std::move(m_leftover);
            m_leftover.clear();

            // 存放解析过程的数据
            std::vector<char> vec_data(s_http_response_buffer_size.load(std::memory_order_acquire));
            size_t offset = 0;

            auto readSome = [this, timeout](void *buf, size_t len) -> Task<ssize_t>
            {
                if (timeout > 0)
                {
                    co_return co_await m_stream->readT(buf, len, 0, timeout);
                }
                co_return co_await m_stream->read(buf, len, 0);
            };

            auto feed = [&](const char *p, size_t len) -> int
            {
                parser->Execute(p, len);
                if (parser->getError() != HPE_OK && parser->getError() != HPE_PAUSED)
                {
                    BLUE_LOG_ERROR(g_logger) << "parse error: " << parser->getErrorName()
                                             << " reason: " << parser->getErrorReason();
                    return -1;
                }
                if (m_isFinish.load(std::memory_order_acquire))
                {
                    // 保存未消费字节
                    const char *ep = parser->getErrorPos();
                    if (ep >= p && ep < p + len)
                    {
                        size_t consumed = ep - p;
                        if (consumed < len)
                        {
                            m_leftover.assign(p + consumed, len - consumed);
                        }
                    }
                    return 0; // 完成
                }
                return 1;
            };

            // 先处理 leftover
            if (!pending.empty())
            {
                int r = feed(pending.data(), pending.size());
                if (r == -1)
                {
                    co_return {RecvStatus::ERROR, nullptr};
                }
                if (r == 0)
                {
                    co_return {RecvStatus::OK, parser->getData()};
                }
                // 未完成，继续读
            }

            do
            {
                size_t cap = s_http_response_buffer_size.load(std::memory_order_acquire);
                ssize_t n = co_await readSome(vec_data.data() + offset, cap - offset);
                // 对方主动关闭连接
                if (n == 0)
                {
                    // 连接关闭，尝试finalize，告诉解析器已经发送完数据了
                    parser->Finalize();
                    // 监测一个完整的http response解析完毕
                    if (m_isFinish.load(std::memory_order_acquire))
                    {
                        co_return {RecvStatus::OK, parser->getData()};
                    }
                    co_return {RecvStatus::CLOSE, nullptr};
                }
                if (n < 0)
                {
                    // EAGIN 和 EWOULDBLOCK 极其难发生除非errno被污染，因为使用了协程搭配epoll后被resume回来说明epoll成功
                    if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                    {
                        continue;
                    }
                    co_return {RecvStatus::ERROR, nullptr};
                }

                int r = feed(vec_data.data() + offset, n);
                if (r == -1)
                {
                    co_return {RecvStatus::ERROR, nullptr};
                }
                if (r == 0)
                {
                    co_return {RecvStatus::OK, parser->getData()};
                }
                offset += n;

                // 数据不够放了
                if (offset >= cap)
                {
                    s_http_response_buffer_size.store(cap * 2, std::memory_order_release);
                    vec_data.resize(cap * 2);
                }
            } while (true);

            co_return {RecvStatus::ERROR, nullptr};
        }

        Task<int> HttpConnection::sendRequest(HttpRequest::HttpRequestPtr request, uint64_t timeout)
        {
            std::string body = request->getBody();
            if (!body.empty() && body.size() > 20)
            {
                body = request->compress(body);
                request->setBody(body);
                request->setHeader("Content-Encoding", "gzip");
                request->setHeader("Content-Length", std::to_string(body.size()));
            }
            else if (request->getMethod() == HttpMethod::POST ||
                     request->getMethod() == HttpMethod::PUT ||
                    request->getMethod() == HttpMethod::PATCH)
            {
                request->setHeader("Content-Length", "0");
            }
            // 希望服务器返回压缩响应
            request->setHeader("Accept-Encoding", "gzip");
            std::string str = request->toString();
            auto res = co_await m_stream->writeFixSize(str.c_str(), str.size(), 0, timeout);
            co_return res;
        }

        Task<std::shared_ptr<HttpResult>> HttpConnection::DoRequest(http::HttpRequest::HttpRequestPtr req,
                                                                    blue::Url::UrlPtr url,
                                                                    uint64_t timeout_ms)
        {
            auto addr = url->createAddress();
            if (!addr)
            {
                co_return std::make_shared<HttpResult>((int)(HttpResult::ResultStatus::INVALID_HOST),
                                                       nullptr,
                                                       "invaild requst host, unicodehost : " + url->getUnicodeHost() +
                                                           "asciihost : " + url->getHost());
            }
            auto sock = blue::MSocket::CreateTcp(addr);
            if (!sock)
            {
                co_return std::make_shared<HttpResult>((int)(HttpResult::ResultStatus::CREATE_SOCKET_ERROR),
                                                       nullptr,
                                                       "create socket failed, addr : " + addr->toString() +
                                                           " error " + std::to_string(errno) +
                                                           " strerror : " + std::string(strerror(errno)));
            }
            bool ret = co_await sock->connect(addr);
            if (!ret)
            {
                co_return std::make_shared<HttpResult>((int)(HttpResult::ResultStatus::CONNECT_FAILED),
                                                       nullptr,
                                                       "connect failed, addr : " + addr->toString() +
                                                           " error " + std::to_string(errno) +
                                                           " strerror : " + std::string(strerror(errno)));
            }

            bool isSSl = (url->getScheme() == "https");
            BLUE_LOG_WARN(g_logger) << "Connecting to " << addr->toString()
                                    << ":" << url->getPort()
                                    << " isSSL=" << isSSl;
            std::shared_ptr<SSLSocket> ssl_sock;
            HttpConnection::HttpConnectionPtr connect;
            if (isSSl)
            {
                ssl_sock = std::make_shared<SSLSocket>(sock, true, false);
                SSL_set_tlsext_host_name(ssl_sock->getSSL(), url->getHost().c_str());
                if (!ssl_sock->isValid())
                {
                    co_return std::make_shared<HttpResult>((int)HttpResult::ResultStatus::SSL_INVALID_SSL,
                                                           nullptr,
                                                           "SSL invalid");
                }
                bool tem = co_await ssl_sock->handshake();
                if (!tem)
                {
                    BLUE_LOG_ERROR(g_logger) << "SSL handshake failed for: " << url->getUnicodeHost();
                    unsigned long e = ERR_get_error();
                    char buf[256];
                    ERR_error_string_n(e, buf, sizeof(buf));
                    BLUE_LOG_ERROR(g_logger) << "SSL error: " << buf;
                    co_return std::make_shared<HttpResult>((int)HttpResult::ResultStatus::SSL_HANDSHAKE_FAILED,
                                                           nullptr,
                                                           "SSL handshake failed");
                }
                connect = std::make_shared<HttpConnection>(ssl_sock);
            }
            else
            {
                auto stream = std::make_shared<SocketStream>(sock);
                connect = std::make_shared<HttpConnection>(stream);
            }

            int rt = co_await connect->sendRequest(req, timeout_ms);
            if (rt == 0)
            {
                co_return std::make_shared<HttpResult>((int)(HttpResult::ResultStatus::SEND_CLOSE_BY_PEER),
                                                       nullptr,
                                                       "send request closed by peer : " + addr->toString());
            }
            if (rt < 0)
            {
                if (errno == ETIMEDOUT)
                {
                    co_return std::make_shared<HttpResult>((int)(HttpResult::ResultStatus::TIMEOUT),
                                                           nullptr,
                                                           "send request timeout, addr : " + sock->getRemoteAddress()->toString() + " timeout_ms : " + std::to_string(timeout_ms));
                }
                co_return std::make_shared<HttpResult>((int)(HttpResult::ResultStatus::SEND_SOCKET_ERROR),
                                                       nullptr,
                                                       "send socket, errno : " + std::to_string(errno) +
                                                           " strerror : " + std::string(strerror(errno)));
            }

            auto [status, response] = co_await connect->recvResponse(timeout_ms);
            if (!response)
            {
                if (errno == ETIMEDOUT)
                {
                    co_return std::make_shared<HttpResult>((int)(HttpResult::ResultStatus::TIMEOUT),
                                                           nullptr,
                                                           "recvresponse timeout, addr : " + addr->toString() +
                                                               " timeout_ms : " + std::to_string(timeout_ms));
                }
                co_return std::make_shared<HttpResult>((int)(status),
                                                       nullptr,
                                                       "recvresponse error, errno : " + std::to_string(errno) +
                                                           " strerror : " + std::string(strerror(errno)));
            }
            co_return std::make_shared<HttpResult>((int)(HttpResult::ResultStatus::OK), response, "ok");
        }

        HttpConnectionPool::HttpConnectionPool(const std::string &host, const std::string &vhost,
                                               uint16_t port, uint64_t aliveTime,
                                               uint32_t maxRequest, const std::string &scheme, uint32_t maxSize)
            : m_scheme(scheme), m_host(host), m_vhost(vhost),
              m_maxAliveTime(aliveTime), m_maxSize(maxSize),
              m_maxRequest(maxRequest), m_port(port)
        {
        }

        HttpConnectionPool::~HttpConnectionPool()
        {
            for (auto conn : m_pool)
            {
                if (conn)
                {
                    conn->reset();
                    delete conn;
                }
            }
            m_pool.clear();
        }

        uint32_t HttpConnectionPool::getIdleCounts() const
        {
            MmutexType::lockSco lock(m_mutex);
            return m_pool.size();
        }

        Task<std::unique_ptr<HttpConnection, HttpConnectionPool::Deleter>>
        HttpConnectionPool::getConnnection()
        {
            uint64_t nowms = blue::GetCurrentMsbyc();
            std::vector<HttpConnection *> invalid_conn;
            HttpConnection *ptr = nullptr;
            MmutexType::lockSco lock(m_mutex);
            while (!m_pool.empty())
            {
                auto conn = *m_pool.begin();
                m_pool.pop_front();

                if (!conn->isConnected())
                {
                    invalid_conn.push_back(conn);
                    continue;
                }
                if (conn->m_createTime + m_maxAliveTime <= nowms)
                {
                    invalid_conn.push_back(conn);
                    continue;
                }

                bool excepted = false;
                // CAS 失败说明 busy，放回池尾跳过，不 delete
                if (!conn->m_isBusy.compare_exchange_strong(excepted, true))
                {
                    m_pool.push_back(conn);
                    continue;
                }
                ptr = conn;
                break;
            }
            lock.unlock();

            // 安全删除无效连接
            if (BLUE_UNLIKELY(invalid_conn.size() > m_total.load(std::memory_order_acquire)))
            {
                BLUE_LOG_ERROR(g_logger) << "error invalid_conns: " << invalid_conn.size()
                                         << "m_total valid conns: " << m_total.load(std::memory_order_acquire);
                co_return nullptr;
            }
            m_total.fetch_sub((int32_t)invalid_conn.size(), std::memory_order_acq_rel);
            for (auto i : invalid_conn)
            {
                delete i;
            }

            if (!ptr)
            {
                auto addr = blue::Address::LookupAnyIpAddress(m_host);
                if (!addr)
                {
                    BLUE_LOG_ERROR(g_logger) << "get addr failed, host : " << m_host;
                    co_return nullptr;
                }
                addr->setPort(m_port);
                auto sock = blue::MSocket::CreateTcp(addr);
                if (!sock)
                {
                    BLUE_LOG_ERROR(g_logger) << "create socket failed, addr : " << addr->toString();
                    co_return nullptr;
                }
                bool conn = co_await sock->connect(addr);
                if (!conn)
                {
                    BLUE_LOG_ERROR(g_logger) << "sock connect failed, addr : " << addr->toString();
                    co_return nullptr;
                }
                bool isSSl = (m_scheme == "https");
                std::shared_ptr<SSLSocket> ssl_sock;
                if (isSSl)
                {
                    ssl_sock = std::make_shared<SSLSocket>(sock, true, false);
                    SSL_set_tlsext_host_name(ssl_sock->getSSL(), m_host.c_str());
                    if (!ssl_sock->isValid())
                    {
                        BLUE_LOG_ERROR(g_logger) << "ssl_sock is not valid";
                        co_return nullptr;
                    }
                    bool tem = co_await ssl_sock->handshake();
                    if (!tem)
                    {
                        BLUE_LOG_ERROR(g_logger) << "SSl handshake failed, host : " << m_host;
                        unsigned long e = ERR_get_error();
                        char buf[256];
                        ERR_error_string_n(e, buf, sizeof(buf));
                        BLUE_LOG_ERROR(g_logger) << "SSL error: " << buf;
                        co_return nullptr;
                    }
                    ptr = new HttpConnection(ssl_sock, blue::GetCurrentMsbySysClock());
                }
                else
                {
                    auto stream = std::make_shared<SocketStream>(sock);
                    ptr = new HttpConnection(stream, blue::GetCurrentMsbySysClock());
                }
                ptr->m_isBusy.store(true, std::memory_order_release);
                m_total.fetch_add(1, std::memory_order_acq_rel);
            }
            // 改为使用unique_ptr
            co_return std::unique_ptr<HttpConnection, Deleter>(ptr, HttpConnectionPool::Deleter{this});
        }

        Task<std::shared_ptr<HttpResult>> HttpConnectionPool::doRequest(http::HttpRequest::HttpRequestPtr req,
                                                                        uint64_t timeout_ms)
        {
            // 从连接池拿连接
            auto conn = co_await getConnnection();
            if (!conn)
            {
                co_return std::make_shared<HttpResult>((int)(HttpResult::ResultStatus::POOL_GET_CONNECTION_FAILED),
                                                       nullptr,
                                                       "pool host : " + m_host + ":" + std::to_string(m_port));
            }
            auto sock = conn->getSock();
            if (!sock)
            {
                co_return std::make_shared<HttpResult>((int)(HttpResult::ResultStatus::POOL_INVALID_CONNECTION),
                                                       nullptr,
                                                       "invalid connection, host : " + m_host + ":" + std::to_string(m_port));
            }

            int rt = co_await conn->sendRequest(req, timeout_ms);
            if (rt == 0)
            {
                co_return std::make_shared<HttpResult>((int)(HttpResult::ResultStatus::SEND_CLOSE_BY_PEER),
                                                       nullptr,
                                                       "send request closed by peer : " + sock->getRemoteAddress()->toString());
            }
            if (rt < 0)
            {
                if (errno == ETIMEDOUT)
                {
                    co_return std::make_shared<HttpResult>((int)(HttpResult::ResultStatus::TIMEOUT),
                                                           nullptr,
                                                           "send request timeout, addr : " + sock->getRemoteAddress()->toString() + " timeout_ms : " + std::to_string(timeout_ms));
                }
                co_return std::make_shared<HttpResult>((int)(HttpResult::ResultStatus::SEND_SOCKET_ERROR),
                                                       nullptr,
                                                       "send socket, errno : " + std::to_string(errno) + " strerror : " + std::string(strerror(errno)));
            }

            auto [status, response] = co_await conn->recvResponse(timeout_ms);
            if (!response)
            {
                if (errno == ETIMEDOUT)
                {
                    co_return std::make_shared<HttpResult>((int)(HttpResult::ResultStatus::TIMEOUT),
                                                           nullptr,
                                                           "recvresponse timeout, addr : " + sock->getRemoteAddress()->toString() + " timeout_ms : " + std::to_string(timeout_ms));
                }
                co_return std::make_shared<HttpResult>((int)(status),
                                                       nullptr,
                                                       "recvresponse error, errno : " + std::to_string(errno) + " strerror : " + std::string(strerror(errno)));
            }
            co_return std::make_shared<HttpResult>((int)(HttpResult::ResultStatus::OK), response, "ok");
        }

        void HttpConnectionPool::ReleasePtr(HttpConnection *conn)
        {
            BLUE_LOG_WARN(g_logger) << " ReleasePtr begin! ";
            conn->m_requestSize++;
            if (!conn->isConnected() ||
                conn->m_createTime + m_maxAliveTime <= blue::GetCurrentMsbyc() ||
                conn->m_requestSize >= m_maxRequest)
            {
                delete conn;
                m_total.fetch_sub(1, std::memory_order_acq_rel);
                return;
            }
            conn->reset();
            // 放回池中或者delete
            MmutexType::lockSco lock(m_mutex);
            if (m_pool.size() < m_maxSize)
            {
                m_pool.push_back(conn);
                return;
            }
            lock.unlock();
            delete conn;
            m_total.fetch_sub(1, std::memory_order_acq_rel);
        }

    }
}
