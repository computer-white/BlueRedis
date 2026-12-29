#pragma once
#include "src/http/httpserver.h"

namespace blue
{
    namespace todo
    {
        void RegisterStaticRoutes(blue::http::HttpServer::HttpServerPtr server, const std::string &wwwDir);
    }
}