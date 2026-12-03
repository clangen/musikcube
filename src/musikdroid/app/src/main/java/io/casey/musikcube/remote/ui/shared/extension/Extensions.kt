package io.casey.musikcube.remote.ui.shared.extension

import android.content.Context
import android.content.SharedPreferences
import android.text.TextUtils
import android.util.Base64
import io.casey.musikcube.remote.Application
import io.casey.musikcube.remote.ui.settings.constants.Prefs
import io.casey.musikcube.remote.ui.shared.util.NetworkUtil
import okhttp3.OkHttpClient

fun SharedPreferences.getString(key: String): String? =
    when (!this.contains(key)) {
        true -> null
        else -> this.getString(key, "")
    }

fun createHttpClient(context: Context): OkHttpClient {
    val prefs = context.getSharedPreferences(Prefs.NAME, Context.MODE_PRIVATE)

    val builder = OkHttpClient.Builder()
        .addInterceptor { chain ->
            var request = chain.request()
            val userPass = "default:" + prefs.getString(Prefs.Key.PASSWORD, Prefs.Default.PASSWORD)!!
            val encoded = Base64.encodeToString(userPass.toByteArray(), Base64.NO_WRAP)
            request = request.newBuilder().addHeader("Authorization", "Basic $encoded").build()
            chain.proceed(request)
        }

    if (prefs.getBoolean(Prefs.Key.CERT_VALIDATION_DISABLED, Prefs.Default.CERT_VALIDATION_DISABLED)) {
        NetworkUtil.disableCertificateValidation(builder)
    }

    return builder.build()
}

fun titleEllipsizeMode(prefs: SharedPreferences): TextUtils.TruncateAt {
    val modeIndex = prefs.getInt(
        Prefs.Key.TITLE_ELLIPSIS_MODE_INDEX,
        Prefs.Default.TITLE_ELLIPSIS_SIZE_INDEX)

    return when(modeIndex) {
        0 -> TextUtils.TruncateAt.START
        1 -> TextUtils.TruncateAt.MIDDLE
        else -> TextUtils.TruncateAt.END
    }
}

fun fallback(input: String?, fallback: String): String =
    if (input.isNullOrEmpty()) fallback else input

fun fallback(input: String?, fallback: Int): String =
    if (input.isNullOrEmpty()) Application.instance.getString(fallback) else input
