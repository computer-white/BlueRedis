#include <sstream>
#include "example/todo/todo_handler.hpp"
#include "nlohmann/json.hpp"
#include "src/util/log.h"

namespace blue
{
    namespace todo
    {
        using json = nlohmann::json;
        static blue::Logger::LoggerPtr g_logger = BLUE_LOG_NAME("system");

        static void JsonResponse(blue::http::HttpContext &ctx, int status, const json &body)
        {
            auto resp = ctx.Response();
            resp->setStatus(static_cast<blue::http::HttpStatus>(status));
            resp->setHeader("Content-Type", "application/json; charset=utf-8");
            resp->setBody(body.dump());
            ctx.MarkResponse();
        }

        static std::optional<int> ParsePathId(const std::string &path, const std::string &prefix)
        {
            if (path.size() <= prefix.size() || path.compare(0, prefix.size(), prefix) != 0)
            {
                return std::nullopt;
            }

            std::string idStr = path.substr(prefix.size());
            if (idStr.empty() || idStr.find('/') != std::string::npos)
            {
                return std::nullopt;
            }
            try
            {
                return std::stoi(idStr);
            }
            catch (...)
            {
                return std::nullopt;
            }
        }

        void RegisterTodoRoutes(blue::http::HttpServer::HttpServerPtr server)
        {
            // GET /api/todos -- 列表
            server->Get("/api/todos", [](blue::http::HttpContext &ctx)
                        {
                auto items = TodoStoreInstance::GetInstance().List();
                json arr = json::array();
                for (auto &it : items)
                {
                    arr.push_back({
                        {
                            "id", it.id
                        },
                        {
                            "title", it.title
                        },
                        {
                            "done", it.done
                        },
                        {
                            "created_ms", it.created_ms
                        },
                    });
                }
                JsonResponse(ctx, 200, {
                    {
                        "code", 0
                    },
                    {
                        "data", arr
                    },
                });
                return; });

            // POST /api/todos -- 新增 {"title": "..."}
            server->Post("/api/todos", [](blue::http::HttpContext &ctx)
                         {
                auto req = ctx.Request();
                json body{};
                try
                {
                    body = json::parse(req->getBody());
                }
                catch (...)
                {
                    JsonResponse(ctx, 400, {
                        {
                            "code", 1
                        },
                        {
                            "msg", "invalid json"
                        },
                    });
                    return;
                }
                if (!body.contains("title") || !body["title"].is_string() ||
                    body["title"].get<std::string>().empty())
                {
                    JsonResponse(ctx, 400, {
                        {
                            "code", 1
                        },
                        {
                            "msg", "title required"
                        },
                    });
                    return;
                }
                auto item = TodoStoreInstance::GetInstance().Add(body["title"].get<std::string>());
                JsonResponse(ctx, 201, {
                    {
                        "code", 0
                    },
                    {
                        "data", {
                            {
                                "id", item.id
                            },
                            {
                                "title", item.title
                            },
                            {
                                "done", item.done
                            },
                            {
                                "created_ms", item.created_ms
                            },
                        },
                    },
                });
                return; });

            // PUT /api/todos/:id -- 更新 { "title"?: "...", "done"?: true }
            server->Put("/api/todos/*", [](blue::http::HttpContext &ctx)
                        {
                            auto req = ctx.Request();
                            auto path = req->getPath();
                            auto idOpt = ParsePathId(path, "/api/todos/");
                            if (!idOpt)
                            {
                                JsonResponse(ctx, 400, {
                                                           {"code", 1},
                                                           {"msg", "invalid id"},
                                                       });
                                return;
                            }

                            json body{};
                            try
                            {
                                body = json::parse(req->getBody());
                            }
                            catch (...)
                            {
                                JsonResponse(ctx, 400, {
                                                           {"code", 1},
                                                           {"msg", "invalid json"},
                                                       });
                                return;
                            }
                            std::string title;
                            std::optional<bool> done;
                            if (body.contains("title") && body["title"].is_string())
                            {
                                title = body["title"].get<std::string>();
                            }
                            if (body.contains("done") && body["done"].is_boolean())
                            {
                                done = body["done"].get<bool>();
                            }
                            
                            if (!TodoStoreInstance::GetInstance().Update(*idOpt, title, done))
                            {
                                JsonResponse(ctx, 404, {
                                    {
                                        "code", 1
                                    },
                                    {
                                        "msg", "not found"
                                    },
                                });
                                return;
                            }

                            auto item = TodoStoreInstance::GetInstance().Get(*idOpt);
                            JsonResponse(ctx, 200, {
                                {
                                    "code", 0
                                },
                                {
                                    "data", {
                                        {
                                            "id", item->id
                                        },
                                        {
                                            "title", item->title
                                        },
                                        {
                                            "done", item->done
                                        },
                                        {
                                            "created_ms", item->created_ms
                                        },
                                    },
                                },
                            });
                            return; });

            // DELETE /api/todos/:id
            server->Delete("/api/todos/*", [](blue::http::HttpContext &ctx)
                           {
                auto path = ctx.Request()->getPath();
                auto idOpt = ParsePathId(path, "/api/todos/");
                if (!idOpt) 
                { 
                    JsonResponse(ctx, 400, {
                    {
                        "code", 1
                    }, 
                    {
                        "msg", "invalid id"
                    }}); 
                    return; 
                }

                if (!TodoStoreInstance::GetInstance().Remove(*idOpt))
                {
                    JsonResponse(ctx, 404, {
                        {
                            "code", 1
                        },
                        {
                            "msg", "not found"
                        }
                    });
                    return;
                }

                JsonResponse(ctx, 200, {
                    {
                        "code", 0
                    },
                    {
                        "msg", "deleted"
                    }
                });
                return; });
        }
    }
}