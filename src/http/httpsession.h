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
/**
 * @file httpsession.h
 * @brief http session模块,用于发送响应和解析请求
 * @author blue
 * @email homeheyang@outlook.com
 * @date 2026.5.14
 * @copyright Copyright (c) 2026年 blue
 */
#ifndef BLUE_HTTP_HTTPSESSION_H
#define BLUE_HTTP_HTTPSESSION_H
#include <string>
#include <vector>
#include "src/net/msocketstream.h"
#include "src/net/sslsocket.h"
#include "src/core/task.h"
#include "http.h"
#include "httpParser.h"

// session
namespace blue
{
    namespace http
    {
        class HttpSession : public SocketStream
        {
        public:
            enum class RecvStatus
            {
                OK,    // 解析完成
                ERROR, // 真正的错误
                CLOSE,  // 用户主动关闭
                TIMEOUT // 读超时
            };

        public:
            using HttpSessionPtr = std::shared_ptr<HttpSession>;
            using ReturnType = std::pair<RecvStatus, HttpRequest::HttpRequestPtr>;

        public:
            /**
             * @brief 服务器端与客户端一次连接的抽象
             * @param sock 用客户端sockfd封装的对象
             * @param owner 是否完全交给会话管理客户端sockfd对象,默认 false
             */
            HttpSession(SocketStream::SocketStreamPtr stream, bool owner = false);

            /**
             * @brief 接收socket
             */
            HttpSession(MSocket::MSocketPtr sock, bool owner = false);

            /**
             * @brief 接收客户端请求并解析
             * @return 返回一对值(recvStatus,httpRequestPtr)
             * @note recvStatus返回有 ok,error,close(客户端主动关闭连接)
             */
            Task<ReturnType> recvRequest(uint64_t timeout = 0);

            /**
             * @brief 对客户端发送的请求予以响应
             * @param response 响应对象智能指针
             * @param request 解析后的request.拿到发送发有没有Accept-Encoding
             */
            Task<int> sendResponse(HttpResponse::HttpResponsePtr response, HttpRequest::HttpRequestPtr request, uint64_t timeout = 0);

            /**
             * @brief 检查encoding是否含有tem
             * @param encoding 一系列解压和压缩的方式字符串
             * @param tem 检查是否包含tem方式
             */
            bool checkEncoding(const std::string &encoding, const char *tem);

        private:
            // bool m_isFinish = false;
            std::atomic<bool> m_isFinish{false};
            SocketStream::SocketStreamPtr m_stream;
        };
    }
}

#endif