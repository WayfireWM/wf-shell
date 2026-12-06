#pragma once

#include <giomm.h>
#include <gtkmm.h>

#include <wf-option-wrap.hpp>
#ifdef HAVE_APPMENU
    #include <appmenu-glib-translator/importer.h>
#else
    #include <libdbusmenu-glib/dbusmenu-glib.h>
#endif
#include <sigc++/connection.h>
#include <string>

#ifndef HAVE_APPMENU
    #include "dbusmenu.hpp"
#endif
#include "wf-popover.hpp"

class StatusNotifierItem : public WayfireMenuWidget
{
    guint menu_handler_id;

    WfOption<bool> menu_on_middle_click{"panel/tray_menu_on_middle_click"};
    WfOption<bool> prefer_symbolic_icons{"panel/prefer_symbolic_tray_icons"};

    Glib::ustring dbus_name, menu_path;

    Glib::RefPtr<Gio::DBus::Proxy> item_proxy;
#ifdef HAVE_APPMENU
    std::shared_ptr<DBusMenuImporter> importer;
#else
    std::shared_ptr<DbusMenuModel> menu;
#endif
    bool has_menu = false;

    Gtk::Image icon;

    gdouble distance_scrolled_x = 0;
    gdouble distance_scrolled_y = 0;

    std::vector<sigc::connection> signals;

    template<typename T>
    T get_item_property(const Glib::ustring & name, const T & default_value = {}) const
    {
        Glib::VariantBase variant;
        item_proxy->get_cached_property(variant, name);
        return variant && variant.is_of_type(Glib::Variant<T>::variant_type()) ?
               Glib::VariantBase::cast_dynamic<Glib::Variant<T>>(variant).get() :
               default_value;
    }

    void init_widget();
    void init_menu();

    void handle_signal(const Glib::ustring & signal, const Glib::VariantContainerBase & params);

    void update_icon();
    void setup_tooltip();

    void fetch_property(const Glib::ustring & property_name, const sigc::slot<void()> & callback = {});
#ifdef HAVE_APPMENU
    void menu_helper();
#else
    std::string dbus_name_as_prefix();
#endif

  public:
    explicit StatusNotifierItem(const Glib::ustring & service);
    std::string get_unique_name();
};
