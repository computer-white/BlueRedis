#include <gtest/gtest.h>
#include <memory>
#include <atomic>
#include <chrono>
#include <thread>
#include <string>
#include <vector>
#include <filesystem>
#include <fstream>
#include <unistd.h>
#include <sys/stat.h>

#include "src/core/io_manager.h"
#include "src/core/writefile_awaiter.h"
#include "src/core/readfile_awaiter.h"
#include "src/core/task.h"

namespace
{
    class TempDir
    {
    public:
        TempDir()
        {
            auto base = std::filesystem::temp_directory_path();
            auto name = "blue_writefile_test_" +
                        std::to_string(::getpid()) +
                        "_" +
                        std::to_string(reinterpret_cast<uintptr_t>(this));
            m_dir = base / name;
            std::filesystem::create_directories(m_dir);
        }

        ~TempDir()
        {
            std::error_code ec;
            std::filesystem::remove_all(m_dir, ec);
        }

        std::string Path(const std::string &name) const
        {
            return (m_dir / name).string();
        }

        std::string Dir() const
        {
            return m_dir.string();
        }

        static std::string ReadBack(const std::string &path)
        {
            std::ifstream in(path, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(in),
                               std::istreambuf_iterator<char>());
        }

    private:
        std::filesystem::path m_dir;
    };

    blue::Task<void> write_task(std::string path, std::string content,
                                blue::WriteFileOptions opt,
                                std::shared_ptr<std::atomic<bool>> result,
                                std::shared_ptr<std::atomic<bool>> done)
    {
        bool ok = co_await blue::WriteFileAwaiter(
            std::move(path), std::move(content), opt);
        result->store(ok);
        done->store(true);
        co_return;
    }
}

class WriteFileAwaiter : public ::testing::Test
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

// 基本写文件，内容正确
TEST_F(WriteFileAwaiter, WritesRegularFile)
{
    TempDir dir;
    auto path = dir.Path("a.txt");

    auto result = std::make_shared<std::atomic<bool>>(false);
    auto done = std::make_shared<std::atomic<bool>>(false);

    iom->schedule(write_task(path, "hello world", {}, result, done));
    iom->wait_all();

    EXPECT_TRUE(done->load());
    EXPECT_TRUE(result->load());
    EXPECT_EQ(TempDir::ReadBack(path), "hello world");
}

// 空内容
TEST_F(WriteFileAwaiter, WritesEmptyContent)
{
    TempDir dir;
    auto path = dir.Path("empty.txt");

    auto result = std::make_shared<std::atomic<bool>>(false);
    auto done = std::make_shared<std::atomic<bool>>(false);

    iom->schedule(write_task(path, "", {}, result, done));
    iom->wait_all();

    EXPECT_TRUE(result->load());
    EXPECT_EQ(TempDir::ReadBack(path), "");
}

// 覆盖已有文件（默认 truncate=true）
TEST_F(WriteFileAwaiter, TruncatesExistingFile)
{
    TempDir dir;
    auto path = dir.Path("overwrite.txt");
    {
        std::ofstream out(path);
        out << "old content that is longer";
    }

    auto result = std::make_shared<std::atomic<bool>>(false);
    auto done = std::make_shared<std::atomic<bool>>(false);

    iom->schedule(write_task(path, "new", {}, result, done));
    iom->wait_all();

    EXPECT_TRUE(result->load());
    EXPECT_EQ(TempDir::ReadBack(path), "new");
}

// truncate=false 时不清空
TEST_F(WriteFileAwaiter, NoTruncate)
{
    TempDir dir;
    auto path = dir.Path("notrunc.txt");
    {
        std::ofstream out(path);
        out << "0123456789";
    }

    blue::WriteFileOptions opt;
    opt.truncate = false;

    auto result = std::make_shared<std::atomic<bool>>(false);
    auto done = std::make_shared<std::atomic<bool>>(false);

    iom->schedule(write_task(path, "abc", opt, result, done));
    iom->wait_all();

    EXPECT_TRUE(result->load());
    std::string got = TempDir::ReadBack(path);
    EXPECT_GE(got.size(), 10u);
    EXPECT_EQ(got.substr(0, 3), "abc");
}

// 大文件（1MB）写成功
TEST_F(WriteFileAwaiter, WritesLargeFile)
{
    TempDir dir;
    auto path = dir.Path("big.bin");
    std::string content(1 << 20, 'x');

    auto result = std::make_shared<std::atomic<bool>>(false);
    auto done = std::make_shared<std::atomic<bool>>(false);

    iom->schedule(write_task(path, content, {}, result, done));
    iom->wait_all();

    EXPECT_TRUE(result->load());
    EXPECT_EQ(TempDir::ReadBack(path), content);
}

// 目录不存在 -> open 失败，返回 false
TEST_F(WriteFileAwaiter, DirectoryNotFound)
{
    TempDir dir;
    auto path = dir.Path("no_such_dir/file.txt");

    auto result = std::make_shared<std::atomic<bool>>(false);
    auto done = std::make_shared<std::atomic<bool>>(false);

    iom->schedule(write_task(path, "data", {}, result, done));
    iom->wait_all();

    EXPECT_TRUE(done->load());
    EXPECT_FALSE(result->load());
}

// 目标是目录 -> open(O_WRONLY) 失败，返回 false
TEST_F(WriteFileAwaiter, TargetIsDirectory)
{
    TempDir dir;
    auto path = dir.Dir();

    auto result = std::make_shared<std::atomic<bool>>(false);
    auto done = std::make_shared<std::atomic<bool>>(false);

    iom->schedule(write_task(path, "data", {}, result, done));
    iom->wait_all();

    EXPECT_FALSE(result->load());
}

// 权限不足 -> EACCES，返回 false（root 下跳过）
TEST_F(WriteFileAwaiter, PermissionDenied)
{
    if (::geteuid() == 0)
    {
        GTEST_SKIP() << "root 用户绕过文件权限检查";
    }

    TempDir dir;
    auto sub = dir.Path("ro_dir");
    ASSERT_EQ(::mkdir(sub.c_str(), 0555), 0);
    auto path = sub + "/file.txt";

    auto result = std::make_shared<std::atomic<bool>>(false);
    auto done = std::make_shared<std::atomic<bool>>(false);

    iom->schedule(write_task(path, "data", {}, result, done));
    iom->wait_all();

    ::chmod(sub.c_str(), 0755); // 恢复，确保清理

    EXPECT_FALSE(result->load());
}

// 挂起确认 + 最终完成
TEST_F(WriteFileAwaiter, SuspendsThenResumes)
{
    TempDir dir;
    auto path = dir.Path("a.txt");

    auto result = std::make_shared<std::atomic<bool>>(false);
    auto done = std::make_shared<std::atomic<bool>>(false);

    iom->schedule(write_task(path, "abc", {}, result, done));

    iom->wait_all();
    EXPECT_TRUE(done->load());

    EXPECT_TRUE(result->load());
    EXPECT_EQ(TempDir::ReadBack(path), "abc");
}

// 嵌套协程里 co_await WriteFileAwaiter
namespace
{
    blue::Task<bool> write_helper(std::string path, std::string content)
    {
        bool ok = co_await blue::WriteFileAwaiter(std::move(path), std::move(content));
        co_return ok;
    }

    blue::Task<void> outer_write(std::string path, std::string content,
                                 std::shared_ptr<std::atomic<bool>> result,
                                 std::shared_ptr<std::atomic<bool>> done)
    {
        result->store(co_await write_helper(std::move(path), std::move(content)));
        done->store(true);
        co_return;
    }
}

TEST_F(WriteFileAwaiter, NestedCoroutineWrite)
{
    TempDir dir;
    auto path = dir.Path("nest.txt");

    auto result = std::make_shared<std::atomic<bool>>(false);
    auto done = std::make_shared<std::atomic<bool>>(false);

    iom->schedule(outer_write(path, "nest!", result, done));
    iom->wait_all();

    EXPECT_TRUE(done->load());
    EXPECT_TRUE(result->load());
    EXPECT_EQ(TempDir::ReadBack(path), "nest!");
}

// 并发写不同文件
TEST_F(WriteFileAwaiter, ManyConcurrentWrites)
{
    constexpr int N = 50;

    TempDir dir;
    std::vector<std::string> paths;
    paths.reserve(N);
    for (int i = 0; i < N; ++i)
    {
        paths.push_back(dir.Path("f" + std::to_string(i) + ".txt"));
    }

    auto counter = std::make_shared<std::atomic<int>>(0);

    auto task = [](std::string path, std::string content,
                   std::shared_ptr<std::atomic<int>> counter) -> blue::Task<void>
    {
        bool ok = co_await blue::WriteFileAwaiter(std::move(path), std::move(content));
        if (ok)
            counter->fetch_add(1);
        co_return;
    };

    for (int i = 0; i < N; ++i)
    {
        iom->schedule(task(paths[i], "content-" + std::to_string(i), counter));
    }

    iom->wait_all();
    EXPECT_EQ(counter->load(), N);

    for (int i = 0; i < N; ++i)
    {
        EXPECT_EQ(TempDir::ReadBack(paths[i]), "content-" + std::to_string(i));
    }
}

// 写后读回（WriteFileAwaiter + ReadFileAwaiter 串联）
TEST_F(WriteFileAwaiter, WriteThenReadBack)
{
    TempDir dir;
    auto path = dir.Path("roundtrip.txt");
    const std::string payload = "roundtrip payload 123";

    auto done = std::make_shared<std::atomic<bool>>(false);
    auto ok = std::make_shared<std::atomic<bool>>(false);
    auto got = std::make_shared<std::string>();

    auto task = [](std::string path, std::string payload,
                   std::shared_ptr<std::atomic<bool>> ok,
                   std::shared_ptr<std::atomic<bool>> done,
                   std::shared_ptr<std::string> got) -> blue::Task<void>
    {
        bool w = co_await blue::WriteFileAwaiter(path, payload);
        if (w)
        {
            auto r = co_await blue::ReadFileAwaiter(path);
            if (r.ok)
            {
                *got = std::move(r.content);
                ok->store(true);
            }
        }
        done->store(true);
        co_return;
    };

    iom->schedule(task(path, payload, ok, done, got));
    iom->wait_all();

    EXPECT_TRUE(done->load());
    EXPECT_TRUE(ok->load());
    EXPECT_EQ(*got, payload);
}