package io.casey.musikcube.remote.service.playback

import android.util.Log
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.launch

/* cache writes and cleanup should finish even if the player or screen goes away. */
private val cacheScope = CoroutineScope(SupervisorJob() + Dispatchers.IO)

internal fun launchCacheWork(operation: String, work: () -> Unit) {
    cacheScope.launch {
        try {
            work()
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (error: Exception) {
            Log.w("PlaybackCache", operation, error)
        }
    }
}
