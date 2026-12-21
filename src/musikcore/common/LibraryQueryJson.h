#pragma once

#include <nlohmann/json.hpp>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace musik { namespace core {
    /* duplicate keys can replace a rule, limit or write status. check the
    original text before a JSON object can discard the first value. */
    inline nlohmann::json ParseLibraryQueryJson(std::string_view text) {
        using Json = nlohmann::json;
        constexpr int maxDocumentDepth = 40;
        std::vector<std::set<std::string>> keys;
        return Json::parse(text, [&](int depth, Json::parse_event_t event, Json& value) {
            if (depth > maxDocumentDepth) {
                throw std::invalid_argument("library query is too deep");
            }
            if (event == Json::parse_event_t::object_start) {
                keys.emplace_back();
            }
            else if (event == Json::parse_event_t::object_end) {
                keys.pop_back();
            }
            else if (event == Json::parse_event_t::key && !keys.back().insert(value.get<std::string>()).second) {
                throw std::invalid_argument("duplicate library query key");
            }
            return true;
        });
    }
} }
