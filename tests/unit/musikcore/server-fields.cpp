#include "../../support/check.h"
#include <plugins/server/WebSocketJson.h>

int main() {
    /* JSON permits a NUL inside a key. reject it before a C string could select a different field. */
    const auto invalid = nlohmann::json::parse(R"({"fields":["artist","title\u0000suffix"]})");
    if (!TEST_CHECK(!websocket_json::validFields(invalid))) {
        return 1;
    }

    const auto options = nlohmann::json::parse(R"({"fields":["artist","custom title"]})");
    if (!TEST_CHECK(websocket_json::validFields(options))) {
        return 1;
    }
    const auto fields = websocket_json::requestedFields(options);
    if (!TEST_CHECK(fields.size() == 2) || !TEST_CHECK(std::string_view(fields[0]) == MC_TRACK_FIELD_ARTIST) ||
        !TEST_CHECK(std::string_view(fields[1]) == "custom title"))
    {
        return 1;
    }
    return 0;
}
