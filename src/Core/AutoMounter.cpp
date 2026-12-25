#include <Core/AutoMounter.h>
#include <Core/Log.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/Core/CZBus.h>
#include <CZ/Marco/Roles/MDialog.h>
#include <cstring>

static constexpr const char *Service { "org.freedesktop.UDisks2" };
static constexpr const char *BlockInterface { "org.freedesktop.UDisks2.Block" };
static constexpr const char *FilesystemInterface { "org.freedesktop.UDisks2.Filesystem" };

AutoMounter::Call::~Call()
{
    sd_bus_slot_unref(slot);
}

AutoMounter::AutoMounter() noexcept
{
    m_timer.setCallback([this](CZTimer*){ showFailure(); });
    m_bus = CZBus::GetOrMakeSystem();

    if (!m_bus)
        return;

    // Connected (or a card inserted, or formatted) from now on
    int r { sd_bus_match_signal_async(m_bus->bus(), &m_added, Service, "/org/freedesktop/UDisks2", "org.freedesktop.DBus.ObjectManager",
                                      "InterfacesAdded", &OnAdded, nullptr, this) };

    if (r < 0)
        Log(CZWarning, CZLN, "Can't watch the connected disks: {}", strerror(-r));

    // Those already there
    Call &call { newCall({}) };
    r = sd_bus_call_method_async(m_bus->bus(), &call.slot, Service, "/org/freedesktop/UDisks2", "org.freedesktop.DBus.ObjectManager",
                                 "GetManagedObjects", &OnObjects, &call, "");

    if (r < 0)
        finish(call);
}

AutoMounter::~AutoMounter()
{
    m_calls.clear();
    sd_bus_slot_unref(m_added);
}

AutoMounter::Call &AutoMounter::newCall(const std::string &path) noexcept
{
    Call &call { m_calls.emplace_back() };
    call.mounter = this;
    call.path = path;
    return call;
}

void AutoMounter::finish(Call &call) noexcept
{
    m_calls.remove_if([&call](const Call &other){ return &other == &call; });
}

// An object and its interfaces (oa{sa{sv}}): its path if it's something that can be mounted
static int ReadObject(sd_bus_message *m, std::string &path) noexcept
{
    const char *object { nullptr }, *interface { nullptr };
    int r { sd_bus_message_read(m, "o", &object) };

    if (r < 0 || (r = sd_bus_message_enter_container(m, 'a', "{sa{sv}}")) < 0)
        return r;

    path.clear();

    while ((r = sd_bus_message_enter_container(m, 'e', "sa{sv}")) > 0)
    {
        if ((r = sd_bus_message_read(m, "s", &interface)) < 0 || (r = sd_bus_message_skip(m, "a{sv}")) < 0 ||
            (r = sd_bus_message_exit_container(m)) < 0)
            return r;

        if (std::strcmp(interface, FilesystemInterface) == 0)
            path = object;
    }

    return r < 0 ? r : sd_bus_message_exit_container(m);
}

int AutoMounter::OnAdded(sd_bus_message *m, void *data, sd_bus_error *) noexcept
{
    std::string path;

    if (ReadObject(m, path) >= 0 && !path.empty())
        static_cast<AutoMounter*>(data)->check(path);

    return 0;
}

int AutoMounter::OnObjects(sd_bus_message *m, void *data, sd_bus_error *) noexcept
{
    Call &call { *static_cast<Call*>(data) };
    AutoMounter &self { *call.mounter };

    if (const sd_bus_error *error { sd_bus_message_get_error(m) })
        Log(CZWarning, CZLN, "UDisks isn't available, disks won't be mounted when they're connected: {}", error->name);
    else if (sd_bus_message_enter_container(m, 'a', "{oa{sa{sv}}}") >= 0)
        while (sd_bus_message_enter_container(m, 'e', "oa{sa{sv}}") > 0)
        {
            std::string path;

            if (ReadObject(m, path) < 0 || sd_bus_message_exit_container(m) < 0)
                break;

            if (!path.empty())
                self.check(path);
        }

    self.finish(call);
    return 0;
}

void AutoMounter::check(const std::string &path) noexcept
{
    Call &call { newCall(path) };

    if (sd_bus_call_method_async(m_bus->bus(), &call.slot, Service, path.c_str(), "org.freedesktop.DBus.Properties", "GetAll",
                                 &OnProperties, &call, "s", BlockInterface) < 0)
        finish(call);
}

int AutoMounter::OnProperties(sd_bus_message *m, void *data, sd_bus_error *) noexcept
{
    Call &call { *static_cast<Call*>(data) };
    AutoMounter &self { *call.mounter };
    int automatic { 0 }, ignored { 0 };
    std::string label;

    if (!sd_bus_message_is_method_error(m, nullptr) && sd_bus_message_enter_container(m, 'a', "{sv}") >= 0)
        while (sd_bus_message_enter_container(m, 'e', "sv") > 0)
        {
            const char *name { nullptr }, *text { nullptr };
            int r { sd_bus_message_read(m, "s", &name) };

            if (r >= 0 && std::strcmp(name, "HintAuto") == 0)
                r = sd_bus_message_read(m, "v", "b", &automatic);
            else if (r >= 0 && std::strcmp(name, "HintIgnore") == 0)
                r = sd_bus_message_read(m, "v", "b", &ignored);
            else if (r >= 0 && std::strcmp(name, "IdLabel") == 0)
            {
                if ((r = sd_bus_message_read(m, "v", "s", &text)) >= 0)
                    label = text;
            }
            else if (r >= 0)
                r = sd_bus_message_skip(m, "v");

            if (r < 0 || sd_bus_message_exit_container(m) < 0)
            {
                automatic = 0;
                break;
            }
        }

    if (automatic && !ignored)
        self.mount(call.path, label);

    self.finish(call);
    return 0;
}

void AutoMounter::mount(const std::string &path, const std::string &label) noexcept
{
    Call &call { newCall(path) };
    call.label = label;

    // Without asking for a password: it isn't needed in the active session
    if (sd_bus_call_method_async(m_bus->bus(), &call.slot, Service, path.c_str(), FilesystemInterface, "Mount",
                                 &OnMounted, &call, "a{sv}", 1, "auth.no_user_interaction", "b", 1) < 0)
        finish(call);
}

int AutoMounter::OnMounted(sd_bus_message *m, void *data, sd_bus_error *) noexcept
{
    Call &call { *static_cast<Call*>(data) };
    AutoMounter &self { *call.mounter };
    const char *mountPoint { "" };

    if (const sd_bus_error *error { sd_bus_message_get_error(m) })
    {
        // It was already, or something else is doing it: nothing to tell
        if (!sd_bus_error_has_name(error, "org.freedesktop.UDisks2.Error.AlreadyMounted"))
            Log(CZWarning, CZLN, "Can't mount {}: {} ({})", call.path, error->message ? error->message : "", error->name);

        // Not if it was disconnected meanwhile, the session isn't the active one…
        if (sd_bus_error_has_name(error, "org.freedesktop.UDisks2.Error.Failed") ||
            sd_bus_error_has_name(error, "org.freedesktop.UDisks2.Error.NotSupported"))
        {
            self.m_failures.emplace_back(call.label.empty() ? "The connected disk couldn’t be opened" : "The disk “" + call.label + "” couldn’t be opened");
            self.m_timer.start(0);
        }
    }
    else if (sd_bus_message_read(m, "s", &mountPoint) >= 0)
        Log(CZInfo, CZLN, "Mounted {} in {}", call.path, mountPoint);

    self.finish(call);
    return 0;
}

void AutoMounter::showFailure() noexcept
{
    if (m_dialog && m_dialog->mapped())
        return;

    m_dialog.reset();

    if (m_failures.empty())
        return;

    m_dialog = std::make_unique<MDialog>(m_failures.front(), "It may be damaged, or its format isn’t supported.");
    m_failures.erase(m_failures.begin());
    m_dialog->setIcon("error", AKTheme::SystemGray);
    m_dialog->addButton("OK", MDialog::Role::Default, [this]{
        m_timer.start(0);
        return true;
    });
    m_dialog->open();
    m_dialog->activate();
}
