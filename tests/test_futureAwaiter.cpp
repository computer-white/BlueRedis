/*
 * BlueRedis - Test file
 * Copyright (C) 2026 blue
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <gtest/gtest.h>
#include <memory>
#include <atomic>
#include <chrono>
#include <thread>
#include <future>
#include <stdexcept>

#include "src/core/io_manager.h"
#include "src/core/future_awaiter.h"
#include "src/core/task.h"

class AwaiterFuture : public ::testing::Test
{
protected:
    void SetUp() override
    {
        iom = std::make_unique<blue::IOManager>(2);
    }

    void TearDown() override
    {
        iom.reset();
    }
    std::unique_ptr<blue::IOManager> iom;
};

// 立即就绪的 future
TEST_F(AwaiterFuture, ReadyImmediate)
{
    std::promise<int> p;
    p.set_value(42);
    std::future<int> f = p.get_future();

    auto done = std::make_shared<std::atomic<bool>>(false);
    auto got = std::make_shared<std::atomic<int>>(0);

    auto task = [fut = std::move(f)](std::shared_ptr<std::atomic<bool>> done,
                                     std::shared_ptr<std::atomic<int>> got) mutable -> blue::Task<void>
    {
        // lambda 默认 operator() 是 const 的，所以fut 捕获后变为 const std::future<int> 需要加入
        // mutable
        int v = co_await blue::AwaitFuture(std::move(fut));
        got->store(v);
        done->store(true);
        co_return;
    };

    iom->schedule(task(done, got));
    iom->wait_all();

    EXPECT_TRUE(done->load());
    EXPECT_EQ(got->load(), 42);
}

// 挂起后由外部线程 set_value 恢复
TEST_F(AwaiterFuture, SuspendThenResume)
{
    std::promise<int> p;
    std::future<int> f = p.get_future();

    auto done = std::make_shared<std::atomic<bool>>(false);
    auto got = std::make_shared<std::atomic<int>>(0);

    auto task = [fut = std::move(f)](std::shared_ptr<std::atomic<bool>> done,
                                     std::shared_ptr<std::atomic<int>> got) mutable -> blue::Task<void>
    {
        int v = co_await blue::AwaitFuture(std::move(fut));
        got->store(v);
        done->store(true);
        co_return;
    };

    iom->schedule(task(done, got));
    
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_FALSE(done->load());
    EXPECT_EQ(got->load(), 0);

    p.set_value(7);

    iom->wait_all();

    EXPECT_TRUE(done->load());
    EXPECT_EQ(got->load(), 7);
}

// future 里存异常，await_resume 时重抛，协程内部 catch
TEST_F(AwaiterFuture, PropagatesException)
{
    std::promise<int> p;
    std::future<int> f = p.get_future();

    p.set_exception(std::make_exception_ptr(std::runtime_error("boom")));

    auto done = std::make_shared<std::atomic<bool>>(false);
    auto caught = std::make_shared<std::atomic<bool>>(false);

    auto task = [fut = std::move(f)](std::shared_ptr<std::atomic<bool>> done,
                                     std::shared_ptr<std::atomic<bool>> caught) mutable -> blue::Task<void>
    {
        try
        {
            (void)(co_await blue::AwaitFuture(std::move(fut)));
        }
        catch(const std::exception& e)
        {
            caught->store(true);
        }
        done->store(true);
        co_return;
    };

    iom->schedule(task(done, caught));
    iom->wait_all();
    EXPECT_TRUE(done->load());
    EXPECT_TRUE(caught->load());
}

// 在另一个线程里面异步 set_value
TEST_F(AwaiterFuture, ResumeFromOtherThread)
{
    std::promise<int> p;
    std::future<int> f = p.get_future();

    auto done = std::make_shared<std::atomic<bool>>(false);
    auto got = std::make_shared<std::atomic<int>>(0);

    auto task = [fut = std::move(f)](std::shared_ptr<std::atomic<bool>> done,
                                     std::shared_ptr<std::atomic<int>> got) mutable -> blue::Task<void>
    {
        int v = co_await blue::AwaitFuture(std::move(fut));
        got->store(v);
        done->store(true);
        co_return;
    };

    iom->schedule(task(done, got));

    std::thread productor([p = std::move(p)]() mutable {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        p.set_value(99);
    });

    iom->wait_all();
    productor.join();
    EXPECT_TRUE(done->load());
    EXPECT_EQ(got->load(), 99);
}

namespace
{
    blue::Task<int> future_helper(std::future<int> fut)
    {
        int v = co_await blue::AwaitFuture(std::move(fut));
        co_return v;
    }

    blue::Task<void> outer_future(std::future<int> fut,
                                  std::shared_ptr<std::atomic<bool>> done,
                                  std::shared_ptr<std::atomic<int>> got)
    {
        int v = co_await future_helper(std::move(fut));
        got->store(v);
        done->store(true);
        co_return;
    }
}

// 嵌套协程里面 co_await future
TEST_F(AwaiterFuture, NestedCorotineFuture)
{
     std::promise<int> p;
    std::future<int> f = p.get_future();

    auto done = std::make_shared<std::atomic<bool>>(false);
    auto got = std::make_shared<std::atomic<int>>(0);

    iom->schedule(outer_future(std::move(f), done, got));

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_FALSE(done->load());

    p.set_value(123);

    iom->wait_all();
    EXPECT_TRUE(done->load());
    EXPECT_EQ(got->load(), 123);
}

// 多个 future 并发等待
TEST_F(AwaiterFuture, ManyConcurrentFutures)
{
    constexpr int N = 50;

    std::vector<std::promise<int>> promises(N);
    std::vector<std::future<int>> futures;
    futures.reserve(N);

    for (int i{}; i < N; i++)
    {
        futures.push_back(promises[i].get_future());
    }

    auto counter = std::make_shared<std::atomic<int>>(0);

    auto task = [](std::future<int> fut, std::shared_ptr<std::atomic<int>> counter) -> blue::Task<void>
    {
        int v = co_await blue::AwaitFuture(std::move(fut));
        if (v >= 0)
        {
            counter->fetch_add(1);
        }
        co_return;
    };

    for (int i{}; i < N; i++)
    {
        iom->schedule(task(std::move(futures[i]), counter));
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_EQ(counter->load(), 0);

    for (int i{}; i < N; i++) {
        promises[i].set_value(i);
    }
    iom->wait_all();
    EXPECT_EQ(counter->load(), N);
}

// 参数时 std::promise 已经 set 过的 future, 确认不挂起也能拿到
TEST_F(AwaiterFuture, AlreadyReadyMany)
{
    constexpr int N = 20;
    auto counter = std::make_shared<std::atomic<int>>(0);

    auto task = [](std::future<int> fut, std::shared_ptr<std::atomic<int>> counter) -> blue::Task<void>
    {
        int v = co_await blue::AwaitFuture(std::move(fut));
        if (v >= 0)
        {
            counter->fetch_add(1);
        }
        co_return;
    };

    for (int i{}; i < N; i++)
    {
        std::promise<int> p;
        p.set_value(1);
        iom->schedule(task(p.get_future(), counter));
    }

    iom->wait_all();
    EXPECT_EQ(counter->load(), N);
}