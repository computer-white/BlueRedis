/*
 * BlueRedis - High Performance Redis Server based on C++20 Coroutine
 * Copyright (C) 2026 blue
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
/**
 * @file httprouter.h
 * @brief http servlet模块,用于url路由，根据不同url返回不同响应
 * @author blue
 * @email homeheyang@outlook.com
 * @date 2026.5.14
 * @copyright Copyright (c) 2026年 blue
 */
#ifndef BLUE_HTTP_HTTPROUTER_H
#define BLUE_HttP_HTTPROUTER_H
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include <algorithm>
#include <map>
#include <mutex>
#include "src/http/httpcontext.h"
#include "src/http/http.h"
#include "src/http/httpsession.h"
#include "src/core/task.h"

namespace blue
{
    namespace http
    {
        void Set404(HttpContext &ctx);

        struct RoutePattern
        {
            std::string raw;
            // {段文本, 是否是参数}
            std::vector<std::pair<std::string, bool>> segments;

            static RoutePattern Parse(const std::string &pattern)
            {
                RoutePattern rp;
                rp.raw = pattern;
                auto parts = Split(pattern);
                for (auto &seg : parts)
                {
                    if (!seg.empty() && seg[0] == ':')
                    {
                        rp.segments.emplace_back(seg.substr(1), true);
                    }
                    else
                    {
                        rp.segments.emplace_back(seg, false);
                    }
                }
                return rp;
            }

            bool Match(const std::string &path, std::map<std::string, std::string> &params) const
            {
                auto parts = Split(path);
                if (parts.size() != segments.size())
                {
                    return false;
                }
                params.clear();
                for (size_t i{}; i < parts.size(); i++)
                {
                    const auto &[text, isParam] = segments[i];
                    if (isParam)
                    {
                        if (parts[i].empty())
                        {
                            return false;
                        }
                        params[text] = parts[i]; // id: 1
                    }
                    else if (text != parts[i])
                    {
                        return false;
                    }
                }
                return true;
            }

        private:
            static std::vector<std::string> Split(const std::string &s, char delim = '/')
            {
                std::vector<std::string> out;
                std::string curr;
                for (const char &c : s)
                {
                    if (c == delim)
                    {
                        if (curr.empty())
                        {
                            continue;
                        }
                        out.push_back(curr);
                        curr.clear();
                    }
                    else
                    {
                        curr += c;
                    }
                }
                if (!curr.empty())
                {
                    out.push_back(curr);
                }
                return out;
            }
        };

        class Router
        {
        public:
            using RouterPtr = std::shared_ptr<Router>;

        public:
            Router() = default;
            virtual ~Router() = default;

            /**
             * @brief 关键函数,实现对request中url的路由后选择合适的子类进行处理
             * @param ctx HttpContext
             */
            virtual Task<void> handle(HttpContext &ctx) = 0;
        };

        class FunctionRouter : public Router
        {
        public:
            using FunctionRouterPtr = std::shared_ptr<FunctionRouter>;
            using CallBack = std::function<Task<void>(HttpContext &)>;

        public:
            /**
             * @brief 将匹配成功的url与cb函数对应
             * @param cb 对于不同匹配成功的url选择和设置的不同的回调函数
             */
            FunctionRouter(CallBack cb);

            /**
             * @brief 关键函数,实现对request中url的路由后传递给用户设置的回调函数中进行处理
             * @param ctx HttpContext
             */
            virtual Task<void> handle(HttpContext &) override;

        private:
            CallBack m_cb;
        };

        class RouterDispatch : public Router
        {
        public:
            using RouterDispatchPtr = std::shared_ptr<RouterDispatch>;
            using PathRouter = std::unordered_map<std::string, std::shared_ptr<Router>>;
            using MethodRouter = std::map<HttpMethod, PathRouter>;

            using BlurEntry = std::pair<RoutePattern, std::shared_ptr<Router>>;
            using BlurPathRouter = std::vector<BlurEntry>;
            using BlurMethodRouter = std::map<HttpMethod, BlurPathRouter>;

        public:
            /**
             * @brief 实现对url的精准和模糊匹配并派遣相应处理的Router
             */
            RouterDispatch();

            /**
             * @brief 关键函数,实现对request中url的路由后传递给用户设置的回调函数中进行处理
             * @param ctx HttpContext
             */
            virtual Task<void> handle(HttpContext &) override;

            /**
             * @brief 添加 method 方法 对应的精准 path 的 router
             */
            void addRouter(HttpMethod method, const std::string &path, std::shared_ptr<Router> router);

            /**
             * @brief 添加 method 方法 对应的精准 path 的 cb
             */
            void addRouter(HttpMethod method, const std::string &path, FunctionRouter::CallBack cb);

            /**
             * @brief 添加 method 方法 对应的模糊 path 的 router
             */
            void addBlurRouter(HttpMethod method, const std::string &path, std::shared_ptr<Router> router);

            /**
             * @brief 添加 method 方法 对应的模糊 path 的 cb
             */
            void addBlurRouter(HttpMethod method, const std::string &path, FunctionRouter::CallBack cb);

            /**
             * @brief 删除 method 方法对应的所有精准 router
             */
            void delRouter(HttpMethod method);

            /**
             * @brief 删除 method 方法对应的所有模糊 router
             */
            void delBlurRouter(HttpMethod method);

            /**
             * @brief 删除 method 方法对应的精准 path 的 router
             */
            void delRouterWithPath(HttpMethod method, const std::string &path);

            /**
             * @brief 删除 method 方法对应的模糊 path 的 router
             */
            void delBlurRouterWithPath(HttpMethod method, const std::string &path);

            /**
             * @brief 找出匹配 method 方法对应的 path 的 router
             * @param outParams 输出：匹配到的路径参数（如 :id）
             * @note 优先匹配精准，其次模板
             */
            std::shared_ptr<Router> matchRouter(HttpMethod method, const std::string &path, std::map<std::string, std::string> *outParams = nullptr);

            /**
             * @brief 获取默认处理servlet智能指针
             * @return 默认处理servlet智能指针
             */
            std::shared_ptr<Router> getDefault() const { return m_default; }

            /**
             * @brief 设置默认处理servlet智能指针
             * @param defval 想要设置的默认的servlet智能指针
             */
            void setDefault(std::shared_ptr<Router> defval) { m_default = defval; }

        private:
            std::mutex m_mutex;
            MethodRouter m_pinpointRouter; // 精准匹配
            BlurMethodRouter m_blurRouter; // 模糊匹配
            std::shared_ptr<Router> m_default;
        };

        class NotFoundRouter : public Router
        {
        public:
            using NotFoundRouterPtr = std::shared_ptr<NotFoundRouter>;

        public:
            NotFoundRouter() = default;

            /**
             * @brief 关键函数,实现对request中url的路由后传递给用户设置的回调函数中进行处理
             * @param ctx HttpContext
             */
            virtual Task<void> handle(HttpContext &) override;
        };
    }
}

#endif