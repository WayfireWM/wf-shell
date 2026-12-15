#pragma once

#include <giomm/dbusproxy.h>
#include <sigc++/sigc++.h>
#include <memory>
#include <set>
#include <string>
#include <map>
#include <cstdint>

// One backend per panel process, used on the panel's main context.
// The backend owns discovery and proxies; subscribers decide what to display.
class MprisBackend : public std::enable_shared_from_this<MprisBackend>
{
  public:
    static std::shared_ptr<MprisBackend> acquire();
    ~MprisBackend();

    // Playback controls use player names without the MPRIS bus prefix.
    std::map<std::string, std::string> get_players() const;
    std::string get_player_status(const std::string& player) const;
    sigc::signal<void()>& signal_players_changed();
    void control_player(const std::string& player, const char *method,
        std::int64_t offset = 0);
    void prefer_player(const std::string& player);
    std::string get_active_player() const;

    // Subscribers use full bus names for proxy identity and notifications.
    struct Player
    {
        Glib::RefPtr<Gio::DBus::Proxy> proxy;
        std::uint64_t generation = 0;
        std::uint64_t metadata_revision = 0;
        std::string playback_status() const;

      private:
        friend class MprisBackend;
        sigc::connection properties_changed;
        sigc::connection seeked;
    };

    // Borrowed view, valid on the main context; do not retain iterators across calls.
    const std::map<std::string, Player>& get_player_proxies() const;
    const std::string& get_preferred_player() const;

    // Optional active-player hint published by a display subscriber.
    void set_active_player(const std::string& name);

    // An empty updated name indicates a change to the player list.
    sigc::signal<void(const std::string&)>& signal_player_updated();
    sigc::signal<void(const std::string&)>& signal_player_removed();
    sigc::signal<void(const std::string&)>& signal_preference_changed();
    sigc::signal<void(const std::string&, std::int64_t)>& signal_seeked();

  private:
    MprisBackend() = default;
    MprisBackend(const MprisBackend&) = delete;
    MprisBackend& operator =(const MprisBackend&) = delete;

    sigc::signal<void()> players_changed;
    sigc::signal<void(const std::string&)> player_updated;
    sigc::signal<void(const std::string&)> player_removed;
    sigc::signal<void(const std::string&)> preference_changed;
    sigc::signal<void(const std::string&, std::int64_t)> seeked;

    bool players_ready = false;
    void notify_players_changed();

    Glib::RefPtr<Gio::DBus::Proxy> manager_proxy;
    sigc::connection owner_changed;
    std::set<std::string> changed_players;
    bool initial_names_pending = true;

    std::map<std::string, Player> player_proxies;
    std::uint64_t next_generation = 0;
    std::string active_player;
    std::string preferred_player;

    void start_mpris();
    void add_player(const std::string& name);
    void remove_player(const std::string& name);
    bool disconnect_player(const std::string& name);
};
