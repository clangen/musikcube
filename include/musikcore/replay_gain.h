#ifndef MUSIKCORE_REPLAY_GAIN_H
#define MUSIKCORE_REPLAY_GAIN_H

#include <musikcore/abi.h>

#include <stdbool.h>

/* one optional tag. a present value may be zero or unity. */
typedef struct mc_replay_gain_value {
    /* decoded numeric value, meaningful only when present is true. */
    float value;
    /* true if this tag was supplied. */
    bool present;
} mc_replay_gain_value;

/* independently tagged track and album gains and peaks. */
typedef struct mc_replay_gain_values {
    /* available bytes. initialize with MC_REPLAY_GAIN_VALUES_DEFAULT. */
    uint32_t struct_size;

    /* track gain in decibels. */
    mc_replay_gain_value track_gain;
    /* linear track peak amplitude. */
    mc_replay_gain_value track_peak;
    /* album gain in decibels. */
    mc_replay_gain_value album_gain;
    /* linear album peak amplitude. */
    mc_replay_gain_value album_peak;
} mc_replay_gain_values;

#define MC_REPLAY_GAIN_VALUES_DEFAULT { sizeof(mc_replay_gain_values), { 0, false }, { 0, false }, { 0, false }, { 0, false } }

#endif
