#pragma once
#include <vector>
#include <unordered_map>
#include <mutex>
#include <nlohmann/json.hpp>
#include "src/websocket/websocket.h"
#include "src/util/singleton.h"
#include "src/util/log.h"
#include "src/core/wait_group.h"

namespace blue
{
    namespace ws
    {

        static inline blue::Logger::LoggerPtr in_logger = BLUE_LOG_NAME("system");

        class WebSocketServer
        {
        public:
            using ConnPtr = std::shared_ptr<WebSocketConn>;
            using MsgHandler = std::function<Task<void>(const ConnPtr &, const std::string &)>;

        public:
            void RegisterHandler(const std::string &path, MsgHandler h)
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_handlers[path] = std::move(h);
            }

            Task<bool> Upgrade(http::HttpSession::HttpSessionPtr session, http::HttpRequest::HttpRequestPtr req)
            {
                BLUE_LOG_INFO(in_logger) << "WS Upgrade path: " << req->getPath()
                                         << " key: " << req->getHeader("Sec-WebSocket-Key");
                auto conn = std::make_shared<WebSocketConn>(session, req);
                if (!co_await conn->accept())
                {
                    BLUE_LOG_ERROR(in_logger) << "WS accept failed";
                    co_return false;
                }
                BLUE_LOG_INFO(in_logger) << "WS accept ok, entering frame loop";

                std::string nick = req->getParam("nickname", "");
                if (nick.empty())
                {
                    nick = "blue";
                }
                std::string room = req->getParam("room", "default");
                conn->setNickName(nick);
                conn->setRoom(room);

                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_rooms[room].push_back(conn);
                }

                auto path = req->getPath();
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_clients.push_back(conn);
                }

                MsgHandler handler;
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    auto it = m_handlers.find(path);
                    if (it != m_handlers.end())
                    {
                        handler = it->second;
                    }
                }

                conn->setOnMessage([this, handler](const ConnPtr &c, const std::string &msg) mutable -> Task<void>
                                   {
                    if (handler)
                    {
                        BLUE_LOG_INFO(in_logger) << "onMessage handler";
                        co_await handler(c, msg);
                    }
                    co_return; });

                conn->setOnClose([this, room, nick](const ConnPtr &c)
                                 {
                    {
                        std::lock_guard<std::mutex> lock(m_mutex);
                        auto it = m_rooms.find(room);
                        if (it != m_rooms.end())
                        {
                            auto &v = it->second;
                            v.erase(
                                std::remove_if(v.begin(), v.end(),
                                [&](const std::weak_ptr<WebSocketConn> &wc) {
                                    auto sp = wc.lock();
                                return !sp || sp == c;
                                }), v.end());
                        }
                    }

                    // 广播离开
                    nlohmann::json j = {
                        {
                            "type", "system"
                        },
                        {
                            "text", nick + "离开房间了"
                        },
                    }; });

                // 广播加入
                {
                    nlohmann::json j = {{"type", "system"}, {"text", nick + " 加入房间了"}};
                    co_await BroadcastToRoom(room, j.dump(), conn); // 排除自己
                }

                // 启动心跳
                if (auto *iom = blue::IOManager::GetThis())
                {
                    conn->startHeartBeat(iom, 30000, 90000); // 30s 发 PING，90s 无活跃关闭
                }

                co_await conn->run();
                conn->stopHeartBeat();
                co_return true;
            }

            // 广播到房间，可选排除某个连接
            Task<void> BroadcastToRoom(const std::string &room, const std::string &msg,
                                       const ConnPtr &exclude = nullptr)
            {
                std::vector<ConnPtr> snapshot;
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    auto it = m_rooms.find(room);
                    if (it != m_rooms.end())
                    {
                        for (auto &wc : it->second)
                        {
                            if (auto sp = wc.lock())
                            {
                                if (sp != exclude)
                                {
                                    snapshot.push_back(sp);
                                }
                            }
                        }
                    }
                }
                std::string frame = EncodeFrame(OpCode::TEXT, msg);
                auto wg = std::make_shared<WaitGroup>();
                wg->Add(snapshot.size());
                auto *iom = blue::IOManager::GetThis();
                for (auto &c : snapshot)
                {
                    iom->schedule(c->sendRaw(frame, wg));
                }
                co_await wg->Wait();
            }

            Task<void> BroadCast(const std::string &msg)
            {
                BLUE_LOG_INFO(in_logger) << "BroadCast";
                std::vector<ConnPtr> snapshot;
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    for (auto &wc : m_clients)
                    {
                        if (auto sp = wc.lock())
                        {
                            snapshot.push_back(sp);
                        }
                    }
                }

                for (auto &c : snapshot)
                {
                    co_await c->sendText(msg);
                }
            }

        private:
            std::mutex m_mutex;
            std::vector<std::weak_ptr<WebSocketConn>> m_clients;
            std::unordered_map<std::string, std::vector<std::weak_ptr<WebSocketConn>>> m_rooms;
            std::unordered_map<std::string, MsgHandler> m_handlers;
        };

        using WebSocketServerInstance = SingleTonRef<WebSocketServer>;
    }
}