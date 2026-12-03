package io.casey.musikcube.remote.ui.shared.extension

import android.content.Intent
import android.os.Build
import android.os.Parcelable

@Suppress("deprecation")
inline fun <reified T: Parcelable> Intent.getParcelableExtraCompat(name: String): T? =
    if (Build.VERSION.SDK_INT >= 33) {
        this.getParcelableExtra(name, T::class.java)
    }
    else {
        this.getParcelableExtra(name)
    }
