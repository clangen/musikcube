#include "ApiHost.h"
#include <musikcore/api-impl/plugin/PluginRuntime.h>
#include <musikcore/api-impl/sdk/library-operation-submit.h>
#include <musikcore/api-impl/library/ConfiguredLibraries.h>
#include <musikcore/musikcore.hpp>

bool CheckLibraryBackendPlugin() {
    using namespace musik::core;
    namespace backend = library::backend;
    runtime::MessageQueue host;
    auto options = TestHostOptions(host);
    options.services = MC_SERVICE_LIBRARY | MC_SERVICE_PLUGINS;
    api::Context context(options);
    backend::ConfiguredLibraries* catalog = nullptr;
    if (backend::GetConfiguredLibraries(context.Get(), catalog) != MC_OK) {
        return false;
    }
    library::Library::Shared a, anotherA, b, failed;
    if (catalog->Configure({ "A", "Library", "test.library", "{}" }) != MC_OK ||
        catalog->Configure({ "B", "Library", "test.library", "{}" }) != MC_OK ||
        catalog->Configure({ "X", "Library", "test.library", "{}" }) != MC_OK ||
        catalog->OpenView("A", a) != MC_OK || catalog->OpenView("B", b) != MC_OK ||
        catalog->OpenView("X", failed) != MC_ERROR_IO || failed ||
        catalog->OpenView("A", anotherA) != MC_OK || !a->SameLibrary(*anotherA) || a->SameLibrary(*b) ||
        catalog->Select("A", context.Get()) != MC_OK || context.GetLibraryStatus().kind != MC_LIBRARY_PROVIDER)
    {
        return false;
    }
    auto search = mc_library_track_search MC_LIBRARY_TRACK_SEARCH_DEFAULT;
    auto envelope = library::BackendRequest(MC_LIBRARY_OPERATION_TRACK_SEARCH, search);
    library::LibraryBackendResult retained;
    if (library::ExecuteLibraryOperation(a, envelope, retained) != MC_OK) {
        return false;
    }
    const auto& tracks = std::get<std::unique_ptr<mc_track_list>>(retained);
    if (!tracks || !tracks->data->library->SameLibrary(*a) || tracks->data->ids != std::vector<int64_t> { 7 }) {
        return false;
    }
    const mc_library handle { a };
    const mc_string_view title { MC_TRACK_FIELD_TITLE, sizeof(MC_TRACK_FIELD_TITLE) - 1 };
    auto projection = mc_track_query MC_TRACK_QUERY_DEFAULT;
    projection.fields = &title;
    projection.field_count = 1;
    projection.limit = 1;
    auto projected = library::BackendRequest(MC_LIBRARY_OPERATION_QUERY_TRACKS, projection);
    struct PageReply {
        mc_result status { MC_ERROR_INTERNAL };
        api::TrackPage page;
    } reply;
    mc_request_id pageRequest = 0;
    const auto receive = [](mc_result status, mc_track_page* page, const mc_error*, void* data) {
        auto& reply = *static_cast<PageReply*>(data);
        reply.status = status;
        reply.page = api::TrackPage(page);
    };
    if (mc_library_submit_operation_async(context.Get(), &handle, &projected,
            [](mc_result status, const mc_library_query_result* result, const mc_error*, void* data) {
                auto& reply = *static_cast<PageReply*>(data);
                reply.status = status;
                if (result && result->operation == MC_LIBRARY_OPERATION_QUERY_TRACKS) {
                    reply.page = api::TrackPage(static_cast<mc_track_page*>(result->payload));
                }
            }, &reply, &pageRequest) != MC_OK ||
        !pageRequest || reply.page || context.Dispatch() != MC_OK || reply.status != MC_OK ||
        reply.page.Size() != 1 || reply.page.Total() != 1 || reply.page.Id(0) != 7 ||
        reply.page.Value(0, 0, 0) != "Provider" || reply.page.Value(0, 0, 1) != "Alternate")
    {
        return false;
    }
    reply = {};
    projection.offset = 1;
    if (mc_library_query_tracks_async(context.Get(), nullptr, &projection, receive, &reply, &pageRequest) != MC_OK ||
        !pageRequest || reply.page || context.Dispatch() != MC_OK || reply.status != MC_OK ||
        !reply.page || reply.page.Size() != 0 || reply.page.Total() != 1)
    {
        return false;
    }
    std::string received;
    mc_request_id fieldRequest = 0;
    if (mc_library_list_category_fields_async(context.Get(), nullptr,
            [](mc_result status, const mc_string_view* fields, size_t count, const mc_error*, void* data) {
                if (status == MC_OK && count == 1) {
                    static_cast<std::string*>(data)->assign(fields[0].data, fields[0].length);
                }
            }, &received, &fieldRequest) != MC_OK ||
        !fieldRequest || !received.empty() || context.Dispatch() != MC_OK || received != "genre")
    {
        return false;
    }
    search.limit = 2;
    int cancelled = 0;
    mc_request_id request = 0;
    if (library::SubmitOperation(a, context.Get(), envelope,
        [&](mc_result status, library::LibraryBackendResult, const mc_error*) {
            if (status == MC_ERROR_CANCELLED) {
                ++cancelled;
            }
        }, &request) != MC_OK || catalog->Select("B", context.Get()) != MC_OK || catalog->Close("A") != MC_OK ||
        context.Dispatch() != MC_OK || cancelled != 1)
    {
        return false;
    }
    search.limit = 1;
    library::LibraryBackendResult result;
    if (library::ExecuteLibraryOperation(a, envelope, result) != MC_ERROR_CANCELLED ||
        library::ExecuteLibraryOperation(b, envelope, result) != MC_OK ||
        tracks->data->ids.front() != 7 || catalog->OpenView("A", anotherA) != MC_OK || anotherA->SameLibrary(*a))
    {
        return false;
    }
    const mc_library stale { a };
    search.options.order = MC_TRACK_SEARCH_TITLE;
    unsigned calls = 0;
    mc_result delivered = MC_ERROR_INTERNAL;
    const auto observe = [&](mc_result status, library::LibraryBackendResult, const mc_error*) {
        ++calls;
        delivered = status;
    };
    if (library::SubmitOperation(b, context.Get(), envelope, observe, &request) != MC_OK ||
        !request || context.Dispatch() != MC_OK || calls != 1 || delivered != MC_ERROR_UNSUPPORTED ||
        library::ExecuteLibraryOperation(anotherA, envelope, result) != MC_OK)
    {
        return false;
    }
    search.options.order = MC_TRACK_SEARCH_ALBUM;
    calls = 0;
    search.limit = 5;
    if (library::SubmitOperation(b, context.Get(), envelope, observe, &request) != MC_OK ||
        !request || context.Dispatch() != MC_OK || calls != 1 || delivered != MC_ERROR_BUSY)
    {
        return false;
    }
    if (mc_context_set_library(context.Get(), &stale) != MC_ERROR_NOT_FOUND) return false;
    for (const auto malformed : { 3, 6, 7, 8 }) {
        search.limit = malformed;
        if (library::ExecuteLibraryOperation(b, envelope, result) != MC_ERROR_PLUGIN ||
            !std::holds_alternative<std::monostate>(result)) {
            return false;
        }
    }
    search.limit = 4;
    if (library::SubmitOperation(b, context.Get(), envelope, observe, &request) != MC_OK ||
        mc_request_cancel(context.Get(), request) != MC_OK || context.Dispatch() != MC_OK ||
        calls != 2 || delivered != MC_ERROR_CANCELLED || catalog->Close("B") != MC_OK ||
        context.Dispatch() != MC_OK || calls != 2 || context.GetLibraryStatus().kind != MC_LIBRARY_LOCAL)
    {
        return false;
    }
    search.limit = 2;
    bool callbackBeforeUnload = false;
    if (library::SubmitOperation(anotherA, context.Get(), envelope,
        [&](mc_result status, library::LibraryBackendResult, const mc_error*) {
            if (status == MC_ERROR_CANCELLED) {
                ++cancelled;
                callbackBeforeUnload = !plugin::ListLibraryBackendFactories().empty() && !anotherA->IsOpen();
            }
        }, &request) != MC_OK || context.Shutdown() != MC_OK || cancelled != 2 || !callbackBeforeUnload)
    {
        return false;
    }
    return tracks->data->ids.front() == 7 &&
        library::ExecuteLibraryOperation(anotherA, envelope, result) == MC_ERROR_CANCELLED;
}
