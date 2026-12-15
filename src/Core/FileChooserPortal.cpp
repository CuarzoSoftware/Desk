#include <Core/FileChooserPortal.h>
#include <Core/Desk.h>
#include <Core/Log.h>
#include <CZ/Core/CZBus.h>
#include <cstring>

namespace fs = std::filesystem;
using namespace CZ;

static constexpr const char *PortalPath { "/org/freedesktop/portal/desktop" };
static constexpr const char *PortalInterface { "org.freedesktop.impl.portal.FileChooser" };
static constexpr const char *RequestInterface { "org.freedesktop.impl.portal.Request" };

enum Response : UInt32 { Success = 0, Cancelled = 1, Other = 2 };

/* ------------------------------------- Reading options ------------------------------------- */

// A byte array of a path (ay, NUL-terminated or not)
static int ReadPathBytes(sd_bus_message *m, fs::path &path) noexcept
{
    const void *data { nullptr };
    size_t size { 0 };
    const int r { sd_bus_message_read_array(m, 'y', &data, &size) };

    if (r < 0)
        return r;

    std::string bytes { static_cast<const char*>(data), size };

    while (!bytes.empty() && bytes.back() == '\0')
        bytes.pop_back();

    path = bytes;
    return r;
}

// (sa(us)): a filter's name and patterns
static int ReadFilter(sd_bus_message *m, FilePicker::Filter &filter) noexcept
{
    const char *name { nullptr };
    int r { sd_bus_message_enter_container(m, 'r', "sa(us)") };

    if (r <= 0)
        return r;

    if ((r = sd_bus_message_read(m, "s", &name)) < 0)
        return r;

    filter.name = name;

    if ((r = sd_bus_message_enter_container(m, 'a', "(us)")) < 0)
        return r;

    UInt32 type;
    const char *pattern;

    while ((r = sd_bus_message_read(m, "(us)", &type, &pattern)) > 0)
        filter.patterns.emplace_back(type, pattern);

    if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0)
        return r;

    if ((r = sd_bus_message_exit_container(m)) < 0)
        return r;

    return 1;
}

// (ssa(ss)s): a choice's id, label, values (id, label) and the one chosen
static int ReadChoice(sd_bus_message *m, FilePicker::Choice &choice) noexcept
{
    const char *id, *label, *value;
    int r { sd_bus_message_enter_container(m, 'r', "ssa(ss)s") };

    if (r <= 0)
        return r;

    if ((r = sd_bus_message_read(m, "ss", &id, &label)) < 0)
        return r;

    choice.id = id;
    choice.label = label;

    if ((r = sd_bus_message_enter_container(m, 'a', "(ss)")) < 0)
        return r;

    while ((r = sd_bus_message_read(m, "(ss)", &id, &label)) > 0)
        choice.values.emplace_back(id, label);

    if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0)
        return r;

    if ((r = sd_bus_message_read(m, "s", &value)) < 0)
        return r;

    choice.value = value;

    if ((r = sd_bus_message_exit_container(m)) < 0)
        return r;

    return 1;
}

// One option (a{sv} entry's value, entered): what's known is read, the rest skipped
static int ReadOption(sd_bus_message *m, const std::string &key, FilePicker::Options &options,
                      std::optional<FilePicker::Filter> &currentFilter) noexcept
{
    const auto enter = [m](const char *signature) {
        return sd_bus_message_enter_container(m, 'v', signature);
    };

    int r;

    if (key == "accept_label" || key == "current_name")
    {
        const char *text;

        if ((r = enter("s")) < 0 || (r = sd_bus_message_read(m, "s", &text)) < 0)
            return r;

        (key == "accept_label" ? options.acceptLabel : options.name) = text;
    }
    else if (key == "multiple" || key == "directory" || key == "modal")
    {
        int value;

        if ((r = enter("b")) < 0 || (r = sd_bus_message_read(m, "b", &value)) < 0)
            return r;

        if (key == "multiple")
            options.multiple = value;
        else if (key == "directory")
            options.directory = value;
        // modal: the picker is always kept over the app's window
    }
    else if (key == "filters")
    {
        if ((r = enter("a(sa(us))")) < 0 || (r = sd_bus_message_enter_container(m, 'a', "(sa(us))")) < 0)
            return r;

        while (true)
        {
            FilePicker::Filter filter;

            if ((r = ReadFilter(m, filter)) <= 0)
                break;

            options.filters.emplace_back(std::move(filter));
        }

        if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0)
            return r;
    }
    else if (key == "current_filter")
    {
        FilePicker::Filter filter;

        if ((r = enter("(sa(us))")) < 0 || (r = ReadFilter(m, filter)) < 0)
            return r;

        currentFilter = std::move(filter);
    }
    else if (key == "choices")
    {
        if ((r = enter("a(ssa(ss)s)")) < 0 || (r = sd_bus_message_enter_container(m, 'a', "(ssa(ss)s)")) < 0)
            return r;

        while (true)
        {
            FilePicker::Choice choice;

            if ((r = ReadChoice(m, choice)) <= 0)
                break;

            options.choices.emplace_back(std::move(choice));
        }

        if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0)
            return r;
    }
    else if (key == "current_folder")
    {
        if ((r = enter("ay")) < 0 || (r = ReadPathBytes(m, options.folder)) < 0)
            return r;
    }
    else if (key == "current_file")
    {
        // Saving over a file: its folder and its name
        fs::path file;

        if ((r = enter("ay")) < 0 || (r = ReadPathBytes(m, file)) < 0)
            return r;

        if (!file.empty())
        {
            options.folder = file.parent_path();
            options.name = file.filename().string();
        }
    }
    else if (key == "files")
    {
        if ((r = enter("aay")) < 0 || (r = sd_bus_message_enter_container(m, 'a', "ay")) < 0)
            return r;

        while ((r = sd_bus_message_at_end(m, false)) == 0)
        {
            fs::path file;

            if ((r = ReadPathBytes(m, file)) < 0)
                return r;

            options.files.emplace_back(file.filename().string());
        }

        if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0)
            return r;
    }
    else
        return sd_bus_message_skip(m, "v");

    return sd_bus_message_exit_container(m); // The variant
}

static int ReadOptions(sd_bus_message *m, FilePicker::Options &options) noexcept
{
    std::optional<FilePicker::Filter> currentFilter;
    int r { sd_bus_message_enter_container(m, 'a', "{sv}") };

    if (r < 0)
        return r;

    while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0)
    {
        const char *key;

        if ((r = sd_bus_message_read(m, "s", &key)) < 0 ||
            (r = ReadOption(m, key, options, currentFilter)) < 0 ||
            (r = sd_bus_message_exit_container(m)) < 0)
            return r;
    }

    if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0)
        return r;

    // The filter chosen at first: one of the list (same name and patterns), or the only one if
    // there's no list
    if (currentFilter)
    {
        for (size_t i = 0; i < options.filters.size(); i++)
            if (options.filters[i].name == currentFilter->name && options.filters[i].patterns == currentFilter->patterns)
                options.filter = i;

        if (options.filters.empty())
        {
            options.filters.emplace_back(std::move(*currentFilter));
            options.filter = 0;
            options.filterPopUp = false;
        }
    }

    return 1;
}

/* ----------------------------------------- Replying ----------------------------------------- */

static std::string URIFor(const fs::path &path) noexcept
{
    std::string uri { Desk::URIList({ path }) };

    while (!uri.empty() && (uri.back() == '\n' || uri.back() == '\r'))
        uri.pop_back();

    return uri;
}

static int AppendFilter(sd_bus_message *m, const FilePicker::Filter &filter) noexcept
{
    int r { sd_bus_message_open_container(m, 'r', "sa(us)") };

    if (r >= 0) r = sd_bus_message_append(m, "s", filter.name.c_str());
    if (r >= 0) r = sd_bus_message_open_container(m, 'a', "(us)");

    for (const auto &[type, pattern] : filter.patterns)
        if (r >= 0)
            r = sd_bus_message_append(m, "(us)", type, pattern.c_str());

    if (r >= 0) r = sd_bus_message_close_container(m);
    if (r >= 0) r = sd_bus_message_close_container(m);
    return r;
}

// a{sv}: uris, choices, current_filter
static int AppendResults(sd_bus_message *m, const FilePicker::Options &options, const FilePicker::Result *result) noexcept
{
    int r { sd_bus_message_open_container(m, 'a', "{sv}") };

    if (r < 0 || !result)
        return r < 0 ? r : sd_bus_message_close_container(m);

    // uris
    if (r >= 0) r = sd_bus_message_open_container(m, 'e', "sv");
    if (r >= 0) r = sd_bus_message_append(m, "s", "uris");
    if (r >= 0) r = sd_bus_message_open_container(m, 'v', "as");
    if (r >= 0) r = sd_bus_message_open_container(m, 'a', "s");

    for (const auto &file : result->files)
        if (r >= 0)
            r = sd_bus_message_append(m, "s", URIFor(file).c_str());

    if (r >= 0) r = sd_bus_message_close_container(m);
    if (r >= 0) r = sd_bus_message_close_container(m);
    if (r >= 0) r = sd_bus_message_close_container(m);

    // choices
    if (!result->choices.empty())
    {
        if (r >= 0) r = sd_bus_message_open_container(m, 'e', "sv");
        if (r >= 0) r = sd_bus_message_append(m, "s", "choices");
        if (r >= 0) r = sd_bus_message_open_container(m, 'v', "a(ss)");
        if (r >= 0) r = sd_bus_message_open_container(m, 'a', "(ss)");

        for (const auto &choice : result->choices)
            if (r >= 0)
                r = sd_bus_message_append(m, "(ss)", choice.id.c_str(), choice.value.c_str());

        if (r >= 0) r = sd_bus_message_close_container(m);
        if (r >= 0) r = sd_bus_message_close_container(m);
        if (r >= 0) r = sd_bus_message_close_container(m);
    }

    // current_filter
    if (result->filter && *result->filter < options.filters.size())
    {
        if (r >= 0) r = sd_bus_message_open_container(m, 'e', "sv");
        if (r >= 0) r = sd_bus_message_append(m, "s", "current_filter");
        if (r >= 0) r = sd_bus_message_open_container(m, 'v', "(sa(us))");
        if (r >= 0) r = AppendFilter(m, options.filters[*result->filter]);
        if (r >= 0) r = sd_bus_message_close_container(m);
        if (r >= 0) r = sd_bus_message_close_container(m);
    }

    if (r >= 0) r = sd_bus_message_close_container(m);
    return r;
}

/* ------------------------------------------ Portal ------------------------------------------ */

FileChooserPortal::FileChooserPortal(std::shared_ptr<CZBus> bus) noexcept : m_bus(std::move(bus))
{
    m_cleanupTimer.setCallback([this](CZTimer*){
        std::erase_if(m_requests, [](const auto &request){ return request->done; });
    });

    static const sd_bus_vtable vtable[]
    {
        SD_BUS_VTABLE_START(0),
        SD_BUS_METHOD("OpenFile", "osssa{sv}", "ua{sv}", OpenFileMethod, SD_BUS_VTABLE_UNPRIVILEGED),
        SD_BUS_METHOD("SaveFile", "osssa{sv}", "ua{sv}", SaveFileMethod, SD_BUS_VTABLE_UNPRIVILEGED),
        SD_BUS_METHOD("SaveFiles", "osssa{sv}", "ua{sv}", SaveFilesMethod, SD_BUS_VTABLE_UNPRIVILEGED),
        SD_BUS_VTABLE_END
    };

    int r { sd_bus_add_object_vtable(m_bus->bus(), &m_slot, PortalPath, PortalInterface, vtable, this) };

    if (r >= 0)
        r = sd_bus_request_name(m_bus->bus(), DESK_PORTAL_BUS_NAME, 0);

    if (r < 0)
        Log(CZWarning, CZLN, "Can't serve the file chooser portal ({}): {}", DESK_PORTAL_BUS_NAME, strerror(-r));
}

FileChooserPortal::~FileChooserPortal() noexcept
{
    // Apps waiting get an answer
    for (auto &request : m_requests)
        if (!request->done)
            finish(*request, Other, nullptr);

    m_requests.clear();
    sd_bus_slot_unref(m_slot);
}

int FileChooserPortal::OpenFileMethod(sd_bus_message *m, void *data, sd_bus_error *)
{
    return static_cast<FileChooserPortal*>(data)->show(m, FilePicker::Kind::Open);
}

int FileChooserPortal::SaveFileMethod(sd_bus_message *m, void *data, sd_bus_error *)
{
    return static_cast<FileChooserPortal*>(data)->show(m, FilePicker::Kind::Save);
}

int FileChooserPortal::SaveFilesMethod(sd_bus_message *m, void *data, sd_bus_error *)
{
    return static_cast<FileChooserPortal*>(data)->show(m, FilePicker::Kind::SaveFiles);
}

int FileChooserPortal::CloseMethod(sd_bus_message *m, void *data, sd_bus_error *)
{
    auto &request { *static_cast<Request*>(data) };
    Log(CZInfo, CZLN, "File chooser request closed by {}", request.appId);

    // Replied (cancelled) by the picker's callback
    if (!request.done && request.picker)
        request.picker->cancel();

    return sd_bus_reply_method_return(m, "");
}

int FileChooserPortal::show(sd_bus_message *m, FilePicker::Kind kind) noexcept
{
    const char *handle, *appId, *parent, *title;
    int r { sd_bus_message_read(m, "osss", &handle, &appId, &parent, &title) };
    FilePicker::Options options;
    options.kind = kind;

    if (r >= 0)
        r = ReadOptions(m, options);

    if (r < 0)
    {
        Log(CZError, CZLN, "Invalid file chooser request: {}", strerror(-r));
        return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_INVALID_ARGS, "Invalid arguments: %s", strerror(-r));
    }

    options.title = title;

    // Where this app's last picker ended (unless it asks for a folder)
    if (options.folder.empty())
        if (const auto it { m_lastFolders.find(appId) }; it != m_lastFolders.end())
            options.folder = it->second;

    Log(CZInfo, CZLN, "File chooser for {} ({}, parent: {})", appId[0] ? appId : "an app",
        kind == FilePicker::Kind::Open ? (options.directory ? "choose folder" : "open") :
        kind == FilePicker::Kind::Save ? "save" : "save files", parent);

    auto &request { *m_requests.emplace_back(std::make_unique<Request>()) };
    request.portal = this;
    request.handle = handle;
    request.appId = appId;
    request.call = sd_bus_message_ref(m);

    static const sd_bus_vtable requestVTable[]
    {
        SD_BUS_VTABLE_START(0),
        SD_BUS_METHOD("Close", "", "", CloseMethod, SD_BUS_VTABLE_UNPRIVILEGED),
        SD_BUS_VTABLE_END
    };

    r = sd_bus_add_object_vtable(m_bus->bus(), &request.slot, handle, RequestInterface, requestVTable, &request);

    if (r < 0)
        Log(CZWarning, CZLN, "Can't export the request {}: {}", handle, strerror(-r));

    Request *raw { &request };
    request.picker = std::make_unique<FilePicker>(std::move(options), [this, raw](std::optional<FilePicker::Result> result){
        // Its last folder: where the next one of the app starts
        if (raw->picker)
            m_lastFolders[raw->appId] = raw->picker->folder();

        finish(*raw, result ? Success : Cancelled, result ? &*result : nullptr);
    });

    // Over the app's window (an exported xdg-foreign handle)
    if (const std::string_view p { parent }; p.starts_with("wayland:"))
        request.picker->setForeignParent(std::string(p.substr(8)));

    // The app's dialog (like an Open panel on macOS): the dock counts it as the app's window and
    // Crystals shows the app's menus while it's active (even if the app has no window yet)
    if (appId[0])
        request.picker->setAppId(appId);

    request.picker->setMapped(true);
    request.picker->focusInitial();
    request.picker->activate();

    return 1; // Replied once done (see finish())
}

void FileChooserPortal::finish(Request &request, UInt32 response, const FilePicker::Result *result) noexcept
{
    if (request.done)
        return;

    request.done = true;
    sd_bus_message *reply { nullptr };
    int r { sd_bus_message_new_method_return(request.call, &reply) };

    if (r >= 0)
        r = sd_bus_message_append(reply, "u", response);

    if (r >= 0)
        r = AppendResults(reply, request.picker->options(), result);

    if (r >= 0)
        r = sd_bus_send(m_bus->bus(), reply, nullptr);

    if (r < 0)
        Log(CZError, CZLN, "Can't reply to the file chooser request {}: {}", request.handle, strerror(-r));

    sd_bus_message_unref(reply);
    sd_bus_message_unref(request.call);
    request.call = nullptr;
    request.slot = sd_bus_slot_unref(request.slot);

    // Not from the picker's own handlers
    m_cleanupTimer.start(0);
}
