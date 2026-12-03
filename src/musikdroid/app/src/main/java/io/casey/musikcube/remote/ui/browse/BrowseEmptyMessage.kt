package io.casey.musikcube.remote.ui.browse

import io.casey.musikcube.remote.R

internal fun browseEmptyMessage(filter: String, emptyLibraryLabel: Int): Int =
    if (filter.isEmpty()) emptyLibraryLabel else R.string.library_filter_empty
