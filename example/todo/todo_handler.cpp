#include <sstream>
#include "example/todo/todo_handler.hpp"
#include "nlohmann/json.hpp"
#include "src/util/log.h"

namespace blue
{
    namespace todo
    {
        static blue::Logger::LoggerPtr g_logger = BLUE_LOG_NAME("system");

        static void JsonResponse(blue::http::HttpContext &ctx, int status, const json &body)
        {
            auto resp = ctx.Response();
            resp->setStatus(static_cast<blue::http::HttpStatus>(status));
            resp->setHeader("Content-Type", "application/json; charset=utf-8");
            resp->setBody(body.dump());
            ctx.MarkResponse();
        }

        static std::optional<int> ParseId(const std::string &idStr)
        {
            if (idStr.empty())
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
            server->Get("/api/todos", [](blue::http::HttpContext &ctx) -> Task<void>
                        {
                bool filterDone{false};
                std::optional<bool> doneFilter{};
                auto q = ctx.Request()->getParam("done", "");
                if (q == "true")
                {
                    doneFilter = true;
                } 
                else if (q == "false")
                {
                    doneFilter = false;
                }
                auto items = TodoStoreInstance::GetInstance().List();
                json arr = json::array();
                for (auto &it : items)
                {
                    if (doneFilter.has_value() && it.done != *doneFilter)
                    {
                        continue;
                    }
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
                co_return; });

            // POST /api/todos -- 新增 {"title": "..."}
            server->Post("/api/todos", [](blue::http::HttpContext &ctx) -> Task<void>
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
                    co_return;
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
                    co_return;
                }
                std::string title = body["title"].get<std::string>();
                if (title.size() > 256)
                {
                    JsonResponse(ctx, 400, json{{"code", 1}, {"msg", "title too long"}});
                    co_return;
                }
                auto item = TodoStoreInstance::GetInstance().Add(title);
                ctx.Response()->setHeader("Location", "/api/todos/" + std::to_string(item.id));

                co_await TodoStoreInstance::GetInstance().PersistAsync();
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
                co_return; });

            // PUT /api/todos/:id -- 更新 { "title"?: "...", "done"?: true }
            server->Put("/api/todos/:id", [](blue::http::HttpContext &ctx) -> Task<void>
                        {
                            auto req = ctx.Request();
                            auto idOpt = ParseId(ctx.Param("id"));
                            if (!idOpt)
                            {
                                JsonResponse(ctx, 400, {
                                                           {"code", 1},
                                                           {"msg", "invalid id"},
                                                       });
                                co_return;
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
                                co_return;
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
                                co_return;
                            }

                            co_await TodoStoreInstance::GetInstance().PersistAsync();
                            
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
                            co_return; });

            // DELETE /api/todos/:id
            server->Delete("/api/todos/:id", [](blue::http::HttpContext &ctx) -> Task<void>
                           {
                auto idOpt = ParseId(ctx.Param("id"));
                if (!idOpt) 
                { 
                    JsonResponse(ctx, 400, {
                    {
                        "code", 1
                    }, 
                    {
                        "msg", "invalid id"
                    }}); 
                    co_return; 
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
                    co_return;
                }

                co_await TodoStoreInstance::GetInstance().PersistAsync();

                JsonResponse(ctx, 200, {
                    {
                        "code", 0
                    },
                    {
                        "msg", "deleted"
                    }
                });
                co_return; });

            // OPTIONS /api/*
            server->Register(http::HttpMethod::OPTIONS, "/api/*", [](http::HttpContext &ctx)
                             {
                auto resp = ctx.Response();
                resp->setStatus(http::HttpStatus::NO_CONTENT);
                resp->setHeader("Access-Control-Allow-Methods", "GET,POST,PUT,DELETE,OPTIONS");
                resp->setHeader("Access-Control-Allow-Headers", "Content-Type");
                resp->setHeader("Access-Control-Max-Age", "86400");
                ctx.MarkResponse(); });
        }
    }
}