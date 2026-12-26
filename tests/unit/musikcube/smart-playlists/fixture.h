#pragma once
#include "SmartPlaylistRules.h"

namespace smart::test {
    inline api::TrackPredicateQuerySchema Schema() {
        api::TrackPredicateQuerySchema schema;
        schema.fields = { { "future_text", MC_PRED_FIELD_TEXT }, { "rating", MC_PRED_FIELD_RATING },
            { "date_added", MC_PRED_FIELD_TIMESTAMP }, { "last_played", MC_PRED_FIELD_TIMESTAMP } };
        schema.tests = {
            { MC_PRED_FIELD_TEXT, MC_PRED_EQ, MC_OPERAND_TEXT },
            { MC_PRED_FIELD_TEXT, MC_PRED_CONTAINS, MC_OPERAND_TEXT },
            { MC_PRED_FIELD_RATING, MC_PRED_GE, MC_OPERAND_RATING, 0, 5 },
            { MC_PRED_FIELD_TIMESTAMP, MC_PRED_BEFORE, MC_OPERAND_UTC_SECONDS, 0, INT64_MAX },
            { MC_PRED_FIELD_TIMESTAMP, MC_PRED_OLDER_THAN_DAYS, MC_OPERAND_DAYS, 1, 36500 },
            { MC_PRED_FIELD_TIMESTAMP, MC_PRED_IS_MISSING, MC_OPERAND_NONE },
        };
        schema.orders = { MC_TRACK_SEARCH_ALBUM, MC_TRACK_SEARCH_TITLE, MC_TRACK_SEARCH_LAST_PLAYED_ASC };
        return schema;
    }

    inline api::TrackPredicateQuery NestedQuery() {
        using P = api::Predicate;
        return { P::AllOf({ P::Not(P::Equals("tag:MissingKey", "exclude")),
                     P::AnyOf({ P::AtLeast("rating", 0), P::IsMissing("last_played") }),
                     { MC_PRED_BEFORE, "date_added", {}, 2000000001 } }),
            MC_TRACK_SEARCH_TITLE, 5 };
    }
}
