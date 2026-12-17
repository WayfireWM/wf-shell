#include <cstdlib>
#include <iostream>
#include <fcntl.h>
#include <xf86drm.h>
#include <gtk4-layer-shell.h>
#include <gdk/wayland/gdkwayland.h>
#include "ext-foreign-toplevel-list-v1-client-protocol.h"
#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"
#include "linux-dmabuf-unstable-v1-client-protocol.h"
#include <wayland-client-protocol.h>

#include "stream-chooser.hpp"
#include "gtkmm/enums.h"
#include "mainlayout.hpp"
#include "outputwidget.hpp"
#include "toplevelwidget.hpp"
#include "version.h"

// Internal flags for the allowed source types.
enum : unsigned int
{
    SOURCE_MONITOR = 1,
    SOURCE_WINDOW  = 2,
};

static unsigned int get_source_types()
{
    const auto types = Glib::getenv("XDPW_SOURCE_TYPES");
    if (types == "monitor")
    {
        return SOURCE_MONITOR;
    } else if (types == "window")
    {
        return SOURCE_WINDOW;
    } else if (types.empty() || (types == "monitor,window") || (types == "window,monitor"))
    {
        return SOURCE_MONITOR | SOURCE_WINDOW;
    }

    std::cerr << "Invalid XDPW_SOURCE_TYPES: " << types << std::endl;
    exit(EXIT_FAILURE);
}

/* Static callbacks for toplevel list object */
static void handle_toplevel(void *data,
    struct ext_foreign_toplevel_list_v1 *list,
    struct ext_foreign_toplevel_handle_v1 *toplevel)
{
    WayfireStreamChooserApp::getInstance().add_toplevel(toplevel);
}

static void handle_finished(void *data,
    struct ext_foreign_toplevel_list_v1 *list)
{
    ext_foreign_toplevel_list_v1_stop(list);
    ext_foreign_toplevel_list_v1_destroy(list);
}

ext_foreign_toplevel_list_v1_listener toplevel_list_v1_impl = {
    .toplevel = handle_toplevel,
    .finished = handle_finished,
};

static void dmabuf_feedback_done(void*, struct zwp_linux_dmabuf_feedback_v1 *feedback)
{
    zwp_linux_dmabuf_feedback_v1_destroy(feedback);
}

static void dmabuf_feedback_format_table(void*, struct zwp_linux_dmabuf_feedback_v1*,
    int32_t fd, uint32_t)
{
    close(fd);
}

static void dmabuf_feedback_main_device(void *data, struct zwp_linux_dmabuf_feedback_v1*,
    struct wl_array *device)
{
    auto instance = (WayfireStreamChooserApp*)data;
    dev_t dev_id;
    memcpy(&dev_id, device->data, device->size);

    drmDevice *dev = NULL;
    if (drmGetDeviceFromDevId(dev_id, 0, &dev) != 0)
    {
        perror("failed to get DRM device from dev id");
        return;
    }

    if (dev->available_nodes & (1 << DRM_NODE_RENDER))
    {
        instance->drm_device_name = dev->nodes[DRM_NODE_RENDER];
    } else if (dev->available_nodes & (1 << DRM_NODE_PRIMARY))
    {
        instance->drm_device_name = dev->nodes[DRM_NODE_PRIMARY];
    }

    drmFreeDevice(&dev);

    instance->drm_fd = open(instance->drm_device_name.c_str(), O_RDWR);
    if (instance->drm_fd < 0)
    {
        perror("failed to open drm device");
        exit(EXIT_FAILURE);
    }

    instance->gbm_device_ptr = gbm_create_device(instance->drm_fd);
    if (instance->gbm_device_ptr == NULL)
    {
        perror("failed to create gbm device");
        exit(EXIT_FAILURE);
    }
}

static void dmabuf_feedback_tranche_done(void*, struct zwp_linux_dmabuf_feedback_v1*)
{}

static void dmabuf_feedback_tranche_target_device(void*, struct zwp_linux_dmabuf_feedback_v1*,
    struct wl_array*)
{}

static void dmabuf_feedback_tranche_formats(void*, struct zwp_linux_dmabuf_feedback_v1*,
    struct wl_array*)
{}

static void dmabuf_feedback_tranche_flags(void*, struct zwp_linux_dmabuf_feedback_v1*,
    uint32_t)
{}

static const struct zwp_linux_dmabuf_feedback_v1_listener dmabuf_feedback_listener = {
    .done = dmabuf_feedback_done,
    .format_table = dmabuf_feedback_format_table,
    .main_device  = dmabuf_feedback_main_device,
    .tranche_done = dmabuf_feedback_tranche_done,
    .tranche_target_device = dmabuf_feedback_tranche_target_device,
    .tranche_formats = dmabuf_feedback_tranche_formats,
    .tranche_flags   = dmabuf_feedback_tranche_flags,
};

/* Static callbacks for wayland registry */
static void registry_add_object(void *data, wl_registry *registry, uint32_t name,
    const char *interface, uint32_t version)
{
    const auto source_types = get_source_types();
    if ((source_types & SOURCE_WINDOW) &&
        (strcmp(interface, ext_foreign_toplevel_list_v1_interface.name) == 0))
    {
        auto list = (ext_foreign_toplevel_list_v1*)
            wl_registry_bind(registry, name,
            &ext_foreign_toplevel_list_v1_interface,
            version);
        WayfireStreamChooserApp::getInstance().has_foreign_toplevel_list = true;
        WayfireStreamChooserApp::getInstance().set_toplevel_list(list);
        ext_foreign_toplevel_list_v1_add_listener(list,
            &toplevel_list_v1_impl, NULL);
    } else if (strcmp(interface, ext_image_copy_capture_manager_v1_interface.name) == 0)
    {
        auto manager = (ext_image_copy_capture_manager_v1*)wl_registry_bind(registry, name,
            &ext_image_copy_capture_manager_v1_interface, version);
        WayfireStreamChooserApp::getInstance().has_image_copy_capture = true;
        WayfireStreamChooserApp::getInstance().set_copy_capture_manager(manager);
    } else if ((source_types & SOURCE_WINDOW) &&
               (strcmp(interface, ext_foreign_toplevel_image_capture_source_manager_v1_interface.name) == 0))
    {
        auto toplevel_capture_manager =
            (ext_foreign_toplevel_image_capture_source_manager_v1*)wl_registry_bind(registry, name,
                &ext_foreign_toplevel_image_capture_source_manager_v1_interface, version);
        WayfireStreamChooserApp::getInstance().has_image_capture_source = true;
        WayfireStreamChooserApp::getInstance().set_toplevel_capture_manager(toplevel_capture_manager);
    } else if ((source_types & SOURCE_MONITOR) &&
               (strcmp(interface, ext_output_image_capture_source_manager_v1_interface.name) == 0))
    {
        auto output_capture_manager =
            (ext_output_image_capture_source_manager_v1*)wl_registry_bind(registry, name,
                &ext_output_image_capture_source_manager_v1_interface,
                version);
        WayfireStreamChooserApp::getInstance().set_output_capture_manager(output_capture_manager);
    } else if (strcmp(interface, zwp_linux_dmabuf_v1_interface.name) == 0)
    {
        auto dmabuf = (zwp_linux_dmabuf_v1*)wl_registry_bind(registry, name,
            &zwp_linux_dmabuf_v1_interface, version);
        if (dmabuf)
        {
            struct zwp_linux_dmabuf_feedback_v1 *feedback =
                zwp_linux_dmabuf_v1_get_default_feedback(dmabuf);
            zwp_linux_dmabuf_feedback_v1_add_listener(feedback, &dmabuf_feedback_listener, data);
        }

        WayfireStreamChooserApp::getInstance().set_linux_dmabuf(dmabuf);
    }
}

static void registry_remove_object(void *data, struct wl_registry *registry, uint32_t name)
{}

static struct wl_registry_listener registry_listener =
{
    &registry_add_object,
    &registry_remove_object
};

WayfireStreamChooserApp::WayfireStreamChooserApp() : Gtk::Application("org.wayfire.screen-chooser",
        Gio::Application::Flags::NONE)
{
    signal_activate().connect(sigc::mem_fun(*this, &WayfireStreamChooserApp::activate));
}

void WayfireStreamChooserApp::activate()
{
    const auto source_types = get_source_types();
    auto typing_gesture     = Gtk::EventControllerKey::create();
    typing_gesture->signal_key_pressed().connect([=] (guint keyval, guint keycode,
                                                      Gdk::ModifierType state)
    {
        if (keyval == GDK_KEY_Escape)
        {
            exit(0);
        }

        return false;
    }, false);
    window.add_controller(typing_gesture);

    window.add_css_class("stream-chooser");
    window.set_size_request(300, 300);
    add_window(window);
    window.set_child(main);
    layout = std::make_shared<MainLayout>();
    window.set_layout_manager(layout);
    main.add_css_class("main-chooser");
    main.set_valign(Gtk::Align::FILL);
    main.set_halign(Gtk::Align::FILL);
    main.append(header);
    main.append(notebook);
    main.append(buttons);
    auto window_display = window.get_display();
    auto css_provider   = Gtk::CssProvider::create();
    css_provider->load_from_data(
        "window.stream-chooser { background-color: rgba(0, 0, 0, 0.5); } \
         .main-chooser { background-color: unset; } \
         .toplevel-background { color: #FFF; background-color: #333E; } \
         flowboxchild:selected { background-color: rgba(0,0,0,0.5); background-image: none; border-radius: 25px; }");
    Gtk::StyleContext::add_provider_for_display(window_display,
        css_provider, GTK_STYLE_PROVIDER_PRIORITY_USER);

    scroll_window.set_child(window_list);
    scroll_screen.set_child(screen_list);

    window_list.set_max_children_per_line(3);
    screen_list.set_max_children_per_line(3);

    scroll_window.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    scroll_screen.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);

    window_list.set_homogeneous(true);
    screen_list.set_homogeneous(true);

    window_list.set_halign(Gtk::Align::FILL);
    window_list.set_valign(Gtk::Align::START);
    screen_list.set_halign(Gtk::Align::FILL);
    screen_list.set_valign(Gtk::Align::START);

    notebook.set_expand(true);
    if (source_types & SOURCE_WINDOW)
    {
        notebook.append_page(scroll_window, window_label);
    }

    if (source_types & SOURCE_MONITOR)
    {
        notebook.append_page(scroll_screen, screen_label);
    }

    auto notebook_children = notebook.get_children();
    if (notebook_children.size() > 1)
    {
        notebook_children[1]->add_css_class("toplevel-background");
    }

    main.set_orientation(Gtk::Orientation::VERTICAL);

    buttons.set_hexpand(true);
    buttons.append(cancel);
    cancel.set_halign(Gtk::Align::START);
    buttons.append(done);
    done.set_halign(Gtk::Align::END);

    window_label.set_label("Window");
    screen_label.set_label("Screen");
    header.set_label("Choose a view to share");
    header.add_css_class("toplevel-background");

    cancel.set_label("Cancel");
    done.set_label("Done");
    buttons.set_homogeneous(true);

    done.signal_clicked().connect([this] ()
    {
        auto current_page = notebook.get_nth_page(notebook.get_current_page());
        if (current_page == &scroll_window)
        {
            auto children = window_list.get_selected_children();
            if (children.size() == 1)
            {
                WayfireChooserTopLevel *cast_child = (WayfireChooserTopLevel*)(children[0]->get_child());
                cast_child->print();
            }
        } else if (current_page == &scroll_screen)
        {
            auto children = screen_list.get_selected_children();
            if (children.size() == 1)
            {
                WayfireChooserOutput *cast_child = (WayfireChooserOutput*)(children[0]->get_child());
                cast_child->print();
            }
        }

        /* TODO Consider an error to let user know the selection was invalid */
        exit(0);
    });

    cancel.signal_clicked().connect([] ()
    {
        exit(0);
    });

    /* Attempt to get Window list */
    auto gdk_display = gdk_display_get_default();
    auto display     = gdk_wayland_display_get_wl_display(gdk_display);

    this->display = display;

    wl_registry *registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registry_listener, this);
    this->registry = registry;
    wl_display_roundtrip(display);
    wl_registry_destroy(registry);

    if (!has_image_copy_capture)
    {
        std::cerr << "Compositor has not advertised ext-image-copy-capture-v1" << std::endl;
    }

    if ((source_types & SOURCE_WINDOW) && !has_foreign_toplevel_list)
    {
        std::cerr << "Compositor has not advertised ext-foreign-toplevel-list-v1" << std::endl;
    }

    if ((source_types & SOURCE_WINDOW) && !has_image_capture_source)
    {
        std::cerr << "Compositor has not advertised ext-image-capture-source-v1" << std::endl;
    }

    if ((source_types & SOURCE_WINDOW) && toplevels.empty())
    {
        window_label.set_sensitive(false);
        window_label.set_tooltip_text("This compositor does not currently support sharing individual windows");
    }

    if ((source_types & SOURCE_MONITOR) && toplevels.empty())
    {
        notebook.set_current_page(notebook.page_num(scroll_screen));
    }

    if (source_types & SOURCE_MONITOR)
    {
        /* Get output list */
        auto gtkdisplay = Gdk::Display::get_default();
        auto monitors   = gtkdisplay->get_monitors();
        monitors->signal_items_changed().connect(
            [this] (const int pos, const int rem, const int add)
        {
            auto display     = Gdk::Display::get_default();
            auto monitors    = display->get_monitors();
            int num_monitors = monitors->get_n_items();
            for (int i = 0; i < num_monitors; i++)
            {
                auto obj = std::dynamic_pointer_cast<Gdk::Monitor>(monitors->get_object(i));
                add_output(obj);
            }
        });

        // Initial monitors
        int num_monitors = monitors->get_n_items();
        for (int i = 0; i < num_monitors; i++)
        {
            auto obj = std::dynamic_pointer_cast<Gdk::Monitor>(monitors->get_object(i));
            add_output(obj);
        }
    }

    auto debug = Glib::getenv("WF_CHOOSER_DEBUG");
    if (debug != "1")
    {
        gtk_layer_init_for_window(window.gobj());
        gtk_layer_set_namespace(window.gobj(), "chooser");
        gtk_layer_set_anchor(window.gobj(), GTK_LAYER_SHELL_EDGE_TOP, true);
        gtk_layer_set_anchor(window.gobj(), GTK_LAYER_SHELL_EDGE_BOTTOM, true);
        gtk_layer_set_anchor(window.gobj(), GTK_LAYER_SHELL_EDGE_LEFT, true);
        gtk_layer_set_anchor(window.gobj(), GTK_LAYER_SHELL_EDGE_RIGHT, true);

        gtk_layer_set_keyboard_mode(window.gobj(), GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
        gtk_layer_set_exclusive_zone(window.gobj(), 0);
    }

    Glib::signal_timeout().connect(
        [this] ()
    {
        for (auto & toplevel : this->toplevels)
        {
            toplevel.second->frame_request();
        }

        for (auto & output : this->outputs)
        {
            output.second->frame_request();
        }

        return G_SOURCE_CONTINUE;
    }, 50);

    window.present();
}

static bool first_toplevel = true;
void WayfireStreamChooserApp::add_toplevel(ext_foreign_toplevel_handle_v1 *handle)
{
    toplevels.emplace(handle, new WayfireChooserTopLevel(handle));
    window_list.append(*toplevels[handle]);
    if (window_list.get_selected_children().size() == 0)
    {
        auto child = window_list.get_child_at_index(0);
        window_list.select_child(*child);
    }

    window_label.set_sensitive(true);
    window_label.set_tooltip_text("");
    if (first_toplevel)
    {
        first_toplevel = false;
        notebook.set_current_page(notebook.page_num(scroll_window));
    }
}

void WayfireStreamChooserApp::remove_toplevel(WayfireChooserTopLevel *toplevel)
{
    if (toplevels.find(toplevel->handle) == toplevels.end())
    {
        return;
    }

    window_list.remove(*toplevel);
    toplevels.erase(toplevel->handle);
    if (toplevels.empty())
    {
        window_label.set_sensitive(false);
        window_label.set_tooltip_text("No windows open");
    }
}

void WayfireStreamChooserApp::add_output(std::shared_ptr<Gdk::Monitor> monitor)
{
    std::string connector = monitor->get_connector();
    if (connector.empty())
    {
        return;
    }

    outputs.emplace(connector, new WayfireChooserOutput(monitor));
    screen_list.append(*outputs[connector]);
    if (screen_list.get_selected_children().size() == 0)
    {
        auto child = screen_list.get_child_at_index(0);
        screen_list.select_child(*child);
    }
}

void WayfireStreamChooserApp::set_linux_dmabuf(zwp_linux_dmabuf_v1 *dmabuf)
{
    this->dmabuf = dmabuf;
}

void WayfireStreamChooserApp::remove_output(std::string connector)
{
    screen_list.remove(*outputs[connector]);
    outputs.erase(connector);
}

void WayfireStreamChooserApp::set_toplevel_list(ext_foreign_toplevel_list_v1 *list)
{
    this->list = list;
}

void WayfireStreamChooserApp::set_copy_capture_manager(ext_image_copy_capture_manager_v1 *manager)
{
    this->manager = manager;
}

void WayfireStreamChooserApp::set_toplevel_capture_manager(
    ext_foreign_toplevel_image_capture_source_manager_v1 *toplevel_capture_manager)
{
    this->toplevel_capture_manager = toplevel_capture_manager;
}

void WayfireStreamChooserApp::set_output_capture_manager(
    ext_output_image_capture_source_manager_v1 *output_capture_manager)
{
    this->output_capture_manager = output_capture_manager;
}

type_signal_resize WayfireStreamChooserApp::signal_resize()
{
    return resized_signal;
}

void WayfireStreamChooserApp::resize(int width, int height)
{
    resized_signal.emit(width, height);
}

/* Starting point */
int main(int argc, char **argv)
{
    for (int count = 1; count < argc; count++)
    {
        if ((strcmp(argv[count], "--version") == 0) || (strcmp(argv[count], "-v") == 0))
        {
            std::cout << WF_SHELL_VERSION_STRING << std::endl;
            return 0;
        }
    }

    WayfireStreamChooserApp::getInstance().run();
    exit(0);
}
