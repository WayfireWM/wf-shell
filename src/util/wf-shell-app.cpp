#include "wf-shell-app.hpp"
#include <glibmm/main.h>
#include <sys/inotify.h>
#include <gdk/wayland/gdkwayland.h>
#include <gio/gio.h>
#include <iostream>
#include <filesystem>
#include <memory>
#include <wayfire/config/file.hpp>
#include <wf-option-wrap.hpp>
#include <gtk-utils.hpp>
#include "version.h"

#include <unistd.h>

std::string WayfireShellApp::get_config_file()
{
    if (cmdline_config.has_value())
    {
        return cmdline_config.value();
    }

    std::string config_dir;

    char *config_home = getenv("XDG_CONFIG_HOME");
    if (config_home == NULL)
    {
        config_dir = std::string(getenv("HOME")) + "/.config";
    } else
    {
        config_dir = std::string(config_home);
    }

    return config_dir + "/wf-shell.ini";
}

std::string WayfireShellApp::get_css_config_dir()
{
    if (cmdline_css.has_value())
    {
        return cmdline_config.value();
    }

    std::string config_dir;

    char *config_home = getenv("XDG_CONFIG_HOME");
    if (config_home == NULL)
    {
        config_dir = std::string(getenv("HOME")) + "/.config";
    } else
    {
        config_dir = std::string(config_home);
    }

    auto css_directory = config_dir + "/wf-shell/css/";
    /* Ensure it exists */
    std::filesystem::create_directories(css_directory);

    return css_directory;
}

void WayfireShellApp::on_css_reload()
{
    clear_css_rules();
    /* Add our defaults */
    add_css_file((std::string)RESOURCEDIR + "/css/default.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    /* Add user directory */
    std::string ext(".css");
    for (auto & p : std::filesystem::directory_iterator(get_css_config_dir()))
    {
        if (p.path().extension() == ext)
        {
            add_css_file(p.path().string(), GTK_STYLE_PROVIDER_PRIORITY_USER);
        }
    }

    /* Add one user file */
    auto custom_css_config = WfOption<std::string>{"panel/css_path"};
    std::string custom_css = custom_css_config;
    if (custom_css != "")
    {
        add_css_file(custom_css, GTK_STYLE_PROVIDER_PRIORITY_USER);
    }
}

void WayfireShellApp::clear_css_rules()
{
    auto display = Gdk::Display::get_default();
    for (auto css_provider : css_rules)
    {
        Gtk::StyleContext::remove_provider_for_display(display, css_provider);
    }

    css_rules.clear();
}

void WayfireShellApp::add_css_file(std::string file, int priority)
{
    auto display = Gdk::Display::get_default();
    if (file != "")
    {
        auto css_provider = load_css_from_path(file);
        if (css_provider)
        {
            Gtk::StyleContext::add_provider_for_display(
                display, css_provider, GTK_STYLE_PROVIDER_PRIORITY_USER);
            css_rules.push_back(css_provider);
        }
    }
}

bool WayfireShellApp::parse_cfgfile(const Glib::ustring & option_name,
    const Glib::ustring & value, bool has_value)
{
    std::cout << "%%%%%%%%%%%%%%%%%%%%%%%" << std::endl;
    std::cout << "Using custom config file " << value << std::endl;
    cmdline_config = value;
    return true;
}

bool WayfireShellApp::parse_cssfile(const Glib::ustring & option_name,
    const Glib::ustring & value, bool has_value)
{
    std::cout << "Using custom css directory " << value << std::endl;
    cmdline_css = value;
    return true;
}

#define INOT_BUF_SIZE (1024 * sizeof(inotify_event))
char buf[INOT_BUF_SIZE];

static void do_reload_css(WayfireShellApp *app)
{
    app->on_css_reload();
}

/* Reload configuration file */
static void do_reload_config(WayfireShellApp *app)
{
    wf::config::load_configuration_options_from_file(
        app->config, app->get_config_file());
    app->on_config_reload();
}

/* Handle configuration directory events */
static bool handle_inotify_event(WayfireShellApp *app,
    const std::string& filename, Glib::IOCondition cond)
{
    alignas(inotify_event) char events[INOT_BUF_SIZE];
    const auto length = read(app->inotify_fd, events, sizeof(events));

    bool reload = false;

    for (ssize_t offset = 0; offset < length;)
    {
        const auto *event =
            reinterpret_cast<const inotify_event*>(events + offset);

        if (event->mask & IN_Q_OVERFLOW)
        {
            reload = true;
        }

        if (event->len &&
            (event->mask & (IN_CLOSE_WRITE | IN_MOVED_TO)) &&
            (filename == event->name))
        {
            reload = true;
        }

        offset += sizeof(inotify_event) + event->len;
    }

    if (reload)
    {
        do_reload_config(app);
    }

    return true;
}

static bool handle_css_inotify_event(WayfireShellApp *app, Glib::IOCondition cond)
{
    /* read, but don't use */
    read(app->inotify_css_fd, buf, INOT_BUF_SIZE);
    do_reload_css(app);

    return true;
}

static void registry_add_object(void *data, struct wl_registry *registry,
    uint32_t name, const char *interface, uint32_t version)
{
    auto app = static_cast<WayfireShellApp*>(data);
    if (strcmp(interface, zwf_shell_manager_v2_interface.name) == 0)
    {
        app->wf_shell_manager = (zwf_shell_manager_v2*)wl_registry_bind(registry, name,
            &zwf_shell_manager_v2_interface, std::min(version, 2u));
    }
}

static void registry_remove_object(void *data, struct wl_registry *registry,
    uint32_t name)
{}

static struct wl_registry_listener registry_listener =
{
    &registry_add_object,
    &registry_remove_object
};

void WayfireShellApp::on_activate()
{
    if (activated)
    {
        return;
    }

    activated = true;
    app->hold();

    // load wf-shell if available
    auto gdk_display = gdk_display_get_default();
    auto wl_display  = gdk_wayland_display_get_wl_display(gdk_display);
    if (!wl_display)
    {
        std::cerr << "Failed to connect to wayland display!" <<
            " Are you sure you are running a wayland compositor?" << std::endl;
        std::exit(-1);
    }

    wl_registry *registry = wl_display_get_registry(wl_display);
    wl_registry_add_listener(registry, &registry_listener, this);
    wl_display_roundtrip(wl_display);

    std::vector<std::string> xmldirs(1, METADATA_DIR);

    // setup config
    this->config = wf::config::build_configuration(
        xmldirs, SYSCONF_DIR "/wayfire/wf-shell-defaults.ini",
        get_config_file());

    inotify_fd = inotify_init();
    do_reload_config(this);
    inotify_css_fd = inotify_init();
    do_reload_css(this);

    auto config_path = std::filesystem::path(get_config_file());

    // Follow symbolic links to monitor the actual configuration file.
    std::error_code ec;
    const auto resolved_path =
        std::filesystem::canonical(config_path, ec);

    if (!ec)
    {
        config_path = resolved_path;
    }

    auto config_dir = config_path.parent_path();
    if (config_dir.empty())
    {
        config_dir = ".";
    }

    const auto config_name = config_path.filename().string();

    const int config_watch = inotify_add_watch(inotify_fd,
        config_dir.c_str(), IN_CLOSE_WRITE | IN_MOVED_TO);
    inotify_add_watch(inotify_css_fd,
        get_css_config_dir().c_str(),
        IN_CREATE | IN_MODIFY | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_DELETE);
    if (config_watch >= 0)
    {
        Glib::signal_io().connect(
            [this, config_name] (Glib::IOCondition cond)
        {
            return handle_inotify_event(this, config_name, cond);
        },
            inotify_fd, Glib::IOCondition::IO_IN | Glib::IOCondition::IO_HUP);
    } else
    {
        std::cerr << "Failed to monitor configuration directory: " <<
            config_dir << std::endl;
    }

    Glib::signal_io().connect(
        sigc::bind<0>(&handle_css_inotify_event, this),
        inotify_css_fd, Glib::IOCondition::IO_IN | Glib::IOCondition::IO_HUP);

    if (!alternative_monitors)
    {
        // Hook up monitor tracking
        auto display = Gdk::Display::get_default();
        auto monitor_list = display->get_monitors();
        monitor_list->signal_items_changed().connect(sigc::mem_fun(*this,
            &WayfireShellApp::output_list_updated));

        // initial monitors
        int num_monitors = monitor_list->get_n_items();
        for (int i = 0; i < num_monitors; i++)
        {
            auto monitor = std::dynamic_pointer_cast<Gdk::Monitor>(monitor_list->get_object(i));
            add_output(monitor);
        }
    }
}

bool WayfireShellApp::sanity_check_outputs()
{
    auto display = Gdk::Display::get_default();
    auto monitor_list = display->get_monitors();

    for (guint count = 0; count < monitor_list->get_n_items(); count++)
    {
        auto monitor = std::dynamic_pointer_cast<Gdk::Monitor>(monitor_list->get_object(count));
        std::string output_name = monitor->get_connector();
        if (output_name.empty())
        {
            return false;
        }
    }

    return true;
}

void WayfireShellApp::output_list_updated(const int pos, const int rem, const int add)
{
    /* XXX: Workaround bug that causes a new output to have
     * no name. We use the name for various reasons so we need
     * it to be valid when signaling new output to the apps.
     * We set a timer for 100ms, then print a warning if the
     * timeout fired.
     *
     * Moved up here because context-looping as before would cause a crash
     * on quick plug/unplug
     */
    debounce_monitor_hotplug.disconnect();

    if (!sanity_check_outputs())
    {
        debounce_monitor_hotplug = Glib::signal_idle().connect([=] ()
        {
            output_list_updated(0, 0, 0);
            return G_SOURCE_REMOVE;
        });
        return;
    }

    /* XXX: End workaround*/

    auto display = Gdk::Display::get_default();
    auto monitor_list = display->get_monitors();

    for (guint count = 0; count < monitor_list->get_n_items(); count++)
    {
        auto monitor = std::dynamic_pointer_cast<Gdk::Monitor>(monitor_list->get_object(count));

        std::string output_name = monitor->get_connector();
        if (monitor->get_connector() == live_preview_output_name)
        {
            live_preview_output = gdk_wayland_monitor_get_wl_output(monitor->gobj());
            monitor->signal_invalidate().connect([=]
            {
                live_preview_output = nullptr;
            });
            continue;
        }

        add_output(monitor);
    }
}

void WayfireShellApp::add_output(GMonitor monitor)
{
    auto it = std::find_if(monitors.begin(), monitors.end(),
        [monitor] (auto& output) { return output->monitor == monitor; });

    if (it != monitors.end())
    {
        // We have an entry for this output
        return;
    }

    // Remove self when unplugged
    monitor->signal_invalidate().connect([=]
    {
        rem_output(monitor);
        monitor_list_changed.emit();
    });
    // Add to list
    monitors.push_back(
        std::make_unique<WayfireOutput>(monitor, this->wf_shell_manager));
    handle_new_output(monitors.back().get());
    monitor_list_changed.emit();
}

void WayfireShellApp::rem_output(GMonitor monitor)
{
    auto it = std::find_if(monitors.begin(), monitors.end(),
        [monitor] (auto& output) { return output->monitor == monitor; });

    handle_output_removed(it->get());
    if (it != monitors.end())
    {
        monitors.erase(it);
    } else
    {
        std::cerr << "rem_output didn't find monitor" << std::endl;
    }
}

Gio::Application::Flags WayfireShellApp::get_extra_application_flags()
{
    return Gio::Application::Flags::NONE;
}

std::vector<std::unique_ptr<WayfireOutput>>*WayfireShellApp::get_wayfire_outputs()
{
    return &monitors;
}

WayfireShellApp::WayfireShellApp()
{
    live_preview_output = nullptr;
    live_preview_output_name = "live-preview";
}

void WayfireShellApp::init_app()
{
    app = Gtk::Application::create(
        this->get_application_name(), Gio::Application::Flags::NONE | this->get_extra_application_flags());
    app->signal_activate().connect(
        sigc::mem_fun(*this, &WayfireShellApp::on_activate));
    app->add_main_option_entry(
        sigc::mem_fun(*this, &WayfireShellApp::parse_cfgfile),
        "config", 'c', "config file to use", "file");
    app->add_main_option_entry(
        sigc::mem_fun(*this, &WayfireShellApp::parse_cssfile),
        "css", 's', "css style directory to use", "directory");
    this->command_line();
    // Activate app after parsing command line
    app->signal_command_line().connect_notify([=] (auto&)
    {
        app->activate();
    });
}

WayfireShellApp::~WayfireShellApp()
{
    debounce_monitor_hotplug.disconnect();
}

std::unique_ptr<WayfireShellApp> WayfireShellApp::instance;
WayfireShellApp& WayfireShellApp::get()
{
    return *instance;
}

void WayfireShellApp::run(int argc, char **argv)
{
    for (int i = 1; i < argc; ++i)
    {
        std::string arg = argv[i];
        if ((arg == "-v") || (arg == "--version"))
        {
            std::cout << WF_SHELL_VERSION_STRING << std::endl;
            return; // Terminate early
        }
    }

    app->run(argc, argv);
}

/* -------------------------- WayfireOutput --------------------------------- */
WayfireOutput::WayfireOutput(const GMonitor& monitor,
    zwf_shell_manager_v2 *zwf_manager)
{
    this->monitor = monitor;
    this->wo = gdk_wayland_monitor_get_wl_output(monitor->gobj());

    if (zwf_manager)
    {
        this->output =
            zwf_shell_manager_v2_get_wf_output(zwf_manager, this->wo);
    } else
    {
        this->output = nullptr;
    }
}

WayfireOutput::~WayfireOutput()
{
    if (this->output)
    {
        zwf_output_v2_destroy(this->output);
    }
}

sigc::signal<void()> WayfireOutput::toggle_menu_signal()
{
    return m_toggle_menu_signal;
}
