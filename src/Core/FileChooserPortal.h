#ifndef FILECHOOSERPORTAL_H
#define FILECHOOSERPORTAL_H

#include <Window/FilePicker.h>
#include <CZ/Core/CZObject.h>
#include <CZ/Core/CZTimer.h>
#include <systemd/sd-bus.h>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace CZ { class CZBus; }

/// The bus name of Desk's portal backend (see data/cz-desk.portal).
#define DESK_PORTAL_BUS_NAME "org.freedesktop.impl.portal.desktop.cz.desk"

/**
 * @brief The file chooser portal backend (org.freedesktop.impl.portal.FileChooser): apps' Open and
 *        Save dialogs (through xdg-desktop-portal) are Desk's file pickers (see FilePicker).
 *
 * OpenFile, SaveFile and SaveFiles each show a picker over the app's window (its `wayland:` parent
 * window handle, see MToplevel::setForeignParent()) and reply once the user is done. The request
 * (org.freedesktop.impl.portal.Request at the handle given) can be closed by the app meanwhile: the
 * picker goes away, cancelled.
 *
 * Each app's pickers start in the folder its last one ended in (unless it asks for another).
 */
class FileChooserPortal final : public CZ::CZObject
{
public:
    /// Serves the portal on @p bus (owning DESK_PORTAL_BUS_NAME).
    FileChooserPortal(std::shared_ptr<CZ::CZBus> bus) noexcept;
    ~FileChooserPortal() noexcept;

    /// A dialog in progress.
    struct Request
    {
        FileChooserPortal *portal { nullptr };
        std::string handle, appId;
        sd_bus_message *call { nullptr }; // Replied once done
        sd_bus_slot *slot { nullptr };    // The Request object (Close)
        std::unique_ptr<FilePicker> picker;
        bool done { false };
    };

private:
    static int OpenFileMethod(sd_bus_message *m, void *data, sd_bus_error *error);
    static int SaveFileMethod(sd_bus_message *m, void *data, sd_bus_error *error);
    static int SaveFilesMethod(sd_bus_message *m, void *data, sd_bus_error *error);
    static int CloseMethod(sd_bus_message *m, void *data, sd_bus_error *error);

    int show(sd_bus_message *m, FilePicker::Kind kind) noexcept;

    /// Replies to the request (response: 0 success, 1 cancelled, 2 other) and destroys it later.
    void finish(Request &request, UInt32 response, const FilePicker::Result *result) noexcept;

    std::shared_ptr<CZ::CZBus> m_bus;
    sd_bus_slot *m_slot { nullptr };
    std::vector<std::unique_ptr<Request>> m_requests;
    std::unordered_map<std::string, std::filesystem::path> m_lastFolders; // By app id
    CZ::CZTimer m_cleanupTimer;
};

#endif // FILECHOOSERPORTAL_H
