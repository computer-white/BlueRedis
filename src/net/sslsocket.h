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
 * @file sslsocket.h
 * @brief ssl socket 模块，ssl读写，握手
 * @author blue
 * @email homeheyang@outlook.com
 * @date 2026.6.1
 * @copyright Copyright (c) 2026年 blue
 */
#ifndef BLUE_SSLSOCKET_H
#define BLUE_SSLSOCKET_H
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <memory>
#include "msocket.h"
#include "msocketstream.h"
#include "src/core/task.h"

// ssl socket
namespace blue
{
    class SSLSocket : public SocketStream
    {
    public:
        using SSLSocketPtr = std::shared_ptr<SSLSocket>;

    public:
        SSLSocket(MSocket::MSocketPtr sock, bool owner = false, bool isServer = true);

        ~SSLSocket();

        /**
         * @brief ssl握手
         */
        Task<bool> handshake();

        /**
         * @brief 超时的ssl握手
         * @param timeout_ms 超时毫秒
         */
        Task<bool> handshake(uint64_t timeout_ms);

        /**
         * @brief ssl握手是否成功结束
         */
        bool isHandshakeDone() const { return m_handshakedone; }

        /**
         * @brief 读取len长度内容到buf中
         * @param buf 存放读取内容的地址
         * @param len 想要读取的长度
         * @param flags 标志位
         * @return 返回实际读取的大小
         * @note 对socket上recv的抽象(出错返回实际读取)
         */
        Task<ssize_t> read(void *buf, size_t len, int flags = 0) override;

        /**
         * @brief 读取len长度内容到字节链表(byteArray)
         * @param data 字节链表指针
         * @param len 想要读取的长度
         * @param flags 标志位
         * @return 返回实际读取的大小
         * @note 对socket上recv的抽象(出错返回实际读取)
         */
        Task<ssize_t> read(ByteArray::ByteArrayPtr data, size_t len, int flags = 0) override;

        /**
         * @brief 将buf中len长度内容发送给对方
         * @param buf 存放输出内容的地址
         * @param len 想要输出的长度
         * @param flags 标志位
         * @return 返回实际写入的大小
         * @note 对socket上send的抽象(出错返回实际写入)
         */
        Task<ssize_t> write(const void *buf, size_t len, int flags = 0) override;

        /**
         * @brief 将data中len长度内容发送给对方
         * @param data 存放输出内容的地址
         * @param len 想要输出的长度
         * @param flags 标志位
         * @return 返回实际写入的大小
         * @note 对socket上send的抽象(出错返回实际写入)
         */
        Task<ssize_t> write(ByteArray::ByteArrayPtr data, size_t len, int flags = 0) override;

        /**
         * @brief 读取len长度内容到buf中
         * @param buf 存放读取内容的地址
         * @param len 想要读取的长度
         * @param timeout_ms 超时毫秒
         * @return 返回实际读取的大小
         * @note 对socket上recv的抽象(出错返回实际读取)
         */
        Task<ssize_t> readT(void *buf, size_t len, int flage = 0, uint64_t ms = 0);

        /**
         * @brief 将buf中len长度内容发送给对方
         * @param buf 存放输出内容的地址
         * @param len 想要输出的长度
         * @param timeout_ms 超时毫秒
         * @return 返回实际写入的大小
         * @note 对socket上send的抽象(出错返回实际写入)
         */
        Task<ssize_t> writeT(const void *buf, size_t len, int flage = 0, uint64_t ms = 0);

        /**
         * @brief 关闭流
         */
        void close() override;

        /**
         * @brief 获取原始 socket
         */
        MSocket::MSocketPtr getSocket() const { return m_sock; }

        /**
         * @brief 获取ssl
         */
        SSL *getSSL() const { return m_ssl; }

        bool isValid() const { return m_ssl != nullptr; }
        // 静态初始化（全局调用一次）
        static void initSSL(const std::string &);
        static void cleanupSSL();

    private:
        SSL *m_ssl;
        SSL_CTX *m_ctx;
        bool m_isServer;
        bool m_handshakedone;
    };
}
#endif