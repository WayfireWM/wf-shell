#include "mpris.hpp"
#include <glib.h>
#include <gio/gio.h>
#include <glibmm/variant.h>
#include <algorithm>
#include <vector>

namespace
{
using VariantPtr = std::unique_ptr<GVariant, decltype(&g_variant_unref)>;
const std::string player_prefix = "org.mpris.MediaPlayer2.";

bool is_playerctld(const std::string& name)
{
    const auto player = name.substr(player_prefix.length());
    return (player == "playerctld") ||
           (player.rfind("playerctld.", 0) == 0);
}
}

std::string MprisBackend::Player::playback_status() const
{
    if (!proxy)
    {
        return "";
    }

    VariantPtr status(
        g_dbus_proxy_get_cached_property(
            proxy->gobj(), "PlaybackStatus"),
        g_variant_unref);

    if (status && g_variant_is_of_type(
        status.get(), G_VARIANT_TYPE_STRING))
    {
        return g_variant_get_string(status.get(), nullptr);
    }

    return "";
}

std::shared_ptr<MprisBackend> MprisBackend::acquire()
{
    static std::weak_ptr<MprisBackend> shared_backend;
    auto backend = shared_backend.lock();
    if (!backend)
    {
        backend = std::shared_ptr<MprisBackend>(new MprisBackend());
        shared_backend = backend;
        backend->start_mpris();
    }

    return backend;
}

void MprisBackend::prefer_player(const std::string& player)
{
    const auto name = player_prefix + player;
    if (!player_proxies.count(name))
    {
        return;
    }

    // Display subscribers apply their own filtering to this request.
    preferred_player = name;
    preference_changed.emit(name);
}

const std::string& MprisBackend::get_preferred_player() const
{
    return preferred_player;
}

void MprisBackend::set_active_player(const std::string& name)
{
    active_player = name;
}

std::string MprisBackend::get_active_player() const
{
    return active_player.empty() ? std::string() :
           active_player.substr(player_prefix.length());
}

const std::map<std::string, MprisBackend::Player>& MprisBackend::get_player_proxies() const
{
    return player_proxies;
}

sigc::signal<void(const std::string&)>& MprisBackend::signal_player_updated()
{
    return player_updated;
}

sigc::signal<void(const std::string&)>& MprisBackend::signal_player_removed()
{
    return player_removed;
}

sigc::signal<void(const std::string&)>& MprisBackend::signal_preference_changed()
{
    return preference_changed;
}

sigc::signal<void(const std::string&, std::int64_t)>& MprisBackend::signal_seeked()
{
    return seeked;
}

std::map<std::string, std::string> MprisBackend::get_players() const
{
    std::map<std::string, std::string> players;
    if (!players_ready)
    {
        return players;
    }

    for (const auto& [name, player] : player_proxies)
    {
        const auto status = player.playback_status();
        if ((status == "Playing") || (status == "Paused") ||
            (status == "Stopped"))
        {
            players.emplace(name.substr(player_prefix.length()), status);
        }
    }

    return players;
}

std::string MprisBackend::get_player_status(const std::string& player) const
{
    auto it = player_proxies.find(player_prefix + player);
    return it == player_proxies.end() ? "" : it->second.playback_status();
}

sigc::signal<void()>& MprisBackend::signal_players_changed()
{
    return players_changed;
}

void MprisBackend::notify_players_changed()
{
    // Wait for initial discovery to complete before choosing a player.
    // Otherwise a paused player might be selected before a playing one.
    if (!players_ready)
    {
        if (initial_names_pending)
        {
            return;
        }

        for (const auto& [name, player] : player_proxies)
        {
            if (!player.proxy)
            {
                return;
            }
        }

        players_ready = true;
    }

    players_changed.emit();
}

void MprisBackend::control_player(const std::string& player,
    const char *method, std::int64_t offset)
{
    auto it = player_proxies.find(player_prefix + player);
    if ((it == player_proxies.end()) || !it->second.proxy)
    {
        return;
    }

    GVariant *parameters = nullptr;
    if (g_strcmp0(method, "Seek") == 0)
    {
        parameters = g_variant_new("(x)", static_cast<gint64>(offset));
    }

    // No widget or backend pointer is captured by the completion callback.
    g_dbus_proxy_call(it->second.proxy->gobj(), method, parameters,
        G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, nullptr,
        [] (GObject *source, GAsyncResult *result, gpointer)
    {
        GError *error = nullptr;
        VariantPtr reply(g_dbus_proxy_call_finish(G_DBUS_PROXY(source),
            result, &error), g_variant_unref);
        if (error)
        {
            g_warning("Media control failed: %s", error->message);
            g_clear_error(&error);
        }
    }, nullptr);
}

MprisBackend::~MprisBackend()
{
    owner_changed.disconnect();

    for (auto& [name, player] : player_proxies)
    {
        player.properties_changed.disconnect();
        player.seeked.disconnect();
    }
}

void MprisBackend::add_player(const std::string& name)
{
    // Ignore the playerctld proxy for both widgets.
    if (is_playerctld(name))
    {
        return;
    }

    auto [it, inserted] = player_proxies.try_emplace(name);
    if (!inserted)
    {
        return;
    }

    g_message("Media: discovered player %s", name.c_str());

    auto& player = it->second;
    player.generation = ++next_generation;

    const auto generation = player.generation;
    auto alive = weak_from_this();

    Gio::DBus::Proxy::create_for_bus(
        Gio::DBus::BusType::SESSION,
        name,
        "/org/mpris/MediaPlayer2",
        "org.mpris.MediaPlayer2.Player",
        [this, alive, name, generation]
        (const Glib::RefPtr<Gio::AsyncResult>& result)
    {
        auto self = alive.lock();
        try {
            auto proxy = Gio::DBus::Proxy::create_for_bus_finish(result);

            if (!self)
            {
                return;
            }

            auto it = player_proxies.find(name);

            if ((it == player_proxies.end()) ||
                (it->second.generation != generation))
            {
                return;
            }

            it->second.proxy = proxy;

            it->second.properties_changed =
                proxy->signal_properties_changed().connect(
                    [this, alive, name, generation] (
                        const Gio::DBus::Proxy::MapChangedProperties& properties,
                        const std::vector<Glib::ustring>& invalidated)
            {
                auto self = alive.lock();
                if (!self)
                {
                    return;
                }

                auto it = player_proxies.find(name);
                if ((it == player_proxies.end()) ||
                    (it->second.generation != generation))
                {
                    return;
                }

                if (properties.count("Metadata") ||
                    (std::find(invalidated.begin(), invalidated.end(),
                        Glib::ustring("Metadata")) != invalidated.end()))
                {
                    ++it->second.metadata_revision;
                }

                if (properties.count("PlaybackStatus") || !invalidated.empty())
                {
                    notify_players_changed();
                }

                if (properties.count("Metadata") ||
                    properties.count("PlaybackStatus") ||
                    properties.count("Rate") ||
                    !invalidated.empty())
                {
                    player_updated.emit(name);
                }
            });

            it->second.seeked =
                proxy->signal_signal().connect(
                    [this, alive, name, generation] (
                        const Glib::ustring& sender_name,
                        const Glib::ustring& signal_name,
                        const Glib::VariantContainerBase& params)
            {
                auto self = alive.lock();
                if (!self || (signal_name != "Seeked"))
                {
                    return;
                }

                const auto it = player_proxies.find(name);
                if ((it == player_proxies.end()) ||
                    (it->second.generation != generation))
                {
                    return;
                }

                if (params.get_n_children() != 1)
                {
                    return;
                }

                auto value = params.get_child(0);

                if (!g_variant_is_of_type(
                    value.gobj(), G_VARIANT_TYPE_INT64))
                {
                    return;
                }

                seeked.emit(name, g_variant_get_int64(value.gobj()));
            });

            g_message("Media: connected to player %s", name.c_str());

            notify_players_changed();
            player_updated.emit("");
        } catch (const Glib::Error& error)
        {
            if (self)
            {
                auto it = player_proxies.find(name);
                if ((it != player_proxies.end()) &&
                    (it->second.generation == generation))
                {
                    // Do not retain a failed pending connection.
                    disconnect_player(name);
                    g_warning("Media: player connection failed: %s",
                        error.what());
                    notify_players_changed();
                    player_updated.emit("");
                }
            }
        }
    }, {}, Gio::DBus::ProxyFlags::DO_NOT_AUTO_START |
        Gio::DBus::ProxyFlags::GET_INVALIDATED_PROPERTIES);
}

void MprisBackend::remove_player(const std::string& name)
{
    if (disconnect_player(name))
    {
        notify_players_changed();
        player_updated.emit("");
    }
}

bool MprisBackend::disconnect_player(const std::string& name)
{
    auto it = player_proxies.find(name);
    if (it == player_proxies.end())
    {
        return false;
    }

    it->second.properties_changed.disconnect();
    it->second.seeked.disconnect();
    player_proxies.erase(it);

    if (name == preferred_player)
    {
        preferred_player.clear();
    }

    // A new owner of the same bus name is a different player instance.
    if (name == active_player)
    {
        active_player.clear();
    }

    player_removed.emit(name);
    g_message("Media: removed player %s", name.c_str());

    return true;
}

void MprisBackend::start_mpris()
{
    auto alive = weak_from_this();

    Gio::DBus::Proxy::create_for_bus(
        Gio::DBus::BusType::SESSION,
        "org.freedesktop.DBus",
        "/org/freedesktop/DBus",
        "org.freedesktop.DBus",
        [this, alive] (const Glib::RefPtr<Gio::AsyncResult>& result)
    {
        auto self = alive.lock();
        try {
            auto proxy = Gio::DBus::Proxy::create_for_bus_finish(result);

            if (!self)
            {
                return;
            }

            manager_proxy = proxy;

            g_message("Media: connected to session D-Bus");

            // Monitor players connecting and disconnecting.
            owner_changed = proxy->signal_signal().connect(
                [this, alive] (const Glib::ustring& sender_name,
                               const Glib::ustring& signal_name,
                               const Glib::VariantContainerBase& params)
            {
                auto self = alive.lock();
                if (!self || (signal_name != "NameOwnerChanged"))
                {
                    return;
                }

                Glib::Variant<std::string> name;
                Glib::Variant<std::string> old_owner;
                Glib::Variant<std::string> new_owner;

                params.get_child(name, 0);
                params.get_child(old_owner, 1);
                params.get_child(new_owner, 2);

                const auto player = name.get();

                if (player.rfind("org.mpris.MediaPlayer2.", 0) != 0)
                {
                    return;
                }

                if (initial_names_pending)
                {
                    changed_players.insert(player);
                }

                if (!old_owner.get().empty())
                {
                    remove_player(player);
                }

                if (!new_owner.get().empty())
                {
                    add_player(player);
                }
            });

            // Discover players already running.
            proxy->call("ListNames",
                [this, alive, proxy]
                (const Glib::RefPtr<Gio::AsyncResult>& result)
            {
                auto self = alive.lock();
                try {
                    auto reply = proxy->call_finish(result);

                    if (!self)
                    {
                        return;
                    }

                    Glib::Variant<std::vector<std::string>> names;
                    reply.get_child(names, 0);

                    for (const auto& name : names.get())
                    {
                        if ((name.rfind("org.mpris.MediaPlayer2.", 0) == 0) &&
                            !changed_players.count(name))
                        {
                            add_player(name);
                        }
                    }
                } catch (const Glib::Error& error)
                {
                    if (self)
                    {
                        g_warning("Media: ListNames failed: %s",
                            error.what());
                    }
                }

                if (self)
                {
                    initial_names_pending = false;
                    changed_players.clear();
                    notify_players_changed();
                }
            });
        } catch (const Glib::Error& error)
        {
            if (self)
            {
                g_warning("Media: D-Bus connection failed: %s",
                    error.what());
            }
        }
    });
}
