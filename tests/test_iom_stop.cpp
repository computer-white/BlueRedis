#include <gtest/gtest.h>
#include <chrono>
#include <csignal>
#include <thread>
#include "src/core/io_manager.h"
#include "src/core/await.h"

using namespace blue;

// 1) stop() 不卡死：有一个 100ms 睡眠任务，跑完后 stop 应很快返回
TEST(IOManagerStop, NoHangWithShortTask)
{
    IOManager iom(2);
    iom.schedule([]() -> Task<void> {
        co_await sleepForMs(100); // 100ms
    }());
    iom.wait_all();

    auto t0 = std::chrono::steady_clock::now();
    iom.stop();
    auto dt = std::chrono::steady_clock::now() - t0;

    EXPECT_LT(dt, std::chrono::seconds(2)) << "stop() 阻塞过久";
}

// 2) 有残留定时器时 stop() 仍能退出（不能等定时器到点）
TEST(IOManagerStop, NoHangWithPendingTimer)
{
    IOManager iom(2);
    iom.schedule([]() -> Task<void> {
        co_await sleepFor(60); // 60s，远超测试时间
    }());
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    auto t0 = std::chrono::steady_clock::now();
    iom.stop();
    auto dt = std::chrono::steady_clock::now() - t0;

    EXPECT_LT(dt, std::chrono::seconds(2)) << "残留定时器导致 stop() 卡住";
}

// 3) 空调度器 stop 立即返回
TEST(IOManagerStop, IdleStopIsFast)
{
    IOManager iom(2);
    auto t0 = std::chrono::steady_clock::now();
    iom.stop();
    auto dt = std::chrono::steady_clock::now() - t0;

    EXPECT_LT(dt, std::chrono::seconds(1));
}

// 4) 重复 stop 幂等
TEST(IOManagerStop, DoubleStopIsIdempotent)
{
    IOManager iom(2);
    iom.stop();
    iom.stop();
    iom.stop();
    // 能走到这里即通过；再确认析构不卡
    SUCCEED();
}

// 5) wait_all 在 stop 后立即返回（另一个线程触发 stop）
TEST(IOManagerStop, WaitAllReturnsAfterStop)
{
    IOManager iom(2);
    iom.schedule([]() -> Task<void> {
        co_await sleepFor(100); // 100s
    }());
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    std::thread stopper([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        iom.stop();
    });

    auto t0 = std::chrono::steady_clock::now();
    iom.wait_all();
    auto dt = std::chrono::steady_clock::now() - t0;
    stopper.join();

    EXPECT_LT(dt, std::chrono::seconds(3)) << "wait_all() 未在 stop 后返回";
}