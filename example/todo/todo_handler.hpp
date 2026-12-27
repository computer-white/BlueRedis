#pragma once
#include "src/http/httpserver.h"
#include "src/http/httpcontext.h"
#include "example/todo/todo_store.hpp"

namespace blue
{
    namespace todo
    {
        void RegisterTodoRoutes(blue::http::HttpServer::HttpServerPtr server);
    }
}