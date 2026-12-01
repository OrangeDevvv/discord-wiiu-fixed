#pragma once
#include <mutex>

namespace Discord {

extern std::mutex g_http_mutex;
}
