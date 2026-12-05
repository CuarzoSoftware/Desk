#ifndef WALLPAPERPORTAL_H
#define WALLPAPERPORTAL_H

#include <Core/Types.h>
#include <CZ/Core/CZObject.h>
#include <CZ/Core/CZTimer.h>
#include <CZ/Marco/Roles/MDialog.h>
#include <CZ/AK/Nodes/AKImageFrame.h>
#include <systemd/sd-bus.h>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace CZ { class CZBus; }

/**
 * @brief The wallpaper portal backend (org.freedesktop.impl.portal.Wallpaper): apps' "Set as
 *        Wallpaper" (through xdg-desktop-portal) sets Desk's desktop picture (see Desk::setPicture()).
 *
 * SetWallpaperURI takes a local picture (a file:// URI, e.g. one of the document portal's). With
 * the `show-preview` option a dialog over the app's window (its `wayland:` parent window handle)
 * shows the picture and asks first; otherwise it's set right away. `set-on`: `background` and
 * `both` set the desktop picture; `lockscreen` alone isn't supported (Cuarzo's lock screen has no
 * picture of its own). The request (org.freedesktop.impl.portal.Request at the handle given) can
 * be closed by the app while the dialog is shown: it goes away, cancelled.
 *
 * Served on the same bus name as the file chooser portal (see FileChooserPortal, data/cz-desk.portal).
 */
class WallpaperPortal final : public CZ::CZObject
{
public:
    /// Serves the portal on @p bus (the bus name is owned by FileChooserPortal).
    WallpaperPortal(std::shared_ptr<CZ::CZBus> bus) noexcept;
    ~WallpaperPortal() noexcept;

    /// A preview dialog in progress.
    struct Request
    {
        WallpaperPortal *portal { nullptr };
        std::string handle, appId;
        std::filesystem::path picture;
        sd_bus_message *call { nullptr }; // Replied once done
        sd_bus_slot *slot { nullptr };    // The Request object (Close)
        std::unique_ptr<CZ::MDialog> dialog;
        CZ::AKImageFrame *preview { nullptr }; // In the dialog's content
        bool done { false };
    };

private:
    static int SetWallpaperURIMethod(sd_bus_message *m, void *data, sd_bus_error *error);
    static int CloseMethod(sd_bus_message *m, void *data, sd_bus_error *error);

    int setWallpaperURI(sd_bus_message *m) noexcept;

    /// Asks with a dialog showing the picture, then sets it (see finish()).
    void showPreview(sd_bus_message *m, const std::string &handle, const std::string &appId,
                     const std::string &parent, const std::filesystem::path &picture) noexcept;

    /// Sets the picture if @p set, replies to the request (0 success, 1 cancelled, 2 other) and
    /// destroys it later.
    void finish(Request &request, bool set) noexcept;

    /// Sets @p picture as the desktop picture. Returns the response: 0 success, 2 failed.
    static UInt32 setPicture(const std::filesystem::path &picture) noexcept;

    std::shared_ptr<CZ::CZBus> m_bus;
    sd_bus_slot *m_slot { nullptr };
    std::vector<std::unique_ptr<Request>> m_requests;
    CZ::CZTimer m_cleanupTimer;
};

#endif // WALLPAPERPORTAL_H
