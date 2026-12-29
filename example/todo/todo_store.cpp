#include "example/todo/todo_store.hpp"
#include "src/util/log.h"
#include "src/core/writefile_awaiter.h"

namespace blue
{
    namespace todo
    {
        static blue::Logger::LoggerPtr g_logger = BLUE_LOG_NAME("system");

        Task<void> TodoStore::PersistAsync()
        {
            std::string content;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                json arr = json::array();
                for (auto &[id, item] : m_items)
                {
                    arr.push_back({
                        {
                            "id",
                            item.id,
                        },
                        {
                            "title",
                            item.title,
                        },
                        {
                            "done",
                            item.done,
                        },
                        {"created_ms", item.created_ms},
                    });
                }
                content = arr.dump();
            }

            bool ok = co_await blue::WriteFileAwaiter(m_path, std::move(content));
            if (!ok)
            {
                BLUE_LOG_ERROR(g_logger) << "persist failed: " << m_path;
            }
            co_return;
        }

        void TodoStore::LoadSync()
        {
            std::ifstream in(m_path);
            if (!in.is_open())
            {
                return;
            }

            try
            {
                json arr{};
                in >> arr;
                if (!arr.is_array())
                {
                    return;
                }
                std::lock_guard<std::mutex> lock(m_mutex);
                for (auto &j : arr)
                {
                    TodoItem item;
                    item.id = j.value("id", 0);
                    item.title = j.value("title", "");
                    item.done = j.value("done", false);
                    item.created_ms = j.value("created_ms", 0);
                    if (item.id > 0)
                    {
                        m_items[item.id] = item;
                        if (item.id >= m_nextId.load(std::memory_order_acquire))
                        {
                            m_nextId.store(item.id + 1, std::memory_order_release);
                        }
                    }
                }
            }
            catch (const std::exception &e)
            {
                BLUE_LOG_ERROR(g_logger) << "error: " << e.what();
            }
        }
    }
}