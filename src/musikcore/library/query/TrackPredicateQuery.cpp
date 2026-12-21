#include "TrackPredicateQuery.h"
#include "TrackReadQueries.h"

#include <musikcore/db/Connection.h>
#include <utf8.h>

#include <chrono>
#include <cstring>
#include <set>
#include <string_view>

namespace musik { namespace core { namespace library { namespace query {
    using nlohmann::json;

    /* the SDK passes a flat array of nodes in preorder. `EncodePredicateQuery()`
    turns it into the nested JSON used for both remote queries and saved playlists.
    `EvaluatePredicateQuery()` decodes that document and compiles its predicate
    into the WHERE clause of an ordinary track search.

    schema discovery follows a separate path. it uses the same field and test
    definitions below to tell editors which rules they can build. */

    namespace {
        /* bound recursion and total work independently. a shallow group can still
        have many children, and each child can carry a field key and a text value. */
        constexpr uint32_t maxNodes = 256;
        constexpr uint32_t maxDepth = 16;

        /* `literalPattern()` can expand each ASCII letter to four bytes.
        keep the expanded pattern within SQLite's 50,000-byte GLOB limit. */
        constexpr uint32_t maxTextBytes = 8 * 1024;
        constexpr uint32_t maxTotalBytes = 256 * 1024;
        constexpr uint32_t maxTrackLimit = INT32_MAX;

        constexpr int64_t daySeconds = 86400;
        constexpr std::string_view tagPrefix = "tag:";

        /* the array indices are SDK enum values. the strings are the names stored
        in playlist definitions, so changing a name also affects saved playlists. */
        constexpr const char* operators[] = {
            "all",
            "any",
            "not",
            "match_all",
            "eq",
            "contains",
            "starts_with",
            "is_missing",
            "lt",
            "le",
            "gt",
            "ge",
            "before",
            "on_or_after",
            "in_last_days",
            "older_than_days",
        };

        constexpr const char* sortOrders[] = {
            "album",
            "title",
            "artist",
            "date_added_asc",
            "date_added_desc",
            "date_updated_asc",
            "date_updated_desc",
            "last_played_asc",
            "last_played_desc",
            "rating_asc",
            "rating_desc",
            "play_count_asc",
            "play_count_desc",
            "genre",
            "duration",
        };

        static_assert(std::size(operators) == MC_PRED_OLDER_THAN_DAYS + 1);
        static_assert(std::size(sortOrders) == MC_TRACK_SEARCH_DURATION + 1);

        template<class T, size_t N> bool decodeName(const json& value, const char* const (&names)[N], T& out) {
            for (size_t i = 0; i < N; ++i) {
                if (value == names[i]) {
                    out = static_cast<T>(i);
                    return true;
                }
            }
            return false;
        }

        /* a scalar expression uses the tracks and al aliases supplied by
        `TrackSearchQuery::Run()`. a field with a source supplies the FROM and
        WHERE clauses for an EXISTS subquery correlated with the current track. */
        struct Field {
            const char* key;
            mc_predicate_field_type type;
            const char* expression;
            const char* source = nullptr;
        };

        constexpr Field builtin(
            const char* key, mc_predicate_field_type type, const char* expression, const char* source = nullptr)
        {
            return {
                .key = key,
                .type = type,
                .expression = expression,
                .source = source,
            };
        }

        constexpr Field builtins[] = {
            builtin(MC_TRACK_FIELD_TITLE, MC_PRED_FIELD_TEXT, "tracks.title"),
            builtin(MC_TRACK_FIELD_ALBUM, MC_PRED_FIELD_TEXT, "al.name"),

            /* visual names may join several tags with commas. only older rows
            without individual links need the visual value as a fallback. */
            builtin(MC_TRACK_FIELD_ARTIST, MC_PRED_FIELD_TEXT, "a.name",
                "artists a WHERE a.id IN (SELECT artist_id FROM track_artists WHERE track_id=tracks.id "
                "UNION ALL SELECT tracks.visual_artist_id WHERE NOT EXISTS "
                "(SELECT 1 FROM track_artists WHERE track_id=tracks.id))"),

            builtin(MC_TRACK_FIELD_ALBUM_ARTIST, MC_PRED_FIELD_TEXT, "a.name",
                "artists a WHERE a.id=tracks.album_artist_id"),

            builtin(MC_TRACK_FIELD_GENRE, MC_PRED_FIELD_TEXT, "g.name",
                "genres g WHERE g.id IN (SELECT genre_id FROM track_genres WHERE track_id=tracks.id "
                "UNION ALL SELECT tracks.visual_genre_id WHERE NOT EXISTS "
                "(SELECT 1 FROM track_genres WHERE track_id=tracks.id))"),

            /* missing ratings and play counts default to zero. an unknown
            duration stays NULL so an "is missing" rule can find it. */
            builtin(MC_TRACK_FIELD_RATING, MC_PRED_FIELD_RATING, "coalesce(tracks.rating,0)"),
            builtin(MC_TRACK_FIELD_PLAY_COUNT, MC_PRED_FIELD_COUNT, "coalesce(tracks.play_count,0)"),
            builtin(MC_TRACK_FIELD_DURATION, MC_PRED_FIELD_DURATION,
                "CASE WHEN tracks.duration>0 THEN tracks.duration END"),

            /* the SDK compares whole UTC seconds. SQLite's `unixepoch()` rounds
            Julian dates to milliseconds before taking the whole seconds. */
            builtin(MC_TRACK_FIELD_DATE_ADDED, MC_PRED_FIELD_TIMESTAMP, "unixepoch(tracks.date_added)"),
            builtin(MC_TRACK_FIELD_LAST_PLAYED, MC_PRED_FIELD_TIMESTAMP, "unixepoch(tracks.last_played)"),
        };

        /* indexers can introduce arbitrary keys. every tag uses this same query,
        with its key supplied as a bound value by `compileText()`. */
        constexpr Field tag = builtin(nullptr, MC_PRED_FIELD_TEXT, "v.content",
            "track_meta tm JOIN meta_values v ON v.id=tm.meta_value_id "
            "JOIN meta_keys k ON k.id=v.meta_key_id WHERE tm.track_id=tracks.id");

        const Field* findField(std::string_view key) {
            /* the last track with a tag may have left the current scope. a saved
            rule for that tag must still open, even if discovery omits the key. */
            if (key.starts_with(tagPrefix) && key.size() > tagPrefix.size()) {
                return &tag;
            }
            for (const auto& field : builtins) {
                if (field.key == key) {
                    return &field;
                }
            }
            return nullptr;
        }

        /* define comparisons once per field type. the editor uses the operand
        kind to choose an input control and `validateNode()` enforces the same
        range on submission and readback. unused numeric operands must be zero. */
        const std::vector<mc_predicate_test> registry = [] {
            std::vector<mc_predicate_test> tests;
            auto add = [&](mc_predicate_field_type type, mc_predicate_op op, mc_predicate_operand_kind operand,
                int64_t low = 0, int64_t high = 0)
            {
                tests.push_back({
                    .type = type,
                    .op = op,
                    .operand = operand,
                    .minimum = low,
                    .maximum = high,
                });
            };

            for (auto op : { MC_PRED_EQ, MC_PRED_CONTAINS, MC_PRED_STARTS_WITH }) {
                add(MC_PRED_FIELD_TEXT, op, MC_OPERAND_TEXT);
            }

            for (auto op : { MC_PRED_EQ, MC_PRED_LT, MC_PRED_LE, MC_PRED_GT, MC_PRED_GE }) {
                add(MC_PRED_FIELD_RATING, op, MC_OPERAND_RATING, 0, 5);
                add(MC_PRED_FIELD_COUNT, op, MC_OPERAND_INTEGER, 0, INT64_MAX);
                add(MC_PRED_FIELD_DURATION, op, MC_OPERAND_SECONDS, 0, INT64_MAX);
            }

            for (auto op : { MC_PRED_BEFORE, MC_PRED_ON_OR_AFTER }) {
                add(MC_PRED_FIELD_TIMESTAMP, op, MC_OPERAND_UTC_SECONDS, INT64_MIN, INT64_MAX);
            }
            for (auto op : { MC_PRED_IN_LAST_DAYS, MC_PRED_OLDER_THAN_DAYS }) {
                add(MC_PRED_FIELD_TIMESTAMP, op, MC_OPERAND_DAYS, 1, INT64_MAX / daySeconds);
            }

            for (auto type : { MC_PRED_FIELD_TEXT, MC_PRED_FIELD_DURATION, MC_PRED_FIELD_TIMESTAMP }) {
                add(type, MC_PRED_IS_MISSING, MC_OPERAND_NONE);
            }
            return tests;
        }();

        const mc_predicate_test* findTest(mc_predicate_field_type type, mc_predicate_op op) {
            for (const auto& test : registry) {
                if (type == test.type && op == test.op) {
                    return &test;
                }
            }
            return nullptr;
        }

        mc_result consumeText(const char* text, size_t limit, size_t& remaining) {
            if (!text || !*text) {
                return MC_ERROR_INVALID_ARGUMENT;
            }

            /* share the byte budget across the whole tree. probe one byte past
            the smaller limit to accept an exact fit only if the next byte is NUL. */
            const size_t length = strnlen(text, std::min(limit, remaining) + 1);
            if (length > limit || length > remaining) {
                return MC_ERROR_REQUEST_TOO_LARGE;
            }
            if (!utf8::is_valid(text, text + length)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            remaining -= length;
            return MC_OK;
        }

        mc_result validateNode(const mc_predicate_node& node, size_t& remaining) {
            /* groups and MATCH_ALL take no field or operand. ALL and ANY
            need children, NOT takes one, and MATCH_ALL is the explicit way
            to request an unrestricted result within the current scope. */
            if (node.op <= MC_PRED_MATCH_ALL) {
                if (node.field || node.text || node.number) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                if (node.op == MC_PRED_MATCH_ALL) {
                    return node.child_count == 0 ? MC_OK : MC_ERROR_INVALID_ARGUMENT;
                }
                if (!node.child_count || (node.op == MC_PRED_NOT && node.child_count != 1)) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                return MC_OK;
            }

            /* a leaf's field determines which comparisons and operands are legal. */
            if (node.child_count || node.op >= std::size(operators)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }

            const auto status = consumeText(node.field, maxTotalBytes, remaining);
            if (status != MC_OK) {
                return status;
            }

            const auto* field = findField(node.field);
            const auto* test = field ? findTest(field->type, node.op) : nullptr;
            if (!test || node.number < test->minimum || node.number > test->maximum) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            if (test->operand == MC_OPERAND_TEXT) {
                return consumeText(node.text, maxTextBytes, remaining);
            }
            return node.text ? MC_ERROR_INVALID_ARGUMENT : MC_OK;
        }

        /* each call consumes one complete subtree and leaves index at its next
        sibling. for example, ALL(A, NOT(B)) occupies four consecutive records
        with child counts 2, 0, 1, 0. the root's count only covers A and NOT. */
        mc_result encodeNode(
            const mc_track_predicate& tree, size_t& index, size_t depth, size_t& remaining, json& out)
        {
            if (index == tree.node_count) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            if (depth > maxDepth) {
                return MC_ERROR_REQUEST_TOO_LARGE;
            }

            const auto& node = tree.nodes[index++];
            const auto status = validateNode(node, remaining);
            if (status != MC_OK) {
                return status;
            }

            const auto* name = operators[node.op];
            if (node.child_count) {
                if (node.child_count > tree.node_count - index) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }

                /* NOT stores its child directly. ALL and ANY store an array,
                even when a group has only one child. */
                auto& children = out[name];
                if (node.op == MC_PRED_NOT) {
                    return encodeNode(tree, index, depth + 1, remaining, children);
                }
                children = json::array();
                for (uint32_t i = 0; i < node.child_count; ++i) {
                    const auto result = encodeNode(tree, index, depth + 1, remaining, children[i]);
                    if (result != MC_OK) {
                        return result;
                    }
                }
                return MC_OK;
            }

            out["op"] = name;
            if (node.field) {
                out["field"] = node.field;
                if (node.text) {
                    out["text"] = node.text;
                }
                else if (node.op != MC_PRED_IS_MISSING) {
                    out["number"] = node.number;
                }
            }
            return MC_OK;
        }

        /* JSON can hold unsigned integers larger than the SDK's signed operands.
        reject them before conversion so a large positive value cannot wrap. */
        bool integer(const json& value, int64_t& out) {
            if (!value.is_number_integer() || (value.is_number_unsigned() && value.get<uint64_t>() > INT64_MAX))
            {
                return false;
            }
            out = value.get<int64_t>();
            return true;
        }

        /* decoded nodes borrow strings from the document. an embedded NUL would
        make the C view compare a shorter string than the one that was saved. */
        const char* readText(const json& value) {
            const auto* text = value.get_ptr<const std::string*>();
            return text && text->find('\0') == std::string::npos ? text->c_str() : nullptr;
        }

        mc_result decodeNode(
            const json& value, std::vector<mc_predicate_node>& nodes, size_t depth, size_t& remaining)
        {
            if (depth > maxDepth || nodes.size() == maxNodes) {
                return MC_ERROR_REQUEST_TOO_LARGE;
            }
            if (!value.is_object()) {
                return MC_ERROR_INVALID_ARGUMENT;
            }

            /* append the parent first to reconstruct preorder. finish writing its
            child count before descending. appending a child can invalidate the node reference. */
            auto& node = nodes.emplace_back();
            if (value.size() == 1 && !value.contains("op")) {
                const auto& children = value.begin().value();
                if (value.contains("not")) {
                    node.op = MC_PRED_NOT;
                    node.child_count = 1;
                    return decodeNode(children, nodes, depth + 1, remaining);
                }
                if ((!value.contains("all") && !value.contains("any")) || !children.is_array() || children.empty())
                {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                if (children.size() > maxNodes - nodes.size()) {
                    return MC_ERROR_REQUEST_TOO_LARGE;
                }
                node.op = value.contains("all") ? MC_PRED_ALL : MC_PRED_ANY;
                node.child_count = static_cast<uint32_t>(children.size());
                for (const auto& child : children) {
                    const auto status = decodeNode(child, nodes, depth + 1, remaining);
                    if (status != MC_OK) {
                        return status;
                    }
                }
                return MC_OK;
            }

            /* a leaf names its operator explicitly. check its exact shape before
            validating the field and value so extra conditions cannot be ignored. */
            if (!decodeName(value.at("op"), operators, node.op) || node.op < MC_PRED_MATCH_ALL) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            if (node.op == MC_PRED_MATCH_ALL) {
                return value.size() == 1 ? MC_OK : MC_ERROR_INVALID_ARGUMENT;
            }

            node.field = readText(value.at("field"));
            if (node.op == MC_PRED_IS_MISSING) {
                if (value.size() != 2) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
            }
            else if (value.size() != 3) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            else if (value.contains("text")) {
                node.text = readText(value.at("text"));
                if (!node.text) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
            }
            else if (!integer(value.at("number"), node.number)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            return validateNode(node, remaining);
        }
    }

    mc_result EncodePredicateQuery(const mc_track_predicate_query& query, json& out) {
        if (query.struct_size != sizeof(query)) {
            return query.struct_size > sizeof(query) ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
        }

        const auto& tree = query.predicate;
        if (query.max_tracks > maxTrackLimit || tree.node_count > maxNodes) {
            return MC_ERROR_REQUEST_TOO_LARGE;
        }
        if (!tree.nodes || !tree.node_count || query.order >= std::size(sortOrders)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }

        size_t index = 0;
        size_t remaining = maxTotalBytes;
        json where;
        const auto result = encodeNode(tree, index, 1, remaining, where);
        if (result != MC_OK) {
            return result;
        }

        /* reject trailing records. otherwise their rules would be silently ignored. */
        if (index != tree.node_count) {
            return MC_ERROR_INVALID_ARGUMENT;
        }

        out = {
            { "version", 1 },
            { "where", std::move(where) },
            { "order", sortOrders[query.order] },
            { "max_tracks", query.max_tracks },
        };
        return MC_OK;
    }

    /* a stored or remote definition can reach this point without going through
    the local encoder. validate it before exposing a C view or generating SQL. */
    mc_result DecodePredicateQuery(
        const json& definition, std::vector<mc_predicate_node>& nodes, mc_track_predicate_query& out)
    {
        nodes.clear();
        out = MC_TRACK_PREDICATE_QUERY_DEFAULT;
        try {
            int64_t version;
            if (!integer(definition.at("version"), version) || version < 1) {
                return MC_ERROR_INVALID_ARGUMENT;
            }

            /* a new version or an additional option could further restrict the
            result. executing just the fields we recognize could return extra tracks. */
            if (version != 1 || definition.size() > 4) {
                return MC_ERROR_UNSUPPORTED;
            }

            int64_t limit;
            if (!integer(definition.at("max_tracks"), limit) || limit < 0 ||
                !decodeName(definition.at("order"), sortOrders, out.order))
            {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            if (limit > maxTrackLimit) {
                return MC_ERROR_REQUEST_TOO_LARGE;
            }

            size_t remaining = maxTotalBytes;
            const auto status = decodeNode(definition.at("where"), nodes, 1, remaining);
            if (status != MC_OK) {
                return status;
            }

            /* publish the node pointer once the vector has stopped growing.
            the caller keeps both nodes and definition alive for this view. */
            out.max_tracks = static_cast<uint32_t>(limit);
            out.predicate = {
                .nodes = nodes.data(),
                .node_count = nodes.size(),
            };
            return MC_OK;
        }
        catch (const json::exception&) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
    }

    namespace {
        /* the library's LIKE extension also folds accented letters. use GLOB with
        explicit ASCII letter pairs and quote every user-supplied pattern character. */
        std::string literalPattern(const mc_predicate_node& node) {
            std::string pattern;
            if (node.op == MC_PRED_CONTAINS) {
                pattern += '*';
            }

            /* only CONTAINS gets a leading wildcard. both CONTAINS and STARTS_WITH
            get a trailing one. for example, a literal prefix "a*" becomes "[aA][*]*". */
            for (char c : std::string_view(node.text)) {
                if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
                    pattern += '[';
                    pattern += c;
                    pattern += static_cast<char>(c ^ ('a' ^ 'A'));
                    pattern += ']';
                }
                else if (c == '*' || c == '?' || c == '[') {
                    pattern += '[';
                    pattern += c;
                    pattern += ']';
                }
                else {
                    pattern += c;
                }
            }
            if (node.op != MC_PRED_EQ) {
                pattern += '*';
            }
            return pattern;
        }

        /* a track can have several values for a single key. EXISTS lets any
        value match while keeping one row per track. "is missing" means there
        is no nonempty value, even if the track also has an empty tag. */
        void compileText(const mc_predicate_node& node, const Field& field, TrackPredicateSql& sql) {
            auto& expression = sql.expression;
            const bool missing = node.op == MC_PRED_IS_MISSING;
            if (missing) {
                expression += "NOT ";
            }

            if (field.source) {
                expression += "EXISTS (SELECT 1 FROM ";
                expression += field.source;
                if (&field == &tag) {
                    expression += " AND k.name=" + sql.Bind(node.field + tagPrefix.size());
                }
                expression += " AND ";
            }

            /* treat NULL and empty text alike for both scalar and multi-value fields. */
            expression += "coalesce(";
            expression += field.expression;
            expression += ",'')";
            expression += missing ? "<>''" : " GLOB " + sql.Bind(literalPattern(node));
            if (field.source) {
                expression += ')';
            }
        }

        /* the decoder has already checked the shape and field types. consume
        one subtree at a time using the same preorder traversal as `encodeNode()`.
        only known expressions and operators contribute SQL. `TrackPredicateSql::Bind()`
        records each value and returns its numbered placeholder. */
        bool compileNode(const mc_predicate_node*& current, int64_t now, TrackPredicateSql& sql) {
            const auto& node = *current++;
            auto& expression = sql.expression;

            /* keep the grouping explicit so SQLite's AND/OR precedence cannot
            change the meaning of a nested rule. */
            if (node.child_count) {
                expression += node.op == MC_PRED_NOT ? "NOT (" : "(";
                for (uint32_t i = 0; i < node.child_count; ++i) {
                    if (i) {
                        expression += node.op == MC_PRED_ANY ? " OR " : " AND ";
                    }
                    if (!compileNode(current, now, sql)) {
                        return false;
                    }
                }
                expression += ')';
                return true;
            }

            if (node.op == MC_PRED_MATCH_ALL) {
                expression += "1";
                return true;
            }

            const auto& field = *findField(node.field);
            if (field.type == MC_PRED_FIELD_TEXT) {
                compileText(node, field, sql);
                return true;
            }
            if (node.op == MC_PRED_IS_MISSING) {
                expression += field.expression;
                expression += " IS NULL";
                return true;
            }

            /* SQL comparisons with NULL yield NULL, which stays NULL under NOT.
            make the comparison false first so, for example, negating "played
            in the last week" includes tracks that have never been played. */
            expression += "coalesce(";
            expression += field.expression;

            /* resolve relative dates at evaluation time. the registry bounds the
            multiplication, but subtracting the interval can still underflow. */
            int64_t operand = node.number;
            if (node.op == MC_PRED_IN_LAST_DAYS || node.op == MC_PRED_OLDER_THAN_DAYS) {
                const int64_t interval = operand * daySeconds;
                if (now < INT64_MIN + interval) {
                    return false;
                }
                operand = now - interval;
            }

            /* the cutoff belongs to "in the last N days". "older than N days"
            ends just before it. BETWEEN also excludes timestamps in the future. */
            switch (node.op) {
                case MC_PRED_EQ:
                    expression += "=";
                    break;
                case MC_PRED_LT:
                case MC_PRED_BEFORE:
                case MC_PRED_OLDER_THAN_DAYS:
                    expression += "<";
                    break;
                case MC_PRED_LE:
                    expression += "<=";
                    break;
                case MC_PRED_GT:
                    expression += ">";
                    break;
                case MC_PRED_GE:
                case MC_PRED_ON_OR_AFTER:
                    expression += ">=";
                    break;
                case MC_PRED_IN_LAST_DAYS:
                    expression += " BETWEEN ";
                    break;
                default:
                    return false;
            }

            expression += sql.Bind(operand);
            if (node.op == MC_PRED_IN_LAST_DAYS) {
                expression += " AND " + sql.Bind(now);
            }
            expression += ",0)";
            return true;
        }
    }

    mc_result EvaluatePredicateQuery(db::Connection& db, const json& definition, const LibraryQueryScope& scope, int limit,
        int offset, std::shared_ptr<const TrackListData>& out, std::optional<int64_t> now)
    {
        out.reset();
        if (offset < 0 || limit < -1) {
            return MC_ERROR_INVALID_ARGUMENT;
        }

        std::vector<mc_predicate_node> nodes;
        mc_track_predicate_query query;
        const auto status = DecodePredicateQuery(definition, nodes, query);
        if (status != MC_OK) {
            return status;
        }

        /* all relative rules in this query share one instant, even if the clock
        advances while we compile the tree. tests can supply a fixed evaluation time. */
        using namespace std::chrono;
        if (!now) {
            now = floor<seconds>(system_clock::now()).time_since_epoch().count();
        }

        TrackPredicateSql predicate;
        const auto* cursor = query.predicate.nodes;
        if (!compileNode(cursor, *now, predicate)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }

        /* the saved limit applies to the entire ordered result. a page starting
        at offset 45 in a top-50 playlist can return at most five tracks. normalize
        the caller's zero (unlimited) before computing a possible SQL LIMIT 0. */
        if (limit == 0) {
            limit = -1;
        }
        if (query.max_tracks) {
            const int remaining = std::max(0, static_cast<int>(query.max_tracks) - offset);
            limit = limit < 0 ? remaining : std::min(limit, remaining);
        }

        /* let the ordinary search apply visibility, source scope, ordering and
        album grouping. the predicate supplies the filter, so the search text is empty. */
        TrackSearchQuery search(
            "", TrackMatchMode::Substring, static_cast<TrackSortType>(query.order), limit, offset);
        search.scope = scope;
        return search.Run(db.NativeHandle(), out, {}, &predicate) ? MC_OK : MC_ERROR_IO;
    }

    /* the schema lists field keys separately from the tests for each type.
    even a library with thousands of custom tags needs only one set of text tests. */
    mc_result DescribePredicateQuery(db::Connection& db, const LibraryQueryScope& scope, json& out) {
        out = {
            { "version", 1 },
            { "fields", json::array() },
            { "custom_tag_type", tag.type },
            { "tests", json::array() },
            { "orders", sortOrders },
        };
        for (const auto& field : builtins) {
            out["fields"].push_back({ { "key", field.key }, { "type", field.type } });
        }
        for (const auto& test : registry) {
            out["tests"].push_back({
                { "type", test.type },
                { "op", operators[test.op] },
                { "operand", test.operand },
                { "minimum", test.minimum },
                { "maximum", test.maximum },
            });
        }

        /* built-ins are always available. discover custom keys only from visible
        tracks in this scope so the editor reflects the selected playlist source. */
        if (scope.MatchesNoTracks()) {
            return MC_OK;
        }

        std::string sql =
            "SELECT DISTINCT k.name FROM tracks JOIN track_meta tm ON tracks.id=tm.track_id "
            "JOIN meta_values v ON v.id=tm.meta_value_id JOIN meta_keys k ON k.id=v.meta_key_id "
            "WHERE tracks.visible=1 AND k.name<>''";
        if (scope.SourceIds()) {
            sql += " AND tracks.source_id IN (SELECT value FROM json_each(?))";
        }
        sql += " ORDER BY k.name";

        const auto errors = db.ErrorCount();
        db::Statement statement(sql.c_str(), db);
        if (scope.SourceIds()) {
            statement.BindText(0, json(*scope.SourceIds()).dump());
        }

        /* skip individual keys that cannot round-trip through the C API. the
        tag prefix counts toward the same byte budget as the key itself. */
        int status;
        while ((status = statement.Step()) == db::Row) {
            const auto name = statement.ColumnTextView(0);
            if (name.empty() || name.size() > maxTotalBytes - tagPrefix.size() ||
                name.find('\0') != std::string_view::npos || !utf8::is_valid(name.begin(), name.end()))
            {
                continue;
            }
            std::string key(tagPrefix);
            key += name;
            out["fields"].push_back({ { "key", std::move(key) }, { "type", tag.type } });
        }
        return status == db::Done && db.ErrorCount() == errors ? MC_OK : MC_ERROR_IO;
    }

    /* the schema is a menu of choices. skip choices the local SDK cannot
    express. a saved query needs stricter handling because skipping even one
    rule can change which tracks match. */
    mc_result DecodeSchema(const json& description, std::vector<mc_predicate_field>& fields,
        std::vector<mc_predicate_test>& tests, std::vector<mc_track_search_order>& orders,
        mc_track_predicate_query_schema& out)
    {
        fields.clear();
        tests.clear();
        orders.clear();
        out = {};
        try {
            int64_t version;
            if (!integer(description.at("version"), version) || !description.at("fields").is_array() ||
                !description.at("tests").is_array() || !description.at("orders").is_array())
            {
                return MC_ERROR_IO;
            }
            if (version != 1 || description.at("custom_tag_type") != tag.type) {
                return MC_ERROR_UNSUPPORTED;
            }

            /* match tests by field type and operator. both ends must agree on
            the operand unit. the editor can offer the intersection of their ranges. */
            std::set<std::pair<mc_predicate_field_type, mc_predicate_op>> seen;
            for (const auto& row : description.at("tests")) {
                mc_predicate_op op;
                int64_t type, low, high, operand;
                if (!integer(row.at("type"), type) || !integer(row.at("operand"), operand) ||
                    !integer(row.at("minimum"), low) || !integer(row.at("maximum"), high) || low > high ||
                    !row.at("op").is_string())
                {
                    return MC_ERROR_IO;
                }
                if (type < 0 || type > MC_PRED_FIELD_TIMESTAMP || !decodeName(row.at("op"), operators, op)) {
                    continue;
                }

                const auto* local = findTest(static_cast<mc_predicate_field_type>(type), op);
                if (!local || operand != local->operand) {
                    continue;
                }
                if (!seen.emplace(local->type, op).second) {
                    return MC_ERROR_IO;
                }

                auto test = *local;
                test.minimum = std::max(test.minimum, low);
                test.maximum = std::min(test.maximum, high);
                if (test.minimum <= test.maximum) {
                    tests.push_back(test);
                }
            }

            /* keep a field only if at least one comparison survived for its type.
            field keys borrow storage from the schema document. */
            std::set<std::string_view> keys;
            for (const auto& row : description.at("fields")) {
                const char* key = readText(row.at("key"));
                int64_t type;
                if (!key || !*key || !integer(row.at("type"), type) || !keys.insert(key).second) {
                    return MC_ERROR_IO;
                }
                const auto* field = findField(key);
                if (!field || field->type != type || std::strlen(key) > maxTotalBytes) {
                    continue;
                }
                if (std::any_of(tests.begin(), tests.end(),
                        [&](const auto& test) {
                            return test.type == type;
                        }))
                {
                    fields.push_back({
                        .key = key,
                        .type = field->type,
                    });
                }
            }

            /* preserve the library's preference order. the first supported
            order becomes the editor's default for a new query. */
            for (const auto& name : description.at("orders")) {
                if (!name.is_string()) {
                    return MC_ERROR_IO;
                }
                mc_track_search_order order;
                if (decodeName(name, sortOrders, order)) {
                    if (std::find(orders.begin(), orders.end(), order) != orders.end()) {
                        return MC_ERROR_IO;
                    }
                    orders.push_back(order);
                }
            }
            if (orders.empty()) {
                return MC_ERROR_UNSUPPORTED;
            }

            out.custom_tag_type = tag.type;
            out.fields = fields.data();
            out.field_count = fields.size();
            out.tests = tests.data();
            out.test_count = tests.size();
            out.orders = orders.data();
            out.order_count = orders.size();
            return MC_OK;
        }
        catch (const json::exception&) {
            return MC_ERROR_IO;
        }
    }
} } } }
