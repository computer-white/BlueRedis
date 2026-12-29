#include <nlohmann/json.hpp>
#include "example/websocket_chat/chat_handler.hpp"
#include "src/websocket/websocket_server.h"


namespace blue
{
    namespace chat
    {
        using json = nlohmann::json;

        void RegisterChatRoutes(http::HttpServer::HttpServerPtr server)
        {
            auto &ws = ws::WebSocketServerInstance::GetInstance();
            ws.RegisterHandler("/ws/chat", [](const ws::WebSocketServer::ConnPtr &conn,
                                                    const std::string &msg) -> Task<void> {
                json out = {
                    {
                        "type", "chat"
                    },
                    {
                        "from", conn->nickName()
                    },
                    {
                        "text", msg
                    },
                };
                // 不排除自己，自己发的消息，自己也可以看到
                co_await ws::WebSocketServerInstance::GetInstance().BroadcastToRoom(conn->room(), out.dump());
                co_return;
            });
        }
    }
}