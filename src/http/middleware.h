#pragma once
#include <vector>
#include <functional>
#include "src/core/task.h"
#include "src/http/httpcontext.h"

namespace blue
{
    namespace http
    {
        using AsyncFunc = std::function<Task<void>(HttpContext &)>;

        template <typename F>
        AsyncFunc ToAsync(F &&f)
        {
            // f(ctx) 的返回值
            using Ret = std::invoke_result_t<F &, HttpContext &>;
            if constexpr (std::is_void_v<Ret>)
            {
                // 同步 void
                return [f = std::forward<F>(f)](HttpContext &c) -> Task<void>
                {
                    f(c);
                    co_return;
                };
            }
            else if constexpr (std::is_same_v<Ret, Task<void>>)
            {
                // 异步 Task<void>
                return AsyncFunc(std::forward<F>(f));
            }
            else if constexpr (blue::is_task_v<Ret>) // Ret 是 Task<U>，U 非 void
            {
                // 异步 Task<U>
                return [f = std::forward<F>(f)](HttpContext &c) -> Task<void>
                {
                    co_await f(c);
                    co_return;
                };
            }
            else
            {
                // 同步返回非 void（int/string/...），丢弃返回值
                return [f = std::forward<F>(f)](HttpContext &c) -> Task<void>
                {
                    (void)f(c);
                    co_return;
                };
            }
        }

        class MiddlewareChain
        {
        public:
            void Use(AsyncFunc &af)
            {
                m_middlewares.push_back(af);
            }

            template <typename F>
            void Use(F &&mw)
            {
                m_middlewares.push_back(ToAsync(std::forward<F>(mw)));
            }

            template <typename... Args>
            void UseMul(Args &&...args)
            {
                (this->Use(std::forward<Args>(args)), ...);
            }

            template <typename F>
            void SetFinal(F &&h) { m_final = ToAsync(std::forward<F>(h)); }

            Task<void> Run(HttpContext &ctx)
            {
                m_ctx = &ctx;
                ctx.SetChain(this);
                m_index = 0;
                co_await Next();
            }

            // Next 洋葱模型：中间件自己调 ctx.Next() 推进，Next 不自动推进
            Task<void> Next()
            {
                if (!m_ctx)
                {
                    co_return;
                }

                // 1. abort
                if (m_ctx->Aborted())
                {
                    if (!m_ctx->HasResponse())
                    {
                        co_await execFinal();
                    }
                    co_return;
                }

                // 2. exec middleWare
                if (m_index < m_middlewares.size())
                {
                    auto mw = m_middlewares[m_index++];
                    co_await mw(*m_ctx);
                    co_return; // 中间件自决：调 Next 继续，不调用 Next 就是短路
                }

                // 3. exec handle
                co_await execFinal();
                co_return;
            }

        private:
            Task<void> execFinal()
            {
                if (!m_final)
                {
                    co_return;
                }
                auto f = std::move(m_final);
                m_final = nullptr;
                co_await f(*m_ctx);
                co_return;
            }

        private:
            std::vector<AsyncFunc> m_middlewares;
            AsyncFunc m_final = nullptr;
            HttpContext *m_ctx = nullptr;
            size_t m_index = 0;
        };

        // 将 Context 的 Next 函数定义放到这里，防止循环引用
        inline Task<void> HttpContext::Next()
        {
            co_await m_chain->Next();
        }
    }
}