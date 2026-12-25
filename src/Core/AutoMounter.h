#ifndef AUTOMOUNTER_H
#define AUTOMOUNTER_H

#include <Core/Types.h>
#include <CZ/Core/CZObject.h>
#include <CZ/Core/CZTimer.h>
#include <list>
#include <memory>
#include <string>
#include <systemd/sd-bus.h>
#include <vector>

namespace CZ { class CZBus; class MDialog; }

/**
 * @brief Mounts the disks that are connected (USB sticks, memory cards…), and those that already
 *        were when Desk started, so they're shown (see Desk::scanVolumes()).
 *
 * With UDisks, and only what it says should be (`HintAuto`): not the internal disks, nor partitions
 * like the EFI one. Encrypted disks aren't unlocked.
 */
class AutoMounter final : public CZObject
{
public:
    AutoMounter() noexcept;
    ~AutoMounter();

private:
    // A call in progress, about a block device (its object path)
    struct Call
    {
        ~Call();
        AutoMounter *mounter;
        std::string path, label;
        sd_bus_slot *slot { nullptr };
    };

    static int OnAdded(sd_bus_message *m, void *data, sd_bus_error *error) noexcept;
    static int OnObjects(sd_bus_message *m, void *data, sd_bus_error *error) noexcept;
    static int OnProperties(sd_bus_message *m, void *data, sd_bus_error *error) noexcept;
    static int OnMounted(sd_bus_message *m, void *data, sd_bus_error *error) noexcept;

    Call &newCall(const std::string &path) noexcept;
    void finish(Call &call) noexcept;
    void check(const std::string &path) noexcept;
    void mount(const std::string &path, const std::string &label) noexcept;
    void showFailure() noexcept;

    std::shared_ptr<CZ::CZBus> m_bus;
    sd_bus_slot *m_added { nullptr };
    std::list<Call> m_calls;

    std::vector<std::string> m_failures; // Titles, not told yet
    std::unique_ptr<CZ::MDialog> m_dialog;
    CZTimer m_timer; // Dialogs aren't made nor destroyed from D-Bus callbacks and their own buttons
};

#endif // AUTOMOUNTER_H
