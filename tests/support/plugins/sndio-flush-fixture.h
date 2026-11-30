#pragma once

#include <sndio.h>

/* the timing fixture implements this symbol even with older system headers. */
extern "C" int sio_flush(struct sio_hdl*);
