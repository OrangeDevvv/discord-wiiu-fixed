#pragma once
#include <string>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>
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

struct RichTok {
    std::string text;
    std::string key;
    std::string url;
    int  w            = 0;
    bool space_before = false;
    int  kind         = 0;
};
using RichLine = std::vector<RichTok>;

struct RichCache {
    std::string           content;
    int                   w    = 0;
    TTF_Font             *font = nullptr;
    std::vector<RichLine> lines;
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
    void handle_touch(bool touching, int tx, int ty);
    void handle_tap(int x, int y);

    void render_login();
    void render_loading();
    void render_guild_list();
    void render_channel_list();
    void render_chat();
    void render_keyboard();
    void render_input_box();
    void render_header();

    void select_guild(int entry);
    void select_channel_row(int row);
    void open_channel(int index);
    void open_dm_list();
    void scroll_messages(int delta);
    void send_current_input();
    void begin_typing();
    void begin_reply();
    void react_focused();
    void delete_focused();
    void set_status(const std::string &msg);
    const Discord::Message *focused_message() const;
    std::vector<int> visible_channel_rows() const;
    void handle_keyboard_touch(int tx, int ty);

    void avatar_worker();
    void request_avatar(const std::string &user_id, const std::string &hash);
    void drain_avatar_results();

    SDL_Texture *get_media(const std::string &key, const std::string &url, bool *failed = nullptr);
    void draw_embed(int x, int &y, int avail, const Discord::Message &msg, int idx, bool measure);
    void draw_reactions(int x, int &y, int avail, const Discord::Message &msg, bool measure);
    void clear_media(bool keep_emoji);
    void drain_media_results();

    std::vector<RichLine> layout_rich(const std::string &s, int max_w, TTF_Font *f);
    const std::vector<RichLine> &rich_cached(const std::string &key, const std::string &content,
                                             int w, TTF_Font *f);
    int  draw_rich(int x, int y, const std::vector<RichLine> &lines, SDL_Color col,
                   TTF_Font *f, bool measure = false, int max_lines = -1);
    void draw_emoji(int x, int y, const std::string &key, const std::string &url, int size,
                    const std::string &fallback, SDL_Color col, TTF_Font *f);
    void draw_label_centered(int x, int y, int w, int h, const std::string &label,
                             SDL_Color col, TTF_Font *f);
    std::string fit_text(const std::string &s, int w, TTF_Font *f);

    void draw_guild_icon(int x, int y, const Discord::Guild &g, bool selected, bool focus);
    void draw_channel_item(int x, int y, int w, const Discord::Channel &c, bool selected);
    void draw_message(int x, int &y, const Discord::Message &msg, bool group, bool measure);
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
    int guild_list_start_ = 0;
    int ch_list_start_    = 0;

    std::unordered_set<std::string> collapsed_cats_;

    std::string input_text_;
    bool        input_cursor_blink_ = true;
    Uint32      cursor_tick_        = 0;

    std::string reply_to_id_;
    std::string reply_to_name_;
    std::string delete_armed_id_;
    Uint32      delete_armed_tick_ = 0;
    std::string status_msg_;
    Uint32      status_tick_       = 0;

    bool        kb_caps_       = false;
    bool        vpad_touching_ = false;
    int         kb_layer_      = 0;

    bool touch_active_ = false;
    bool touch_moved_  = false;
    int  touch_x0_     = 0;
    int  touch_y0_     = 0;
    int  touch_last_y_ = 0;
    int  touch_acc_    = 0;

    std::unordered_map<std::string, Uint32> typing_users_;

    int    new_msg_count_    = 0;
    Uint32 msg_refresh_timer_ = 0;

    std::string error_msg_;

    std::unordered_map<std::string, SDL_Texture*>          avatar_cache_;
    std::unordered_map<std::string, SDL_Texture*>          media_cache_;
    std::unordered_set<std::string>                        media_failed_;
    std::unordered_map<std::string, RichCache>             rich_cache_;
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
