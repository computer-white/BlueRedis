#pragma once
#include <future>
#include <memory>
#include "src/core/io_manager.h"
#include "src/core/resume_ticket.h"

namespace blue
{
    template <typename T>
    class FutureAwaiter
    {
    public:
        explicit FutureAwaiter(std::future<T> fut)
            : m_fut(std::make_shared<std::future<T>>(std::move(fut))) {}

        bool await_ready() const noexcept
        {
            return m_fut->wait_for(std::chrono::seconds(0)) == std::future_status::ready;
        }

        template <typename Promise>
        void await_suspend(std::coroutine_handle<Promise> h)
        {
            int thr = h.promise().thr;
            auto ticket = std::make_shared<ResumeTicket>();
            ticket->tb = h.promise().tb;
            ticket->m_handle = h;
            ticket->m_armed.store(true, std::memory_order_release);

            auto *iom = blue::IOManager::GetThis();
            auto fut = m_fut;

            auto cb = std::make_shared<std::function<void()>>(
                [ticket, fut]()
                {
                    fut->wait();
                    try_resume(ticket);
                });
            iom->scheduleCallBack([cb]()
                                  { (*cb)(); }, thr);
        }

        T await_resume()
        {
            return m_fut->get();
        }

    private:
        std::shared_ptr<std::future<T>> m_fut;
    };

    template <typename T>
    FutureAwaiter<T> AwaitFuture(std::future<T> &&f)
    {
        return FutureAwaiter<T>(std::move(f));
    }
}