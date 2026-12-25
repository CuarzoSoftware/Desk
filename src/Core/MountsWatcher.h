#ifndef MOUNTSWATCHER_H
#define MOUNTSWATCHER_H

#include <Core/Types.h>
#include <CZ/Core/CZEventSource.h>
#include <functional>
#include <memory>
#include <thread>

/**
 * @brief Tells when something is mounted or unmounted.
 *
 * `/proc/self/mountinfo` reports each change to a single poll(). In the event loop it's lost: Marco
 * waits for the loop's epoll with a poll(), which takes it, and then epoll has nothing to give. So a
 * thread waits for the changes.
 */
class MountsWatcher final
{
public:
    /// @p onChange is called in the main thread.
    MountsWatcher(std::function<void()> onChange) noexcept;
    ~MountsWatcher();
    MountsWatcher(const MountsWatcher &) = delete;
    MountsWatcher &operator=(const MountsWatcher &) = delete;

private:
    int m_mounts { -1 }, m_changed { -1 }, m_stop { -1 }; // The last two: eventfds
    std::shared_ptr<CZEventSource> m_source;
    std::thread m_thread;
};

#endif // MOUNTSWATCHER_H
