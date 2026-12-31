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
 * @file ssl_asynicio.h
 * @brief ssl上io操作异步实现
 * @author blue
 * @email homeheyang@outlook.com
 * @date 2026.6.14
 * @copyright Copyright (c) 2026年 blue
 */
#pragma once
#include <openssl/ssl.h>
#include <openssl/err.h>
#include "src/core/resume_ticket.h"
#include "src/core/io_manager.h"
#include "src/util/log.h"

namespace blue
{
    namespace xx
    {
        static blue::Logger::LoggerPtr g_logger = BLUE_LOG_NAME("system");
    }
    enum class SSLIo : uint32_t
    {
        READ,
        WRITE,
        CONNECT,
        ACCEPT
    };

    template <SSLIo sslIo, bool WithTimeOut = false>
    class SSLAsyncIo
    {
    private:
        SSL *ssl;
        void *buf;
        size_t len;
        uint64_t timeout_ms = 0;
        ssize_t ret = -1;
        Timer::TimerPtr timer = nullptr;
        int fd = -1;
        IOManager::Event event;
        std::shared_ptr<ResumeTicket> resumeTicket;
        std::shared_ptr<AsyncIoState> state;
        int old_error = 0;

    public:
        SSLAsyncIo(SSL *ssl, void *buf, size_t len)
            requires((sslIo == SSLIo::READ || sslIo == SSLIo::WRITE) && WithTimeOut == false)
            : ssl(ssl), buf(buf), len(len)
        {
        }
        SSLAsyncIo(SSL *ssl, void *buf, size_t len, uint64_t ms)
            requires(WithTimeOut && (sslIo == SSLIo::READ || sslIo == SSLIo::WRITE))
            : ssl(ssl), buf(buf), len(len), timeout_ms(ms)
        {
        }

        SSLAsyncIo(SSL *ssl)
            requires(sslIo == SSLIo::ACCEPT || sslIo == SSLIo::CONNECT)
            : ssl(ssl)
        {
        }

        SSLAsyncIo(SSL *ssl, uint64_t ms)
            requires((sslIo == SSLIo::ACCEPT || sslIo == SSLIo::CONNECT) && WithTimeOut)
            : ssl(ssl), timeout_ms(ms)
        {
        }

        ~SSLAsyncIo()
        {
            if (resumeTicket)
            {
                resumeTicket->m_armed.store(false, std::memory_order_release);
            }
            if (timer)
            {
                timer->cancel();
                timer = nullptr;
            }
            if (state && state->event_added.exchange(false, std::memory_order_acq_rel))
            {
                IOManager::GetThis()->delEvent(fd, event);
            }
        }

        ssize_t do_io()
        {
            if constexpr (sslIo == SSLIo::READ)
            {
                return SSL_read(ssl, buf, len);
            }
            else if constexpr (sslIo == SSLIo::WRITE)
            {
                return SSL_write(ssl, buf, len);
            }
            else if constexpr (sslIo == SSLIo::CONNECT)
            {
                return SSL_connect(ssl);
            }
            else if constexpr (sslIo == SSLIo::ACCEPT)
            {
                return SSL_accept(ssl);
            }
        }

        bool await_ready()
        {
            ret = do_io();
            if (ret >= 0)
            {
                return true;
            }
            int err = SSL_get_error(ssl, ret);
            if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE)
            {
                errno = EAGAIN;
                old_error = EAGAIN;
                return false; // 挂起提交一个任务
            }
            if (err == SSL_ERROR_ZERO_RETURN)
            {
                BLUE_LOG_ERROR(xx::g_logger) << "ssl 连接被关闭";
                ret = 0;
                return true; // 返回0交给上级处理
            }
            return true; // error
        }

        template <typename Promise>
        std::coroutine_handle<> await_suspend(std::coroutine_handle<Promise> h)
        {
            int err = SSL_get_error(ssl, ret);
            fd = SSL_get_fd(ssl); // 拿到底层 socket fd

            auto *iom = IOManager::GetThis();
            if (!iom)
            {
                BLUE_LOG_ERROR(xx::g_logger) << "not have iom";
                ret = -1;
                errno = EIO;
                return h; // 对称转移
            }

            int thr = h.promise().thr;

            resumeTicket = std::make_shared<blue::ResumeTicket>();
            resumeTicket->m_handle = h;
            resumeTicket->tb = h.promise().tb;
            resumeTicket->m_armed.store(true, std::memory_order_release);
            if (!state)
            {
                state = std::make_shared<AsyncIoState>();
            }

            if (err == SSL_ERROR_WANT_READ)
            {
                int tem = iom->addEvent(fd, IOManager::READ, resumeTicket, nullptr, thr); // 等可读
                if (tem)
                {
                    BLUE_LOG_ERROR(xx::g_logger) << " await_suspend addEvent() error, fd : " << fd;
                    resumeTicket->m_armed.store(false, std::memory_order_release);
                    ret = -1;
                    errno = EIO;
                    return h;
                }
                event = IOManager::READ;
                state->event_added.store(true, std::memory_order_release);
            }
            else if (err == SSL_ERROR_WANT_WRITE)
            {
                int tem = iom->addEvent(fd, IOManager::WRITE, resumeTicket, nullptr, thr); // 等可写
                if (tem)
                {
                    BLUE_LOG_ERROR(xx::g_logger) << " await_suspend addEvent() error, fd : " << fd;
                    resumeTicket->m_armed.store(false, std::memory_order_release);
                    ret = -1;
                    errno = EIO;
                    return h;
                }
                event = IOManager::WRITE;
                state->event_added.store(true, std::memory_order_release);
            }
            else
            {
                if constexpr (WithTimeOut)
                {
                    iom->scheduleCallBack([resumeTicket = resumeTicket]()
                                  { try_resume(resumeTicket); }, thr); // 其他错误且是定时任务，直接调度
                }
                else
                {
                    return h;
                }
            }
            if constexpr (WithTimeOut)
            {
                timer = iom->addTimer(timeout_ms, nullptr, [resumeTicket = resumeTicket, state = state, event = event, fd = fd]
                                      {
                    state->is_timeout.store(true, std::memory_order_release);
                    if (state->event_added.exchange(false, std::memory_order_acq_rel))
                    {
                        IOManager::GetThis()->delEvent(fd,event);
                    }
                    try_resume(resumeTicket); }, thr);
            }
            return std::noop_coroutine();
        }
        ssize_t await_resume()
        {
            if (timer)
            {
                timer->cancel();
                timer = nullptr;
            }
            if (state && state->event_added.exchange(false, std::memory_order_acq_rel))
            {
                IOManager::GetThis()->delEvent(fd, event);
            }
            if (state && state->is_timeout.load(std::memory_order_acquire))
            {
                errno = ETIMEDOUT;
                return -1;
            }
            // errno == EAGIN
            if (ret < 0 && (old_error == EAGAIN || old_error == EWOULDBLOCK))
            {
                ret = do_io();
            }
            if (ret < 0)
            {
                int err = SSL_get_error(ssl, ret);
                if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE)
                {
                    errno = EAGAIN;
                }
                if (err == SSL_ERROR_ZERO_RETURN)
                {
                    ret = 0; // 连接关闭
                }
            }
            return ret;
        }
    };

    inline auto SRead(SSL *ssl, void *buf, size_t len)
    {
        return SSLAsyncIo<SSLIo::READ, false>{ssl, buf, len};
    }

    inline auto SWrite(SSL *ssl, const void *buf, size_t len)
    {
        return SSLAsyncIo<SSLIo::WRITE, false>{ssl, const_cast<void *>(buf), len};
    }

    inline auto SReadT(SSL *ssl, void *buf, size_t len, uint64_t ms = 0)
    {
        return SSLAsyncIo<SSLIo::READ, true>{ssl, buf, len, ms};
    }

    inline auto SWriteT(SSL *ssl, const void *buf, size_t len, uint64_t ms = 0)
    {
        return SSLAsyncIo<SSLIo::WRITE, true>{ssl, const_cast<void *>(buf), len, ms};
    }

    inline auto SConnect(SSL *ssl)
    {
        return SSLAsyncIo<SSLIo::CONNECT, false>{ssl};
    }

    inline auto SAccept(SSL *ssl)
    {
        return SSLAsyncIo<SSLIo::ACCEPT, false>{ssl};
    }

    inline auto SConnectT(SSL *ssl, uint64_t ms = 0)
    {
        return SSLAsyncIo<SSLIo::CONNECT, true>{ssl, ms};
    }

    inline auto SAcceptT(SSL *ssl, uint64_t ms = 0)
    {
        return SSLAsyncIo<SSLIo::ACCEPT, true>{ssl, ms};
    }

}