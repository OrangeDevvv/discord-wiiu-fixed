#pragma once
#include <string>
#include <vector>
#include <cstdint>

namespace Discord {

struct User {
    std::string id;
    std::string username;
    std::string discriminator;
    std::string global_name;
    std::string avatar;
    bool bot = false;
};

struct Guild {
    std::string id;
    std::string name;
    std::string icon;
    bool available = true;
    int order = 0;
};

enum class ChannelType : int {
    GUILD_TEXT      = 0,
    DM              = 1,
    GUILD_VOICE     = 2,
    GROUP_DM        = 3,
    GUILD_CATEGORY  = 4,
    GUILD_NEWS      = 5,
    GUILD_FORUM     = 15,
    GUILD_MEDIA     = 16,
};

struct Channel {
    std::string id;
    std::string guild_id;
    std::string name;
    std::string topic;
    ChannelType type = ChannelType::GUILD_TEXT;
    int position = 0;
    std::string parent_id;
    std::string last_message_id;
    bool collapsed = false;
    int unread_hint = 0;
};

struct Attachment {
    std::string id;
    std::string filename;
    std::string content_type;
    std::string url;
    int size = 0;
};

struct EmbedField {
    std::string name;
    std::string value;
    bool inline_field = false;
};

struct Embed {
    std::string title;
    std::string description;
    std::string url;
    std::string author;
    std::string footer;
    std::string provider;
    std::string image_url;
    std::string thumb_url;
    int color = 0;
    bool has_color = false;
    std::vector<EmbedField> fields;
};

struct Reaction {
    std::string emoji_name;
    std::string emoji_id;
    int count = 0;
    bool me = false;
};

struct Message {
    std::string id;
    std::string channel_id;
    std::string guild_id;
    User author;
    std::string content;
    std::string timestamp;
    bool edited = false;
    bool pinned = false;
    std::vector<Attachment> attachments;
    std::vector<Embed> embeds;
    std::vector<Reaction> reactions;
    int type = 0;
    std::string reply_author;
    std::string reply_content;
    bool has_reply = false;
};

struct TypingEvent {
    std::string channel_id;
    std::string user_id;
    uint64_t timestamp = 0;
};

}
