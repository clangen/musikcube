#ifndef MUSIKCORE_PLAYER_HPP
#define MUSIKCORE_PLAYER_HPP
/** @file
 * @brief Own a standalone URI player in C++.
 */

#include <musikcore/context.hpp>
#include <musikcore/player.h>
#include <utility>

namespace musik { namespace core { namespace api {

/** @addtogroup cpp_player
 * @{
 */

    /**
     * A move-only player for a file or URI. Enable MC_SERVICE_PLUGINS in its context. Context
     * shutdown stops playback. Release the player after its callback returns.
     */
    class Player {
        public:
            /**
             * Construct an empty handle.
             *
             * @thread_any
             */
            Player() noexcept = default;

            /**
             * Create a standalone player. Throws Error if creation fails.
             *
             * @thread_any
             */
            explicit Player(Context& context) {
                const auto status = mc_player_create(context.Get(), &this->player);
                if (status != MC_OK) {
                    throw Error(status);
                }
            }

            Player(const Player& other) = delete;

            /**
             * Take ownership of the source player and leave the source empty.
             *
             * @thread_any
             */
            Player(Player&& other) noexcept
            : player(std::exchange(other.player, nullptr)) {}

            /**
             * Release the player after its callback returns. If closing fails, the destructor aborts.
             * Call Close() explicitly to handle that error.
             *
             * @thread_any
             */
            ~Player() {
                const auto status = this->Close();
                if (status != MC_OK) {
                    std::fprintf(stderr, "fatal contract violation at %s:%d: mc_player_destroy() returned %d\n",
                        __FILE__, __LINE__, static_cast<int>(status));
                    std::abort();
                }
            }

            Player& operator=(const Player& other) = delete;

            /**
             * Close this player and take ownership of the source player. Throws Error if closing
             * fails.
             *
             * @thread_any
             */
            Player& operator=(Player&& other) {
                if (this != &other) {
                    const auto status = this->Close();
                    if (status != MC_OK) {
                        throw Error(status);
                    }
                    this->player = std::exchange(other.player, nullptr);
                }
                return *this;
            }

            /**
             * Start opening the path or URI. Observe playback state for the outcome.
             *
             * @thread_any
             */
            mc_result Play(std::string_view uri) {
                if (detail::hasEmbeddedNull(uri)) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                return mc_player_play_uri(this->player, std::string(uri).c_str());
            }

            /**
             * Pause playback.
             *
             * @thread_any
             */
            mc_result Pause() { return mc_player_pause(this->player); }

            /**
             * Resume paused playback.
             *
             * @thread_any
             */
            mc_result Resume() { return mc_player_resume(this->player); }

            /**
             * Stop the current track.
             *
             * @thread_any
             */
            mc_result Stop() { return mc_player_stop(this->player); }

            /**
             * Seek in seconds. Seeking resumes paused playback.
             *
             * @thread_any
             */
            mc_result Seek(double seconds) { return mc_player_seek(this->player, seconds); }

            /**
             * Set the volume to a finite value from zero to one.
             *
             * @thread_any
             */
            mc_result SetVolume(double volume) { return mc_player_set_volume(this->player, volume); }

            /** Register a listener on the context dispatcher. Keep the returned listener alive. @thread_any */
            [[nodiscard]] Listener RegisterListener(std::function<void(const mc_player_event&)> callback) {
                return detail::registerListener(std::move(callback), [&](auto invoke, void* data, mc_subscription** out) {
                    return mc_player_register_listener(this->player, invoke, data, out);
                });
            }

            /**
             * Read the current state, position, duration, and volume. Throws Error if the read
             * fails.
             *
             * @thread_any
             */
            mc_player_snapshot Snapshot() const {
                mc_player_snapshot result = MC_PLAYER_SNAPSHOT_DEFAULT;
                const auto status = mc_player_get_snapshot(this->player, &result);
                if (status != MC_OK) {
                    throw Error(status);
                }
                return result;
            }

            /**
             * Stop playback and release the handle. Closing an empty handle succeeds.
             *
             * @thread_any
             */
            mc_result Close() { return mc_player_destroy(&this->player); }

            /**
             * Get the C handle.
             *
             * @owner_object{C handle (wrapper)}
             * @lifetime_owner{C handle}
             *
             * @thread_any
             */
            mc_player* Get() noexcept { return this->player; }

            /**
             * Get the C handle for read-only operations.
             *
             * @owner_object{C handle (wrapper)}
             * @lifetime_owner{C handle}
             *
             * @thread_any
             */
            const mc_player* Get() const noexcept { return this->player; }

        private:
            mc_player* player = nullptr;
    };

/** @} */

} } }
#endif
