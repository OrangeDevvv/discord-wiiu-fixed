#include "app.h"
#include "../discord/net_mutex.h"
#include <whb/proc.h>
#include <whb/log.h>
#include <coreinit/time.h>
#include <coreinit/thread.h>
#include <coreinit/memory.h>
#include <curl/curl.h>
#include <png.h>
#include <malloc.h>
#include <cstring>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <algorithm>
#include <chrono>
#include <unordered_map>
#include <sstream>
#include <iomanip>
#include <vector>
#include <sys/stat.h>
#include <qrcodegen/qrcodegen.h>

static const char *FONT_PATHS[] = {
    "/vol/external01/wiiu/discord_wiiu/font.ttf",
    "/vol/external01/wiiu/font.ttf",
    "romfs:/font.ttf",
    nullptr
};

static size_t avatar_dl_write(char *ptr, size_t size, size_t nmemb, void *ud) {
    auto *s = static_cast<std::string *>(ud);
    s->append(ptr, size * nmemb);
    return size * nmemb;
}

struct PngMemSrc { const uint8_t *buf; size_t pos, len; };

static void png_read_mem_cb(png_structp p, png_bytep out, png_size_t n) {
    auto *m = static_cast<PngMemSrc *>(png_get_io_ptr(p));
    if (m->pos + n > m->len) { png_error(p, "eof"); return; }
    memcpy(out, m->buf + m->pos, n);
    m->pos += n;
}

static const char *MEDIA_CACHE_DIR  = "/vol/external01/wiiu/discord_wiiu/media";
static const int   MEDIA_MAX_W      = 200;
static const int   MEDIA_MAX_H      = 90;
static const int   MEDIA_MAX_BYTES  = 1024 * 1024;

static std::string infer_content_type(const std::string &filename) {
    size_t dot = filename.rfind('.');
    if (dot == std::string::npos) return {};
    std::string ext = filename.substr(dot + 1);
    for (char &c : ext) c = (char)tolower((unsigned char)c);
    if (ext == "png")              return "image/png";
    if (ext == "jpg" || ext == "jpeg") return "image/jpeg";
    if (ext == "gif")              return "image/gif";
    if (ext == "webp")             return "image/webp";
    if (ext == "mp4" || ext == "m4v") return "video/mp4";
    if (ext == "mov")              return "video/quicktime";
    if (ext == "webm")             return "video/webm";
    if (ext == "mkv")              return "video/x-matroska";
    if (ext == "mp3")              return "audio/mpeg";
    if (ext == "ogg")              return "audio/ogg";
    if (ext == "wav")              return "audio/wav";
    if (ext == "flac")             return "audio/flac";
    if (ext == "m4a")              return "audio/mp4";
    return {};
}

static std::string format_bytes(int bytes) {
    char buf[32];
    if (bytes >= 1024 * 1024)
        snprintf(buf, sizeof(buf), "%.1f MB", bytes / (1024.0 * 1024.0));
    else if (bytes >= 1024)
        snprintf(buf, sizeof(buf), "%.0f KB", bytes / 1024.0);
    else
        snprintf(buf, sizeof(buf), "%d B", bytes);
    return buf;
}

static SDL_Surface *decode_png(const void *data, size_t size, bool circle_mask) {
    if (size < 8 || png_sig_cmp(static_cast<const png_byte *>(data), 0, 8) != 0)
        return nullptr;

    PngMemSrc ms = { static_cast<const uint8_t *>(data), 8, size };
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING,
                                             nullptr, nullptr, nullptr);
    if (!png) return nullptr;

    png_infop info = png_create_info_struct(png);
    if (!info) { png_destroy_read_struct(&png, nullptr, nullptr); return nullptr; }

    if (setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, nullptr);
        return nullptr;
    }

    png_set_read_fn(png, &ms, png_read_mem_cb);
    png_set_sig_bytes(png, 8);
    png_read_info(png, info);

    int w  = (int)png_get_image_width(png, info);
    int h  = (int)png_get_image_height(png, info);
    png_byte ct = png_get_color_type(png, info);
    png_byte bd = png_get_bit_depth(png, info);

    if (bd == 16)                             png_set_strip_16(png);
    if (ct == PNG_COLOR_TYPE_PALETTE)         png_set_palette_to_rgb(png);
    if (ct == PNG_COLOR_TYPE_GRAY && bd < 8)  png_set_expand_gray_1_2_4_to_8(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
    if (ct == PNG_COLOR_TYPE_GRAY || ct == PNG_COLOR_TYPE_GRAY_ALPHA)
        png_set_gray_to_rgb(png);
    if (!(ct & PNG_COLOR_MASK_ALPHA))         png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
    png_read_update_info(png, info);

    SDL_Surface *surf = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32,
                                                       SDL_PIXELFORMAT_RGBA32);
    if (!surf) { png_destroy_read_struct(&png, &info, nullptr); return nullptr; }

    SDL_LockSurface(surf);
    std::vector<png_bytep> rows(h);
    for (int i = 0; i < h; i++)
        rows[i] = static_cast<png_bytep>(static_cast<uint8_t *>(surf->pixels)
                                         + i * surf->pitch);
    png_read_image(png, rows.data());

    if (circle_mask) {
        int cx = w / 2, cy = h / 2, r2 = std::min(cx, cy);
        r2 = r2 * r2;
        for (int py = 0; py < h; py++) {
            uint8_t *row = static_cast<uint8_t *>(surf->pixels) + py * surf->pitch;
            for (int px = 0; px < w; px++) {
                int dx = px - cx, dy = py - cy;
                if (dx*dx + dy*dy > r2) row[px * 4 + 3] = 0;
            }
        }
    }
    SDL_UnlockSurface(surf);

    png_destroy_read_struct(&png, &info, nullptr);
    return surf;
}

static SDL_Surface *decode_png_circle(const void *data, size_t size) {
    return decode_png(data, size, true);
}
static SDL_Surface *decode_png_rect(const void *data, size_t size) {
    return decode_png(data, size, false);
}

namespace UI {

App::App(std::shared_ptr<Discord::Client> client) : client_(client) {
    if (client_) wire_callbacks();
}

void App::wire_callbacks() {
    client_->on_ready = [this]() {
        ready_ = true;
        state_ = AppState::GUILD_LIST;
        client_->fetch_guilds();
    };
    client_->on_message_create = [this](const Discord::Message &) {
        if (msg_scroll_ > 0) new_msg_count_++;
    };
    client_->on_typing_start = [this](const Discord::TypingEvent &ev) {
        if (ev.channel_id == client_->state().selected_channel_id)
            typing_users_[ev.user_id] = SDL_GetTicks() + 8000;
    };
}

void App::save_token_to_disk(const std::string &token) {
    static const char *paths[] = {
        "/vol/external01/wiiu/discord_token.txt",
        "/vol/external01/discord_token.txt",
        nullptr,
    };
    for (int i = 0; paths[i]; i++) {
        FILE *f = fopen(paths[i], "w");
        if (!f) continue;
        fputs(token.c_str(), f);
        fclose(f);
        WHBLogPrintf("Token saved to %s", paths[i]);
        return;
    }
    WHBLogPrint("WARNING: could not save token to SD card");
}

App::~App() { teardown(); }

bool App::setup_sdl() {
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
    window_ = SDL_CreateWindow(
        "Discord Wii U",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        SCREEN_W, SCREEN_H,
        SDL_WINDOW_SHOWN);
    if (!window_) {
        WHBLogPrintf("SDL_CreateWindow: %s", SDL_GetError());
        return false;
    }

    renderer_ = SDL_CreateRenderer(window_, -1,
        SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer_) {
        WHBLogPrintf("SDL_CreateRenderer: %s", SDL_GetError());
        return false;
    }

    SDL_RenderSetLogicalSize(renderer_, L_W, L_H);
    draw_.init(renderer_);
    return true;
}

bool App::load_fonts(const char *path) {
    draw_.font_sm   = TTF_OpenFont(path, FONT_SIZE_SM);
    draw_.font_md   = TTF_OpenFont(path, FONT_SIZE_MD);
    draw_.font_lg   = TTF_OpenFont(path, FONT_SIZE_LG);
    draw_.font_bold = TTF_OpenFont(path, FONT_SIZE_MD);
    if (draw_.font_bold) TTF_SetFontStyle(draw_.font_bold, TTF_STYLE_BOLD);
    return draw_.font_md != nullptr;
}

void App::teardown() {

    if (remote_auth_) {
        remote_auth_->stop();
        remote_auth_.reset();
    }

    avatar_stop_.store(true);
    if (avatar_thread_.joinable()) avatar_thread_.join();

    {
        std::lock_guard<std::mutex> lock(avatar_mutex_);
        while (!avatar_done_.empty()) {
            auto [id, surf] = avatar_done_.front();
            avatar_done_.pop();
            if (surf) SDL_FreeSurface(surf);
        }
        while (!media_done_.empty()) {
            auto [id, surf] = media_done_.front();
            media_done_.pop();
            if (surf) SDL_FreeSurface(surf);
        }
    }
    for (auto &[id, tex] : avatar_cache_) {
        if (tex) SDL_DestroyTexture(tex);
    }
    avatar_cache_.clear();
    for (auto &[id, tex] : media_cache_) {
        if (tex) SDL_DestroyTexture(tex);
    }
    media_cache_.clear();

    draw_.destroy();
    if (renderer_) { SDL_DestroyRenderer(renderer_); renderer_ = nullptr; }
    if (window_)   { SDL_DestroyWindow(window_);     window_   = nullptr; }
}

void App::run() {
    if (!setup_sdl()) return;

    if (client_) {
        avatar_stop_.store(false);
        avatar_thread_ = std::thread(&App::avatar_worker, this);
    }

    if (!client_) {
        state_ = AppState::LOGIN;
        remote_auth_ = std::make_unique<Discord::RemoteAuth>();
        remote_auth_->start();
        WHBLogPrint("App: starting Remote Auth login");
    }

    bool fonts_ok = false;
    for (int i = 0; FONT_PATHS[i]; i++) {
        if (load_fonts(FONT_PATHS[i])) { fonts_ok = true; break; }
    }
    if (!fonts_ok) {

        void *sys_font = nullptr;
        uint32_t sys_size = 0;
        if (OSGetSharedData(OS_SHAREDDATATYPE_FONT_STANDARD, 0, &sys_font, &sys_size) &&
            sys_font && sys_size) {
            auto open_sys = [&](int pt) {
                return TTF_OpenFontRW(SDL_RWFromConstMem(sys_font, (int)sys_size), 1, pt);
            };
            draw_.font_sm   = open_sys(FONT_SIZE_SM);
            draw_.font_md   = open_sys(FONT_SIZE_MD);
            draw_.font_lg   = open_sys(FONT_SIZE_LG);
            draw_.font_bold = open_sys(FONT_SIZE_MD);
            if (draw_.font_bold) TTF_SetFontStyle(draw_.font_bold, TTF_STYLE_BOLD);
            fonts_ok = draw_.font_md != nullptr;
            if (fonts_ok) WHBLogPrint("Using Wii U system font fallback");
        }
    }
    if (!fonts_ok) {
        WHBLogPrint("No font found. Place font.ttf at /vol/external01/wiiu/discord_wiiu/font.ttf");
        state_ = AppState::ERROR;
        error_msg_ = "Missing font.ttf\nPlace font at:\n/vol/external01/wiiu/discord_wiiu/font.ttf";
    }

    SDL_StopTextInput();
    last_frame_ = SDL_GetTicks();

    if (client_ && fonts_ok) {
        render();
        if (!client_->init()) {
            WHBLogPrint("Discord client init failed");
            error_msg_ = "Could not connect to Discord.\nCheck your network and token,\nthen restart the app.";
            state_ = AppState::ERROR;
        }
    }

    while (WHBProcIsRunning()) {
        update();
        render();

        Uint32 now = SDL_GetTicks();
        int elapsed = (int)(now - last_frame_);
        if (elapsed < 16) SDL_Delay(16 - elapsed);
        last_frame_ = SDL_GetTicks();
    }

    teardown();
}

static uint32_t mem2_total_kb() {
    static uint32_t kb = 0;
    if (!kb) {
        uint32_t addr = 0, size = 0;
        OSGetMemBound(OS_MEM2, &addr, &size);
        kb = size / 1024;
    }
    return kb;
}

static void log_memory_stats() {
    struct mallinfo mi = mallinfo();
    uint32_t total_kb = mem2_total_kb();

    WHBLogPrintf("MEM: used=%uKB arena=%uKB | MEM2 total=%uKB free~%uKB",
                 (unsigned)mi.uordblks / 1024,
                 (unsigned)mi.arena    / 1024,
                 total_kb,
                 total_kb > (unsigned)mi.arena / 1024
                     ? total_kb - (unsigned)mi.arena / 1024 : 0);
}

void App::update() {

    if (state_ == AppState::LOGIN && remote_auth_) {
        auto ra = remote_auth_->state();
        if (ra == Discord::RemoteAuthState::DONE) {
            std::string tok = remote_auth_->token();
            remote_auth_->stop();
            remote_auth_.reset();

            save_token_to_disk(tok);

            client_ = std::make_shared<Discord::Client>(tok);
            wire_callbacks();

            avatar_stop_.store(false);
            avatar_thread_ = std::thread(&App::avatar_worker, this);

            if (!client_->init()) {
                error_msg_ = "Discord init failed after login";
                state_ = AppState::ERROR;
            } else {
                state_ = AppState::LOADING;
            }
        }

        handle_sdl_events();
        return;
    }

    if (client_) {

        client_->poll();

        client_->drain_channel_result();
        client_->drain_message_result();
    }

    drain_avatar_results();
    drain_media_results();

    if (state_ == AppState::CHAT && msg_scroll_ == 0 &&
        !client_->is_messages_loading()) {
        Uint32 now_t = SDL_GetTicks();
        if (msg_refresh_timer_ == 0) {
            msg_refresh_timer_ = now_t;
        } else if (now_t - msg_refresh_timer_ >= 30000) {
            const std::string &ch = client_->state().selected_channel_id;
            if (!ch.empty()) client_->request_messages_refresh(ch, 50);
            msg_refresh_timer_ = now_t;
        }
    }

    {
        static Uint32 mem_log_timer = 0;
        Uint32 now = SDL_GetTicks();
        if (now - mem_log_timer >= 5000) {
            log_memory_stats();
            mem_log_timer = now;
        }
    }

    handle_sdl_events();
    handle_vpad();

    Uint32 now = SDL_GetTicks();
    for (auto it = typing_users_.begin(); it != typing_users_.end(); ) {
        if (now > it->second) it = typing_users_.erase(it);
        else ++it;
    }

    if (now - cursor_tick_ > 500) {
        input_cursor_blink_ = !input_cursor_blink_;
        cursor_tick_ = now;
    }
}

static char keycode_to_char(SDL_Keycode k, SDL_Keymod mod) {
    bool shift = (mod & KMOD_SHIFT) != 0;
    bool caps  = (mod & KMOD_CAPS)  != 0;
    bool upper = shift ^ caps;
    if (k >= SDLK_a && k <= SDLK_z)
        return upper ? (char)('A' + (k - SDLK_a)) : (char)('a' + (k - SDLK_a));
    if (!shift) {
        if (k >= SDLK_0 && k <= SDLK_9) return (char)k;
        switch (k) {
            case SDLK_SPACE:        return ' ';
            case SDLK_MINUS:        return '-';
            case SDLK_EQUALS:       return '=';
            case SDLK_LEFTBRACKET:  return '[';
            case SDLK_RIGHTBRACKET: return ']';
            case SDLK_BACKSLASH:    return '\\';
            case SDLK_SEMICOLON:    return ';';
            case SDLK_QUOTE:        return '\'';
            case SDLK_COMMA:        return ',';
            case SDLK_PERIOD:       return '.';
            case SDLK_SLASH:        return '/';
            case SDLK_BACKQUOTE:    return '`';
            default: break;
        }
    } else {
        switch (k) {
            case SDLK_1: return '!'; case SDLK_2: return '@';
            case SDLK_3: return '#'; case SDLK_4: return '$';
            case SDLK_5: return '%'; case SDLK_6: return '^';
            case SDLK_7: return '&'; case SDLK_8: return '*';
            case SDLK_9: return '('; case SDLK_0: return ')';
            case SDLK_MINUS:        return '_';
            case SDLK_EQUALS:       return '+';
            case SDLK_LEFTBRACKET:  return '{';
            case SDLK_RIGHTBRACKET: return '}';
            case SDLK_BACKSLASH:    return '|';
            case SDLK_SEMICOLON:    return ':';
            case SDLK_QUOTE:        return '"';
            case SDLK_COMMA:        return '<';
            case SDLK_PERIOD:       return '>';
            case SDLK_SLASH:        return '?';
            case SDLK_BACKQUOTE:    return '~';
            default: break;
        }
    }
    return 0;
}

void App::handle_sdl_events() {
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) {
            WHBProcStopRunning();
            return;
        }

        if (ev.type == SDL_KEYDOWN) {
            SDL_Keycode k  = ev.key.keysym.sym;
            SDL_Keymod  md = (SDL_Keymod)ev.key.keysym.mod;
            if (state_ == AppState::TYPING) {
                if (k == SDLK_BACKSPACE) {
                    if (!input_text_.empty()) {
                        size_t len = input_text_.size();
                        while (len > 0 && (input_text_[len-1] & 0xC0) == 0x80) len--;
                        if (len > 0) len--;
                        input_text_.resize(len);
                    }
                } else if (k == SDLK_RETURN || k == SDLK_KP_ENTER) {
                    send_current_input();
                } else if (k == SDLK_ESCAPE) {
                    state_ = AppState::CHAT;
                    input_text_.clear();
                } else {
                    char c = keycode_to_char(k, md);
                    if (c) input_text_ += c;
                }
            } else {
                if (k == SDLK_UP)       scroll_messages(1);
                if (k == SDLK_DOWN)     scroll_messages(-1);
                if (k == SDLK_PAGEUP)   scroll_messages(10);
                if (k == SDLK_PAGEDOWN) scroll_messages(-10);
                if (k == SDLK_RETURN && state_ == AppState::CHAT) {
                    state_ = AppState::TYPING;
                    input_text_.clear();
                }
            }
        }
    }
}

static bool vpad_first = true;

static const int GU_ITEM_H   = 28;
static const int GU_LIST_Y   = 39;
static const int GU_LIST_BOT = L_H - 5;
static const int CH_ITEM_H   = 17;
static const int CH_LIST_Y   = HEADER_H + 4;
static const int CH_LIST_BOT = L_H - 4;
static const int EMOJI_SZ    = 12;

void App::set_status(const std::string &msg) {
    status_msg_  = msg;
    status_tick_ = SDL_GetTicks();
}

std::vector<int> App::visible_channel_rows() const {
    std::vector<int> rows;
    if (!client_) return rows;
    const auto &chs = client_->state().channels;
    rows.reserve(chs.size());
    for (int i = 0; i < (int)chs.size(); i++) {
        const auto &c = chs[i];
        if (c.type != Discord::ChannelType::GUILD_CATEGORY && !c.parent_id.empty() &&
            collapsed_cats_.count(c.parent_id))
            continue;
        rows.push_back(i);
    }
    return rows;
}

const Discord::Message *App::focused_message() const {
    if (!client_) return nullptr;
    const auto &msgs = client_->state().messages;
    if (msgs.empty()) return nullptr;
    int idx = (int)msgs.size() - 1 - msg_scroll_;
    idx = std::clamp(idx, 0, (int)msgs.size() - 1);
    return &msgs[idx];
}

void App::begin_typing() {
    state_ = AppState::TYPING;
    input_text_.clear();
    kb_caps_  = false;
    kb_layer_ = 0;
}

void App::begin_reply() {
    const Discord::Message *m = focused_message();
    if (!m) return;
    reply_to_id_   = m->id;
    reply_to_name_ = m->author.global_name.empty() ? m->author.username : m->author.global_name;
    begin_typing();
}

void App::react_focused() {
    const Discord::Message *m = focused_message();
    if (!m || !client_) return;
    client_->add_reaction(m->channel_id.empty() ? client_->state().selected_channel_id : m->channel_id,
                          m->id, "%F0%9F%91%8D");
    set_status("Reacted");
}

void App::delete_focused() {
    const Discord::Message *m = focused_message();
    if (!m || !client_) return;
    if (m->author.id != client_->state().self.id) {
        set_status("You can only delete your own messages");
        return;
    }
    Uint32 now = SDL_GetTicks();
    if (delete_armed_id_ == m->id && now - delete_armed_tick_ < 3000) {
        client_->delete_message(m->channel_id.empty() ? client_->state().selected_channel_id : m->channel_id,
                                m->id);
        delete_armed_id_.clear();
        set_status("Deleted");
    } else {
        delete_armed_id_   = m->id;
        delete_armed_tick_ = now;
        set_status("Press L again to delete");
    }
}

void App::handle_vpad() {
    if (state_ == AppState::LOGIN) return;

    VPADStatus vpad;
    VPADReadError err = VPAD_READ_SUCCESS;
    VPADRead(VPAD_CHAN_0, &vpad, 1, &err);
    if (err != VPAD_READ_SUCCESS && err != VPAD_READ_NO_SAMPLES) return;

    if (vpad_first) { vpad_first = false; return; }

    uint32_t pressed = vpad.trigger;

    VPADTouchData tp;
    VPADGetTPCalibratedPointEx(VPAD_CHAN_0, VPAD_TP_1280X720, &tp, &vpad.tpFiltered1);
    bool touching = tp.touched != 0 && tp.validity == VPAD_VALID;
    int  tx = (int)tp.x / SCALE;
    int  ty = (int)tp.y / SCALE;

    if (state_ == AppState::TYPING) {
        if (pressed & VPAD_BUTTON_B) {
            state_ = AppState::CHAT;
            input_text_.clear();
            reply_to_id_.clear();
        }
        if (pressed & VPAD_BUTTON_PLUS) send_current_input();
        if (pressed & VPAD_BUTTON_X)    kb_layer_ = (kb_layer_ == 3) ? 0 : 3;

        if (touching && !vpad_touching_) handle_keyboard_touch(tx, ty);
        vpad_touching_ = touching;
        return;
    }
    vpad_touching_ = false;

    if (!client_) return;

    int guild_entries = (int)client_->state().guilds.size() + 1;
    int rows          = (int)visible_channel_rows().size();

    if (pressed & VPAD_BUTTON_UP) {
        if (state_ == AppState::GUILD_LIST)        guild_sel_ = std::max(0, guild_sel_ - 1);
        else if (state_ == AppState::CHANNEL_LIST) channel_sel_ = std::max(0, channel_sel_ - 1);
        else if (state_ == AppState::CHAT)         scroll_messages(1);
    }
    if (pressed & VPAD_BUTTON_DOWN) {
        if (state_ == AppState::GUILD_LIST)        guild_sel_ = std::min(guild_entries - 1, guild_sel_ + 1);
        else if (state_ == AppState::CHANNEL_LIST) channel_sel_ = std::max(0, std::min(rows - 1, channel_sel_ + 1));
        else if (state_ == AppState::CHAT)         scroll_messages(-1);
    }

    if (pressed & VPAD_BUTTON_A) {
        if (state_ == AppState::GUILD_LIST)        select_guild(guild_sel_);
        else if (state_ == AppState::CHANNEL_LIST) select_channel_row(channel_sel_);
        else if (state_ == AppState::CHAT)         react_focused();
    }

    if (pressed & VPAD_BUTTON_B) {
        if (state_ == AppState::CHAT)              state_ = AppState::CHANNEL_LIST;
        else if (state_ == AppState::CHANNEL_LIST) state_ = AppState::GUILD_LIST;
    }

    if (state_ == AppState::CHAT) {
        if (pressed & VPAD_BUTTON_Y) { reply_to_id_.clear(); begin_typing(); }
        if (pressed & VPAD_BUTTON_X) begin_reply();
        if (pressed & VPAD_BUTTON_L) delete_focused();
        if (pressed & VPAD_BUTTON_ZL) scroll_messages(5);
        if (pressed & VPAD_BUTTON_ZR) scroll_messages(-5);
        if (pressed & VPAD_BUTTON_PLUS) {
            const std::string &ch = client_->state().selected_channel_id;
            if (!ch.empty()) client_->request_messages_refresh(ch, 50);
            set_status("Refreshing...");
        }
    }

    if (pressed & VPAD_BUTTON_LEFT) {
        if (state_ == AppState::CHAT || state_ == AppState::CHANNEL_LIST)
            state_ = AppState::GUILD_LIST;
    }
    if (pressed & VPAD_BUTTON_RIGHT) {
        if (state_ == AppState::GUILD_LIST) state_ = AppState::CHANNEL_LIST;
    }

    if (pressed & VPAD_BUTTON_MINUS) open_dm_list();

    handle_touch(touching, tx, ty);
}

void App::handle_touch(bool touching, int tx, int ty) {
    if (touching && !touch_active_) {
        touch_active_ = true;
        touch_moved_  = false;
        touch_x0_     = tx;
        touch_y0_     = ty;
        touch_last_y_ = ty;
        touch_acc_    = 0;
    } else if (touching && touch_active_) {
        if (std::abs(ty - touch_y0_) > 6 || std::abs(tx - touch_x0_) > 6) touch_moved_ = true;
        if (state_ == AppState::CHAT && touch_moved_ && touch_x0_ >= CHAT_X) {
            touch_acc_ += ty - touch_last_y_;
            const int step = 14;
            while (touch_acc_ >= step)  { scroll_messages(1);  touch_acc_ -= step; }
            while (touch_acc_ <= -step) { scroll_messages(-1); touch_acc_ += step; }
        }
        touch_last_y_ = ty;
    } else if (!touching && touch_active_) {
        touch_active_ = false;
        if (!touch_moved_) handle_tap(touch_x0_, touch_y0_);
    }
}

void App::handle_tap(int x, int y) {
    if (!client_) return;

    if (x < GUILD_BAR_W) {
        if (y < GU_LIST_Y - 4) {
            select_guild(0);
        } else if (y >= GU_LIST_Y) {
            int gi = guild_list_start_ + (y - GU_LIST_Y) / GU_ITEM_H;
            if (gi >= 0 && gi < (int)client_->state().guilds.size()) select_guild(gi + 1);
        }
        return;
    }

    if (x < CHAT_X) {
        if (y >= CH_LIST_Y) {
            auto rows = visible_channel_rows();
            int row = ch_list_start_ + (y - CH_LIST_Y) / CH_ITEM_H;
            if (row >= 0 && row < (int)rows.size()) {
                channel_sel_ = row;
                select_channel_row(row);
            }
        }
        return;
    }

    if (state_ == AppState::CHAT && y >= L_H - INPUT_H) {
        reply_to_id_.clear();
        begin_typing();
    }
}

void App::select_guild(int entry) {
    if (!client_) return;
    if (entry <= 0) { open_dm_list(); return; }
    const auto &guilds = client_->state().guilds;
    int gi = entry - 1;
    if (gi < 0 || gi >= (int)guilds.size()) return;

    guild_sel_   = entry;
    state_       = AppState::CHANNEL_LIST;
    channel_sel_ = 0;
    msg_scroll_  = 0;
    ch_list_start_ = 0;

    client_->start_channel_load(guilds[gi].id);
}

void App::select_channel_row(int row) {
    auto rows = visible_channel_rows();
    if (row < 0 || row >= (int)rows.size()) return;
    const auto &c = client_->state().channels[rows[row]];

    if (c.type == Discord::ChannelType::GUILD_CATEGORY) {
        if (collapsed_cats_.count(c.id)) collapsed_cats_.erase(c.id);
        else collapsed_cats_.insert(c.id);
        return;
    }
    if (c.type == Discord::ChannelType::GUILD_VOICE || (int)c.type == 13) {
        set_status("Voice channels are not supported");
        return;
    }
    open_channel(rows[row]);
}

void App::open_channel(int index) {
    const auto &channels = client_->state().channels;
    if (index < 0 || index >= (int)channels.size()) return;

    clear_media(true);

    state_ = AppState::CHAT;
    msg_scroll_ = 0;
    new_msg_count_ = 0;
    msg_refresh_timer_ = 0;
    reply_to_id_.clear();
    typing_users_.clear();
    bool is_heavy = (channels[index].type == Discord::ChannelType::GUILD_FORUM ||
                     channels[index].type == Discord::ChannelType::GUILD_MEDIA);
    client_->request_messages(channels[index].id, is_heavy ? 50 : 100);
}

void App::open_dm_list() {
    if (!client_) return;
    guild_sel_   = 0;
    state_       = AppState::CHANNEL_LIST;
    channel_sel_ = 0;
    ch_list_start_ = 0;
    client_->start_dm_load();
}

void App::scroll_messages(int delta) {
    const auto &msgs = client_->state().messages;
    if (msgs.empty()) return;
    msg_scroll_ = std::clamp(msg_scroll_ + delta, 0, (int)msgs.size() - 1);
    if (msg_scroll_ == 0) new_msg_count_ = 0;
}

void App::send_current_input() {
    if (input_text_.empty()) return;
    const std::string &ch = client_->state().selected_channel_id;
    if (ch.empty()) return;

    client_->send_message(ch, input_text_, reply_to_id_);
    input_text_.clear();
    reply_to_id_.clear();
    state_ = AppState::CHAT;
    msg_scroll_ = 0;
    new_msg_count_ = 0;
}

void App::request_avatar(const std::string &user_id, const std::string &hash) {
    avatar_cache_[user_id] = nullptr;
    std::lock_guard<std::mutex> lock(avatar_mutex_);
    avatar_queue_.push({user_id, hash});
}

void App::drain_avatar_results() {
    std::queue<std::pair<std::string, SDL_Surface*>> done;
    {
        std::lock_guard<std::mutex> lock(avatar_mutex_);
        std::swap(done, avatar_done_);
    }
    while (!done.empty()) {
        auto [user_id, surf] = done.front();
        done.pop();
        if (surf) {
            SDL_Texture *tex = SDL_CreateTextureFromSurface(renderer_, surf);
            SDL_FreeSurface(surf);
            if (tex) {
                SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
                avatar_cache_[user_id] = tex;
            }
        }

    }
}

static const char *AVATAR_CACHE_DIR =
    "/vol/external01/wiiu/discord_wiiu/avatars";

void App::avatar_worker() {

    mkdir(AVATAR_CACHE_DIR, 0755);

    CURL *curl = curl_easy_init();
    if (!curl) return;

    while (!avatar_stop_.load()) {
        std::pair<std::string, std::string> job;
        {
            std::lock_guard<std::mutex> lock(avatar_mutex_);
            if (!avatar_queue_.empty()) {
                job = std::move(avatar_queue_.front());
                avatar_queue_.pop();
            }
        }

        if (job.first.empty()) {

            std::pair<std::string, std::string> mjob;
            {
                std::lock_guard<std::mutex> lock(avatar_mutex_);
                if (!media_queue_.empty()) {
                    mjob = std::move(media_queue_.front());
                    media_queue_.pop();
                }
            }
            if (!mjob.first.empty()) {
                char mcache[320];
                snprintf(mcache, sizeof(mcache), "%s/%s.png",
                         MEDIA_CACHE_DIR, mjob.first.c_str());
                std::string mraw;
                FILE *mf = fopen(mcache, "rb");
                if (mf) {
                    fseek(mf, 0, SEEK_END); long msz = ftell(mf); rewind(mf);
                    if (msz > 0) { mraw.resize((size_t)msz); fread(&mraw[0], 1, msz, mf); }
                    fclose(mf);
                }
                if (mraw.empty()) {
                    curl_easy_reset(curl);
                    curl_easy_setopt(curl, CURLOPT_URL, mjob.second.c_str());
                    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, avatar_dl_write);
                    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &mraw);
                    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
                    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
                    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
                    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
                    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
                    {
                        std::lock_guard<std::mutex> net_lock(Discord::g_http_mutex);
                        curl_easy_perform(curl);
                    }
                    if (!mraw.empty()) {
                        mkdir(MEDIA_CACHE_DIR, 0755);
                        FILE *mwf = fopen(mcache, "wb");
                        if (mwf) { fwrite(mraw.data(), 1, mraw.size(), mwf); fclose(mwf); }
                    }
                }
                SDL_Surface *msurf = mraw.empty() ? nullptr
                                                  : decode_png_rect(mraw.data(), mraw.size());
                {
                    std::lock_guard<std::mutex> lock(avatar_mutex_);
                    media_done_.push({mjob.first, msurf});
                }
            } else {
                OSSleepTicks(OSMillisecondsToTicks(50));
            }
            continue;
        }

        bool is_full_url = (job.second.size() >= 8 &&
                            job.second.compare(0, 8, "https://") == 0);

        char cache_path[320];
        if (is_full_url) {
            snprintf(cache_path, sizeof(cache_path), "%s/%s_default.png",
                     AVATAR_CACHE_DIR, job.first.c_str());
        } else {

            snprintf(cache_path, sizeof(cache_path), "%s/%s_%s.png",
                     AVATAR_CACHE_DIR, job.first.c_str(), job.second.c_str());
        }

        std::string raw;
        FILE *f = fopen(cache_path, "rb");
        if (f) {
            fseek(f, 0, SEEK_END);
            long sz = ftell(f);
            rewind(f);
            if (sz > 0) {
                raw.resize((size_t)sz);
                fread(&raw[0], 1, (size_t)sz, f);
            }
            fclose(f);
        }

        if (raw.empty()) {
            std::string url = is_full_url
                ? job.second
                : ("https://cdn.discordapp.com/avatars/" +
                   job.first + "/" + job.second + ".png?size=64");
            curl_easy_reset(curl);
            curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, avatar_dl_write);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &raw);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
            curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
            curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
            curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
            {
                std::lock_guard<std::mutex> net_lock(Discord::g_http_mutex);
                curl_easy_perform(curl);
            }

            if (!raw.empty()) {
                FILE *wf = fopen(cache_path, "wb");
                if (wf) {
                    fwrite(raw.data(), 1, raw.size(), wf);
                    fclose(wf);
                }
            }
        }

        SDL_Surface *surf = raw.empty() ? nullptr
                                        : decode_png_circle(raw.data(), raw.size());
        {
            std::lock_guard<std::mutex> lock(avatar_mutex_);
            avatar_done_.push({job.first, surf});
        }

        std::pair<std::string, std::string> mjob;
        {
            std::lock_guard<std::mutex> lock(avatar_mutex_);
            if (!media_queue_.empty()) {
                mjob = std::move(media_queue_.front());
                media_queue_.pop();
            }
        }
        if (!mjob.first.empty()) {
            char mcache[320];
            snprintf(mcache, sizeof(mcache), "%s/%s.png",
                     MEDIA_CACHE_DIR, mjob.first.c_str());
            std::string mraw;
            FILE *mf = fopen(mcache, "rb");
            if (mf) {
                fseek(mf, 0, SEEK_END); long msz = ftell(mf); rewind(mf);
                if (msz > 0) { mraw.resize((size_t)msz); fread(&mraw[0], 1, msz, mf); }
                fclose(mf);
            }
            if (mraw.empty()) {
                curl_easy_reset(curl);
                curl_easy_setopt(curl, CURLOPT_URL, mjob.second.c_str());
                curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, avatar_dl_write);
                curl_easy_setopt(curl, CURLOPT_WRITEDATA, &mraw);
                curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
                curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
                curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
                curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
                curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
                {
                    std::lock_guard<std::mutex> net_lock(Discord::g_http_mutex);
                    curl_easy_perform(curl);
                }
                if (!mraw.empty()) {
                    mkdir(MEDIA_CACHE_DIR, 0755);
                    FILE *mwf = fopen(mcache, "wb");
                    if (mwf) { fwrite(mraw.data(), 1, mraw.size(), mwf); fclose(mwf); }
                }
            }
            SDL_Surface *msurf = mraw.empty() ? nullptr
                                              : decode_png_rect(mraw.data(), mraw.size());
            {
                std::lock_guard<std::mutex> lock(avatar_mutex_);
                media_done_.push({mjob.first, msurf});
            }
        }
    }

    curl_easy_cleanup(curl);
}

static bool is_emoji_cp(uint32_t cp) {
    if (cp >= 0x1F300 && cp <= 0x1FAFF) return true;
    if (cp >= 0x1F000 && cp <= 0x1F2FF) return true;
    if (cp >= 0x2600  && cp <= 0x27BF)  return true;
    if (cp >= 0x2B50  && cp <= 0x2B55)  return true;
    if (cp == 0x2B1B || cp == 0x2B1C)   return true;
    if (cp >= 0x231A  && cp <= 0x23FF)  return true;
    if (cp == 0x203C || cp == 0x2049)   return true;
    if (cp == 0x2139 || cp == 0x24C2)   return true;
    if (cp >= 0x25AA  && cp <= 0x25FE)  return true;
    if (cp == 0x2934 || cp == 0x2935)   return true;
    if (cp == 0x3030 || cp == 0x303D || cp == 0x3297 || cp == 0x3299) return true;
    return false;
}

static uint32_t utf8_next(const std::string &s, size_t &i) {
    unsigned char c = (unsigned char)s[i];
    uint32_t cp = c;
    int extra = 0;
    if (c >= 0xF0)      { cp = c & 0x07; extra = 3; }
    else if (c >= 0xE0) { cp = c & 0x0F; extra = 2; }
    else if (c >= 0xC0) { cp = c & 0x1F; extra = 1; }
    i++;
    while (extra-- > 0 && i < s.size() && ((unsigned char)s[i] & 0xC0) == 0x80) {
        cp = (cp << 6) | ((unsigned char)s[i] & 0x3F);
        i++;
    }
    return cp;
}

static std::string twemoji_name(const std::string &utf8) {
    std::string out;
    size_t i = 0;
    while (i < utf8.size()) {
        uint32_t cp = utf8_next(utf8, i);
        if (cp == 0xFE0F) continue;
        char b[16];
        snprintf(b, sizeof(b), "%x", (unsigned)cp);
        if (!out.empty()) out += "-";
        out += b;
    }
    return out;
}

static std::string twemoji_url(const std::string &name) {
    return "https://cdn.jsdelivr.net/gh/jdecked/twemoji@15.1.0/assets/72x72/" + name + ".png";
}

static std::string url_key(const std::string &url) {
    uint32_t h = 2166136261u;
    for (char c : url) { h ^= (unsigned char)c; h *= 16777619u; }
    char b[24];
    snprintf(b, sizeof(b), "u_%08x", (unsigned)h);
    return b;
}

static bool discord_media_host(const std::string &url) {
    return url.find("discordapp.net") != std::string::npos ||
           url.find("cdn.discordapp.com") != std::string::npos;
}

static std::string proxify_image(const std::string &url) {
    std::string u = url;
    size_t p = u.find("cdn.discordapp.com");
    if (p != std::string::npos) u.replace(p, 18, "media.discordapp.net");
    u += (u.find('?') == std::string::npos) ? "?" : "&";
    u += "format=png&width=240&height=240";
    return u;
}

void App::clear_media(bool keep_emoji) {
    for (auto it = media_cache_.begin(); it != media_cache_.end(); ) {
        bool emoji = it->first.size() > 1 && it->first[1] == '_' &&
                     (it->first[0] == 'e' || it->first[0] == 't');
        if (keep_emoji && emoji) { ++it; continue; }
        if (it->second) SDL_DestroyTexture(it->second);
        it = media_cache_.erase(it);
    }
    if (!keep_emoji) media_failed_.clear();
    else {
        for (auto it = media_failed_.begin(); it != media_failed_.end(); ) {
            bool emoji = it->size() > 1 && (*it)[1] == '_' && ((*it)[0] == 'e' || (*it)[0] == 't');
            if (emoji) ++it; else it = media_failed_.erase(it);
        }
    }
}

SDL_Texture *App::get_media(const std::string &key, const std::string &url, bool *failed) {
    if (failed) *failed = false;
    auto it = media_cache_.find(key);
    if (it != media_cache_.end()) {
        if (!it->second && failed && media_failed_.count(key)) *failed = true;
        return it->second;
    }
    if (media_failed_.count(key)) { if (failed) *failed = true; return nullptr; }
    media_cache_[key] = nullptr;
    std::lock_guard<std::mutex> lock(avatar_mutex_);
    media_queue_.push({key, url});
    return nullptr;
}

void App::drain_media_results() {
    std::queue<std::pair<std::string, SDL_Surface*>> done;
    {
        std::lock_guard<std::mutex> lock(avatar_mutex_);
        std::swap(done, media_done_);
    }
    while (!done.empty()) {
        auto [key, surf] = done.front();
        done.pop();
        if (surf) {
            SDL_Texture *tex = SDL_CreateTextureFromSurface(renderer_, surf);
            SDL_FreeSurface(surf);
            if (tex) {
                SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
                media_cache_[key] = tex;
            } else {
                media_cache_[key] = nullptr;
                media_failed_.insert(key);
            }
        } else {
            media_cache_[key] = nullptr;
            media_failed_.insert(key);
        }
    }
    if (media_cache_.size() > 260) clear_media(false);
}

std::string App::fit_text(const std::string &s, int w, TTF_Font *f) {
    std::string t = s;
    for (char &c : t) if (c == '\n' || c == '\r') c = ' ';
    if (draw_.text_width(t, f) <= w) return t;
    while (!t.empty() && draw_.text_width(t + "...", f) > w) {
        size_t len = t.size() - 1;
        while (len > 0 && ((unsigned char)t[len] & 0xC0) == 0x80) len--;
        t.resize(len);
    }
    return t + "...";
}

void App::draw_label_centered(int x, int y, int w, int h, const std::string &label,
                              SDL_Color col, TTF_Font *f) {
    int tw = draw_.text_width(label, f);
    int th = draw_.text_height(f);
    draw_.draw_text(x + (w - tw) / 2, y + (h - th) / 2, label, col, f);
}

std::vector<RichLine> App::layout_rich(const std::string &s, int max_w, TTF_Font *f) {
    std::vector<RichLine> out;
    RichLine cur;
    int cx = 0;
    bool pending_space = false;
    int sw = draw_.text_width(" ", f);

    auto push = [&](RichTok t) {
        int need = t.w + ((pending_space && !cur.empty()) ? sw : 0);
        if (!cur.empty() && cx + need > max_w) {
            out.push_back(cur);
            cur.clear();
            cx = 0;
            pending_space = false;
            need = t.w;
        }
        t.space_before = pending_space && !cur.empty();
        cx += need;
        cur.push_back(std::move(t));
        pending_space = false;
    };

    auto newline = [&]() {
        out.push_back(cur);
        cur.clear();
        cx = 0;
        pending_space = false;
    };

    std::string word;
    auto flush_word = [&]() {
        if (word.empty()) return;
        int kind = (word.compare(0, 7, "http://") == 0 || word.compare(0, 8, "https://") == 0) ? 3 : 0;
        int w = draw_.text_width(word, f);
        if (w <= max_w) {
            RichTok t; t.text = word; t.w = w; t.kind = kind;
            push(t);
        } else {
            std::string piece;
            size_t i = 0;
            while (i < word.size()) {
                size_t j = i;
                utf8_next(word, j);
                std::string next = piece + word.substr(i, j - i);
                if (!piece.empty() && draw_.text_width(next, f) > max_w) {
                    RichTok t; t.text = piece; t.w = draw_.text_width(piece, f); t.kind = kind;
                    push(t);
                    newline();
                    piece = word.substr(i, j - i);
                } else {
                    piece = next;
                }
                i = j;
            }
            if (!piece.empty()) {
                RichTok t; t.text = piece; t.w = draw_.text_width(piece, f); t.kind = kind;
                push(t);
            }
        }
        word.clear();
    };

    auto push_special = [&](const std::string &text, int kind) {
        flush_word();
        RichTok t; t.text = text; t.w = draw_.text_width(text, f); t.kind = kind;
        push(t);
    };

    auto push_emoji = [&](const std::string &key, const std::string &url, const std::string &fb) {
        flush_word();
        RichTok t; t.text = fb; t.key = key; t.url = url; t.w = EMOJI_SZ; t.kind = 1;
        push(t);
    };

    size_t i = 0, n = s.size();
    while (i < n) {
        unsigned char c = (unsigned char)s[i];

        if (c == '\n') { flush_word(); newline(); i++; continue; }
        if (c == ' ' || c == '\t' || c == '\r') { flush_word(); pending_space = true; i++; continue; }

        if ((c == '*' && i + 1 < n && s[i+1] == '*') ||
            (c == '|' && i + 1 < n && s[i+1] == '|') ||
            (c == '~' && i + 1 < n && s[i+1] == '~')) { i += 2; continue; }
        if (c == '`') { i++; continue; }

        if (c == '<') {
            size_t e = s.find('>', i);
            if (e != std::string::npos && e - i <= 80) {
                std::string inner = s.substr(i + 1, e - i - 1);
                bool done = false;
                if (inner.size() > 3 && (inner[0] == ':' || (inner[0] == 'a' && inner[1] == ':'))) {
                    size_t c1 = inner.find(':');
                    size_t c2 = inner.find(':', c1 + 1);
                    if (c2 != std::string::npos) {
                        std::string name = inner.substr(c1 + 1, c2 - c1 - 1);
                        std::string id   = inner.substr(c2 + 1);
                        bool digits = !id.empty();
                        for (char ch : id) if (ch < '0' || ch > '9') digits = false;
                        if (digits) {
                            push_emoji("e_" + id,
                                       "https://cdn.discordapp.com/emojis/" + id + ".png?size=48",
                                       ":" + name + ":");
                            done = true;
                        }
                    }
                } else if (inner.size() > 1 && inner[0] == '@' && inner[1] == '&') {
                    push_special("@role", 2);
                    done = true;
                } else if (inner.size() > 1 && inner[0] == '@') {
                    std::string id = inner.substr(inner[1] == '!' ? 2 : 1);
                    std::string name = client_ ? client_->display_name_for(id) : std::string();
                    push_special("@" + (name.empty() ? std::string("user") : name), 2);
                    done = true;
                } else if (inner.size() > 1 && inner[0] == '#') {
                    std::string id = inner.substr(1);
                    std::string name = "channel";
                    if (client_) for (auto &ch : client_->state().channels)
                        if (ch.id == id) { name = ch.name; break; }
                    push_special("#" + name, 2);
                    done = true;
                } else if (inner.compare(0, 2, "t:") == 0) {
                    push_special("[time]", 2);
                    done = true;
                } else if (inner.compare(0, 4, "http") == 0 && inner.find(' ') == std::string::npos) {
                    word = inner;
                    flush_word();
                    done = true;
                }
                if (done) { i = e + 1; continue; }
            }
        }

        if (c >= 0x80) {
            size_t j = i;
            uint32_t cp = utf8_next(s, j);
            bool ri = cp >= 0x1F1E6 && cp <= 0x1F1FF;
            if (is_emoji_cp(cp) || ri) {
                size_t k = j;
                if (ri && k < n) {
                    size_t k2 = k;
                    uint32_t cp2 = utf8_next(s, k2);
                    if (cp2 >= 0x1F1E6 && cp2 <= 0x1F1FF) k = k2;
                }
                while (k < n) {
                    size_t k2 = k;
                    uint32_t nx = utf8_next(s, k2);
                    if (nx == 0xFE0F || (nx >= 0x1F3FB && nx <= 0x1F3FF) || nx == 0x20E3) {
                        k = k2;
                    } else if (nx == 0x200D && k2 < n) {
                        size_t k3 = k2;
                        uint32_t after = utf8_next(s, k3);
                        if (is_emoji_cp(after) || (after >= 0x2640 && after <= 0x2642)) k = k3;
                        else break;
                    } else {
                        break;
                    }
                }
                std::string seq = s.substr(i, k - i);
                std::string name = twemoji_name(seq);
                push_emoji("t_" + name, twemoji_url(name), "");
                i = k;
                continue;
            }
            word += s.substr(i, j - i);
            i = j;
            continue;
        }

        word += (char)c;
        i++;
    }
    flush_word();
    if (!cur.empty()) out.push_back(cur);
    return out;
}

const std::vector<RichLine> &App::rich_cached(const std::string &key, const std::string &content,
                                              int w, TTF_Font *f) {
    if (rich_cache_.size() > 500) rich_cache_.clear();
    auto &rc = rich_cache_[key];
    if (rc.content != content || rc.w != w || rc.font != f || (rc.lines.empty() && !content.empty())) {
        rc.content = content;
        rc.w       = w;
        rc.font    = f;
        rc.lines   = layout_rich(content, w, f);
    }
    return rc.lines;
}

void App::draw_emoji(int x, int y, const std::string &key, const std::string &url, int size,
                     const std::string &fallback, SDL_Color col, TTF_Font *f) {
    bool failed = false;
    SDL_Texture *tex = get_media(key, url, &failed);
    if (tex) {
        SDL_Rect dst = { x, y, size, size };
        SDL_RenderCopy(renderer_, tex, nullptr, &dst);
    } else if (failed && !fallback.empty()) {
        draw_.draw_text(x, y, fallback, col, f);
    } else if (!failed) {
        draw_.fill_circle(x + size / 2, y + size / 2, size / 4, COL_BG_HOVER);
    }
}

int App::draw_rich(int x, int y, const std::vector<RichLine> &lines, SDL_Color col,
                   TTF_Font *f, bool measure, int max_lines) {
    int th = draw_.text_height(f);
    int lh = std::max(th + 1, EMOJI_SZ + 2);
    int sw = draw_.text_width(" ", f);
    int n  = (int)lines.size();
    if (max_lines >= 0 && n > max_lines) n = max_lines;
    if (!measure) {
        int cy = y;
        for (int li = 0; li < n; li++) {
            int cx = x;
            for (const auto &t : lines[li]) {
                if (t.space_before && cx > x) cx += sw;
                if (t.kind == 1) {
                    draw_emoji(cx, cy + (lh - EMOJI_SZ) / 2, t.key, t.url, EMOJI_SZ, t.text, col, f);
                } else {
                    SDL_Color c = col;
                    if (t.kind == 2) c = COL_MENTION;
                    else if (t.kind == 3) c = COL_TEXT_LINK;
                    draw_.draw_text(cx, cy + (lh - th) / 2, t.text, c, f);
                }
                cx += t.w;
            }
            cy += lh;
        }
    }
    return n * lh;
}

void App::draw_reactions(int x, int &y, int avail, const Discord::Message &msg, bool measure) {
    if (msg.reactions.empty()) return;
    const int chip_h = 14;
    int cx = x, cy = y;
    TTF_Font *f = draw_.font_sm;
    for (const auto &r : msg.reactions) {
        std::string cnt = std::to_string(r.count);
        int w = 4 + EMOJI_SZ + 3 + draw_.text_width(cnt, f) + 5;
        if (cx > x && cx + w > x + avail) { cx = x; cy += chip_h + 2; }
        if (!measure) {
            SDL_Color bg = r.me ? SDL_Color{ 55, 62, 120, 255 } : COL_BG_MED;
            draw_.fill_rounded_rect(cx, cy, w, chip_h, 3, bg);
            if (r.me) draw_.draw_rect(cx, cy, w, chip_h, COL_ACCENT, 1);
            if (!r.emoji_id.empty()) {
                draw_emoji(cx + 4, cy + (chip_h - EMOJI_SZ) / 2, "e_" + r.emoji_id,
                           "https://cdn.discordapp.com/emojis/" + r.emoji_id + ".png?size=48",
                           EMOJI_SZ, ":" + r.emoji_name + ":", COL_TEXT, f);
            } else {
                std::string name = twemoji_name(r.emoji_name);
                draw_emoji(cx + 4, cy + (chip_h - EMOJI_SZ) / 2, "t_" + name, twemoji_url(name),
                           EMOJI_SZ, r.emoji_name, COL_TEXT, f);
            }
            draw_.draw_text(cx + 4 + EMOJI_SZ + 3, cy + (chip_h - draw_.text_height(f)) / 2,
                            cnt, r.me ? COL_WHITE : COL_TEXT_MUTED, f);
        }
        cx += w + 3;
    }
    y = cy + chip_h + 3;
}

void App::draw_embed(int x, int &y, int avail, const Discord::Message &msg, int idx, bool measure) {
    const Discord::Embed &em = msg.embeds[idx];
    TTF_Font *fs = draw_.font_sm;
    TTF_Font *fb = draw_.font_bold;
    int ths = draw_.text_height(fs);
    int thb = draw_.text_height(fb);

    std::string thumb_url, thumb_key, img_url, img_key;
    if (!em.thumb_url.empty() && discord_media_host(em.thumb_url)) {
        thumb_url = proxify_image(em.thumb_url);
        thumb_key = url_key(thumb_url);
    }
    if (!em.image_url.empty() && discord_media_host(em.image_url)) {
        img_url = proxify_image(em.image_url);
        img_key = url_key(img_url);
    }

    SDL_Texture *thumb_tex = thumb_key.empty() ? nullptr : get_media(thumb_key, thumb_url);
    int thumb_w = thumb_tex ? 40 : 0;

    const int PAD = 5;
    int inner_x = x + 3 + PAD;
    int inner_w = avail - 3 - PAD * 2;
    int text_w  = inner_w - (thumb_w ? thumb_w + 4 : 0);
    if (text_w < 40) text_w = 40;

    int cy = y + 4;
    std::string base = "em" + msg.id + "_" + std::to_string(idx);

    if (!measure) {
        int ty = y;
        draw_embed(x, ty, avail, msg, idx, true);
        int h = ty - y - 3;
        SDL_Color bar = COL_BG_SELECT;
        if (em.has_color) bar = { (Uint8)((em.color >> 16) & 255), (Uint8)((em.color >> 8) & 255),
                                  (Uint8)(em.color & 255), 255 };
        draw_.fill_rounded_rect(x, y, avail, h, 3, COL_BG_MED);
        draw_.fill_rect(x, y, 3, h, bar);
    }

    if (!em.provider.empty()) {
        if (!measure) draw_.draw_text(inner_x, cy, fit_text(em.provider, text_w, fs), COL_TEXT_MUTED, fs);
        cy += ths + 1;
    }
    if (!em.author.empty()) {
        if (!measure) draw_.draw_text(inner_x, cy, fit_text(em.author, text_w, fs), COL_TEXT, fs);
        cy += ths + 1;
    }
    if (!em.title.empty()) {
        auto lines = draw_.wrap_text(em.title, text_w, fb);
        int shown = 0;
        for (auto &l : lines) {
            if (shown++ >= 2) break;
            if (!measure) draw_.draw_text(inner_x, cy, l, em.url.empty() ? COL_TEXT : COL_TEXT_LINK, fb);
            cy += thb + 1;
        }
    }
    if (!em.description.empty()) {
        const auto &dl = rich_cached(base + "d", em.description, text_w, fs);
        cy += draw_rich(inner_x, cy, dl, COL_TEXT, fs, measure, 6);
        cy += 1;
    }
    for (const auto &fl : em.fields) {
        if (!fl.name.empty()) {
            if (!measure) draw_.draw_text(inner_x, cy, fit_text(fl.name, text_w, fb), COL_TEXT, fb);
            cy += thb;
        }
        if (!fl.value.empty()) {
            const auto &vl = rich_cached(base + "f" + fl.name, fl.value, text_w, fs);
            cy += draw_rich(inner_x, cy, vl, COL_TEXT_MUTED, fs, measure, 3);
        }
        cy += 2;
    }
    if (!img_key.empty()) {
        bool failed = false;
        SDL_Texture *t = get_media(img_key, img_url, &failed);
        if (t) {
            int tw, th;
            SDL_QueryTexture(t, nullptr, nullptr, &tw, &th);
            int dw = tw, dh = th;
            int mw = std::min(inner_w, 220);
            if (dw > mw) { dh = dh * mw / dw; dw = mw; }
            if (dh > 110) { dw = dw * 110 / dh; dh = 110; }
            if (!measure) {
                SDL_Rect dst = { inner_x, cy, dw, dh };
                SDL_RenderCopy(renderer_, t, nullptr, &dst);
            }
            cy += dh + 3;
        } else if (!failed) {
            if (!measure) draw_.draw_text(inner_x, cy, "Loading image...", COL_TEXT_MUTED, fs);
            cy += ths + 2;
        }
    }
    if (!em.footer.empty()) {
        if (!measure) draw_.draw_text(inner_x, cy, fit_text(em.footer, text_w, fs), COL_TEXT_MUTED, fs);
        cy += ths + 1;
    }

    if (thumb_tex && !measure) {
        int tw, th;
        SDL_QueryTexture(thumb_tex, nullptr, nullptr, &tw, &th);
        int dw = 40, dh = 40;
        if (tw > th) dh = th * 40 / std::max(tw, 1);
        else         dw = tw * 40 / std::max(th, 1);
        SDL_Rect dst = { x + avail - PAD - dw, y + 4, dw, dh };
        SDL_RenderCopy(renderer_, thumb_tex, nullptr, &dst);
    }
    if (thumb_tex && cy < y + 4 + 42) cy = y + 4 + 42;

    y = cy + 4 + 3;
}

void App::render() {
    SDL_SetRenderDrawColor(renderer_, COL_BG_MAIN.r, COL_BG_MAIN.g, COL_BG_MAIN.b, 255);
    SDL_RenderClear(renderer_);

    switch (state_) {
        case AppState::LOGIN:
            render_login();
            break;
        case AppState::LOADING:
            render_loading();
            break;
        case AppState::ERROR:
            render_loading();
            break;
        default:
            render_guild_list();
            render_channel_list();
            render_header();
            render_chat();
            if (state_ == AppState::TYPING) render_keyboard();
            render_input_box();
            break;
    }

    SDL_RenderPresent(renderer_);
}

void App::render_login() {
    draw_.fill_rect(0, 0, L_W, L_H, COL_BG_DARK);

    draw_.fill_rect(0, 0, L_W, HEADER_H, COL_BG_MED);
    {
        const char *title = "Login with Discord";
        int tw = draw_.text_width(title, draw_.font_lg);
        draw_.draw_text((L_W - tw) / 2, (HEADER_H - draw_.text_height(draw_.font_lg)) / 2,
                        title, COL_TEXT, draw_.font_lg);
    }
    draw_.fill_rect(0, HEADER_H - 1, L_W, 1, COL_BG_DARK);

    if (!remote_auth_) return;

    auto ra = remote_auth_->state();

    if (ra == Discord::RemoteAuthState::CONNECTING) {
        const char *msg = "Connecting and generating encryption keys...";
        int tw = draw_.text_width(msg, draw_.font_md);
        draw_.draw_text((L_W - tw) / 2, L_H / 2 - 8, msg, COL_TEXT_MUTED, draw_.font_md);
        draw_.fill_rect(0, L_H - 4, L_W, 4, COL_ACCENT);
        return;
    }

    if (ra == Discord::RemoteAuthState::FAILED) {
        std::string emsg = remote_auth_->error_msg();
        if (emsg.empty()) emsg = "Login failed";
        int tw = draw_.text_width(emsg, draw_.font_md);
        draw_.draw_text((L_W - tw) / 2, L_H / 2 - 8, emsg, COL_ERROR, draw_.font_md);
        const char *hint = "Restart the app to try again";
        int hw = draw_.text_width(hint, draw_.font_sm);
        draw_.draw_text((L_W - hw) / 2, L_H / 2 + 10, hint, COL_TEXT_MUTED, draw_.font_sm);
        return;
    }

    std::string fp = remote_auth_->fingerprint();

    if (!fp.empty() && fp != qr_fingerprint_) {
        std::string url = "https://discord.com/ra/" + fp;
        qr_ok_ = qrcodegen_encodeText(url.c_str(), qr_tmp_, qr_buf_,
                                      qrcodegen_Ecc_MEDIUM,
                                      qrcodegen_VERSION_MIN, 10,
                                      qrcodegen_Mask_AUTO, true);
        qr_fingerprint_ = fp;
    }

    if (qr_ok_) {
        int size     = qrcodegen_getSize(qr_buf_);
        int border   = 4;
        int total    = size + border * 2;
        int cell     = 140 / total;
        if (cell < 2) cell = 2;
        int qr_px    = total * cell;
        int qr_x     = L_W / 2 - qr_px / 2;
        int qr_y     = HEADER_H + 10;

        SDL_SetRenderDrawColor(renderer_, 255, 255, 255, 255);
        SDL_Rect bg = { qr_x, qr_y, qr_px, qr_px };
        SDL_RenderFillRect(renderer_, &bg);

        SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
        for (int my = 0; my < size; my++) {
            for (int mx = 0; mx < size; mx++) {
                if (qrcodegen_getModule(qr_buf_, mx, my)) {
                    SDL_Rect r = {
                        qr_x + (border + mx) * cell,
                        qr_y + (border + my) * cell,
                        cell, cell
                    };
                    SDL_RenderFillRect(renderer_, &r);
                }
            }
        }

        int text_y = qr_y + qr_px + 8;

        if (ra == Discord::RemoteAuthState::WAITING_CONFIRM) {
            std::string tag = remote_auth_->user_tag();
            std::string msg = tag.empty() ? "Approve on your phone..."
                                          : "Approve login as " + tag;
            int tw = draw_.text_width(msg, draw_.font_md);
            draw_.draw_text((L_W - tw) / 2, text_y, msg, COL_MENTION, draw_.font_md);
            text_y += draw_.text_height(draw_.font_md) + 4;
        } else {
            const char *step1 = "Open Discord on your phone";
            const char *step2 = "Go to Settings > Scan QR Code";
            int w1 = draw_.text_width(step1, draw_.font_md);
            int w2 = draw_.text_width(step2, draw_.font_md);
            draw_.draw_text((L_W - w1) / 2, text_y, step1, COL_TEXT, draw_.font_md);
            text_y += draw_.text_height(draw_.font_md) + 3;
            draw_.draw_text((L_W - w2) / 2, text_y, step2, COL_TEXT_MUTED, draw_.font_sm);
            text_y += draw_.text_height(draw_.font_sm) + 4;
        }

        std::string url_hint = "discord.com/ra/" + fp.substr(0, 16) + "...";
        int uw = draw_.text_width(url_hint, draw_.font_sm);
        draw_.draw_text((L_W - uw) / 2, text_y, url_hint, COL_TEXT_MUTED, draw_.font_sm);
    } else {

        const char *msg = "Waiting for login URL...";
        int tw = draw_.text_width(msg, draw_.font_md);
        draw_.draw_text((L_W - tw) / 2, L_H / 2 - 8, msg, COL_TEXT_MUTED, draw_.font_md);
    }

    draw_.fill_rect(0, L_H - 4, L_W, 4, COL_ACCENT);
}

void App::render_loading() {
    draw_.fill_rect(0, 0, L_W, L_H, COL_BG_DARK);

    std::string msg = error_msg_.empty() ? "Connecting to Discord..." : error_msg_;

    int y = L_H / 2 - 15;
    std::istringstream ss(msg);
    std::string line;
    while (std::getline(ss, line)) {
        int w = draw_.text_width(line, draw_.font_lg);
        draw_.draw_text((L_W - w) / 2, y, line,
                        error_msg_.empty() ? COL_TEXT : COL_ERROR,
                        draw_.font_lg);
        y += draw_.text_height(draw_.font_lg) + 4;
    }

    draw_.fill_rect(0, L_H - 4, L_W, 4, COL_ACCENT);
}

SDL_Color App::username_color(const std::string &user_id) {
    static const SDL_Color PALETTE[] = {
        {255, 99, 71, 255}, {255, 165, 0, 255}, {144, 238, 144, 255},
        {135, 206, 250, 255}, {221, 160, 221, 255}, {255, 218, 185, 255},
    };
    if (user_id.empty()) return COL_ACCENT;
    uint32_t hash = 0;
    for (char c : user_id) hash = hash * 31 + (unsigned char)c;
    return PALETTE[hash % 6];
}
void App::draw_guild_icon(int x, int y, const Discord::Guild &g, bool selected, bool focus) {
    int r = 12;
    int cx = x + r, cy = y + r;

    if (selected)
        draw_.fill_rounded_rect(0, cy - 10, 2, 20, 1, COL_ACCENT);
    if (focus)
        draw_.fill_circle(cx, cy, r + 2, COL_WHITE);

    std::string key = "g" + g.id;
    auto it = avatar_cache_.find(key);
    if (it != avatar_cache_.end() && it->second) {
        SDL_Rect dst = { x, y, r * 2, r * 2 };
        SDL_RenderCopy(renderer_, it->second, nullptr, &dst);
        return;
    }
    draw_.fill_circle(cx, cy, r, selected ? COL_ACCENT : COL_BG_MED);
    if (!g.name.empty()) {
        std::string letter(1, g.name[0]);
        draw_label_centered(x, y, r * 2, r * 2, letter, COL_WHITE, draw_.font_md);
    }
    if (it == avatar_cache_.end() && !g.icon.empty())
        request_avatar(key, "https://cdn.discordapp.com/icons/" + g.id + "/" + g.icon + ".png?size=64");
}

void App::render_guild_list() {
    draw_.fill_rect(0, 0, GUILD_BAR_W, L_H, COL_BG_DARK);

    bool dm_active = client_->state().selected_guild_id == "@me";
    bool dm_focus  = state_ == AppState::GUILD_LIST && guild_sel_ == 0;
    if (dm_active) draw_.fill_rounded_rect(0, 12, 2, 12, 1, COL_ACCENT);
    if (dm_focus)  draw_.fill_rounded_rect(4, 4, 28, 28, 6, COL_WHITE);
    draw_.fill_rounded_rect(6, 6, 24, 24, dm_active ? 8 : 12, COL_ACCENT);
    draw_label_centered(6, 6, 24, 24, "DM", COL_WHITE, draw_.font_sm);

    draw_.fill_rect(8, 34, 20, 1, COL_BG_MED);

    const auto &guilds = client_->state().guilds;
    int visible = (GU_LIST_BOT - GU_LIST_Y) / GU_ITEM_H;

    int sel_g = guild_sel_ - 1;
    if (sel_g < guild_list_start_) guild_list_start_ = std::max(0, sel_g);
    if (sel_g >= guild_list_start_ + visible) guild_list_start_ = sel_g - visible + 1;
    if (guild_list_start_ < 0) guild_list_start_ = 0;

    int y = GU_LIST_Y;
    for (int i = guild_list_start_; i < (int)guilds.size(); i++) {
        if (y + 24 > GU_LIST_BOT) break;
        bool sel   = guilds[i].id == client_->state().selected_guild_id;
        bool focus = state_ == AppState::GUILD_LIST && guild_sel_ == i + 1;
        draw_guild_icon(6, y, guilds[i], sel, focus);
        y += GU_ITEM_H;
    }
}

void App::draw_channel_item(int x, int y, int w, const Discord::Channel &c, bool selected) {
    if (selected)
        draw_.fill_rounded_rect(x + 2, y, w - 4, CH_ITEM_H - 1, 2, COL_BG_SELECT);

    bool is_cat    = c.type == Discord::ChannelType::GUILD_CATEGORY;
    bool is_active = c.id == client_->state().selected_channel_id;
    SDL_Color col  = (selected || is_active) ? COL_TEXT : COL_TEXT_MUTED;
    int indent     = (!is_cat && !c.parent_id.empty()) ? 10 : 4;

    std::string label;
    if (is_cat) {
        std::string up = c.name;
        for (char &ch : up) ch = (char)toupper((unsigned char)ch);
        label = std::string(collapsed_cats_.count(c.id) ? "> " : "v ") + up;
    } else {
        switch ((int)c.type) {
            case 2:  label = "(v) "; break;
            case 13: label = "(s) "; break;
            case 1:
            case 3:  label = "@ ";   break;
            case 5:  label = "! ";   break;
            case 15: label = "[F] "; break;
            case 16: label = "[M] "; break;
            default: label = "# ";   break;
        }
        label += c.name;
    }
    label = fit_text(label, w - indent - 6, draw_.font_sm);
    draw_.draw_text(x + indent, y + 3, label, col, draw_.font_sm);
}

void App::render_channel_list() {
    int x = GUILD_BAR_W;
    draw_.fill_rect(x, 0, CHANNEL_BAR_W, L_H, COL_BG_MED);

    std::string guild_name = "Direct Messages";
    for (auto &g : client_->state().guilds) {
        if (g.id == client_->state().selected_guild_id) { guild_name = g.name; break; }
    }
    guild_name = fit_text(guild_name, CHANNEL_BAR_W - 12, draw_.font_bold);

    draw_.fill_rect(x, HEADER_H - 1, CHANNEL_BAR_W, 1, COL_BG_DARK);
    draw_.draw_text(x + 6, 7, guild_name, COL_TEXT, draw_.font_bold);

    auto rows = visible_channel_rows();
    int visible = (CH_LIST_BOT - CH_LIST_Y) / CH_ITEM_H;

    if (channel_sel_ >= (int)rows.size()) channel_sel_ = std::max(0, (int)rows.size() - 1);
    if (channel_sel_ < ch_list_start_) ch_list_start_ = channel_sel_;
    if (channel_sel_ >= ch_list_start_ + visible) ch_list_start_ = channel_sel_ - visible + 1;
    if (ch_list_start_ < 0) ch_list_start_ = 0;

    int y = CH_LIST_Y;
    if (rows.empty()) {
        const char *m = client_->is_channels_loading() ? "Loading..." : "No channels";
        draw_.draw_text(x + 8, y, m, COL_TEXT_MUTED, draw_.font_sm);
        return;
    }
    const auto &channels = client_->state().channels;
    for (int i = ch_list_start_; i < (int)rows.size(); i++) {
        if (y + CH_ITEM_H > CH_LIST_BOT) break;
        bool sel = (state_ == AppState::CHANNEL_LIST && i == channel_sel_);
        draw_channel_item(x, y, CHANNEL_BAR_W, channels[rows[i]], sel);
        y += CH_ITEM_H;
    }
}

void App::render_header() {
    int x = CHAT_X;
    draw_.fill_rect(x, 0, CHAT_W, HEADER_H, COL_BG_MAIN);
    draw_.fill_rect(x, HEADER_H - 1, CHAT_W, 1, COL_BG_DARK);

    const std::string &sel_ch = client_->state().selected_channel_id;
    std::string ch_name = "Select a channel";
    std::string ch_topic;
    for (auto &c : client_->state().channels) {
        if (c.id == sel_ch) {
            bool dm = c.type == Discord::ChannelType::DM || c.type == Discord::ChannelType::GROUP_DM;
            ch_name  = (dm ? "@ " : "# ") + c.name;
            ch_topic = c.topic;
            break;
        }
    }

    ch_name = fit_text(ch_name, 150, draw_.font_bold);
    draw_.draw_text(x + 8, 5, ch_name, COL_TEXT, draw_.font_bold);

    std::string hint;
    SDL_Color hcol = COL_TEXT_MUTED;
    if (!status_msg_.empty() && SDL_GetTicks() - status_tick_ < 3000) {
        hint = status_msg_;
        hcol = COL_MENTION;
    } else if (state_ == AppState::CHAT) {
        hint = "A:React X:Reply Y:Type L:Del +:Refresh B:Back -:DMs";
    } else if (state_ == AppState::TYPING) {
        hint = "X:Emoji  +:Send  B:Cancel";
    } else {
        hint = "A:Open  B:Back  -:DMs  Touch ok";
    }
    int hw = draw_.text_width(hint, draw_.font_sm);
    int hx = x + CHAT_W - hw - 4;
    int name_end = x + 8 + draw_.text_width(ch_name, draw_.font_bold) + 6;
    if (!ch_topic.empty() && hx - name_end > 40) {
        draw_.draw_text(name_end, 6, fit_text(ch_topic, hx - name_end - 6, draw_.font_sm),
                        COL_TEXT_MUTED, draw_.font_sm);
    }
    draw_.draw_text(hx, 8, hint, hcol, draw_.font_sm);
}

static const char *system_text(int type) {
    switch (type) {
        case 1:  return "added someone to the group";
        case 2:  return "removed someone from the group";
        case 3:  return "started a call";
        case 4:  return "changed the group name";
        case 5:  return "changed the group icon";
        case 6:  return "pinned a message";
        case 7:  return "joined the server";
        case 8:
        case 9:
        case 10:
        case 11: return "boosted the server";
        case 12: return "added a channel follower";
        case 18: return "started a thread";
        default: return nullptr;
    }
}

void App::draw_message(int x, int &y, const Discord::Message &msg, bool group, bool measure) {
    int tx      = x + MSG_PADDING + MSG_INDENT;
    int avail_w = CHAT_W - MSG_PADDING * 2 - MSG_INDENT;
    TTF_Font *fm = draw_.font_md;
    TTF_Font *fs = draw_.font_sm;
    const std::string &display_name = msg.author.global_name.empty()
                                      ? msg.author.username : msg.author.global_name;

    bool normal = msg.type == 0 || msg.type == 19 || msg.type == 20 || msg.type == 21;
    if (!normal) {
        const char *st = system_text(msg.type);
        std::string line = std::string(">> ") + display_name + " " + (st ? st : "[system message]");
        if (!measure) {
            draw_.draw_text(x + MSG_PADDING, y, fit_text(line, CHAT_W - MSG_PADDING * 2, fs),
                            COL_TEXT_MUTED, fs);
        }
        y += draw_.text_height(fs) + 4;
        return;
    }

    if (msg.has_reply) {
        if (!measure) {
            draw_.fill_rect(x + MSG_PADDING + 8, y + 2, 8, 1, COL_TEXT_MUTED);
            draw_.fill_rect(x + MSG_PADDING + 8, y + 2, 1, draw_.text_height(fs) / 2 + 1, COL_TEXT_MUTED);
            std::string rp = (msg.reply_author.empty() ? std::string("Unknown") : msg.reply_author)
                           + ": " + msg.reply_content;
            draw_.draw_text(tx, y, fit_text(rp, avail_w, fs), COL_TEXT_MUTED, fs);
        }
        y += draw_.text_height(fs) + 2;
    }

    if (!group) {
        if (!measure) {
            auto av_it = avatar_cache_.find(msg.author.id);
            if (av_it != avatar_cache_.end() && av_it->second) {
                SDL_Rect dst = { x + MSG_PADDING, y, MSG_AVATAR_W, MSG_AVATAR_H };
                SDL_RenderCopy(renderer_, av_it->second, nullptr, &dst);
            } else {
                draw_.fill_circle(x + MSG_PADDING + MSG_AVATAR_W / 2, y + MSG_AVATAR_H / 2,
                                  MSG_AVATAR_W / 2, username_color(msg.author.id));
                std::string initial = display_name.empty() ? "?" : std::string(1, display_name[0]);
                draw_label_centered(x + MSG_PADDING, y, MSG_AVATAR_W, MSG_AVATAR_H, initial, COL_WHITE, fs);
                if (av_it == avatar_cache_.end() && !msg.author.avatar.empty())
                    request_avatar(msg.author.id, msg.author.avatar);
            }

            draw_.draw_text(tx, y, display_name, username_color(msg.author.id), draw_.font_bold);
            std::string ts = msg.timestamp;
            if (ts.size() >= 16) ts = ts.substr(11, 5);
            int uw = draw_.text_width(display_name, draw_.font_bold);
            int cx = tx + uw + 4;
            if (msg.author.bot) {
                draw_.fill_rounded_rect(cx, y + 1, 16, 9, 2, COL_ACCENT);
                draw_label_centered(cx, y + 1, 16, 9, "BOT", COL_WHITE, fs);
                cx += 20;
            }
            draw_.draw_text(cx, y + 1, ts, COL_TEXT_MUTED, fs);
        }
        y += draw_.text_height(draw_.font_bold) + 2;
    }

    if (!msg.content.empty()) {
        const auto &lines = rich_cached("m" + msg.id, msg.content, avail_w, fm);
        y += draw_rich(tx, y, lines, COL_TEXT, fm, measure);
    }

    for (const auto &att : msg.attachments) {
        std::string ctype = att.content_type;
        if (ctype.empty()) ctype = infer_content_type(att.filename);

        bool is_png = (ctype == "image/png") && att.size <= MEDIA_MAX_BYTES;
        bool is_img = ctype.rfind("image/", 0) == 0;
        bool is_video = ctype.rfind("video/", 0) == 0;
        bool is_audio = ctype.rfind("audio/", 0) == 0;
        bool drawn = false;

        std::string akey, aurl;
        if (!att.url.empty() && is_img && att.size <= 8 * 1024 * 1024) {
            if (is_png) { akey = att.id; aurl = att.url; }
            else if (discord_media_host(att.url)) { aurl = proxify_image(att.url); akey = url_key(aurl); }
        }
        bool failed = false;
        if (!akey.empty()) {
            SDL_Texture *tex = get_media(akey, aurl, &failed);
            if (tex) {
                int tw, th;
                SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th);
                int dw = tw, dh = th;
                if (dw > MEDIA_MAX_W) { dh = dh * MEDIA_MAX_W / dw; dw = MEDIA_MAX_W; }
                if (dh > MEDIA_MAX_H) { dw = dw * MEDIA_MAX_H / dh; dh = MEDIA_MAX_H; }
                if (!measure) {
                    SDL_Rect dst = { tx, y, dw, dh };
                    SDL_RenderCopy(renderer_, tex, nullptr, &dst);
                }
                y += dh + 6;
                drawn = true;
            }
        }
        if (drawn) continue;

        std::string prefix;
        SDL_Color badge_col = COL_TEXT_MUTED;
        if (is_img)        { prefix = "IMG";   badge_col = COL_ACCENT; }
        else if (is_video) { prefix = "VIDEO"; badge_col = COL_ERROR; }
        else if (is_audio) { prefix = "AUDIO"; badge_col = { 87, 242, 135, 255 }; }
        else               { prefix = "FILE"; }

        std::string label = prefix + "  " + att.filename + "  " + format_bytes(att.size);
        if (!akey.empty() && !failed) label = "Loading...  " + att.filename;

        if (!measure) {
            int label_w = std::min(draw_.text_width(label, fs) + 10, avail_w);
            draw_.fill_rounded_rect(tx, y, label_w, 13, 2, COL_BG_MED);
            draw_.draw_text(tx + 4, y + 2, fit_text(label, label_w - 8, fs), badge_col, fs);
        }
        y += 15;
    }

    for (int i = 0; i < (int)msg.embeds.size(); i++)
        draw_embed(tx, y, avail_w, msg, i, measure);

    draw_reactions(tx, y, avail_w, msg, measure);

    if (msg.edited) {
        if (!measure) draw_.draw_text(tx, y, "(edited)", COL_TEXT_MUTED, fs);
        y += draw_.text_height(fs) + 1;
    }

    if (!group) y += 2;
}

void App::render_chat() {
    int x = CHAT_X;
    int chat_y = CHAT_BODY_Y;
    int chat_h = CHAT_BODY_H - 4;

    draw_.fill_rect(x, chat_y, CHAT_W, chat_h, COL_BG_MAIN);

    const auto &msgs = client_->state().messages;
    if (msgs.empty()) {
        std::string empty_msg;
        if (client_->is_messages_loading())
            empty_msg = "Loading messages...";
        else if (client_->state().selected_channel_id.empty())
            empty_msg = "Select a channel to start chatting";
        else
            empty_msg = "No messages yet";
        draw_label_centered(x, chat_y, CHAT_W, chat_h, empty_msg, COL_TEXT_MUTED, draw_.font_md);
        return;
    }

    int total = (int)msgs.size();
    int end_idx = std::clamp(total - 1 - msg_scroll_, 0, total - 1);

    struct MsgHeight { int idx; int h; bool group; };
    std::vector<MsgHeight> visible;
    int total_h = 0;

    for (int i = end_idx; i >= 0; i--) {
        const auto &msg = msgs[i];
        bool group = i > 0 && !msg.has_reply && msg.type == 0 && msgs[i - 1].type == 0 &&
                     msgs[i - 1].author.id == msg.author.id &&
                     msg.content.find('\n') == std::string::npos;
        int h = 0;
        draw_message(x, h, msg, group, true);
        total_h += h;
        visible.push_back({ i, h, group });
        if (total_h > chat_h + 60) break;
    }
    std::reverse(visible.begin(), visible.end());

    int y = chat_y + (chat_h - total_h);

    SDL_Rect clip = { x, chat_y, CHAT_W, chat_h };
    SDL_RenderSetClipRect(renderer_, &clip);

    for (auto &mh : visible) {
        if (y + mh.h > chat_y && y < chat_y + chat_h) {
            if (mh.idx == end_idx && state_ == AppState::CHAT) {
                draw_.fill_rect(x, y, CHAT_W, mh.h, COL_BG_HOVER);
                draw_.fill_rect(x, y, 2, mh.h, COL_ACCENT);
            }
            int yy = y;
            draw_message(x, yy, msgs[mh.idx], mh.group, false);
            SDL_RenderSetClipRect(renderer_, &clip);
        }
        y += mh.h;
    }

    SDL_RenderSetClipRect(renderer_, nullptr);

    if (msg_scroll_ > 0) {
        std::string scroll_msg;
        SDL_Color pill_col;
        if (new_msg_count_ > 0) {
            scroll_msg = "v " + std::to_string(new_msg_count_) + " new message"
                       + (new_msg_count_ == 1 ? "" : "s") + " v";
            pill_col = COL_ONLINE;
        } else {
            scroll_msg = "^ " + std::to_string(msg_scroll_) + " newer messages ^";
            pill_col = COL_ACCENT;
        }
        int sw = draw_.text_width(scroll_msg, draw_.font_sm);
        draw_.fill_rounded_rect(x + (CHAT_W - sw) / 2 - 4, chat_y + chat_h - 14, sw + 8, 11, 2, pill_col);
        draw_.draw_text(x + (CHAT_W - sw) / 2, chat_y + chat_h - 12, scroll_msg, COL_WHITE, draw_.font_sm);
    }

    if (!typing_users_.empty()) {
        std::string typing_str;
        int count = 0;
        for (auto &[uid, _] : typing_users_) {
            if (count > 0) typing_str += ", ";
            std::string nm = client_->display_name_for(uid);
            typing_str += nm.empty() ? "Someone" : nm;
            if (++count >= 3) { typing_str += " and others"; break; }
        }
        typing_str += (count == 1 ? " is typing..." : " are typing...");
        draw_.fill_rect(x, chat_y + chat_h - 10, CHAT_W, 10, COL_BG_MAIN);
        draw_.draw_text(x + MSG_PADDING, chat_y + chat_h - 10, typing_str, COL_TEXT_MUTED, draw_.font_sm);
    }
}

static const char * const KB_DATA[4][3][10] = {
    {
        { "q","w","e","r","t","y","u","i","o","p" },
        { "a","s","d","f","g","h","j","k","l", nullptr },
        { "z","x","c","v","b","n","m", nullptr, nullptr, nullptr },
    },
    {
        { "1","2","3","4","5","6","7","8","9","0" },
        { "!","@","#","$","%","^","&","*","(",")" },
        { "-","_","=","+",".",",","?","'","\"","/" },
    },
    {
        { ":",";","~","`","|","\\","<",">","[","]" },
        { "{","}","\xE2\x82\xAC","\xC2\xA3","\xC2\xA5","\xC2\xA9","\xC2\xAE","\xE2\x84\xA2","\xE2\x86\x92","\xE2\x9C\x93" },
        { "\xE2\x99\xA5","\xE2\x98\x85","\xE2\x86\x90","\xE2\x86\x91","\xE2\x86\x93","\xE2\x89\xA0","\xE2\x89\xA4","\xE2\x89\xA5","\xC3\x97","\xC3\xB7" },
    },
    {
        { "\xF0\x9F\x98\x80","\xF0\x9F\x98\x82","\xF0\x9F\x98\x8D","\xF0\x9F\x98\x8E","\xF0\x9F\x98\xAD","\xF0\x9F\x98\xA1","\xF0\x9F\xA5\xB3","\xF0\x9F\x98\x85","\xF0\x9F\xA4\x94","\xF0\x9F\x98\xB4" },
        { "\xF0\x9F\x91\x8D","\xF0\x9F\x91\x8E","\xF0\x9F\x91\x8F","\xF0\x9F\x99\x8F","\xF0\x9F\x92\xAA","\xF0\x9F\x91\x80","\xF0\x9F\x91\x8B","\xE2\x9C\x8C\xEF\xB8\x8F","\xF0\x9F\xA4\x9D","\xF0\x9F\x99\x8C" },
        { "\xE2\x9D\xA4\xEF\xB8\x8F","\xF0\x9F\x94\xA5","\xE2\xAD\x90","\xF0\x9F\x8E\x89","\xF0\x9F\x92\x80","\xF0\x9F\x92\xAF","\xE2\x9C\x85","\xE2\x9D\x8C","\xF0\x9F\x8E\xAE","\xF0\x9F\x8D\x95" },
    },
};
static const int KB_ROW_LENS[4][3] = {
    { 10, 9, 7 },
    { 10, 10, 10 },
    { 10, 10, 10 },
    { 10, 10, 10 },
};
static const int KB_KEY_W   = 44;
static const int KB_KEY_H   = 25;
static const int KB_KEY_GAP = 2;
static const int KB_ROW_H   = KB_KEY_H + KB_KEY_GAP;
static const int KB_SP_W    = 46;
static const int KB_TOTAL_H = 4 * KB_ROW_H + 6;
static const int KB_TOP_Y   = L_H - INPUT_H - KB_TOTAL_H;

static std::string kb_key_str(const char *raw, bool caps, int layer) {
    if (!raw) return {};
    if (layer == 0 && caps && raw[0] >= 'a' && raw[0] <= 'z' && raw[1] == '\0')
        return std::string(1, (char)(raw[0] - 'a' + 'A'));
    return raw;
}

void App::render_keyboard() {
    draw_.fill_rect(CHAT_X, KB_TOP_Y, CHAT_W, KB_TOTAL_H, { 28, 29, 33, 255 });

    for (int r = 0; r < 3; r++) {
        int n       = KB_ROW_LENS[kb_layer_][r];
        int total_w = n * KB_KEY_W + (n - 1) * KB_KEY_GAP;
        int start_x = CHAT_X + (CHAT_W - total_w) / 2;
        int ky      = KB_TOP_Y + 4 + r * KB_ROW_H;
        for (int i = 0; i < n; i++) {
            std::string label = kb_key_str(KB_DATA[kb_layer_][r][i], kb_caps_, kb_layer_);
            int kx = start_x + i * (KB_KEY_W + KB_KEY_GAP);
            draw_.fill_rounded_rect(kx, ky, KB_KEY_W, KB_KEY_H, 3, { 55, 57, 63, 255 });
            if (kb_layer_ == 3) {
                std::string name = twemoji_name(label);
                draw_emoji(kx + (KB_KEY_W - 16) / 2, ky + (KB_KEY_H - 16) / 2, "t_" + name,
                           twemoji_url(name), 16, "", COL_TEXT, draw_.font_sm);
            } else {
                draw_label_centered(kx, ky, KB_KEY_W, KB_KEY_H, label, COL_TEXT, draw_.font_sm);
            }
        }
    }

    int ky      = KB_TOP_Y + 4 + 3 * KB_ROW_H;
    int space_w = CHAT_W - 5 * KB_SP_W - 5 * KB_KEY_GAP - 8;
    int kx      = CHAT_X + 4;

    {
        const char *lbl = (kb_layer_ == 0) ? "CAPS" : "ABC";
        SDL_Color   bg  = (kb_layer_ == 0 && kb_caps_) ? COL_ACCENT : SDL_Color{ 70, 72, 80, 255 };
        draw_.fill_rounded_rect(kx, ky, KB_SP_W, KB_KEY_H, 3, bg);
        draw_label_centered(kx, ky, KB_SP_W, KB_KEY_H, lbl, COL_TEXT, draw_.font_sm);
    }
    kx += KB_SP_W + KB_KEY_GAP;

    {
        const char *lbl = (kb_layer_ == 1) ? "SYM" : "123";
        draw_.fill_rounded_rect(kx, ky, KB_SP_W, KB_KEY_H, 3, { 70, 72, 80, 255 });
        draw_label_centered(kx, ky, KB_SP_W, KB_KEY_H, lbl, COL_TEXT, draw_.font_sm);
    }
    kx += KB_SP_W + KB_KEY_GAP;

    {
        draw_.fill_rounded_rect(kx, ky, KB_SP_W, KB_KEY_H, 3, kb_layer_ == 3 ? COL_ACCENT : SDL_Color{ 70, 72, 80, 255 });
        draw_label_centered(kx, ky, KB_SP_W, KB_KEY_H, "EMOJI", COL_TEXT, draw_.font_sm);
    }
    kx += KB_SP_W + KB_KEY_GAP;

    draw_.fill_rounded_rect(kx, ky, space_w, KB_KEY_H, 3, { 55, 57, 63, 255 });
    draw_label_centered(kx, ky, space_w, KB_KEY_H, "SPACE", COL_TEXT_MUTED, draw_.font_sm);
    kx += space_w + KB_KEY_GAP;

    draw_.fill_rounded_rect(kx, ky, KB_SP_W, KB_KEY_H, 3, { 80, 40, 40, 255 });
    draw_label_centered(kx, ky, KB_SP_W, KB_KEY_H, "DEL", COL_TEXT, draw_.font_sm);
    kx += KB_SP_W + KB_KEY_GAP;

    draw_.fill_rounded_rect(kx, ky, KB_SP_W, KB_KEY_H, 3, COL_ACCENT);
    draw_label_centered(kx, ky, KB_SP_W, KB_KEY_H, "SEND", COL_WHITE, draw_.font_sm);
}

void App::handle_keyboard_touch(int tx, int ty) {
    for (int r = 0; r < 3; r++) {
        int n       = KB_ROW_LENS[kb_layer_][r];
        int total_w = n * KB_KEY_W + (n - 1) * KB_KEY_GAP;
        int start_x = CHAT_X + (CHAT_W - total_w) / 2;
        int ky      = KB_TOP_Y + 4 + r * KB_ROW_H;
        if (ty < ky || ty >= ky + KB_KEY_H) continue;
        for (int i = 0; i < n; i++) {
            int kx = start_x + i * (KB_KEY_W + KB_KEY_GAP);
            if (tx >= kx && tx < kx + KB_KEY_W) {
                input_text_ += kb_key_str(KB_DATA[kb_layer_][r][i], kb_caps_, kb_layer_);
                return;
            }
        }
        return;
    }

    int ky = KB_TOP_Y + 4 + 3 * KB_ROW_H;
    if (ty < ky || ty >= ky + KB_KEY_H) return;
    int space_w = CHAT_W - 5 * KB_SP_W - 5 * KB_KEY_GAP - 8;
    int kx = CHAT_X + 4;

    if (tx >= kx && tx < kx + KB_SP_W) {
        if (kb_layer_ == 0) kb_caps_ = !kb_caps_;
        else kb_layer_ = 0;
        return;
    }
    kx += KB_SP_W + KB_KEY_GAP;

    if (tx >= kx && tx < kx + KB_SP_W) {
        kb_layer_ = (kb_layer_ == 0) ? 1 : (kb_layer_ == 1 ? 2 : 1);
        return;
    }
    kx += KB_SP_W + KB_KEY_GAP;

    if (tx >= kx && tx < kx + KB_SP_W) {
        kb_layer_ = (kb_layer_ == 3) ? 0 : 3;
        return;
    }
    kx += KB_SP_W + KB_KEY_GAP;

    if (tx >= kx && tx < kx + space_w) { input_text_ += ' '; return; }
    kx += space_w + KB_KEY_GAP;

    if (tx >= kx && tx < kx + KB_SP_W) {
        if (!input_text_.empty()) {
            size_t len = input_text_.size();
            while (len > 0 && (input_text_[len - 1] & 0xC0) == 0x80) len--;
            if (len > 0) len--;
            input_text_.resize(len);
        }
        return;
    }
    kx += KB_SP_W + KB_KEY_GAP;

    if (tx >= kx && tx < kx + KB_SP_W) send_current_input();
}

void App::render_input_box() {
    int x = CHAT_X;
    int y = L_H - INPUT_H;

    draw_.fill_rect(x, y, CHAT_W, INPUT_H, COL_BG_MAIN);
    if (state_ != AppState::TYPING && state_ != AppState::CHAT) return;

    int bx = x + 8, by = y + 5, bw = CHAT_W - 16, bh = INPUT_H - 10;
    draw_.fill_rounded_rect(bx, by, bw, bh, 3, COL_BG_INPUT);

    int tx = bx + 6;
    int th = draw_.text_height(draw_.font_md);
    int ty = by + (bh - th) / 2;

    if (!reply_to_id_.empty()) {
        std::string tag = "Reply: " + fit_text(reply_to_name_, 70, draw_.font_sm);
        int tw = draw_.text_width(tag, draw_.font_sm) + 8;
        draw_.fill_rounded_rect(tx - 2, by + 2, tw, bh - 4, 3, COL_ACCENT);
        draw_label_centered(tx - 2, by + 2, tw, bh - 4, tag, COL_WHITE, draw_.font_sm);
        tx += tw + 4;
    }

    int avail = bx + bw - 6 - tx;
    SDL_Rect clip = { tx, by, avail, bh };
    SDL_RenderSetClipRect(renderer_, &clip);

    if (state_ == AppState::TYPING) {
        auto lines = layout_rich(input_text_, 100000, draw_.font_md);
        int total_w = 0;
        int sw = draw_.text_width(" ", draw_.font_md);
        if (!lines.empty()) {
            for (auto &t : lines[0]) total_w += t.w + (t.space_before ? sw : 0);
        }
        int off = std::min(0, avail - 6 - total_w);
        if (!lines.empty()) {
            int lh = std::max(th + 1, EMOJI_SZ + 2);
            int cx = tx + off;
            for (auto &t : lines[0]) {
                if (t.space_before) cx += sw;
                if (t.kind == 1) draw_emoji(cx, ty + (th - EMOJI_SZ) / 2, t.key, t.url, EMOJI_SZ, t.text, COL_TEXT, draw_.font_md);
                else draw_.draw_text(cx, ty, t.text, t.kind == 2 ? COL_MENTION : (t.kind == 3 ? COL_TEXT_LINK : COL_TEXT), draw_.font_md);
                cx += t.w;
            }
            (void)lh;
            if (input_cursor_blink_) draw_.fill_rect(cx + 1, ty, 1, th, COL_TEXT);
        } else if (input_cursor_blink_) {
            draw_.fill_rect(tx + 1, ty, 1, th, COL_TEXT);
        }
    } else {
        std::string placeholder = "Tap here or press Y to type a message...";
        for (auto &c : client_->state().channels) {
            if (c.id == client_->state().selected_channel_id) {
                bool dm = c.type == Discord::ChannelType::DM || c.type == Discord::ChannelType::GROUP_DM;
                placeholder = std::string("Message ") + (dm ? "@" : "#") + c.name;
                break;
            }
        }
        draw_.draw_text(tx, ty, placeholder, COL_TEXT_MUTED, draw_.font_md);
    }
    SDL_RenderSetClipRect(renderer_, nullptr);
}

}
