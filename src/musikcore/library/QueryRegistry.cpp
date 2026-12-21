//////////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2004-2023 musikcube team
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//    * Redistributions of source code must retain the above copyright notice,
//      this list of conditions and the following disclaimer.
//
//    * Redistributions in binary form must reproduce the above copyright
//      notice, this list of conditions and the following disclaimer in the
//      documentation and/or other materials provided with the distribution.
//
//    * Neither the name of the author nor the names of other contributors may
//      be used to endorse or promote products derived from this software
//      without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
//////////////////////////////////////////////////////////////////////////////

#include "pch.hpp"

#include "QueryRegistry.h"
#include <nlohmann/json.hpp>
#include <musikcore/library/query/TrackProjectedPageQuery.h>
#include <musikcore/common/LibraryQueryJson.h>
#include <musikcore/library/query/AlbumListQuery.h>
#include <musikcore/library/query/SourceListQuery.h>
#include <musikcore/library/query/AllCategoriesQuery.h>
#include <musikcore/library/query/AppendPlaylistQuery.h>
#include <musikcore/library/query/GetPlaylistQuery.h>
#include <musikcore/library/query/CategoryListQuery.h>
#include <musikcore/library/query/CategoryTrackListQuery.h>
#include <musikcore/library/query/DeletePlaylistQuery.h>
#include <musikcore/library/query/DirectoryTrackListQuery.h>
#include <musikcore/library/query/LyricsQuery.h>
#include <musikcore/library/query/MarkTrackPlayedQuery.h>
#include <musikcore/library/query/SavePlaylistQuery.h>
#include <musikcore/library/query/SmartPlaylistQuery.h>
#include <musikcore/library/query/ListPlaylistsQuery.h>
#include <musikcore/library/query/SearchTrackListQuery.h>
#include <musikcore/library/query/SetTrackRatingQuery.h>
#include <musikcore/library/query/MovePlaylistRowsQuery.h>
#include <musikcore/library/query/RemovePlaylistRowsQuery.h>
#include <musikcore/library/query/TrackMetadataBatchQuery.h>
#include <musikcore/library/query/TrackMetadataQuery.h>

using namespace musik::core;
using namespace musik::core::db;
using namespace musik::core::library::query;

namespace musik { namespace core { namespace library { namespace QueryRegistry {
    std::shared_ptr<ISerializableQuery> CreateLocalQueryFor(
        const std::string& data, LibraryService::Shared library) {
        const auto parsed = ParseLibraryQueryJson(data);
        const auto& name = parsed.at("name").get_ref<const std::string&>();
        if (name == ListPlaylistsQuery::kQueryName) {
            return ListPlaylistsQuery::DeserializeQuery(parsed);
        }
        if (name == SmartPlaylistQuery::kQueryName) {
            return SmartPlaylistQuery::DeserializeQuery(std::move(library), parsed);
        }
        if (name == SourceListQuery::kQueryName) {
            return SourceListQuery::DeserializeQuery(parsed, library);
        }
        if (name == AlbumListQuery::kQueryName) {
            return AlbumListQuery::DeserializeQuery(parsed);
        }
        if (name == AllCategoriesQuery::kQueryName) {
            return AllCategoriesQuery::DeserializeQuery(parsed);
        }
        if (name == AppendPlaylistQuery::kQueryName) {
            return AppendPlaylistQuery::DeserializeQuery(library, parsed);
        }
        if (name == GetPlaylistQuery::kQueryName) {
            return GetPlaylistQuery::DeserializeQuery(parsed);
        }
        if (name == CategoryListQuery::kQueryName || name == CategoryListQuery::kCategoryPageQueryName) {
            return CategoryListQuery::DeserializeQuery(parsed);
        }
        if (name == CategoryTrackListQuery::kQueryName) {
            return CategoryTrackListQuery::DeserializeQuery(parsed);
        }
        if (name == DeletePlaylistQuery::kQueryName) {
            return DeletePlaylistQuery::DeserializeQuery(library, parsed);
        }
        if (name == DirectoryTrackListQuery::kQueryName) {
            return DirectoryTrackListQuery::DeserializeQuery(parsed);
        }
        if (name == LyricsQuery::kQueryName) {
            return LyricsQuery::DeserializeQuery(parsed);
        }
        if (name == MarkTrackPlayedQuery::kQueryName) {
            return MarkTrackPlayedQuery::DeserializeQuery(parsed);
        }
        if (name == SavePlaylistQuery::kQueryName) {
            return SavePlaylistQuery::DeserializeQuery(library, parsed);
        }
        if (name == SearchTrackListQuery::kQueryName) {
            return SearchTrackListQuery::DeserializeQuery(parsed);
        }
        if (name == MovePlaylistRowsQuery::kQueryName) {
            return MovePlaylistRowsQuery::DeserializeQuery(library, parsed);
        }
        if (name == RemovePlaylistRowsQuery::kQueryName) {
            return RemovePlaylistRowsQuery::DeserializeQuery(library, parsed);
        }
        if (name == SetTrackRatingQuery::kQueryName) {
            return SetTrackRatingQuery::DeserializeQuery(parsed);
        }
        if (name == TrackProjectedPageQuery::kQueryName) {
            return TrackProjectedPageQuery::DeserializeQuery(parsed);
        }
        if (name == TrackMetadataBatchQuery::kQueryName) {
            return TrackMetadataBatchQuery::DeserializeQuery(parsed);
        }
        if (name == TrackMetadataQuery::kQueryName) {
            return TrackMetadataQuery::DeserializeQuery(parsed);
        }
        return std::shared_ptr<ISerializableQuery>();
    }

} } } }
