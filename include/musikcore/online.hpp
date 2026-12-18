#ifndef MUSIKCORE_ONLINE_HPP
#define MUSIKCORE_ONLINE_HPP

#include <musikcore/detail/async.hpp>
#include <musikcore/online.h>

#include <functional>

namespace musik { namespace core { namespace api {

    /** @addtogroup cpp_online
     * @{
     */

    /** Receives status and text. Copy the text before returning. */
    using OnlineTextCompletion = std::function<void(mc_result status, std::string_view text)>;
    /** Receives the status, token, and browser URL. Copy strings before returning. */
    using LastFmLinkCompletion = std::function<void(mc_result status, std::string_view token, std::string_view url)>;

    namespace detail {
        inline void MC_CALL onlineTextCompleted(mc_result status, mc_string_view text, void* data) {
            const std::unique_ptr<OnlineTextCompletion> done(static_cast<OnlineTextCompletion*>(data));
            (*done)(status, AsStringView(text));
        }

        inline void MC_CALL lastFmLinkCompleted(mc_result status, mc_string_view token, mc_string_view url, void* data) {
            const std::unique_ptr<LastFmLinkCompletion> done(static_cast<LastFmLinkCompletion*>(data));
            (*done)(status, AsStringView(token), AsStringView(url));
        }
    }

    /**
     * Request lyrics for an artist and track title. Copy the text during completion if you want to
     * keep it.
     * @thread_any
     */
    inline mc_request_id FindLyrics(Context& context, std::string_view artist, std::string_view title,
        OnlineTextCompletion completion)
    {
        return detail::submitRequest(std::move(completion), [&](void* data, mc_request_id* request) {
            return mc_lyrics_find_async(context.Get(),
                detail::checkedString(artist).c_str(), detail::checkedString(title).c_str(),
                detail::onlineTextCompleted, data, request);
        });
    }

    /**
     * Request a token and authorization URL. Copy both strings before the completion returns.
     * @thread_any
     */
    inline mc_request_id RequestLastFmLink(Context& context, LastFmLinkCompletion completion) {
        return detail::submitRequest(std::move(completion), [&](void* data, mc_request_id* request) {
            return mc_lastfm_request_link_async(context.Get(), detail::lastFmLinkCompleted, data, request);
        });
    }

    /**
     * After the listener authorizes the application, use the token to link the account. Completion
     * receives the account name on success.
     * @thread_any
     */
    inline mc_request_id CompleteLastFmLink(Context& context, std::string_view token, OnlineTextCompletion completion) {
        return detail::submitRequest(std::move(completion), [&](void* data, mc_request_id* request) {
            return mc_lastfm_complete_link_async(context.Get(), detail::checkedString(token).c_str(),
                detail::onlineTextCompleted, data, request);
        });
    }

    /**
     * Return a copy of the linked account name, or an empty optional when no name is available.
     * @thread_any
     */
    inline std::optional<std::string> ReadLastFmAccount() {
        std::optional<std::string> account;
        mc_lastfm_read_account([](mc_result, mc_string_view text, void* data) {
            static_cast<std::optional<std::string>*>(data)->emplace(AsStringView(text));
        }, &account);
        return account;
    }

    /**
     * Clear saved Last.fm credentials.
     * @thread_any
     */
    inline mc_result UnlinkLastFmAccount() {
        return mc_lastfm_unlink();
    }

    /** @} */
} } }

#endif
