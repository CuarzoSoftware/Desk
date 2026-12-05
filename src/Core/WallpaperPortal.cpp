#include <Core/WallpaperPortal.h>
#include <Core/Desk.h>
#include <Core/Log.h>
#include <CZ/Core/CZBus.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/XDG/XDGKit.h>
#include <CZ/XDG/XDGDesktopEntry.h>
#include <cstring>

namespace fs = std::filesystem;
using namespace CZ;

static constexpr const char *PortalPath { "/org/freedesktop/portal/desktop" };
static constexpr const char *PortalInterface { "org.freedesktop.impl.portal.Wallpaper" };
static constexpr const char *RequestInterface { "org.freedesktop.impl.portal.Request" };

enum Response : UInt32 { Success = 0, Cancelled = 1, Other = 2 };

// The preview in the dialog: as wide as its content, pictures fit in it (twice for HiDPI screens)
static constexpr SkScalar PreviewWidth { MDialog::Width - 2.f * MDialog::Padding };
static constexpr SkScalar PreviewHeight { 150.f };
static constexpr Int32 PreviewPixels { 2 * Int32(PreviewWidth) };

/* ------------------------------------------ Options ------------------------------------------ */

struct Options
{
    bool showPreview { false };
    std::string setOn { "both" }; // background, lockscreen or both
};

static int ReadOptions(sd_bus_message *m, Options &options) noexcept
{
    int r { sd_bus_message_enter_container(m, 'a', "{sv}") };

    if (r < 0)
        return r;

    while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0)
    {
        const char *key;

        if ((r = sd_bus_message_read(m, "s", &key)) < 0)
            return r;

        if (strcmp(key, "show-preview") == 0)
        {
            int value;

            if ((r = sd_bus_message_read(m, "v", "b", &value)) < 0)
                return r;

            options.showPreview = value;
        }
        else if (strcmp(key, "set-on") == 0)
        {
            const char *value;

            if ((r = sd_bus_message_read(m, "v", "s", &value)) < 0)
                return r;

            options.setOn = value;
        }
        else if ((r = sd_bus_message_skip(m, "v")) < 0)
            return r;

        if ((r = sd_bus_message_exit_container(m)) < 0)
            return r;
    }

    if (r < 0)
        return r;

    return sd_bus_message_exit_container(m);
}

/* ------------------------------------------ Portal ------------------------------------------ */

WallpaperPortal::WallpaperPortal(std::shared_ptr<CZBus> bus) noexcept : m_bus(std::move(bus))
{
    m_cleanupTimer.setCallback([this](CZTimer*){
        std::erase_if(m_requests, [](const auto &request){ return request->done; });
    });

    // The previews decoded in the background (see showPreview())
    GetDesk()->assets.onThumbnailReady.subscribe(this, [this](const fs::path &path){
        for (auto &request : m_requests)
            if (!request->done && request->preview && request->picture == path)
                request->preview->setImage(GetDesk()->assets.thumbnail(path, PreviewPixels));
    });

    static const sd_bus_vtable vtable[]
    {
        SD_BUS_VTABLE_START(0),
        SD_BUS_METHOD("SetWallpaperURI", "osssa{sv}", "u", SetWallpaperURIMethod, SD_BUS_VTABLE_UNPRIVILEGED),
        SD_BUS_VTABLE_END
    };

    if (const int r { sd_bus_add_object_vtable(m_bus->bus(), &m_slot, PortalPath, PortalInterface, vtable, this) }; r < 0)
        Log(CZWarning, CZLN, "Can't serve the wallpaper portal: {}", strerror(-r));
}

WallpaperPortal::~WallpaperPortal() noexcept
{
    // Apps waiting get an answer (nothing set)
    for (auto &request : m_requests)
        if (!request->done)
            finish(*request, false);

    m_requests.clear();
    sd_bus_slot_unref(m_slot);
}

int WallpaperPortal::SetWallpaperURIMethod(sd_bus_message *m, void *data, sd_bus_error *)
{
    return static_cast<WallpaperPortal*>(data)->setWallpaperURI(m);
}

int WallpaperPortal::CloseMethod(sd_bus_message *m, void *data, sd_bus_error *)
{
    auto &request { *static_cast<Request*>(data) };
    Log(CZInfo, CZLN, "Wallpaper request closed by {}", request.appId);

    if (!request.done)
    {
        if (request.dialog)
            request.dialog->close();

        request.portal->finish(request, false);
    }

    return sd_bus_reply_method_return(m, "");
}

UInt32 WallpaperPortal::setPicture(const fs::path &picture) noexcept
{
    auto *desk { GetDesk() };
    desk->setPicture(picture);

    // Stored as a copy (see Settings::StorePicture()): if it couldn't be, it's still the original
    if (!Settings::IsStoredPicture(desk->settings.picture))
    {
        Log(CZError, CZLN, "Can't set {} as the desktop picture", picture.string());
        return Other;
    }

    return Success;
}

int WallpaperPortal::setWallpaperURI(sd_bus_message *m) noexcept
{
    const char *handle, *appId, *parent, *uri;
    Options options;
    int r { sd_bus_message_read(m, "osss", &handle, &appId, &parent, &uri) };

    if (r >= 0)
        r = ReadOptions(m, options);

    if (r < 0)
    {
        Log(CZError, CZLN, "Invalid wallpaper request: {}", strerror(-r));
        return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_INVALID_ARGS, "Invalid arguments: %s", strerror(-r));
    }

    Log(CZInfo, CZLN, "Wallpaper for {}: {} (set on: {}, preview: {})", appId[0] ? appId : "an app", uri, options.setOn, options.showPreview);

    // Only the desktop has a picture (see the class description)
    if (options.setOn != "background" && options.setOn != "both")
    {
        Log(CZWarning, CZLN, "Wallpaper set on \"{}\": not supported", options.setOn);
        return sd_bus_reply_method_return(m, "u", Other);
    }

    // A local picture
    const fs::path picture { Desk::PathFromURI(uri) };
    std::error_code ec;

    if (picture.empty() || !fs::is_regular_file(picture, ec) ||
        !GetDesk()->xdgkit->mimeDatabase().typeForFile(picture).starts_with("image/"))
    {
        Log(CZWarning, CZLN, "Wallpaper request with something that isn't a local picture: {}", uri);
        return sd_bus_reply_method_return(m, "u", Other);
    }

    if (!options.showPreview)
        return sd_bus_reply_method_return(m, "u", setPicture(picture));

    showPreview(m, handle, appId, parent, picture);
    return 1; // Replied once done (see finish())
}

void WallpaperPortal::showPreview(sd_bus_message *m, const std::string &handle, const std::string &appId,
                                  const std::string &parent, const fs::path &picture) noexcept
{
    auto &request { *m_requests.emplace_back(std::make_unique<Request>()) };
    request.portal = this;
    request.handle = handle;
    request.appId = appId;
    request.picture = picture;
    request.call = sd_bus_message_ref(m);

    static const sd_bus_vtable requestVTable[]
    {
        SD_BUS_VTABLE_START(0),
        SD_BUS_METHOD("Close", "", "", CloseMethod, SD_BUS_VTABLE_UNPRIVILEGED),
        SD_BUS_VTABLE_END
    };

    if (const int r { sd_bus_add_object_vtable(m_bus->bus(), &request.slot, handle.c_str(), RequestInterface, requestVTable, &request) }; r < 0)
        Log(CZWarning, CZLN, "Can't export the request {}: {}", handle, strerror(-r));

    // Who asks: the app's name (else its id)
    std::string app { "An app" };

    if (!appId.empty())
    {
        const auto entry { GetDesk()->xdgkit->desktopEntry(appId) };
        app = entry && !entry->name.empty() ? entry->name : appId;
    }

    request.dialog = std::make_unique<MDialog>("Set Desktop Picture?",
        app + " wants to use \"" + picture.filename().string() + "\" as your desktop picture.");
    auto &dialog { *request.dialog };
    dialog.setIcon("wallpaper", AKTheme::SystemBlue);

    // The picture (decoded in the background: shown once ready, see the constructor)
    auto &preview { dialog.own(std::make_unique<AKImageFrame>(&dialog.content)) };
    const SkRegion empty;
    preview.setInputRegion(&empty);
    preview.setSizeMode(AKImageFrame::SizeMode::Contain);
    preview.layout().setWidth(PreviewWidth);
    preview.layout().setHeight(PreviewHeight);
    preview.setImage(GetDesk()->assets.thumbnail(picture, PreviewPixels));
    request.preview = &preview;

    Request *raw { &request };
    dialog.addButton("Cancel", MDialog::Role::Cancel, [this, raw]{ finish(*raw, false); return true; });
    dialog.addButton("Set Desktop Picture", MDialog::Role::Default, [this, raw]{ finish(*raw, true); return true; });

    // Over the app's window (an exported xdg-foreign handle)
    if (const std::string_view p { parent }; p.starts_with("wayland:"))
        dialog.setForeignParent(std::string(p.substr(8)));

    dialog.setMapped(true);
    dialog.activate();
}

void WallpaperPortal::finish(Request &request, bool set) noexcept
{
    if (request.done)
        return;

    request.done = true;
    const UInt32 response { set ? setPicture(request.picture) : UInt32(Cancelled) };

    if (const int r { sd_bus_reply_method_return(request.call, "u", response) }; r < 0)
        Log(CZError, CZLN, "Can't reply to the wallpaper request {}: {}", request.handle, strerror(-r));

    sd_bus_message_unref(request.call);
    request.call = nullptr;
    request.slot = sd_bus_slot_unref(request.slot);
    request.preview = nullptr;

    // Not from the dialog's own handlers
    m_cleanupTimer.start(0);
}
