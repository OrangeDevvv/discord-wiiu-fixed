#pragma once
#include <string>
#include <vector>
#include <unordered_map>
#include <memory>
#include <functional>
#include <mutex>
#include <thread>
#include <atomic>
#include "types.h"
#include "event_queue.h"
#include "rest.h"
#include "gateway.h"

namespace Discord {

struct ClientState {
    User            self;
    std::vector<Guild>   guilds;
    std::vector<Channel> channels;
    std::vector<Message> messages;
    std::string     selected_guild_id;
    std::string     selected_channel_id;
    bool            ready = false;
};

class Client {
public:
    explicit Client(const std::string &token);
    ~Client();

    bool init();
    void shutdown();

    void poll();

    bool fetch_guilds();
    bool fetch_channels(const std::string &guild_id);
    bool fetch_messages(const std::string &channel_id, int limit = 50);
    bool send_message(const std::string &channel_id, const std::string &content,
                      const std::string &reply_to = "");
    bool delete_message(const std::string &channel_id, const std::string &message_id);
    bool add_reaction(const std::string &channel_id, const std::string &message_id,
                      const std::string &emoji_encoded);
    std::string display_name_for(const std::string &user_id);

    bool start_dm_load();

    bool start_channel_load(const std::string &guild_id);
    bool drain_channel_result();
    bool is_channels_loading() const { return channels_loading_.load(); }

    void request_messages(const std::string &channel_id, int limit = 50);
    void request_messages_refresh(const std::string &channel_id, int limit = 50);
    bool drain_message_result();
    bool is_messages_loading() const { return msg_loading_.load(); }

    const ClientState &state() const { return state_; }
    ClientState       &state()       { return state_; }

    std::function<void()>                   on_ready;
    std::function<void(const Message &)>    on_message_create;
    std::function<void(const std::string &, const std::string &)> on_message_delete;
    std::function<void(const Guild &)>      on_guild_available;
    std::function<void(const Channel &)>    on_channel_update;
    std::function<void(const TypingEvent &)> on_typing_start;

private:
    void handle_event(GatewayEvent &ev);
    std::unordered_map<std::string, std::string> channel_name_map();
    void apply_guild_order(std::vector<Guild> &guilds) const;
    std::vector<std::string> guild_order_;
    void handle_ready(const std::string &json);
    void handle_message_create(const std::string &json);
    void handle_message_update(const std::string &json);
    void handle_message_delete(const std::string &json);
    void handle_guild_create(const std::string &json);
    void handle_channel_create(const std::string &json);
    void handle_typing_start(const std::string &json);

    std::string    token_;
    EventQueue     event_queue_;
    std::unique_ptr<RestClient> rest_;
    std::unique_ptr<Gateway>    gateway_;
    ClientState    state_;
    std::mutex     state_mutex_;

    std::unordered_map<std::string, std::vector<Channel>> guild_channels_cache_;

    void channel_worker();
    std::atomic<bool>    channels_loading_{false};
    std::atomic<bool>    msg_loading_{false};
    std::atomic<bool>    msg_soft_refresh_{false};
    std::thread          ch_worker_thread_;
    std::mutex           ch_work_mutex_;
    std::string          ch_pending_guild_;
    std::string          ch_pending_channel_;
    int                  ch_pending_msg_limit_{50};
    bool                 ch_pending_dm_{false};
    std::atomic<bool>    ch_stop_{false};

    std::mutex           ch_result_mutex_;
    bool                 ch_result_ready_{false};
    std::string          ch_result_guild_id_;
    std::vector<Channel> ch_result_channels_;

    std::mutex           msg_result_mutex_;
    bool                 msg_result_ready_{false};
    std::string          msg_result_channel_id_;
    std::string          msg_result_raw_json_;
    int                  msg_result_http_code_{0};
    std::vector<std::pair<std::string,std::string>> msg_result_mentions_;
};

}
