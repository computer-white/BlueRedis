#pragma once
#include <mutex>
#include <string>
#include <vector>
#include <unordered_map>
#include <atomic>
#include <fstream>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <optional>
#include "src/core/task.h"
#include "nlohmann/json.hpp"
#include "src/util/singleton.h"
#include "src/util/util.h"

namespace blue
{
    namespace todo
    {
        using json = nlohmann::json;

        struct TodoItem
        {
            int id{};
            std::string title{};
            bool done{false};
            uint64_t created_ms{};
        };

        class TodoStore
        {
        public:
            TodoStore() = default;

        public:
            TodoItem Add(const std::string &title)
            {
                TodoItem item;
                item.id = m_nextId.fetch_add(1, std::memory_order_acq_rel);
                item.title = title;
                item.done = false;
                std::lock_guard<std::mutex> lock(m_mutex);
                item.created_ms = blue::GetCurrentMsbySysClock();
                m_items[item.id] = item;
                return item;
            }

            std::vector<TodoItem> List() const
            {
                std::vector<TodoItem> out;
                std::lock_guard<std::mutex> lock(m_mutex);
                out.reserve(m_items.size());
                for (auto &[id, item] : m_items)
                {
                    out.push_back(item);
                }
                return out;
            }

            std::optional<TodoItem> Get(int id) const
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                auto it = m_items.find(id);
                if (it == m_items.end())
                {
                    return std::nullopt;
                }
                return it->second;
            }

            bool Update(int id, const std::string &title, std::optional<bool> done)
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                auto it = m_items.find(id);
                if (it == m_items.end())
                {
                    return false;
                }
                if (!title.empty())
                {
                    it->second.title = title;
                }
                if (done.has_value())
                {
                    it->second.done = *done;
                }
                return true;
            }

            bool Remove(int id)
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                return m_items.erase(id) > 0;
            }

            Task<void> PersistAsync();

            void LoadSync();

            void SetPath(const std::string &path)
            {
                m_path = path;
            }

        private:
            mutable std::mutex m_mutex;
            std::unordered_map<int, TodoItem> m_items;
            std::atomic<int> m_nextId{1};
            std::string m_path{"/tmp/blue_todos.json"};
        };

        using TodoStoreInstance = blue::SingleTonRef<TodoStore>;

    }
}