#pragma once
#include <string>
#include <memory>
#include <coroutine>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include "src/core/io_manager.h"
#include "src/core/resume_ticket.h"
#include "src/util/log.h"

namespace blue
{
    inline blue::Logger::LoggerPtr in_logger = BLUE_LOG_NAME("system");

    struct WriteFileOptions
    {
        mode_t mode{0644};
        bool truncate{true};
    };

    inline bool WriteFileSync(const std::string &path,
                              const std::string &content,
                              const WriteFileOptions &opt)
    {
        int flags = O_CREAT | O_WRONLY | O_CLOEXEC | (opt.truncate ? O_TRUNC : 0);
        int fd = ::open(path.c_str(), flags, opt.mode);
        if (fd < 0)
        {
            return false;
        }
        size_t offset = 0;
        BLUE_LOG_INFO(in_logger) << "content: " << content;
        while (offset < content.size())
        {
            ssize_t n = ::write(fd, content.data() + offset, content.size() - offset);
            if (n > 0)
            {
                offset += n;
                continue;
            }
            if (n < 0 && errno == EINTR)
            {
                continue;
            }
            BLUE_LOG_ERROR(in_logger) << "write " << path << " failed: " << strerror(errno);
            ::close(fd);
            return false;
        }
        ::close(fd);
        return true;
    }

    class WriteFileAwaiter
    {
    public:
        explicit WriteFileAwaiter(std::string path, std::string content, WriteFileOptions opt = {})
            : m_path(std::move(path)), m_content(std::move(content)), m_opt(opt) {
                BLUE_LOG_INFO(in_logger) << "m_content: " << m_content;
            }
        
        bool await_ready() const noexcept
        {
            return false;
        }

        template <typename Promise>
        void await_suspend(std::coroutine_handle<Promise> h)
        {
            auto ticket = std::make_shared<ResumeTicket>();
            ticket->tb = h.promise().tb;
            ticket->m_handle = h;
            ticket->m_armed.store(true, std::memory_order_release);

            auto ok = m_ok;
            auto path = m_path;
            auto content = std::move(m_content);
            auto opt = m_opt;

            BLUE_LOG_INFO(in_logger) << "schedule before content: " << content;

            auto *iom = IOManager::GetThis();
            iom->scheduleCallBack(
                [ok, path = std::move(path), content = std::move(content), opt, ticket]() mutable
                {
                    BLUE_LOG_INFO(in_logger) << "Schedule content: " << content;
                    *ok = WriteFileSync(path, content, opt);
                    try_resume(ticket);
                }, -1);
        }

        bool await_resume()
        {
            bool ok = *m_ok;
            return ok;
        }

    private:
        std::string m_path{};
        std::string m_content{};
        WriteFileOptions m_opt{};
        std::shared_ptr<bool> m_ok{std::make_shared<bool>(false)};
    };
}