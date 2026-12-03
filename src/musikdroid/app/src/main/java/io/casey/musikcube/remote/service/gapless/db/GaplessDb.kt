package io.casey.musikcube.remote.service.gapless.db

import io.casey.musikcube.remote.service.playback.launchCacheWork
import androidx.room.Database
import androidx.room.RoomDatabase

@Database(entities = [GaplessTrack::class], exportSchema = false, version = 1)
abstract class GaplessDb: RoomDatabase() {
    abstract fun dao(): GaplessDao

    fun prune() {
        launchCacheWork("pruning incomplete gapless tracks") {
            dao().deleteByState(GaplessTrack.DOWNLOADING)
        }
    }
}
