#include <gtkmm.h>
#include <glibmm.h>
#include <glibmm/spawn.h>
#include <algorithm>
#include <gtkmm/stringlist.h>
#include <cmath>
#include <string>

#include "volume.hpp"
#include "mpris.hpp"
#include "icon-select.hpp"
#include "wf-popover.hpp"

#define ICON(volume) icon_from_range(volume_icons, volume)

void WayfireVolume::update_mute_button()
{
    const bool muted = gvc_stream && gvc_mixer_stream_get_is_muted(gvc_stream);
    mute_button.set_sensitive(gvc_stream != nullptr);
    mute_button.set_icon_name(muted ?
        "audio-volume-muted-symbolic" : "audio-volume-high-symbolic");
    mute_button.set_tooltip_text(muted ? "Unmute" : "Mute");
}

void WayfireVolume::update_icon()
{
    update_mute_button();

    if (gvc_stream && gvc_mixer_stream_get_is_muted(gvc_stream))
    {
        main_image.set_from_icon_name(ICON(0)); // mute
        volume_tooltip_label.set_text("Volume: Muted");
        return;
    }

    double volume = volume_scale.get_target_value() / (double)max_norm;

    main_image.set_from_icon_name(ICON(volume));
    volume_tooltip_label.set_text("Volume: " +
        std::to_string(std::lround(volume * 100)) + "%");
}

void WayfireVolume::set_volume(pa_volume_t volume, set_volume_flags_t flags)
{
    volume_scale.set_target_value(volume);
    if (gvc_stream && (flags & VOLUME_FLAG_UPDATE_GVC))
    {
        gvc_mixer_stream_set_volume(gvc_stream, volume);
        gvc_mixer_stream_push_volume(gvc_stream);
    }

    update_icon();
}

void WayfireVolume::show_volume_feedback()
{
    feedback_idle.disconnect();
    tooltip_delay.disconnect();
    tooltip_hide_timeout.disconnect();

    const auto feedback = change_feedback.value();

    if ((feedback != "slider") && (feedback != "tooltip"))
    {
        volume_tooltip.popdown();
        return;
    }

    feedback_idle = Glib::signal_idle().connect([this] ()
    {
        const int duration  = timeout.value() * 1000;
        const auto feedback = change_feedback.value();

        if (duration <= 0)
        {
            volume_tooltip.popdown();
            return false;
        }

        if (feedback == "tooltip")
        {
            if (button->is_popup_visible())
            {
                return false;
            }

            if (!volume_tooltip.get_visible())
            {
                volume_tooltip.popup();
            }

            tooltip_hide_timeout = Glib::signal_timeout().connect([this] ()
            {
                if (!tooltip_hovered)
                {
                    volume_tooltip.popdown();
                }

                return false;
            }, duration);
        } else if (feedback == "slider")
        {
            volume_tooltip.popdown();
            button->popup_timed(duration);
        }

        return false;
    });
}

void WayfireVolume::on_volume_changed_external()
{
    if (!gvc_stream)
    {
        return;
    }

    auto volume = gvc_mixer_stream_get_volume(gvc_stream);

    if (volume != (pa_volume_t)this->volume_scale.get_target_value())
    {
        set_volume(volume, VOLUME_FLAG_SHOW_POPOVER);
        show_volume_feedback();
    }
}

void WayfireVolume::on_mute_changed()
{
    if (!gvc_stream)
    {
        return;
    }

    update_icon();

    const bool muted = gvc_mixer_stream_get_is_muted(gvc_stream);
    const bool local = pending_local_mute &&
        (*pending_local_mute == muted);

    pending_local_mute.reset();

    if (!local)
    {
        show_volume_feedback();
    }
}

static void notify_volume(GObject*, GParamSpec*, gpointer user_data)
{
    auto wf_volume = static_cast<WayfireVolume*>(user_data);
    wf_volume->on_volume_changed_external();
}

static void notify_is_muted(GObject*, GParamSpec*, gpointer user_data)
{
    auto wf_volume = static_cast<WayfireVolume*>(user_data);
    wf_volume->on_mute_changed();
}

void WayfireVolume::disconnect_gvc_stream_signals()
{
    if (notify_volume_signal)
    {
        g_signal_handler_disconnect(gvc_stream, notify_volume_signal);
    }

    notify_volume_signal = 0;

    if (notify_is_muted_signal)
    {
        g_signal_handler_disconnect(gvc_stream, notify_is_muted_signal);
    }

    notify_is_muted_signal = 0;
}

void WayfireVolume::on_default_sink_changed()
{
    pending_local_mute.reset();

    gvc_stream = gvc_mixer_control_get_default_sink(gvc_control);
    if (!gvc_stream)
    {
        update_mute_button();
        printf("GVC: Failed to get default sink\n");
        return;
    }

    /* Reconnect signals to new sink */
    disconnect_gvc_stream_signals();
    notify_volume_signal = g_signal_connect(gvc_stream, "notify::volume",
        G_CALLBACK(notify_volume), this);
    notify_is_muted_signal = g_signal_connect(gvc_stream, "notify::is-muted",
        G_CALLBACK(notify_is_muted), this);

    /* Update the scale attributes */
    max_norm = gvc_mixer_control_get_vol_max_norm(gvc_control);
    volume_scale.set_range(0.0, max_norm);
    volume_scale.set_increments(max_norm * scroll_sensitivity,
        max_norm * scroll_sensitivity * 2);

    /* Finally, update the displayed volume. However, do not show the popup */
    set_volume(gvc_mixer_stream_get_volume(gvc_stream), VOLUME_FLAG_NO_ACTION);
}

static void default_sink_changed(GvcMixerControl *gvc_control,
    guint id, gpointer user_data)
{
    WayfireVolume *wf_volume = (WayfireVolume*)user_data;
    wf_volume->on_default_sink_changed();
}

void WayfireVolume::on_volume_value_changed()
{
    /* User manually changed volume */
    set_volume(volume_scale.get_target_value());
}

void WayfireVolume::toggle_mute()
{
    if (!gvc_stream)
    {
        return;
    }

    bool muted = !gvc_mixer_stream_get_is_muted(gvc_stream);
    pending_local_mute = muted;

    if (!gvc_mixer_stream_change_is_muted(gvc_stream, muted))
    {
        pending_local_mute.reset();
    }

    gvc_mixer_stream_push_volume(gvc_stream);
}

void WayfireVolume::start_playback_monitor()
{
    if (!mpris_backend)
    {
        mpris_backend    = MprisBackend::acquire();
        playback_changed = mpris_backend->signal_players_changed().connect(
            [this] ()
        {
            refresh_playback_players();
        });
    }

    refresh_playback_players();
}

void WayfireVolume::refresh_playback_players()
{
    std::vector<std::string> players;
    std::string preferred;
    if (mpris_backend)
    {
        preferred = mpris_backend->get_active_player();
        for (const auto& [player, status] : mpris_backend->get_players())
        {
            players.push_back(player);
            if (preferred.empty() && (status == "Playing"))
            {
                preferred = player;
            }
        }
    }

    set_playback_players(players, preferred);
}

void WayfireVolume::set_playback_players(
    const std::vector<std::string>& players,
    const std::string& preferred)
{
    media_controls.set_visible(mpris_backend != nullptr);
    if (players == playback_players)
    {
        follow_playback_status();
        return;
    }

    playback_players = players;

    auto selected = std::find(
        players.begin(), players.end(), playback_player);

    // Preserve the current selection whenever possible.
    if (selected == players.end())
    {
        selected = std::find(
            players.begin(), players.end(), preferred);
    }

    // Fall back to the first available player.
    if (selected == players.end())
    {
        selected = players.begin();
    }

    guint index = GTK_INVALID_LIST_POSITION;

    if (selected != players.end())
    {
        index = static_cast<guint>(
            selected - players.begin());

        playback_player = *selected;
    } else
    {
        playback_player.clear();
    }

    std::vector<Glib::ustring> labels;

    for (const auto& player : players)
    {
        labels.emplace_back(player);
    }

    updating_playback_selector = true;

    playback_selector.set_model(
        Gtk::StringList::create(labels));

    playback_selector.set_selected(index);
    playback_selector.set_visible(players.size() > 1);
    playback_selector.set_sensitive(players.size() > 1);

    updating_playback_selector = false;

    follow_playback_status();
}

void WayfireVolume::follow_playback_status()
{
    const auto status = mpris_backend ?
        mpris_backend->get_player_status(playback_player) : std::string();
    const bool available = (status == "Playing") ||
        (status == "Paused") || (status == "Stopped");
    const bool playing = status == "Playing";

    if (play_pause_button)
    {
        play_pause_button->set_icon_name(playing ?
            "media-playback-pause-symbolic" :
            "media-playback-start-symbolic");
        play_pause_button->set_tooltip_text(playing ? "Pause" : "Play");
        play_pause_button->set_sensitive(available);
    }

    media_controls.set_sensitive(available);
}

void WayfireVolume::stop_playback_monitor()
{
    playback_changed.disconnect();
    mpris_backend.reset();
    playback_player.clear();
    set_playback_players({}, {});
}

void WayfireVolume::setup_media_controls()
{
    playback_selector.add_css_class("volume-player-selector");
    playback_selector.set_margin(6);
    playback_selector.set_hexpand(true);
    playback_selector.set_visible(false);

    signals.push_back(
        playback_selector.property_selected().signal_changed().connect(
            [this] ()
    {
        if (updating_playback_selector)
        {
            return;
        }

        auto selected = playback_selector.get_selected();

        if (selected >= playback_players.size())
        {
            return;
        }

        const auto player = playback_players[selected];

        if (player == playback_player)
        {
            return;
        }

        playback_player = player;
        if (mpris_backend)
        {
            mpris_backend->prefer_player(player);
        }

        follow_playback_status();
    }));

    media_controls.add_css_class("volume-media-controls");
    media_controls.set_margin_top(6);
    media_controls.set_margin_bottom(6);
    media_controls.set_halign(Gtk::Align::FILL);

    auto layout = Gtk::make_managed<Gtk::CenterBox>();
    layout->set_hexpand(true);
    media_controls.append(*layout);

    auto playback_buttons = Gtk::make_managed<Gtk::Box>(
        Gtk::Orientation::HORIZONTAL);
    layout->set_center_widget(*playback_buttons);

    auto add_control = [this] (const char *icon, const char *label,
                               const char *method, std::int64_t offset = 0)
    {
        auto control = Gtk::make_managed<Gtk::Button>();
        control->set_icon_name(icon);
        control->set_tooltip_text(label);
        control->add_css_class("volume-media-control");
        control->signal_clicked().connect([this, method, offset] ()
        {
            if (mpris_backend && !playback_player.empty())
            {
                mpris_backend->control_player(playback_player, method, offset);
            }
        });
        return control;
    };

    layout->set_start_widget(
        *add_control("media-playback-stop-symbolic", "Stop", "Stop"));

    playback_buttons->append(
        *add_control("media-skip-backward-symbolic", "Previous", "Previous"));

    playback_buttons->append(
        *add_control("media-seek-backward-symbolic", "Seek backward 10 seconds",
            "Seek", -10000000));

    play_pause_button = add_control(
        "media-playback-start-symbolic", "Play", "PlayPause");

    playback_buttons->append(*play_pause_button);
    play_pause_button->set_sensitive(false);

    playback_buttons->append(
        *add_control("media-seek-forward-symbolic", "Seek forward 10 seconds",
            "Seek", 10000000));

    playback_buttons->append(
        *add_control("media-skip-forward-symbolic", "Next", "Next"));

    mute_button.add_css_class("volume-mute-control");
    mute_button.add_css_class("flat");
    update_mute_button();
    mute_button.signal_clicked().connect([this] ()
    {
        toggle_mute();
    });
}

void WayfireVolume::init(Gtk::Box *container)
{
    main_image.add_css_class("widget-icon");
    button = std::make_unique<WayfireMenuWidget>("panel", "volume");
    button->set_keyboard_interactive(false);

    volume_tooltip.set_autohide(false);
    volume_tooltip.set_has_arrow(false);
    volume_tooltip.set_can_target(false);
    auto panel_position_changed = [this] ()
    {
        auto pos = panel_position.value();
        if (pos == "top")
        {
            volume_tooltip.set_position(Gtk::PositionType::BOTTOM);
        } else if (pos == "bottom")
        {
            volume_tooltip.set_position(Gtk::PositionType::TOP);
        } else if (pos == "left")
        {
            volume_tooltip.set_position(Gtk::PositionType::RIGHT);
        } else if (pos == "right")
        {
            volume_tooltip.set_position(Gtk::PositionType::LEFT);
        }
    };

    panel_position_changed();
    panel_position.set_callback(panel_position_changed);
    volume_tooltip.add_css_class("volume-tooltip");
    volume_tooltip.set_child(volume_tooltip_label);
    volume_tooltip.set_parent(*button);

    auto tooltip_motion = Gtk::EventControllerMotion::create();

    signals.push_back(tooltip_motion->signal_enter().connect([this] (double, double)
    {
        tooltip_hovered = true;
        tooltip_delay.disconnect();
        tooltip_delay = Glib::signal_timeout().connect([this] ()
        {
            if (!button->is_popup_visible())
            {
                volume_tooltip.popup();
            }

            return false;
        }, 500);
    }));

    signals.push_back(tooltip_motion->signal_leave().connect([this] ()
    {
        tooltip_hovered = false;
        tooltip_hide_timeout.disconnect();
        tooltip_delay.disconnect();
        volume_tooltip.popdown();
    }));

    button->add_controller(tooltip_motion);

    signals.push_back(button->signal_popup().connect([this] ()
    {
        tooltip_delay.disconnect();
        tooltip_hide_timeout.disconnect();
        volume_tooltip.popdown();
    }));

    auto middle_click_gesture = Gtk::GestureClick::create();
    auto right_click_gesture  = Gtk::GestureClick::create();
    right_click_gesture->set_button(3);

    signals.push_back(right_click_gesture->signal_pressed().connect(
        [=] (int, double, double)
    {
        right_click_gesture->set_state(Gtk::EventSequenceState::CLAIMED);
    }));

    signals.push_back(right_click_gesture->signal_released().connect(
        [this] (int, double, double)
    {
        auto command = right_click_command.value();
        if (!command.empty())
        {
            try {
                Glib::spawn_command_line_async(command);
            } catch (const Glib::Error& error)
            {
                g_warning("Volume right-click command failed: %s", error.what());
            }
        }
    }));
    auto long_press     = Gtk::GestureLongPress::create();
    auto scroll_gesture = Gtk::EventControllerScroll::create();
    auto scroll_gesture2 = Gtk::EventControllerScroll::create();

    scroll_gesture->set_flags(Gtk::EventControllerScroll::Flags::VERTICAL);
    scroll_gesture->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
    scroll_gesture2->set_flags(Gtk::EventControllerScroll::Flags::VERTICAL);
    scroll_gesture2->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);

    long_press->set_touch_only(true);
    middle_click_gesture->set_button(2);

    /* Setup gvc control */
    gvc_control = gvc_mixer_control_new("Wayfire Volume Control");
    notify_default_sink_changed = g_signal_connect(gvc_control,
        "default-sink-changed", G_CALLBACK(default_sink_changed), this);
    gvc_mixer_control_open(gvc_control);

    signals.push_back(scroll_gesture->signal_scroll().connect([=] (double dx, double dy)
    {
        int change = 0;
        if (scroll_gesture->get_unit() == Gdk::ScrollUnit::WHEEL)
        {
            // +- number of clicks.
            change = dy * max_norm * scroll_sensitivity;
        } else
        {
            // Number of pixels expected to have scrolled. usually in 100s
            change = (dy / 100.0) * max_norm * scroll_sensitivity;
        }

        set_volume(std::clamp(volume_scale.get_target_value() - change,
            0.0, max_norm));

        show_volume_feedback();

        return true;
    }, true));
    signals.push_back(scroll_gesture2->signal_scroll().connect([=] (double dx, double dy)
    {
        int change = 0;
        if (scroll_gesture->get_unit() == Gdk::ScrollUnit::WHEEL)
        {
            // +- number of clicks.
            change = dy * max_norm * scroll_sensitivity;
        } else
        {
            // Number of pixels expected to have scrolled. usually in 100s
            change = (dy / 100.0) * max_norm * scroll_sensitivity;
        }

        set_volume(std::clamp(volume_scale.get_target_value() - change,
            0.0, max_norm));
        return true;
    }, false));
    signals.push_back(long_press->signal_pressed().connect(
        [=] (double x, double y)
    {
        toggle_mute();
        long_press->set_state(Gtk::EventSequenceState::CLAIMED);
        middle_click_gesture->set_state(Gtk::EventSequenceState::DENIED);
    }));
    signals.push_back(middle_click_gesture->signal_pressed().connect([=] (int count, double x, double y)
    {
        middle_click_gesture->set_state(Gtk::EventSequenceState::CLAIMED);
        toggle_mute();
    }));

    volume_scale.set_draw_value(false);
    volume_controls.set_size_request(300, 0);
    volume_scale.set_hexpand(true);
    volume_scale.set_user_changed_callback([=] () { on_volume_value_changed(); });
    volume_scale.add_controller(scroll_gesture2);
    button->add_controller(scroll_gesture);
    button->add_controller(long_press);
    button->add_controller(middle_click_gesture);
    button->add_controller(right_click_gesture);
    button->open_on(1);

    /* Setup layout */
    container->append(*button);
    button->set_child(main_image);
    setup_media_controls();
    volume_controls.append(mute_button);
    volume_controls.append(volume_scale);

    popup_content.append(volume_controls);
    popup_content.append(playback_selector);
    popup_content.append(media_controls);

    playback_selector.set_visible(false);
    media_controls.set_visible(false);

    button->set_popup_child(popup_content);

    signals.push_back(button->signal_popup().connect([this] ()
    {
        if (button->is_manual_popup())
        {
            start_playback_monitor();
        } else
        {
            stop_playback_monitor();
        }
    }));

    signals.push_back(button->signal_popdown().connect([this] ()
    {
        stop_playback_monitor();
        media_controls.set_visible(false);
    }));
    /* Override scroll bar as it isn't needed here */
    button->get_scroll().set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::NEVER);
}

WayfireVolume::~WayfireVolume()
{
    for (auto signal : signals)
    {
        signal.disconnect();
    }

    stop_playback_monitor();

    tooltip_delay.disconnect();
    tooltip_hide_timeout.disconnect();
    feedback_idle.disconnect();

    volume_tooltip.popdown();
    volume_tooltip.unparent();

    disconnect_gvc_stream_signals();

    if (notify_default_sink_changed)
    {
        g_signal_handler_disconnect(gvc_control, notify_default_sink_changed);
    }

    gvc_mixer_control_close(gvc_control);
    g_object_unref(gvc_control);
}
