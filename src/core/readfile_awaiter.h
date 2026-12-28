#pragma once
#include <string>
#include <memory>
#include <coroutine>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <cerrno>
#include "src/core/io_manager.h"
#include "src/core/resume_ticket.h"

namespace blue
{
    enum class FileIoError
    {
        Ok = 0,
        NotFound,         // ENOENT
        PermissionDenied, // EACCES
        NotRegular,       // 不是普通文件
        TooLarge,         // 超过 max_size
        IoError,          // 其他 open/fstat/read 错误
    };

    struct ReadFileResult
    {
        bool ok{false};
        FileIoError err{FileIoError::Ok};
        int sys_error{};
        std::string content{};
    };

    struct ReadFileOptions
    {
        size_t max_size = 32 * 1024 * 1024; // 32MB
    };

    /**
     * @brief 同步读文件的完整流程：open -> fstat -> S_ISREG -> 大小检查 -> read 循环 -> close
     * @note 在线程池工作线程里执行，不阻塞事件循环
     */
    inline ReadFileResult ReadFileSync(const std::string &path, const ReadFileOptions &opt)
    {
        ReadFileResult r;

        int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0)
        {
            r.sys_error = errno;
            r.err = (errno == ENOENT)   ? FileIoError::NotFound
                    : (errno == EACCES) ? FileIoError::PermissionDenied
                                        : FileIoError::IoError;
            return r;
        }

        struct stat st{};
        if (::fstat(fd, &st) != 0)
        {
            r.sys_error = errno;
            r.err = FileIoError::IoError;
            ::close(fd);
            return r;
        }

        if (!S_ISREG(st.st_mode))
        {
            r.err = FileIoError::NotRegular;
            ::close(fd);
            return r;
        }

        if (st.st_size < 0 || static_cast<size_t>(st.st_size) > opt.max_size)
        {
            r.err = FileIoError::TooLarge;
            ::close(fd);
            return r;
        }

        size_t size = static_cast<size_t>(st.st_size);
        std::string content;
        content.resize(size);
        size_t offset{0};

        while (offset < size)
        {
            ssize_t n = ::read(fd, content.data() + offset, size - offset);
            if (n > 0)
            {
                offset += n;
                continue;
            }
            if (n == 0)
            {
                break;
            }
            if (errno == EINTR)
            {
                continue;
            }
            r.sys_error = errno;
            r.err = FileIoError::IoError;
            ::close(fd);
            return r;
        }

        ::close(fd);
        content.resize(offset);
        r.ok = true;
        r.err = FileIoError::Ok;
        r.content = std::move(content);
        return r;
    }

    class ReadFileAwaiter
    {
    public:
        explicit ReadFileAwaiter(std::string path, ReadFileOptions opt = {})
        : m_path(std::move(path)), m_opt(opt) {}

        bool await_ready() const noexcept
        {
            return false;
        }

        template <typename Promise>
        void await_suspend(std::coroutine_handle<Promise> h)
        {
            int thr = h.promise().thr;
            auto ticket = std::make_shared<ResumeTicket>();
            ticket->tb = h.promise().tb;
            ticket->m_handle = h;
            ticket->m_armed.store(true, std::memory_order_release);

            auto result = m_result;
            auto path = m_path;
            auto opt = m_opt;

            auto *iom = IOManager::GetThis();
            // 默认捕获后，path 等变为 const，需要加 mutable
            iom->scheduleCallBack([result, path = std::move(path), opt, ticket]() mutable {
                *result = ReadFileSync(path, opt);
                try_resume(ticket);
            }, thr);
        }

        ReadFileResult await_resume()
        {
            ReadFileResult r = *m_result;
            return r;
        }
    private:
        std::string m_path{};
        ReadFileOptions m_opt{};
        std::shared_ptr<ReadFileResult> m_result{std::make_shared<ReadFileResult>()};
    };
}
