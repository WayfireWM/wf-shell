#include "item.hpp"
#include "wf-popover.hpp"
#include "icon-select.hpp"

#include <gtk-utils.hpp>

#include <gtkmm/icontheme.h>
#include <gtkmm/tooltip.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib.h>
#include <glib-object.h>
#include <giomm/dbusmenumodel.h>

#include <cassert>

static std::pair<Glib::ustring, Glib::ustring> name_and_obj_path(const Glib::ustring & service)
{
    const auto slash_ind = service.find('/');
    if (slash_ind != Glib::ustring::npos)
    {
        return {service.substr(0, slash_ind), service.substr(slash_ind)};
    }

    return {service, "/StatusNotifierItem"};
}

using IconData = std::vector<std::tuple<gint32, gint32, std::vector<guint8>>>;

static Glib::RefPtr<Gdk::Pixbuf> extract_pixbuf(IconData && pixbuf_data)
{
    if (pixbuf_data.empty())
    {
        return {};
    }

    auto chosen_image = std::max_element(pixbuf_data.begin(), pixbuf_data.end());
    auto & [width, height, data] = *chosen_image;
    /* argb to rgba */
    for (size_t i = 0; i + 3 < data.size(); i += 4)
    {
        const auto alpha = data[i];
        data[i]     = data[i + 1];
        data[i + 1] = data[i + 2];
        data[i + 2] = data[i + 3];
        data[i + 3] = alpha;
    }

    auto *data_ptr = new auto(std::move(data));
    return Gdk::Pixbuf::create_from_data(
        data_ptr->data(), Gdk::Colorspace::RGB, true, 8, width, height,
        4 * width, [data_ptr] (auto*) { delete data_ptr; });
}

StatusNotifierItem::StatusNotifierItem(const Glib::ustring & service) :
    WayfireMenuWidget("panel",
        "tray-button",
        "tray_button")
{
    set_child(icon);
#ifndef HAVE_APPMENU
    menu = std::make_shared<DbusMenuModel>();
#endif

    const auto & [name, path] = name_and_obj_path(service);
    dbus_name = name;
    Gio::DBus::Proxy::create_for_bus(
        Gio::DBus::BusType::SESSION, name, path, "org.kde.StatusNotifierItem",
        [this] (const Glib::RefPtr<Gio::AsyncResult> & result)
    {
        item_proxy = Gio::DBus::Proxy::create_for_bus_finish(result);
        signals.push_back(item_proxy->signal_signal().connect(
            [this] (const Glib::ustring & sender, const Glib::ustring & signal,
                    const Glib::VariantContainerBase & params) { handle_signal(signal, params); }));
        init_widget();
    });
}

void StatusNotifierItem::init_widget()
{
    update_icon();
    setup_tooltip();
    init_menu();
    icon.add_css_class("widget-icon");
    icon.add_css_class("tray-button");
    add_css_class("tray-button");

    auto scroll_gesture = Gtk::EventControllerScroll::create();
    scroll_gesture->set_flags(Gtk::EventControllerScroll::Flags::BOTH_AXES);
    signals.push_back(scroll_gesture->signal_scroll().connect([=] (double dx, double dy) -> bool
    {
        using ScrollParams = Glib::Variant<std::tuple<int, Glib::ustring>>;
        item_proxy->call("Scroll", ScrollParams::create({dx, "horizontal"}));
        item_proxy->call("Scroll", ScrollParams::create({dy, "vertical"}));
        return true;
    }, true));

    auto click_gesture = Gtk::GestureClick::create();
    auto long_press    = Gtk::GestureLongPress::create();
    long_press->set_touch_only(true);
    long_press->signal_pressed().connect(
        [=] (double x, double y)
    {
        popup();
        long_press->set_state(Gtk::EventSequenceState::CLAIMED);
        click_gesture->set_state(Gtk::EventSequenceState::DENIED);
    });
    click_gesture->set_button(0);
    signals.push_back(click_gesture->signal_pressed().connect([=] (int count, double x, double y)
    {
        click_gesture->set_state(Gtk::EventSequenceState::CLAIMED);
        return;
    }));
    signals.push_back(click_gesture->signal_released().connect([=] (int count, double x, double y)
    {
        int butt = click_gesture->get_current_button();
        const auto ev_coords = Glib::Variant<std::tuple<int, int>>::create({0, 0});

        const int primary_click   = 1;
        const int secondary_click = menu_on_middle_click ? 2 : 3;
        const int tertiary_click  = menu_on_middle_click ? 3 : 2;
        if (butt == primary_click)
        {
            if (get_item_property<bool>("ItemIsMenu", true))
            {
                if (has_menu)
                {
                    popup();
                } else
                {
                    item_proxy->call("ContextMenu", ev_coords);
                }
            } else
            {
                item_proxy->call("Activate", ev_coords);
            }
        } else if (butt == secondary_click)
        {
            if (has_menu)
            {
                popup();
            } else
            {
                item_proxy->call("ContextMenu", ev_coords);
            }
        } else if (butt == tertiary_click)
        {
            item_proxy->call("SecondaryActivate", ev_coords);
        }

        return;
    }));
    add_controller(long_press);
    add_controller(scroll_gesture);
    add_controller(click_gesture);
}

void StatusNotifierItem::setup_tooltip()
{
    set_has_tooltip();
    signals.push_back(signal_query_tooltip().connect([this] (int, int, bool,
                                                             const std::shared_ptr<Gtk::Tooltip> & tooltip)
    {
        auto [tooltip_icon_name, tooltip_icon_data, tooltip_title, tooltip_text] =
            get_item_property<std::tuple<Glib::ustring, IconData, Glib::ustring, Glib::ustring>>("ToolTip");

        auto tooltip_label_text = !tooltip_text.empty() && !tooltip_title.empty() ?
            "<b>" + tooltip_title + "</b>: " + tooltip_text :
            !tooltip_title.empty() ? tooltip_title :
            !tooltip_text.empty() ? tooltip_text :
            get_item_property<Glib::ustring>("Title");

        const auto pixbuf = extract_pixbuf(std::move(tooltip_icon_data));
        bool icon_shown   = false;
        if (pixbuf)
        {
            tooltip->set_icon(pixbuf);
            icon_shown = true;
        }

        tooltip->set_markup(tooltip_label_text);
        return icon_shown || !tooltip_label_text.empty();
    }, true));
}

void StatusNotifierItem::update_icon()
{
    const Glib::ustring icon_type_name =
        get_item_property<Glib::ustring>("Status") == "NeedsAttention" ? "AttentionIcon" : "Icon";
    const bool hide = get_item_property<Glib::ustring>("Status") == "Passive";
    const auto icon_name =
        get_item_property<Glib::ustring>(icon_type_name + "Name");

    auto preferred_name =
        preferred_icon(icon_name, prefer_symbolic_icons);

    if (icon_name.empty() &&
        prefer_symbolic_icons &&
        (icon_type_name == "Icon"))
    {
        const auto id = get_item_property<Glib::ustring>("Id");
        const auto id_preferred = preferred_icon(id, true);

        if (id_preferred != id)
        {
            preferred_name = id_preferred;
        }
    }

    bool icon_set = IconProvider::image_set_icon(icon, preferred_name);

    if (!icon_set &&
        !icon_name.empty() &&
        (preferred_name != icon_name))
    {
        icon_set = IconProvider::image_set_icon(icon, icon_name);
    }

    if (!icon_set)
    {
        const auto pixmap_data =
            extract_pixbuf(get_item_property<IconData>(icon_type_name + "Pixmap"));

        if (pixmap_data)
        {
            icon.set(pixmap_data);
        } else
        {
            icon.set_from_icon_name("dialog-information");
        }
    }

    if (hide)
    {
        this->hide();
    } else
    {
        this->show();
    }
}

#ifdef HAVE_APPMENU
void StatusNotifierItem::menu_helper()
{
    GMenuModel *raw_model     = nullptr;
    GActionGroup *raw_actions = nullptr;
    g_object_get(importer.get(), "model", &raw_model, "action-group", &raw_actions, nullptr);
    auto menu_model   = Glib::wrap(raw_model, false);
    auto action_group = Glib::wrap(raw_actions, false);
    /* appmenu-glib-translator always uses dbusmenu as this prefix, but actions is always unique - derived
     * from pointer address */
    insert_action_group("dbusmenu", action_group);
    set_menu_model(menu_model);
}

#endif

void StatusNotifierItem::init_menu()
{
    menu_path = get_item_property<Glib::DBusObjectPathString>("Menu");

    if (menu_path.empty())
    {
        return;
    }

#if HAVE_APPMENU
    importer.reset(dbus_menu_importer_new(dbus_name.c_str(), menu_path.c_str()), g_object_unref);
    g_signal_connect_object(importer.get(), "notify",
        G_CALLBACK(+[] (GObject * sender, GParamSpec * pspec, gpointer user_data)
    {
        if (auto *self = dynamic_cast<StatusNotifierItem*>(Glib::wrap(GTK_WIDGET(user_data))))
        {
            self->menu_helper();
        }
    }), this->gobj(), G_CONNECT_DEFAULT);
    menu_helper();
#else
    auto action_prefix = dbus_name_as_prefix();

    menu->connect(dbus_name, menu_path, action_prefix);
    signals.push_back(menu->signal_action_group().connect([=] ()
    {
        auto action_group = menu->get_action_group();
        insert_action_group(action_prefix, action_group);
        set_menu_model(menu->get_menu());
    }));
#endif
    has_menu = true;
}

void StatusNotifierItem::handle_signal(const Glib::ustring & signal,
    const Glib::VariantContainerBase & params)
{
    if (signal.size() < 3)
    {
        return;
    }

    const auto property = signal.substr(3);
    if (property == "ToolTip")
    {
        fetch_property(property);
    } else if ((property.size() >= 4) && (property.substr(property.size() - 4) == "Icon"))
    {
        fetch_property(property + "Name",
            [this, property] { fetch_property(property + "Pixmap", [this] { update_icon(); }); });
    } else if ((property == "Status") && params.is_of_type(Glib::VariantType("(s)")))
    {
        Glib::Variant<Glib::ustring> status;
        params.get_child(status);
        item_proxy->set_cached_property(property, status);
        update_icon();
    }
}

void StatusNotifierItem::fetch_property(const Glib::ustring & property_name,
    const sigc::slot<void()> & callback)
{
    item_proxy->call(
        "org.freedesktop.DBus.Properties.Get",
        [this, property_name, callback] (const Glib::RefPtr<Gio::AsyncResult> & res)
    {
        try {
            auto value = Glib::VariantBase::cast_dynamic<Glib::Variant<Glib::VariantBase>>(
                item_proxy->call_finish(res).get_child())
                    .get();
            item_proxy->set_cached_property(property_name, value);
        } catch (const Gio::DBus::Error &)
        {}

        callback();
    },
        Glib::Variant<std::tuple<Glib::ustring, Glib::ustring>>::create({"org.kde.StatusNotifierItem",
            property_name}));
}

std::string StatusNotifierItem::get_unique_name()
{
    std::stringstream ss;
    ss << dbus_name << "_" << menu_path;
    return ss.str();
}

/*
 * Turn DBUS names into a partial action name, to correctly namespace different tray items
 */
#ifndef HAVE_APPMENU
std::string StatusNotifierItem::dbus_name_as_prefix()
{
    assert(!dbus_name.empty() &&
        "StatusNotifierItem::dbus_name cannot be empty when generating action prefix");
    std::stringstream ss;
    if (dbus_name[0] == ':')
    {
        const std::string CHARS_IN  = ":0123456789.";
        const std::string CHARS_OUT = "zabcdefghijk";

        std::unordered_map<char, char> map;
        for (size_t i = 0; i < CHARS_IN.length(); i++)
        {
            map[CHARS_IN[i]] = CHARS_OUT[i];
        }

        for (char c : dbus_name)
        {
            if (map.count(c))
            {
                ss << map[c];
            } else
            {
                ss << 'l';
            }
        }
    } else
    {
        /* Cover well-known paths */
        for (char c : dbus_name)
        {
            if (((c >= 'a') && (c <= 'z')) ||
                ((c >= 'A') && (c <= 'Z')) ||
                ((c >= '0') && (c <= '9')))
            {
                ss << c;
            } else
            {
                ss << '-';
            }
        }
    }

    std::string prefix = ss.str();

    if (!prefix.empty() && (std::isdigit(prefix[0]) || (prefix[0] == '-')))
    {
        prefix = "sni-" + prefix;
    }

    return prefix;
}

#endif
