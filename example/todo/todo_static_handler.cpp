#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <filesystem>
#include "example/todo/todo_static_handler.hpp"
#include "src/core/readfile_awaiter.h"

namespace blue
{
    namespace todo
    {
        static blue::Logger::LoggerPtr g_logger = BLUE_LOG_NAME("system");

        static std::string_view MimeTypeOf(const std::string &path)
        {
            // 字符串字面量，可以使用 std::string_view
            static const std::unordered_map<std::string_view, std::string_view> kMime = {
                {".html", "text/html; charset=utf-8"},
                {".htm", "text/html; charset=utf-8"},
                {".css", "text/css; charset=utf-8"},
                {".js", "application/javascript; charset=utf-8"},
                {".json", "application/json; charset=utf-8"},
                {".png", "image/png"},
                {".jpg", "image/jpeg"},
                {".jpeg", "image/jpeg"},
                {".svg", "image/svg+xml"},
                {".ico", "image/x-icon"},
            };

            // 提取文件路径的扩展名 -- /var/www/a.css -> .css
            auto ext = std::filesystem::path(path).extension().string();
            auto it = kMime.find(ext);
            if (it != kMime.end())
            {
                return it->second;
            }
            return "application/octet-stream";
        }

        // 防目录穿越：解析后的路径必须在 wwwDir 下
        /**
         * @param wwwDir 静态资源根目录
         * @param rel 请求路径
         * @param out 输出参数
         */
        static bool SafeJoin(const std::string &wwwDir, const std::string &rel, std::string &out)
        {
            std::string p = rel;
            auto qpos = p.find('?');
            if (qpos != std::string::npos)
            {
                p = p.substr(0, qpos);
            }
            if (p.empty() || p[0] != '/')
            {
                p = '/' + p;
            }

            // weakly_canonical: 对拼好的路径做规范化：解析掉 .. 和符号链接，得到真实目标路径。
            // 把 wwwDir 解析成规范绝对路径，路径中不存在的部分不报错
            // 如果出现路径非法等错误，将错误通过 ec 返回
            std::error_code ec;
            auto base = std::filesystem::weakly_canonical(wwwDir, ec);
            if (ec)
            {
                return false;
            }

            // 构造出请求的绝对路径
            auto target = std::filesystem::weakly_canonical(base / ("." + p), ec);
            if (ec)
            {
                return false;
            }

            auto baseStr = base.string();
            auto targetStr = target.string();
            // target 必须以 base 为前缀
            if (targetStr.size() < baseStr.size() ||
                targetStr.compare(0, baseStr.size(), baseStr) != 0)
            {
                return false;
            }

            out = targetStr;
            return true;
        }

        void RegisterStaticRoutes(blue::http::HttpServer::HttpServerPtr server, const std::string &wwwDir)
        {
            // GET / -> index.html
            server->Get("/", [wwwDir](blue::http::HttpContext &ctx) -> Task<void>
                        {
                auto resp = ctx.Response();
                resp->setStatus(blue::http::HttpStatus::FOUND);
                resp->setHeader("Location", "/index.html");
                ctx.MarkResponse();
                co_return; });

            // GET /* -> 静态文件
            server->Get("/*", [wwwDir](blue::http::HttpContext &ctx) -> Task<void>
                        {
                            // 拿到请求路径
                            auto path = ctx.Request()->getPath();
                            std::string full;
                            if (!SafeJoin(wwwDir, path, full))
                            {
                                auto resp = ctx.Response();
                                resp->setStatus(blue::http::HttpStatus::FORBIDDEN);
                                resp->setBody("403");
                                ctx.MarkResponse();
                                co_return;
                            }

                            constexpr size_t kMaxFileSize = 32 * 1024 * 1024;

                            blue::ReadFileOptions opt;
                            opt.max_size = kMaxFileSize;

                            auto result = co_await blue::ReadFileAwaiter(full, opt);

                            if (result.ok && result.err == blue::FileIoError::NotRegular)
                            {
                                // 可能是目录，尝试 <full>/index.html
                                std::string idx = full;
                                if (idx.empty() || idx.back() != '/')
                                {
                                    idx += '/';
                                }
                                idx += "index.html";

                                auto idxResult = co_await blue::ReadFileAwaiter(idx, opt);
                                if (idxResult.ok || idxResult.err != blue::FileIoError::NotFound)
                                {
                                    result = std::move(idxResult);
                                    full = std::move(idx);
                                }
                            }

                            if (!result.ok)
                            {
                                switch (result.err)
                                {
                                    case blue::FileIoError::NotFound:
                                    [[fallthrough]];
                                    case blue::FileIoError::NotRegular:
                                        http::Set404(ctx);
                                        break;
                                    case blue::FileIoError::PermissionDenied:
                                    {
                                        auto resp = ctx.Response();
                                        resp->setStatus(blue::http::HttpStatus::FORBIDDEN);
                                        resp->setHeader("Content-Type", "text/plain; charset=utf-8");
                                        resp->setBody("403");
                                        ctx.MarkResponse();
                                        break;
                                    }
                                    case blue::FileIoError::TooLarge:
                                    {
                                        auto resp = ctx.Response();
                                        resp->setStatus(blue::http::HttpStatus::PAYLOAD_TOO_LARGE);
                                        resp->setHeader("Content-Type", "text/plain; charset=utf-8");
                                        resp->setBody("413");
                                        ctx.MarkResponse();
                                        break;
                                    }
                                    default:
                                    {
                                        auto resp = ctx.Response();
                                        resp->setStatus(blue::http::HttpStatus::INTERNAL_SERVER_ERROR);
                                        resp->setHeader("Content-Type", "text/plain; charset=utf-8");
                                        resp->setBody("500");
                                        ctx.MarkResponse();
                                        break;
                                    }
                                }
                                co_return;
                            }

                            auto resp = ctx.Response();
                            resp->setStatus(blue::http::HttpStatus::OK);
                            resp->setHeader("Content-Type", std::string(MimeTypeOf(full)));
                            resp->setHeader("Cache-Control", "no-cache");
                            resp->setBody(std::move(result.content));
                            ctx.MarkResponse();
                            co_return; });
        }
    }
}