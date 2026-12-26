#pragma once
#include <tiktokencxx/tiktokencxx.hpp>

namespace tiktokencxx::detail {
Ranks load_vocabulary(std::string_view name, const std::filesystem::path& source);
}
