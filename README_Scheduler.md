# Scheduler - M:N 任务窃取（Work-Stealing）调度器

本模块实现了一个兼容 C++20 协程的高性能 M:N 调度器，支持数万个协程任务的并发执行，旨在提供类似 Go 语言 GMP 模型的底层调度能力。

## ✨ 核心架构设计

### 1. 混合队列架构（Per-Thread + Global）
- **Per-Thread 局部队列**：每个工作线程维护一个无锁/自旋锁保护的 `std::deque`。新创建的任务优先压入当前线程队列，最大程度利用 CPU 缓存（Cache Locality），避免全局锁竞争。
- **Global 全局队列**：处理跨线程调度、IO 事件唤醒以及线程池外的任务提交。

### 2. 任务窃取机制（Work-Stealing）
当工作线程的局部队列为空时，它不会立刻休眠，而是通过 `stealTask()` 机制，利用随机算法（防止集中竞争）尝试从其他繁忙线程的队列尾部窃取任务。
- **目的**：实现负载均衡（Load Balancing），确保没有线程处于长时间空闲，而其他线程在排队。

### 3. 状态驱动的底层挂起与唤醒
调度器彻底脱离了 Busy-Waiting（忙等待）。当无任务时，线程通过 `std::condition_variable` 进入低功耗阻塞状态；一旦有新任务注入，通过 `notify_one` 与 `tickle()`（IOManager 中的 epoll 唤醒）机制实现毫秒级的响应恢复。

### 4. 优雅停机与屏障清理（Wait-All & Drain）
- 引入 `m_pending`（待处理任务数）与 `m_running`（正在执行数）双原子计数器。
- `wait_all()` 等待 `m_pending == 0 && m_running == 0 && m_runningTasks.empty()`。
- **不需要等 `m_finishedTasks` 空**：其中的 `TaskModel` 对应已 `co_return` 的协程，`Task::destroySafe()` 只 `free` 帧内存，局部变量（含子协程 `Task<T>`）在 `co_return` 时已析构，不会回调 `IOManager`。残留的 `TaskModel` 在 `~Scheduler` 成员析构时释放，安全。
- **必须等 `m_runningTasks` 空**：其中的 `TaskModel` 对应未完成协程，`destroySafe()` 会对未 `done` 的帧执行 `h.destroy()`，析构局部变量可能触发 `~TcpServer` → `IOManager::cancelAll`，此时 `IOManager` 可能已半析构。`notHasRunningTask()` 只查 `m_runningTasks.empty()` 即可。
- **drainFinished 的销毁判定**：只检查 `pendingResumes() > 0`。队列/定时器还有 `resume` 请求`（addResumes 未 subResumes）`或 `final_suspend` 正在执行`（入口 fetch_add(1)、defer 出口 fetch_sub(1)）`时，都不会销毁帧；`finalizing` 独立标志已删，由`pending_resumes` 统一承担。
- **析构顺序提示**：`~Scheduler` 析构 `m_finishedTasks` 前要确保定时器线程（IOManager::idle）已停，否则定时器回调里的 `try_resume` 可能与 `~Task → destroySafe()` 竞态。`~IOManager` 应先停定时器线程再析构 `m_finishedTasks`。

## 🗺️ 调度器数据流向图

```mermaid
graph TD
    A[新任务 / 网络 IO 唤醒] --> B{是否指定线程?}
    B -- 是/当前线程 --> C[Per-Thread 局部队列]
    B -- 否/外部线程 --> D[Global 全局队列]
    
    C --> E[Mthread 工作线程]
    D --> E
    
    E -- 执行完毕 --> F[检查队列]
    F -- 队列为空 --> G[触发 Work-Stealing]
    G -- 偷取失败 --> H[挂起等待 CV]
    G -- 偷取成功 --> E
    F -- 队列非空 --> E
```
> IO 唤醒路径不直接持有裸句柄：`IOManager` / 定时器通过 `shared_ptr<ResumeTicket>` 提交 `resume`。`ResumeTicket` 持 `weak_ptr<TaskBase>`，`try_resume` 里 `tb.lock()` → `isDead()` → `addResumes(1)` → `rt->handle.resume()` → `subResumes(1)`。见 [README_COHANDLE.md](README_COHANDLE.md)。