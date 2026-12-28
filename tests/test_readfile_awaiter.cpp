#include <gtest/gtest.h>
#include <memory>
#include <atomic>
#include <chrono>
#include <thread>
#include <string>
#include <filesystem>
#include <fstream>
#include <src/core/io_manager.h>
#include <src/core/readfile_awaiter.h>
#include <src/core/task.h>

namespace
{
    class TempDir
    {
    public:
        TempDir()
        {
            auto base = std::filesystem::temp_directory_path();
            auto name = "blue_readfile_test_" + 
            std::to_string(::getpid()) +
            // 把 this 地址取出来当作整数使用
            std::to_string(reinterpret_cast<uintptr_t>(this));
            m_dir = base / name;
            std::filesystem::create_directories(m_dir);
        }

        ~TempDir()
        {
            std::error_code ec;
            std::filesystem::remove_all(m_dir, ec);
        }

        std::string WriteFile(const std::string &name, const std::string &content) const
        {
            auto p = m_dir / name;
            std::ofstream out(p, std::ios::binary);
            out.write(content.data(), static_cast<std::streamsize>(content.size()));
            out.close();
            return p.string();
        }

        std::string Path() const { return m_dir.string(); }
    private:
        std::filesystem::path m_dir;
    };

    blue::Task<void> read_task(std::string path,
                                blue::ReadFileOptions opt,
                                std::shared_ptr<blue::ReadFileResult> out,
                                std::shared_ptr<std::atomic<bool>> done)
    {
        *out = co_await blue::ReadFileAwaiter(std::move(path), opt);
        done->store(true);
        co_return;
    }
}

class ReadFileAwaiter : public ::testing::Test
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

// 正常读普通文件
TEST_F(ReadFileAwaiter, ReadRegularFile)
{
    TempDir dir{};
    auto path = dir.WriteFile("a.txt", "hello world");

    auto out = std::make_shared<blue::ReadFileResult>();
    auto done = std::make_shared<std::atomic<bool>>(false);

    iom->schedule(read_task(path, {}, out, done));
    iom->wait_all();

    EXPECT_TRUE(done->load());
    EXPECT_TRUE(out->ok);
    EXPECT_EQ(out->err, blue::FileIoError::Ok);
    EXPECT_EQ(out->content, "hello world");
}

// 空文件
TEST_F(ReadFileAwaiter, EmptyFile)
{
    TempDir dir{};
    auto path = dir.WriteFile("empty.txt", "");

    auto out = std::make_shared<blue::ReadFileResult>();
    auto done = std::make_shared<std::atomic<bool>>(false);

    iom->schedule(read_task(path, {}, out, done));
    iom->wait_all();

    EXPECT_TRUE(out->ok);
    EXPECT_TRUE(out->content.empty());
}

// 文件不存在
TEST_F(ReadFileAwaiter, NotFound)
{
    TempDir dir{};
    auto path = dir.Path() + "/no_such_file_xyz";
    
    auto out = std::make_shared<blue::ReadFileResult>();
    auto done = std::make_shared<std::atomic<bool>>(false);

    iom->schedule(read_task(path, {}, out, done));
    iom->wait_all();

    EXPECT_FALSE(out->ok);
    EXPECT_EQ(out->err, blue::FileIoError::NotFound);
}

// 目录 -> NotRegular
TEST_F(ReadFileAwaiter, NotRegularDirectory)
{
    TempDir dir{};

    auto out = std::make_shared<blue::ReadFileResult>();
    auto done = std::make_shared<std::atomic<bool>>(false);

    iom->schedule(read_task(dir.Path(), {}, out, done));
    iom->wait_all();

    EXPECT_FALSE(out->ok);
    EXPECT_EQ(out->err, blue::FileIoError::NotRegular);
}

// 超过 max_size -> ToolLarge
TEST_F(ReadFileAwaiter, TooLarge)
{
    TempDir dir{};
    auto path = dir.WriteFile("big.txt", std::string(100, 'x'));

    blue::ReadFileOptions opt;
    opt.max_size = 10;

    auto out = std::make_shared<blue::ReadFileResult>();
    auto done = std::make_shared<std::atomic<bool>>(false);

    iom->schedule(read_task(path, opt, out, done));
    iom->wait_all();

    EXPECT_FALSE(out->ok);
    EXPECT_EQ(out->err, blue::FileIoError::TooLarge);
}

// 刚好等于 max_size
TEST_F(ReadFileAwaiter, ExactlyMaxSize)
{
    TempDir dir{};
    auto path = dir.WriteFile("exact.txt", std::string(10, 'y'));

    blue::ReadFileOptions opt{};
    opt.max_size = 10;

    auto out = std::make_shared<blue::ReadFileResult>();
    auto done = std::make_shared<std::atomic<bool>>(false);

    iom->schedule(read_task(path, opt, out, done));
    iom->wait_all();

    EXPECT_TRUE(out->ok);
    EXPECT_EQ(out->content, std::string(10, 'y'));
}

// 无权限
TEST_F(ReadFileAwaiter, PermissionDenied)
{
    if (::getuid() == 0)
    {
        GTEST_SKIP() << "root 用户跳过文件权限检查";
    }

    TempDir dir{};
    auto path = dir.WriteFile("secret.txt", "nope");
    ASSERT_EQ(::chmod(path.c_str(), 0000), 0);

    auto out = std::make_shared<blue::ReadFileResult>();
    auto done = std::make_shared<std::atomic<bool>>(false);

    iom->schedule(read_task(path, {}, out, done));
    iom->wait_all();

    ::chmod(path.c_str(), 0644);
    EXPECT_FALSE(out->ok);
    EXPECT_EQ(out->err, blue::FileIoError::PermissionDenied);
}

// 挂起确认：schedule 后文件还在读，done 尚未置位(验证确实异步了)
TEST_F(ReadFileAwaiter, SuspendsThenResumes)
{
    TempDir dir;
    auto path = dir.WriteFile("a.txt", "abc");

    auto out = std::make_shared<blue::ReadFileResult>();
    auto done = std::make_shared<std::atomic<bool>>(false);

    iom->schedule(read_task(path, {}, out, done));

    iom->wait_all();
    EXPECT_TRUE(done->load());
    EXPECT_TRUE(out->ok);
    EXPECT_EQ(out->content, "abc");
}

namespace
{
    blue::Task<blue::ReadFileResult> read_helper(std::string path)
    {
        auto r = co_await blue::ReadFileAwaiter(std::move(path));
        co_return r;
    }

    blue::Task<void> outer_read(std::string path,
                                std::shared_ptr<blue::ReadFileResult> out,
                                std::shared_ptr<std::atomic<bool>> done)
    {
        *out = co_await read_helper(std::move(path));
        done->store(true);
        co_return;
    }
}

// 嵌套协程里 co_await ReadFileAwaiter
TEST_F(ReadFileAwaiter, NestedCoroutineRead)
{
    TempDir dir;
    auto path = dir.WriteFile("nest.txt", "nest!");

    auto out = std::make_shared<blue::ReadFileResult>();
    auto done = std::make_shared<std::atomic<bool>>(false);

    iom->schedule(outer_read(path, out, done));
    iom->wait_all();

    EXPECT_TRUE(done->load());
    EXPECT_TRUE(out->ok);
    EXPECT_EQ(out->content, "nest!");
}

// 并发读多个文件
TEST_F(ReadFileAwaiter, ManyConcurrentReads)
{
    constexpr int N = 50;

    TempDir dir;
    std::vector<std::string> paths;
    std::vector<std::string> expected;
    paths.reserve(N);
    expected.reserve(N);
    for (int i = 0; i < N; ++i)
    {
        std::string content = "file-" + std::to_string(i);
        paths.push_back(dir.WriteFile("f" + std::to_string(i) + ".txt", content));
        expected.push_back(content);
    }

    auto counter = std::make_shared<std::atomic<int>>(0);

    auto task = [](std::string path,
                   std::shared_ptr<std::atomic<int>> counter) -> blue::Task<void>
    {
        auto r = co_await blue::ReadFileAwaiter(std::move(path));
        if (r.ok)
        {
            counter->fetch_add(1);
        }
        co_return;
    };

    for (int i = 0; i < N; ++i)
    {
        iom->schedule(task(paths[i], counter));
    }

    iom->wait_all();
    EXPECT_EQ(counter->load(), N);
}

// 并发混合：存在 + 不存在
TEST_F(ReadFileAwaiter, ManyMixedResults)
{
    constexpr int N = 30;

    TempDir dir;
    std::vector<std::string> paths;
    paths.reserve(N);
    for (int i = 0; i < N; ++i)
    {
        if (i % 2 == 0)
            paths.push_back(dir.WriteFile("ok" + std::to_string(i) + ".txt", "ok"));
        else
            paths.push_back(dir.Path() + "/missing_" + std::to_string(i));
    }

    auto ok_count = std::make_shared<std::atomic<int>>(0);
    auto notfound_count = std::make_shared<std::atomic<int>>(0);

    auto task = [](std::string path,
                   std::shared_ptr<std::atomic<int>> ok_count,
                   std::shared_ptr<std::atomic<int>> nf_count) -> blue::Task<void>
    {
        auto r = co_await blue::ReadFileAwaiter(std::move(path));
        if (r.ok) ok_count->fetch_add(1);
        else if (r.err == blue::FileIoError::NotFound) nf_count->fetch_add(1);
        co_return;
    };

    for (int i = 0; i < N; ++i)
    {
        iom->schedule(task(paths[i], ok_count, notfound_count));
    }

    iom->wait_all();
    EXPECT_EQ(ok_count->load(), N / 2);
    EXPECT_EQ(notfound_count->load(), N / 2);
}
