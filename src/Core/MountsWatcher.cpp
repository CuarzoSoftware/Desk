#include <Core/MountsWatcher.h>
#include <Core/Log.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>

MountsWatcher::MountsWatcher(std::function<void()> onChange) noexcept
{
    m_mounts = open("/proc/self/mountinfo", O_RDONLY | O_CLOEXEC);
    m_changed = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    m_stop = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);

    if (m_mounts < 0 || m_changed < 0 || m_stop < 0)
    {
        Log(CZWarning, CZLN, "Can't watch the mounted disks: {}", strerror(errno));
        return;
    }

    m_source = CZEventSource::Make(m_changed, EPOLLIN, CZOwn::Borrow, [onChange](int fd, UInt32, CZEventSource*){
        eventfd_t count;

        if (eventfd_read(fd, &count) == 0)
            onChange();
    });

    m_thread = std::thread([this]{
        pollfd fds[2] { { m_mounts, POLLPRI, 0 }, { m_stop, POLLIN, 0 } };

        while (true)
        {
            if (poll(fds, 2, -1) < 0)
            {
                if (errno == EINTR)
                    continue;

                return;
            }

            if (fds[1].revents)
                return;

            if (fds[0].revents)
                eventfd_write(m_changed, 1);
        }
    });
}

MountsWatcher::~MountsWatcher()
{
    if (m_thread.joinable())
    {
        eventfd_write(m_stop, 1);
        m_thread.join();
    }

    m_source.reset();

    for (const int fd : { m_mounts, m_changed, m_stop })
        if (fd >= 0)
            close(fd);
}
