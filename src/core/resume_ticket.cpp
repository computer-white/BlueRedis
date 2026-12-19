#include "src/core/resume_ticket.h"
#include "src/util/log.h"

namespace blue
{
    static blue::Logger::LoggerPtr g_logger = BLUE_LOG_NAME("system");

    void try_resume(const std::shared_ptr<ResumeTicket> &rt)
    {
        auto tb = rt->tb.lock();
        if (!tb || tb->isDead())
        {
            BLUE_LOG_WARN(g_logger) << "have not tb or tb was dead";
            return;
        }

        if (!rt->m_armed.exchange(false, std::memory_order_acq_rel))
        {
            BLUE_LOG_WARN(g_logger) << "m_armed is false";
            return; // 已经 resume 过，或 AsyncIo 析构时置了 false
        }

        // BLUE_LOG_INFO(g_logger) << "will to resume handle: " << rt->m_handle.address();
        tb->addResumes(1);
        if (rt->m_handle && rt->m_handle.address() && !rt->m_handle.done())
        {
            rt->m_handle.resume();
        }
        tb->subResumes(1);
    }
}