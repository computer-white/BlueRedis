# Task<T> - 基于 C++20 的高性能对称协程

本项目实现了一个支持 `co_await` 的无栈协程类型 `Task<T>`（支持 `T` 与 `void`），专为高并发网络服务设计。不同于常见的教学级单线程协程 Demo，本模块重点解决了**多线程调度下协程帧（Coroutine Frame）的生命周期与悬垂引用问题**。

## ✨ 核心架构设计

### 1. 类型擦除与所有权提升（Type Erasure & Ownership Lift）
`Task<T>` 本身是一个轻量级的移动语义对象。当任务被提交给 `Scheduler` 时，通过 `TaskModel<T>`（继承自 `TaskBase`），将具体的协程句柄提升为 `std::shared_ptr<TaskBase>`。
- **解决的问题**：避免因为用户栈帧销毁，导致协程帧被意外连坐销毁。

### 2. 延迟销毁与安全转移（Deferred Destruction & Safe Handoff）
在 `final_suspend` 阶段，协程通过预先注册的 `on_complete` 回调，将自身的 `shared_ptr` 从 `m_runningTasks`（运行中列表）转移到 `m_finishedTasks`（已完成列表）。
- **设计精妙点**：转移过程严格遵循“先 `push` 到 finished 列表，后 `remove` 从 running 列表”，这一操作顺序保证了在极端多线程竞态下，协程对象的引用计数永远不会瞬间归零，彻底杜绝了并发导致的空悬指针（UAF）。
- **引用计数不归零只保证 TaskModel 对象不被析构**；帧本身在 `final_suspend` 栈上时被 `h.destroy()` 仍是 UAF。`pending_resumes` 在 `final_suspend` 入口 `fetch_add(1)`、出口 `fetch_sub(1)`，使 `drainFinished` 看到 `pendingResumes() > 0` 而推迟销毁，这才是防「`final_suspend` 栈上被销毁」的关键。`finalizing` 独立标志已删，由 `pending_resumes` 统一承担。

### 3. `pending_resumes` 原子免死金牌（Atomic UAF Prevention）
由于 C++20 协程的机制，在进入 `final_suspend` 后，协程依然在执行内部逻辑（例如调用完成回调）。如果此时外部调度器因为引用计数归零而执行 `destroy()`，会发生“摧毁正在执行自身的函数”的致命 UAF。
- **解决方案**：在 `promise_type` 中引入 `std::atomic<int> pending_resumes{0}`。它承担两个窗口的保护：

`final_suspend` 栈上：入口 `pending_resumes.fetch_add(1)`，用 `defer(pending_resumes.fetch_sub(1))` 保证 `on_complete` 回调抛异常时计数也归零；`on_complete` 执行期间 `pendingResumes() > 0`，`drainFinished` 不销毁；

队列/定时器有 `resume` 请求：`schedule` 的 `lambda` 入队前 `addResumes(1)`、出队后 `subResumes(1)`；`try_resume` 里 `resume` 期间 `addResumes(1)/subResumes(1)`。`pendingResumes() > 0` 时 `drainFinished` 不销毁。

两个窗口共用同一个计数器，语义统一为「这个帧还有多少份未完成的 `resume `请求」，`finalizing` 独立标志因此可以删掉。`drainFinished` 判定简化成 `pendingResumes() > 0` 就跳过，否则 `markDead()` + 移入 `to_destroy` 锁外销毁。

## 🛠️ 生命周期状态图

```mermaid
stateDiagram-v2
    [*] --> 挂起: 创建 Task
    挂起 --> 运行: Scheduler 调度 resume()\n(addResumes 保护)
    运行 --> 挂起: co_await 让出执行权\n(ResumeTicket 创建, tb 回填)
    运行 --> final_suspend: 协程体执行完毕\n(pending_resumes.fetch_add(1))
    final_suspend --> 等待销毁: on_complete 转移 running → finished\n(defer pending_resumes.fetch_sub(1))
    等待销毁 --> [*]: drainFinished\npendingResumes() == 0\nmarkDead() + destroy()
```