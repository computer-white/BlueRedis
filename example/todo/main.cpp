#include <csignal>
#include <atomic>
#include "src/core/await.h"
#include "src/core/io_manager.h"
#include "src/http/httpserver.h"
#include "example/todo/todo_handler.hpp"
#include "example/todo/todo_static_handler.hpp"
#include "src/util/log.h"

static blue::Logger::LoggerPtr g_logger = BLUE_LOG_NAME("system");

std::atomic<bool> g_running{true};

void handle(int sig)
{
    g_running = false;
}

blue::Task<void> LogMw(blue::http::HttpContext &ctx)
{
    auto req = ctx.Request();
    BLUE_LOG_INFO(g_logger) << "req: " << blue::http::HttpMethodToChars(req->getMethod()) 
    << " " << req->getPath();
    co_await ctx.Next();
    ctx.Response()->setHeader("Access-Control-Allow-Origin", "*");
    co_return;
}

blue::Task<void> todo()
{
    auto &store = blue::todo::TodoStoreInstance::GetInstance();
    store.SetPath("/tmp/blue_todos.json");
    store.LoadSync();
    
    auto server = std::make_shared<blue::http::HttpServer>(true);

    server->Use(LogMw);
    blue::todo::RegisterTodoRoutes(server);
    blue::todo::RegisterStaticRoutes(server, "/home/blue/c_projects/newblue/example/todo/www");

    bool ans = co_await server->start("0.0.0.0:8080");
    if (!ans)
    {
        co_return;
    }

    BLUE_LOG_INFO(g_logger) << "Todo server listening on :8080";

    while (g_running.load())
    {
        co_await blue::sleepFor(2);
    }

    server->ShutDownServer();
    co_await server->waitAcceptDone();
    blue::IOManager::GetThis()->clear();
    BLUE_LOG_INFO(g_logger) << "HelloBlue Server Done";
}

int main()
{
    std::signal(SIGINT, handle);
    std::signal(SIGTERM, handle);
    blue::IOManager iom(4);
    iom.schedule(todo());
    iom.wait_all();
}