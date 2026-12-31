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
 * @file httpserver.h
 * @brief http server模块,继承TcpServer,作为http服务器,支持wbsocket, 代理等等
 * @author blue
 * @email homeheyang@outlook.com
 * @date 2026.5.17
 * @copyright Copyright (c) 2026年 blue
 */
#ifndef BLUE_HTTP_HTTPSERVER_H
#define BLUE_HTTP_HTTPSERVER_H
#define USE_GUMBO
#include <random>
#include "src/http/httpconnection.h"
#include "src/http/httpsession.h"
#include "src/http/httprouter.h"
#include "src/net/tcpServer.h"
#include "src/core/task.h"
#include "src/http/middleware.h"

// http server
namespace blue
{
    namespace http
    {
        /* 服务器端 */
        class HttpServer : public TcpServer
        {
        public:
            using HttpServerPtr = std::shared_ptr<HttpServer>;

        public:
            /**
             * @brief http服务构造函数
             * @param keepAlive 服务器是否选择保持长连接,true表示保持长连接
             * @param manager 工作iomanager
             * @param acceptmanager 处理accpet的iomanager
             */
            HttpServer(bool keepAlive = false, IOManager *manager = IOManager::GetThis(),
                       IOManager *acceptmanager = IOManager::GetThis());

            void setRecvTimeout(uint64_t ms) { m_recvTimeoutMs = ms; }

            void setSendTimeout(uint64_t ms) { m_sendTimeoutMs = ms; }

            uint64_t getRecvTimeout() const { return m_recvTimeoutMs; }
            
            uint64_t getSendTimeout() const { return m_sendTimeoutMs; }

            /**
             * @brief GET
             * @param path 路径
             * @param Handle 回调函数
             */
            template <typename F>
            void Get(const std::string &path, F &&handle) { RegisterImpl(HttpMethod::GET, path, ToAsync(std::forward<F>(handle))); }

            /**
             * @brief POST
             * @param path 路径
             * @param Handle 回调函数
             */
            template <typename F>
            void Post(const std::string &path, F &&handle) { RegisterImpl(HttpMethod::POST, path, ToAsync(std::forward<F>(handle))); }

            /**
             * @brief PUT
             * @param path 路径
             * @param Handle 回调函数
             */
            template <typename F>
            void Put(const std::string &path, F &&handle) { RegisterImpl(HttpMethod::PUT, path, ToAsync(std::forward<F>(handle))); }

            /**
             * @brief DELETE
             * @param path 路径
             * @param Handle 回调函数
             */
            template <typename F>
            void Delete(const std::string &path, F &&handle) { RegisterImpl(HttpMethod::DELETE, path, ToAsync(std::forward<F>(handle))); }

            /**
             * @brief PATCH
             * @param path 路径
             * @param Handle 回调函数
             */
            template <typename F>
            void Patch(const std::string &path, F &&handle) { RegisterImpl(HttpMethod::PATCH, path, ToAsync(std::forward<F>(handle))); }

            /**
             * @brief 注册
             * @param method 方法
             * @param path 路径
             * @param handle 回调函数
             */
            template <typename F>
            void Register(HttpMethod method, const std::string &path, F &&handle)
            {
                RegisterImpl(method, path, ToAsync(std::forward<F>(handle)));
            }

            /**
             * @brief 关闭服务器
             */
            bool ShutDownServer();

            /**
             * @brief 注册中间件
             */
            template <typename F>
            void Use(F &&mw)
            {
                m_middlewares.push_back(ToAsync(std::forward<F>(mw)));
            }

            /**
             * @brief 注册多个中间件
             */
            template <typename... Args>
            void UseMul(Args &&...args)
            {
                (this->Use(std::forward<Args>(args)), ...);
            }

        protected:
            /**
             * @brief 处理客户端和服务端的请求和响应
             * @param sock 客户端socket对象智能指针
             */
            virtual Task<void> handleClient(MSocket::MSocketPtr sock) override;

            /**
             * @brief 设置ip和port
             * @param address ip地址
             * @param ip 需要被设置的ip
             * @param port 需要被设置的port
             */
            void setIpAndPort(blue::IPAddress::IPAddressPtr address, std::string &ip, std::string &port);

        private:
            void RegisterImpl(HttpMethod method, const std::string &path, AsyncFunc handle);

        private:
            uint64_t m_recvTimeoutMs = 30000; // 读请求超时/keep-alive 空闲超时，默认 30s
            uint64_t m_sendTimeoutMs = 30000; // 读请求超时/keep-alive 空闲超时，默认 30s
        private:
            bool m_keepAlive;
            std::string m_remoteIP = "";
            std::string m_remotePort = "";
            std::string m_localIp = "";
            std::string m_localPort = "";
            std::shared_ptr<RouterDispatch> m_router;
            std::atomic<bool> m_shutdown{false};

        private:
            std::mutex m_mutex;
            std::vector<MSocket::MSocketWPtr> m_clients;
            std::vector<AsyncFunc> m_middlewares;
        };

    }
}

#endif