#ifndef MUSIKCORE_REPLAY_GAIN_H
#define MUSIKCORE_REPLAY_GAIN_H

/** @file
 * @brief Read track and album ReplayGain tags.
 */

#include <musikcore/abi.h>

#include <stdbool.h>

/** @addtogroup c_playback
 * @{
 */

/** One optional tag. A present value may be zero or unity. */
typedef struct mc_replay_gain_value {
    /** Decoded numeric value, meaningful only when present is true. */
    float value;
    /** True if this tag was supplied. */
    bool present;
} mc_replay_gain_value;

/** Independently tagged track and album gains and peaks. */
typedef struct mc_replay_gain_values {
    /** Available bytes. Initialize with MC_REPLAY_GAIN_VALUES_DEFAULT. */
    uint32_t struct_size;

    /** Track gain in decibels. */
    mc_replay_gain_value track_gain;
    /** Linear track peak amplitude. */
    mc_replay_gain_value track_peak;
    /** Album gain in decibels. */
    mc_replay_gain_value album_gain;
    /** Linear album peak amplitude. */
    mc_replay_gain_value album_peak;
} mc_replay_gain_values;

/** Initial values for a track with no ReplayGain tags. */
#define MC_REPLAY_GAIN_VALUES_DEFAULT { sizeof(mc_replay_gain_values), { 0, false }, { 0, false }, { 0, false }, { 0, false } }

/** @} */

#endif
