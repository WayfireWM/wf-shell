#pragma once

#include "../widget.hpp"
#include "wf-popover.hpp"
#include <gtkmm/button.h>
#include <gtkmm/image.h>
#include "../../util/animated-scale.hpp"
#include <pulse/pulseaudio.h>
#include <gvc-mixer-control.h>
#include <wayfire/util/duration.hpp>
#include <gio/gio.h>
#include <gtkmm/dropdown.h>
#include <vector>
#include <string>
#include <optional>

class WayfireVolume : public WayfireWidget
{
    Gtk::Image main_image;
    WayfireAnimatedScale volume_scale;
    Gtk::Box popup_content{Gtk::Orientation::VERTICAL};
    Gtk::Box volume_controls{Gtk::Orientation::HORIZONTAL, 6};
    Gtk::Box media_controls{Gtk::Orientation::HORIZONTAL, 6};
    Gtk::Button mute_button;
    std::unique_ptr<WayfireMenuWidget> button;
    Gtk::Button *play_pause_button    = nullptr;
    GSubprocess *playback_monitor     = nullptr;
    GDataInputStream *playback_stream = nullptr;
    GCancellable *playback_cancellable = nullptr;

    Gtk::Popover volume_tooltip;
    Gtk::Label volume_tooltip_label;
    sigc::connection tooltip_delay;
    sigc::connection tooltip_hide_timeout;
    sigc::connection feedback_idle;
    bool tooltip_hovered = false;
    std::optional<bool> pending_local_mute;

    WfOption<std::string> panel_position{"panel/position"};

    WfOption<std::string> change_feedback{"panel/volume_change_feedback"};
    WfOption<double> timeout{"panel/volume_display_timeout"};
    WfOption<double> scroll_sensitivity{"panel/volume_scroll_sensitivity"};
    WfOption<std::string> right_click_command{"panel/volume_right_click_command"};

    void on_volume_value_changed();
    void update_mute_button();
    void toggle_mute();
    void show_volume_feedback();
    void setup_media_controls();
    void start_playback_monitor();
    void stop_playback_monitor();
    void read_playback_status();
    void follow_playback_status();
    void refresh_playback_players();
    void clear_playback_monitor();

    void set_playback_players(
        const std::vector<std::string>& players,
        const std::string& preferred);

    std::string playback_player;
    Gtk::DropDown playback_selector;
    std::vector<std::string> playback_players;

    bool updating_playback_selector = false;

    GDBusConnection *playback_bus = nullptr;
    guint playback_subscription   = 0;

    GvcMixerControl *gvc_control;
    GvcMixerStream *gvc_stream = NULL;
    gdouble max_norm; // maximal volume for current stream

    gulong notify_volume_signal   = 0;
    gulong notify_is_muted_signal = 0;
    gulong notify_default_sink_changed = 0;
    std::vector<sigc::connection> signals;
    void disconnect_gvc_stream_signals();

    enum set_volume_flags_t
    {
        /* Neither show popover nor update volume */
        VOLUME_FLAG_NO_ACTION    = 0,
        /* Show volume popover */
        VOLUME_FLAG_SHOW_POPOVER = 1,
        /* Update real volume with GVC */
        VOLUME_FLAG_UPDATE_GVC   = 2,
        /* Both of the above */
        VOLUME_FLAG_FULL         = 3,
    };

    /**
     * Set the current volume level to volume_level. This updates both the popover scale and the real
     * pulseaudio volume, depending on the passed flags.
     *
     * Precondition: volume_level should be between 0 and max_norm
     */
    void set_volume(pa_volume_t volume_level,
        set_volume_flags_t flags = VOLUME_FLAG_FULL);

  public:
    void init(Gtk::Box *container) override;
    virtual ~WayfireVolume();

    /** Update the icon based on volume and muted state */
    void update_icon();

    /** Called when the volume changed from outside of the widget */
    void on_volume_changed_external();

    /** Called when the mute state changes */
    void on_mute_changed();

    /** Called when the default sink changes */
    void on_default_sink_changed();
};
