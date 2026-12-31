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
#include <string>
#include "src/util/log.h"
#include "httpsession.h"
#include "src/util/configinit.h"

// session
namespace blue
{
    namespace http
    {
        static blue::Logger::LoggerPtr g_logger = BLUE_LOG_NAME("system");

        HttpSession::HttpSession(SocketStream::SocketStreamPtr stream, bool owner)
            : SocketStream(stream->getSock(), /*owner=*/false),
              m_stream(stream)
        {
        }

        HttpSession::HttpSession(MSocket::MSocketPtr sock, bool owner)
            : SocketStream(sock, /*owner=*/false)
        {
            m_stream = std::make_shared<SocketStream>(sock, owner);
        }

        Task<HttpSession::ReturnType> HttpSession::recvRequest(uint64_t timeout)
        {
            m_isFinish.store(false, std::memory_order_release);
            auto parser = Parser::CreateHttpRequestParser();
            parser->on_MessageComplate([this](blue::http::HttpRequest::HttpRequestPtr ptr) -> int
                                       {
                m_isFinish.store(true, std::memory_order_release);
                return 0; });
            parser->Init();

            std::vector<char> vec_data(s_http_request_buffer_size.load(std::memory_order_acquire));
            size_t offset = 0;

            do
            {
                uint64_t cap = s_http_request_buffer_size.load(std::memory_order_acquire);
                ssize_t n{};
                if (timeout > 0)
                {
                    n = co_await m_stream->readT(vec_data.data() + offset, cap - offset, 0, timeout);
                }
                else
                {
                    n = co_await m_stream->read(vec_data.data() + offset, cap - offset);
                }
                if (n == 0) // 客户端主动关闭连接
                {
                    // 连接关闭，尝试finalize
                    parser->Finalize(); // 告诉已经发送完数据了
                    if (m_isFinish)     // 监测一个完整的http request解析完毕
                    {
                        co_return {HttpSession::RecvStatus::OK, parser->getData()};
                    }
                    co_return {HttpSession::RecvStatus::CLOSE, nullptr};
                }
                if (n < 0)
                {
                    if (errno == ETIMEDOUT)
                    {
                        if (offset > 0)
                        {
                            co_return {HttpSession::RecvStatus::TIMEOUT, nullptr};
                        }
                        co_return {HttpSession::RecvStatus::ERROR, nullptr};
                    }
                    // EAGIN 和 EWOULDBLOCK 和 EINTR 继续
                    if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                    {
                        continue;
                    }
                    co_return {HttpSession::RecvStatus::ERROR, nullptr};
                }
                parser->Execute(vec_data.data() + offset, n);
                offset += n;

                if (parser->getError() != HPE_OK)
                {
                    // CONNECT 请求的特殊处理：HPE_PAUSED_UPGRADE 是正常的
                    if (parser->getError() == HPE_PAUSED_UPGRADE)
                    {
                        // CONNECT 请求已解析完成，返回 OK
                        co_return {HttpSession::RecvStatus::OK, parser->getData()};
                    }
                    BLUE_LOG_ERROR(g_logger) << "error: " << parser->getErrorName()
                                             << "error_pos: " << parser->getErrorPos()
                                             << "error_reason: " << parser->getErrorReason();
                    co_return {HttpSession::RecvStatus::ERROR, nullptr};
                }
                if (m_isFinish.load(std::memory_order_acquire))
                {
                    co_return {HttpSession::RecvStatus::OK, parser->getData()};
                }

                // 数据不够放了
                if (offset >= cap)
                {
                    s_http_request_buffer_size.store(cap * 2, std::memory_order_release); // 热更新
                    vec_data.resize(cap * 2);
                }
            } while (true);

            co_return {HttpSession::RecvStatus::ERROR, nullptr};
        }

        Task<int> HttpSession::sendResponse(HttpResponse::HttpResponsePtr response, HttpRequest::HttpRequestPtr request, uint64_t timeout)
        {
            std::string encoding = request->getHeader("Accept-Encoding", "");
            std::string body = response->getBody();

            if (!body.empty() && checkEncoding(encoding, "gzip"))
            {
                if (body.size() > 20)
                {
                    body = response->compress(body);
                    response->setBody(body);
                    response->setHeader("Content-Length", std::to_string(body.size()));
                    response->setHeader("Content-Encoding", "gzip");
                }
            }
            std::string str = response->toString();
            size_t header_end = str.find("\r\n\r\n");
            if (header_end != std::string::npos)
            {
                BLUE_LOG_WARN(g_logger) << str.substr(0, header_end);
            }
            auto res = co_await m_stream->writeFixSize(str.c_str(), str.size(), 0, timeout);
            co_return res;
        }

        bool HttpSession::checkEncoding(const std::string &encoding, const char *tem)
        {
            std::stringstream ss(encoding);
            std::string item;
            bool ans = false;
            while (std::getline(ss, item, ','))
            {
                item.erase(0, item.find_first_not_of(' '));
                item.erase(item.find_last_not_of(' ') + 1);
                if (item == tem || item.find(tem) != std::string::npos)
                {
                    ans = true;
                    break;
                }
            }
            return ans;
        }

    }
}
