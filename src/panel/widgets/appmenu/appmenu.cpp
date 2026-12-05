#include "appmenu.hpp"
#include "glibmm/varianttype.h"


WayfireAppmenu::~WayfireAppmenu()
{
    compact_connector.disconnect();
    if (provider)
    {
        g_signal_handlers_disconnect_by_data(provider, this);
        g_object_unref(provider);
    }
}

void WayfireAppmenu::init(Gtk::Box *container)
{
    provider = global_menu_provider_new();
    menubar.add_css_class("appmenu");
    container->append(menubar);

    g_signal_connect(
        provider,
        "content-updated",
        G_CALLBACK(+[] (GlobalMenuProvider*, gpointer user_data)
    {
        static_cast<WayfireAppmenu*>(user_data)->restock();
    }),
        this);

    compact_mode.set_callback([this] () { restock(); });
    bold_application_name.set_callback([this] () { update_styles(); });

    restock();
}

void WayfireAppmenu::handle_config_reload()
{
    restock();
}

void WayfireAppmenu::update_styles()
{
    if (bold_application_name)
    {
        menubar.add_css_class("appmenu-bold");
    } else
    {
        menubar.remove_css_class("appmenu-bold");
    }
}

Glib::ustring WayfireAppmenu::resolve_compact_label(const Glib::RefPtr<Gio::MenuModel>& appmenu)
{
    if (appmenu && (appmenu->get_n_items() > 0))
    {
        Glib::VariantBase labelv;
        auto section = appmenu->get_item_link(0, Gio::Menu::Link::SECTION);
        if (section && (section->get_n_items() > 0))
        {
            if (labelv = section->get_item_attribute(0, Gio::Menu::Attribute::LABEL,
                Glib::VARIANT_TYPE_STRING))
            {
                auto str_variant = Glib::VariantBase::cast_dynamic<Glib::Variant<Glib::ustring>>(labelv);
                return str_variant.get();
            }
        } else if (labelv = appmenu->get_item_attribute(0, Gio::Menu::Attribute::LABEL,
            Glib::VARIANT_TYPE_STRING))
        {
            auto str_variant = Glib::VariantBase::cast_dynamic<Glib::Variant<Glib::ustring>>(labelv);
            return str_variant.get();
        }
    }

    return "Compact Menu";
}

void WayfireAppmenu::restock_from_model(
    const Glib::RefPtr<Gio::MenuModel>& model,
    GHashTable *new_actions)
{
    compact_connector.disconnect();

    for (const auto& prefix : active_action_prefixes)
    {
        menubar.insert_action_group(prefix, nullptr);
    }

    active_action_prefixes.clear();

    if (new_actions)
    {
        GHashTableIter iter;
        gpointer key = nullptr;
        gpointer val = nullptr;
        g_hash_table_iter_init(&iter, new_actions);

        while (g_hash_table_iter_next(&iter, &key, &val))
        {
            if (!key)
            {
                continue;
            }

            Glib::ustring prefix(static_cast<const char*>(key));
            Glib::RefPtr<Gio::ActionGroup> group;
            if (val)
            {
                group = Glib::wrap(G_ACTION_GROUP(val), true);
            }

            menubar.insert_action_group(prefix, group);
            active_action_prefixes.insert(prefix);
        }
    }

    Glib::RefPtr<Gio::MenuModel> effective_model = model;
    bool has_items = (model && model->get_n_items() > 0);

    if (compact_mode && has_items)
    {
        auto compact = Gio::Menu::create();
        compact->append_submenu(resolve_compact_label(model), model);
        effective_model = compact;
    } else if (compact_mode && model)
    {
        compact_connector = model->signal_items_changed().connect(
            [this] (guint, guint, guint) { restock(); });
    }

    menubar.set_menu_model(effective_model);
    if (effective_model && (effective_model->get_n_items() > 0))
    {
        if (auto *first_child = menubar.get_first_child())
        {
            first_child->add_css_class("appmenu-application-name");
        }
    }

    update_styles();
}

void WayfireAppmenu::restock()
{
    if (!provider)
    {
        return;
    }

    GMenuModel *c_menu    = global_menu_provider_get_menu(provider);
    GHashTable *c_actions = global_menu_provider_get_actions(provider);

    if (c_menu)
    {
        auto menu = Glib::wrap(c_menu, true);
        restock_from_model(menu, c_actions);
    } else
    {
        menubar.set_menu_model(nullptr);
    }
}
