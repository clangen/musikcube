#pragma once

/* each context holds request slots until dispatch, even after the worker finishes. */
inline constexpr unsigned expectedRequestCapacity = 512;
