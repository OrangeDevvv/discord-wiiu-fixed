#pragma once
#include <SDL2/SDL.h>

namespace UI {

constexpr SDL_Color COL_BG_DARK    = { 32,  34,  37, 255 };
constexpr SDL_Color COL_BG_MED     = { 47,  49,  54, 255 };
constexpr SDL_Color COL_BG_MAIN    = { 54,  57,  63, 255 };
constexpr SDL_Color COL_BG_INPUT   = { 64,  68,  75, 255 };
constexpr SDL_Color COL_BG_HOVER   = { 66,  70,  77, 255 };
constexpr SDL_Color COL_BG_SELECT  = { 79,  84,  92, 255 };
constexpr SDL_Color COL_ACCENT     = { 88, 101, 242, 255 };
constexpr SDL_Color COL_ACCENT2    = { 71,  82, 196, 255 };
constexpr SDL_Color COL_TEXT       = {220, 221, 222, 255 };
constexpr SDL_Color COL_TEXT_MUTED = {114, 118, 125, 255 };
constexpr SDL_Color COL_TEXT_LINK  = { 0,  168, 252, 255 };
constexpr SDL_Color COL_ONLINE     = { 59, 165,  92, 255 };
constexpr SDL_Color COL_OFFLINE    = {116, 127, 141, 255 };
constexpr SDL_Color COL_MENTION    = {250, 166,  26, 255 };
constexpr SDL_Color COL_ERROR      = {237,  66,  69, 255 };
constexpr SDL_Color COL_WHITE      = {255, 255, 255, 255 };
constexpr SDL_Color COL_TRANSPARENT= {  0,   0,   0,   0 };

constexpr int SCREEN_W       = 1280;
constexpr int SCREEN_H       = 720;
constexpr int SCALE          = 2;
constexpr int L_W            = SCREEN_W / SCALE;
constexpr int L_H            = SCREEN_H / SCALE;
constexpr int GUILD_BAR_W    = 36;
constexpr int CHANNEL_BAR_W  = 110;
constexpr int CHAT_X         = GUILD_BAR_W + CHANNEL_BAR_W;
constexpr int CHAT_W         = L_W - CHAT_X;
constexpr int HEADER_H       = 24;
constexpr int INPUT_H        = 28;
constexpr int CHAT_BODY_H    = L_H - HEADER_H - INPUT_H;
constexpr int CHAT_BODY_Y    = HEADER_H;

constexpr int FONT_SIZE_SM   = 10;
constexpr int FONT_SIZE_MD   = 11;
constexpr int FONT_SIZE_LG   = 14;

constexpr int MSG_AVATAR_W   = 20;
constexpr int MSG_AVATAR_H   = 20;
constexpr int MSG_PADDING    = 8;
constexpr int MSG_INDENT     = MSG_AVATAR_W + 6;

}
