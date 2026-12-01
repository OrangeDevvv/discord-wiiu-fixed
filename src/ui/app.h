#pragma once
#include <string>
#include <memory>
#include <unordered_map>
#include <queue>
#include <mutex>
#include <thread>
#include <atomic>
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <vpad/input.h>
#include "renderer.h"
#include "theme.h"
#include "../discord/client.h"
#include "../discord/remote_auth.h"

namespace UI {

enum class AppState {
    LOGIN,
    LOADING,
    GUILD_LIST,
    CHANNEL_LIST,
    CHAT,
    TYPING,
    ERROR,
};

class App {
public:
    explicit App(std::shared_ptr<Discord::Client> client);
    ~App();

    void run();
    std::shared_ptr<Discord::Client> get_client() const { return client_; }

private:

    bool setup_sdl();
    bool load_fonts(const char *font_path);
    void teardown();
    void wire_callbacks();
    static void save_token_to_disk(const std::string &token);

    void update();
    void render();

    void handle_sdl_events();
    void handle_vpad();

    void render_login();
    void render_loading();
    void render_guild_list();
    void render_channel_list();
    void render_chat();
    void render_keyboard();
    void render_input_box();
    void render_header();

    void select_guild(int index);
    void select_channel(int index);
    void open_dm_list();
    void scroll_messages(int delta);
    void send_current_input();
    void handle_keyboard_touch(int tx, int ty);

    void avatar_worker();
    void request_avatar(const std::string &user_id, const std::string &hash);
    void drain_avatar_results();

    void request_media(const Discord::Attachment &att);
    void drain_media_results();

    void draw_guild_icon(int x, int y, const Discord::Guild &g, bool selected);
    void draw_channel_item(int x, int y, int w, const Discord::Channel &c, bool selected);
    void draw_message(int x, int &y, const Discord::Message &msg, bool group);
    SDL_Color username_color(const std::string &user_id);

    SDL_Window   *window_   = nullptr;
    SDL_Renderer *renderer_ = nullptr;
    Renderer      draw_;

    std::shared_ptr<Discord::Client>        client_;
    std::unique_ptr<Discord::RemoteAuth>    remote_auth_;

    static constexpr int QR_BUF_LEN = 420;
    uint8_t  qr_buf_[QR_BUF_LEN];
    uint8_t  qr_tmp_[QR_BUF_LEN];
    bool     qr_ok_          = false;
    std::string qr_fingerprint_;

    AppState state_       = AppState::LOADING;
    int guild_sel_        = 0;
    int channel_sel_      = 0;
    int msg_scroll_       = 0;
    bool ready_           = false;

    std::string input_text_;
    bool        input_cursor_blink_ = true;
    Uint32      cursor_tick_        = 0;

    bool        kb_caps_       = false;
    bool        vpad_touching_ = false;
    int         kb_layer_      = 0;

    std::unordered_map<std::string, Uint32> typing_users_;

    int    new_msg_count_    = 0;
    Uint32 msg_refresh_timer_ = 0;

    std::string error_msg_;

    std::unordered_map<std::string, SDL_Texture*>          avatar_cache_;
    std::unordered_map<std::string, SDL_Texture*>          media_cache_;
    std::mutex                                              avatar_mutex_;
    std::queue<std::pair<std::string, std::string>>        avatar_queue_;
    std::queue<std::pair<std::string, SDL_Surface*>>       avatar_done_;
    std::queue<std::pair<std::string, std::string>>        media_queue_;
    std::queue<std::pair<std::string, SDL_Surface*>>       media_done_;
    std::thread                                            avatar_thread_;
    std::atomic<bool>                                      avatar_stop_{false};

    Uint32 last_frame_    = 0;
};

}
