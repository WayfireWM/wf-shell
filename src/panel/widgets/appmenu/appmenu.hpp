#pragma once

#include <set>
#include <gtkmm/popovermenubar.h>
#include "wf-option-wrap.hpp"
#include <widget.hpp>

#include <vala-panel-appmenu-glib/provider.h>

class WayfireAppmenu : public WayfireWidget
{
  private:
    GlobalMenuProvider *provider;
    Gtk::PopoverMenuBar menubar;

    WfOption<bool> compact_mode{"panel/appmenu_compact_mode"};
    WfOption<bool> bold_application_name{"panel/appmenu_bold_app_name"};

    std::set<Glib::ustring> active_action_prefixes;
    sigc::connection compact_connector;

    void restock();
    void restock_from_model(const Glib::RefPtr<Gio::MenuModel>& model, GHashTable *new_actions);
    Glib::ustring resolve_compact_label(const Glib::RefPtr<Gio::MenuModel>& appmenu);
    void update_styles();

  public:
    ~WayfireAppmenu() override;
    void init(Gtk::Box *container) override;
    void handle_config_reload() override;
};
